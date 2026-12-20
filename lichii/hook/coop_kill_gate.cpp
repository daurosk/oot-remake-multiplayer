// SPDX-License-Identifier: GPL-3.0-or-later
// The count gate (design-form-unlock-counts v3.1 phase 2a): coop_kill_gate.h.
#include "coop_kill_gate.h"

#include <algorithm>
#include <array>
#include <cstdio>

namespace CoopKillGate {

namespace {

constexpr std::string_view kHallScenes[] = {
#include "coop_hall_scenes.inc"
};

}  // namespace

const char* NameOf(Why why) {
    switch (why) {
    case Why::off:
        return "off";
    case Why::hall:
        return "hall";
    case Why::rogue:
        return "rogue";
    case Why::copy:
        return "copy";
    case Why::credited:
        return "credited";
    case Why::never_hit:
        return "never_hit";
    case Why::no_player_hit:
        return "no_player_hit";
    case Why::count:
        return "count";
    }
    return "?";
}

const char* NameOf(Attacker attacker) {
    switch (attacker) {
    case Attacker::none:
        return "none";
    case Attacker::player:
        return "player";
    case Attacker::enemy:
        return "enemy";
    case Attacker::enemy_shot:
        return "enemy_shot";
    case Attacker::own_form_shot:
        return "own_form_shot";
    }
    return "?";
}

Attacker Classify(std::uint64_t attacker, std::string_view name, bool enemy_shot, bool own_form_shot) {
    if (attacker == 0) {
        return Attacker::none;
    }
    if (enemy_shot) {
        return own_form_shot ? Attacker::own_form_shot : Attacker::enemy_shot;
    }
    if (name.starts_with("Enemy_")) {
        return Attacker::enemy;
    }
    return Attacker::player;
}

bool OwnFormShot(std::span<const std::string_view> makers, std::string_view form_enemy) {
    if (form_enemy.empty()) {
        return false;
    }
    return std::any_of(makers.begin(), makers.end(),
                       [form_enemy](std::string_view m) { return !m.empty() && form_enemy.starts_with(m); });
}

Verdict Decide(const Facts& f) {
    if (!f.switch_on) {
        return {Why::off, true};
    }
    if (f.hall) {
        return {Why::hall, false};
    }
    if (f.rogue) {
        return {Why::rogue, false};
    }
    if (f.copy) {
        return {Why::copy, false};
    }
    if (f.credited) {
        return {Why::credited, false};
    }
    if (f.never_hit) {
        return {Why::never_hit, false};
    }
    if (f.attacker == Attacker::enemy || f.attacker == Attacker::enemy_shot) {
        return {Why::no_player_hit, false};
    }
    return {Why::count, true};
}

std::span<const std::string_view> HallScenes() { return kHallScenes; }

bool IsHall(std::string_view scene) {
    return !scene.empty() && std::binary_search(std::begin(kHallScenes), std::end(kHallScenes), scene);
}

std::string Line(std::string_view name, std::uint64_t actor, std::string_view scene, const Verdict& verdict,
                 std::string_view attacker_name, Attacker attacker, std::uint32_t taken, bool life_read) {
    std::string out = "kill-gate ";
    if (name.empty()) {
        char hex[24];
        std::snprintf(hex, sizeof hex, "0x%llx", static_cast<unsigned long long>(actor));
        out += hex;
    } else {
        out += name;
    }
    out += " scene=";
    out += scene.empty() ? std::string_view("?") : scene;
    out += " why=";
    out += NameOf(verdict.why);
    out += " attacker=";
    if (attacker == Attacker::none || attacker_name.empty()) {
        out += NameOf(attacker);
    } else {
        out += attacker_name;
        if (attacker == Attacker::own_form_shot) {
            out += "(own_form_shot)";  // (v3.3: a shot our own form made, counted as our hit)
        }
    }
    char rest[48];
    std::snprintf(rest, sizeof rest, " taken=%u counted=%d", static_cast<unsigned>(taken), verdict.counted ? 1 : 0);
    out += rest;
    if (!life_read) {
        out += " life=unread";
    }
    return out;
}

void Table::Publish(std::span<const Member> members) {
    std::lock_guard lock(mutex_);
    std::unordered_map<std::uint64_t, Entry> next;
    next.reserve(members.size());
    for (const Member& m : members) {
        if (m.actor == 0) {
            continue;
        }
        const auto was = entries_.find(m.actor);
        next[m.actor] = Entry{m.copy, m.credited || (was != entries_.end() && was->second.credited)};
    }
    entries_ = std::move(next);
}

void Table::MarkCredited(std::uint64_t actor) {
    if (actor == 0) {
        return;
    }
    std::lock_guard lock(mutex_);
    entries_[actor].credited = true;
}

Table::Entry Table::Look(std::uint64_t actor) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(actor);
    return it == entries_.end() ? Entry{} : it->second;
}

void Table::Forget() {
    std::lock_guard lock(mutex_);
    entries_.clear();
}

void Table::SetScene(std::string_view scene) {
    std::lock_guard lock(mutex_);
    if (scene_ != scene) {
        scene_.assign(scene);
    }
}

std::string Table::Scene() const {
    std::lock_guard lock(mutex_);
    return scene_;
}

std::size_t Table::Size() const {
    std::lock_guard lock(mutex_);
    return entries_.size();
}

Table& TheTable() {
    static Table table;
    return table;
}

}  // namespace CoopKillGate
