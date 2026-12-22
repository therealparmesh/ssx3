// Exercise the generator's admission boundary without game code or assets.
#define main vurecomp_main
#include "../recomp/vurecomp.cpp"
#undef main

#include "vu0_loop.hpp"
#include "vu1_programs.hpp"
#include <stdexcept>

namespace {
void expect(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}

void instruction(Program &p, unsigned pc, std::uint32_t lo, std::uint32_t hi) {
    std::memcpy(p.code.data() + pc, &lo, 4);
    std::memcpy(p.code.data() + pc + 4, &hi, 4);
}

Program fixture() {
    Program p{0, 16, std::vector<std::uint8_t>(4096)};
    for (unsigned pc = 0; pc < 4096; pc += 8) instruction(p, pc, 0x8000033Cu, 0x000002FFu);
    // Register-only arithmetic, followed by E and its required delay slot.
    const auto mul = (15u << 21) | (2u << 16) | (1u << 11) | (3u << 6) | 0x2Au;
    instruction(p, 16, 0x8000033Cu, mul);
    instruction(p, 16 + 14 * 8, 0x8000033Cu, 0x400002FFu);
    return p;
}

void check_vu0_entries() {
    const auto image = vu0_routine_image();
    const Program p{0, 256, {image.begin(), image.end()}};
    const auto accepts = [](const Program &q) { return vu0_calls(q, ps2::vu::reachable(q.code.data(), 4095, q.entry)); };
    expect(accepts(p), "Repeated calls with one preserved link register were rejected");
    constexpr unsigned nop = 0x2FFu;
    for (auto [pc, lo] : {std::pair{0u, (8u << 25) | (15u << 16)},     // Overwrite the link.
                          {8u, (0x28u << 25)},                         // Target the branch delay slot.
                          {8u, (0x28u << 25) | 30u},                   // Branch directly to the caller.
                          {24u, (0x21u << 25) | (15u << 16) | 0x7FCu}, // Recursive call.
                          {40u, (0x24u << 25) | (14u << 11)},          // Return through a different VI.
                          {48u, (8u << 25) | (5u << 16)},              // Nonempty return slot.
                          {264u, (8u << 25) | (15u << 16)},            // Write to the link in a delay slot.
                          {280u, (0x21u << 25) | (14u << 16) | 0x7DCu}}) {
        auto bad = p;
        instruction(bad, pc, lo, nop);
        expect(!accepts(bad), "Unsafe local call or return admitted");
    }
    const auto div = vu0_div_image();
    const Program q{0, 0, {div.begin(), div.end()}};
    expect(vu0_division(q), "Forward division was rejected");
    for (auto [pc, lo] :
         {std::pair{0u, 0x8000033Cu}, {8u, 0x800003BCu}, {104u, (0x29u << 25) | 0x7F2u}, {112u, 0x28u << 25}, {160u, 0x800003BCu}}) {
        auto bad = q;
        instruction(bad, pc, lo, nop);
        expect(!vu0_division(bad), "Unsafe Q producer or division exit admitted");
    }
}

void check_product_boundaries() {
    const auto code = vu1_products();
    const Program original{0, 0, std::vector<std::uint8_t>(code.begin(), code.end())};
    const auto folded = [](const Program &p) {
        std::string name;
        return generate(p, name).find("sum_products(") != std::string::npos;
    };
    expect(folded(original), "Ordered product chain was not recognized");
    auto p = original;
    p.entry = 8;
    std::string name;
    expect(generate(p, name).find("sum_products(nacc, (v4f)nacc,") != std::string::npos,
           "A chain starting with MADDA needs the incoming accumulator");
    p = original;
    instruction(p, 16, word(p.code, 16), word(p.code, 20) & ~(1u << 21));
    expect(!folded(p), "Merged through a partial accumulator write");
    for (unsigned lo : {0x14u << 25, 0x800006FCu, 0xFE000000u, 0x28u << 25}) {
        p = original;
        instruction(p, 16, lo, word(p.code, 20));
        expect(!folded(p), "Merged through a flag read, XGKICK, interpreter fallback or branch");
    }
    p = original;
    instruction(p, 32, (0x28u << 25) | 0x7FDu, word(p.code, 36)); // IBEQ back into the chain at PC 16
    const auto branched = generate(p, name);
    const auto at_16 = branched.find("L_0010:");
    const auto prod0 = branched.find("product0 = ");
    const auto fold = branched.find("sum_products(nacc, (v4f)nacc, product0, product1)");
    expect(at_16 != std::string::npos && prod0 != std::string::npos && prod0 > at_16 && fold != std::string::npos && fold > at_16 &&
               branched.find("product2") == std::string::npos,
           "Merged across a branch target");
}
} // namespace

int main() {
    try {
        check_product_boundaries();
        check_vu0_entries();
        // VF00.w is the only constant +1 broadcast. Keep the normalized
        // source snapshot even when the lower instruction writes VF01.
        constexpr auto fields = (7u << 21) | (1u << 11) | (3u << 6);
        const auto copy = upper(fields | 0x1Bu, true);
        expect(copy.pre == "const v4u uv = n1; " && copy.mask == 7 && copy.normalized && copy.sets_flags &&
                   copy.post.find("vsel(") != std::string::npos && copy.post.find("flags(r,") != std::string::npos,
               "MULw by VF00.w must preserve masked writes and flags");
        expect(upper(fields | 0x0Bu, true).pre.find("vaddn(nacc, n1)") != std::string::npos &&
                   upper(fields | 0x0Fu, true).pre.find("vsubn(nacc, n1)") != std::string::npos,
               "MADDw and MSUBw by VF00.w must retain the accumulator operation");
        for (const auto op : {0x18u, 0x19u, 0x1Au, 0x1Bu | (2u << 16), 0x2Au, 0x1Cu})
            expect(upper(fields | op, true).pre.find("vmuln(") != std::string::npos, "Folded a non-unit multiplier");

        // OPMSUB to VF00 can still produce flags. Only XYZ participate,
        // even when the encoded destination mask has all four lanes set.
        const auto discard = upper((15u << 21) | (5u << 16) | (4u << 11) | 0x2Eu, true);
        expect(discard.sets_flags && discard.pre.find("vmsubn(nacc,") != std::string::npos &&
                   discard.post.find("flags(r, uf, 14u)") != std::string::npos && discard.post.find("r.vf[0]") == std::string::npos,
               "OPMSUB to VF00 must retain XYZ flags without a register write");

        auto p = fixture();
        expect(vu0_bounded(p), "Bounded register-only program was rejected");
        std::string name;
        const auto without_flags = generate(p, name, true);
        expect(name.starts_with("vu0_") && without_flags.find("flags(r,") == std::string::npos,
               "VU0 code without whole-image flag readers changed its flag policy");
        instruction(p, 2048, 0x14u << 25, 0x000002FFu);
        const auto with_flags = generate(p, name, true);
        expect(with_flags.find("flags(r,") != std::string::npos, "A flag reader outside the executed block was ignored");

        p = fixture();
        p.entry = 17;
        expect(!vu0_bounded(p), "Unaligned entry accepted");
        p.entry = 4096;
        expect(!vu0_bounded(p), "Entry outside VU0 code accepted");
        p = fixture();
        instruction(p, 16, 0x8000033Cu, 0x400002FFu);
        expect(!vu0_bounded(p), "Short program accepted despite guard overhead");
        p = fixture();
        instruction(p, 128, 0x8000033Cu, 0x000002FFu);
        expect(!vu0_bounded(p), "Unbounded program accepted");

        // VI3 starts at ten. Decrement it before the VI delay window,
        // with a post-increment store in the branch delay slot.
        p = fixture();
        constexpr unsigned nop = 0x000002FFu, init = (8u << 25) | (3u << 16), dec = (9u << 25) | (3u << 16) | (3u << 11) | 1u;
        constexpr unsigned branch = (0x2Du << 25) | (3u << 11) | 0x7F6u; // 96 -> 24
        instruction(p, 16, init | 10u, nop);
        instruction(p, 24, 0x01F22800u, nop); // LQ
        instruction(p, 32, 0x81FC237Cu, nop); // LQI
        instruction(p, 80, dec, nop);
        instruction(p, 96, branch, nop);
        instruction(p, 104, 0x81E7937Du, nop); // SQI
        expect(vu0_bounded(p), "Counted VU0 loop rejected");
        const auto loop = generate(p, name, true);
        expect(loop.find("qword<256>(") != std::string::npos && loop.find("qword(mem,") == std::string::npos,
               "VU0 transfers must wrap at 4 KiB");
        for (auto [pc, lo] : {std::pair{16u, init},
                              {16u, init | 1025u},
                              {16u, init | (1u << 11) | 10u},
                              {80u, 0x8000033Cu},
                              {88u, dec},
                              {104u, dec},
                              {104u, 0x81E3937Du},
                              {96u, branch + 9u},
                              {96u, branch - 1u},
                              {64u, branch}}) {
            auto unsafe = p;
            instruction(unsafe, pc, lo, nop);
            expect(!vu0_bounded(unsafe), "Unsafe counter or control flow accepted");
        }
        instruction(p, 104, 0x81E7937Du, 0x400002FFu);
        expect(!vu0_bounded(p), "End in a branch delay slot accepted");

        // A comparison may only branch to an independently validated exit.
        p = fixture();
        constexpr unsigned compare = (0x28u << 25) | (1u << 11) | 17u;
        instruction(p, 16, compare, nop); // 16 -> 160
        instruction(p, 160, init | 2u, nop | 0x40000000u);
        expect(vu0_bounded(p), "Forward constant exit rejected");
        instruction(p, 168, 0x800003BCu, nop);
        expect(!vu0_bounded(p), "Unsafe exit delay slot accepted");
        instruction(p, 168, 0x8000033Cu, nop);
        instruction(p, 160, init | 2u, nop);
        expect(!vu0_bounded(p), "Exit without an end instruction accepted");
        instruction(p, 160, init | 2u, nop | 0x40000000u);
        p.entry = 0;
        instruction(p, 0, compare + 2u, nop);
        instruction(p, 8, compare + 1u, nop);
        expect(!vu0_bounded(p), "Second branch in the entry branch delay slot accepted");

        const auto image = vu0_call_image();
        Program call{0, 256, {image.begin(), image.end()}};
        expect(vu0_leaf(call).size() == 18, "Straight-line leaf rejected");
        for (unsigned pc : {0u, 120u, 264u}) {
            auto unsafe = call;
            instruction(unsafe, pc, (8u << 25) | (15u << 16), nop);
            expect(vu0_leaf(unsafe).empty(), "Overwritten link or nonempty delay slot admitted");
        }
        instruction(call, 104, 0x8000033Cu, 0x01C109FFu);
        expect(vu0_leaf(call).empty(), "Leaf with pending clip state admitted");

        for (const auto lo : {0x20u << 25, 0x24u << 25, 0x04u << 25, 0x01u << 25, 0x800003BCu, 0x800003FCu, 0x800006FCu}) {
            p = fixture();
            instruction(p, 24, lo, 0x000002FFu);
            expect(!vu0_bounded(p), "Unsupported branch, memory, Q or hardware instruction accepted");
        }
        p = fixture();
        instruction(p, 136, 0x20u << 25, 0x000002FFu);
        expect(!vu0_bounded(p), "Branch in E delay slot accepted");
        for (const auto hi : {0x0000001Cu, 0x00000030u, 0x000007FFu}) {
            p = fixture();
            instruction(p, 24, 0x8000033Cu, hi);
            expect(!vu0_bounded(p), "Q read or unsupported upper instruction accepted");
        }
        std::puts("VU0 admission, end-delay and whole-image flag policy passed");
    } catch (const std::exception &error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
