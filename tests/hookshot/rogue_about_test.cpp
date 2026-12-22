// SPDX-License-Identifier: GPL-3.0-or-later
// Trial of Courage pick cards (build-trial-ability-abouts-0152): every offerable row says what it does at the level the
// card gives (CoopRogueLevel::AboutOf / ArsenalAbout), with that level's numbers, never empty, no token left, and fits
// the card's line beside the timer (coop_rogue_pick_ui.cpp ShownFor: kLineWidth - Width("   99 s")).
#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>

#include "coop_native_ui.h"
#include "coop_rogue_arsenal.h"
#include "coop_rogue_level.h"
#include "coop_rogue_pick_ui.h"

namespace {

namespace lv = CoopRogueLevel;
namespace ar = CoopRogueArsenal;
namespace nui = CoopNativeUi;

std::size_t Budget() { return CoopRoguePickUi::kLineWidth - nui::Width("   99 s"); }

void CheckLine(const std::string& about, std::string_view name, int level) {
    INFO(name, " lv ", level, ": ", about);
    CHECK_FALSE(about.empty());
    CHECK(about.find('{') == std::string::npos);
    CHECK(about.find('}') == std::string::npos);
    CHECK(nui::Width(about) <= Budget());
}

}  // namespace

TEST_CASE("rogue about: every Table() row at every level has a fitting line") {
    REQUIRE_FALSE(lv::Table().empty());
    for (const lv::Row& r : lv::Table()) {
        for (int level = 1; level <= std::max(r.max_level, 1); ++level) {
            const std::string about = lv::AboutOf(r, level);
            CheckLine(about, r.name, level);
            if (r.max_level > 1) CHECK(about.rfind("Lv " + std::to_string(level) + ": ", 0) == 0);
            if (r.kind == lv::Kind::combo) CHECK(about.find("(replaces ") != std::string::npos);
        }
    }
}

TEST_CASE("rogue about: every arsenal row (trial rows too) at every level has a fitting line") {
    for (std::size_t i = 0; i < ar::kRows.size(); ++i) {
        const ar::Row& r = ar::kRows[i];
        CHECK_MESSAGE(!r.caption.empty(), r.name);
        for (int level = 1; level <= r.max_level; ++level) CheckLine(lv::ArsenalAbout(i, level), r.name, level);
    }
    CHECK(lv::ArsenalAbout(ar::kRows.size(), 1).empty());
}

TEST_CASE("rogue about: the level's numbers are filled in") {
    std::size_t bomb = ar::kRows.size();
    for (std::size_t i = 0; i < ar::kRows.size(); ++i) {
        if (ar::kRows[i].id == "bomb_bloom") bomb = i;
    }
    REQUIRE(bomb < ar::kRows.size());
    CHECK(lv::ArsenalAbout(bomb, 1) == "Lv 1: 1 bomb blast at the nearest enemy every 5 s, 150% power");
    CHECK(lv::ArsenalAbout(bomb, 2) == "Lv 2: 1 bomb blast at the nearest enemy every 4.75 s, 200% power");
    CHECK(lv::ArsenalAbout(bomb, 4) == "Lv 4: 2 bomb blasts at the nearest enemy every 3.75 s, 150% power");
    CHECK(lv::ArsenalAbout(bomb, 99) == lv::ArsenalAbout(bomb, ar::kRows[bomb].max_level));   // clamped
}

TEST_CASE("rogue about: combos say every part of their effect") {
    const auto about = [](std::string_view id) {
        for (std::size_t i = 0; i < ar::kRows.size(); ++i) {
            if (ar::kRows[i].id == id) return lv::ArsenalAbout(i, 1);
        }
        return std::string();
    };
    CHECK(about("embrace").find("Once a wave a killing blow leaves 3 hearts") == 0);
    CHECK(about("iron_hide").find("Hits +130%, hurt -60%, 1 in 10 blocked") == 0);
    CHECK(about("fairy_fountain").find("Heals 1/4 heart every 4 s, 0.5 s ward") == 0);
}
