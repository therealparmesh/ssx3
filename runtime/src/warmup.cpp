#include "ps2/warmup.hpp"

#include <algorithm>
#include <vector>

namespace ps2 {
namespace {
std::vector<CodeWarmup> g_warmups;
std::vector<BatchedWarmup> g_batches;

template <typename T> void add_once(std::vector<T> &callbacks, T function) {
    if (function && std::find(callbacks.begin(), callbacks.end(), function) == callbacks.end()) callbacks.push_back(function);
}
} // namespace

void register_code_warmup(CodeWarmup function) { add_once(g_warmups, function); }
void register_batched_warmup(BatchedWarmup function) { add_once(g_batches, function); }

void warm_generated_code(unsigned passes) {
    // Reuse the same scratch registers and indirect call target across a
    // short run, then let other units start compiling before returning.
    while (passes) {
        const unsigned count = std::min(passes, 512u);
        for (const auto function : g_batches) function(count);
        if (!g_warmups.empty()) {
            for (unsigned i = 0; i < count; ++i)
                for (const auto function : g_warmups) function();
        }
        passes -= count;
    }
}

} // namespace ps2
