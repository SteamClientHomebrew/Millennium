/**
 * ==================================================
 *   _____ _ _ _             _
 *  |     |_| | |___ ___ ___|_|_ _ _____
 *  | | | | | | | -_|   |   | | | |     |
 *  |_|_|_|_|_|___|_|_|_|_|_|_|___|_|_|_|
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

#pragma once
#include "millennium/thread_pool.h"
#include "millennium/types.h"
#include <nlohmann/json.hpp>
#include <functional>
#include <unordered_map>
#include <shared_mutex>
#include <future>
#include <atomic>
#include <thread>
#include <condition_variable>
#include <deque>
#include <string>
#include <memory>
#include <unordered_set>
#include <optional>
#include <stdexcept>

class cdp_protocol_error : public std::runtime_error
{
  public:
    cdp_protocol_error(const std::string& message, std::optional<int> code, std::string method, std::string target_id, std::string session_id)
        : std::runtime_error(message), code(code), method(std::move(method)), target_id(std::move(target_id)), session_id(std::move(session_id)) {}

    const std::optional<int> code;
    const std::string method;
    const std::string target_id;
    const std::string session_id;
};

class cdp_cancelled : public cdp_protocol_error
{
  public:
    using cdp_protocol_error::cdp_protocol_error;
};

/**
 * thread-safe chrome devtools protocol client wrapper.
 *
 * handles the cdp websocket connection with proper async request/response matching,
 * event callbacks, and backpressure to prevent message loss under load.
 *
 * this took way too long to program.
 */
class cdp_client : public std::enable_shared_from_this<cdp_client>
{
  public:
    using send_fn = std::function<bool(const std::string&)>;
    using event_callback = std::function<void(const json&)>;
    using error_callback = std::function<void(const std::string&, const std::exception&)>;

    explicit cdp_client(send_fn sender);
    ~cdp_client();

    cdp_client(const cdp_client&) = delete;
    cdp_client& operator=(const cdp_client&) = delete;
    cdp_client(cdp_client&&) = delete;
    cdp_client& operator=(cdp_client&&) = delete;

    /**
     * send a cdp command and get a future for the response.
     * uses the shared js context session by default.
     */
    std::future<json> send(const std::string& method, const json& params = json::object(), std::chrono::milliseconds timeout = std::chrono::seconds(30));

    /**
     * send a cdp command with optional session targeting.
     * pass nullopt for sessionId to target the browser itself (not a specific context).
     */
    std::future<json> send_host(const std::string& method, const json& params = json::object(), std::optional<std::string> sessionId = std::nullopt,
                                std::chrono::milliseconds timeout = std::chrono::seconds(30));

    /**
     * subscribe to cdp events by method name.
     * callbacks run on a thread pool, so they won't block message processing.
     * returns a token that can be passed to off() to remove this specific listener.
     * multiple listeners can be registered for the same event.
     */
    int on(const std::string& event, event_callback callback);

    static constexpr const char* caller_context_key = "millenniumCallerContext";

    /** remove a specific event listener by its registration token */
    void off(int token);

    /** remove ALL listeners for an event (use sparingly, prefer token-based removal) */
    void off_all(const std::string& event);

    /**
     * set a handler for internal errors (parsing failures, callback exceptions, etc).
     * useful for logging/debugging without crashing.
     */
    void set_error_handler(error_callback handler);

    /**
     * called by websocket layer when messages arrive.
     * blocks if the incoming queue is full (backpressure).
     */
    void handle_message(const std::string& payload);

    /** gracefully shut down all threads and fail pending requests */
    void shutdown();

    /** set the session id for the shared js context (used by send()) */
    void set_shared_js_session_id(const std::string& sessionId);

    /** get the session id for the shared js context */
    std::string get_shared_js_session_id() const;

    /** block until SharedJSContext session ID is set or the client shuts down */
    void wait_for_shared_js_session();

    bool is_session_active(const std::string& session_id) const;
    bool is_target_active(const std::string& target_id) const;

    /**
     * the live description of an execution context, or nullopt once it's gone. event callbacks run on a pool and can be
     * reordered, this can't: it always reflects every event received so far.
     */
    std::optional<json> get_execution_context(const std::string& session_id, int context_id) const;

    /** check if the client is still running */
    bool is_active() const
    {
        return !m_shutdown.load(std::memory_order_acquire);
    }

  private:
    /** session id for the main js context we're talking to */
    std::condition_variable m_session_cv;
    std::string m_shared_js_session_id;

    /** tracks a cdp command we sent and are waiting for a response to */
    struct async_request
    {
        std::promise<json> promise;
        std::string method;
        std::string target_id;
        std::string session_id;
        std::string child_session_id;
        std::chrono::steady_clock::time_point timestamp;
        std::chrono::milliseconds timeout;
        std::atomic<bool> completed{ false }; // prevents double-completing promises
    };

    send_fn m_sender;
    std::atomic<int> m_next_id{ 1 }; // cdp message ids increment per request
    std::atomic<bool> m_shutdown{ false };

    /** pending requests waiting for responses */
    mutable std::mutex m_requests_mutex;
    std::unordered_map<int, std::shared_ptr<async_request>> m_pending_requests;

    struct session_owner
    {
        std::string target_id;
        std::string parent_session_id;
    };
    std::unordered_map<std::string, session_owner> m_sessions;
    std::unordered_set<std::string> m_closed_targets;
    std::unordered_set<std::string> m_closed_sessions;

    /** the origin a frame's document reported through its default context */
    struct frame_origin
    {
        int default_ctx_id;
        std::string origin;
    };

    /** guards the three context tables below. never held while calling out or taking another lock */
    mutable std::mutex m_contexts_mutex;
    std::unordered_map<std::string, std::unordered_map<int, json>> m_execution_contexts;             // session -> context id -> context
    std::unordered_map<std::string, std::unordered_map<std::string, frame_origin>> m_frame_origins;  // session -> frame id -> origin
    std::unordered_map<std::string, std::unordered_set<int>> m_originless_contexts;                  // session -> isolated contexts CEF gave no origin
    using cancelled_requests = std::vector<std::shared_ptr<async_request>>;
    bool owner_closed_locked(const async_request& request) const;
    bool bind_session_locked(const std::string& session, const std::string& target, const std::string& parent);
    void invalidate_locked(const std::string& target, const std::string& session, cancelled_requests& cancelled);
    std::exception_ptr cancellation_locked(const async_request& request, const std::string& reason, std::optional<int> code = std::nullopt) const;
    static void fail_request(const std::shared_ptr<async_request>& request, std::exception_ptr error);
    void process_lifecycle(const std::string& method, const json& params, const std::string& parent);
    void track_execution_contexts(const std::string& method, json& params, const std::string& session);
    void track_context_created_locked(json& context, int id, const std::string& session);

    /** event subscriptions (e.g., "Page.frameNavigated"). multiple listeners per event */
    struct event_listener
    {
        int token;
        std::shared_ptr<event_callback> callback;
    };
    std::shared_mutex m_events_mutex;
    std::unordered_map<std::string, std::vector<event_listener>> m_event_callbacks;
    std::atomic<int> m_next_event_token{ 1 };
    /** reverse lookup token → event name (for token-based removal) */
    std::unordered_map<int, std::string> m_token_to_event;

    /** optional error callback for non-fatal issues */
    std::mutex m_error_mutex;
    error_callback m_error_handler;

    /** prevents concurrent sends on the transport */
    std::mutex m_send_mutex;

    /** background thread that times out stale requests */
    std::mutex m_cleanup_mutex;
    std::condition_variable m_cleanup_cv;
    std::thread m_cleanup_thread;

    /** incoming message queue with backpressure to prevent dropping messages */
    std::deque<std::string> m_incoming_queue;
    std::mutex m_incoming_mutex;
    std::condition_variable m_incoming_cv;       // wakes worker when messages arrive
    std::condition_variable m_incoming_space_cv; // wakes handle_message() when space opens up
    std::thread m_incoming_worker;
    static constexpr size_t m_incoming_queue_limit = 1000; // blocks at this size instead of dropping

    /** thread pool for running event callbacks without blocking message processing */
    std::shared_ptr<thread_pool> m_callback_pool;

    std::shared_ptr<thread_pool> m_fetch_pool;

    /** runs in m_cleanup_thread, periodically times out old requests */
    void cleanup_loop();
    void cleanup_stale_requests();

    /** safely invoke the error handler if set */
    void invoke_error_handler(const std::string& context, const std::exception& e);

    /** parse and dispatch incoming cdp messages (runs in m_incoming_worker) */
    void process_message(const std::string& payload);
};
