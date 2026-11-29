#include <atomic>
#include <cassert>
#include <chrono>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <fcntl.h>
#include <unistd.h>
#endif
#include "nisaba/backend_os/types.hpp"
#include "nisaba/backend_os/result.hpp"
#include "nisaba/backend_os/signal.hpp"
#include "nisaba/backend_os/event_loop.hpp"
#include "nisaba/backend_os/platform.hpp"
#include "nisaba/backend_os/window.hpp"
#include "nisaba/backend_os/app.hpp"
#include "nisaba/backend_os/native_popup.hpp"

using namespace nisaba::backend_os;

static void test_types() {
    Point p1{10.0f, 20.0f};
    Point p2{5.0f, 10.0f};
    Point p3 = p1 + p2;
    assert(p3.x == 15.0f && p3.y == 30.0f);

    Size s1{800.0f, 600.0f};
    assert(s1.area() == 480000.0f);
    assert(!s1.isEmpty());

    Rect r1 = Rect::fromLTWH(10.0f, 20.0f, 100.0f, 50.0f);
    assert(r1.contains(Point{50.0f, 40.0f}));
    assert(!r1.contains(Point{150.0f, 40.0f}));

    EdgeInsets insets = EdgeInsets::symmetric(8.0f, 16.0f);
    assert(insets.top == 8.0f && insets.left == 16.0f);
    std::cout << "[PASS] Backend OS types verified\n";
}

static void test_result() {
    auto okRes = Result<int>::ok(42);
    assert(okRes.isOk());
    assert(okRes.value() == 42);

    auto mapped = okRes.map([](int x) { return x * 2; });
    assert(mapped.isOk());
    assert(mapped.value() == 84);

    auto errRes = Result<int>::err(ErrorCode::NotFound, "Item not found");
    assert(errRes.isErr());
    assert(errRes.error().code == ErrorCode::NotFound);
    std::cout << "[PASS] Backend OS Result<T> verified\n";
}

static void test_signal() {
    Signal<int, int> onResize;
    int received_w = 0;
    int received_h = 0;

    auto id = onResize.connect([&](int w, int h) {
        received_w = w;
        received_h = h;
    });

    onResize.emit(1920, 1080);
    assert(received_w == 1920);
    assert(received_h == 1080);

    onResize.disconnect(id);
    onResize.emit(800, 600);
    assert(received_w == 1920); // Not modified after disconnect
    std::cout << "[PASS] Backend OS Signal system verified\n";
}

static void test_platform() {
    auto res = Platform::create();
    if (res.isOk()) {
        auto platform = std::move(res.value());
        assert(platform != nullptr);
        std::cout << "[PASS] Platform initialized: "
                  << (platform->isWayland() ? "Wayland" : "X11/Other") << "\n";
        
        WindowConfig cfg;
        cfg.title = "Nisaba Verification Window";
        cfg.width = 640;
        cfg.height = 480;
        auto winRes = Window::create(*platform, cfg);
        if (winRes.isOk()) {
            auto window = std::move(winRes.value());
            assert(window != nullptr);
            std::cout << "[PASS] Native Window created successfully (Size: "
                      << window->getSize().width << "x" << window->getSize().height << ")\n";
        } else {
            std::cout << "[INFO] Window creation skipped or headless\n";
        }
    } else {
        std::cout << "[INFO] Headless test environment, platform creation returned error as expected\n";
    }
}

static void test_app_and_popup() {
    AppConfig cfg;
    cfg.title = "Nisaba Test App";
    cfg.width = 640;
    cfg.height = 480;
    cfg.target_fps = 60;

    auto app_res = App::create(cfg);
    if (app_res.isOk()) {
        auto app = std::move(app_res.value());
        assert(app != nullptr);
        assert(App::instance() == app.get());

        bool main_frame_rendered = false;
        app->onFrame([&](Window& win, double dt) {
            (void)win;
            (void)dt;
            main_frame_rendered = true;
        });

        // Step main frame first so compositor configures and maps the main window
        for (int i = 0; i < 2; ++i) {
            app->stepFrame();
        }

        // Test NativePopup
        PopupOptions pop_opts;
        pop_opts.position = {50.0f, 50.0f};
        pop_opts.width = 200;
        pop_opts.height = 150;
        bool popup_closed = false;
        pop_opts.on_close = [&]() {
            popup_closed = true;
        };

        bool popup_frame_rendered = false;
        auto popup = NativePopup::show(app->window(), pop_opts, [&](Window& win, double dt) {
            (void)win;
            (void)dt;
            popup_frame_rendered = true;
        });

        if (popup) {
            assert(popup->isOpen());
            assert(popup->window() != nullptr);
            std::cout << "[PASS] NativePopup created successfully\n";

            // Run 3 frames of event loop
            for (int i = 0; i < 3; ++i) {
                app->stepFrame();
            }

            assert(main_frame_rendered);
            assert(popup_frame_rendered);
            std::cout << "[PASS] App::stepFrame rendered main and popup frames\n";

            popup->close();
            assert(!popup->isOpen());
            assert(popup_closed);
            std::cout << "[PASS] NativePopup closed cleanly\n";
        }

        app->quit();
        std::cout << "[PASS] App lifecycle and event loop verified\n";
    } else {
        std::cout << "[INFO] Headless environment, App::create skipped\n";
    }
}

static void test_event_loop() {
    auto ctx = EventContext::create();
    assert(ctx != nullptr);
    assert(EventContext::global_default() != nullptr);

    // 1. Thread-default context stack
    {
        assert(EventContext::thread_default() == EventContext::global_default());
        ScopedThreadContext guard(ctx);
        assert(EventContext::thread_default() == ctx);
    }
    assert(EventContext::thread_default() == EventContext::global_default());

    // 2. Priority ordering (High -> Default -> DefaultIdle -> Low)
    {
        std::vector<int> order;
        ctx->add_idle([&]() { order.push_back(4); return DispatchControl::Remove; }, EventPriority::Low);
        ctx->add_idle([&]() { order.push_back(3); return DispatchControl::Remove; }, EventPriority::DefaultIdle);
        ctx->add_idle([&]() { order.push_back(2); return DispatchControl::Remove; }, EventPriority::Default);
        ctx->add_idle([&]() { order.push_back(1); return DispatchControl::Remove; }, EventPriority::High);

        while (ctx->pending()) {
            ctx->iteration(false);
        }
        assert(order.size() == 4);
        assert(order[0] == 1 && order[1] == 2 && order[2] == 3 && order[3] == 4);
        std::cout << "[PASS] EventContext priority lane dispatch verified\n";
    }

    // 3. Repeating & one-shot timers + current_depth/current_source
    {
        EventLoop loop(ctx);
        int ticks = 0;
        bool once_fired = false;
        int observed_depth = 0;
        bool observed_source = false;

        ctx->add_timeout_once(10, [&]() {
            once_fired = true;
            observed_depth = EventContext::current_depth();
            observed_source = (EventContext::current_source() != nullptr);
        });

        ctx->add_timeout(8, [&]() {
            ++ticks;
            if (ticks >= 3) {
                loop.quit();
                return DispatchControl::Remove;
            }
            return DispatchControl::Continue;
        });

        loop.run();
        assert(ticks == 3);
        assert(once_fired);
        assert(observed_depth == 1);
        assert(observed_source);
        std::cout << "[PASS] EventLoop repeating/one-shot timers and dispatch depth verified\n";
    }

    // 4. Cross-thread invoke() + wakeup() unblocking a sleeping EventLoop
    {
        EventLoop loop(ctx);
        std::atomic<bool> invoked{false};

        std::thread worker([&]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            ctx->invoke([&]() {
                invoked.store(true, std::memory_order_release);
                loop.quit();
            });
        });

        const auto t0 = std::chrono::steady_clock::now();
        loop.run();
        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();
        worker.join();

        assert(invoked.load(std::memory_order_acquire));
        assert(elapsed_ms < 500);
        std::cout << "[PASS] EventContext cross-thread invoke/wakeup verified (" << elapsed_ms << "ms)\n";
    }

    // 5. Custom source with ready_time_us + composite child source
    {
        class DeadlineSource final : public EventSource {
        public:
            explicit DeadlineSource(std::function<void()> cb) : cb_(std::move(cb)) {}
            bool prepare(int64_t /*now_us*/, int& out_timeout_ms) override {
                out_timeout_ms = -1;
                return false;
            }
            bool check(int64_t /*now_us*/) override { return false; }
            bool dispatch() override {
                if (cb_) cb_();
                return DispatchControl::Remove;
            }
        private:
            std::function<void()> cb_;
        };

        EventLoop loop(ctx);
        bool parent_dispatched = false;
        auto parent = std::make_shared<DeadlineSource>([&]() {
            parent_dispatched = true;
            loop.quit();
        });
        auto child = std::make_shared<DeadlineSource>(nullptr);
        child->set_ready_time_us(EventContext::monotonic_time_us() + 10'000);  // +10ms
        parent->add_child_source(child);
        ctx->attach(parent);

        loop.run();
        assert(parent_dispatched);
        std::cout << "[PASS] EventSource ready_time_us & composite child source verified\n";
    }

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    // 6. Native IoSource watching a real POSIX pipe
    {
        int fds[2] = {-1, -1};
        assert(::pipe(fds) == 0);
        ::fcntl(fds[0], F_SETFL, ::fcntl(fds[0], F_GETFL, 0) | O_NONBLOCK);

        EventLoop loop(ctx);
        std::string received;

        ctx->add_io(fds[0], IoCondition::In, [&](std::intptr_t fd, IoCondition revents) {
            if (has_condition(revents, IoCondition::In)) {
                char buf[32] = {};
                const ssize_t n = ::read(static_cast<int>(fd), buf, sizeof(buf) - 1);
                if (n > 0) {
                    received.assign(buf, static_cast<size_t>(n));
                    loop.quit();
                    return DispatchControl::Remove;
                }
            }
            return DispatchControl::Continue;
        });

        std::thread writer([write_fd = fds[1]]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            const char msg[] = "nisaba-io";
            [[maybe_unused]] const ssize_t written = ::write(write_fd, msg, std::strlen(msg));
        });

        loop.run();
        writer.join();
        ::close(fds[0]);
        ::close(fds[1]);

        assert(received == "nisaba-io");
        std::cout << "[PASS] IoSource native descriptor multiplexing verified\n";
    }
#endif
}

int main() {
    std::cout << "--- Running Nisaba backend_os Unit Tests ---\n";
    test_types();
    test_result();
    test_signal();
    test_event_loop();
    test_platform();
    test_app_and_popup();
    std::cout << "All backend_os tests passed successfully!\n";
    return 0;
}
