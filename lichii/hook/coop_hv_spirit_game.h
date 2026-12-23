// SPDX-License-Identifier: GPL-3.0-or-later
// Heroes vs Villains step 3 (docs/heroes-villains.md "The spirit"): a Villain in no enemy is a spirit, in the game.
// The rules are CoopHvSpirit's (coop_hv_spirit.h); this file hands them the game, the pad and the session:
// - our Link hidden and no-hit (the form anchor's Hide, CoopFormAnchor::Anchor::BeginHidden) and unseen by enemies
//   (the game's perception switch, as down but not out's unseen, with a key of our own);
// - the pad: the sticks, ZL and the pause buttons go to the game; X rises, B sinks, the forms button hops; A only
//   when the game's A would crawl or climb (SpiritPad);
// - flight: our Link's gravity scale 0 and his speed CoopHvSpirit::Velocity each frame, gravity 1 again after;
// - Spirit::Step each frame (hops through CoopTeleport::Beside, our Link's hearts held while a Villain);
// - doors (Obj_Door*, Obj_SwitchShutter*, the boss doors' actors: DoorCandidate) passed through with
//   CoopBoss::MoveLink; a boss door only once a Hero is past it (BOSS_ROOM, OnEvent), and a spirit alone in a boss
//   room goes back to a Hero;
// - a fairy on every game: PLAYER_FORM kind "Obj_Fairy" (CoopFormCopies::kSpiritKind), and our own one.
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "coop/protocol/messages/base.hpp"
#include "coop_boss.h"
#include "coop_boss_door.h"
#include "coop_enemy_forms_game.h"
#include "coop_hv_spirit.h"
#include "coop_live_events.h"

namespace Core {
class System;
}
namespace coop::host {
class Session;
}
namespace coop::net {
struct Event;
}

namespace CoopHvSpiritGame {

namespace pad = CoopEnemyFormsGame::pad;

// What a spirit's pad gives the game: the stick directions, the camera stick (and its press), ZL and the pause
// buttons; A only when `a_reaches` (CoopHvSpirit::AReachesGame). X, B (rise, sink), the forms button (hop), Y, R,
// the items and the shield are never the game's. design-form-buttons-0143: the forms button is `opener_bit`
// (CoopEnemyForms::OpenerBit): with the right stick chosen, its press is the hop's, not the camera's.
inline constexpr std::uint64_t kSpiritPassed =
    pad::plus | pad::minus | pad::zl | pad::stick_r | pad::stick_l_dirs | pad::stick_r_dirs;
inline std::uint64_t SpiritPad(std::uint64_t buttons, bool a_reaches, std::uint64_t opener_bit = pad::stick_l) {
    return buttons & ((kSpiritPassed & ~opener_bit) | (a_reaches ? pad::a : 0));
}

// design-hv-villain-world-0143 V1: what the pad gives the game, the spirit yielding or not. Yielding (an event, a
// menu, Link's own climb or crawl): the whole pad but the forms button (`opener_bit`, design-form-buttons-0143: the
// forms' and the hop's, never the game's), so text boxes close and the climb is steered. Not yielding: SpiritPad.
inline std::uint64_t YieldPad(std::uint64_t buttons, bool yielding, bool a_reaches,
                              std::uint64_t opener_bit = pad::stick_l) {
    return yielding ? (buttons & ~opener_bit) : SpiritPad(buttons, a_reaches, opener_bit);
}

// The pad's asks: X up, B down, the forms button (`opener_bit`, design-form-buttons-0143) a hop, Y a raise (Malice).
struct Asks {
    bool up = false;
    bool down = false;
    bool hop = false;
    bool raise = false;
};
inline Asks AsksOf(std::uint64_t buttons, std::uint64_t opener_bit = pad::stick_l) {
    return {(buttons & pad::x) != 0, (buttons & pad::b) != 0, (buttons & opener_bit) != 0,
            (buttons & pad::y) != 0};
}

// An actor of the objects walk a spirit may pass through (docs/heroes-villains.md U12: the candidates). The boss
// doors' actors are most of them named after their dungeon (Obj_FireTemple_SwitchShutter_A_02).
inline bool DoorCandidate(std::string_view name) {
    if (name.starts_with("Obj_Door") || name.starts_with("Obj_SwitchShutter")) return true;
    for (const CoopBoss::Room& room : CoopBoss::Rooms()) {
        if (name == CoopBossDoor::ActorName(room.index)) return true;
    }
    return false;
}

// The boss room behind the door standing at `foot` in `scene`, or null: no boss door. By its place
// (CoopLiveEvents::BossDoors): no boss door has "Boss" in its actor's name, and the same actors are plain doors
// elsewhere. A shutter on its way up is still that door.
inline constexpr float kBossDoorNearM = 1.5f;
inline constexpr float kBossDoorRiseM = 6.0f;
inline const CoopBoss::Room* BossRoomBehind(std::string_view scene, const CoopDbno::Vec3& foot) {
    const CoopBoss::Room* room = CoopBoss::RoomOfScene(scene);
    const CoopLiveEvents::BossDoor* door = room != nullptr ? CoopLiveEvents::BossDoorOf(room->index) : nullptr;
    if (door == nullptr) return nullptr;
    const float dx = foot[0] - door->x, dy = foot[1] - door->y, dz = foot[2] - door->z;
    return dx * dx + dz * dz <= kBossDoorNearM * kBossDoorNearM && std::abs(dy) <= kBossDoorRiseM ? room : nullptr;
}

// Whether `p` is on the room's side of its boss door's plane (the side the room's centre is on).
inline bool RoomSide(const CoopBoss::Room& room, const CoopDbno::Vec3& p) {
    const CoopLiveEvents::BossDoor* door = CoopLiveEvents::BossDoorOf(room.index);
    if (door == nullptr) return true;
    const auto depth = [&](float x, float z) { return (x - door->x) * door->forward_x + (z - door->z) * door->forward_z; };
    return depth(p[0], p[2]) * depth(room.centre_x, room.centre_z) > 0.0f;
}
// Whether `p` is in the boss room, past its door. The room's circle alone also takes in the way to the door
// (CoopBoss::Inside), where a spirit waits for the Heroes.
inline bool InBossRoom(const CoopBoss::Room& room, const CoopDbno::Vec3& p) {
    return CoopBoss::Inside(room, CoopBoss::Vec{p[0], p[1], p[2]}) && RoomSide(room, p);
}
// Whether a Hero at `p` is in there: as his own game tells it (CoopBoss::StillInside), also in a corner outside the
// circle (Morpha's square walkway), so a spirit is not moved to him again and again once the boss is beaten.
inline bool HeroInBossRoom(const CoopBoss::Room& room, const CoopDbno::Vec3& p) {
    return CoopBoss::StillInside(room, CoopBoss::Vec{p[0], p[1], p[2]}) && RoomSide(room, p);
}

// Whether a boss door lets the spirit at `at` through, or what holds it. Out of the room: always. In: once a Hero is
// past the door; and never past a door whose own event makes the boss (Jabu-Jabu's) before our game has made it
// (`made`, as CoopBoss::MayMoveIn): the room would be empty. The boss door entry (coop_boss_door.h) brings us in there.
enum class BossDoorHold : std::uint8_t { open, no_hero, boss_not_made };
inline BossDoorHold HoldAtBossDoor(const CoopBoss::Room& room, const CoopDbno::Vec3& at, bool hero_past,
                                   std::optional<bool> made) {
    if (RoomSide(room, at)) return BossDoorHold::open;
    if (!hero_past) return BossDoorHold::no_hero;
    const CoopLiveEvents::BossDoor* door = CoopLiveEvents::BossDoorOf(room.index);
    const bool by_door = door != nullptr && door->door_asks_appear;
    return by_door && !CoopBoss::MayMoveIn(room, made) ? BossDoorHold::boss_not_made : BossDoorHold::open;
}

// A door from its actor's place (+0x31c) and rotation rows (+0x328): through it is the actor's forward (the third
// column, as CoopFormCopies::YawDegrees reads it), along the ground. None: no forward along the ground.
// Whether it is a boss door is told by its place (BossRoomBehind).
inline std::optional<CoopHvSpirit::Door> DoorOf(const std::array<float, 3>& at, const std::array<float, 9>& rows) {
    const float fx = rows[2], fz = rows[8];
    const float len = std::sqrt(fx * fx + fz * fz);
    if (!std::isfinite(len) || len < 0.1f) {
        return std::nullopt;
    }
    CoopHvSpirit::Door d;
    d.foot = {at[0], at[1], at[2]};
    d.face_x = fx / len;
    d.face_z = fz / len;
    return d;
}

// Any thread: we are a spirit now (the mode on, our side Villain, no form on), as of the last Frame.
bool Active() noexcept;
// A Villain has no life of his own (docs/heroes-villains.md "A Villain has no hearts"): with the mode on and our side
// the Villains', nothing takes our Link's hearts. Any thread.
bool NoLifeOfOurOwn();
// Such a Villain who is in no living enemy: no hearts on any screen (in an enemy: that enemy's life). Any thread.
bool NoHeartsShown();
// The pad thread, before CoopEnemyFormsGame::OnPad (coop_hookshot.cpp): a spirit's buttons (SpiritPad); the asks
// are kept for Frame. Not a spirit: `buttons` as they are.
std::uint64_t OnPad(std::uint64_t buttons, const std::int32_t stick[4]) noexcept;
// The chat lines since the last call (the buttons line on becoming a spirit). Any thread.
std::vector<std::string> TakeLines();
// The objects walk (coop_objects.cpp), each walk: the actors and their names; the door candidates are kept.
void NoteActors(const std::unordered_map<std::uint64_t, std::pair<std::string, std::uint64_t>>& names);
// Network thread, from the session's on_event: the others' BOSS_ROOM, kept while the mode is on.
void OnEvent(const coop::net::Event& event);
// Present thread, each frame, after CoopEnemyFormsGame::Frame (its SetOurs(false) is overridden here while a spirit).
// `free`: the game runs, our Link is in no event or menu. `session` null: not connected.
void Frame(Core::System& system, std::uint64_t main_base, const std::optional<std::string>& scene,
           const std::optional<coop::protocol::Vec3>& position, std::optional<coop::protocol::Age> age, bool free,
           coop::host::Session* session, std::uint64_t server_now_us);

}  // namespace CoopHvSpiritGame
