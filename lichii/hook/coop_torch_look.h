// SPDX-License-Identifier: GPL-3.0-or-later
//
// timed-torch-seen: the flame of a torch another player lit that ours may not hold, as a picture only.
//
// A torch with the guard `own` (coop_switch_share.h) is held only while one of our own player's torches of the same
// event burns: with its Burning plug on, our room's asker would ask the event our player had no part in (a second
// scene, a second door). A real fire is no way round it, since the chemistry writes that plug from the fire's state at
// every update (coop_torch_flame.h). So the other player's torch stayed dark here until the event was over.
//
// The flame itself is no part of the chemistry: it is an effect of the torch's own effect user (ELink and SLink, so
// its picture, light and sound), played by a key.
//   - The timed torch (Obj_CandleStick_TimeExtinguish_*): its material has IsEffectEmit off, and its AI
//     (Obj_CandleStick_TimeExtinguish_A_01.root.ainb) plays the keys itself: Ignite, Burn, and Extinguish (the smoke).
//   - Every other torch: the chemistry plays Chemical_FireStart and Chemical_Fire (coop_burn_look.h).
// This file plays the same keys on the same user with the chemistry's own two calls (coop_burn_look.h: kStart, kStop).
//
// The start alone shows nothing at the torch: these keys' assets have Matrix 0 (the caller gives the place), so both of
// the game's own starters place the effect, and so do we, right after each start and before it is drawn:
//   - the timed torch's AI: OneShotXLinkSetMtx (run 0x295be00) on the handles of each OneShotXLinkSearchAndEmit, with
//     the actor's rotation and the bottom of its chemistry capsule (kBowlCentre turned with the actor, less
//     kBowlRadius in height);
//   - the chemistry, for the others (0x2ddc54c-0x2ddc604): no rotation, the place of the burning part. That is the
//     same capsule, not the actor's own place: at the actor's, the flame was inside the torch's foot (2026-12-25).
// kSetMatrix is the function under that AI node; it compares the handles' serials itself.
// No element is set alight and no plug is written: the torch's logic, its asker, our Link's Deku Stick and the grass
// see an unlit torch.
//
// Rules (Look::Decide):
//   - a shown torch whose own chemistry does not burn wears the flame. One that burns has the game's own: never two;
//   - while the room's graph drives the torch (ForceControl) it is the room's: no picture;
//   - a shown torch that becomes held keeps the picture until the real fire (coop_torch_flame.h) burns;
//   - no longer shown: the flame stops, and a timed torch smokes as it does when its time is up;
//   - the actor gone, or no walk for kWantMs (a load): stopped. The stop compares the handle's serial, so a stale one
//     does nothing.
// Not kept: the weaker flame of a timed torch's last seconds; ours burns full until theirs is out.
//
// Solo: nothing shown, nothing read or called. LICHII_COOP_TORCH_FLAME=0 turns it off with the held torches' flame. No
// emulator code (tests/lichii/torch_flame_test.cpp).
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "coop_burn_look.h"
#include "coop_puppet.h"
#include "coop_torch_flame.h"

namespace CoopTorchLook {

namespace addr {
inline constexpr std::uint64_t kStart = CoopBurnLook::addr::kStart;  // (xlink, &keyPointer, &handles, 2)
inline constexpr std::uint64_t kStop = CoopBurnLook::addr::kStop;    // (&handles, -1)
inline constexpr std::uint64_t kSetMatrix = 0x86fc20;  // (&handles, &matrix34 (rows, place in the 4th column), &scale)
inline constexpr std::uint64_t kEventMatrix = 0xe0;    // what it writes in the ELink event: 3 x 4 floats
}  // namespace addr

inline constexpr std::uint64_t kSmokeMs = 3000;  // a torch's smoke is stopped after this, if it still plays
inline constexpr std::uint64_t kCheckMs = 1000;  // a flame this old is looked at once: does it still play, and where
// The chemistry capsule all these torches share (SwitchCandlestick_Chemical_0: CenterB, Radius).
inline constexpr float kBowlCentre = 1.4f, kBowlRadius = 0.2f;
inline constexpr std::size_t kMaxTorches = 24;   // at once (the most of one event: 16 in the Shadow Temple)

class Look {
public:
    // Present thread, each objects walk: the fire lines another player's fire is on but ours is not held (shown), and
    // those held (coop_switch_share.h TakeLooks, TakeFlames).
    void Want(const std::vector<CoopTorchFlame::Torch>& shown, const std::vector<CoopTorchFlame::Torch>& held,
              std::uint64_t main, std::uint64_t now_ms);
    // The svc caller (CoopCallers contract, as CoopTorchFlame::Flame).
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t now_ms);
    std::vector<std::string> TakeNotes();
    bool Idle();

private:
    enum Key : std::uint8_t { kIgnite, kBurn, kExtinguish, kFireStart, kFire, kKeys };
    enum class Phase : std::uint8_t {
        off,       // no flame
        started,   // the ignite key plays, the flame key is next
        on,        // both asked
        flame_off, // the flame stopped, the ignite key's stop is next
        smoke,     // the smoke plays until smoke_ms
        done,      // nothing of ours plays: forgotten
    };
    struct State {
        const CoopRoomObjects::SwitchPlug* line = nullptr;
        bool shown = false;
        bool held = false;
        bool gave_up = false;  // its flame key gave no effect
        bool ended = false;    // the stop is the other player's torch going out (smoke), not a handover
        Phase phase = Phase::off;
        std::size_t slot = 0;
        std::uint64_t smoke_ms = 0;
        std::uint64_t place = 0;     // the handles of an effect just started: placed by the next call
        std::uint64_t check_ms = 0;  // when the flame is looked at (0: done)
    };
    // The block: the keys' texts, the cells that point at them (the start's &keyPointer), then two handle pairs a torch,
    // then a matrix and a scale a torch (the set's arguments).
    static constexpr std::uint64_t kTextSize = 0x20;
    static constexpr std::uint64_t kCells = kTextSize * kKeys;
    static constexpr std::uint64_t kHandles = kCells + 0x10 * ((kKeys + 1) / 2);
    static constexpr std::uint64_t kHandleSize = 0x10;
    static constexpr std::uint64_t kPlaces = kHandles + 2 * kHandleSize * kMaxTorches;
    static constexpr std::uint64_t kPlaceSize = 0x40;  // 12 floats, then 3

public:
    static constexpr std::uint64_t kBlockSize = kPlaces + kPlaceSize * kMaxTorches;

private:
    std::uint64_t FlameHandle(const State& s) const { return block_ + kHandles + 2 * kHandleSize * s.slot; }
    std::uint64_t ExtraHandle(const State& s) const { return FlameHandle(s) + kHandleSize; }
    bool WriteBlock(CoopPuppet::Guest& guest, std::uint64_t at);
    std::optional<CoopPuppet::Call> Decide(CoopPuppet::Guest& guest, std::uint64_t actor, State& s,
                                           std::uint64_t now_ms);
    std::optional<CoopPuppet::Call> Play(CoopPuppet::Guest& guest, std::uint64_t actor, Key key, std::uint64_t handle);
    std::optional<CoopPuppet::Call> Place(CoopPuppet::Guest& guest, std::uint64_t actor, const State& s,
                                          std::uint64_t handle) const;
    void Check(CoopPuppet::Guest& guest, const State& s);
    CoopPuppet::Call Stop(std::uint64_t handle) const;
    void Note(const State& s, const char* what);

    std::mutex mutex_;                        // everything
    std::map<std::uint64_t, State> torches_;  // by actor
    std::uint64_t main_ = 0;
    std::uint64_t wanted_ms_ = 0;  // the last walk
    std::vector<std::string> notes_;
    std::deque<std::uint64_t> frame_;  // still to look at this frame
    std::uint64_t started_ = 0;        // the torch whose flame key was asked in the last call
    std::uint64_t block_ = 0;
    bool asked_malloc_ = false;
    bool failed_ = false;
};

Look& TheLook();

}  // namespace CoopTorchLook
