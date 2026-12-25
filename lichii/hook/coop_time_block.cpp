// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_time_block.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

#include "coop_brain_state.h"
#include "coop_fairy.h"
#include "coop_logic_set.h"

namespace CoopTimeBlock {

namespace {
constexpr std::array kSigns = std::to_array<Sign>({
    {10944141327475646774ull, 0x13507ad4, false, false},  // Spirit Temple room 16, linked to the next
    {282862333568476644ull, 0xc46094ca, true, false},
    {11723591217473557144ull, 0x99357d5d, false, true},   // Spirit Temple room 22 (.._Room22_MarkBlock_Appear)
    {4923622512860446091ull, 0x3a43ca37, false, false},   // Gerudo Training Ground room 6, linked to the next
    {3280895279059699505ull, 0x4372b4f3, false, false},
    {14142504315033903691ull, 0xe747e584, true, false},   // room 9, once only
    {990288263593475218ull, 0x66b1fd56, true, false},     // Forest Temple, once only
    {2746495421777107222ull, 0x706376bf, true, false},    // Fire Temple room 11, once only
    {13965138192752257772ull, 0xea2c02b1, true, false},   // Fire Temple room 1, linked to the next
    {17299931325276432152ull, 0xbb96f8b7, false, false},
    {10005195530866645031ull, 0x8288b586, false, false},  // Ice Cavern
    {5248675950647315553ull, 0xbf9a59f0, true, false},    // Sacred Forest Meadow, once only
    {12822736547740863902ull, 0xe14ddd71, false, false},  // inside Ganon's Castle
});

template <typename T>
bool Get(CoopPuppet::Guest& guest, std::uint64_t at, T& out) {
    return guest.Read(at, &out, sizeof out);
}
}  // namespace

std::span<const Sign> Signs() {
    return kSigns;
}

const Sign* FindSign(std::uint64_t hash) {
    const auto it = std::find_if(kSigns.begin(), kSigns.end(), [hash](const Sign& s) { return s.hash == hash; });
    return it == kSigns.end() ? nullptr : &*it;
}

std::optional<bool> IsActive(CoopPuppet::Guest& guest, std::uint64_t actor) {
    namespace bb = CoopBrainState::addr;
    constexpr char kName[] = "isActive";
    std::uint64_t components = 0, holder = 0, board = 0, names = 0, values = 0;
    std::int32_t name_count = 0, value_count = 0;
    if (!Get(guest, actor + bb::kActorComponents, components) || components == 0 || !Get(guest, components, holder) ||
        holder == 0 || !Get(guest, holder + bb::kHolderBlackboard, board) || board == 0 || board == ~std::uint64_t{0} ||
        !Get(guest, board + bb::kBoolNameCount, name_count) || !Get(guest, board + bb::kBoolNames, names) ||
        !Get(guest, board + bb::kBoolValueCount, value_count) || !Get(guest, board + bb::kBoolValues, values) ||
        names == 0 || values == 0 || name_count <= 0 || name_count > bb::kMaxNames) {
        return std::nullopt;
    }
    for (std::int32_t i = 0; i < std::min(name_count, value_count); ++i) {
        const auto at = static_cast<std::uint64_t>(i);
        std::uint64_t name = 0;
        std::array<char, sizeof kName> text{};
        if (!Get(guest, names + at * 8, name) || name == 0 || !guest.Read(name, text.data(), text.size()) ||
            std::memcmp(text.data(), kName, sizeof kName) != 0) {
            continue;
        }
        std::uint8_t value = 0;
        if (!Get(guest, values + at, value)) return std::nullopt;
        return value != 0;
    }
    return std::nullopt;
}

void Switcher::Want(const std::vector<Seen>& signs, bool event, std::uint64_t main, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    main_ = main;
    wanted_ms_ = now_ms;
    event_ = event;
    std::map<std::uint64_t, State> next;
    for (const Seen& s : signs) {
        const Sign* sign = FindSign(s.hash);
        if (sign == nullptr) continue;
        State state;
        if (const auto it = signs_.find(s.address); it != signs_.end() && it->second.seen.hash == s.hash) {
            state = it->second;
            if (sign->on_rise && state.seen.flag == false && s.flag == true) state.rose = true;
        }
        state.seen = s;
        next.emplace(s.address, state);
    }
    signs_ = std::move(next);
}

std::optional<CoopPuppet::Call> Switcher::Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                               std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    if (after_call) {
        if (asked_malloc_) {
            asked_malloc_ = false;
            failed_ = result == 0;
            block_ = result;
        }
        return std::nullopt;  // one call a frame
    }
    if (failed_ || main_ == 0 || signs_.empty() || now_ms > wanted_ms_ + kWantMs ||
        now_ms < looked_ms_ + kLookEveryMs) {
        return std::nullopt;
    }
    if (block_ == 0) {
        asked_malloc_ = true;
        CoopPuppet::Call c;
        c.function = main_ + CoopLogicSet::addr::kMalloc;
        c.x[0] = addr::kBlockSize;
        return c;
    }
    looked_ms_ = now_ms;
    for (auto& [actor, state] : signs_) {
        const Sign* sign = FindSign(state.seen.hash);
        const auto active = sign != nullptr && state.seen.flag && CoopFairy::ActorPresent(guest, actor)
                                ? IsActive(guest, actor)
                                : std::nullopt;
        const bool want = sign != nullptr && (sign->starts_active != state.seen.flag.value_or(false));
        if (!active || event_ || (sign->on_rise && !state.rose) || *active == want) {
            state.differs_ms = 0;
            state.sends = 0;
            if (active && *active == want) state.rose = false;
            continue;
        }
        if (state.differs_ms == 0) state.differs_ms = now_ms;
        if (now_ms < state.differs_ms + kSettleMs || state.sends >= kMaxSends ||
            (state.sends > 0 && now_ms < state.sent_ms + kAgainMs)) {
            continue;
        }
        std::uint32_t id = ~0u;
        if (!Get(guest, actor + addr::kTransceiverId, id) || id == ~0u) continue;
        const std::array<std::uint32_t, 3> header{id, addr::kSwitchMessage, 0};
        const std::uint32_t payload = 0;
        if (!guest.Write(block_ + addr::kHeader, header.data(), sizeof header) ||
            !guest.Write(block_ + addr::kPayload, &payload, sizeof payload)) {
            continue;
        }
        state.sent_ms = now_ms;
        ++state.sends;
        told_.push_back({state.seen.hash, want});
        CoopPuppet::Call c;
        c.function = main_ + addr::kSend;
        c.x[0] = actor + addr::kTransceiver;
        c.x[2] = block_ + addr::kHeader;
        c.x[3] = block_ + addr::kPayload;
        return c;
    }
    return std::nullopt;
}

std::vector<Switcher::Told> Switcher::TakeTold() {
    std::lock_guard lock(mutex_);
    return std::exchange(told_, {});
}

Switcher& TheSwitcher() {
    static Switcher switcher;
    return switcher;
}

}  // namespace CoopTimeBlock
