#include "FrameWake.h"
#include "WaylandWindow.h"
#include "presentation-time-server-protocol.h"
#include "xdg-decoration-unstable-v1-server-protocol.h"
#include "xdg-shell-server-protocol.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <gtest/gtest.h>
#include <linux/input-event-codes.h>
#include <memory>
#include <string>
#include <sys/mman.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <wayland-client.h>
#include <wayland-server.h>

namespace {

using react_native_linux::FrameWake;
using react_native_linux::InputEvent;
using react_native_linux::InputEventKind;
using react_native_linux::WaylandWindow;

constexpr std::chrono::milliseconds kShortWait{200};
constexpr std::chrono::seconds kLongWait{10};

template <typename Implementation>
wl_resource* createResource(wl_client* client, const wl_interface* interface, uint32_t id,
                            const Implementation* methods, void* data, int version = 1) {
    auto* resource = wl_resource_create(client, interface, version, id);
    wl_resource_set_implementation(resource, methods, data, nullptr);

    return resource;
}

void destroyResource(wl_client* /*client*/, wl_resource* resource) { wl_resource_destroy(resource); }

/**
 * Only what an xdg-shell window needs to come up, and it sends a frame callback's `done` only when the test asks.
 *
 * Threading: the server thread owns the display once it runs; the test signals it through atomics.
 */
class FakeCompositor final {
public:
    FakeCompositor() {
        int sockets[2];

        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) != 0 || wl_client_create(display_, sockets[0]) == nullptr) {
            std::abort();
        }

        wl_global_create(display_, &wl_compositor_interface, 1, this, bindCompositor);
        wl_global_create(display_, &xdg_wm_base_interface, 1, this, bindWmBase);
        wl_global_create(display_, &zxdg_decoration_manager_v1_interface, 1, this, bindDecorations);
        wl_global_create(display_, &wp_presentation_interface, 1, this, bindPresentation);
        wl_global_create(display_, &wl_seat_interface, react_native_linux::kMinimumSeatVersion, this, bindSeat);
        setenv("WAYLAND_SOCKET", std::to_string(sockets[1]).c_str(), 1);
        server_ = std::thread([this] { serve(); });
    }

    FakeCompositor(const FakeCompositor&) = delete;
    FakeCompositor& operator=(const FakeCompositor&) = delete;

    ~FakeCompositor() {
        isStopping_ = true;
        server_.join();
        wl_display_destroy_clients(display_);
        wl_display_destroy(display_);
    }

    /** Sends `done` for that many of the oldest frame callbacks, including ones the client has since destroyed. */
    void finishFrames(int count) { framesToFinish_ += count; }

    void sendInput() { inputRequested_ = true; }

    void changeDecorationsAndPress() { decorationChangeRequested_ = true; }

private:
    void serve() {
        while (!isStopping_) {
            wl_event_loop_dispatch(wl_display_get_event_loop(display_), 1);

            if (decorationChangeRequested_.exchange(false)) {
                wl_array states{};
                zxdg_toplevel_decoration_v1_send_configure(decoration_, ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE);
                xdg_toplevel_send_configure(toplevel_, 64, 64, &states);
                xdg_surface_send_configure(xdgSurface_, 2);
                wl_pointer_send_button(pointer_, 3, 10, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED);
                wl_pointer_send_frame(pointer_);
            }

            if (inputRequested_.exchange(false)) {
                wl_pointer_send_motion(pointer_, 1, 0, 0);
                wl_pointer_send_button(pointer_, 2, 2, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED);
                wl_pointer_send_button(pointer_, 3, 3, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED);
                wl_pointer_send_frame(pointer_);
                wl_keyboard_send_repeat_info(keyboard_, 1, 0);
                wl_keyboard_send_key(keyboard_, 4, 4, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED);
                wl_pointer_send_motion(pointer_, 5, wl_fixed_from_int(7), 0);
                wl_pointer_send_frame(pointer_);
            }

            while (framesToFinish_ > 0 && !frames_.empty()) {
                wl_callback_send_done(frames_.front(), 0);
                wl_resource_destroy(frames_.front());
                --framesToFinish_;
            }

            wl_display_flush_clients(display_);
        }
    }

    static void bindSeat(wl_client* client, void* data, uint32_t version, uint32_t id) {
        static const struct wl_seat_interface methods {
            .get_pointer =
                [](wl_client* client, wl_resource* seat, uint32_t id) {
                    static const struct wl_pointer_interface methods {
                        .set_cursor = nullptr, .release = destroyResource
                    };
                    auto* compositor = static_cast<FakeCompositor*>(wl_resource_get_user_data(seat));
                    compositor->pointer_ = createResource(client, &wl_pointer_interface, id, &methods, nullptr,
                                                          wl_resource_get_version(seat));
                },
            .get_keyboard =
                [](wl_client* client, wl_resource* seat, uint32_t id) {
                    static const struct wl_keyboard_interface methods {
                        .release = destroyResource
                    };
                    auto* compositor = static_cast<FakeCompositor*>(wl_resource_get_user_data(seat));
                    compositor->keyboard_ = createResource(client, &wl_keyboard_interface, id, &methods, nullptr,
                                                           wl_resource_get_version(seat));
                    constexpr char keymap[] = R"(xkb_keymap {
                        xkb_keycodes { include "evdev" };
                        xkb_types { include "complete" };
                        xkb_compatibility { include "complete" };
                        xkb_symbols { include "pc+us" };
                    };)";
                    const int descriptor = memfd_create("test-keymap", MFD_CLOEXEC);
                    if (write(descriptor, keymap, sizeof(keymap)) != static_cast<ssize_t>(sizeof(keymap))) {
                        std::abort();
                    }
                    wl_keyboard_send_keymap(compositor->keyboard_, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, descriptor,
                                            sizeof(keymap));
                    close(descriptor);
                },
            .get_touch = nullptr, .release = destroyResource
        };

        auto* seat = createResource(client, &wl_seat_interface, id, &methods, data, static_cast<int>(version));
        wl_seat_send_capabilities(seat, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
    }

    static void bindCompositor(wl_client* client, void* data, uint32_t /*version*/, uint32_t id) {
        static const struct wl_compositor_interface methods {
            .create_surface =
                [](wl_client* client, wl_resource* resource, uint32_t id) {
                    createResource(client, &wl_surface_interface, id, &kSurfaceMethods,
                                   wl_resource_get_user_data(resource));
                },
            .create_region = nullptr
        };

        createResource(client, &wl_compositor_interface, id, &methods, data);
    }

    static void bindWmBase(wl_client* client, void* data, uint32_t /*version*/, uint32_t id) {
        static const struct xdg_wm_base_interface methods {
            .destroy = destroyResource, .create_positioner = nullptr,
            .get_xdg_surface =
                [](wl_client* client, wl_resource* resource, uint32_t id, wl_resource* /*surface*/) {
                    auto* compositor = static_cast<FakeCompositor*>(wl_resource_get_user_data(resource));
                    compositor->xdgSurface_ =
                        createResource(client, &xdg_surface_interface, id, &kXdgSurfaceMethods, compositor);
                },
            .pong = nullptr
        };

        createResource(client, &xdg_wm_base_interface, id, &methods, data);
    }

    static void bindDecorations(wl_client* client, void* data, uint32_t /*version*/, uint32_t id) {
        static const struct zxdg_decoration_manager_v1_interface methods {
            .destroy = destroyResource,
            .get_toplevel_decoration = [](wl_client* client, wl_resource* manager, uint32_t id, wl_resource* toplevel) {
                static const struct zxdg_toplevel_decoration_v1_interface methods {
                    .destroy = destroyResource,
                    .set_mode =
                        [](wl_client*, wl_resource* decoration, uint32_t mode) {
                            zxdg_toplevel_decoration_v1_send_configure(decoration, mode);
                            xdg_surface_send_configure(
                                static_cast<FakeCompositor*>(wl_resource_get_user_data(decoration))->xdgSurface_, 1);
                        },
                    .unset_mode = nullptr
                };
                auto* compositor = static_cast<FakeCompositor*>(wl_resource_get_user_data(manager));
                compositor->toplevel_ = toplevel;
                compositor->decoration_ =
                    createResource(client, &zxdg_toplevel_decoration_v1_interface, id, &methods, compositor);
            }
        };

        createResource(client, &zxdg_decoration_manager_v1_interface, id, &methods, data);
    }

    static void bindPresentation(wl_client* client, void* data, uint32_t /*version*/, uint32_t id) {
        static const struct wp_presentation_interface methods {
            .destroy = destroyResource,
            .feedback = [](wl_client* client, wl_resource* resource, wl_resource* /*surface*/, uint32_t id) {
                auto* compositor = static_cast<FakeCompositor*>(wl_resource_get_user_data(resource));
                compositor->feedback_.push_back(wl_resource_create(client, &wp_presentation_feedback_interface, 1, id));
            }
        };

        wp_presentation_send_clock_id(createResource(client, &wp_presentation_interface, id, &methods, data),
                                      CLOCK_MONOTONIC);
    }

    static const struct wl_surface_interface kSurfaceMethods;
    static const struct xdg_surface_interface kXdgSurfaceMethods;
    static const struct xdg_toplevel_interface kToplevelMethods;

    wl_display* display_{wl_display_create()};
    wl_resource* pointer_{};
    wl_resource* keyboard_{};
    wl_resource* xdgSurface_{};
    wl_resource* toplevel_{};
    wl_resource* decoration_{};
    std::atomic<bool> decorationChangeRequested_{false};
    std::atomic<bool> inputRequested_{false};
    std::vector<wl_resource*> frames_;
    std::vector<wl_resource*> feedback_;
    std::atomic<int> framesToFinish_{0};
    std::atomic<bool> isStopping_{false};
    std::thread server_;
};

const struct wl_surface_interface FakeCompositor::kSurfaceMethods {
    .destroy = destroyResource, .attach = nullptr, .damage = nullptr,
    .frame =
        [](wl_client* client, wl_resource* resource, uint32_t id) {
            auto* compositor = static_cast<FakeCompositor*>(wl_resource_get_user_data(resource));
            wl_resource* callback = wl_resource_create(client, &wl_callback_interface, 1, id);

            // A client that disconnects takes its callbacks with it.
            wl_resource_set_implementation(callback, nullptr, compositor, [](wl_resource* destroyed) {
                std::erase(static_cast<FakeCompositor*>(wl_resource_get_user_data(destroyed))->frames_, destroyed);
            });
            compositor->frames_.push_back(callback);
        },
    .set_opaque_region = nullptr, .set_input_region = nullptr,
    .commit =
        [](wl_client* /*client*/, wl_resource* resource) {
            auto& feedback = static_cast<FakeCompositor*>(wl_resource_get_user_data(resource))->feedback_;
            if (feedback.size() == 2) {
                wp_presentation_feedback_send_discarded(feedback.back());
                wl_resource_destroy(feedback.back());
                wp_presentation_feedback_send_presented(feedback.front(), 0, 1, 0, 16'666'667, 0, 1, 0);
                wl_resource_destroy(feedback.front());
                feedback.clear();
            }
        },
    .set_buffer_transform = nullptr, .set_buffer_scale = nullptr, .damage_buffer = nullptr, .offset = nullptr
};

const struct xdg_toplevel_interface FakeCompositor::kToplevelMethods {
    .destroy = destroyResource, .set_parent = nullptr,
    .set_title = [](wl_client* /*client*/, wl_resource* /*resource*/, const char* /*title*/) {},
    .set_app_id = [](wl_client* /*client*/, wl_resource* /*resource*/, const char* /*appId*/) {},
    .show_window_menu = nullptr, .move = nullptr, .resize = nullptr, .set_max_size = nullptr, .set_min_size = nullptr,
    .set_maximized = nullptr, .unset_maximized = nullptr, .set_fullscreen = nullptr, .unset_fullscreen = nullptr,
    .set_minimized = nullptr
};

const struct xdg_surface_interface FakeCompositor::kXdgSurfaceMethods {
    .destroy = destroyResource,
    .get_toplevel =
        [](wl_client* client, wl_resource* /*resource*/, uint32_t id) {
            createResource(client, &xdg_toplevel_interface, id, &kToplevelMethods, nullptr);
        },
    .get_popup = nullptr, .set_window_geometry = nullptr,
    .ack_configure = [](wl_client* /*client*/, wl_resource* /*resource*/, uint32_t /*serial*/) {}
};

class EmptyCommitWaitTest : public ::testing::Test {
protected:
    // The wait WindowMain runs after a commit without a buffer (#1005), and how long it took.
    std::chrono::steady_clock::duration waitOnEmptyCommit(std::chrono::nanoseconds timeout) {
        const int descriptors[]{FrameWake::shared().descriptor()};
        const auto start = std::chrono::steady_clock::now();

        EXPECT_TRUE(window_->waitForRedraw(timeout, std::nullopt, descriptors, [this] {
            FrameWake::shared().drain();

            return hasDamage_.load();
        }));

        return std::chrono::steady_clock::now() - start;
    }

    void commitWithoutBuffer() {
        window_->commitWithoutBuffer();
        ASSERT_GE(wl_display_roundtrip(window_->display()), 0);
    }

    void commitSurface() {
        wl_surface_commit(window_->surface());
        ASSERT_GE(wl_display_roundtrip(window_->display()), 0);
    }

    // What the renderers do for a painted frame: arm its callback, then present, which commits.
    void presentFrame() {
        window_->requestFrameCallback();
        commitSurface();
    }

    void SetUp() override {
        FrameWake::shared().drain();
        window_ = std::make_unique<WaylandWindow>(
            react_native_linux::WindowIdentity{.title = "test", .applicationIdentifier = "test"},
            react_native_linux::WindowSize{.width = 64, .height = 64}, true);
    }

    FakeCompositor compositor_;
    std::unique_ptr<WaylandWindow> window_;
    std::atomic<bool> hasDamage_{false};
};

TEST_F(EmptyCommitWaitTest, OutOfOrderPresentationEventsKeepTheirRequestIds) {
    window_->requestPresentationFeedback();
    const auto first = window_->requestedFeedbackId();
    ASSERT_TRUE(first);
    commitSurface();
    EXPECT_TRUE(window_->takePresentationEvents().empty());
    EXPECT_FALSE(window_->requestedFeedbackId());

    window_->requestPresentationFeedback();
    const auto second = window_->requestedFeedbackId();
    ASSERT_TRUE(second);
    ASSERT_NE(first, second);
    commitSurface();

    const auto events = window_->takePresentationEvents();
    ASSERT_EQ(events.size(), 2U);
    EXPECT_EQ(events[0].feedbackId, *second);
    EXPECT_FALSE(events[0].frame);
    EXPECT_EQ(events[1].feedbackId, *first);
    ASSERT_TRUE(events[1].frame);
    EXPECT_EQ(events[1].frame->presentedNanoseconds, 1'000'000'000U);
    EXPECT_FALSE(window_->requestedFeedbackId());
}

TEST_F(EmptyCommitWaitTest, DeliversButtonsAndKeysWhileThePaintedFrameIsHeld) {
    presentFrame();
    compositor_.sendInput();
    std::vector<InputEvent> delivered;
    EXPECT_TRUE(window_->waitForRedraw(kLongWait, std::nullopt, {}, {}, [&](std::vector<InputEvent> events) {
        EXPECT_FALSE(window_->hasFrameCallbackFired());
        delivered.insert(delivered.end(), events.begin(), events.end());
        if (window_->isKeyHeld()) {
            compositor_.finishFrames(1);
        }
    }));
    EXPECT_TRUE(window_->hasFrameCallbackFired());
    ASSERT_EQ(delivered.size(), 4U);
    EXPECT_EQ(delivered[0].kind, InputEventKind::PointerMotion);
    EXPECT_EQ(delivered[1].kind, InputEventKind::PointerButtonPress);
    EXPECT_EQ(delivered[2].kind, InputEventKind::PointerButtonRelease);
    EXPECT_EQ(delivered[3].kind, InputEventKind::KeyPress);
    EXPECT_FALSE(delivered[3].repeat);
    const auto remaining = window_->takeInputEvents();
    ASSERT_GE(remaining.size(), 2U);
    EXPECT_EQ(remaining.front().kind, InputEventKind::PointerMotion);
    EXPECT_FLOAT_EQ(remaining.front().surfacePoint.x, 7);
    EXPECT_TRUE(remaining.back().repeat);
}

TEST_F(EmptyCommitWaitTest, CloseDuringDeliveryEndsTheWaitBeforeAnotherDispatch) {
    presentFrame();
    window_->injectTouch({.kind = InputEventKind::TouchDown});
    const auto start = std::chrono::steady_clock::now();
    EXPECT_FALSE(window_->waitForRedraw(kLongWait, std::nullopt, {}, {}, [this](auto) { window_->requestClose(); }));
    EXPECT_LT(std::chrono::steady_clock::now() - start, kLongWait);
}

TEST_F(EmptyCommitWaitTest, SameSizeDecorationChangeLeavesThePressForTheNewTitleBar) {
    presentFrame();
    ASSERT_EQ(window_->decorationMode(), react_native_linux::DecorationMode::Server);
    compositor_.changeDecorationsAndPress();
    const auto start = std::chrono::steady_clock::now();
    EXPECT_TRUE(window_->waitForRedraw(kShortWait, std::nullopt, {}, {}, [](auto) { ADD_FAILURE(); }));
    EXPECT_GE(std::chrono::steady_clock::now() - start, kShortWait);
    EXPECT_FALSE(window_->hasFrameCallbackFired());
    EXPECT_FALSE(window_->takePendingResize());
    EXPECT_EQ(window_->decorationMode(), react_native_linux::DecorationMode::Client);
    const auto events = window_->takeInputEvents();
    ASSERT_EQ(events.size(), 1U);
    EXPECT_EQ(events.front().kind, InputEventKind::PointerButtonPress);
}

TEST_F(EmptyCommitWaitTest, DeliveryDoesNotEndTheHiddenWindowsFallbackWait) {
    window_->injectConfigure(64, 64, {.suspended = true});
    presentFrame();
    window_->injectTouch({.kind = InputEventKind::TouchDown});
    size_t count = 0;
    const auto start = std::chrono::steady_clock::now();
    EXPECT_TRUE(window_->waitForRedraw(kShortWait, std::nullopt, {}, {}, [&](auto) { ++count; }));
    EXPECT_GE(std::chrono::steady_clock::now() - start, kShortWait);
    EXPECT_EQ(count, 1U);
    EXPECT_FALSE(window_->hasFrameCallbackFired());
}

TEST_F(EmptyCommitWaitTest, IdleEmptyAndResizingWindowsKeepInputForTheNextTurn) {
    const auto unexpected = [](auto) { ADD_FAILURE(); };
    window_->injectTouch({.kind = InputEventKind::TouchDown});
    EXPECT_TRUE(window_->waitForRedraw(kShortWait, std::nullopt, {}, {}, unexpected));
    ASSERT_EQ(window_->takeInputEvents().size(), 1U);

    commitWithoutBuffer();
    window_->injectTouch({.kind = InputEventKind::TouchUp});
    const int descriptors[]{FrameWake::shared().descriptor()};
    EXPECT_TRUE(window_->waitForRedraw(kShortWait, std::nullopt, descriptors, {}, unexpected));
    ASSERT_EQ(window_->takeInputEvents().size(), 1U);

    presentFrame();
    window_->injectConfigure(128, 128, {});
    window_->injectTouch({.kind = InputEventKind::TouchDown});
    EXPECT_TRUE(window_->waitForRedraw(kShortWait, std::nullopt, {}, {}, unexpected));
    EXPECT_EQ(window_->takeInputEvents().size(), 1U);
}

TEST_F(EmptyCommitWaitTest, DamagePublishedFromAnotherThreadEndsIt) {
    commitWithoutBuffer();
    ASSERT_TRUE(window_->isAwaitingEmptyCommit());

    std::thread mounting([this] {
        std::this_thread::sleep_for(kShortWait);
        hasDamage_ = true;
        FrameWake::shared().signal();
    });
    const auto elapsed = waitOnEmptyCommit(kLongWait);
    mounting.join();

    EXPECT_LT(elapsed, kLongWait);
    EXPECT_FALSE(window_->hasFrameCallbackFired());
}

// A requestAnimationFrame loop signals in every turn and changes nothing: it has to stay at the display's rate.
TEST_F(EmptyCommitWaitTest, AWakeWithoutDamageDoesNot) {
    commitWithoutBuffer();
    FrameWake::shared().signal();

    EXPECT_GE(waitOnEmptyCommit(kShortWait), kShortWait);

    compositor_.finishFrames(1);
    EXPECT_LT(waitOnEmptyCommit(kLongWait), kLongWait);
    EXPECT_TRUE(window_->hasFrameCallbackFired());
    EXPECT_FALSE(window_->isAwaitingEmptyCommit());
}

// The early turn paints while the empty commit's callback is still outstanding.
TEST_F(EmptyCommitWaitTest, APaintedFrameReplacesItsCallback) {
    commitWithoutBuffer();
    presentFrame();
    EXPECT_FALSE(window_->isAwaitingEmptyCommit());

    // The replaced callback's `done` neither counts nor ends the wait.
    compositor_.finishFrames(1);
    const int descriptors[]{FrameWake::shared().descriptor()};
    window_->waitForRedraw(kShortWait, std::nullopt, descriptors, [] { return false; });
    EXPECT_FALSE(window_->hasFrameCallbackFired());

    // A mount while a painted frame is in flight has nothing to commit without a buffer, so the loop waits for that
    // frame as before.
    commitWithoutBuffer();
    EXPECT_FALSE(window_->isAwaitingEmptyCommit());

    compositor_.finishFrames(1);
    EXPECT_LT(waitOnEmptyCommit(kLongWait), kLongWait);
    EXPECT_TRUE(window_->hasFrameCallbackFired());
}

} // namespace
