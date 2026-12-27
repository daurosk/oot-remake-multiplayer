// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_story_elite.h"

#include <algorithm>

#include "coop_rogue_elite.h"

namespace CoopStoryElite {
namespace {

// splitmix64's finish: the placement's own roll (apart from the extras' spot and count draws).
std::uint64_t Roll(std::uint64_t hash) {
    std::uint64_t z = hash ^ 0xe117e5ee0d5ULL;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

}  // namespace

unsigned ChancePct(CoopDifficulty::Preset preset) {
    switch (preset) {
        case CoopDifficulty::Preset::easy: return 0;
        case CoopDifficulty::Preset::hard: return kHardChancePct;
        default: return kNormalChancePct;
    }
}

bool Eligible(std::string_view name, std::uint64_t hash) {
    // (the ReDead_AlwaysRespawn and _ClimaxOnly kinds are other names: not these)
    return (name == "Enemy_ReDead" || name == "Enemy_Gibdo") && CoopRogueElite::HasTell(name) &&
           !CoopDifficulty::IsDesigned(hash);
}

std::optional<std::uint64_t> EliteOfArea(std::uint64_t hash, CoopDifficulty::Preset preset) {
    const unsigned pct = ChancePct(preset);
    const auto area = CoopDifficulty::AreaOf(hash);
    if (pct == 0 || !area) {
        return std::nullopt;
    }
    std::optional<std::uint64_t> best;
    for (const auto& e : area->enemies) {
        if (Eligible(e.name, e.hash) && Roll(e.hash) % 100 < pct && (!best || Roll(e.hash) < Roll(*best))) {
            best = e.hash;
        }
    }
    return best;
}

bool IsElite(std::string_view name, std::uint64_t hash, CoopDifficulty::Preset preset, unsigned players) {
    return players >= 2 && Eligible(name, hash) && EliteOfArea(hash, preset) == hash;
}

std::uint64_t Percents(std::string_view name, std::uint64_t hash, const CoopDifficulty::Values& values, bool no_spot) {
    std::uint16_t life = values.hp_pct;
    std::uint16_t damage = values.damage_pct;
    if (no_spot || CoopDifficulty::TreatmentOf(name, hash) == CoopDifficulty::Treatment::fold) {
        const std::uint16_t count = CoopDifficulty::FoldCount(no_spot ? hash : 0, values.count_pct);
        life = CoopDifficulty::Folded(life, count);
        damage = CoopDifficulty::Folded(damage, count);
    }
    const unsigned more = std::min<unsigned>(life * 3u / 2u, coop::protocol::kMaxHpPct);
    return CoopDifficulty::RoguePercents(static_cast<std::uint16_t>(std::max<unsigned>(more, life)), damage);
}

std::string_view ShortName(std::string_view actor) {
    if (actor == "Enemy_ReDead") return "ReDead";
    if (actor == "Enemy_Gibdo") return "Gibdo";
    return {};
}

void Board::Set(std::map<std::uint64_t, std::string> elites) {
    std::lock_guard lock(mutex_);
    elites_ = std::move(elites);
}

std::optional<std::string> Board::NameOf(std::uint64_t actor) const {
    std::lock_guard lock(mutex_);
    const auto it = elites_.find(actor);
    return it == elites_.end() ? std::nullopt : std::optional(it->second);
}

std::vector<std::uint64_t> Board::Actors() const {
    std::lock_guard lock(mutex_);
    std::vector<std::uint64_t> out;
    for (const auto& [actor, name] : elites_) out.push_back(actor);
    return out;
}

Board& TheBoard() {
    static Board board;
    return board;
}

bool Deaths::Step(std::uint64_t hash, std::int32_t life) {
    if (life > 0) {
        alive_.insert(hash);
        return false;
    }
    return alive_.erase(hash) != 0;
}

void Hearts::Add(std::array<float, 3> at, std::uint64_t now_ms) {
    at[1] += kHeartLiftM;
    hearts_.push_back({++made_, 0, at, now_ms});
}

void Hearts::Bound(std::uint64_t number, std::uint64_t address) {
    for (Heart& h : hearts_) {
        if (h.number == number) h.address = address;
    }
}

const std::vector<Heart>& Hearts::Step(std::uint64_t now_ms) {
    std::erase_if(hearts_, [now_ms](const Heart& h) { return now_ms - h.since_ms >= kHeartKeepMs; });
    return hearts_;
}

void Staggers::Ask(std::uint64_t actor, std::uint64_t vtable) {
    std::lock_guard lock(mutex_);
    for (const Entry& e : entries_) {
        if (e.actor == actor) return;
    }
    entries_.push_back({actor, vtable, 0});
}

bool Staggers::Pending() const {
    std::lock_guard lock(mutex_);
    return !entries_.empty();
}

std::vector<Staggers::Act> Staggers::Due(std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    std::vector<Act> out;
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (it->started_ms == 0) {
            it->started_ms = std::max<std::uint64_t>(now_ms, 1);
            out.push_back({it->actor, it->vtable, true});
            ++it;
        } else if (now_ms - it->started_ms >= kStaggerMs) {
            out.push_back({it->actor, it->vtable, false});
            it = entries_.erase(it);
        } else {
            ++it;
        }
    }
    return out;
}

Staggers& TheStaggers() {
    static Staggers staggers;
    return staggers;
}

}  // namespace CoopStoryElite
