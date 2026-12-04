// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-form-unlock-banner (owner 2026-12-04: "Stalfos form unlocked! Hold D-pad down to swap."; 02:20 UTC Q3: the
// swap button is holding the left stick down, so "Hold the left stick down to swap."): the moment a kill unlocks a
// form, the game's own banner (SimpleInfo_00, through the module's notice feed) says so to the unlocking player only,
// once per form, never in a cutscene or a menu, solo too.
//
// The kill gate's Book (coop_enemy_forms_unlock.h) reports each kind EARNED during play (TakeNewlyEarned); this file
// holds those kinds until the player is in free play (in play, no event, no menu, no swap strip, for kSettleMs: the
// swap button's own rule) and drops repeats for the session (cleared at the title). The module's native-banner step
// (hookshot/src/coop_hookshot.cpp NativeStep) Takes one kind when the banner is free and not held, names it with the
// game's own name of the enemy (CoopEnemyFormsGame::KindName) and feeds Line() as an ordinary notice. No wire, no
// patch, no pack change.
//
// Threads: Frame on the module frame (present thread); Take from the native step (any thread). Mutex inside.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace CoopFormUnlockNotice {

// Free play must last this long before a notice is taken (a room-clear cutscene straight after the kill: the banner
// comes once control is back).
inline constexpr std::uint64_t kSettleMs = 1000;
// At most this many kinds wait; the oldest goes (logged).
inline constexpr std::size_t kMaxWaiting = 8;

// The two English texts around the game's name of the enemy (coop_i18n.cpp shape rows translate them): the swap hint
// (the left stick held down, L3: owner 12-04 Q3), or for a child-only kind unlocked as adult (the Stalchild) the hint that would work (owner question 1: yes).
inline constexpr std::string_view kTail = " form unlocked! Hold the left stick down to swap.";
inline constexpr std::string_view kTailChild = " form unlocked! Child Link can swap to it.";

struct Ready {
    std::string enemy;     // "Enemy_Stalfos"
    std::string actor;     // "CoopForm_Stalfos" (empty: not a kind of the forms table)
    bool fits_age = true;  // the kind takes Link at his age now (CoopEnemyForms::AgeFits)
};

// The English line for `name` (the game's name of the enemy).
std::string Line(std::string_view name, bool fits_age);

// The queue (pure; the free functions below keep one, under a mutex).
class Notice {
public:
    // Every module frame. `newly`: kinds earned since the last frame. `title`: the title is up (the announced set and
    // the waiting kinds are dropped). `free`: free play now. `adult`: Link is adult (none: not known, taken as child).
    // Returns the lines to log.
    std::vector<std::string> Frame(const std::vector<std::string>& newly, bool title, bool free,
                                   std::optional<bool> adult, std::uint64_t now_ms);
    // The oldest waiting kind, only while free play has lasted kSettleMs; it is then announced for the session.
    std::optional<Ready> Take();
    std::size_t Waiting() const { return waiting_.size(); }

private:
    std::deque<std::string> waiting_;
    std::set<std::string, std::less<>> announced_;
    std::optional<std::uint64_t> free_since_;
    bool settled_ = false;
    bool adult_ = false;
};

// The module frame (present thread).
std::vector<std::string> Frame(const std::vector<std::string>& newly, bool title, bool free, std::optional<bool> adult,
                               std::uint64_t now_ms);
// The native step (any thread).
std::optional<Ready> Take();

}  // namespace CoopFormUnlockNotice
