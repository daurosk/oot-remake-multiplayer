// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-boss-owner-model-0144 P2 (rule 3, copy driving): a boss copy takes hits when its owner's boss does. The owner
// sends whether its own game takes no hit on it now (component 38, CoopBossNative::HitGuard::TakesNoHit: an
// invincibility, or every rigid body in no-hit mode); each copy, as late as its pose is shown (Sync::Guards), is held
// unhittable while its owner's is, by the game's own no-hit request on each of its bodies: the actor's no-hit map
// ([[actor+0x270]+0x240]: u64 keys +0x20 are the bodies, u32 values +0x28 a set of requester bits, s32 slots +0x34)
// gets our own bit (kOurBit) beside the game's (OneshotChangeForceNoHitMode bit 0, the Life component's invincibility
// bit 1; the forms' anchor uses 0x80000000), and the game's setter main+0x158d40(body, flag) is called when a value
// leaves 0 or comes back to 0, as the game's own requesters do (CoopFormAnchor::kNoHitSetter has the citations).
// The bodies are keyed by their own address, so no body is matched across games: the whole copy follows the owner's
// whole verdict. fix-boss-copy-nonleader-0151: held only for the owner's bodies_no_hit (every body of its own in
// no-hit mode: its game turned contact off), never for its invincibility alone (takes_no_hit), which 0.15.0 held too:
// our bit turns contact off, so a non-leader's reflected Twinrova beam, Phantom Ganon ball, seed, bomb or boomerang
// passed through the copy and only the leader could open a boss (Dark Link: no invincibility, so it worked). A hit on
// an invincible owner's copy goes to the owner as any copy hit (its damage step judges the life). The game's own bits are never cleared: a copy its own game holds unhittable while the owner's takes
// hits stays so (its move runs the owner's verbs, so that window is the copy delay's). Our bit comes off when the
// owner's opens, the copy becomes ours, or the fallback key (LICHII_COOP_BOSS_COPY_BOARD=0) is turned off.
#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_caller_orders.h"
#include "coop_puppet.h"

namespace CoopBossGuard {

namespace addr {
inline constexpr std::uint64_t kActorComponents = 0x270;
inline constexpr std::uint64_t kComponentNoHit = 0x240;  // (CoopBossNative::addr: the same map)
inline constexpr std::uint64_t kNoHitKeys = 0x20;
inline constexpr std::uint64_t kNoHitValues = 0x28;
inline constexpr std::uint64_t kNoHitSlots = 0x34;
inline constexpr std::int32_t kNoHitMaxSlots = 1024;
inline constexpr std::uint64_t kNoHitSetter = 0x158d40;  // main+: (body, flag) (CoopFormAnchor::kNoHitSetter)
// The actor's controller's own rigid body, as OneshotChangeForceNoHitMode reaches it when its IgnoreCharactorCtrl is 0
// (main+0x295f10c..574): [[[[[[actor+0x270]+0x50]+0x20]+0x10]+8]+0x20].
inline constexpr std::uint64_t kComponentPhysics = 0x50, kPhysicsBodies = 0x20, kBodiesCct = 0x10;
inline constexpr std::uint64_t kCctController = 0x8, kControllerBody = 0x20;
inline constexpr std::uint32_t kGameNoHit = 1u;  // that node's own requester bit
}  // namespace addr

// LICHII_COOP_BOSS_COPY_BOARD's text (fallback key boss_copy_board): on unless "0" or "off".
constexpr bool CopyBoardSwitch(std::string_view value) {
    return value != "0" && value != "off" && value != "OFF" && value != "Off";
}

class Table {
public:
    static constexpr int kCallerOrder = CoopCallerOrders::kBossGuard;
    static constexpr std::uint32_t kOurBit = 0x40000000u;  // (the game's requesters: bits 0, 1; the forms': bit 31)
    struct Want {
        std::uint64_t actor = 0;
        bool closed = false;  // its owner's boss takes no hit now (shown as late as its pose)
        // fix-rally-ball-dies-on-copy-0152: another player's body here (not a boss copy), closed while a rally ball
        // flies in our game (CoopBossRally::BallPass).
        bool player = false;
        // fix-phantom-owner-floor-0152: its controller body must have its contact now (CoopBossNative::FloorBodyDue): the
        // game's own request (bit 0) still on it is taken off, as the hurt move's PhaseChange step does.
        bool floor = false;
    };
    struct Counts {
        std::uint64_t closes = 0;  // a copy held unhittable with its owner's
        std::uint64_t opens = 0;   // let go again
        std::uint64_t calls = 0;   // setter calls made (a value left or came back to 0)
        std::uint64_t floors = 0;  // controller bodies given their contact back (Want::floor)
    };

    // Present thread, every frame (coop_objects Place): every boss and part the walk knows; one left out is gone (its
    // marks forgotten, its memory never touched again).
    void Set(std::vector<Want> wants);
    void SetOn(bool on);
    bool On() const;
    // The caller (coop_callers.h): this frame's bit changes, then one setter call at a time.
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t main_base);
    std::vector<std::string> TakeNotes();
    Counts Totals() const;
    void Reset();

private:
    struct Slot {
        std::uint64_t body = 0;
        std::uint64_t value_at = 0;
    };
    static std::vector<Slot> SlotsOf(CoopPuppet::Guest& guest, std::uint64_t actor);
    static std::uint64_t ControllerBody(CoopPuppet::Guest& guest, std::uint64_t actor);  // 0: none read
    void Frame(CoopPuppet::Guest& guest, std::uint64_t main_base);

    mutable std::mutex mutex_;
    bool on_ = true;
    std::vector<Want> wants_;
    std::map<std::uint64_t, std::set<std::uint64_t>> ours_;  // actor -> its bodies our bit is on
    std::map<std::uint64_t, bool> closed_;                   // actor -> held now (for the lines)
    std::deque<std::pair<std::uint64_t, CoopPuppet::Call>> calls_;  // (actor, call)
    std::vector<std::string> notes_;
    Counts counts_;
};

Table& TheTable();

}  // namespace CoopBossGuard
