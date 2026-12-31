// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_boss_pieces.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <string>

namespace CoopBossPieces {

namespace {

namespace ai = CoopPivot::ai;

template <typename T>
std::optional<T> Get(const Read& read, std::uint64_t at) {
    T v{};
    return at != 0 && read(at, &v, sizeof v) ? std::optional<T>(v) : std::nullopt;
}

}  // namespace

bool IsGanon(std::string_view actor) {
    return std::find(kGanon.begin(), kGanon.end(), actor) != kGanon.end();
}

GanonStep GanonStepFor(unsigned players) {
    GanonStep out{players, 100, 100};
    for (const GanonStep& step : kGanonSteps) {
        if (players >= step.players) {
            out = step;
        }
    }
    out.speed_pct = std::min(out.speed_pct, kGanonMostSpeed);
    return out;
}

std::uint16_t GanonDamagePct(unsigned players, bool scales) {
    return GanonStepFor(scales ? players : std::min(players, kGanonSteps.front().players)).damage_pct;
}

bool IsGanonShot(std::string_view actor) {
    return (actor.starts_with("Ganon_Bullet_") || actor.starts_with("DungeonBossGanon_Bullet_")) &&
           !actor.ends_with("_MirrorShieldReflect");
}

std::atomic<std::uint16_t>& TheGanonDamage() {
    static std::atomic<std::uint16_t> pct{100};
    return pct;
}

bool IsGanonAttack(std::string_view command) {
    static constexpr std::array<std::string_view, 18> kAttacks{
        "RightHandWeaponAttack",          "LeftHandWeaponAttack",          "LeftHandWeaponCutBackAttack",
        "RightHandWeaponAttack_Weak",     "RightAreaAttack",
        "LeftAreaAttack",                 "RushAttack",                    "JumpAttack_End",
        "RightHandChargeWeaponAttack_St", "RightHandChargeWeaponAttack_Lp", "RightHandChargeWeaponAttack_Ed",
        "LeftHandChargeWeaponAttack_St",  "LeftHandChargeWeaponAttack_Lp", "LeftHandChargeWeaponAttack_Ed",
        "DoubleChargeWeaponAttack_St",    "DoubleChargeWeaponAttack_Lp",   "DoubleChargeWeaponAttack_Ed",
        "DoubleChargeWeaponAttack_St_afterDemo"};
    return std::find(kAttacks.begin(), kAttacks.end(), command) != kAttacks.end();
}

std::optional<float> GanonRate(std::string_view command, float rate, std::uint16_t speed_pct) {
    if (rate != 1.0f || speed_pct <= 100 || !IsGanonAttack(command)) {
        return std::nullopt;
    }
    return static_cast<float>(std::min(speed_pct, kGanonMostSpeed)) / 100.0f;
}

bool FastGanons::Set(const std::map<std::uint64_t, std::uint16_t>& now) {
    bool changed = false;
    auto next = now.begin();
    for (auto& row : rows_) {
        std::uint64_t value = 0;
        if (next != now.end()) {
            value = next->first << 16 | next->second;
            ++next;
        }
        changed = row.exchange(value, std::memory_order_relaxed) != value || changed;
    }
    any_.store(!now.empty(), std::memory_order_relaxed);
    return changed;
}

std::uint16_t FastGanons::Of(std::uint64_t actor) const noexcept {
    for (const auto& row : rows_) {
        const std::uint64_t value = row.load(std::memory_order_relaxed);
        if (value != 0 && value >> 16 == actor) {
            return static_cast<std::uint16_t>(value);
        }
    }
    return 0;
}

FastGanons& TheFastGanons() {
    static FastGanons fast;
    return fast;
}

bool OpenFights::Step(std::uint64_t id, bool lost_life, const FightCalls& calls) {
    asked_.insert(id);
    const bool on = calls.on(id);
    if (lost_life) {
        calls.hurt(id);
    }
    return on;
}

void OpenFights::Keep(const std::set<std::uint64_t>& alive, const FightCalls& calls) {
    for (auto it = asked_.begin(); it != asked_.end();) {
        if (alive.contains(*it)) {
            ++it;
        } else {
            calls.over(*it);
            it = asked_.erase(it);
        }
    }
}

std::optional<FloatPlace> FindFloat(const Read& read, std::uint64_t in, std::string_view name) {
    if (in == 0 || name.empty()) {
        return std::nullopt;
    }
    const std::uint64_t file = Get<std::uint64_t>(read, in + ai::kBoardFile).value_or(0);
    const std::uint64_t names = file ? Get<std::uint64_t>(read, file + ai::kFileNames).value_or(0) : 0;
    const std::uint64_t bytes = file ? Get<std::uint64_t>(read, file + ai::kFileBytes).value_or(0) : 0;
    const auto strings = Get<std::int32_t>(read, bytes ? bytes + ai::kBytesStrings : 0);
    const auto count = Get<std::uint16_t>(read, names ? names + board::kNamesF32 : 0);
    const auto first = Get<std::uint16_t>(read, names ? names + board::kNamesF32 + 2 : 0);
    if (!strings || !count || !first) {
        return std::nullopt;
    }
    const std::uint64_t pool = bytes + static_cast<std::uint64_t>(static_cast<std::int64_t>(*strings));
    std::string text(name.size() + 1, '\1');
    std::uint32_t index = 0;
    for (; index < *count; ++index) {
        const auto entry = Get<std::uint32_t>(read, names + ai::kNamesEntries + 8ull * (*first + index));
        if (entry && read(pool + (*entry & ai::kNameMask), text.data(), text.size()) &&
            std::string_view(text.data(), name.size()) == name && text.back() == '\0') {
            break;
        }
    }
    const auto shared = Get<std::uint64_t>(read, in + ai::kBoardShared);
    const auto values = Get<std::uint64_t>(read, in + board::kValues);
    const auto held = Get<std::uint32_t>(read, in + board::kCount);
    const auto binds = Get<std::uint64_t>(read, in + board::kBinds);
    const auto bind_count = Get<std::uint32_t>(read, in + board::kBindCount);
    if (index >= *count || !shared || !values || !held || !binds || !bind_count) {
        return std::nullopt;
    }
    if (*binds != 0 && index < *bind_count) {
        const std::uint64_t at = *binds + ai::kBoardBindSize * index;
        const auto to_slot = Get<std::int8_t>(read, at);
        const auto to_graph = Get<std::int16_t>(read, at + 2);
        if (!to_slot || !to_graph || *to_slot >= 0 || *to_graph >= 0) {
            return std::nullopt;  // (it is the caller's: written there, where it is kept)
        }
        const auto param = Get<std::uint64_t>(read, at + board::kBindParam);
        if (!param) {
            return std::nullopt;
        }
        if (*param != 0) {
            return FloatPlace{*param, true};
        }
    }
    if (*shared != 0) {
        const auto given = Get<std::uint64_t>(read, *shared + board::kSharedF32);
        if (!given || index >= 64 || ((*given >> index) & 1) != 0) {
            return std::nullopt;  // (the game's own setter would not write it either)
        }
    }
    if (*values == 0 || index >= *held) {
        return std::nullopt;
    }
    return FloatPlace{*values + 4ull * index, false};
}

std::optional<std::uint64_t> FloatAt(const Read& read, std::uint64_t in, std::string_view name) {
    const auto place = FindFloat(read, in, name);
    return place ? std::optional<std::uint64_t>(place->at) : std::nullopt;
}

namespace {
std::string Number(float v) {
    char text[32];
    std::snprintf(text, sizeof text, "%.4g", static_cast<double>(v));
    return text;
}
}  // namespace

bool Tuner::Ours(const Entry& e, const Read& read) const {
    if (e.param) {
        // The file's object outlives the actor and its board: only the value itself tells.
        const auto p = params_.find(e.at);
        const auto now = Get<std::uint32_t>(read, e.at);
        return p != params_.end() && now && *now == std::bit_cast<std::uint32_t>(p->second.wrote);
    }
    // The same board still, and nobody wrote the value since: an actor made at the same address has its own.
    const auto file = Get<std::uint64_t>(read, e.board + ai::kBoardFile);
    const auto values = Get<std::uint64_t>(read, e.board + board::kValues);
    const auto now = Get<std::uint32_t>(read, e.at);
    return file && *file == e.file && values && *values <= e.at && e.at - *values < 0x4000 && now &&
           *now == std::bit_cast<std::uint32_t>(e.wrote);
}

// One actor is done with `e`. Whether a value was written back: a file's only with its last user.
bool Tuner::PutBack(std::uint64_t actor, const Entry& e, const Read& read, const Write& write) {
    const bool ours = Ours(e, read);
    if (!e.param) {
        return ours && write(e.at, e.was);
    }
    const auto p = params_.find(e.at);
    if (p == params_.end()) {
        return false;
    }
    p->second.users.erase(actor);
    if (ours && !p->second.users.empty()) {
        return false;
    }
    const float was = p->second.was;
    params_.erase(p);
    return ours && write(e.at, was);
}

bool Tuner::Missed(std::uint64_t actor, std::uint64_t now_ms) {
    const auto a = actors_.find(actor);
    if (a == actors_.end() || a->second.found || now_ms - a->second.first_ms < kMissMs) {
        return false;
    }
    return missed_.insert(actor).second;
}

std::size_t Tuner::Set(std::uint64_t actor, const std::string_view* keys, std::size_t count, float value,
                       Range range, std::uint64_t now_ms, const Read& read, const Write& write) {
    wrote_.clear();
    odd_.clear();
    if (actor == 0) {
        return 0;
    }
    const auto [found, fresh] = actors_.try_emplace(actor);
    Actor& a = found->second;
    if (fresh) {
        a.first_ms = now_ms;
    }
    const std::size_t had = a.entries.size();
    std::erase_if(a.entries, [&](const Entry& e) {
        if (Ours(e, read)) {
            if (e.param) {
                params_[e.at].users.insert(actor);  // (another of the file's actors may have set it anew)
            }
            return false;
        }
        if (e.param) {
            params_.erase(e.at);  // (loaded again, or the game's own write: its value is the game's)
        }
        return true;
    });
    if (!fresh && a.entries.size() == had && a.entries.size() >= count) {
        return 0;
    }
    if (!fresh && a.entries.size() == had && now_ms - a.looked_ms < kRetryMs) {
        return 0;  // (a graph not made yet: looked for again in a while)
    }
    a.looked_ms = now_ms;
    std::size_t wrote = 0;
    for (const CoopPivot::AiGraph& g : CoopPivot::AiGraphsOf(read, actor)) {
        for (std::size_t k = 0; k < count; ++k) {
            const auto place = FindFloat(read, g.board, keys[k]);
            if (!place ||
                std::any_of(a.entries.begin(), a.entries.end(), [&](const Entry& e) { return e.at == place->at; })) {
                continue;
            }
            const std::uint64_t at = place->at;
            const std::uint64_t file = Get<std::uint64_t>(read, g.board + ai::kBoardFile).value_or(0);
            if (const auto p = params_.find(at); place->param && p != params_.end()) {
                const Entry e{g.board, file, at, p->second.was, p->second.wrote, true};
                if (Ours(e, read)) {  // (another actor of the same file set it: never twice)
                    a.found = true;
                    p->second.users.insert(actor);
                    a.entries.push_back(e);
                    continue;
                }
                params_.erase(p);
            }
            const auto was = Get<float>(read, at);
            if (!was || !std::isfinite(*was) || *was <= 0.0f) {
                continue;
            }
            a.found = true;
            const std::string key(keys[k]);
            if (*was < range.low || *was > range.high) {
                if (odd_said_.emplace(actor, key).second) {
                    odd_ += (odd_.empty() ? "" : ", ") + key + " " + Number(*was);
                }
                continue;
            }
            const float to = value;
            if (to == *was || !write(at, to)) {
                continue;
            }
            if (place->param) {
                params_[at] = {*was, to, {actor}};
            }
            a.entries.push_back({g.board, file, at, *was, to, place->param});
            wrote_ += (wrote_.empty() ? "" : ", ") + key + " " + Number(*was) + " to " + Number(to);
            ++wrote;
        }
    }
    return wrote;
}

std::size_t Tuner::Restore(std::uint64_t actor, const Read& read, const Write& write) {
    const auto a = actors_.find(actor);
    if (a == actors_.end()) {
        return 0;
    }
    std::size_t back = 0;
    for (const Entry& e : a->second.entries) {
        if (PutBack(actor, e, read, write)) {
            ++back;
        }
    }
    actors_.erase(a);
    return back;
}

std::size_t Tuner::RestoreAll(const Read& read, const Write& write) {
    std::size_t back = 0;
    for (const std::uint64_t actor : Actors()) {
        back += Restore(actor, read, write);
    }
    return back;
}

std::vector<std::uint64_t> Tuner::Actors() const {
    std::vector<std::uint64_t> out;
    for (const auto& [address, a] : actors_) {
        out.push_back(address);
    }
    return out;
}

}  // namespace CoopBossPieces
