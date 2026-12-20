// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_boss_door.h"

#include <array>
#include <cmath>

namespace CoopBossDoor {

namespace {
// The door placements' actors (docs/dungeons-boss.md "Boss doors"; the names have no "Boss", so a door is found by
// its place), by CoopBoss::Rooms() index.
constexpr std::array<std::string_view, 8> kDoorActors{
    "Obj_SwitchShutter_A_01",                 // InsideTheDekuTree
    "Obj_DodongoCave_SwitchShutter_A_01",     // DodongoCavern
    "Obj_InsideJabu_Jabu_SwitchShutter_A_01", // InsideJabuJabuBelly
    "Obj_ForestTemple_SwitchShutter_A_04",    // ForestTemple
    "Obj_FireTemple_SwitchShutter_A_02",      // FireTemple
    "Obj_WaterTemple_SwitchShutter_A_04",     // WaterTemple
    "Obj_ShadowTemple_SwitchShutter_A_01",    // ShadowTemple
    "Obj_SpiritTemple_SwitchShutter_A_04",    // SpiritTemple
};
// Phase 2 (one room per commit, docs/dungeons-boss.md "Boss doors" row cited there): the rooms that take a door
// entry, a bit per CoopBoss::Rooms() index. Gohma (0) never: placed, made in every game.
// Every event-appear room is on (default ON at the last phase); RowFor leaves out Gohma's (no appear setting).
constexpr std::uint8_t kPhaseRooms = 0xFE;
std::uint8_t g_off = 0;  // SetRoomsOff
constexpr std::array<std::string_view, 8> kScenes{"InsideTheDekuTree", "DodongoCavern", "InsideJabuJabuBelly",
                                                  "ForestTemple",      "FireTemple",    "WaterTemple",
                                                  "ShadowTemple",      "SpiritTemple"};
// The guess rule (owner 12-08): what each room's entry rests on that no game log has shown yet.
constexpr std::array<std::string_view, 8> kGuesses{
    "",
    "DodongoCavern: the door's forward (-X) points out of the room, so Link is stood on the side away from the room's "
    "centre (-X of the door), and the plain walk-through then King Dodongo's asker below (y 80.2) "
    "makes him; confirmed by 'DodongoCavern asked ... -> taken' and no 'no boss made after the event', overturned by "
    "'-> refused' or 'taken, but no boss made'",
    "",
    "ForestTemple: the area's height band reaches down to the door (y 59.5, scene data) and the lock flag open means "
    "the lock is gone; confirmed by 'ForestTemple: our game has not made Phantom Ganon: our Link stood at the boss "
    "door' then '-> taken', overturned by no such line while waiting at the door, or '-> door locked here'",
    "FireTemple: the walk-through then Volvagia's room asker (SageOfFire_BossAppear) makes her; confirmed by "
    "'FireTemple asked ... -> taken' and no 'no boss made after the event', overturned by 'taken, but no boss made'",
    "WaterTemple: the walk-through then Morpha's room asker makes her; confirmed by 'WaterTemple asked ... -> taken' "
    "and no 'no boss made after the event', overturned by 'taken, but no boss made'",
    "ShadowTemple: the area's height band reaches up to the door (y 42.0, scene data; the room is the pit below) and "
    "the walk-through drops Link to Bongo Bongo's asker; confirmed by 'ShadowTemple: our game has not made Bongo "
    "Bongo: our Link stood at the boss door' then '-> taken', overturned by no such line while waiting at the door",
    "SpiritTemple: the room's own door (row 7, no lock) is the way in, not the boss-key door to room 32; confirmed by "
    "'SpiritTemple asked ... -> taken' and no 'no boss made after the event', overturned by 'taken, but no boss made'",
};
} // namespace

void SetRoomsOff(std::uint8_t mask) {
    g_off = mask;
}

std::uint8_t RoomsOffOf(std::string_view list) {
    std::uint8_t mask = 0;
    while (!list.empty()) {
        const std::size_t comma = list.find(',');
        std::string_view name = list.substr(0, comma);
        while (!name.empty() && name.front() == ' ') name.remove_prefix(1);
        while (!name.empty() && name.back() == ' ') name.remove_suffix(1);
        for (std::size_t i = 0; i < kScenes.size(); ++i) {
            if (kScenes[i] == name) mask |= static_cast<std::uint8_t>(1u << i);
        }
        list = comma == std::string_view::npos ? std::string_view{} : list.substr(comma + 1);
    }
    return mask;
}

std::string_view GuessOf(std::uint8_t room) {
    return room < kGuesses.size() ? kGuesses[room] : std::string_view{};
}

const CoopLiveEvents::BossDoor* RowFor(std::uint8_t room) {
    const bool on = room < 8 && (kPhaseRooms >> room & 1u) != 0 && (g_off >> room & 1u) == 0;
    const CoopLiveEvents::BossDoor* row = on ? CoopLiveEvents::BossDoorOf(room) : nullptr;
    // A placed boss (no appear setting) or a door with no walk-through event: none. A boss lock is read per entry
    // (Entry::In::unlocked, N4).
    if (row == nullptr || row->appear.empty() || EventOf(*row).empty()) {
        return nullptr;
    }
    return row;
}

std::string_view EventOf(const CoopLiveEvents::BossDoor& row) {
    return !row.shutter_event.empty() ? row.shutter_event : row.normal_event;
}

std::string_view ActorName(std::uint8_t room) {
    return room < kDoorActors.size() ? kDoorActors[room] : std::string_view{};
}

Vec StandFor(const CoopLiveEvents::BossDoor& row, std::uint8_t number) {
    float fx = row.forward_x, fz = row.forward_z;
    const float len = std::sqrt(fx * fx + fz * fz);
    if (!std::isfinite(len) || len < 0.1f) {
        return {row.x, row.y, row.z};
    }
    fx /= len;
    fz /= len;
    // "Through" is into the room: a forward pointing away from the room's centre is turned round (N3, King Dodongo).
    if (const CoopBoss::Room* room = CoopBoss::RoomByIndex(row.boss)) {
        if ((room->centre_x - row.x) * fx + (room->centre_z - row.z) * fz < 0.0f) {
            fx = -fx;
            fz = -fz;
        }
    }
    // Sideways: the forward turned a quarter (right of a Link facing the door). 1: middle, 2: +1, 3: -1, 4: +2...
    const int n = number < 1 ? 0 : number - 1;
    const float side = static_cast<float>((n + 1) / 2) * (n % 2 == 1 ? 1.0f : -1.0f) * kSideM;
    return {row.x - fx * kStandM - fz * side, row.y, row.z - fz * kStandM + fx * side};
}

const char* OutcomeName(Outcome outcome) {
    switch (outcome) {
    case Outcome::taken: return "taken";
    case Outcome::refused: return "refused";
    case Outcome::walked_in: return "walked in";
    case Outcome::timed_out: return "timed out";
    case Outcome::no_door: return "door not found";
    case Outcome::not_inside: return "taken, but no boss made after the event";
    case Outcome::left: return "left the area";
    case Outcome::locked: return "door locked here";
    }
    return "?";
}

Entry::Out Entry::Start(const CoopLiveEvents::BossDoor& row, std::uint8_t number, std::uint64_t now_us) {
    Out out;
    if (state_ != State::idle) {
        return out;
    }
    state_ = State::standing;
    at_ = now_us;
    out.stand = StandFor(row, number);
    return out;
}

Entry::Out Entry::End(Outcome outcome, bool fallback) {
    state_ = State::done;
    Out out;
    out.outcome = outcome;
    out.fallback = fallback;
    return out;
}

Entry::Out Entry::Step(const In& in) {
    if (state_ == State::idle || state_ == State::done) {
        return {};
    }
    if (state_ == State::taken) {
        if (in.made == true) {
            state_ = State::done;  // in, with the boss (its line was said at the take)
            return {};
        }
        return in.now_us - at_ >= kInsideUs ? End(Outcome::not_inside, true) : Out{};
    }
    if (in.answer == true) {
        state_ = State::taken;
        at_ = in.now_us;
        Out out;
        out.outcome = Outcome::taken;
        return out;
    }
    if (in.made == true) {
        return End(Outcome::walked_in, false);  // the game made it (he went through the door himself)
    }
    if (!in.here) {
        return End(Outcome::left, false);
    }
    // Only before the first ask: the last look may be from before we stood here (a room not loaded yet), so a door
    // unread or not seen gets kFindUs; once asked, the ask's own answer or timeout decides.
    if (state_ == State::standing && !in.door_found.value_or(false) && in.now_us - at_ >= kFindUs) {
        return End(Outcome::no_door, true);
    }
    // A boss lock still on in our game (the group's open flag not here yet, or the lock read it before): never asked
    // through a locked door; after kFindUs, today's line.
    if (state_ == State::standing && in.unlocked == false && in.now_us - at_ >= kFindUs) {
        return End(Outcome::locked, true);
    }
    Out out;
    if (state_ == State::standing) {
        if (in.door_found == true && in.unlocked != false && in.free && in.now_us - at_ >= kSettleUs) {
            state_ = State::asking;
            asks_ = 1;
            asked_at_ = in.now_us;
            out.ask = true;
        }
        return out;
    }
    // Asking.
    if (in.answer == false) {
        refused_ = true;
        if (asks_ >= kAsks) {
            return End(Outcome::refused, true);
        }
    }
    if (refused_ && in.free && in.now_us - asked_at_ >= kAskEveryUs) {
        refused_ = false;
        ++asks_;
        asked_at_ = in.now_us;
        out.ask = true;
        return out;
    }
    if (!refused_ && in.now_us - asked_at_ >= kAnswerUs) {
        return End(Outcome::timed_out, true);
    }
    return out;
}

} // namespace CoopBossDoor
