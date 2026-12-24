// SPDX-License-Identifier: GPL-3.0-or-later
// Match the host (hookshot/src/coop_match_host.h, design-mods-match-host-0144): the record of the player's own
// switches, the boot's way back, and when a guest's game tells and acts.
#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "../test_temp.h"
#include "coop_match_host.h"
#include "coop_profile_mods.h"

namespace fs = std::filesystem;
namespace proto = coop::protocol;

namespace {
std::string ReadFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}
void WriteFile(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary | std::ios::trunc) << text;
}
bool SameOwn(const std::vector<CoopProfileMods::Switch>& a, const std::vector<CoopProfileMods::Switch>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].id != b[i].id || a[i].path != b[i].path || a[i].on != b[i].on) return false;
    }
    return true;
}
proto::MatchPlan Plan(std::vector<std::string> off, std::vector<std::string> on) {
    proto::MatchPlan p;
    p.off = std::move(off);
    p.on = std::move(on);
    return p;
}
}  // namespace

TEST_CASE("match host: the record is read as written, and the first own value of a mod is kept") {
    CoopMatchHost::Record r;
    CoopMatchHost::Remember(r, "Mika", {{"local/chests", "mods/chests", true}, {"local/hud2", "mods/hud2", false}});
    const auto back = CoopMatchHost::Parse(CoopMatchHost::Text(r));
    REQUIRE(back);
    CHECK(SameOwn(back->own, r.own));
    CHECK(back->keep_next_start == r.keep_next_start);
    CHECK(back->host == "Mika");
    r.keep_next_start = true;
    CHECK(CoopMatchHost::Parse(CoopMatchHost::Text(r))->keep_next_start);
    r.keep_next_start = false;
    CHECK_FALSE(back->joined);
    r.joined = true;
    CHECK(CoopMatchHost::Parse(CoopMatchHost::Text(r))->joined);
    r.joined = false;
    // A second match (the host changed its mods): the earlier own value stays, a new mod is added.
    CoopMatchHost::Remember(r, "Mika", {{"local/chests", "mods/chests", false}, {"local/fast", "mods/fast", true}});
    REQUIRE(r.own.size() == 3);
    CHECK(r.own[0].on);   // the player's own, not the matched off
    CHECK(r.own[2].id == "local/fast");
    CHECK_FALSE(CoopMatchHost::Parse("something else\n"));
    // Lines it does not know (a later version) are skipped; a broken own line too.
    const auto odd = CoopMatchHost::Parse("coop-match-host 1\r\nhost A\r\nnew thing\r\nown\tmaybe\tx\ty\r\nown\toff\tid\tmods/id\r\n");
    REQUIRE(odd);
    REQUIRE(odd->own.size() == 1);
    CHECK(odd->own[0].path == "mods/id");
    CHECK_FALSE(odd->own[0].on);
}

TEST_CASE("match host: the option is on unless off, and which starts join by themselves") {
    CHECK(CoopMatchHost::OnIn(""));
    CHECK(CoopMatchHost::OnIn("match_host_mods = on\n"));
    CHECK_FALSE(CoopMatchHost::OnIn("[x]\nmatch_host_mods = off\n"));
    CHECK_FALSE(CoopMatchHost::OnIn("match_host_mods=0"));
    CHECK(CoopMatchHost::JoinPending("rejoin_once = 1\n", "", false));
    CHECK_FALSE(CoopMatchHost::JoinPending("rejoin_once = 0\nlast_invite = ABC\n", "", true));
    CHECK(CoopMatchHost::JoinPending("last_invite = ABC\n", "auto_rejoin = on\n", true));
    CHECK_FALSE(CoopMatchHost::JoinPending("last_invite = ABC\n", "auto_rejoin = on\n", false));   // (the last run joined nobody)
    CHECK_FALSE(CoopMatchHost::JoinPending("last_invite =\n", "auto_rejoin = on\n", true));
    CHECK_FALSE(CoopMatchHost::JoinPending("", "", true));
}

TEST_CASE("match host: with Auto-rejoin on and the host gone, the second start has the own mods back") {
    const fs::path profile = ModTestDir("coop-match-host-gone");
    const fs::path home = profile / "squadala";
    const std::string coop = "last_invite = ABC\n", options = "auto_rejoin = on\n";
    CoopMatchHost::Record r;
    CoopMatchHost::Remember(r, "Mika", {{"local/chests", "mods/chests", true}});
    r.keep_next_start = r.joined = true;
    WriteFile(home / CoopMatchHost::kFile, CoopMatchHost::Text(r));
    const auto now = [&] { return CoopMatchHost::Parse(ReadFile(home / CoopMatchHost::kFile)); };
    // The restart after the match; it joins, so the module writes "joined 1".
    CoopMatchHost::BootRestore(profile, home, coop, options);
    REQUIRE(now());
    CHECK_FALSE(now()->keep_next_start);
    CHECK_FALSE(now()->joined);
    r = *now();
    r.joined = true;
    REQUIRE(CoopMatchHost::WriteRecord(home / CoopMatchHost::kFile, r));
    // The next start tries that game again with the matched set; the host is gone, nothing is written.
    auto log = CoopMatchHost::BootRestore(profile, home, coop, options);
    REQUIRE(log.size() == 1);
    CHECK(log[0].find("stay as matched to Mika") != std::string::npos);
    CHECK(CoopProfileMods::ReadSwitches(profile).empty());
    REQUIRE(now());
    CHECK_FALSE(now()->joined);
    // The start after it: the own set.
    log = CoopMatchHost::BootRestore(profile, home, coop, options);
    REQUIRE_FALSE(log.empty());
    CHECK(log.back().find("the last start joined no game: your own mods back (local/chests on)") != std::string::npos);
    CHECK_FALSE(now());
    REQUIRE(CoopProfileMods::ReadSwitches(profile).size() == 1);
    CHECK(CoopProfileMods::ReadSwitches(profile)[0].on);
}

TEST_CASE("match host: the line that names the mods switched off says why and when they come back") {
    CHECK(CoopMatchHost::OffLine({}, "Mika").empty());
    CHECK(CoopMatchHost::OffLine({"Hard Mode"}, "Mika") ==
          "Off for Mika's game: Hard Mode. It changes the game and Mika does not run it; it comes back when you host or "
          "play alone. Your looks and sound mods stay on.");
    CHECK(CoopMatchHost::OffLine({"A", "B"}, "") ==
          "Off for the host's game: A, B. They change the game and the host does not run them; they come back when you "
          "host or play alone. Your looks and sound mods stay on.");
    CHECK(CoopMatchHost::OffLine({"A", "B", "C", "D", "E", "F"}, "Mika").find("A, B, C, D and 2 more. They") !=
          std::string::npos);
}

TEST_CASE("match host: mods still off while nobody's guest are told once, when the next start puts them back") {
    CoopMatchHost::Record r;
    CoopMatchHost::Remember(r, "Mika", {{"local/chests", "mods/chests", true}});
    const std::string line = "Mods switched off for Mika's game are still off: they come back at the next start.";
    CoopMatchHost::LeftFacts f;
    f.still_off = true;
    f.now_ms = 1000;
    {   // no record; a guest; hosting: at once, and once
        CoopMatchHost::Leftover l;
        f.connected = f.hosting = true;
        CHECK(l.Tick(f).empty());
        f.record = &r;
        f.hosting = false;
        CHECK(l.Tick(f).empty());
        f.hosting = true;
        CHECK(l.Tick(f) == line);
        CHECK(l.Tick(f).empty());
    }
    f.connected = f.hosting = false;
    {   // alone in a file: after a while (a join or a dropped link may be on its way), counted again after the title
        CoopMatchHost::Leftover l;
        CHECK(l.Tick(f).empty());
        f.in_file = true;
        CHECK(l.Tick(f).empty());
        f.now_ms += CoopMatchHost::kAloneMs - 1;
        CHECK(l.Tick(f).empty());
        f.in_file = false;
        CHECK(l.Tick(f).empty());
        f.in_file = true;
        f.now_ms += 1;
        CHECK(l.Tick(f).empty());
        f.now_ms += CoopMatchHost::kAloneMs;
        CHECK(l.Tick(f) == line);
    }
    {   // Auto-rejoin goes back to that game: the next start keeps the match. The player's own hand put them on: nothing.
        CoopMatchHost::Leftover l;
        f.connected = f.hosting = true;
        f.auto_rejoin = true;
        r.joined = true;
        CHECK(l.Tick(f).empty());
        r.joined = false;
        f.still_off = false;
        CHECK(l.Tick(f).empty());
        f.still_off = true;
        CHECK(l.Tick(f) == line);
    }
}

TEST_CASE("match host: a start with no join puts the own switches back through coop-switch.txt, a rejoin keeps the match") {
    const fs::path profile = ModTestDir("coop-match-host");
    const fs::path home = profile / "squadala";
    CoopMatchHost::Record r;
    CoopMatchHost::Remember(r, "Mika", {{"local/chests", "mods/chests", true}, {"local/hud2", "mods/hud2", false}});
    WriteFile(home / CoopMatchHost::kFile, CoopMatchHost::Text(r));
    // No record: nothing said, nothing written.
    CHECK(CoopMatchHost::BootRestore(profile / "other", profile / "other" / "squadala", "", "").empty());
    // The start right after the match keeps it, whatever it joins; only once.
    {
        CoopMatchHost::Record keep = r;
        keep.keep_next_start = true;
        WriteFile(home / CoopMatchHost::kFile, CoopMatchHost::Text(keep));
        const auto said = CoopMatchHost::BootRestore(profile, home, "", "");
        REQUIRE(said.size() == 1);
        CHECK(said[0].find("the start after the match") != std::string::npos);
        const auto now = CoopMatchHost::Parse(ReadFile(home / CoopMatchHost::kFile));
        REQUIRE(now);
        CHECK_FALSE(now->keep_next_start);
        CHECK(SameOwn(now->own, r.own));
        CHECK(CoopProfileMods::ReadSwitches(profile).empty());
    }
    // The start joins the host again: the matched set stays, the record too.
    {
        CoopMatchHost::Record in = r;
        in.joined = true;
        WriteFile(home / CoopMatchHost::kFile, CoopMatchHost::Text(in));
    }
    auto log = CoopMatchHost::BootRestore(profile, home, "rejoin_once = 1\n", "");
    CHECK_FALSE(CoopMatchHost::Parse(ReadFile(home / CoopMatchHost::kFile))->joined);   // (each start says it again)
    REQUIRE(log.size() == 1);
    CHECK(log[0].find("stay as matched to Mika") != std::string::npos);
    CHECK(fs::exists(home / CoopMatchHost::kFile));
    CHECK(CoopProfileMods::ReadSwitches(profile).empty());
    // Alone (or hosting): the own values asked for this start, the record gone.
    log = CoopMatchHost::BootRestore(profile, home, "", "");
    REQUIRE_FALSE(log.empty());
    CHECK(log.back().find("your own mods back") != std::string::npos);
    CHECK_FALSE(fs::exists(home / CoopMatchHost::kFile));
    const auto sw = CoopProfileMods::ReadSwitches(profile);
    REQUIRE(sw.size() == 2);
    CHECK(sw[0].id == "local/chests");
    CHECK(sw[0].on);
    CHECK(sw[1].id == "local/hud2");
    CHECK_FALSE(sw[1].on);
    // A file that is no record is removed and said.
    WriteFile(home / CoopMatchHost::kFile, "junk");
    log = CoopMatchHost::BootRestore(profile, home, "", "");
    REQUIRE(log.size() == 1);
    CHECK_FALSE(fs::exists(home / CoopMatchHost::kFile));
}

TEST_CASE("match host: the guest is told once, counts 5 s at the title, then acts once") {
    CoopMatchHost::Matcher m;
    CoopMatchHost::Facts f;
    const proto::MatchPlan plan = Plan({"extra"}, {"chests"});
    // Solo, hosting, or lists not in: nothing.
    CHECK(m.Tick(f, plan).lines.empty());
    f.guest = true;
    CHECK(m.Tick(f, plan).lines.empty());
    f.lists_known = true;
    f.host = "Mika";
    f.off_names = {"Extra Hearts"};
    // In a played file: one line, it waits for the title.
    f.now_ms = 1000;
    auto out = m.Tick(f, plan);
    REQUIRE(out.lines.size() == 1);
    CHECK(out.lines[0].find("at the title") != std::string::npos);
    CHECK_FALSE(out.act);
    CHECK(m.Tick(f, plan).lines.empty());   // (once)
    // At the title: the notice, then the act after kNoticeMs, once.
    f.at_title = true;
    f.now_ms = 2000;
    out = m.Tick(f, plan);
    REQUIRE(out.lines.size() == 2);
    CHECK(out.lines[0] == CoopMatchHost::OffLine({"Extra Hearts"}, "Mika"));
    CHECK(out.lines[1] == "Matching the host's mods (1 mod off, 1 mod on): Squadala restarts in 5 s and joins again.");
    f.now_ms = 2000 + CoopMatchHost::kNoticeMs - 1;
    CHECK_FALSE(m.Tick(f, plan).act);
    f.now_ms = 2000 + CoopMatchHost::kNoticeMs;
    CHECK(m.Tick(f, plan).act);
    f.now_ms += 10000;
    CHECK_FALSE(m.Tick(f, plan).act);   // (never twice for one plan)
    // Closed by a public game's server for its mods: the same match, and the player joins again by hand.
    {
        CoopMatchHost::Matcher r;
        CoopMatchHost::Facts rf = f;
        rf.refused = true;
        rf.builds = true;
        const auto said = r.Tick(rf, plan);
        REQUIRE_FALSE(said.lines.empty());
        CHECK(said.lines.back() == "Matching the host's mods (1 mod off, 1 mod on): Squadala restarts in 5 s. Then join again. "
                                   "The game may be built again first (5 to 25 minutes).");
    }
    // The host changed its mods: a new plan is told again.
    out = m.Tick(f, Plan({"extra", "more"}, {}));
    REQUIRE_FALSE(out.lines.empty());
    CHECK(out.lines.back().find("2 mods off") != std::string::npos);
}

TEST_CASE("match host: leaving the title stops the count, the option off and a plan with no switch never act") {
    CoopMatchHost::Matcher m;
    CoopMatchHost::Facts f;
    f.guest = f.lists_known = f.at_title = true;
    f.now_ms = 100;
    f.off_names = {"Extra Hearts"};
    const proto::MatchPlan plan = Plan({"extra"}, {});
    CHECK(m.Tick(f, plan).lines.size() == 2);
    f.at_title = false;   // a file loaded during the notice
    f.now_ms = 100 + CoopMatchHost::kNoticeMs;
    CHECK_FALSE(m.Tick(f, plan).act);
    f.at_title = true;    // back at the title: a fresh 5 s
    f.now_ms += 1;
    {
        const auto again = m.Tick(f, plan);
        CHECK_FALSE(again.act);
        CHECK(again.lines.size() == 1);   // (the count again; which mods and why was said)
    }
    f.now_ms += CoopMatchHost::kNoticeMs;
    CHECK(m.Tick(f, plan).act);

    CoopMatchHost::Matcher off;
    f.option_on = false;
    f.now_ms = 1;
    CHECK(off.Tick(f, plan).lines.empty());   // (nothing is switched off, so nothing says so)
    f.now_ms = 1 + 2 * CoopMatchHost::kNoticeMs;
    CHECK_FALSE(off.Tick(f, plan).act);

    // Only what cannot be switched: told (where to get it), never a restart.
    CoopMatchHost::Matcher told;
    f.option_on = true;
    proto::MatchPlan missing;
    missing.missing.push_back(proto::ModEntry{"chests", "1.2", {}});
    auto out = told.Tick(f, missing);
    REQUIRE(out.lines.size() == 1);
    CHECK(out.lines[0] == "chests 1.2: you don't have it. Ask the host for its mod folder.");
    f.now_ms += 2 * CoopMatchHost::kNoticeMs;
    CHECK_FALSE(told.Tick(f, missing).act);
}

TEST_CASE("match host: the host's save waits for the match, and every reason for none is said once") {
    CoopMatchHost::Matcher m;
    CoopMatchHost::Facts f;
    const proto::MatchPlan plan = Plan({"world-test"}, {});
    f.now_ms = 100;
    auto out = m.Tick(f, plan);   // (solo or hosting: nothing at all)
    CHECK(out.why_not.empty());
    CHECK_FALSE(out.holds_load);
    f.guest = f.at_title = true;
    CHECK(m.Tick(f, plan).why_not == "the host's mod list, or this game's own, is not known yet");
    CHECK(m.Tick(f, plan).why_not.empty());   // (once)
    f.lists_known = true;
    CHECK(m.Tick(f, Plan({}, {})).why_not == "nothing to switch (the Mods tab lists 0 differences)");
    // The save comes about when the 5 s end: it must not load before the restart.
    out = m.Tick(f, plan);
    CHECK(out.holds_load);
    CHECK(out.why_not.empty());
    f.now_ms += CoopMatchHost::kNoticeMs - 1;
    CHECK(m.Tick(f, plan).holds_load);
    f.now_ms += 1;
    out = m.Tick(f, plan);
    CHECK(out.act);
    CHECK(out.holds_load);
    // Acted on: the module holds it until the restart; one that could not be made lets the save load.
    f.now_ms += 250;
    out = m.Tick(f, plan);
    CHECK_FALSE(out.holds_load);
    CHECK(out.why_not == "these switches were asked for already in this session");
    CHECK(m.Tick(f, plan).why_not.empty());
    CoopMatchHost::Matcher off;
    f.option_on = false;
    out = off.Tick(f, plan);
    CHECK_FALSE(out.holds_load);
    CHECK(out.why_not == "match_host_mods is off");
    CoopMatchHost::Matcher playing;
    f.option_on = true;
    f.at_title = false;
    CHECK(playing.Tick(f, plan).why_not == "not at the title");
}

TEST_CASE("match host: switches that did not take are not asked for again by a restart without end") {
    const fs::path profile = ModTestDir("coop-match-host-again");
    const fs::path home = profile / "squadala";
    const proto::MatchPlan plan = Plan({"world-test"}, {"chests"});
    CoopMatchHost::Record r;
    CoopMatchHost::Remember(r, "Mika", {{"local/world-test", "mods/world-test", true}});
    r.keep_next_start = true;
    r.asked = CoopMatchHost::SwitchKey(plan);
    REQUIRE(CoopMatchHost::WriteRecord(home / CoopMatchHost::kFile, r));
    const auto start = [&] {
        CoopMatchHost::BootRestore(profile, home, "rejoin_once = 1\n", "");
        return CoopMatchHost::Parse(ReadFile(home / CoopMatchHost::kFile));
    };
    // The start right after the match still knows them: the same plan again is told, holds nothing and never acts.
    auto now = start();
    REQUIRE(now);
    CHECK(now->asked == "-world-test;+chests;");
    CoopMatchHost::Matcher m;
    CoopMatchHost::Facts f;
    f.guest = f.lists_known = f.at_title = true;
    f.now_ms = 100;
    f.asked_before = now->asked == CoopMatchHost::SwitchKey(plan);
    auto out = m.Tick(f, plan);
    REQUIRE(out.lines.size() == 1);
    CHECK(out.lines[0] == "Your mods could not be matched to the host's: switch them in Squadala's Mods tab.");
    CHECK(out.why_not == "the last match asked for these switches and they did not take");
    CHECK_FALSE(out.holds_load);
    f.now_ms += 2 * CoopMatchHost::kNoticeMs;
    out = m.Tick(f, plan);
    CHECK_FALSE(out.act);
    CHECK(out.lines.empty());
    // A later start may try once more.
    now = start();
    REQUIRE(now);
    CHECK(now->asked.empty());
    CHECK(SameOwn(now->own, r.own));
}

TEST_CASE("match host: the record is written whole over the old one, with no temp file left") {
    const fs::path home = ModTestDir("coop-match-host-write") / "squadala";
    const fs::path file = home / CoopMatchHost::kFile;
    CoopMatchHost::Record r;
    CoopMatchHost::Remember(r, "Mika", {{"local/chests", "mods/chests", true}});
    r.keep_next_start = true;
    WriteFile(file, "coop-match-host 1\nhost Old\n");
    REQUIRE(CoopMatchHost::WriteRecord(file, r));
    const auto now = CoopMatchHost::Parse(ReadFile(file));
    REQUIRE(now);
    CHECK(now->host == "Mika");
    CHECK(now->keep_next_start);
    CHECK(SameOwn(now->own, r.own));
    fs::path tmp = file;
    tmp += ".tmp";
    CHECK_FALSE(fs::exists(tmp));
}
