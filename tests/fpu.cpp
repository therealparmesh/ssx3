#ifdef NDEBUG
#undef NDEBUG
#endif
#include "ps2/fpu.hpp"

#include <cassert>
#include <initializer_list>

int main() {
    using namespace ps2::fp;
    // Signed subnormals behave as signed zero even when both inputs flush.
    for (auto x : {0u, 1u, 0x007fffffu, kSign, kSign | 1u, kSign | 0x007fffffu}) {
        for (auto y : {0u, 1u, 0x007fffffu, kSign, kSign | 1u, kSign | 0x007fffffu}) {
            assert(add(x, y) == (x & y & kSign));
            assert(mul(x, y) == ((x ^ y) & kSign));
        }
        for (auto y : {0x00800000u, 0x80800000u, kOne, kAbs, kAbs | kSign}) {
            assert(add(x, y) == y);
            assert(add(y, x) == y);
        }
    }
    // Subtraction exposes the last guard bit at an exponent difference of 24.
    for (auto sign : {0u, kSign}) {
        const auto one = kOne | sign;
        const auto opposite = sign ^ kSign;
        assert(add(one, (kOne - (24u << 23)) | opposite) == one - 1);
        for (unsigned diff = 25; diff < 127; ++diff) {
            const auto small = ((kOne - (diff << 23)) | 0x7fffffu) | opposite;
            assert(add(one, small) == one);
            assert(add(small, one) == one);
        }
        assert(mul(one, kOne) == one);
        assert(mul(0x3fc00000u | sign, 0x3fc00000u) == (0x40100000u | sign));
        assert(mul(kAbs | sign, 0x40000000u) == (kAbs | sign));
        assert(mul(0x00800000u | sign, 0x3f000000u) == sign);
    }
}
