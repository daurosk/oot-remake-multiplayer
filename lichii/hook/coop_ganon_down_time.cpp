// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_ganon_down_time.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace CoopGanonDownTime {
namespace {

template <typename T>
T Get(const Read& read, std::uint64_t at) {
    T v{};
    return at != 0 && read(at, &v, sizeof v) ? v : T{};
}
std::uint64_t Next(const Read& read, std::uint64_t base, std::uint64_t offset) {
    return base != 0 ? Get<std::uint64_t>(read, base + offset) : 0;
}
Times TimesAt(const Read& read, std::uint64_t entry) {
    return {Get<float>(read, entry + addr::kBefore), Get<float>(read, entry + addr::kAfter),
            Get<float>(read, entry + addr::kMore)};
}
bool Plausible(float v) { return std::isfinite(v) && v >= 0.0f && v < CoopGohmaBrood::kMostPlausible; }

bool Put(const Write& write, std::uint64_t entry, const Times& t) {
    return write(entry + addr::kBefore, t.before) && write(entry + addr::kAfter, t.after) &&
           write(entry + addr::kMore, t.more);
}

}  // namespace

std::uint64_t EntryOf(std::uint64_t ganon, std::uint64_t main, const Read& read) {
    namespace B = CoopGohmaBrood::addr;
    const std::uint64_t params = Next(read, Next(read, ganon, B::kComponents), B::kParams);
    const std::uint64_t list = Next(read, params, B::kParamList);
    const std::uint32_t count = params != 0 ? Get<std::uint32_t>(read, params + B::kParamCount) : 0;
    std::uint64_t object = 0;
    for (std::uint32_t i = 0; list != 0 && i < std::min(count, 64u); ++i) {
        const std::uint64_t slot = Next(read, list, 8ull * i);
        if (slot != 0 && Get<std::uint32_t>(read, slot) == addr::kBossCommonHash) {
            object = Next(read, Next(read, slot, 8), B::kResourceParam);
            break;
        }
    }
    if (object == 0 || Get<std::uint64_t>(read, object) != main + addr::kBossCommonVtable ||
        Get<std::uint8_t>(read, object + addr::kTimesSet) != 1) {
        return 0;
    }
    std::uint64_t node = Next(read, object + addr::kTimes, addr::kTreeRoot);
    for (int depth = 0; node != 0 && depth < 16; ++depth) {
        const std::uint64_t hash = Get<std::uint64_t>(read, node + addr::kNodeHash);
        if (hash == addr::kLightArrowHash) {
            const std::uint64_t entry = Next(read, node, addr::kNodeEntry);
            const bool all_set = entry != 0 && Get<std::uint8_t>(read, entry + addr::kBeforeSet) == 1 &&
                                 Get<std::uint8_t>(read, entry + addr::kAfterSet) == 1 &&
                                 Get<std::uint8_t>(read, entry + addr::kMoreSet) == 1;
            return all_set ? entry : 0;
        }
        node = Next(read, node, addr::kLightArrowHash < hash ? addr::kNodeLess : addr::kNodeMore);
    }
    return 0;
}

Keeper::Did Keeper::Set(std::uint64_t ganon, std::uint64_t main, const Read& read, const Write& write) {
    if (entry_ != 0 && Get<std::uint64_t>(read, entry_) == vtable_ && TimesAt(read, entry_) == kRaid) {
        return Did::nothing;
    }
    const std::uint64_t entry = EntryOf(ganon, main, read);
    const Times now = entry != 0 ? TimesAt(read, entry) : Times{};
    if (entry == 0 || !Plausible(now.before) || !Plausible(now.after) || !Plausible(now.more)) {
        return std::exchange(missed_, ganon) == ganon ? Did::nothing : Did::not_found;
    }
    if (now != kRaid) {  // (ours already: another body of his, the same parameters)
        was_ = now;
    }
    if (!Put(write, entry, kRaid)) {
        return Did::nothing;
    }
    entry_ = entry;
    vtable_ = Get<std::uint64_t>(read, entry);
    missed_ = 0;
    return Did::set;
}

bool Keeper::Restore(const Read& read, const Write& write) {
    const std::uint64_t entry = std::exchange(entry_, 0);
    missed_ = 0;
    return entry != 0 && Get<std::uint64_t>(read, entry) == vtable_ && TimesAt(read, entry) == kRaid &&
           Put(write, entry, was_);
}

}  // namespace CoopGanonDownTime
