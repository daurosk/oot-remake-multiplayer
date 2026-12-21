// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-boss-darklink-morpha-0144 phase B2: see the other players' Dark Links. Each game's Dark Link copies its own
// Link (design-150-darklink-mirror-0141, CoopBossNative::Table's mirror entries), so a player in the room sees only
// theirs. One mechanism: each game says where its own mirror is and what its AS slot 0 plays (MIRROR_BODY), and every
// other game in that place shows it on a body that gives and takes no hit: the pack's CoopFormCopy_MiddleBoss_DarkLink
// (tools/puppet_pack/enemy_forms.py make_copy_variant: the form without SensorHitRef / LiftableRef and with no AI of
// its own, no attention sender: never a target for lock-on, Navi or arrows), made, placed and removed as a form copy
// is (coop_form_copies_game.cpp: the director's create, layer mask 0, the game's physics-aware setter). Its animation
// is played by name through the game's play call (main+0x2022a0, the one behind 'objects: copy ... plays'), NOT by
// action verbs: Dark Link's swings are root-only verbs whose replay is a guess (coop_enemy_forms_kinds.h, kRootGuess).
// The pure rules here; the game's side is coop_mirror_bodies_game.h. Tested in tests/lichii/mirror_bodies_test.cpp.
// - Sender: the game of EVERY mirror (the life owner's too) sends on every kSendEveryMs while it lives, a new epoch per
//   mirror actor or scene, and one off (reliable) at its end (dead, gone from our walk, scene change, session over).
// - Bodies: the latest per player (a later epoch wins; an off ends its epoch for good, a late sample of it is
//   dropped), shown only while on, fresh (kStaleMs), in our scene, our Link and it both in the mirror's room
//   (InMirrorRoom), at most kMaxShown, the nearest to our Link first. Gone on a player's leave and with the session.
// - Switch: LICHII_COOP_DARKLINK_SHOW=0 (read once): nothing sent or shown. The mirror off
//   (LICHII_COOP_DARKLINK_MIRROR=0: every copy plays the owner's Dark Link), solo, race mode: nothing sent or shown.
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages.hpp"
#include "coop_npc_anim.h"

namespace CoopMirrorBodies {

namespace proto = coop::protocol;

// The body the others' Dark Links show on (enemy_forms.copy_name of CoopForm_MiddleBoss_DarkLink).
inline constexpr std::string_view kCopyActor = "CoopFormCopy_MiddleBoss_DarkLink";
inline constexpr std::uint64_t kSendEveryMs = 100;  // 10 a second while our mirror lives
inline constexpr std::uint64_t kStaleMs = 1500;     // a body with no message this long is gone
inline constexpr std::size_t kMaxShown = 4;
// The sent frame is moved on by the time since it was heard (the game's 30 frames a second), at most kLeadCapMs (a
// late message is not run past its animation's end), and set again only when slot 0 is more than kFrameSlack off.
inline constexpr float kFramesPerMs = 0.03f;
inline constexpr std::uint64_t kLeadCapMs = 300;
inline constexpr float kFrameSlack = 4.0f;

// LICHII_COOP_DARKLINK_SHOW's text: on unless "0".
constexpr bool ShowSwitch(std::string_view value) { return value != "0"; }

// Dark Link's room in the Water Temple (room 22): between the two doors of WaterTemple_DarkLink_DoorMovement
// (coop_live_places.cpp: x -77.9, z -87.2 and -36.2, y 125.5), within kRoomHalfWidthM of their line and kRoomHalfHeightM
// of their height. Any other scene (the boss rush's own Dark Link stage) is his room as a whole.
inline constexpr std::string_view kTempleScene = "WaterTemple";
inline constexpr float kRoomDoorX = -77.9f, kRoomDoorZA = -87.2f, kRoomDoorZB = -36.2f, kRoomDoorY = 125.5f;
inline constexpr float kRoomHalfWidthM = 20.0f, kRoomHalfHeightM = 20.0f;
bool InMirrorRoom(std::string_view scene, const proto::Vec3& at);

// A facing (radians, atan2 of the rotation rows' forward x and z, as the walk reads it) as the actor's 3x3 rows, and back.
using Rows = std::array<float, 9>;
Rows RowsOfYaw(float yaw);
float YawOf(const std::array<float, 9>& rows);

// Our own mirror (Dark Link) as our walk read it this step (coop_objects.cpp, CoopMirrorBodiesGame::SetOurs).
struct Ours {
    std::uint64_t actor = 0;
    bool alive = true;  // false: its life is 0 or its death runs (its owner's too)
    proto::Vec3 place{};
    float yaw = 0.0f;
    std::string animation;  // AS slot 0 ("" unread)
    float frame = 0.0f;
};

class Sender {
public:
    struct Out {
        std::optional<proto::MirrorBody> body;
        bool reliable = false;  // the off: on the session channel
        std::string line;       // a change to log ("" none)
    };
    // One frame. `ours`: our mirror now (none: not in our walk); `scene`: ours ("" none); `can_send`: a session, the
    // switches on, not race mode. Nothing to send: Out{}.
    Out Tick(const std::optional<Ours>& ours, std::string_view scene, bool can_send, std::uint64_t now_ms);
    std::uint32_t Epoch() const { return epoch_; }

private:
    std::uint32_t epoch_ = 0;
    bool on_ = false;
    std::uint64_t actor_ = 0;
    std::string scene_;
    std::uint64_t last_ms_ = 0;
};

// A body to show now.
struct Show {
    std::uint8_t player = 0;
    std::uint32_t epoch = 0;
    proto::Vec3 place{};
    float yaw = 0.0f;
    std::string animation;
    float frame = 0.0f;
    std::uint64_t heard_ms = 0;
    bool operator==(const Show&) const = default;
};

class Bodies {
public:
    // A MIRROR_BODY heard (its player field: the relayed sender). Returns a line to log on an epoch's start or end.
    std::optional<std::string> Heard(const proto::MirrorBody& m, std::uint64_t now_ms);
    void Left(std::uint8_t player);
    void Clear();
    // The bodies to show now (see the file head). `our_link` none: none.
    std::vector<Show> Plan(std::string_view scene, const std::optional<proto::Vec3>& our_link,
                           std::uint64_t now_ms) const;

private:
    struct Entry {
        proto::MirrorBody last;
        std::uint64_t heard_ms = 0;
    };
    std::map<std::uint8_t, Entry> by_player_;
    std::map<std::uint8_t, std::uint32_t> ended_;  // the newest epoch whose off we heard, per player
};

// The sent frame moved on to now (kFramesPerMs, at most kLeadCapMs).
float FrameNow(float frame, std::uint64_t heard_ms, std::uint64_t now_ms);

// What the caller does to a live body this frame: nothing, the game's play call for the sent animation (slot 0 plays
// another name, or none read), or the game's frame set (the same name, more than kFrameSlack off).
enum class PlayStep : std::uint8_t { none, play, frame };
PlayStep Decide(std::string_view slot_name, std::optional<float> slot_frame, std::string_view want, float want_frame);

// The game's AS (as coop_objects.cpp reads a copy's slot 0 and plays on it, docs/puppet.md "Animation").
namespace addr {
inline constexpr std::uint64_t kActorComponents = 0x270;
inline constexpr std::uint64_t kComponentsAs = 0x40;
inline constexpr std::uint64_t kAsInner = 0x18;
inline constexpr std::uint64_t kAsController = 0x18;
inline constexpr std::uint64_t kAsSlotCount = 0x18;
inline constexpr std::uint64_t kAsSlotArray = 0x20;
inline constexpr std::uint64_t kAsSlotEntry = 0x48;
inline constexpr std::uint64_t kAsSlotName = 0x10;
// design-boss-copy-smooth-0151 P1 (review): the playing frame (CoopNpcAnim::kSlotPlayFrame), the one our own Dark
// Link's sample now carries (PlaysByFrame takes bosses). Was +0xe8: a body compared another kind of frame with it.
inline constexpr std::uint64_t kAsSlotPlayFrame = 0x10c;
inline constexpr std::uint64_t kSetAsFrame = 0x37b5d70;  // (controller, slot, s0 = frame)
inline constexpr std::uint64_t kPlayRequestSize = 0x30;  // +0 actor, +8 name, +0x10 slot, +0x14 rate, +0x18/+0x1c -1
inline constexpr std::uint64_t kNameCell = 0x40;
}  // namespace addr

using ReadFn = std::function<bool(std::uint64_t, void*, std::size_t)>;
// The actor's AS controller (0: none), slot 0's name ("" unread) and frame (none: unread).
std::uint64_t AsController(const ReadFn& read, std::uint64_t actor);
std::string SlotName(const ReadFn& read, std::uint64_t controller);
std::optional<float> SlotFrame(const ReadFn& read, std::uint64_t controller);
// The play request's 0x30 bytes for slot 0 at rate 1.
std::array<std::uint8_t, addr::kPlayRequestSize> PlayRequest(std::uint64_t actor, std::uint64_t name_at);

}  // namespace CoopMirrorBodies
