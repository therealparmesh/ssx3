#include "hw.hpp"
#include "vif.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {
using Word = std::uint32_t;
constexpr Word row[] = {0xaabbccdd, 0x01234567, 0x89abcdef, 0x3f800000};

bool split_unpack(int unit) {
    auto *memory = unit ? ps2::g_vu1_mem : ps2::g_vu0_mem;
    const auto send = [unit](const Word *p, Word count) { ps2::vif::transfer(unit, reinterpret_cast<const std::uint8_t *>(p), count); };
    constexpr Word payload[] = {1, 2, 3, 4, 5, 6, 7, 8, 0x0700002a, 0, 0, 0};
    for (Word first : {1u, 2u, 3u}) {
        ps2::vif::reset();
        std::memset(memory, 0, 32);
        // Two V4-32 vectors with an interrupt. The last quadword is a
        // following MARK that must wait even if it arrives with the payload.
        constexpr Word tag[] = {0x01000101, 0, 0, 0xec020000};
        send(tag, 1);
        if (ps2::vif::stalled(unit) || memory[0]) return false;
        send(payload, first);
        if (first == 1 && (ps2::vif::stalled(unit) || memory[0])) return false;
        if (first < 3) send(payload + first * 4, 3 - first);
        if (!ps2::vif::stalled(unit) || ps2::vif::read(unit, 0x80) != tag[3] || ps2::vif::read(unit, 0x30) != 0 ||
            std::memcmp(memory, payload, 32) != 0)
            return false;
        ps2::vif::write(unit, 0x10, 8);
        if (ps2::vif::stalled(unit) || ps2::vif::read(unit, 0x30) != 42) return false;
    }
    return true;
}

bool transfer_matches(int unit, std::vector<Word> &packet, const std::vector<Word> &expected) {
    const auto *memory = unit ? ps2::g_vu1_mem : ps2::g_vu0_mem;
    while (packet.size() % 4) packet.push_back(0);
    ps2::vif::reset();
    ps2::vif::transfer(unit, reinterpret_cast<const std::uint8_t *>(packet.data()), packet.size() / 4);
    return std::memcmp(memory, expected.data(), expected.size() * sizeof(Word)) == 0;
}

bool check(int unit, Word lanes, Word bits, Word stride, Word count, bool usn, Word mask, Word width = 1, Word mode = 0) {
    auto *memory = unit ? ps2::g_vu1_mem : ps2::g_vu0_mem;
    const Word capacity = unit ? 1024 : 256, start = capacity - 2;
    std::vector<Word> expected(capacity * 4, 0x12345678);
    std::memcpy(memory, expected.data(), expected.size() * sizeof(Word));
    const Word op = 0x70 + (lanes - 1) * 4 + (bits == 16);
    std::vector<Word> packet = {0x01000000 | (width << 8) | stride,
                                0x05000000 | mode,
                                0x20000000,
                                mask,
                                0x30000000,
                                row[0],
                                row[1],
                                row[2],
                                row[3],
                                op << 24 | (count & 255) << 16 | Word(usn) << 14 | start};
    for (Word n = 0; n < count; ++n) {
        Word x[4]{};
        for (Word j = 0; j < lanes; ++j) {
            const Word index = n * lanes + j;
            Word v = 0x8000u + index * 0x7625ab37u;
            if (bits == 16) {
                v &= 0xffff;
                if (index & 1)
                    packet.back() |= v << 16;
                else
                    packet.push_back(v);
                if (!usn && (v & 0x8000)) v |= 0xffff0000u;
            } else
                packet.push_back(v);
            x[j] = v;
        }
        if (lanes == 2) {
            x[2] = x[0];
            x[3] = x[1];
        }
        const Word cycle = n % width;
        const Word addr = (start + stride * (n / width) + cycle) % capacity;
        for (Word j = 0; j < 4; ++j) {
            const Word rule = (mask >> (8 * cycle + 2 * j)) & 3;
            Word &dest = expected[addr * 4 + j];
            if (rule == 0) dest = x[j] + (mode ? row[j] : 0);
            if (rule == 1) dest = row[j];
            if (rule == 2) dest = 0; // COL defaults to zero.
        }
    }
    return transfer_matches(unit, packet, expected);
}

bool check_four(int unit, Word bits, Word width, Word stride, Word count, bool usn) {
    auto *memory = unit ? ps2::g_vu1_mem : ps2::g_vu0_mem;
    const Word capacity = unit ? 1024 : 256, start = capacity - 1;
    std::vector<Word> expected(capacity * 4, 0xdeadbeef);
    std::memcpy(memory, expected.data(), expected.size() * sizeof(Word));
    const Word op = bits == 5 ? 0x6fu : 0x6du;
    std::vector<Word> packet = {0x01000000 | width << 8 | stride, op << 24 | (count & 255) << 16 | Word(usn) << 14 | start};
    for (Word n = 0; n < count; ++n) {
        const auto addr = (start + stride * (n / width) + n % width) % capacity;
        const Word lanes = bits == 5 ? 1 : 4;
        for (Word j = 0; j < lanes; ++j) {
            const Word index = n * lanes + j;
            const Word v = (index * 0x473b + 0x8000) & 0xffff;
            if (index & 1)
                packet.back() |= v << 16;
            else
                packet.push_back(v);
            if (bits == 5) {
                for (Word k = 0; k < 3; ++k) expected[addr * 4 + k] = ((v >> (5 * k)) & 31) * 8;
                expected[addr * 4 + 3] = (v >> 15) * 128;
            } else
                expected[addr * 4 + j] = usn || v < 32768 ? v : v | 0xffff0000u;
        }
    }
    return transfer_matches(unit, packet, expected);
}
} // namespace

int main() {
    for (int unit : {0, 1}) {
        if (!split_unpack(unit)) {
            std::fprintf(stderr, "VIF%d split UNPACK, interrupt or resume failed\n", unit);
            return 1;
        }
        for (Word bits : {5, 16}) {
            for (Word width : {1, 2, 4}) {
                for (Word stride : {width, width + 2, 255u}) {
                    for (Word count : {1, 63, 256}) {
                        for (bool usn : {false, true}) {
                            if (!check_four(unit, bits, width, stride, count, usn)) {
                                std::fprintf(stderr, "VIF%d V4-%u width=%u stride=%u count=%u unsigned=%d\n", unit, bits, width, stride,
                                             count, usn);
                                return 1;
                            }
                        }
                    }
                }
            }
        }
        for (Word lanes : {2, 3}) {
            for (Word bits : {16, 32}) {
                // A changing mask row or active STMOD must use the general decoder.
                const Word mask = lanes == 3 ? 0xffaabb40u : 0x98765450u;
                if (!check(unit, lanes, bits, 3, 63, false, mask, 2) || !check(unit, lanes, bits, 3, 63, false, mask, 1, 1)) return 1;
                for (Word stride : {1, 3, 255}) {
                    for (Word count : {1, 3, 63, 256}) {
                        for (bool usn : {false, true}) {
                            for (Word pattern : {0x40404040u, 0x50505050u, 0xffaabb40u, 0x98765450u, 0xc0u}) {
                                if (check(unit, lanes, bits, stride, count, usn, pattern)) continue;
                                std::fprintf(stderr, "VIF%d V%u-%u stride=%u count=%u unsigned=%d mask=%08x\n", unit, lanes, bits, stride,
                                             count, usn, pattern);
                                return 1;
                            }
                        }
                    }
                }
            }
        }
    }
}
