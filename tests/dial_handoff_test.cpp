// Headless. Simulate the compositor clock, enter serial and left-button serial.
#include "../assets/linux/kwin/left-hold/hold_handoff.h"

#include <cassert>
#include <cstdio>

int main()
{
    using namespace std::chrono_literals;
    using Switchblade::HoldHandoff;
    HoldHandoff h;
    const auto down = HoldHandoff::Clock::time_point{};
    auto press = [&] {
        auto id = h.begin(4, -20, 10, down);
        h.forwarded(id, 4, 17);
        return id;
    };
    const auto show = down + 300ms;
    auto first = press();
    h.motion(-18, 11);
    assert(h.take(first, 4, 17, show + 15ms));
    assert(!h.take(first, 4, 17, show + 16ms));

    auto drag = press();
    h.motion(-17, 5);
    h.motion(-20, 10);
    assert(!h.take(drag, 4, 17, show));

    auto released = press();
    h.cancel();
    assert(!h.take(released, 4, 17, show));
    auto next = press();
    h.forwarded(released, 4, 99);
    assert(!h.take(released, 4, 17, show));
    assert(h.take(next, 4, 17, show));

    auto filtered = h.begin(4, 0, 0, down);
    assert(!h.take(filtered, 4, 17, show));
    auto changed = h.begin(4, 0, 0, down);
    h.forwarded(changed, 5, 17);
    assert(!h.take(changed, 4, 17, show));
    assert(!h.take(press(), 5, 17, show));
    assert(!h.take(press(), 4, 18, show));
    assert(!h.take(press(), 4, 17, down + 149ms));
    assert(h.take(press(), 4, 17, down + 150ms));
    assert(h.take(press(), 4, 17, down + 1700ms));
    assert(!h.take(press(), 4, 17, down + 2001ms));
    std::puts("dial_handoff_test: PASS");
}
