#include "FrameWake.h"
#include "WaylandWindow.h"
#include "presentation-time-server-protocol.h"
#include "xdg-shell-server-protocol.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <vector>
#include <wayland-client.h>
#include <wayland-server.h>

namespace {

using react_native_linux::FrameWake;
using react_native_linux::WaylandWindow;

constexpr std::chrono::milliseconds kShortWait{200};
constexpr std::chrono::seconds kLongWait{10};

template <typename Implementation>
wl_resource* createResource(wl_client* client, const wl_interface* interface, uint32_t id,
                            const Implementation* methods, void* data) {
    auto* resource = wl_resource_create(client, interface, 1, id);
    wl_resource_set_implementation(resource, methods, data, nullptr);

    return resource;
}

void destroyResource(wl_client* /*client*/, wl_resource* resource) { wl_resource_destroy(resource); }

/**
 * Only what an xdg-shell window needs to come up, and it sends a frame callback's `done` only when the test asks.
 *
 * Threading: the server thread owns the display once it runs; the test talks to it through `framesToFinish`.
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
        wl_global_create(display_, &wp_presentation_interface, 1, this, bindPresentation);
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

private:
    void serve() {
        while (!isStopping_) {
            wl_event_loop_dispatch(wl_display_get_event_loop(display_), 1);

            while (framesToFinish_ > 0 && !frames_.empty()) {
                wl_callback_send_done(frames_.front(), 0);
                wl_resource_destroy(frames_.front());
                --framesToFinish_;
            }

            wl_display_flush_clients(display_);
        }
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
                [](wl_client* client, wl_resource* /*resource*/, uint32_t id, wl_resource* /*surface*/) {
                    createResource(client, &xdg_surface_interface, id, &kXdgSurfaceMethods, nullptr);
                },
            .pong = nullptr
        };

        createResource(client, &xdg_wm_base_interface, id, &methods, data);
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
        [](wl_client* client, wl_resource* resource, uint32_t id) {
            createResource(client, &xdg_toplevel_interface, id, &kToplevelMethods, nullptr);
            xdg_surface_send_configure(resource, 1);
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
    window_->clearRequestedFeedbackId();
    EXPECT_FALSE(window_->requestedFeedbackId());
    commitSurface();

    const auto events = window_->takePresentationEvents();
    ASSERT_EQ(events.size(), 2U);
    EXPECT_EQ(events[0].feedbackId, *second);
    EXPECT_FALSE(events[0].frame);
    EXPECT_EQ(events[1].feedbackId, *first);
    ASSERT_TRUE(events[1].frame);
    EXPECT_EQ(events[1].frame->presentedNanoseconds, 1'000'000'000U);
    EXPECT_FALSE(window_->requestedFeedbackId());

    commitWithoutBuffer();
    ASSERT_TRUE(window_->isAwaitingEmptyCommit());
    EXPECT_FALSE(window_->requestedFeedbackId());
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
