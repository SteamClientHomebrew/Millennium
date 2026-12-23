/**
 * ==================================================
 *   _____ _ _ _             _
 *  |     |_| | |___ ___ ___|_|_ _ _____
 *  | | | | | | | -_|   |   | | | |     |
 *  |_|_|_|_|_|_|___|_|_|_|_|_|___|_|_|_|
 *
 * ==================================================
 *
 * Copyright (c) 2026 Project Millennium
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include "instrumentation/loopback_ipc.h"
#include "instrumentation/patch_registry.h"
#include "mep/patch_stream_recorder.h"
#include "mep/patch_update_notifier.h"
#include "millennium/logger.h"
#include <nlohmann/json.hpp>

#include <atomic>
#include <cstring>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <poll.h>
#include <unistd.h>
#include <libkern/OSByteOrder.h>
#define htole32(x) OSSwapHostToLittleInt32(x)
#define le32toh(x) OSSwapLittleToHostInt32(x)
#else
#include <unistd.h>
#include <endian.h>
#endif

using json = nlohmann::json;
using namespace mep;

#ifdef _WIN32
using fd_t = HANDLE;
#else
using fd_t = int;
#endif

struct LoopbackConn
{
    fd_t write_fd;
    fd_t read_fd;
#ifdef __APPLE__
    int stop_fd;
    bool wait_for_io(int fd, short events) const
    {
        pollfd fds[] = { { fd, events, 0 }, { stop_fd, POLLIN, 0 } };
        int result;
        do {
            result = poll(fds, 2, -1);
        } while (result < 0 && errno == EINTR);
        return result > 0 && !fds[1].revents;
    }
#endif
};

#ifdef _WIN32
static inline uint32_t to_le32(uint32_t x)
{
    return x;
}
static inline uint32_t from_le32(uint32_t x)
{
    return x;
}

static bool write_all(const LoopbackConn& conn, const void* buf, size_t n)
{
    DWORD written;
    return WriteFile(conn.write_fd, buf, static_cast<DWORD>(n), &written, nullptr) && written == static_cast<DWORD>(n);
}
static bool read_all(const LoopbackConn& conn, void* buf, size_t n)
{
    DWORD got;
    return ReadFile(conn.read_fd, buf, static_cast<DWORD>(n), &got, nullptr) && got == static_cast<DWORD>(n);
}
static void close_fd(fd_t fd)
{
    CloseHandle(fd);
}

#else
static inline uint32_t to_le32(uint32_t x)
{
    return htole32(x);
}
static inline uint32_t from_le32(uint32_t x)
{
    return le32toh(x);
}

static bool write_all(const LoopbackConn& conn, const void* buf, size_t n)
{
    const char* p = static_cast<const char*>(buf);
    while (n > 0) {
#ifdef __APPLE__
        if (!conn.wait_for_io(conn.write_fd, POLLOUT)) return false;
#endif
        ssize_t w = ::write(conn.write_fd, p, n);
#ifdef __APPLE__
        if (w < 0 && (errno == EINTR || errno == EAGAIN)) continue;
#endif
        if (w <= 0) return false;
        p += w;
        n -= static_cast<size_t>(w);
    }
    return true;
}
static bool read_all(const LoopbackConn& conn, void* buf, size_t n)
{
    char* p = static_cast<char*>(buf);
    while (n > 0) {
#ifdef __APPLE__
        if (!conn.wait_for_io(conn.read_fd, POLLIN)) return false;
#endif
        ssize_t r = ::read(conn.read_fd, p, n);
#ifdef __APPLE__
        if (r < 0 && (errno == EINTR || errno == EAGAIN)) continue;
#endif
        if (r <= 0) return false;
        p += r;
        n -= static_cast<size_t>(r);
    }
    return true;
}
static void close_fd(fd_t fd)
{
    ::close(fd);
}
#endif

static constexpr size_t max_payload_size = 8u * 1024u * 1024u;

static std::vector<uint8_t> encode_frame(const json& message)
{
    std::vector<uint8_t> frame(sizeof(uint32_t));
    json::to_msgpack(message, frame);
    const auto len = to_le32(static_cast<uint32_t>(frame.size() - sizeof(uint32_t)));
    std::memcpy(frame.data(), &len, sizeof(len));
    return frame;
}

static bool read_frame(const LoopbackConn& conn, std::vector<uint8_t>& out)
{
    uint32_t len_le = 0;
    if (!read_all(conn, &len_le, sizeof(len_le))) return false;
    const uint32_t len = from_le32(len_le);
    if (len == 0 || len > max_payload_size) return false;
    out.resize(len);
    return read_all(conn, out.data(), len);
}

static void run_loopback_conn(LoopbackConn conn)
{
    enum class State { busy, pending, idle, closed };
    std::atomic<State> state{ State::pending };
    auto send = [&](const std::vector<uint8_t>& frame)
    {
        if (write_all(conn, frame.data(), frame.size())) return;
        logger.warn("loopback IPC: write failed, dropping connection");
        state = State::closed;
        close_fd(conn.write_fd);
    };

    // notify() holds the listener lock. Only wake an idle Helper, at most once
    // until it replies. The connection thread sends the full list.
    const auto changed = encode_frame({ { "type", "patch_list_changed" } });
    auto& notifier = patch_update_notifier::instance();
    const int listener = notifier.add_listener([&]
    {
        auto previous = State::busy;
        state.compare_exchange_strong(previous, State::pending);
        if (previous == State::idle) {
            state = State::pending;
            send(changed);
        }
    });

    // The Helper writes logs while applying a list. Read through its ready
    // message before sending the next one so neither pipe backs up.
    auto on_ready = [&]
    {
        for (;;) {
            auto previous = State::busy;
            state.compare_exchange_strong(previous, State::idle);
            if (previous != State::pending) return;

            state = State::busy;
            const auto frame = encode_frame({ { "type", "patch_list" }, { "patches", patch_registry_to_json() } });
            if (frame.size() <= sizeof(uint32_t) + max_payload_size) return send(frame);

            // Nothing went out, so there's no reply to wait for.
            logger.warn("loopback IPC: skipping patch list larger than 8 MiB");
        }
    };

    on_ready();
    std::vector<uint8_t> buf;
    while (state != State::closed && read_frame(conn, buf)) {
        json msg;
        try {
            msg = json::from_msgpack(buf);
        } catch (...) {
            continue;
        }

        auto type_it = msg.find("type");
        if (type_it == msg.end() || !type_it->is_string()) continue;
        const std::string type = type_it->get<std::string>();

        try {
            if (type == "patch_list_ready") {
                on_ready();
            } else if (type == "log") {
                logger.print(" PATCHER ", msg.value("message", ""), COL_MAGENTA);
            } else if (type == "patch_event") {
                patch_event ev;
                ev.event_type = msg.value("event_type", "");
                ev.plugin_name = msg.value("plugin", "");
                ev.other_plugin = msg.value("other_plugin", "");
                ev.filename = msg.value("filename", "");
                ev.detail = msg.value("detail", "");
                ev.find_pattern = msg.value("find_pattern", "");
                ev.transform_patterns = msg.value("transform_patterns", "");
                ev.before_text = msg.value("before_text", "");
                ev.after_text = msg.value("after_text", "");
                ev.timestamp_ms = msg.value("timestamp_us", uint64_t{ 0 });
                if (!ev.event_type.empty()) patch_stream_recorder::instance().notify(ev);
            }
        } catch (const std::exception& e) {
            logger.warn("loopback IPC: malformed message ({}), skipping", e.what());
            continue;
        }
    }

    notifier.remove_listener(listener);
    if (state != State::closed) close_fd(conn.write_fd);
    close_fd(conn.read_fd);
}

#ifdef __APPLE__
void serve_loopback_conn(int write_fd, int read_fd, int stop_fd)
{
    run_loopback_conn({ write_fd, read_fd, stop_fd });
}
#else
void register_loopback_conn(fd_t write_fd, fd_t read_fd)
{
    // On Windows the CreateProcess hook must return before the Helper can drain the pipe (#947).
    std::thread(run_loopback_conn, LoopbackConn{ write_fd, read_fd }).detach();
}
#endif
