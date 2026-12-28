#include "millennium/cdp_connector.h"
#include "millennium/millennium_lifecycle.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#ifdef _WIN32
#include <windows.h>
HANDLE g_cdp_pipe_read = INVALID_HANDLE_VALUE;
HANDLE g_cdp_pipe_write = INVALID_HANDLE_VALUE;
void stop_pipe_drain() {}
#else
#include <sys/eventfd.h>
#include <unistd.h>
int g_cdp_pipe_read_fd = -1;
int g_cdp_pipe_write_fd = -1;
int g_cdp_pipe_change_efd = -1;
#endif

std::mutex g_cdp_pipe_mutex;
std::condition_variable g_cdp_pipe_cv;
std::atomic<bool> g_cdp_pipes_ready{ false };
int g_cdp_pipe_generation = 0;

using namespace std::chrono_literals;

namespace
{
/** The web helper's ends of the pipes. */
struct web_helper
{
#ifdef _WIN32
    HANDLE read = nullptr, write = nullptr;
#else
    int read = -1, write = -1;
#endif

    web_helper()
    {
        std::lock_guard<std::mutex> lock(g_cdp_pipe_mutex);
#ifdef _WIN32
        if (!CreatePipe(&read, &g_cdp_pipe_write, nullptr, 0) || !CreatePipe(&g_cdp_pipe_read, &write, nullptr, 0)) std::abort();
#else
        int commands[2], responses[2];
        if (pipe(commands) != 0 || pipe(responses) != 0) std::abort();
        read = commands[0];
        g_cdp_pipe_write_fd = commands[1];
        g_cdp_pipe_read_fd = responses[0];
        write = responses[1];
        if (g_cdp_pipe_change_efd < 0) g_cdp_pipe_change_efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
#endif
        g_cdp_pipe_generation++;
        g_cdp_pipes_ready = true;
    }

    void exit()
    {
#ifdef _WIN32
        CloseHandle(read);
        CloseHandle(write);
#else
        close(read);
        close(write);
#endif
    }
};

int fail(const std::string& message)
{
    std::cerr << "FAIL: " << message << std::endl;
    std::_Exit(1); /** a hung connector can't be joined */
}

void run_connection(bool terminate)
{
    web_helper helper;
    socket_utils connector;
    std::promise<void> connected;

    auto props = std::make_shared<socket_utils::socket_t>();
    props->name = "test";
    props->on_connect = [&](std::shared_ptr<cdp_client>) { connected.set_value(); };

    auto connection = std::async(std::launch::async, [&] { connector.connect_socket(props); });
    if (connected.get_future().wait_for(5s) != std::future_status::ready) fail("never connected");
    if (connection.wait_for(100ms) == std::future_status::ready) fail("disconnected while the web helper was running");

    if (terminate) {
        millennium_lifecycle::get().terminate.notify();
    } else {
        helper.exit();
    }

    if (connection.wait_for(5s) != std::future_status::ready) fail("connect_socket did not return");
    if (connector.pipe_generation != g_cdp_pipe_generation) fail("wrong pipe generation");
}
} // namespace

int main(int argc, char** argv)
{
    const std::string mode = argc == 2 ? argv[1] : "";
    if (mode == "disconnect") {
        /** the web helper can restart more than once */
        for (int i = 0; i < 3; ++i) run_connection(false);
    } else if (mode == "terminate") {
        run_connection(true);
    } else {
        std::cerr << "usage: millennium_cdp_connector_test <disconnect|terminate>\n";
        return 2;
    }
    return 0;
}
