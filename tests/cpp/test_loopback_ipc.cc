#include "instrumentation/loopback_ipc.h"
#include "instrumentation/patch_registry.h"
#include "mep/patch_stream_recorder.h"
#include "mep/patch_update_notifier.h"
#include "millennium/environment.h"
#include "millennium/plugin_ipc.h"
#include <future>
#include <stdexcept>

using json = nlohmann::json;

std::string platform::environment::get(std::string) { return "."; }

int main()
{
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) < 0) return 1;
    const int helper = sockets[1];
    const int capacity = 4096;
    for (int fd : sockets)
        if (setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &capacity, sizeof(capacity)) < 0) return 1;

    auto receive = [&]
    {
        json message;
        if (!plugin_ipc::read_msg(helper, message)) throw std::runtime_error("missing host message");
        return message;
    };
    auto reply = [&](const json& message)
    {
        if (!plugin_ipc::write_msg(helper, message)) throw std::runtime_error("failed to reply");
    };
    const std::string large(128 * 1024, 'x');
    auto publish = [&](const char* find)
    {
        patch_registry_set("test", { { "test", "app.js", find, { { "x", large } } } });
        patch_update_notifier::instance().notify();
    };

    publish("first");
    register_loopback_conn(dup(sockets[0]), sockets[0]);
    if (receive().at("patches")[0].at("find") != "first") return 1;

    // Both frames exceed the socket buffer. The host must read the reply
    // before the Helper can read another list.
    publish("second");
    reply({ { "type", "patch_event" }, { "event_type", "match" }, { "detail", large } });
    const json ready{ { "type", "patch_list_ready" } };
    reply(ready);
    if (receive().at("patches")[0].at("find") != "second") return 1;

    // An event on the same stream tells us the host has processed ready.
    auto acknowledge = [&]
    {
        std::promise<void> idle;
        auto& recorder = mep::patch_stream_recorder::instance();
        const int id = recorder.add_listener("test", [&](const auto&) { idle.set_value(); });
        reply(ready);
        reply({ { "type", "patch_event" }, { "event_type", "url_seen" } });
        idle.get_future().wait();
        recorder.remove_listener(id);
    };
    acknowledge();
    publish("third");
    publish("latest");
    if (receive().at("type") != "patch_list_changed") return 1;
    reply(ready);
    if (receive().at("patches")[0].at("find") != "latest") return 1;

    // An oversized list gets no reply. The next change must still reach this Helper.
    patch_registry_set("test", { { "test", "app.js", "too big", { { "x", std::string(8 * 1024 * 1024, 'x') } } } });
    patch_update_notifier::instance().notify();
    acknowledge();
    publish("recovered");
    if (receive().at("type") != "patch_list_changed") return 1;
    reply(ready);
    if (receive().at("patches")[0].at("find") != "recovered") return 1;

    shutdown(helper, SHUT_WR);
    char byte;
    return read(helper, &byte, 1) == 0 ? 0 : 1;
}
