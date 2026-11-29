/// @file event_loop.cpp
/// @brief Sovereign Cross-Platform Event Loop & Multiplexed Context implementation.

#include "nisaba/backend_os/event_loop.hpp"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cerrno>
#include <cstring>

#if defined(_WIN32)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   include <windows.h>
#elif defined(__linux__)
#   include <fcntl.h>
#   include <poll.h>
#   include <sys/eventfd.h>
#   include <unistd.h>
#elif !defined(__EMSCRIPTEN__)
#   include <fcntl.h>
#   include <poll.h>
#   include <unistd.h>
#endif

namespace nisaba::backend_os {

namespace {

// Thread-local dispatch depth, active source, and thread-default context stack
thread_local int t_dispatch_depth = 0;
thread_local EventSource* t_current_source = nullptr;
thread_local std::vector<std::shared_ptr<EventContext>> t_context_stack;

int merge_timeout_ms(int a, int b) noexcept {
    if (a < 0) return b;
    if (b < 0) return a;
    return std::min(a, b);
}

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
short to_posix_events(uint16_t mask) noexcept {
    short out = 0;
    if (mask & static_cast<uint16_t>(IoCondition::In))   out |= POLLIN;
    if (mask & static_cast<uint16_t>(IoCondition::Pri))  out |= POLLPRI;
    if (mask & static_cast<uint16_t>(IoCondition::Out))  out |= POLLOUT;
    if (mask & static_cast<uint16_t>(IoCondition::Err))  out |= POLLERR;
    if (mask & static_cast<uint16_t>(IoCondition::Hup))  out |= POLLHUP;
    if (mask & static_cast<uint16_t>(IoCondition::Nval)) out |= POLLNVAL;
    return out;
}

uint16_t from_posix_events(short revents) noexcept {
    uint16_t out = 0;
    if (revents & POLLIN)   out |= static_cast<uint16_t>(IoCondition::In);
    if (revents & POLLPRI)  out |= static_cast<uint16_t>(IoCondition::Pri);
    if (revents & POLLOUT)  out |= static_cast<uint16_t>(IoCondition::Out);
    if (revents & POLLERR)  out |= static_cast<uint16_t>(IoCondition::Err);
    if (revents & POLLHUP)  out |= static_cast<uint16_t>(IoCondition::Hup);
    if (revents & POLLNVAL) out |= static_cast<uint16_t>(IoCondition::Nval);
    return out;
}
#endif

} // namespace

// =============================================================================
// Cross-Platform Wakeup Primitive
// =============================================================================

struct EventContext::WakeupImpl {
#if defined(_WIN32)
    HANDLE event_handle{nullptr};

    WakeupImpl() {
        event_handle = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }
    ~WakeupImpl() {
        if (event_handle) ::CloseHandle(event_handle);
    }
    PollRecord poll_record() const noexcept {
        return PollRecord{reinterpret_cast<intptr_t>(event_handle),
                          static_cast<uint16_t>(IoCondition::In), 0};
    }
    void signal() noexcept {
        if (event_handle) ::SetEvent(event_handle);
    }
    void acknowledge() noexcept {
        if (event_handle) ::ResetEvent(event_handle);
    }
#elif defined(__linux__)
    int efd{-1};

    WakeupImpl() {
        efd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    }
    ~WakeupImpl() {
        if (efd >= 0) ::close(efd);
    }
    PollRecord poll_record() const noexcept {
        return PollRecord{static_cast<intptr_t>(efd),
                          static_cast<uint16_t>(IoCondition::In), 0};
    }
    void signal() noexcept {
        if (efd < 0) return;
        const uint64_t one = 1;
        ssize_t r = ::write(efd, &one, sizeof(one));
        (void)r;
    }
    void acknowledge() noexcept {
        if (efd < 0) return;
        uint64_t val = 0;
        while (::read(efd, &val, sizeof(val)) > 0) {}
    }
#elif !defined(__EMSCRIPTEN__)
    int fds[2]{-1, -1};

    WakeupImpl() {
        if (::pipe(fds) == 0) {
            for (int i = 0; i < 2; ++i) {
                int fl = ::fcntl(fds[i], F_GETFL, 0);
                if (fl >= 0) ::fcntl(fds[i], F_SETFL, fl | O_NONBLOCK);
                int fdfl = ::fcntl(fds[i], F_GETFD, 0);
                if (fdfl >= 0) ::fcntl(fds[i], F_SETFD, fdfl | FD_CLOEXEC);
            }
        }
    }
    ~WakeupImpl() {
        if (fds[0] >= 0) ::close(fds[0]);
        if (fds[1] >= 0) ::close(fds[1]);
    }
    PollRecord poll_record() const noexcept {
        return PollRecord{static_cast<intptr_t>(fds[0]),
                          static_cast<uint16_t>(IoCondition::In), 0};
    }
    void signal() noexcept {
        if (fds[1] < 0) return;
        const uint8_t b = 1;
        ssize_t r = ::write(fds[1], &b, 1);
        (void)r;
    }
    void acknowledge() noexcept {
        if (fds[0] < 0) return;
        uint8_t buf[64];
        while (::read(fds[0], buf, sizeof(buf)) > 0) {}
    }
#else
    PollRecord poll_record() const noexcept { return PollRecord{-1, 0, 0}; }
    void signal() noexcept {}
    void acknowledge() noexcept {}
#endif
};

// =============================================================================
// EventSource
// =============================================================================

EventSource::~EventSource() = default;

void EventSource::set_priority(int prio) {
    if (context_) {
        std::lock_guard<std::mutex> lk(context_->mutex_);
        if (priority_ == prio) return;
        priority_ = prio;
        context_->sources_dirty_ = true;
        for (auto* rec : poll_records_) {
            for (auto& pe : context_->poll_entries_) {
                if (pe.record == rec) pe.priority = prio;
            }
        }
    } else {
        priority_ = prio;
    }
}

void EventSource::destroy() {
    if (destroyed_.exchange(true, std::memory_order_acq_rel)) return;
    if (context_) {
        EventContext* ctx = context_;
        std::lock_guard<std::mutex> lk(ctx->mutex_);
        ctx->remove_source_locked(this);
        ctx->wakeup_->signal();
    }
    for (auto& child : children_) {
        if (child) child->destroy();
    }
    children_.clear();
}

void EventSource::set_ready_time_us(int64_t time_us) {
    if (context_) {
        std::lock_guard<std::mutex> lk(context_->mutex_);
        if (ready_time_us_ == time_us) return;
        ready_time_us_ = time_us;
        context_->wakeup_->signal();
    } else {
        ready_time_us_ = time_us;
    }
}

int64_t EventSource::context_time_us() const noexcept {
    if (context_) {
        int64_t t = context_->cached_time_us();
        if (t > 0) return t;
    }
    return EventContext::monotonic_time_us();
}

void EventSource::add_poll(PollRecord* record) {
    if (!record) return;
    if (context_) {
        std::lock_guard<std::mutex> lk(context_->mutex_);
        if (std::find(poll_records_.begin(), poll_records_.end(), record) == poll_records_.end()) {
            poll_records_.push_back(record);
            context_->add_poll_locked(record, priority_);
            context_->wakeup_->signal();
        }
    } else {
        if (std::find(poll_records_.begin(), poll_records_.end(), record) == poll_records_.end()) {
            poll_records_.push_back(record);
        }
    }
}

void EventSource::remove_poll(PollRecord* record) {
    if (!record) return;
    if (context_) {
        std::lock_guard<std::mutex> lk(context_->mutex_);
        auto it = std::find(poll_records_.begin(), poll_records_.end(), record);
        if (it != poll_records_.end()) {
            poll_records_.erase(it);
            context_->remove_poll_locked(record);
            context_->wakeup_->signal();
        }
    } else {
        poll_records_.erase(std::remove(poll_records_.begin(), poll_records_.end(), record),
                            poll_records_.end());
    }
}

void EventSource::add_child_source(std::shared_ptr<EventSource> child) {
    if (!child || child.get() == this) return;
    if (context_) {
        std::lock_guard<std::mutex> lk(context_->mutex_);
        children_.push_back(child);
        for (auto* rec : child->poll_records_) {
            context_->add_poll_locked(rec, priority_);
        }
        context_->wakeup_->signal();
    } else {
        children_.push_back(std::move(child));
    }
}

void EventSource::remove_child_source(const std::shared_ptr<EventSource>& child) {
    if (!child) return;
    if (context_) {
        std::lock_guard<std::mutex> lk(context_->mutex_);
        auto it = std::find(children_.begin(), children_.end(), child);
        if (it != children_.end()) {
            for (auto* rec : (*it)->poll_records_) {
                context_->remove_poll_locked(rec);
            }
            children_.erase(it);
            context_->wakeup_->signal();
        }
    } else {
        children_.erase(std::remove(children_.begin(), children_.end(), child), children_.end());
    }
}

// =============================================================================
// Standard Built-In Sources
// =============================================================================

TimeoutSource::TimeoutSource(uint32_t interval_ms, Callback cb, bool repeat)
    : interval_us_(static_cast<uint64_t>(interval_ms) * 1000ULL),
      expiration_us_(EventContext::monotonic_time_us() + static_cast<int64_t>(interval_us_)),
      repeat_(repeat),
      callback_(std::move(cb)) {
    name_ = "timeout";
}

bool TimeoutSource::prepare(int64_t now_us, int& out_timeout_ms) {
    const int64_t remaining_us = expiration_us_ - now_us;
    if (remaining_us <= 0) {
        out_timeout_ms = 0;
        return true;
    }
    const int64_t ms = (remaining_us + 999) / 1000;
    out_timeout_ms = (ms > INT_MAX) ? INT_MAX : static_cast<int>(ms);
    return false;
}

bool TimeoutSource::check(int64_t now_us) {
    return now_us >= expiration_us_;
}

bool TimeoutSource::dispatch() {
    bool keep = false;
    if (callback_) {
        keep = callback_();
    }
    if (!keep || !repeat_) {
        return DispatchControl::Remove;
    }
    const int64_t now_us = context_time_us();
    expiration_us_ = now_us + static_cast<int64_t>(interval_us_);
    return DispatchControl::Continue;
}

IdleSource::IdleSource(Callback cb)
    : callback_(std::move(cb)) {
    priority_ = EventPriority::DefaultIdle;
    name_ = "idle";
}

bool IdleSource::prepare(int64_t /*now_us*/, int& out_timeout_ms) {
    out_timeout_ms = 0;
    return true;
}

bool IdleSource::check(int64_t /*now_us*/) {
    return true;
}

bool IdleSource::dispatch() {
    return callback_ ? callback_() : DispatchControl::Remove;
}

IoSource::IoSource(intptr_t fd, IoCondition events, Callback cb)
    : callback_(std::move(cb)) {
    record_.fd = fd;
    record_.events = static_cast<uint16_t>(events);
    record_.revents = 0;
    name_ = "io";
    add_poll(&record_);
}

IoSource::~IoSource() {
    remove_poll(&record_);
}

void IoSource::set_events(IoCondition events) {
    record_.events = static_cast<uint16_t>(events);
    if (context_) context_->wakeup();
}

bool IoSource::prepare(int64_t /*now_us*/, int& out_timeout_ms) {
    out_timeout_ms = -1;
    return false;
}

bool IoSource::check(int64_t /*now_us*/) {
    return record_.revents != 0;
}

bool IoSource::dispatch() {
    const IoCondition rev = static_cast<IoCondition>(record_.revents);
    record_.revents = 0;
    return callback_ ? callback_(record_.fd, rev) : DispatchControl::Remove;
}

// =============================================================================
// EventContext
// =============================================================================

EventContext::EventContext()
    : wakeup_(std::make_unique<WakeupImpl>()),
      poll_func_(EventContext::native_poll) {
    wakeup_poll_ = wakeup_->poll_record();
    if (wakeup_poll_.fd >= 0) {
        poll_entries_.push_back(ContextPollEntry{&wakeup_poll_, EventPriority::High});
    }
}

EventContext::~EventContext() {
    std::lock_guard<std::mutex> lk(mutex_);
    for (auto& src : sources_) {
        if (src) {
            src->context_ = nullptr;
            src->destroyed_.store(true, std::memory_order_release);
        }
    }
    sources_.clear();
    pending_dispatch_.clear();
    poll_entries_.clear();
}

std::shared_ptr<EventContext> EventContext::create() {
    return std::shared_ptr<EventContext>(new EventContext());
}

std::shared_ptr<EventContext> EventContext::global_default() {
    static std::mutex s_mu;
    static std::shared_ptr<EventContext> s_default;
    std::lock_guard<std::mutex> lk(s_mu);
    if (!s_default) {
        s_default = create();
    }
    return s_default;
}

void EventContext::push_thread_default(std::shared_ptr<EventContext> ctx) {
    t_context_stack.push_back(std::move(ctx));
}

void EventContext::pop_thread_default(const std::shared_ptr<EventContext>& ctx) {
    if (!t_context_stack.empty() && t_context_stack.back() == ctx) {
        t_context_stack.pop_back();
    } else {
        auto it = std::find(t_context_stack.rbegin(), t_context_stack.rend(), ctx);
        if (it != t_context_stack.rend()) {
            t_context_stack.erase(std::next(it).base());
        }
    }
}

std::shared_ptr<EventContext> EventContext::thread_default() {
    if (!t_context_stack.empty() && t_context_stack.back()) {
        return t_context_stack.back();
    }
    return global_default();
}

int EventContext::current_depth() noexcept {
    return t_dispatch_depth;
}

EventSource* EventContext::current_source() noexcept {
    return t_current_source;
}

int64_t EventContext::monotonic_time_us() noexcept {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

int EventContext::native_poll(PollRecord* fds, size_t nfds, int timeout_ms) {
#if defined(_WIN32)
    DWORD wait_ms = (timeout_ms < 0) ? INFINITE : static_cast<DWORD>(timeout_ms);
    if (nfds == 0) {
        DWORD res = ::MsgWaitForMultipleObjectsEx(0, nullptr, wait_ms, QS_ALLINPUT, MWMO_ALERTABLE);
        return (res == WAIT_OBJECT_0) ? 1 : 0;
    }
    std::vector<HANDLE> handles;
    handles.reserve(nfds);
    for (size_t i = 0; i < nfds; ++i) {
        fds[i].revents = 0;
        if (fds[i].fd != 0 && fds[i].fd != -1) {
            handles.push_back(reinterpret_cast<HANDLE>(fds[i].fd));
        }
    }
    DWORD count = static_cast<DWORD>(std::min<size_t>(handles.size(), MAXIMUM_WAIT_OBJECTS - 1));
    DWORD res = ::MsgWaitForMultipleObjectsEx(
        count, handles.empty() ? nullptr : handles.data(), wait_ms, QS_ALLINPUT, MWMO_ALERTABLE);
    if (res >= WAIT_OBJECT_0 && res < WAIT_OBJECT_0 + count) {
        HANDLE signaled = handles[res - WAIT_OBJECT_0];
        for (size_t i = 0; i < nfds; ++i) {
            if (reinterpret_cast<HANDLE>(fds[i].fd) == signaled) {
                fds[i].revents = fds[i].events;
                return 1;
            }
        }
    }
    return 0;
#elif defined(__EMSCRIPTEN__)
    (void)fds; (void)nfds; (void)timeout_ms;
    return 0;
#else
    if (nfds == 0) {
        int r = ::poll(nullptr, 0, timeout_ms);
        return (r < 0 && errno == EINTR) ? 0 : r;
    }
    std::vector<struct pollfd> pfds(nfds);
    for (size_t i = 0; i < nfds; ++i) {
        pfds[i].fd = static_cast<int>(fds[i].fd);
        pfds[i].events = to_posix_events(fds[i].events);
        pfds[i].revents = 0;
    }
    int r = ::poll(pfds.data(), static_cast<nfds_t>(nfds), timeout_ms);
    if (r < 0) {
        return (errno == EINTR) ? 0 : -1;
    }
    for (size_t i = 0; i < nfds; ++i) {
        fds[i].revents = from_posix_events(pfds[i].revents);
    }
    return r;
#endif
}

bool EventContext::acquire() {
    std::lock_guard<std::mutex> lk(mutex_);
    const auto self = std::this_thread::get_id();
    if (owner_count_ == 0 || owner_thread_ == self) {
        owner_thread_ = self;
        ++owner_count_;
        return true;
    }
    return false;
}

void EventContext::release() {
    std::lock_guard<std::mutex> lk(mutex_);
    if (owner_count_ > 0 && owner_thread_ == std::this_thread::get_id()) {
        --owner_count_;
        if (owner_count_ == 0) {
            owner_thread_ = std::thread::id{};
        }
    }
}

bool EventContext::is_owner() const noexcept {
    std::lock_guard<std::mutex> lk(mutex_);
    return owner_count_ > 0 && owner_thread_ == std::this_thread::get_id();
}

void EventContext::wakeup() {
    wakeup_->signal();
}

void EventContext::add_poll_locked(PollRecord* record, int priority) {
    if (!record) return;
    for (auto& pe : poll_entries_) {
        if (pe.record == record) {
            pe.priority = priority;
            return;
        }
    }
    poll_entries_.push_back(ContextPollEntry{record, priority});
}

void EventContext::remove_poll_locked(PollRecord* record) {
    poll_entries_.erase(
        std::remove_if(poll_entries_.begin(), poll_entries_.end(),
                       [record](const ContextPollEntry& e) { return e.record == record; }),
        poll_entries_.end());
}

void EventContext::remove_source_locked(EventSource* src) {
    if (!src) return;
    for (auto* rec : src->poll_records_) {
        remove_poll_locked(rec);
    }
    for (auto& child : src->children_) {
        if (child) {
            for (auto* rec : child->poll_records_) {
                remove_poll_locked(rec);
            }
        }
    }
    src->context_ = nullptr;
    sources_.erase(
        std::remove_if(sources_.begin(), sources_.end(),
                       [src](const std::shared_ptr<EventSource>& s) { return s.get() == src; }),
        sources_.end());
}

void EventContext::sort_sources_locked() {
    if (!sources_dirty_) return;
    std::stable_sort(sources_.begin(), sources_.end(),
                     [](const std::shared_ptr<EventSource>& a, const std::shared_ptr<EventSource>& b) {
                         return a->priority_ < b->priority_;
                     });
    sources_dirty_ = false;
}

uint32_t EventContext::attach(std::shared_ptr<EventSource> source) {
    if (!source || source->is_destroyed()) return 0;
    uint32_t assigned_id = 0;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        assigned_id = next_source_id_++;
        if (assigned_id == 0) assigned_id = next_source_id_++;
        source->id_ = assigned_id;
        source->context_ = this;
        for (auto* rec : source->poll_records_) {
            add_poll_locked(rec, source->priority_);
        }
        for (auto& child : source->children_) {
            if (child) {
                for (auto* rec : child->poll_records_) {
                    add_poll_locked(rec, source->priority_);
                }
            }
        }
        sources_.push_back(std::move(source));
        sources_dirty_ = true;
    }
    wakeup();
    return assigned_id;
}

bool EventContext::remove(uint32_t source_id) {
    std::shared_ptr<EventSource> target;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        for (auto& s : sources_) {
            if (s && s->id_ == source_id) {
                target = s;
                break;
            }
        }
    }
    if (!target) return false;
    target->destroy();
    return true;
}

std::shared_ptr<EventSource> EventContext::find_source(uint32_t source_id) const {
    std::lock_guard<std::mutex> lk(mutex_);
    for (const auto& s : sources_) {
        if (s && s->id_ == source_id) return s;
    }
    return nullptr;
}

uint32_t EventContext::add_timeout(uint32_t interval_ms, TimeoutSource::Callback cb, int priority) {
    auto src = std::make_shared<TimeoutSource>(interval_ms, std::move(cb), true);
    src->set_priority(priority);
    return attach(std::move(src));
}

uint32_t EventContext::add_timeout_once(uint32_t delay_ms, std::function<void()> cb, int priority) {
    auto src = std::make_shared<TimeoutSource>(
        delay_ms,
        [fn = std::move(cb)]() {
            if (fn) fn();
            return DispatchControl::Remove;
        },
        false);
    src->set_priority(priority);
    return attach(std::move(src));
}

uint32_t EventContext::add_idle(IdleSource::Callback cb, int priority) {
    auto src = std::make_shared<IdleSource>(std::move(cb));
    src->set_priority(priority);
    return attach(std::move(src));
}

uint32_t EventContext::add_io(intptr_t fd, IoCondition events, IoSource::Callback cb, int priority) {
    auto src = std::make_shared<IoSource>(fd, events, std::move(cb));
    src->set_priority(priority);
    return attach(std::move(src));
}

uint32_t EventContext::invoke(std::function<void()> fn, int priority) {
    auto src = std::make_shared<IdleSource>([f = std::move(fn)]() {
        if (f) f();
        return DispatchControl::Remove;
    });
    src->set_priority(priority);
    src->set_name("invoke");
    return attach(std::move(src));
}

void EventContext::set_poll_func(PollFunction fn) {
    std::lock_guard<std::mutex> lk(mutex_);
    poll_func_ = fn ? std::move(fn) : EventContext::native_poll;
}

// =============================================================================
// 4-Phase Context Iteration (prepare -> query -> poll -> check -> dispatch)
// =============================================================================

bool EventContext::prepare(int& out_max_priority) {
    std::lock_guard<std::mutex> lk(mutex_);
    sort_sources_locked();
    cached_time_us_ = monotonic_time_us();
    pending_dispatch_.clear();

    int n_ready = 0;
    int current_prio = INT_MAX;
    int timeout_ms = -1;

    // Snapshot sources so prepare() hooks cannot invalidate iteration
    auto snapshot = sources_;
    for (auto& src : snapshot) {
        if (!src || src->is_destroyed()) continue;
        if (src->dispatching_ && !src->can_recurse_) continue;

        // If higher-priority sources are already ready, stop scanning lower priorities
        if (n_ready > 0 && src->priority_ > current_prio) {
            break;
        }

        int src_timeout = -1;
        bool ready = src->prepare(cached_time_us_, src_timeout);

        // Ready-time deadline check
        if (src->ready_time_us_ >= 0) {
            int64_t rem_us = src->ready_time_us_ - cached_time_us_;
            if (rem_us <= 0) {
                ready = true;
                src_timeout = 0;
            } else {
                int64_t rem_ms = (rem_us + 999) / 1000;
                int rt_ms = (rem_ms > INT_MAX) ? INT_MAX : static_cast<int>(rem_ms);
                src_timeout = merge_timeout_ms(src_timeout, rt_ms);
            }
        }

        // Composite child sources
        for (auto& child : src->children_) {
            if (!child || child->is_destroyed()) continue;
            int child_to = -1;
            if (child->prepare(cached_time_us_, child_to)) ready = true;
            if (child->ready_time_us_ >= 0) {
                int64_t rem_us = child->ready_time_us_ - cached_time_us_;
                if (rem_us <= 0) {
                    ready = true;
                    child_to = 0;
                } else {
                    int64_t rem_ms = (rem_us + 999) / 1000;
                    int rt_ms = (rem_ms > INT_MAX) ? INT_MAX : static_cast<int>(rem_ms);
                    child_to = merge_timeout_ms(child_to, rt_ms);
                }
            }
            src_timeout = merge_timeout_ms(src_timeout, child_to);
        }

        if (ready) {
            src->ready_ = true;
            pending_dispatch_.push_back(src);
            current_prio = src->priority_;
            ++n_ready;
            timeout_ms = 0;
        } else {
            src->ready_ = false;
            timeout_ms = merge_timeout_ms(timeout_ms, src_timeout);
        }
    }

    prepared_timeout_ms_ = (n_ready > 0) ? 0 : timeout_ms;
    out_max_priority = current_prio;
    return n_ready > 0;
}

int EventContext::query(int max_priority, int& out_timeout_ms, std::vector<PollRecord>& out_fds) {
    std::lock_guard<std::mutex> lk(mutex_);
    out_fds.clear();
    out_fds.reserve(poll_entries_.size());
    for (const auto& pe : poll_entries_) {
        if (!pe.record || pe.record->fd < 0) continue;
        if (pe.priority <= max_priority) {
            PollRecord copy = *pe.record;
            copy.revents = 0;
            out_fds.push_back(copy);
        }
    }
    out_timeout_ms = prepared_timeout_ms_;
    return static_cast<int>(out_fds.size());
}

bool EventContext::check(int max_priority, const std::vector<PollRecord>& fds) {
    std::lock_guard<std::mutex> lk(mutex_);
    cached_time_us_ = monotonic_time_us();

    // Propagate revents back into PollRecord pointers & acknowledge wakeup fd
    size_t idx = 0;
    for (auto& pe : poll_entries_) {
        if (!pe.record || pe.record->fd < 0) continue;
        if (pe.priority <= max_priority) {
            if (idx < fds.size()) {
                pe.record->revents = fds[idx].revents;
                if (pe.record == &wakeup_poll_ && fds[idx].revents != 0) {
                    wakeup_->acknowledge();
                    pe.record->revents = 0;
                }
            }
            ++idx;
        }
    }

    sort_sources_locked();
    int n_ready = static_cast<int>(pending_dispatch_.size());
    int current_prio = pending_dispatch_.empty() ? max_priority : pending_dispatch_.front()->priority_;

    auto snapshot = sources_;
    for (auto& src : snapshot) {
        if (!src || src->is_destroyed()) continue;
        if (src->dispatching_ && !src->can_recurse_) continue;
        if (src->ready_) continue; // Already queued during prepare()
        if (n_ready > 0 && src->priority_ > current_prio) break;
        if (src->priority_ > max_priority) break;

        bool ready = src->check(cached_time_us_);
        if (!ready && src->ready_time_us_ >= 0 && cached_time_us_ >= src->ready_time_us_) {
            ready = true;
        }
        if (!ready) {
            for (auto& child : src->children_) {
                if (!child || child->is_destroyed()) continue;
                if (child->check(cached_time_us_) ||
                    (child->ready_time_us_ >= 0 && cached_time_us_ >= child->ready_time_us_)) {
                    ready = true;
                    break;
                }
            }
        }
        if (ready) {
            src->ready_ = true;
            pending_dispatch_.push_back(src);
            current_prio = src->priority_;
            ++n_ready;
        }
    }

    return !pending_dispatch_.empty();
}

void EventContext::dispatch() {
    std::vector<std::shared_ptr<EventSource>> batch;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        batch.swap(pending_dispatch_);
        for (auto& s : batch) {
            if (s) s->ready_ = false;
        }
    }

    for (auto& src : batch) {
        if (!src || src->is_destroyed()) continue;
        if (src->dispatching_ && !src->can_recurse_) continue;

        EventSource* prev_source = t_current_source;
        t_current_source = src.get();
        ++t_dispatch_depth;
        const bool prev_dispatching = src->dispatching_;
        src->dispatching_ = true;

        // Clear one-shot ready_time before dispatch so callback may reschedule it
        if (src->ready_time_us_ >= 0 && cached_time_us_ >= src->ready_time_us_) {
            src->ready_time_us_ = -1;
        }

        const bool keep = src->dispatch();

        src->dispatching_ = prev_dispatching;
        --t_dispatch_depth;
        t_current_source = prev_source;

        if (!keep) {
            src->destroy();
        }
    }
}

bool EventContext::iteration(bool may_block) {
    if (!acquire()) return false;

    int max_priority = INT_MAX;
    const bool ready_before_poll = prepare(max_priority);

    std::vector<PollRecord> fds;
    int timeout_ms = 0;
    query(max_priority, timeout_ms, fds);

    if (!may_block || ready_before_poll) {
        timeout_ms = 0;
    }

    PollFunction pf;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        pf = poll_func_;
    }
    if (pf && (!fds.empty() || timeout_ms != 0)) {
        pf(fds.empty() ? nullptr : fds.data(), fds.size(), timeout_ms);
    }

    const bool has_ready = check(max_priority, fds);
    if (has_ready) {
        dispatch();
    }

    release();
    return has_ready;
}

bool EventContext::pending() {
    if (!acquire()) return false;
    int max_priority = INT_MAX;
    bool ready = prepare(max_priority);
    if (!ready) {
        std::vector<PollRecord> fds;
        int timeout_ms = 0;
        query(max_priority, timeout_ms, fds);
        PollFunction pf;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            pf = poll_func_;
        }
        if (pf && !fds.empty()) {
            pf(fds.data(), fds.size(), 0);
        }
        ready = check(max_priority, fds);
    }
    {
        std::lock_guard<std::mutex> lk(mutex_);
        for (auto& s : pending_dispatch_) {
            if (s) s->ready_ = false;
        }
        pending_dispatch_.clear();
    }
    release();
    return ready;
}

// =============================================================================
// EventLoop
// =============================================================================

EventLoop::EventLoop(std::shared_ptr<EventContext> context)
    : context_(context ? std::move(context) : EventContext::thread_default()) {}

void EventLoop::run() {
    running_.store(true, std::memory_order_release);
    if (!context_->acquire()) {
        running_.store(false, std::memory_order_release);
        return;
    }
    while (running_.load(std::memory_order_acquire)) {
        context_->iteration(true);
    }
    context_->release();
}

void EventLoop::quit() {
    running_.store(false, std::memory_order_release);
    if (context_) {
        context_->wakeup();
    }
}

} // namespace nisaba::backend_os

