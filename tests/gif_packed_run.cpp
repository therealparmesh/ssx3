// Exercise the real GIF parser, packed commands and dry-run scanning.
#ifndef PS2_TEST_GIF_SOURCE
#define PS2_TEST_GIF_SOURCE "../runtime/src/gs/gif.cpp"
#endif
#include PS2_TEST_GIF_SOURCE
#include <cassert>
#include <emscripten.h>

namespace {
struct Event {
    unsigned kind, reg;
    ps2::Reg128 value;
};
std::vector<Event> emitted;
unsigned downloads = 0;
bool allow_download = false;
} // namespace
namespace ps2::gs {
State g_state{};
std::vector<std::uint64_t> signals;
void signal(std::uint32_t reg, std::uint64_t value) {
    assert(reg == 0x61);
    signals.push_back(value);
}
void write(std::uint32_t reg, std::uint64_t value) {
    Event event{};
    event.kind = 1;
    event.reg = reg;
    event.value.d[0] = value;
    emitted.push_back(event);
    if (reg == 0x53 && (value & 3u) == 1) {
        assert(allow_download);
        ++downloads;
        emscripten_sleep(5);
    }
}
void write_packed(std::uint32_t reg, const Reg128 &value) {
    emitted.push_back({2, reg, value});
    if (reg == 0xe) write(value.d[1] & 255, value.d[0]);
}
unsigned runs = 0;
void write_textured_vertices(const std::uint8_t *data, std::uint32_t count) {
    ++runs;
    for (unsigned i = 0; i < count; ++i) {
        for (unsigned reg : {2u, 1u, 4u}) {
            Reg128 q;
            std::memcpy(&q, data, 16);
            write_packed(reg, q);
            data += 16;
        }
    }
}
void write_image(const std::uint8_t *data, std::uint32_t count) {
    for (unsigned i = 0; i < count; ++i) {
        Event event{};
        event.kind = 3;
        std::memcpy(&event.value, data + i * 16, 16);
        emitted.push_back(event);
    }
}
} // namespace ps2::gs
namespace {
ps2::Reg128 tag(unsigned flag, unsigned nreg, unsigned loops, std::uint64_t regs) {
    ps2::Reg128 value{};
    value.d[0] = loops | (1ull << 15) | (std::uint64_t(flag) << 58) | (std::uint64_t(nreg & 15) << 60);
    value.d[1] = regs;
    return value;
}
void check(const std::vector<ps2::Reg128> &stream, const std::vector<Event> &expected, unsigned fragment) {
    emitted.clear();
    ps2::gif::render_reset();
    ps2::gs::g_state.q = 0;
    for (unsigned i = 0; i < stream.size();) {
        const unsigned size = std::min<unsigned>(fragment, stream.size() - i);
        ps2::gif::render(1, reinterpret_cast<const std::uint8_t *>(stream.data() + i), size);
        i += size;
    }
    assert(!ps2::gif::busy(1) && ps2::gs::g_state.q == 1.0f && emitted.size() == expected.size());
    for (unsigned i = 0; i < expected.size(); ++i)
        assert(emitted[i].kind == expected[i].kind && emitted[i].reg == expected[i].reg &&
               std::memcmp(&emitted[i].value, &expected[i].value, 16) == 0);
}
} // namespace
int main() {
    for (unsigned count = 1; count <= 16; ++count)
        for (unsigned pos = 0; pos < 16; ++pos)
            for (unsigned selector = 0; selector < 16; ++selector) {
                const auto regs = std::uint64_t(selector) << (pos * 4);
                assert(ps2::gif::has_address_data(regs, count) == (pos < count && selector == 14));
            }
    unsigned cases = 0;
    for (unsigned flag = 0; flag < 4; ++flag)
        for (unsigned nreg = 1; nreg <= 16; ++nreg) {
            std::uint64_t regs = 0;
            for (unsigned i = 0; i < nreg; ++i) regs |= std::uint64_t(i) << (i * 4);
            std::vector<ps2::Reg128> stream{tag(0, 16, 0, 0), tag(flag, nreg, 3, regs)};
            std::vector<Event> expected;
            const unsigned entries = flag < 2 ? nreg * 3 : 3;
            for (unsigned i = 0; i < entries; ++i) {
                const unsigned reg = i % nreg;
                ps2::Reg128 value{};
                value.d[0] = 0x879abcdef0000000ull + i;
                value.d[1] = reg == 14 ? 0x61 : 0x123456789abcdef0ull + i;
                if (flag == 1) {
                    if (!(i & 1)) stream.push_back({});
                    stream.back().d[i & 1] = value.d[0];
                    value.d[1] = 0;
                } else
                    stream.push_back(value);
                expected.push_back({flag == 0 ? 2u : flag == 1 ? 1u : 3u, flag < 2 ? reg : 0, value});
                if (flag == 0 && reg == 14) {
                    value.d[1] = 0;
                    expected.push_back({1, 0x61, value});
                }
            }
            emitted.clear();
            ps2::gif::Path probe_path{};
            ps2::gif::ProbeSink probe;
            ps2::gif::walk(probe_path, reinterpret_cast<const std::uint8_t *>(stream.data()), stream.size(), probe);
            assert(emitted.empty()); // A non-graphics sink must never take the GS shortcut.
            for (unsigned fragment : {1u, 2u, 3u, 7u, 16u, 1000u}) {
                check(stream, expected, fragment);
                ps2::gif::Path scanned{}, reference{};
                ps2::gs::signals.clear();
                for (unsigned start = 0; start < stream.size(); start += fragment) {
                    const auto count = std::min<unsigned>(fragment, stream.size() - start);
                    const auto *src = reinterpret_cast<const std::uint8_t *>(stream.data() + start);
                    ps2::gif::scan(scanned, src, count);
                    ps2::gif::walk(reference, src, count, probe);
                    assert(scanned.active == reference.active && scanned.loop == reference.loop && scanned.reg == reference.reg);
                }
                std::vector<std::uint64_t> signals;
                for (const auto &event : expected)
                    if (event.kind == 1 && event.reg == 0x61) signals.push_back(event.value.d[0]);
                assert(ps2::gs::signals == signals);

                // A deferred texture can span transfers. Leave the following
                // packet (including its signal) untouched until the next call.
                auto pending = stream;
                pending.front().d[0] &= ~(1ull << 15);
                pending.push_back(tag(0, 1, 1, 0xe));
                ps2::Reg128 signal{};
                signal.d[0] = 123456;
                signal.d[1] = 0x61;
                pending.push_back(signal);
                ps2::gs::signals.clear();
                ps2::gif::Path cursor{};
                cursor.eop = true;
                const auto *data = reinterpret_cast<const std::uint8_t *>(pending.data());
                unsigned offset = 0;
                do {
                    const auto count = std::min<unsigned>(fragment, pending.size() - offset);
                    const auto consumed = ps2::gif::scan<true>(cursor, data + offset * 16, count);
                    assert(consumed && consumed <= count);
                    offset += consumed;
                } while (cursor.active || !cursor.eop);
                assert(offset == stream.size() && ps2::gs::signals == signals);
                assert(ps2::gif::scan<true>(cursor, data + offset * 16, 2) == 2);
                signals.push_back(signal.d[0]);
                assert(ps2::gs::signals == signals);
                ++cases;
            }
        }
    {
        std::vector<ps2::Reg128> batch{tag(0, 3, 17, 0xfff412)};
        std::vector<Event> expected;
        for (unsigned i = 0; i < 17; ++i)
            for (unsigned reg : {2u, 1u, 4u}) {
                ps2::Reg128 q{};
                q.w[0] = i;
                q.w[3] = reg;
                batch.push_back(q);
                expected.push_back({2, reg, q});
            }
        ps2::gif::Path probe_path{};
        ps2::gif::ProbeSink probe;
        ps2::gif::walk(probe_path, reinterpret_cast<const std::uint8_t *>(batch.data()), batch.size(), probe);
        assert(!ps2::gs::runs);
        for (unsigned fragment = 1; fragment <= batch.size(); ++fragment) check(batch, expected, fragment);
        assert(bool(ps2::gs::runs) == !ps2::gif::kDiagnostics);
    }
    {
        // Exercise the actual queue handoff. Resume an unfinished image,
        // then release a zero-length tag and a signal on separate unmaskings.
        using namespace ps2;
        auto &queue = gs::queue::render();
        queue.start(256);
        std::vector<Reg128> packets{tag(2, 1, 2, 0), {}, {}, tag(0, 1, 0, 0), tag(0, 1, 1, 0xe), {}};
        packets[5].d[0] = 42;
        packets[5].d[1] = 0x61;
        gs::signals.clear();
        unsigned offset = 0;
        const auto release = [&](unsigned expected) {
            gif::set_path3_masked(false);
            gs::queue::Header header{};
            const std::uint8_t *payload = nullptr;
            assert(queue.peek(header, payload));
            assert(header.type == gs::queue::kGif && header.arg0 == 3 && header.arg1 == expected && header.bytes == expected * 16);
            assert(std::memcmp(payload, packets.data() + offset, header.bytes) == 0);
            offset += expected;
            queue.pop(header);
            assert(!queue.peek(header, payload));
        };
        gif::set_path3_masked(true);
        gif::transfer(3, reinterpret_cast<const std::uint8_t *>(packets.data()), 2);
        release(2);
        gif::set_path3_masked(true);
        gif::transfer(3, reinterpret_cast<const std::uint8_t *>(packets.data() + 2), 4);
        release(1);
        assert(gs::signals.empty());
        gif::set_path3_masked(true);
        release(1);
        assert(gs::signals.empty());
        gif::set_path3_masked(true);
        release(2);
        assert(gs::signals.size() == 1 && gs::signals.front() == 42);
    }
    allow_download = true;
    std::vector<ps2::Reg128> stream{tag(0, 3, 2, 0x5e1), {}, {}, {}, {}, {}, {}};
    stream[2].d[0] = stream[5].d[0] = 1;
    stream[2].d[1] = stream[5].d[1] = 0x53;
    EM_ASM({ Module.qaGifTimerProgress = false; setTimeout(() => { Module.qaGifTimerProgress = true; }, 0); });
    emitted.clear();
    ps2::gif::render_reset();
    ps2::gif::render(1, reinterpret_cast<const std::uint8_t *>(stream.data()), stream.size());
    assert(downloads == 2 && emitted.size() == 8 && !ps2::gif::busy(1));
    assert(EM_ASM_INT({ return Module.qaGifTimerProgress ? 1 : 0; }));
    std::printf("PASS: %u packet/fragment cases, NREG16, zero-loop tags and A/D suspension with timer progress\n", cases);
}
