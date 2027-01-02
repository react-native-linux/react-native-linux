#include "WaylandSeat.h"

#include <gtest/gtest.h>
#include <memory>
#include <string_view>
#include <sys/socket.h>
#include <wayland-client.h>
#include <wayland-server.h>

namespace {

using react_native_linux::InputEventKind;
using react_native_linux::WaylandSeat;
using react_native_linux::WaylandSerialLedger;

class TouchWireTest : public ::testing::Test {
protected:
    void SetUp() override {
        int sockets[2];
        ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets), 0);
        ASSERT_NE(wl_client_create(server, sockets[0]), nullptr);
        display = wl_display_connect_to_fd(sockets[1]);
        ASSERT_NE(display, nullptr);
        ASSERT_NE(wl_global_create(server, &wl_seat_interface, 5, this, bindSeat), nullptr);
        ASSERT_NE(wl_global_create(server, &wl_compositor_interface, 1, this, bindCompositor), nullptr);
        registry = wl_display_get_registry(display);
        static const wl_registry_listener listener{.global = global, .global_remove = nullptr};
        wl_registry_add_listener(registry, &listener, this);
        pump();
        ASSERT_NE(seat, nullptr);
        ASSERT_NE(surface, nullptr);
        pump();
        pump();
    }

    void TearDown() override {
        seat.reset();
        if (surface != nullptr) {
            wl_surface_destroy(surface);
        }
        if (registry != nullptr) {
            wl_registry_destroy(registry);
        }
        if (display != nullptr) {
            wl_display_disconnect(display);
        }
        wl_display_destroy_clients(server);
        wl_display_destroy(server);
    }

    void pump() const {
        ASSERT_GE(wl_display_flush(display), 0);
        ASSERT_EQ(wl_event_loop_dispatch(wl_display_get_event_loop(server), 0), 0);
        wl_display_flush_clients(server);
        ASSERT_EQ(wl_display_prepare_read(display), 0);
        ASSERT_EQ(wl_display_read_events(display), 0);
        ASSERT_GE(wl_display_dispatch_pending(display), 0);
    }

    static void global(void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t version) {
        auto& test = *static_cast<TouchWireTest*>(data);
        if (std::string_view(interface) == "wl_seat") {
            auto* bound = static_cast<wl_seat*>(wl_registry_bind(registry, name, &wl_seat_interface, version));
            test.seat = std::make_unique<WaylandSeat>(test.display, bound, test.ledger);
        } else if (std::string_view(interface) == "wl_compositor") {
            auto* compositor =
                static_cast<wl_compositor*>(wl_registry_bind(registry, name, &wl_compositor_interface, version));
            test.surface = wl_compositor_create_surface(compositor);
            wl_compositor_destroy(compositor);
        }
    }

    static void bindSeat(wl_client* client, void* data, uint32_t version, uint32_t id) {
        auto& test = *static_cast<TouchWireTest*>(data);

        static const struct wl_seat_interface methods {
            .get_pointer = nullptr, .get_keyboard = nullptr,
            .get_touch =
                [](wl_client* client, wl_resource* resource, uint32_t id) {
                    auto& test = *static_cast<TouchWireTest*>(wl_resource_get_user_data(resource));
                    test.touch = wl_resource_create(client, &wl_touch_interface, 5, id);
                    static const struct wl_touch_interface methods {
                        .release = [](wl_client*, wl_resource* resource) {
                            static_cast<TouchWireTest*>(wl_resource_get_user_data(resource))->touch = nullptr;
                            wl_resource_destroy(resource);
                        }
                    };
                    wl_resource_set_implementation(test.touch, &methods, &test, nullptr);
                },
            .release = nullptr
        };

        test.boundSeat = wl_resource_create(client, &wl_seat_interface, version, id);
        wl_resource_set_implementation(test.boundSeat, &methods, data, nullptr);
        wl_seat_send_capabilities(test.boundSeat, WL_SEAT_CAPABILITY_TOUCH);
    }

    static void bindCompositor(wl_client* client, void* data, uint32_t version, uint32_t id) {
        static const struct wl_compositor_interface methods {
            .create_surface =
                [](wl_client* client, wl_resource* resource, uint32_t id) {
                    static_cast<TouchWireTest*>(wl_resource_get_user_data(resource))->boundSurface =
                        wl_resource_create(client, &wl_surface_interface, 1, id);
                },
            .create_region = nullptr
        };

        wl_resource_set_implementation(wl_resource_create(client, &wl_compositor_interface, version, id), &methods,
                                       data, nullptr);
    }

    wl_display* server{wl_display_create()};
    wl_display* display{};
    wl_registry* registry{};
    wl_surface* surface{};
    wl_resource* boundSeat{};
    wl_resource* boundSurface{};
    wl_resource* touch{};
    WaylandSerialLedger ledger;
    std::unique_ptr<WaylandSeat> seat;
};

TEST_F(TouchWireTest, BindsAndCancelsWithoutAFrame) {
    ASSERT_NE(touch, nullptr);
    wl_touch_send_down(touch, 20, 100, boundSurface, -7, wl_fixed_from_double(10.5), wl_fixed_from_int(9));
    wl_touch_send_frame(touch);
    wl_touch_send_cancel(touch);
    pump();
    const auto cancelled = seat->takeEvents();
    ASSERT_EQ(cancelled.size(), 2U);
    EXPECT_EQ(cancelled[0].kind, InputEventKind::TouchDown);
    EXPECT_EQ(cancelled[0].touchId, 2);
    EXPECT_FLOAT_EQ(cancelled[0].surfacePoint.x, 10.5F);
    EXPECT_EQ(cancelled[1].kind, InputEventKind::TouchCancel);

    wl_touch_send_down(touch, 21, 101, boundSurface, -7, 0, 0);
    wl_touch_send_down(touch, 22, 102, boundSurface, 94, 0, 0);
    wl_touch_send_motion(touch, 103, -7, wl_fixed_from_int(8), wl_fixed_from_double(6.75));
    wl_touch_send_up(touch, 23, 104, 94);
    wl_touch_send_up(touch, 24, 105, -7);
    wl_touch_send_frame(touch);
    pump();
    const auto events = seat->takeEvents();
    ASSERT_EQ(events.size(), 5U);
    EXPECT_EQ(events[0].touchId, 2);
    EXPECT_EQ(events[1].touchId, 3);
    EXPECT_EQ(events[2].kind, InputEventKind::TouchMove);
    EXPECT_EQ(events[2].touchId, 2);
    EXPECT_FLOAT_EQ(events[2].surfacePoint.y, 6.75F);
    EXPECT_EQ(events[3].kind, InputEventKind::TouchUp);
    EXPECT_EQ(events[3].touchId, 3);
    EXPECT_EQ(events[4].touchId, 2);
    EXPECT_EQ(events[4].eventTimeMilliseconds, 105U);
    EXPECT_EQ(ledger.serial(react_native_linux::WaylandSerialKind::TouchDown), 22U);
}

TEST_F(TouchWireTest, AContactSurvivesEarlyDeliveryAndItsMotionWaitsForAnEdge) {
    ASSERT_NE(touch, nullptr);
    wl_touch_send_down(touch, 9, 100, boundSurface, -7, 0, 0);
    wl_touch_send_motion(touch, 101, -7, wl_fixed_from_int(4), 0);
    wl_touch_send_frame(touch);
    pump();
    const auto down = seat->takeDiscreteEvents();
    ASSERT_EQ(down.size(), 1U);
    EXPECT_EQ(down.front().kind, InputEventKind::TouchDown);
    EXPECT_TRUE(seat->takeDiscreteEvents().empty());
    EXPECT_TRUE(seat->hasPendingEvents());

    wl_touch_send_motion(touch, 102, -7, wl_fixed_from_int(8), 0);
    wl_touch_send_up(touch, 10, 103, -7);
    wl_touch_send_frame(touch);
    pump();
    const auto up = seat->takeDiscreteEvents();
    ASSERT_EQ(up.size(), 2U);
    EXPECT_FLOAT_EQ(up[0].surfacePoint.x, 8);
    EXPECT_EQ(up[1].kind, InputEventKind::TouchUp);
    EXPECT_EQ(up[1].touchId, down.front().touchId);
    EXPECT_FALSE(seat->hasPendingEvents());
}

TEST_F(TouchWireTest, LosingTouchCancelsOnceAndRebindingStartsClean) {
    ASSERT_NE(touch, nullptr);
    wl_touch_send_down(touch, 9, 100, boundSurface, 3, 0, 0);
    wl_seat_send_capabilities(boundSeat, 0);
    pump();
    pump();
    EXPECT_EQ(touch, nullptr);
    const auto events = seat->takeEvents();
    ASSERT_EQ(events.size(), 2U);
    EXPECT_EQ(events.back().kind, InputEventKind::TouchCancel);

    wl_seat_send_capabilities(boundSeat, 0);
    wl_seat_send_capabilities(boundSeat, WL_SEAT_CAPABILITY_TOUCH);
    pump();
    pump();
    ASSERT_NE(touch, nullptr);
    wl_touch_send_down(touch, 10, 102, boundSurface, 3, 0, 0);
    pump();
    const auto rebound = seat->takeEvents();
    ASSERT_EQ(rebound.size(), 1U);
    EXPECT_EQ(rebound.front().kind, InputEventKind::TouchDown);
    EXPECT_EQ(rebound.front().touchId, 2);
}

} // namespace
