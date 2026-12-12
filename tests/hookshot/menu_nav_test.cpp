// SPDX-License-Identifier: GPL-3.0-or-later
// One cursor model for co-op's own lists (hookshot/src/coop_menu_nav.h, menu-polish-01113).
#include <doctest/doctest.h>

#include <cstdint>
#include <string>

#include "coop_menu_nav.h"

using namespace CoopMenuNav;

namespace {
constexpr std::uint64_t kA = 1, kUp = 2, kDown = 4, kDirs = kUp | kDown;
}  // namespace

TEST_CASE("menu nav: a press moves once, a held direction repeats after the delay") {
    Repeat r;
    std::uint64_t rep = 0;
    CHECK(r.Presses(kDown, 1000, kDirs, &rep) == kDown);   // (the press: at once)
    CHECK(rep == 0);                                       // (a fresh press, not a repeat)
    CHECK(r.Presses(kDown, 1100, kDirs) == 0);
    CHECK(r.Presses(kDown, 1399, kDirs) == 0);             // (not yet: the delay)
    CHECK(r.Presses(kDown, 1400, kDirs, &rep) == kDown);   // (the first repeat)
    CHECK(rep == kDown);
    CHECK(r.Presses(kDown, 1450, kDirs) == 0);
    CHECK(r.Presses(kDown, 1490, kDirs) == kDown);         // (then every 90 ms)
    CHECK(r.Presses(kDown, 1580, kDirs) == kDown);
    CHECK(r.Presses(0, 1600, kDirs) == 0);                 // (let go: nothing)
    CHECK(r.Presses(0, 2600, kDirs) == 0);
}

TEST_CASE("menu nav: buttons outside the repeat bits are presses only") {
    Repeat r;
    CHECK(r.Presses(kA, 0, kDirs) == kA);
    CHECK(r.Presses(kA, 1000, kDirs) == 0);   // (A held never repeats)
    CHECK(r.Presses(0, 1100, kDirs) == 0);
    CHECK(r.Presses(kA, 1200, kDirs) == kA);
}

TEST_CASE("menu nav: another direction starts its own delay, letting one of two go stops the repeat") {
    Repeat r;
    CHECK(r.Presses(kDown, 0, kDirs) == kDown);
    CHECK(r.Presses(kDown, 400, kDirs) == kDown);
    CHECK(r.Presses(kDown | kUp, 450, kDirs) == kUp);   // (Up pressed too: a press of its own)
    CHECK(r.Presses(kDown | kUp, 500, kDirs) == 0);     // (and its own delay)
    CHECK(r.Presses(kDown, 900, kDirs) == 0);           // (Up let go: Down waits for a press again)
    CHECK(r.Presses(kDown, 2000, kDirs) == 0);
    CHECK(r.Presses(0, 2100, kDirs) == 0);
    CHECK(r.Presses(kDown, 2200, kDirs) == kDown);
}

TEST_CASE("menu nav: Forget takes what is held as already pressed") {
    Repeat r;
    r.Presses(kDown, 0, kDirs);
    r.Forget(kDown | kA);   // (the pad given to another list with Down and A still held)
    CHECK(r.Presses(kDown | kA, 10, kDirs) == 0);
    CHECK(r.Presses(kDown | kA, 5000, kDirs) == 0);   // (no repeat of the old hold either)
    CHECK(r.Presses(kA, 5100, kDirs) == 0);
    CHECK(r.Presses(kA | kDown, 5200, kDirs) == kDown);
    CHECK(r.Presses(kA | kDown, 5600, kDirs) == kDown);   // (a new press repeats again)
}

TEST_CASE("menu nav: Step skips lines that cannot be picked and stops at the ends") {
    // lines 0 heading, 1, 2 note, 3, 4 heading
    const auto pick = [](int i) { return i == 1 || i == 3; };
    CHECK(Step(1, 1, 5, false, pick) == 3);    // (over the note)
    CHECK(Step(3, 1, 5, false, pick) == 3);    // (only a heading below: stays)
    CHECK(Step(1, -1, 5, false, pick) == 1);   // (only a heading above: stays)
    CHECK(Step(3, 1, 5, true, pick) == 1);     // (a fresh press on a list that goes round)
    CHECK(Step(1, -1, 5, true, pick) == 3);
    CHECK(Step(1, 1, 0, false, pick) == 1);    // (no lines)
    CHECK(Step(1, 0, 5, false, pick) == 1);
    CHECK(CanStep(1, 1, 5, pick));
    CHECK_FALSE(CanStep(3, 1, 5, pick));       // (a held Down at the last line: no repeat sent, no going round)
    const auto only = [](int i) { return i == 2; };
    CHECK(Step(2, 1, 5, true, only) == 2);     // (the one pickable line: round to itself, stays)
}

TEST_CASE("menu nav: a mask of lines, as the - page keeps them") {
    const std::uint32_t mask = 0b10110;   // lines 1, 2, 4
    CHECK(StepMask(mask, 1, 1) == 2);
    CHECK(StepMask(mask, 2, 1) == 4);
    CHECK(StepMask(mask, 4, 1) == 4);
    CHECK(StepMask(mask, 4, 1, true) == 1);
    CHECK(StepMask(mask, 1, -1) == 1);
    CHECK(StepMask(0, 0, 1) == 0);
}

TEST_CASE("menu nav: letter rows go round on a fresh Up/Down, stop when held, the letter goes round in its row (G4)") {
    const KeyRows k = MakeKeyRows("abcdefghijklmnopqrstuvwxyz0123456789-_");
    REQUIRE(k.rows.size() == 4u);                // (QWERTY, owner 2026-12-07)
    CHECK(k.rows[0] == "1234567890");
    CHECK(k.rows[1] == "qwertyuiop");
    CHECK(k.rows[2] == "asdfghjkl");
    CHECK(k.rows[3] == "zxcvbnm-_");             // (the signs after m while the row fits)
    CHECK(KeyRowsHome(k) == 1);
    CHECK_FALSE(k.caps);
    int row = 3;
    std::size_t col = 0;
    CHECK_FALSE(KeyRowsStep(1, 0, true, k, &row, &col));   // (held Down at the last row: stays)
    CHECK(row == 3);
    CHECK(KeyRowsStep(1, 0, false, k, &row, &col));        // (a fresh Down: round to the first)
    CHECK(row == 0);
    CHECK_FALSE(KeyRowsStep(-1, 0, true, k, &row, &col));  // (held Up at the first: stays)
    CHECK(KeyRowsStep(-1, 0, false, k, &row, &col));       // (a fresh Up: round to the last)
    CHECK(row == 3);
    CHECK(KeyRowsStep(-1, 0, true, k, &row, &col));        // (held, not at the end: moves)
    CHECK(row == 2);
    col = 8;
    CHECK(KeyRowsStep(-1, 0, false, k, &row, &col));       // (the letter's place kept)
    CHECK(row == 1);
    CHECK(col == 8);
    CHECK(KeyRowsStep(0, 1, true, k, &row, &col));
    CHECK(col == 9);
    CHECK(KeyRowsStep(0, 1, true, k, &row, &col));         // (the letter, held: round in its row)
    CHECK(col == 0);
    CHECK(KeyRowsStep(0, -1, true, k, &row, &col));
    CHECK(col == 9);
    CHECK(KeyAt(k, row, col, false) == 'p');
    CHECK(KeyRowText(k, 1, 2, false) == "q w [e] r t y u i o p");
    CHECK(KeyRowText(k, 1, -1, false) == "q w e r t y u i o p");
    // Letters the field does not take are left out (QWERTY order kept), a row left empty dropped; a shorter row:
    // the letter's place is its last.
    const KeyRows d = MakeKeyRows("abcxyz.");
    REQUIRE(d.rows.size() == 3u);
    CHECK(d.rows[0] == "y");
    CHECK(d.rows[1] == "a");
    CHECK(d.rows[2] == "zxcb.");
    CHECK(KeyRowsHome(d) == 0);
    row = 2, col = 3;
    CHECK(KeyRowsStep(-1, 0, false, d, &row, &col));
    CHECK(row == 1);
    CHECK(KeyAt(d, row, col, false) == 'a');
    // Capitals: X on a small letter whose capital the field takes; a capital alone is a sign of its own.
    const KeyRows c = MakeKeyRows("abAB Q");
    CHECK(c.caps);
    REQUIRE(c.rows.size() == 3u);
    CHECK(c.rows[0] == "a");
    CHECK(c.rows[1] == "bQ");                    // (Q: a sign here, after the last letter row's b)
    CHECK(KeyAt(c, 1, 0, true) == 'B');
    CHECK(KeyAt(c, 1, 0, false) == 'b');
    CHECK(KeyAt(c, 1, 1, true) == 'Q');
    CHECK(KeyRowText(c, 2, 0, false) == "[Space]");
    CHECK(KeyAt(c, 9, 0, false) == 0);           // (no such row)
}

TEST_CASE("menu nav: another's list read at its page's refresh, trusted only while no move went to it since") {
    // (the Mods tab's list on the - page: its view is built at the refresh, never at each pad read, review-01112-h)
    ListReading r;
    CHECK_FALSE(r.Trusted(0));                       // (nothing read yet)
    CHECK_FALSE(r.CanRepeat(1, 0));
    // lines: 0 heading, 1, 2, 3 note, 4; line 2 picked; read with 5 moves sent before the view was built
    r.Fill(5, {false, true, true, false, true}, 2);
    CHECK(r.Trusted(5));
    CHECK(r.CanRepeat(1, 5));                        // (down: over the note to 4)
    CHECK(r.CanRepeat(-1, 5));                       // (up: 1)
    CHECK_FALSE(r.CanRepeat(1, 6));                  // (a move went to it since: stale, no repeat until read again)
    r.Fill(6, {false, true, true, false, true}, 4);
    CHECK_FALSE(r.CanRepeat(1, 6));                  // (at its last line: a held Down never goes round)
    CHECK(r.CanRepeat(-1, 6));
    r.Fill(6, {false, true, true, false, true}, 1);
    CHECK_FALSE(r.CanRepeat(-1, 6));                 // (at its first pickable line: the heading above is not one)
    r.Fill(7, {true, true}, -1);
    CHECK_FALSE(r.Trusted(7));                       // (no line picked)
}

TEST_CASE("menu nav: the stick is one held direction, as the d-pad (fix-owner7-stick-nav)") {
    constexpr StickBits b{1, 2, 4, 8};   // up, down, left, right
    StickDirs s;
    CHECK(s.Bits(0, 0, b) == 0);
    CHECK(s.Bits(0, 19999, b) == 0);                  // (not past the line yet)
    CHECK(s.Bits(0, 20000, b) == 1);                  // (pushed: up)
    CHECK(s.Bits(0, 15000, b) == 1);                  // (back under the line but past let go: still held, no new press)
    CHECK(s.Bits(0, 12000, b) == 1);
    CHECK(s.Bits(0, 11999, b) == 0);                  // (let go)
    CHECK(s.Bits(0, 15000, b) == 0);                  // (not pushed again until past the line)
    CHECK(s.Bits(0, -32767, b) == 2);                 // (down)
    CHECK(s.Bits(0, 32767, b) == 1);                  // (flicked straight to up: up)
    // a diagonal: the bigger axis only, and the held one stays until the other leads by kStickSwitchBy
    StickDirs d;
    CHECK(d.Bits(25000, 24000, b) == 8);              // (right)
    CHECK(d.Bits(25000, 27000, b) == 8);              // (up leads by 2000 only: right stays)
    CHECK(d.Bits(25000, 29001, b) == 1);              // (up leads by more: up)
    CHECK(d.Bits(-30000, 10000, b) == 4);             // (up let go, left pushed)
    // the press edges the Repeat sees: a stick resting at the line makes one press, never one a read
    StickDirs e;
    Repeat r;
    int presses = 0;
    for (int i = 0; i < 100; ++i) {
        const std::int32_t y = i % 2 == 0 ? 20500 : 19500;   // (jitter across the line)
        if ((r.Presses(e.Bits(0, y, b), 1000 + static_cast<std::uint64_t>(i), 3) & 3) != 0) ++presses;
    }
    CHECK(presses == 1);                              // (100 reads in 100 ms: under the repeat delay)
}

TEST_CASE("menu nav: the stick's directions as the d-pad's for the game") {
    constexpr StickBits stick{1u << 17, 1u << 19, 1u << 16, 1u << 18}, dpad{1u << 13, 1u << 15, 1u << 12, 1u << 14};
    CHECK(StickAsDpad(0, stick, dpad) == 0);
    CHECK(StickAsDpad(1u << 17, stick, dpad) == (1u << 13));
    CHECK(StickAsDpad((1u << 19) | (1u << 18) | 1u, stick, dpad) == ((1u << 15) | (1u << 14)));
    CHECK(StickAsDpad(1u << 13, stick, dpad) == 0);   // (the d-pad's own bits are not the stick's)
}

TEST_CASE("menu nav: each act's sound is the one its screen's own sound user knows (row 424)") {
    // the title (UI_Title_00): its own cursor step and decide, no back, no tabs, no "no effect"
    CHECK(std::string(SoundOn(SoundScreen::kTitle, kSoundMove)) == "mc_button_on");
    CHECK(std::string(SoundOn(SoundScreen::kTitle, kSoundDecide)) == "button_decide");
    CHECK(SoundOn(SoundScreen::kTitle, kSoundBack) == nullptr);
    CHECK(SoundOn(SoundScreen::kTitle, kSoundTabRight) == nullptr);
    CHECK(SoundOn(SoundScreen::kTitle, kSoundTabLeft) == nullptr);
    CHECK(SoundOn(SoundScreen::kTitle, kSoundRefused) == nullptr);
    // the + pages (UI_PlusMenu_00): step, decide, no effect; no back, no tabs
    CHECK(std::string(SoundOn(SoundScreen::kPages, kSoundMove)) == "button_on");
    CHECK(std::string(SoundOn(SoundScreen::kPages, kSoundDecide)) == "button_decide");
    CHECK(std::string(SoundOn(SoundScreen::kPages, kSoundRefused)) == "button_noeffect");
    CHECK(SoundOn(SoundScreen::kPages, kSoundBack) == nullptr);
    CHECK(SoundOn(SoundScreen::kPages, kSoundTabRight) == nullptr);
    // the tab strip (UI_MenuOverlay_00): the tabs only
    CHECK(std::string(SoundOn(SoundScreen::kStrip, kSoundTabRight)) == "mc_TabToRight");
    CHECK(std::string(SoundOn(SoundScreen::kStrip, kSoundTabLeft)) == "mc_TabToLeft");
    CHECK(SoundOn(SoundScreen::kStrip, kSoundMove) == nullptr);
    CHECK(SoundOn(SoundScreen::kStrip, kSoundDecide) == nullptr);
    CHECK(SoundOn(SoundScreen::kStrip, kSoundBack) == nullptr);
    // the act is matched by its text, not its address; nothing for no act or a name no act has
    const std::string move = "button_on";
    CHECK(std::string(SoundOn(SoundScreen::kTitle, move.c_str())) == "mc_button_on");
    CHECK(SoundOn(SoundScreen::kPages, nullptr) == nullptr);
    CHECK(SoundOn(SoundScreen::kPages, "button_cancel") == nullptr);
}
