#pragma once

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <memory>

namespace ps2::gs::gpu {

// Offsets count words from the oldest live record. Keep the suffix written
// during an asynchronous checkpoint in place, even when it shares a page
// with the old snapshot. Recycle whole pages before allocating more.
template <unsigned Capacity, unsigned Page = 1u << 16> class RecoveryLog {
    static_assert(Capacity && Page && Capacity % Page == 0);
    using Word = std::uint32_t;
    std::array<std::unique_ptr<Word[]>, Capacity / Page + 1> pages;
    unsigned first = 0, allocated = 0;

    template <bool Writing, class Fn> void visit(unsigned start, unsigned count, Fn copy) {
        assert(start <= Capacity && count <= Capacity - start);
        unsigned at = first + start;
        while (count) {
            const unsigned index = at / Page, offset = at % Page;
            if constexpr (Writing) {
                if (index == allocated) {
                    pages[index] = std::make_unique_for_overwrite<Word[]>(Page);
                    ++allocated;
                }
            }
            assert(index < allocated);
            const unsigned n = std::min(count, Page - offset);
            copy(pages[index].get() + offset, n);
            at += n;
            count -= n;
        }
    }

  public:
    void write(unsigned start, const void *src, unsigned count) {
        auto data = static_cast<const unsigned char *>(src);
        visit<true>(start, count, [&](Word *to, unsigned n) {
            std::memcpy(to, data, n * sizeof(Word));
            data += n * sizeof(Word);
        });
    }

    void read(unsigned start, void *dst, unsigned count) {
        auto data = static_cast<unsigned char *>(dst);
        visit<false>(start, count, [&](Word *from, unsigned n) {
            std::memcpy(data, from, n * sizeof(Word));
            data += n * sizeof(Word);
        });
    }

    void exchange(unsigned start, Word *data, unsigned count) {
        visit<false>(start, count, [&](Word *from, unsigned n) { data = std::swap_ranges(from, from + n, data); });
    }

    void discard(unsigned count, unsigned used) {
        assert(count <= used && used <= Capacity);
        if (count == used) {
            first = 0;
            return;
        }
        const unsigned skip = first + count;
        std::rotate(pages.begin(), pages.begin() + skip / Page, pages.begin() + allocated);
        first = skip % Page;
    }
};

} // namespace ps2::gs::gpu
