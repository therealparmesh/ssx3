#pragma once

#include <algorithm>
#include <cstdint>

namespace ps2::iop::spu2 {

// Hardware Q15 reverb coefficients from the psx-spx SPU documentation.
inline constexpr std::int16_t kEffectFilter[39] = {-1,   0,    2,   0,     -10,  0,     35,    0,     -103, 0,     266, 0,    -616,
                                                   0,    1332, 0,   -2960, 0,    10246, 16384, 10246, 0,    -2960, 0,   1332, 0,
                                                   -616, 0,    266, 0,     -103, 0,     35,    0,     -10,  0,     2,   0,    -1};

// The centre is the only nonzero odd tap. The sum of absolute
// coefficients bounds every partial sum, including full-scale negative PCM.
static_assert([] {
    int bound = 0;
    for (unsigned i = 0; i < 39; ++i) {
        const int tap = kEffectFilter[i];
        if (tap != kEffectFilter[38 - i] || (i % 2 && i != 19 && tap)) return false;
        bound += tap < 0 ? -tap : tap;
    }
    return bound <= 65535;
}());

inline std::int16_t effect_filter(const std::int16_t *history, unsigned at, bool upsample) {
    std::int32_t sum = history[(at - 19) & 63] * kEffectFilter[19];
    for (unsigned i = 0; i < 19; i += 2) {
        const int pair = history[(at - i) & 63] + history[(at - 38 + i) & 63];
        sum += pair * kEffectFilter[i];
    }
    return static_cast<std::int16_t>(std::clamp(sum >> (upsample ? 14 : 15), -32768, 32767));
}

} // namespace ps2::iop::spu2
