// SPDX-License-Identifier: MIT
#pragma once

#include <chrono>
#include <cmath>
#include <cstdint>

namespace Switchblade
{
// Acknowledgements cross a process boundary. Match the physical press and the
// pointer enter, even if a second press has already begun in the same window.
class HoldHandoff
{
public:
    using Clock = std::chrono::steady_clock;

    uint64_t begin(uint32_t focus, double x, double y, Clock::time_point now = Clock::now())
    {
        m_id = ++m_sequence;
        m_focus = focus;
        m_armed = false;
        m_x = x;
        m_y = y;
        m_start = now;
        return m_id;
    }

    void cancel()
    {
        m_id = 0;
    }

    void motion(double x, double y)
    {
        // Catch excursions between Switchblade's cursor samples, including a drag back.
        if (m_id && std::abs(x - m_x) + std::abs(y - m_y) >= 8.0) {
            cancel();
        }
    }

    void forwarded(uint64_t id, uint32_t focus, uint32_t button)
    {
        if (m_id == id && focus == m_focus) {
            m_button = button;
            m_armed = true;
        }
    }

    bool take(uint64_t id, uint32_t focus, uint32_t button, Clock::time_point now = Clock::now())
    {
        if (!id || id != m_id) {
            return false;
        }
        cancel();
        // Blood determines the adaptive delay. Reject early or stale messages
        // outside its 150–1500 ms range plus jitter and a short delivery margin.
        using namespace std::chrono_literals;
        auto age = now - m_start;
        return m_armed && focus == m_focus && button == m_button && age >= 150ms && age <= 2s;
    }

private:
    uint64_t m_sequence = 0;
    uint64_t m_id = 0;
    uint32_t m_focus = 0;
    uint32_t m_button = 0;
    bool m_armed = false;
    double m_x = 0;
    double m_y = 0;
    Clock::time_point m_start;
};
}
