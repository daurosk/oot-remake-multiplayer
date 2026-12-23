// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains: /side, /round and the lines SIDE_STATE and ROUND_STATE give (lichii/hook/coop_hv_side.h).

#include <doctest/doctest.h>

#include "coop_form_anchor.h"
#include "coop_hv_side.h"
#include "coop_pvp.h"
#include "coop_pvp_native.h"

namespace proto = coop::protocol;
using CoopHvSide::Book;
using CoopHvSide::Command;
using CoopHvSide::Parse;

TEST_CASE("hv side: /side and /round parse, other words go as chat") {
    CHECK(Parse("/side")->kind == Command::Kind::side_show);
    CHECK(*Parse("  /SIDE Villain ") == Command{Command::Kind::side, 1});
    CHECK(*Parse("/side hero") == Command{Command::Kind::side, 0});
    CHECK(*Parse("/side switch") == Command{Command::Kind::side, proto::kHvSideOther});
    CHECK(Parse("/side blue")->kind == Command::Kind::side_bad);
    CHECK(*Parse("/side Mido The Great villain") == Command{Command::Kind::side_set, 1, "mido the great"});
    CHECK(*Parse("/side #3 hero") == Command{Command::Kind::side_set, 0, "#3"});
    CHECK(Parse("/side mido blue")->kind == Command::Kind::side_bad);
    CHECK(Parse("/round")->kind == Command::Kind::round_show);
    CHECK(Parse("/round start")->kind == Command::Kind::round_start);
    CHECK(Parse("/round stop")->kind == Command::Kind::round_stop);
    CHECK(Parse("/round now")->kind == Command::Kind::round_bad);
    CHECK_FALSE(Parse("/sidekick").has_value());
    CHECK_FALSE(Parse("/rounds").has_value());
    CHECK_FALSE(Parse("side villain").has_value());
    CHECK(CoopHvSide::Clock(185) == "3:05");
}

TEST_CASE("hv side: Villains see Hero name tags unless the host turns it off") {
    proto::HvSettings s;
    s.on = true;
    CHECK(CoopHvSide::TagShown(s, proto::HvSide::villain, proto::HvSide::hero));
    s.see_heroes = false;
    CHECK_FALSE(CoopHvSide::TagShown(s, proto::HvSide::villain, proto::HvSide::hero));
    CHECK(CoopHvSide::TagShown(s, proto::HvSide::hero, proto::HvSide::hero));
    CHECK(CoopHvSide::TagShown(s, proto::HvSide::villain, proto::HvSide::villain));
    s.on = false;
    CHECK(CoopHvSide::TagShown(s, proto::HvSide::villain, proto::HvSide::hero));
}

TEST_CASE("hv side: when a Villain in an enemy is named to Heroes") {
    proto::HvSettings s;
    s.on = true;
    CHECK(s.show_names == proto::HvNames::after_hit);
    const auto hero = proto::HvSide::hero;
    const auto villain = proto::HvSide::villain;
    CHECK_FALSE(CoopHvSide::TagShown(s, hero, villain, true, false));
    CHECK(CoopHvSide::TagShown(s, hero, villain, true, false, true));  // a hit has landed
    CHECK(CoopHvSide::MapShown(s, hero, villain, true, false, true));
    s.show_names = proto::HvNames::always;
    CHECK(CoopHvSide::TagShown(s, hero, villain, true, false));
    s.show_names = proto::HvNames::never;
    CHECK_FALSE(CoopHvSide::TagShown(s, hero, villain, true, false, true));
    CHECK_FALSE(CoopHvSide::TagShown(s, hero, villain, true, false));
    CHECK_FALSE(CoopHvSide::MapShown(s, hero, villain, true, false));
    CHECK(CoopHvSide::TagShown(s, hero, villain, true, true));    // the Lens
    CHECK(CoopHvSide::TagShown(s, hero, villain, false, false));  // a spirit
    CHECK(CoopHvSide::TagShown(s, villain, villain, true, false));
    Book book;
    proto::PossessState p;
    p.player_number = 2;
    p.status = proto::PossessStatus::possessed;
    book.OnPossess(p);
    CHECK(book.Possessing(2));
    CHECK_FALSE(book.Revealed(2));
    p.revealed = true;
    book.OnPossess(p);
    CHECK(book.Revealed(2));
    p.revealed = false;
    p.status = proto::PossessStatus::refused;
    book.OnPossess(p);
    CHECK(book.Possessing(2));
    p.status = proto::PossessStatus::died;
    book.OnPossess(p);
    CHECK_FALSE(book.Possessing(2));
}

TEST_CASE("hv side: sides as the server tells them, and their lines") {
    Book b;
    b.Reset();
    const auto name = [](std::uint8_t n) { return "P" + std::to_string(n); };
    using E = proto::SideEntry;
    // At join: only our own side, when it is not a Hero
    auto lines = b.OnSides({{E{1, proto::HvSide::villain}, E{2, proto::HvSide::hero}}}, 2, name);
    CHECK(lines.empty());
    CHECK(b.SideOf(1) == proto::HvSide::villain);
    // We pick Villain: ours, said our way; a full side keeps us a Hero
    lines = b.OnSides({{E{1, proto::HvSide::villain}, E{2, proto::HvSide::villain}}}, 2, name);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].find("You are a Villain") == 0);
    CHECK(lines[1].find("Left stick press") == 0);
    CHECK(b.SideOf(2) == proto::HvSide::villain);
    lines = b.OnSides({{E{1, proto::HvSide::hero}, E{2, proto::HvSide::villain}}}, 2, name);
    CHECK(lines == std::vector<std::string>{"P1 is a Hero now."});
    lines = b.OnSides({{E{1, proto::HvSide::hero}, E{2, proto::HvSide::hero, proto::SideReason::lowered}}}, 2, name);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("lowered") != std::string::npos);
    lines = b.OnSides({{E{1, proto::HvSide::hero}, E{2, proto::HvSide::hero, proto::SideReason::villains_full}}}, 2,
                      name);
    CHECK(lines == std::vector<std::string>{"Every Villain place is taken: you stay a Hero."});
    lines = b.OnSides({{E{1, proto::HvSide::hero}, E{2, proto::HvSide::hero, proto::SideReason::round_running}}}, 2,
                      name);
    CHECK(lines == std::vector<std::string>{"You change sides when the round ends."});
    CHECK(b.SideLine(2, true).find("you are a Hero") != std::string::npos);
    CHECK(b.SideLine(2, false).find("off") != std::string::npos);
}

TEST_CASE("hv side: a Villain picked before the Start is a Hero in the game until it") {
    Book b;
    b.Reset();
    const auto name = [](std::uint8_t n) { return "P" + std::to_string(n); };
    using E = proto::SideEntry;
    b.OnSides({{E{1, proto::HvSide::hero}, E{2, proto::HvSide::hero}}}, 2, name, true);
    const auto lines = b.OnSides({{E{1, proto::HvSide::hero}, E{2, proto::HvSide::villain}}}, 2, name, true);
    REQUIRE_FALSE(lines.empty());
    CHECK(lines[0].find("You are a Villain once the host starts") == 0);
    CHECK(b.SideOf(2) == proto::HvSide::villain);  // the pick, for the setup page
    CHECK(b.SideInForce(2, false) == proto::HvSide::hero);  // staged: revived and counted as in plain co-op
    CHECK(b.Heroes(2, false) == 2);
    CHECK(b.SideInForce(2, true) == proto::HvSide::villain);  // started
    CHECK(b.Heroes(2, true) == 1);
}

TEST_CASE("hv side: Infection's lines, for the one taken out and the others") {
    CoopHvSide::Book b;
    using E = proto::SideEntry;
    const auto name = [](std::uint8_t) { return std::string("Ann"); };
    const E hero{1, proto::HvSide::hero}, other{2, proto::HvSide::hero};
    b.OnSides({{hero, other}}, 1, name);
    auto lines = b.OnSides({{hero, E{2, proto::HvSide::villain, proto::SideReason::infected}}}, 1, name);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "Ann was taken out and joins the Villains.");
    lines = b.OnSides({{E{1, proto::HvSide::villain, proto::SideReason::infected},
                        E{2, proto::HvSide::villain, proto::SideReason::infected}}}, 1, name);
    REQUIRE_FALSE(lines.empty());
    CHECK(lines[0].find("You were taken out") == 0);
}

TEST_CASE("hv side: a round starts, nears its end, is won, and a stop") {
    Book b;
    b.Reset();
    const auto name = [](std::uint8_t n) { return "P" + std::to_string(n); };
    b.OnSides({{proto::SideEntry{1, proto::HvSide::villain}}}, 1, name);
    proto::RoundState r;
    r.phase = proto::RoundPhase::running;
    r.seconds_left = 600;
    auto lines = b.OnRound(r, 1);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "The round starts: the Heroes win if one is up at the end, 10:00.");
    r.seconds_left = 70;
    CHECK(b.OnRound(r, 1).empty());
    r.seconds_left = 60;
    CHECK(b.OnRound(r, 1) == std::vector<std::string>{"One minute left in the round."});
    CHECK(b.RoundLine(true) == "round: 1:00 left. The host ends it with /round stop");
    r.phase = proto::RoundPhase::ended;
    r.winner = proto::RoundWinner::villains;
    CHECK(b.OnRound(r, 1) == std::vector<std::string>{"The round is over: the Villains win. Your side won."});
    r.phase = proto::RoundPhase::running;
    r.winner = proto::RoundWinner::none;
    b.OnRound(r, 1);
    r.phase = proto::RoundPhase::none;
    CHECK(b.OnRound(r, 1) == std::vector<std::string>{"The host stopped the round."});
    CHECK(b.RoundLine(false).find("Open world") != std::string::npos);
    r.phase = proto::RoundPhase::ended;  // a host's stop as the server tells it
    b.OnRound(r, 1);
    CHECK(b.RoundLine(true).find("over, no winner") != std::string::npos);
}

TEST_CASE("heroes villains: Open world tells the win and the loss once, a joiner nothing") {
    CoopHvSide::Book b;
    proto::RoundState r;   // (what a joiner gets, before or after the win)
    CHECK(b.OnRound(r, 1, false).empty());
    r.phase = proto::RoundPhase::ended;
    r.winner = proto::RoundWinner::heroes;
    CHECK(b.OnRound(r, 1, false) == std::vector<std::string>{"The Heroes beat the game!"});
    CHECK(b.OnRound({}, 1, false).empty());
    r.winner = proto::RoundWinner::villains;
    CHECK(b.OnRound(r, 2, false) == std::vector<std::string>{"The Villains stopped the Heroes!"});
    CHECK(b.OnRound({}, 2, false).empty());
    // Both are the lines "Banners and fanfares" keeps off the banner; a round's own end is not.
    CHECK(CoopHvSide::MatchLine("The Heroes beat the game!"));
    CHECK(CoopHvSide::MatchLine("The Villains stopped the Heroes!"));
    CHECK_FALSE(CoopHvSide::MatchLine("The host stopped the round."));
}

TEST_CASE("heroes villains: the difficulty line counts the Heroes") {
    CoopHvSide::Book book;
    CHECK(book.Heroes(3) == 3);
    coop::protocol::SideState s{};
    s.players = {{1, coop::protocol::HvSide::hero, {}}, {2, coop::protocol::HvSide::villain, {}}};
    book.OnSides(s, 1, [](std::uint8_t) { return std::string("x"); });
    CHECK(book.Heroes(3) == 2);
    CHECK(book.Heroes(1) == 1);
}

TEST_CASE("hv side: Row 4 2026-12-09: the mode is PvP between the sides, without PVP_MODE") {
    using proto::HvSide;
    proto::HvSettings s;
    CHECK_FALSE(CoopHvSide::PvpWith(s, HvSide::hero, HvSide::villain));  // mode off: PVP_MODE alone decides
    s.on = true;
    CHECK(CoopHvSide::PvpWith(s, HvSide::hero, HvSide::villain));  // a Villain's Foe copy on a Hero's game
    CHECK(CoopHvSide::PvpWith(s, HvSide::villain, HvSide::hero));
    CHECK_FALSE(CoopHvSide::PvpWith(s, HvSide::villain, HvSide::villain));
    CHECK_FALSE(CoopHvSide::PvpWith(s, HvSide::hero, HvSide::hero));
    s.friendly_fire = true;
    CHECK(CoopHvSide::PvpWith(s, HvSide::hero, HvSide::hero));
    CHECK_FALSE(CoopHvSide::PvpWith(s, HvSide::villain, HvSide::villain));
}

TEST_CASE("hv side: Row 4 R4 2026-12-09: with /pvp off a Hero's strike on a Villain's form copy still counts") {
    using proto::HvSide;
    proto::HvSettings s;
    s.on = true;
    // PvP off, H&V on: Hero and Villain fight both ways; the same side does not.
    CHECK(CoopHvSide::PvpFor(false, s, HvSide::hero, HvSide::villain));
    CHECK(CoopHvSide::PvpFor(false, s, HvSide::villain, HvSide::hero));
    CHECK_FALSE(CoopHvSide::PvpFor(false, s, HvSide::villain, HvSide::villain));
    // The sword gate and the strike take this value, not the session's PvP alone.
    CoopPvpNative::GateInput in;
    in.pvp_on = CoopHvSide::PvpFor(false, s, HvSide::hero, HvSide::villain);
    in.wanted = true;
    CHECK(CoopPvpNative::GateOpen(in));
    // Mode off: the session's PvP alone.
    s.on = false;
    CHECK_FALSE(CoopHvSide::PvpFor(false, s, HvSide::hero, HvSide::villain));
    CHECK(CoopHvSide::PvpFor(true, s, HvSide::hero, HvSide::villain));
}

TEST_CASE("Row 4: a form with no lock-on aims at the other side only, any player with the mode off") {
    using proto::HvSide;
    proto::HvSettings s{};
    s.on = true;
    s.friendly_fire = true;   // (friendly fire lets Heroes hurt Heroes; the aim still takes the other side only)
    CHECK(CoopHvSide::AimAt(false, s, HvSide::villain, HvSide::hero));
    CHECK(CoopHvSide::AimAt(false, s, HvSide::hero, HvSide::villain));
    CHECK_FALSE(CoopHvSide::AimAt(false, s, HvSide::villain, HvSide::villain));
    CHECK_FALSE(CoopHvSide::AimAt(false, s, HvSide::hero, HvSide::hero));
    CHECK(CoopHvSide::AimAt(true, s, HvSide::villain, HvSide::hero));  // (PvP on changes nothing in the mode)
    CHECK_FALSE(CoopHvSide::AimAt(true, s, HvSide::hero, HvSide::hero));
    s.on = false;
    // Mode off: a form aims at another player only with PvP on; plain co-op never at a teammate (PR 389 review).
    CHECK(CoopHvSide::AimAt(true, s, HvSide::hero, HvSide::hero));
    CHECK_FALSE(CoopHvSide::AimAt(false, s, HvSide::hero, HvSide::hero));
}


// fix-hv-issue-400-0152 (issue 400 item 3): a Villain's ZL hold from a form is offered the Hero (their _Pvp copy) with
// Heroes vs Villains on and the session's PvP OFF; before, the offer list needed PvP on.
TEST_CASE("hv side: issue 400, the form's ZL hold is offered a Hero copy with PvP off") {
    using proto::HvSide;
    proto::HvSettings s{};
    s.on = true;
    const auto wants_of = [&](bool pvp_on, HvSide mine, std::array<HvSide, 4> sides, std::array<bool, 4> up) {
        std::uint32_t wants = 0;
        for (std::uint8_t n = 1; n <= 3; ++n) {
            const CoopPvpNative::CopyMode m{CoopHvSide::PvpFor(pvp_on, s, mine, sides[n]), true, true, true, up[n]};
            if (CoopPvpNative::WantedCopy(m) == CoopPvpNative::CopyActor::pvp) wants |= 1u << n;
        }
        return wants;
    };
    // P1 Villain (us), P2 Hero, P3 Villain; PvP off.
    const std::array<HvSide, 4> sides{HvSide::hero, HvSide::villain, HvSide::hero, HvSide::villain};
    std::uint32_t w = wants_of(false, HvSide::villain, sides, {true, true, true, true});
    CHECK(CoopHvSide::FormLockOffered(w, 2, 1, true));         // the Hero copy is offered
    CHECK_FALSE(CoopHvSide::FormLockOffered(w, 3, 1, true));   // a fellow Villain is not
    CHECK_FALSE(CoopHvSide::FormLockOffered(w, 1, 1, true));   // never ourselves
    CHECK_FALSE(CoopHvSide::FormLockOffered(w, 2, 1, false));  // not in our scene
    // A downed Hero (not up): their copy is the plain one, never offered.
    w = wants_of(false, HvSide::villain, sides, {true, true, false, true});
    CHECK_FALSE(CoopHvSide::FormLockOffered(w, 2, 1, true));
    // Plain co-op, PvP off (mode off): nobody; PvP on: every other up player.
    s.on = false;
    w = wants_of(false, HvSide::hero, sides, {true, true, true, true});
    CHECK_FALSE(CoopHvSide::FormLockOffered(w, 2, 1, true));
    w = wants_of(true, HvSide::hero, sides, {true, true, true, true});
    CHECK(CoopHvSide::FormLockOffered(w, 2, 1, true));
    CHECK(CoopHvSide::FormLockOffered(w, 3, 1, true));
}

// The offer list is for a Hero closer than the hold's reach (a Moblin's is capped at 2.5 m): Link then stands half-way.
// At the issue's 3.5 m Link stands short of the Hero, and the list has no part in it.
TEST_CASE("hv side: issue 400, the offered Hero counts inside a Moblin hold's reach, not at 3.5 m") {
    const auto reach = CoopFormAnchor::LockR(3.8f);  // (Enemy_Moblin's camera_radius_m)
    CHECK(reach.r == doctest::Approx(2.5f));
    const std::array<float, 3> at{0.0f, 100.0f, 0.0f};
    const std::array<float, 9> rows{1, 0, 0, 0, 1, 0, 0, 0, 1};  // (facing +z)
    const auto close = CoopFormAnchor::NearPlayerAhead(at, rows, reach.r, {{2, {0.0f, 100.0f, 2.0f}, {}}});
    REQUIRE(close);
    CHECK(close->number == 2);
    CHECK_FALSE(CoopFormAnchor::NearPlayerAhead(at, rows, reach.r, {{2, {0.0f, 100.0f, 3.5f}, {}}}));
}

// fix-hv-issue-400-0152 (related case): the moves' aim and the charge pass over a downed Hero.
TEST_CASE("hv side: issue 400, a form's aim skips a player who is not up") {
    using proto::HvSide;
    proto::HvSettings s{};
    s.on = true;
    CHECK(CoopHvSide::AimAtBody(false, s, HvSide::villain, HvSide::hero, true));
    CHECK_FALSE(CoopHvSide::AimAtBody(false, s, HvSide::villain, HvSide::hero, false));
    CHECK_FALSE(CoopHvSide::AimAtBody(false, s, HvSide::villain, HvSide::villain, true));
    s.on = false;
    CHECK(CoopHvSide::AimAtBody(true, s, HvSide::hero, HvSide::hero, true));
    CHECK_FALSE(CoopHvSide::AimAtBody(true, s, HvSide::hero, HvSide::hero, false));
    CHECK_FALSE(CoopHvSide::AimAtBody(false, s, HvSide::hero, HvSide::hero, true));
}

// fix-hv-pvp-off-rest-0153: the games feed the rules CoopPvp::On, true all the time the mode is on (HitsOn).
TEST_CASE("hv pvp off rest: with the mode on only the sides decide, whatever the PvP switch says") {
    using proto::HvSide;
    proto::HvSettings s{};
    for (const bool pvp_switch : {false, true}) {
        CAPTURE(pvp_switch);
        s = proto::HvSettings{};
        s.on = true;
        const bool on = CoopPvp::HitsOn(pvp_switch, s.on);
        const auto sword_open = [&](HvSide mine, HvSide other) {  // their copy's sword may hit our Link
            CoopPvpNative::GateInput in;
            in.pvp_on = CoopHvSide::PvpFor(on, s, mine, other);
            in.wanted = true;
            return CoopPvpNative::GateOpen(in);
        };
        CHECK(sword_open(HvSide::hero, HvSide::villain));
        CHECK(sword_open(HvSide::villain, HvSide::hero));
        CHECK_FALSE(sword_open(HvSide::hero, HvSide::hero));
        CHECK_FALSE(sword_open(HvSide::villain, HvSide::villain));
        // A threat beside us (down but not out): the other side, up; never our own side, friendly fire or not.
        s.friendly_fire = true;
        CHECK(sword_open(HvSide::hero, HvSide::hero));
        CHECK_FALSE(sword_open(HvSide::villain, HvSide::villain));
        CHECK(CoopHvSide::AimAtBody(on, s, HvSide::hero, HvSide::villain, true));
        CHECK_FALSE(CoopHvSide::AimAtBody(on, s, HvSide::hero, HvSide::villain, false));
        CHECK_FALSE(CoopHvSide::AimAtBody(on, s, HvSide::hero, HvSide::hero, true));
        // No mode: the switch alone, as before.
        s = proto::HvSettings{};
        const bool off_mode = CoopPvp::HitsOn(pvp_switch, s.on);
        CHECK(CoopHvSide::PvpFor(off_mode, s, HvSide::hero, HvSide::hero) == pvp_switch);
        CHECK(CoopHvSide::AimAtBody(off_mode, s, HvSide::hero, HvSide::hero, true) == pvp_switch);
    }
}
