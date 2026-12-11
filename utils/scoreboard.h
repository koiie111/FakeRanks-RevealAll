#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

template <std::size_t SlotCount> class ScoreboardState
{
public:
    static constexpr int PollInterval = 12;
    static constexpr uint64_t Button = uint64_t{1} << 33;

    // GetPress returns the controller handle while TAB is down, or nullopt.
    template <class GetPress, class Add, class Send>
    void Poll(int maxClients, bool ready, GetPress getPress, Add add, Send send)
    {
        const int slots = std::clamp(maxClients, 0, static_cast<int>(SlotCount));
        int recipients = 0;
        for (int slot = 0; slot < slots; ++slot)
        {
            auto& press = m_slots[slot];
            const auto controller = getPress(slot);
            if (!controller)
            {
                press = {};
                continue;
            }

            if (!press.down || press.controller != *controller)
            {
                ++presses;
                press = {*controller, true, false};
            }
            if (ready && !press.posted)
            {
                add(slot);
                press.posted = true;
                m_recipients[recipients++] = slot;
            }
        }

        if (recipients && !send(recipients))
        {
            // Failed allocations leave these presses pending until the next sample.
            for (int i = 0; i < recipients; ++i)
                m_slots[m_recipients[i]].posted = false;
        }
    }

    void Reset() { m_slots.fill({}); }

    unsigned long long presses = 0;

private:
    struct Press
    {
        uint32_t controller = 0;
        bool down = false;
        bool posted = false;
    };

    std::array<Press, SlotCount> m_slots{};
    std::array<int, SlotCount> m_recipients{};
};
