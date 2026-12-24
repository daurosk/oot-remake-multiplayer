// SPDX-License-Identifier: GPL-3.0-or-later
// CoopHvSetup (design-hv-setup-menu-0144): the pack report from coop_puppet.json's "hv" key, the "hv setup:" line and the
// "hv preflight:" lines.
#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "coop_hv_setup.h"

namespace proto = coop::protocol;

TEST_CASE("heroes villains setup: the pack report from the manifests' hv key") {
    std::string kinds;
    for (const auto k : proto::kHvKinds) kinds += (kinds.empty() ? "\"" : ", \"") + std::string(k) + "\"";
    const std::string full = "{\"stand_ins\": [\"CoopSpiritFairy\"], \"hv\": {\"spirit\": true, \"kinds\": [" + kinds + "]}}";
    const proto::HvReady all = CoopHvSetup::PackReport({"{\"stand_ins\": []}", full});
    CHECK(all.bits == (proto::kHvReadySpirit | proto::kHvReadyKinds));
    CHECK(all.kinds_missing == 0);
    // An older pack: no "hv" key, though it names the spirit elsewhere: nothing counts.
    const proto::HvReady old = CoopHvSetup::PackReport({"{\"stand_ins\": [\"CoopSpiritFairy\", \"Enemy_Moblin\"]}"});
    CHECK(old.bits == 0);
    CHECK(old.kinds_missing == proto::kHvKinds.size());
    const proto::HvReady some = CoopHvSetup::PackReport({"{\"hv\": {\"spirit\": false, \"kinds\": [\"Enemy_Moblin\"]}}"});
    CHECK(some.bits == 0);
    CHECK(some.kinds_missing == proto::kHvKinds.size() - 1);
    CHECK(CoopHvSetup::PackReport({}).bits == 0);
}

TEST_CASE("heroes villains setup: /hv start, /hv start alone, /hv stop") {
    using CoopHvSetup::Command;
    using CoopHvSetup::ParseCommand;
    CHECK_FALSE(ParseCommand("hello"));
    CHECK_FALSE(ParseCommand("/hvx"));
    CHECK(ParseCommand("/hv start") == Command::start);
    CHECK(ParseCommand(" /hv  START alone ") == Command::start_alone);
    CHECK(ParseCommand("/hv stop") == Command::stop);
    CHECK(ParseCommand("/hv") == Command::bad);
    CHECK(ParseCommand("/hv stop now") == Command::bad);
    CHECK(ParseCommand("/hv start alone now") == Command::bad);
}

TEST_CASE("heroes villains setup: a guest's /hv start or stop says who can") {
    using CoopHvSetup::Command;
    CHECK(CoopHvSetup::NotHostLine(Command::start) == "Only the host can start Heroes vs Villains.");
    CHECK(CoopHvSetup::NotHostLine(Command::start_alone) == "Only the host can start Heroes vs Villains.");
    CHECK(CoopHvSetup::NotHostLine(Command::stop) == "Only the host can stop Heroes vs Villains.");
    CHECK(CoopHvSetup::NotHostLine(Command::bad).empty());
}

TEST_CASE("heroes villains setup: a refused start has a reason, one that may go has none") {
    const auto name = [](std::uint8_t n) { return n == 2 ? std::string("Zelda") : std::string("Link"); };
    const auto why = [&](const proto::HvPreflight& p, std::uint8_t flags) {
        const std::string line = CoopHvSetup::FirstFail(p, flags, 1, name);
        CHECK(line.empty() == proto::hv_start_ok(p, flags));
        return line;
    };
    CHECK(why({0, {{1, 0}, {2, 0}}}, 0).empty());
    CHECK(why({proto::kHvSessionSides, {{1, 0}, {2, 0}}}, 0) == "Needs at least one Hero and one Villain");
    CHECK(why({proto::kHvSessionAlone, {{1, 0}}}, 0) == "Nobody to play against");
    CHECK(why({proto::kHvSessionAlone, {{1, 0}}}, proto::kHvSetupTestAlone).empty());
    CHECK(why({0, {{1, 0}, {2, proto::kHvCheckNoReady}}}, 0) == "Zelda: checking...");
    // Ours first, then the session's, then another player's.
    CHECK(why({proto::kHvSessionRace, {{2, proto::kHvCheckSeed}, {1, proto::kHvCheckModsPending}}}, 0) ==
          "Your game is still reading its mods");
    CHECK(why({proto::kHvSessionRace, {{1, 0}, {2, proto::kHvCheckSeed}}}, 0) == "Race mode is on: turn it off first");
}

TEST_CASE("heroes villains setup: the hv setup line and the preflight lines") {
    CoopHvSetup::SetupFacts f;
    f.number = 3;
    f.release = "0.15.0";
    f.sides = {{"Link", false}, {"Zelda", true}};
    f.difficulty = "life 100% damage 100%";
    f.mods = 2;
    CHECK(CoopHvSetup::SetupLine(f) == "hv setup: #3 kit 0.15.0 protocol " + std::to_string(proto::kProtocolVersion) +
                                           " place world sides Link=H,Zelda=V villains auto rules Casual rounds off "
                                           "difficulty life 100% damage 100% seed none mods 2");
    f.flags = proto::kHvSetupTestAlone;
    f.rules.rounds = true;
    f.rules.villain_lives = 5;
    f.seed = "N2BTEYKM";
    const std::string line = CoopHvSetup::SetupLine(f);
    CHECK(line.find("#3 test alone kit") != std::string::npos);
    CHECK(line.find("rules Match rounds on survive 10min") != std::string::npos);
    CHECK(line.find("seed N2BTEYKM") != std::string::npos);
    // Phase 3's Copy setup before a Start: the staged setup, said so after the number.
    CoopHvSetup::SetupFacts staged = f;
    staged.flags = 0;
    staged.staged = true;
    CHECK(CoopHvSetup::SetupLine(staged).find("#3 ready to start kit") != std::string::npos);
    CHECK(CoopHvSetup::SetupLine(f).find("ready to start") == std::string::npos);

    const auto name = [](std::uint8_t n) { return n == 2 ? std::string("Zelda") : std::string("Link"); };
    const proto::HvPreflight first{0, {{1, 0}, {2, proto::kHvCheckModsDiffer | proto::kHvCheckNoReady}}};
    CHECK(CoopHvSetup::NewFails(nullptr, first, name) ==
          std::vector<std::string>{"hv preflight: Zelda no pack report fail", "hv preflight: Zelda mods differ fail"});
    const proto::HvPreflight next{0, {{1, 0}, {2, proto::kHvCheckModsDiffer}}};
    CHECK(CoopHvSetup::NewFails(&first, next, name).empty());  // only what turned red
    CHECK(CoopHvSetup::OwnLines(next, 2) == std::vector<std::string>{"Your mods differ: open the Mods tab"});
    CHECK(CoopHvSetup::OwnLines(next, 1).empty());
    // Spirit and kinds missing are one line for the player: run Update.
    CHECK(CoopHvSetup::OwnLines(proto::HvPreflight{0, {{2, proto::kHvCheckNoSpirit | proto::kHvCheckKinds}}}, 2).size() == 1);
}
