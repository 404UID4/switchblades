// SPDX-License-Identifier: MIT
// Offscreen integration test. KWin owns the real seat and a private, unmapped
// client cancels its click on a standalone leave. Script the compositor edges
// around the same press gate as the effect. No desktop or input device is used.
#include "hold_handoff.h"

#include <QCoreApplication>
#include <wayland/compositor.h>
#include <wayland/display.h>
#include <wayland/pointer.h>
#include <wayland/seat.h>
#include <wayland-client.h>

#include <linux/input-event-codes.h>
#include <sys/socket.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <vector>

using namespace std::chrono_literals;

static void require(bool ok, const char *message)
{
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

struct Client {
    wl_display *display = nullptr;
    wl_compositor *compositor = nullptr;
    wl_seat *seat = nullptr;
    wl_pointer *pointer = nullptr;
    wl_surface *surface = nullptr;
    std::vector<std::string_view> events;
    bool pressed = false;
    bool moved = false;
    int clicks = 0;
    int drags = 0;

    void record(std::string_view event)
    {
        events.push_back(event);
    }

    void expect(std::initializer_list<std::string_view> expected)
    {
        require(std::ranges::equal(events, expected), "unexpected wl_pointer events");
        events.clear();
    }
};

static const wl_registry_listener registryListener{
    .global = [](void *data, wl_registry *registry, uint32_t name,
                 const char *interface, uint32_t version) {
        auto &client = *static_cast<Client *>(data);
        if (!std::strcmp(interface, wl_compositor_interface.name)) {
            client.compositor = static_cast<wl_compositor *>(
                wl_registry_bind(registry, name, &wl_compositor_interface, 4));
        }
        if (!std::strcmp(interface, wl_seat_interface.name)) {
            require(version >= 5, "wl_seat with wl_pointer.frame is required");
            client.seat = static_cast<wl_seat *>(
                wl_registry_bind(registry, name, &wl_seat_interface, 5));
        }
    },
    .global_remove = [](void *, wl_registry *, uint32_t) {},
};

static const wl_seat_listener seatListener{
    .capabilities = [](void *data, wl_seat *, uint32_t capabilities) {
        require(capabilities & WL_SEAT_CAPABILITY_POINTER, "seat has no pointer");
        auto &client = *static_cast<Client *>(data);
        client.pointer = wl_seat_get_pointer(client.seat);
    },
    .name = [](void *, wl_seat *, const char *) {},
};

static const wl_pointer_listener pointerListener{
    .enter = [](void *data, wl_pointer *, uint32_t serial, wl_surface *surface,
                wl_fixed_t x, wl_fixed_t y) {
        auto &client = *static_cast<Client *>(data);
        require(surface == client.surface, "enter targeted the wrong surface");
        std::printf("  wl_pointer.enter serial=%u x=%.0f y=%.0f\n",
                    serial, wl_fixed_to_double(x), wl_fixed_to_double(y));
        client.record("enter");
    },
    .leave = [](void *data, wl_pointer *, uint32_t serial, wl_surface *surface) {
        auto &client = *static_cast<Client *>(data);
        require(surface == client.surface, "leave targeted the wrong surface");
        std::printf("  wl_pointer.leave serial=%u\n", serial);
        client.record("leave");
    },
    .motion = [](void *data, wl_pointer *, uint32_t time, wl_fixed_t x, wl_fixed_t y) {
        auto &client = *static_cast<Client *>(data);
        std::printf("  wl_pointer.motion time=%ums x=%.0f y=%.0f\n",
                    time, wl_fixed_to_double(x), wl_fixed_to_double(y));
        client.record("motion");
        client.moved = client.pressed;
    },
    .button = [](void *data, wl_pointer *, uint32_t serial,
                 uint32_t time, uint32_t button, uint32_t state) {
        auto &client = *static_cast<Client *>(data);
        require(button == BTN_LEFT, "unexpected button");
        const bool pressed = state == WL_POINTER_BUTTON_STATE_PRESSED;
        std::printf("  wl_pointer.button serial=%u time=%ums BTN_LEFT %s\n",
                    serial, time, pressed ? "pressed" : "released");
        client.record(pressed ? "press" : "release");
        if (!pressed && client.pressed) {
            if (client.moved) {
                ++client.drags;
            } else {
                ++client.clicks;
            }
        }
        client.pressed = pressed;
        client.moved = false;
    },
    .axis = nullptr,
    .frame = [](void *data, wl_pointer *) {
        auto &client = *static_cast<Client *>(data);
        std::puts("  wl_pointer.frame");
        if (!client.events.empty() && client.events.back() == "leave") {
            client.pressed = false;
            client.moved = false;
        }
        client.record("frame");
    },
    .axis_source = nullptr,
    .axis_stop = nullptr,
    .axis_discrete = nullptr,
#ifdef WL_POINTER_AXIS_VALUE120_SINCE_VERSION
    .axis_value120 = nullptr,
#endif
#ifdef WL_POINTER_AXIS_RELATIVE_DIRECTION_SINCE_VERSION
    .axis_relative_direction = nullptr,
#endif
#ifdef WL_POINTER_WARP_SINCE_VERSION
    .warp = nullptr,
#endif
};

static void roundtrip(KWin::Display &server, Client &client)
{
    bool done = false;
    const wl_callback_listener listener{
        .done = [](void *data, wl_callback *callback, uint32_t) {
            *static_cast<bool *>(data) = true;
            wl_callback_destroy(callback);
        },
    };
    wl_callback_add_listener(wl_display_sync(client.display), &listener, &done);
    require(wl_display_flush(client.display) >= 0, "client flush failed");
    server.dispatchEvents();
    server.flush();
    while (!done) {
        require(wl_display_dispatch(client.display) >= 0, "client dispatch failed");
    }
}

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    QCoreApplication app(argc, argv);
    KWin::Display server;
    KWin::CompositorInterface compositor(&server);
    KWin::SeatInterface seat(&server, QStringLiteral("probe"));
    seat.setHasPointer(true);

    KWin::SurfaceInterface *serverSurface = nullptr;
    QObject::connect(&compositor, &KWin::CompositorInterface::surfaceCreated,
                     &compositor, [&](KWin::SurfaceInterface *surface) {
                         serverSurface = surface;
                     });

    int fds[2];
    require(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) == 0, "socketpair failed");
    require(server.createClient(fds[0]), "could not create private server client");
    Client client;
    client.display = wl_display_connect_to_fd(fds[1]);
    require(client.display, "could not connect client end of socketpair");
    auto *registry = wl_display_get_registry(client.display);
    wl_registry_add_listener(registry, &registryListener, &client);
    roundtrip(server, client);
    require(client.compositor && client.seat, "missing private globals");
    wl_seat_add_listener(client.seat, &seatListener, &client);
    client.surface = wl_compositor_create_surface(client.compositor);

    roundtrip(server, client);
    require(client.pointer && serverSurface, "client fixture failed");
    wl_pointer_add_listener(client.pointer, &pointerListener, &client);
    roundtrip(server, client);

    const QPointF original(10, 10);
    const auto button = [&](std::chrono::milliseconds time, KWin::PointerButtonState state) {
        seat.setTimestamp(time);
        seat.notifyPointerButton(static_cast<quint32>(BTN_LEFT), state);
        seat.notifyPointerFrame();
        roundtrip(server, client);
    };

    using State = KWin::PointerButtonState;
    std::puts("KWin SeatInterface and libwayland client over a private socketpair");
    std::puts("Input timestamps and focus changes are scripted. A private wl_surface receives raw client events.");
    std::puts("\nQuick click");
    seat.notifyPointerEnter(serverSurface, original);
    roundtrip(server, client);
    client.expect({"enter", "frame"});
    std::puts("  input press");
    button(0ms, State::Pressed);
    client.expect({"press", "frame"});
    require(client.pressed, "quick press was not delivered before release");
    std::puts("  input release");
    button(45ms, State::Released);
    client.expect({"release", "frame"});
    require(client.clicks == 1 && client.drags == 0, "quick click did not complete");

    std::puts("\nDrag");
    std::puts("  input press");
    button(1000ms, State::Pressed);
    client.expect({"press", "frame"});
    std::puts("  input motion");
    seat.setTimestamp(1030ms);
    seat.notifyPointerMotion(QPointF(35, 10));
    seat.notifyPointerFrame();
    roundtrip(server, client);
    client.expect({"motion", "frame"});
    std::puts("  input release");
    button(1450ms, State::Released);
    client.expect({"release", "frame"});
    require(client.clicks == 1 && client.drags == 1, "drag did not complete");

    std::puts("\nConfirmed hold");
    std::puts("  input press");
    Switchblade::HoldHandoff handoff;
    const auto down = Switchblade::HoldHandoff::Clock::time_point{};
    const auto id = handoff.begin(seat.pointer()->focusedSerial(), 35, 10, down);
    button(2000ms, State::Pressed);
    client.expect({"press", "frame"});
    const auto serial = seat.pointerButtonSerial(Qt::LeftButton);
    handoff.forwarded(id, seat.pointer()->focusedSerial(), serial);
    require(seat.isPointerButtonPressed(Qt::LeftButton) && seat.hasImplicitPointerGrab(serial),
            "hold did not begin with a seat implicit grab");
    require(handoff.take(id, seat.pointer()->focusedSerial(), serial, down + 300ms),
            "hold did not match the active grab");
    std::puts("  hold confirmed at 300ms, compositor clears pointer focus");
    seat.notifyPointerLeave();
    roundtrip(server, client);
    client.expect({"leave", "frame"});
    require(!client.pressed && !seat.focusedPointerSurface()
            && seat.isPointerButtonPressed(Qt::LeftButton),
            "leave did not cancel client press while retaining seat button state");

    std::puts("  aim at a dial item while focus is clear");
    seat.setTimestamp(2400ms);
    seat.notifyPointerMotion(QPointF(65, 30));
    seat.notifyPointerFrame();
    roundtrip(server, client);
    client.expect({});
    require(seat.hasImplicitPointerGrab(serial), "aiming lost the seat's grab");

    std::puts("  input release while focus is clear");
    seat.setTimestamp(2500ms);
    seat.notifyPointerButton(static_cast<quint32>(BTN_LEFT), State::Released);
    roundtrip(server, client);
    client.expect({});
    std::puts("  client pointer events: 0");
    require(!seat.isPointerButtonPressed(Qt::LeftButton)
            && !seat.hasImplicitPointerGrab(serial), "seat did not clear the button on release");
    require(client.clicks == 1 && client.drags == 1, "hold completed a click or drag");

    std::puts("  compositor restores pointer focus");
    seat.notifyPointerEnter(serverSurface, seat.pointerPos());
    seat.notifyPointerFrame();
    roundtrip(server, client);
    // The backend may finish an extra frame after restoring focus.
    if (client.events.size() == 3 && client.events.back() == "frame") {
        client.events.pop_back();
    }
    client.expect({"enter", "frame"});

    std::puts("\nNext quick click");
    std::puts("  input press");
    button(2600ms, State::Pressed);
    client.expect({"press", "frame"});
    std::puts("  input release");
    button(2645ms, State::Released);
    client.expect({"release", "frame"});
    require(client.clicks == 2 && client.drags == 1, "first subsequent click did not complete");
    std::puts("\nPASS: 2 clicks, 1 drag, 1 canceled hold");

    wl_pointer_release(client.pointer);
    wl_surface_destroy(client.surface);
    wl_seat_destroy(client.seat);
    wl_compositor_destroy(client.compositor);
    wl_registry_destroy(registry);
    roundtrip(server, client);
    wl_display_disconnect(client.display);
}
