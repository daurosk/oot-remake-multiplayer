// SPDX-License-Identifier: GPL-3.0-or-later
// Row 312 (owner 12-01: "The text on the bottom flashes rapidly when holding a player"; Hookshot patch 0062): the
// game's one action-button prompt on a carried player's screen, as the game's own Ruto carry has it (none).
//
// The prompt (HUD singleton, set main+0x340bdf0 / clear main+0x444a90 x0 = 0) is written by the Player step
// main+0x2e73160 from the action its picker main+0x203b70 stores to Player+0x1850. A carried player's own Link,
// placed in the carrier's hands, has the carrier's liftable copy in reach: its 'Pick Up' came and went.
//
// The module says each frame whether another player carries our Link (Mode, one word: Hookshot's export
// hos_coop_lift_prompt_word); patch 0062 (nx2/coop_copy_prompt.py, the guard 0060 put on main+0x2e73d84) reads it for
// every Player that is not a listed copy: carried -> w8, Player+0x1854 and w9 are 0, the step's clear (no prompt);
// none -> the game's own prompt, as shipped. Without the module (or with an older Hookshot) nothing changes.
#pragma once

#include <cstdint>

namespace CoopLiftPrompt {

// The word's values (= hookshot/src/hos_coop_lift_prompt.h HOS_COOP_LIFT_PROMPT_*).
enum class Mode : std::uint32_t {
    none = 0,     // the game's own prompt
    carried = 1,  // 1 = no action prompt (carried, or a form whose A is not Link's)
};

// carried: another player carries our Link (CoopLiftPlayer::Victim::Carried). form_hides: our Link is in an enemy
// form and his picker's action is not one A gives back to Link (CoopEnemyForms::HidesPrompt; carry-form, owner 12-04).
constexpr Mode ModeOf(bool carried, bool form_hides = false) {
    return carried || form_hides ? Mode::carried : Mode::none;
}

// The patch 0062 guard's rule at main+0x2e73d84 (its C text in nx2/coop_copy_prompt.py; tools/hookshot/tests/
// test_lift_prompt.py runs both with the same frames). `action` is w8 (Player+0x1850, the picker's action). Returns
// the action the step goes on with, and whether the Player+0x1c2c load is skipped (its bits 4/5 would set actions
// 0x1d / 0x22: never on a carried Link).
struct Step {
    std::uint32_t action = 0;
    bool no_flags = false;
};
constexpr Step Guard(Mode mode, std::uint32_t action) {
    return mode == Mode::carried ? Step{0, true} : Step{action, false};
}

// The word Hookshot reads (any thread; relaxed) = ModeOf(carried, form_hides). Two writers, each every frame with
// its own flag (a lost race between the two stores heals on the next frame): SetCarried by CoopLiftPlayerGame::Frame
// (false when it ends), SetFormHides by the forms' calc-thread caller (false when no form is on).
void SetCarried(bool carried);
void SetFormHides(bool form_hides);
Mode Get();
const std::uint32_t* Word();  // valid for the module's life

}  // namespace CoopLiftPrompt
