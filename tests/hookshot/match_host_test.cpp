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
    CHECK(CoopMatchHost::JoinPending("rejoin_once = 1\n", ""));
    CHECK_FALSE(CoopMatchHost::JoinPending("rejoin_once = 0\nlast_invite = ABC\n", ""));
    CHECK(CoopMatchHost::JoinPending("last_invite = ABC\n", "auto_rejoin = on\n"));
    CHECK_FALSE(CoopMatchHost::JoinPending("last_invite =\n", "auto_rejoin = on\n"));
    CHECK_FALSE(CoopMatchHost::JoinPending("", ""));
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
    auto log = CoopMatchHost::BootRestore(profile, home, "rejoin_once = 1\n", "");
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
    REQUIRE(out.lines.size() == 1);
    CHECK(out.lines[0] == "Matching the host's mods (1 mod off, 1 mod on): Squadala restarts in 5 s and joins again.");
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
        const auto said = r.Tick(rf, plan);
        REQUIRE_FALSE(said.lines.empty());
        CHECK(said.lines.back() == "Matching the host's mods (1 mod off, 1 mod on): Squadala restarts in 5 s. Then join again.");
    }
    // The host changed its mods: a new plan is told again.
    out = m.Tick(f, Plan({"extra", "more"}, {}));
    REQUIRE_FALSE(out.lines.empty());
    CHECK(out.lines[0].find("2 mods off") != std::string::npos);
}

TEST_CASE("match host: leaving the title stops the count, the option off and a plan with no switch never act") {
    CoopMatchHost::Matcher m;
    CoopMatchHost::Facts f;
    f.guest = f.lists_known = f.at_title = true;
    f.now_ms = 100;
    const proto::MatchPlan plan = Plan({"extra"}, {});
    CHECK_FALSE(m.Tick(f, plan).lines.empty());
    f.at_title = false;   // a file loaded during the notice
    f.now_ms = 100 + CoopMatchHost::kNoticeMs;
    CHECK_FALSE(m.Tick(f, plan).act);
    f.at_title = true;    // back at the title: a fresh 5 s
    f.now_ms += 1;
    CHECK_FALSE(m.Tick(f, plan).act);
    f.now_ms += CoopMatchHost::kNoticeMs;
    CHECK(m.Tick(f, plan).act);

    CoopMatchHost::Matcher off;
    f.option_on = false;
    f.now_ms = 1;
    off.Tick(f, plan);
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
