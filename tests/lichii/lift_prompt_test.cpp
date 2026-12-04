// SPDX-License-Identifier: GPL-3.0-or-later
// Row 312 (patch 0062): the lift's mode word and the guard's rule (lichii/hook/coop_lift_prompt.h). The guard's C
// itself runs frame by frame in tools/hookshot/tests/test_lift_prompt.py with the same frames.
#include <doctest/doctest.h>

#include <cstdint>

#include "coop_lift_prompt.h"

using CoopLiftPrompt::Mode;

TEST_CASE("lift prompt: the mode of the lift") {
    CHECK(CoopLiftPrompt::ModeOf(false) == Mode::none);
    CHECK(CoopLiftPrompt::ModeOf(true) == Mode::carried);
    // carry-form: a form whose A is not Link's hides the prompt too (four input pairs)
    CHECK(CoopLiftPrompt::ModeOf(false, false) == Mode::none);
    CHECK(CoopLiftPrompt::ModeOf(true, false) == Mode::carried);
    CHECK(CoopLiftPrompt::ModeOf(false, true) == Mode::carried);
    CHECK(CoopLiftPrompt::ModeOf(true, true) == Mode::carried);
    static_assert(static_cast<std::uint32_t>(Mode::none) == 0 && static_cast<std::uint32_t>(Mode::carried) == 1);
}

TEST_CASE("lift prompt: the word Hookshot reads") {
    const std::uint32_t* word = CoopLiftPrompt::Word();
    REQUIRE(word != nullptr);
    CoopLiftPrompt::SetCarried(true);
    CHECK(*word == 1);
    CHECK(CoopLiftPrompt::Get() == Mode::carried);
    CoopLiftPrompt::SetCarried(false);
    CHECK(*word == 0);
    CHECK(CoopLiftPrompt::Word() == word);  // one word for the module's life
}

TEST_CASE("lift prompt: two writers, carried and form hides") {
    const std::uint32_t* word = CoopLiftPrompt::Word();
    CoopLiftPrompt::SetCarried(false);
    CoopLiftPrompt::SetFormHides(false);
    CHECK(*word == 0);
    CoopLiftPrompt::SetFormHides(true);  // alone
    CHECK(*word == 1);
    CHECK(CoopLiftPrompt::Get() == Mode::carried);
    CoopLiftPrompt::SetCarried(true);  // both
    CHECK(*word == 1);
    CoopLiftPrompt::SetFormHides(false);  // carried still holds it
    CHECK(*word == 1);
    CoopLiftPrompt::SetCarried(false);  // both cleared
    CHECK(*word == 0);
    CoopLiftPrompt::SetCarried(true);  // carried alone, the form's clear does not take it
    CoopLiftPrompt::SetFormHides(false);
    CHECK(*word == 1);
    CoopLiftPrompt::SetCarried(false);
    CHECK(CoopLiftPrompt::Get() == Mode::none);
}

TEST_CASE("lift prompt: a carried Link goes to the clear, anything else is the game's") {
    // the same frames as test_lift_prompt.py's harness
    CHECK(CoopLiftPrompt::Guard(Mode::none, 0x18).action == 0x18);
    CHECK_FALSE(CoopLiftPrompt::Guard(Mode::none, 0x18).no_flags);
    CHECK(CoopLiftPrompt::Guard(Mode::none, 0).action == 0);
    const auto carried = CoopLiftPrompt::Guard(Mode::carried, 0x18);
    CHECK(carried.action == 0);
    CHECK(carried.no_flags);
    CHECK(CoopLiftPrompt::Guard(Mode::carried, 0).action == 0);
    CHECK(CoopLiftPrompt::Guard(static_cast<Mode>(2), 7).action == 7);  // an unknown word: the game's
}
