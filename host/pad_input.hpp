#pragma once

#include "ps2/system.hpp"

#include <atomic>
#include <cstdint>

namespace web {

// Shared with publishPad in web/shell.html. One publication covers connection,
// buttons, both sticks and all 16 pressure values. Only the emulation thread
// touches the guest's actual controller state.
struct PadInput {
    std::atomic<std::uint32_t> sequence{0}, buttons{0}, axes{0x80808080};
    std::atomic<std::uint32_t> pressure[4]{{~0u}, {~0u}, {~0u}, {~0u}};

    void sample(int port, std::uint32_t &seen) const {
        const auto start = sequence.load();
        // Never wait for a preempted page. Keep the previous complete sample
        // for this poll if a publication overlaps it.
        if (start == seen || (start & 1)) return;
        const auto mask = buttons.load(), sticks = axes.load();
        std::uint32_t packed[4];
        for (int i = 0; i < 4; ++i) packed[i] = pressure[i].load();
        if (start != sequence.load()) return;
        seen = start;
        ps2::set_pad_connected(port, (mask & 0x10000) != 0);
        ps2::set_pad_buttons(static_cast<std::uint16_t>(mask), port);
        for (int i = 0; i < 4; ++i) ps2::set_pad_axis(i, static_cast<std::uint8_t>(sticks >> (8 * i)), port);
        for (int i = 0; i < 16; ++i) ps2::set_pad_pressure(i, static_cast<std::uint8_t>(packed[i / 4] >> (8 * (i % 4))), port);
    }

    // The page hands off the writer when requesting pause. The runtime
    // clears held inputs after the guest stops and before acknowledging it.
    void neutral() {
        buttons.fetch_and(0x10000);
        axes.store(0x80808080);
        sequence.fetch_add(2);
    }
};
static_assert(sizeof(PadInput) == 7 * sizeof(std::uint32_t));

} // namespace web
