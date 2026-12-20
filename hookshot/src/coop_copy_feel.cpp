// Copy feel (reports/design-copy-feel-guards-0142.md phase 1; coop_copy_feel.h).
#include "coop_copy_feel.h"

namespace CoopCopyFeel {

std::optional<std::size_t> RowOf(std::uint32_t id) {
    for (std::size_t i = 0; i < kRows.size(); ++i)
        if (kRows[i].id == id) return i;
    return std::nullopt;
}

std::optional<NewCaller> Counters::Count(std::size_t row, std::size_t kind, std::uint32_t bits, std::uint64_t actor,
                                         std::uint64_t caller) {
    if (row >= kFeels || kind >= kKinds) return std::nullopt;
    n_[row][kind].fetch_add(1, std::memory_order_relaxed);
    // The key: request, caller, kind (never 0: a 0 word is a free one).
    std::uint64_t key = (caller * 0x9e3779b97f4a7c15ull) ^ (static_cast<std::uint64_t>(row + 1) << 56) ^
                        (static_cast<std::uint64_t>(kind + 1) << 48);
    key ^= key >> 29;
    if (key == 0) key = 1;
    const std::size_t start = static_cast<std::size_t>(key % kCallers);
    for (std::size_t i = 0; i < kCallers; ++i) {
        auto& w = keys_[(start + i) % kCallers];
        std::uint64_t have = w.load(std::memory_order_relaxed);
        if (have == key) return std::nullopt;
        if (have == 0) {
            if (w.compare_exchange_strong(have, key, std::memory_order_relaxed)) {
                callers_n_.fetch_add(1, std::memory_order_relaxed);
                return NewCaller{row, caller, bits, actor};
            }
            if (have == key) return std::nullopt;
        }
    }
    callers_full_.store(1, std::memory_order_relaxed);
    return std::nullopt;
}

Totals Counters::Now() const {
    Totals t{};
    for (std::size_t r = 0; r < kFeels; ++r)
        for (std::size_t k = 0; k < kKinds; ++k) t[r][k] = n_[r][k].load(std::memory_order_relaxed);
    return t;
}

Refused Counters::RefusedNow() const {
    Refused r{};
    for (std::size_t i = 0; i < kFeels; ++i) r[i] = refused_[i].load(std::memory_order_relaxed);
    return r;
}

std::string Line(const Totals& t, std::uint64_t callers, bool callers_full, const Refused& refused) {
    std::string s = "copy ctx: feel (totals):";
    for (std::size_t r = 0; r < kFeels; ++r) {
        s += r == 0 ? " " : "; ";
        s += kRows[r].name;
        s += " copy " + std::to_string(t[r][0]) + " seat " + std::to_string(t[r][1]) + " named " +
             std::to_string(t[r][2]);
    }
    s += "; callers " + std::to_string(callers);
    if (callers_full) s += " (caller list full)";
    bool any = false;
    for (std::uint64_t n : refused) any = any || n != 0;
    if (any) {
        s += "; refused";
        for (std::size_t r = 0; r < kFeels; ++r)
            s += std::string(" ") + std::string(kRows[r].name) + " " + std::to_string(refused[r]);
    }
    return s;
}

}  // namespace CoopCopyFeel
