// SPDX-License-Identifier: GPL-3.0-or-later
// The seed gate's offer (hookshot/src/coop_seed_gate.h, docs/seed-gate.md): what a join refused for the randomizer
// seed offers, from the refusal's world.
#include <doctest/doctest.h>

#include <cctype>
#include <string>
#include <vector>

#include "coop_rando.h"
#include "coop_seed_gate.h"

using namespace coop::protocol;
using CoopSeedGate::Action;
using CoopSeedGate::Plan;

namespace {

ModEntry Seed(const std::string& id, std::uint8_t hash = 5) {
    ModEntry e{id, "", {}};
    e.hash[0] = hash;
    return e;
}

JoinWorld HostWorld(std::vector<ModEntry> seeds, std::vector<ModSetting> rando,
               WorldMismatch mismatch = WorldMismatch::missing) {
    JoinWorld w;
    w.mismatch = mismatch;
    w.host_name = "Saria";
    w.host_release = "v0.12.0";
    w.host_seeds = std::move(seeds);
    w.rando = std::move(rando);
    return w;
}

ModSetting R(const char* key, std::string value) { return {"oot-remake-randomizer", key, std::move(value)}; }

bool Says(const CoopSeedGate::Offer& o, const std::string& words) {
    for (const std::string& l : o.lines) {
        if (l.find(words) != std::string::npos) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("seed gate: a host on a Mods tab seed: build it, with the host's values") {
    const auto o = Plan(HostWorld({Seed("randomizer-ab12-keysanity")},
                             {R("on", "1"), R("seed", "AB12"), R("preset", "keysanity"), R("settings", "")}),
                        {}, "v0.12.0");
    CHECK(o.action == Action::kBuild);
    CHECK(o.seed == "AB12");
    CHECK(o.preset == "keysanity");
    CHECK(o.settings.empty());
    CHECK(o.folder == "randomizer-AB12-keysanity");
    CHECK(o.yes == "Yes");
    CHECK(o.title == "Saria plays randomizer seed AB12-KEYSANITY");
    CHECK(o.lines == std::vector<std::string>{"Saria is playing a randomizer.", "You'll need to build the seed to join.",
                                              "This will take a minute or two.", "Then Squadala will need to restart.",
                                              "Is this okay?", ""});

    // From another seed of this game's own, on another kit: built all the same, and the kit named.
    const auto other = Plan(HostWorld({Seed("randomizer-ab12")}, {R("on", "1"), R("seed", "AB12"), R("preset", "default")}),
                            {Seed("randomizer-zz9")}, "v0.11.12");
    CHECK(other.action == Action::kBuild);
    CHECK(other.folder == "randomizer-AB12");
}

TEST_CASE("seed gate: a settings string of the host's makes its folder by the string's hash") {
    const std::string settings = "OOTRR1-" + std::string(300, 'A');   // (longer than 256: carried whole now)
    const std::string folder = CoopRando::FolderFor("AB12", settings);
    std::string id = folder;
    for (char& c : id) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const auto o = Plan(HostWorld({Seed(id)}, {R("on", "1"), R("seed", "AB12"), R("preset", "default"), R("settings", settings)}),
                        {}, "");
    CHECK(o.action == Action::kBuild);
    CHECK(o.settings == settings);
    CHECK(o.folder == folder);
}

TEST_CASE("seed gate: a host on the base game: turn the randomizer off") {
    const auto o = Plan(HostWorld({}, {}, WorldMismatch::extra), {Seed("randomizer-zz9")}, "");
    CHECK(o.action == Action::kTurnOff);
    CHECK(o.title == "Saria plays without the randomizer");
    CHECK(Says(o, "Saria is not using a randomizer."));
    CHECK(Says(o, "You'll need to turn yours off to join."));
    CHECK(o.yes == "Yes");
}

TEST_CASE("seed gate: what this game cannot do itself: a hand-put seed, another kit's build, changed settings") {
    // A seed folder put in by hand: its hand_seed naming the folder (sent with the host's switch off too).
    const auto hand = Plan(HostWorld({Seed("randomizer-mine")},
                                {R("on", "0"), R("seed", ""), R("hand_seed", "0123456789abcdef randomizer-mine")}),
                           {}, "");
    CHECK(hand.action == Action::kNone);
    CHECK(hand.yes.empty());
    CHECK(Says(hand, "Saria is playing a hand-made seed."));
    CHECK(Says(hand, "Ask the host for its seed folder, put it"));
    const auto named = Plan(HostWorld({Seed("randomizer-mine")},
                                 {R("on", "1"), R("seed", "AB12"), R("hand_seed", "0123456789abcdef randomizer-mine")}),
                            {}, "");
    CHECK(named.action == Action::kNone);
    CHECK(Says(named, "hand-made seed"));
    // The same folder, other files: another kit's OOTRR.
    const auto kit = Plan(HostWorld({Seed("randomizer-ab12")}, {R("on", "1"), R("seed", "AB12"), R("preset", "default")},
                               WorldMismatch::other_files),
                          {Seed("randomizer-ab12", 9)}, "v0.11.12");
    CHECK(kit.action == Action::kNone);
    CHECK(Says(kit, "Update to the host's Squadala version,"));
    CHECK(Says(kit, "(v0.12.0), then join again."));
    // The host's settings now make another folder than the one it plays (changed before its restart).
    const auto changed = Plan(HostWorld({Seed("randomizer-ab12")}, {R("on", "1"), R("seed", "CD34"), R("preset", "default")}),
                              {}, "");
    CHECK(changed.action == Action::kNone);
    CHECK(changed.title == "Saria's randomizer settings changed");
    CHECK(Says(changed, "Ask the host to restart Squadala,"));
}

TEST_CASE("seed gate: row 470: the host's game plays a seed with its randomizer off: not called hand-made") {
    // Switched off since its start (or an older kit's Mods tab row off: no randomizer values at all), no hand_seed.
    for (const auto& rando : {std::vector<ModSetting>{R("on", "0"), R("seed", "AB12"), R("preset", "default")},
                              std::vector<ModSetting>{}}) {
        const auto o = Plan(HostWorld({Seed("randomizer-ab12")}, rando), {}, "");
        CHECK(o.action == Action::kNone);
        CHECK(o.yes.empty());
        CHECK(o.title == "Saria's randomizer is switched off");
        CHECK(o.lines == std::vector<std::string>{"The host's game still plays a seed,", "but its Randomizer is off.",
                                                  "Ask the host to turn it on or restart,", "then join again.", ""});
        CHECK_FALSE(Says(o, "hand-made"));
        for (const std::string& l : o.lines) CHECK(l.size() <= CoopSeedGate::kLineBytes);
    }
    // With the host's switch on and its folder: Build as before.
    const auto on = Plan(HostWorld({Seed("randomizer-ab12")}, {R("on", "1"), R("seed", "AB12"), R("preset", "default")}),
                         {}, "");
    CHECK(on.action == Action::kBuild);
}

TEST_CASE("seed gate: a short name stays whole, a long one is cut with an ellipsis to fit the line") {
    const auto o = Plan(HostWorld({Seed("randomizer-ab12")}, {R("on", "1"), R("seed", "AB12")}), {}, "");
    CHECK(o.lines[0] == "Saria is playing a randomizer.");
    JoinWorld w = HostWorld({Seed("randomizer-ab12")}, {R("on", "1"), R("seed", "AB12")});
    w.host_name = "SixteenLettersXY";   // (" is playing a randomizer." leaves 15)
    const auto cut = Plan(w, {}, "");
    CHECK(cut.lines[0] == "SixteenLette... is playing a randomizer.");
    CHECK(cut.lines[0].size() == CoopSeedGate::kLineBytes);
}

TEST_CASE("seed gate: every page's line fits a title button, a long name and seed too") {
    const std::string name = "\xe4\xbd\xa0\xe5\xa5\xbd\xe4\xbd\xa0\xe5\xa5\xbd\xe4\xbd\xa0\xe5\xa5\xbd\xe4\xbd\xa0\xe5\xa5\xbd"
                             "LongNameLong";   // (8 three-byte letters and 8 more: 16 letters, 32 bytes)
    const std::string seed(63, 'Z');
    const std::string settings = "OOTRR1-" + std::string(390, 'A');
    std::string id = CoopRando::FolderFor(seed, settings);
    for (char& c : id) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const auto named = [&name](JoinWorld w) {
        w.host_name = name;
        return w;
    };
    const std::vector<CoopSeedGate::Offer> offers = {
        Plan(named(HostWorld({Seed(id)}, {R("on", "1"), R("seed", seed), R("settings", settings)})), {}, ""),
        Plan(named(HostWorld({}, {}, WorldMismatch::extra)), {}, ""),
        Plan(named(HostWorld({Seed("randomizer-mine")}, {R("on", "0")})), {}, ""),
        Plan(named(HostWorld({Seed(id)}, {R("on", "1"), R("seed", seed), R("settings", settings)},
                             WorldMismatch::other_files)),
             {}, "v0.11.0-a-very-long-release-name-of-a-kit"),
        Plan(named(HostWorld({Seed("randomizer-ab12")}, {R("on", "1"), R("seed", "CD34")})), {}, ""),
    };
    for (const auto& o : offers) {
        for (const auto& l : o.lines) CHECK(l.size() <= CoopSeedGate::kLineBytes);
        for (const auto& l : CoopSeedGate::WorkingLines(o)) CHECK(l.size() <= CoopSeedGate::kLineBytes);
        for (const auto& l : CoopSeedGate::DoneLines(o.action)) CHECK(l.size() <= CoopSeedGate::kLineBytes);
        for (const auto& l : CoopSeedGate::FailedLines(o.action)) CHECK(l.size() <= CoopSeedGate::kLineBytes);
    }
    CHECK(offers[0].lines[0].size() <= CoopSeedGate::kLineBytes);   // (the name cut with "...")
    CHECK(offers[0].lines[0].find("... is playing a randomizer.") != std::string::npos);
    CHECK(offers[0].lines[0].rfind("\xe4\xbd\xa0", 0) == 0);
    const auto working = CoopSeedGate::WorkingLines(offers[0]);
    CHECK(working[0].rfind("Seed: ZZZ", 0) == 0);
    CHECK(working[0].size() == CoopSeedGate::kLineBytes);
    CHECK(working[0].substr(working[0].size() - 3) == "...");
    CHECK(working[1].rfind("Settings: OOTRR1-AAA", 0) == 0);
    CHECK(working[2].empty());
    CHECK(working.size() == 3);
    CHECK(std::string(CoopSeedGate::kBuildingHelp).size() <= 100);   // (one title hint line, not paged)
    CHECK(CoopSeedGate::DoneLines(Action::kBuild) ==
          std::vector<std::string>{"The randomizer seed has been built.", "Squadala will now close.",
                                   "Relaunch 'Start Squadala.bat'", "Then attempt to join this server again.", ""});
    CHECK(CoopSeedGate::FitLine("abc", 40) == "abc");
    CHECK(CoopSeedGate::FitLine(std::string(41, 'x'), 40) == std::string(37, 'x') + "...");
}

TEST_CASE("seed gate: Longshot's menu: the rows' values and the help, the seed cut to keep it one line") {
    CHECK(CoopSeedGate::YesValue(Action::kBuild) == "Build the Seed");
    CHECK(CoopSeedGate::YesValue(Action::kTurnOff) == "Turn Randomizer Off");
    CHECK(std::string(CoopSeedGate::kOkayValue) == "Close Squadala");
    CHECK(CoopSeedGate::AskHelp(Action::kBuild) ==
          "This will begin the seed building process. Please stay on this screen for a minute or two.");
    CoopSeedGate::Offer o;
    o.action = Action::kBuild;
    o.seed = "JTST";
    CHECK(CoopSeedGate::DoneHelp(o) ==
          "The seed JTST has been built, and will be active the next time you launch Squadala.");
    o.seed = std::string(63, 'Z');
    const std::string cut = CoopSeedGate::DoneHelp(o);
    CHECK(cut.size() == CoopSeedGate::kHelpLetters);
    CHECK(cut.find("ZZZ... has been built") != std::string::npos);
    for (Action a : {Action::kBuild, Action::kTurnOff}) CHECK(CoopSeedGate::AskHelp(a).size() <= CoopSeedGate::kHelpLetters);
    CoopSeedGate::Offer off;
    off.action = Action::kTurnOff;
    CHECK(CoopSeedGate::DoneHelp(off) ==
          "Your randomizer has been turned off. Squadala must now be relaunched for this change to take effect.");
}
