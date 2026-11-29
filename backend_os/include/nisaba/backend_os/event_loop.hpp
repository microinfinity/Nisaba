#pragma once
/// @file event_loop.hpp
/// @brief Sovereign Cross-Platform Event Loop & Multiplexed Context for nisaba::backend_os.
///
/// Implements a priority-ordered, 4-phase (prepare -> query/poll -> check -> dispatch)
/// multiplexed event architecture supporting timers, I/O descriptors/handles, idle tasks,
/// cross-thread wakeups, composite child sources, and nested re-entrant loops.
/// Zero third-party dependencies — pure C++20 over native OS primitives.

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace nisaba::backend_os {

// -----------------------------------------------------------------------------
// I/O Condition Flags & Cross-Platform Poll Descriptor
// -----------------------------------------------------------------------------

enum class IoCondition : uint16_t {
    None = 0,
    In   = 0x0001, ///< Data available to read
    Pri  = 0x0002, ///< Urgent / out-of-band data available
    Out  = 0x0004, ///< Ready for writing without blocking
    Err  = 0x0008, ///< Error condition on descriptor
    Hup  = 0x0010, ///< Hang up / peer closed connection
    Nval = 0x0020  ///< Invalid descriptor
};

constexpr IoCondition operator|(IoCondition a, IoCondition b) noexcept {
    return static_cast<IoCondition>(static_cast<uint16_t>(a) | static_cast<uint16_t>(b));
}
constexpr IoCondition operator&(IoCondition a, IoCondition b) noexcept {
    return static_cast<IoCondition>(static_cast<uint16_t>(a) & static_cast<uint16_t>(b));
}
constexpr bool has_condition(IoCondition mask, IoCondition flag) noexcept {
    return (static_cast<uint16_t>(mask) & static_cast<uint16_t>(flag)) != 0;
}

/// Cross-platform poll descriptor (POSIX fd on Unix, HANDLE on Win32).
struct PollRecord {
    intptr_t fd{-1};
    uint16_t events{0};
    uint16_t revents{0};
};

/// Custom poll function signature matching native OS wait semantics.
/// Returns number of ready descriptors, 0 on timeout, or -1 on error.
using PollFunction = std::function<int(PollRecord* fds, size_t nfds, int timeout_ms)>;

// -----------------------------------------------------------------------------
// Standard Priority Lanes (lower numeric value = higher priority)
// -----------------------------------------------------------------------------

struct EventPriority {
    static constexpr int High        = -100; ///< Urgent OS/input/wakeup events
    static constexpr int Default     =    0; ///< Timers, display server events, IPC
    static constexpr int HighIdle    =  100; ///< Layout / resize / frame render
    static constexpr int DefaultIdle =  200; ///< Deferred UI / background idle work
    static constexpr int Low         =  300; ///< Low-priority housekeeping
};

/// Return convention for event callbacks.
struct DispatchControl {
    static constexpr bool Continue = true;  ///< Keep source attached
    static constexpr bool Remove   = false; ///< Detach and destroy source
};

class EventContext;
class EventLoop;

// -----------------------------------------------------------------------------
// EventSource — Extensible Base Class for All Event Sources
// -----------------------------------------------------------------------------

class EventSource : public std::enable_shared_from_this<EventSource> {
public:
    EventSource() = default;
    virtual ~EventSource();

    EventSource(const EventSource&) = delete;
    EventSource& operator=(const EventSource&) = delete;

    // ── 4-Phase Event Lifecycle Hooks ────────────────────────────────────────
    /// Called before polling. Return true if ready to dispatch immediately.
    /// Set out_timeout_ms >= 0 to bound the poll wait (-1 = no bound).
    virtual bool prepare(int64_t now_us, int& out_timeout_ms) {
        (void)now_us;
        out_timeout_ms = -1;
        return false;
    }

    /// Called after polling. Return true if the source is now ready to dispatch.
    virtual bool check(int64_t now_us) {
        (void)now_us;
        return false;
    }

    /// Called to execute the source's action. Return true to stay attached, false to remove.
    virtual bool dispatch() = 0;

    // ── Lifecycle & Metadata ─────────────────────────────────────────────────
    [[nodiscard]] uint32_t id() const noexcept { return id_; }
    [[nodiscard]] int priority() const noexcept { return priority_; }
    void set_priority(int prio);

    [[nodiscard]] bool can_recurse() const noexcept { return can_recurse_; }
    void set_can_recurse(bool recurse) noexcept { can_recurse_ = recurse; }

    [[nodiscard]] bool is_destroyed() const noexcept { return destroyed_.load(std::memory_order_acquire); }
    void destroy();

    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    void set_name(std::string n) { name_ = std::move(n); }

    /// Monotonic microsecond deadline (-1 = unset). When reached, the source dispatches automatically.
    [[nodiscard]] int64_t ready_time_us() const noexcept { return ready_time_us_; }
    void set_ready_time_us(int64_t time_us);

    /// Cached monotonic timestamp (microseconds) of the current context iteration.
    [[nodiscard]] int64_t context_time_us() const noexcept;

    /// Attach or detach a PollRecord monitored during the context's wait phase.
    void add_poll(PollRecord* record);
    void remove_poll(PollRecord* record);

    /// Composite child sources (wakes parent when child is ready).
    void add_child_source(std::shared_ptr<EventSource> child);
    void remove_child_source(const std::shared_ptr<EventSource>& child);

    [[nodiscard]] EventContext* context() const noexcept { return context_; }

protected:
    friend class EventContext;

    uint32_t id_{0};
    int priority_{EventPriority::Default};
    bool can_recurse_{false};
    bool dispatching_{false};
    bool ready_{false};
    int64_t ready_time_us_{-1};
    std::atomic<bool> destroyed_{false};
    std::string name_;
    EventContext* context_{nullptr};
    std::vector<PollRecord*> poll_records_;
    std::vector<std::shared_ptr<EventSource>> children_;
};

// -----------------------------------------------------------------------------
// Standard Built-In Sources (Timeout, Idle, I/O, One-Shot Invoke)
// -----------------------------------------------------------------------------

class TimeoutSource : public EventSource {
public:
    using Callback = std::function<bool()>;
    TimeoutSource(uint32_t interval_ms, Callback cb, bool repeat = true);

    bool prepare(int64_t now_us, int& out_timeout_ms) override;
    bool check(int64_t now_us) override;
    bool dispatch() override;

private:
    uint64_t interval_us_{0};
    int64_t expiration_us_{0};
    bool repeat_{true};
    Callback callback_;
};

class IdleSource : public EventSource {
public:
    using Callback = std::function<bool()>;
    explicit IdleSource(Callback cb);

    bool prepare(int64_t now_us, int& out_timeout_ms) override;
    bool check(int64_t now_us) override;
    bool dispatch() override;

private:
    Callback callback_;
};

class IoSource : public EventSource {
public:
    using Callback = std::function<bool(intptr_t fd, IoCondition revents)>;
    IoSource(intptr_t fd, IoCondition events, Callback cb);
    ~IoSource() override;

    void set_events(IoCondition events);
    [[nodiscard]] IoCondition revents() const noexcept { return static_cast<IoCondition>(record_.revents); }

    bool prepare(int64_t now_us, int& out_timeout_ms) override;
    bool check(int64_t now_us) override;
    bool dispatch() override;

private:
    PollRecord record_{};
    Callback callback_;
};

// -----------------------------------------------------------------------------
// EventContext — Thread-Safe Multiplexed Event Context
// -----------------------------------------------------------------------------

class EventContext : public std::enable_shared_from_this<EventContext> {
public:
    static std::shared_ptr<EventContext> create();
    static std::shared_ptr<EventContext> global_default();

    /// Thread-local default context stack (supports per-thread event loops).
    static void push_thread_default(std::shared_ptr<EventContext> ctx);
    static void pop_thread_default(const std::shared_ptr<EventContext>& ctx);
    static std::shared_ptr<EventContext> thread_default();

    /// Re-entrancy depth & currently dispatching source on the calling thread.
    static int current_depth() noexcept;
    static EventSource* current_source() noexcept;

    /// High-resolution monotonic clock in microseconds.
    static int64_t monotonic_time_us() noexcept;

    /// Native cross-platform poll implementation (POSIX poll / Win32 MsgWaitForMultipleObjectsEx).
    static int native_poll(PollRecord* fds, size_t nfds, int timeout_ms);

    ~EventContext();

    EventContext(const EventContext&) = delete;
    EventContext& operator=(const EventContext&) = delete;

    // ── Ownership & Cross-Thread Wakeup ──────────────────────────────────────
    bool acquire();
    void release();
    [[nodiscard]] bool is_owner() const noexcept;
    void wakeup();

    // ── Source Management (Thread-Safe) ──────────────────────────────────────
    uint32_t attach(std::shared_ptr<EventSource> source);
    bool remove(uint32_t source_id);
    [[nodiscard]] std::shared_ptr<EventSource> find_source(uint32_t source_id) const;

    // ── Convenience Source Helpers (Thread-Safe) ─────────────────────────────
    uint32_t add_timeout(uint32_t interval_ms, TimeoutSource::Callback cb,
                         int priority = EventPriority::Default);
    uint32_t add_timeout_once(uint32_t delay_ms, std::function<void()> cb,
                              int priority = EventPriority::Default);
    uint32_t add_idle(IdleSource::Callback cb,
                      int priority = EventPriority::DefaultIdle);
    uint32_t add_io(intptr_t fd, IoCondition events, IoSource::Callback cb,
                    int priority = EventPriority::Default);

    /// Thread-safe one-shot dispatch on this context's owning thread + immediate wakeup.
    uint32_t invoke(std::function<void()> fn, int priority = EventPriority::Default);

    // ── High-Level Iteration ─────────────────────────────────────────────────
    /// Runs one complete prepare -> query -> poll -> check -> dispatch iteration.
    /// Returns true if at least one source was dispatched.
    bool iteration(bool may_block);

    /// Non-blocking check whether any source is ready to dispatch.
    [[nodiscard]] bool pending();

    // ── Low-Level 4-Phase API (for custom loop integration) ──────────────────
    bool prepare(int& out_max_priority);
    int query(int max_priority, int& out_timeout_ms, std::vector<PollRecord>& out_fds);
    bool check(int max_priority, const std::vector<PollRecord>& fds);
    void dispatch();

    void set_poll_func(PollFunction fn);
    [[nodiscard]] int64_t cached_time_us() const noexcept { return cached_time_us_; }

private:
    friend class EventSource;

    EventContext();

    struct WakeupImpl;
    void add_poll_locked(PollRecord* record, int priority);
    void remove_poll_locked(PollRecord* record);
    void remove_source_locked(EventSource* src);
    void sort_sources_locked();

    mutable std::mutex mutex_;
    std::unique_ptr<WakeupImpl> wakeup_;
    PollRecord wakeup_poll_{};

    // Context ownership (recursive for nested modal loops on the same thread)
    std::thread::id owner_thread_{};
    int owner_count_{0};

    uint32_t next_source_id_{1};
    bool sources_dirty_{false};
    int64_t cached_time_us_{0};
    int prepared_timeout_ms_{-1};

    std::vector<std::shared_ptr<EventSource>> sources_;
    std::vector<std::shared_ptr<EventSource>> pending_dispatch_;

    struct ContextPollEntry {
        PollRecord* record{nullptr};
        int priority{EventPriority::Default};
    };
    std::vector<ContextPollEntry> poll_entries_;

    PollFunction poll_func_;
};

// -----------------------------------------------------------------------------
// ScopedThreadContext — RAII Guard for Thread-Default EventContext
// -----------------------------------------------------------------------------

class ScopedThreadContext {
public:
    explicit ScopedThreadContext(std::shared_ptr<EventContext> ctx)
        : ctx_(std::move(ctx)) {
        EventContext::push_thread_default(ctx_);
    }
    ~ScopedThreadContext() {
        EventContext::pop_thread_default(ctx_);
    }
    ScopedThreadContext(const ScopedThreadContext&) = delete;
    ScopedThreadContext& operator=(const ScopedThreadContext&) = delete;

private:
    std::shared_ptr<EventContext> ctx_;
};

// -----------------------------------------------------------------------------
// EventLoop — Run/Quit Controller Bound to an EventContext
// -----------------------------------------------------------------------------

class EventLoop {
public:
    explicit EventLoop(std::shared_ptr<EventContext> context = nullptr);
    ~EventLoop() = default;

    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    /// Blocks executing context iterations until quit() is called.
    void run();

    /// Signals run() to exit and wakes up the underlying context immediately.
    void quit();

    [[nodiscard]] bool is_running() const noexcept { return running_.load(std::memory_order_acquire); }
    [[nodiscard]] const std::shared_ptr<EventContext>& context() const noexcept { return context_; }

private:
    std::shared_ptr<EventContext> context_;
    std::atomic<bool> running_{false};
};

} // namespace nisaba::backend_os

