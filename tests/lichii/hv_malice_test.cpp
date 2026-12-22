// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include "coop_hv_malice.h"

namespace hm = CoopHvMalice;
namespace proto = coop::protocol;
using Reason = proto::PossessReason;

TEST_CASE("hv malice: the meter's chat line") {
    CHECK(hm::MeterLine(0) == "Malice: 0 raises");
    CHECK(hm::MeterLine(199) == "Malice: 1 raise");
    CHECK(hm::MeterLine(300) == "Malice: 3 raises");
}

TEST_CASE("hv malice: MALICE_STATE makes a line for its own Villain only") {
    hm::Meter m;
    CHECK_FALSE(m.On({3, 100, 0, Reason::none}, 2));
    CHECK_FALSE(m.On({2, 100, 0, Reason::none}, 0));  // out of the session
    CHECK(m.On({2, 200, 0, Reason::none}, 2) == "Malice: 2 raises");
    CHECK(m.On({2, 100, 1, Reason::none}, 2) == "Malice: 1 raise");  // allowed: what is left
    CHECK(m.On({2, 40, 2, Reason::no_malice}, 2) == "No raise: not enough Malice");
    CHECK(m.On({2, 40, 3, Reason::mode_off}, 2) == "No raise: Malice spawns are off");
    CHECK(m.On({2, 40, 4, Reason::near_hero}, 2) == "No raise: too near a Hero");
    for (int r = 1; r <= proto::kMaxRaiseReason; ++r) {
        CHECK(hm::RefusedLine(static_cast<Reason>(r)) != "No raise: unknown");
    }
}

TEST_CASE("hv malice: /malice says the meter, or why there is none") {
    CHECK(hm::IsCommand("/malice"));
    CHECK(hm::IsCommand("  /Malice "));
    CHECK_FALSE(hm::IsCommand("/malicex"));
    CHECK_FALSE(hm::IsCommand("malice"));
    CHECK_FALSE(hm::IsCommand(""));
    hm::Meter m;
    proto::HvSettings hv;
    CHECK(m.Line(hv, true) == "Malice: Heroes vs Villains is off");
    hv.on = true;
    CHECK(m.Line(hv, false) == "Malice: only a Villain has it");
    CHECK(m.Line(hv, true) == "Malice: nothing heard from the server yet");
    m.On({2, 250, 0, Reason::none}, 2);
    CHECK(m.Line(hv, true) == "Malice: 2 raises");
    hv.malice = false;
    CHECK(m.Line(hv, true) == "Malice: the host has Malice spawns off");
    hv.malice = true;
    m.Reset();
    CHECK(m.Line(hv, true) == "Malice: nothing heard from the server yet");
}
