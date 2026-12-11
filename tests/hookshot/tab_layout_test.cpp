// design-native-tabs-redesign P1: the frame's table and its pure code (coop_tab_layout.h).
#include <doctest/doctest.h>

#include "coop_tab_layout.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace CoopTabLayout;

static bool Inside(const Rect& r, const Rect& o) {
    return r.Left() >= o.Left() && r.Right() <= o.Right() && r.Bottom() >= o.Bottom() && r.Top() <= o.Top();
}

TEST_CASE("tab layout (native-tabs P1): the table keeps even margins inside the panel") {
    // every slot, FOOT, NOTE, foot line and key icon inside PANEL, margins >= 100 (y) / 200 (x), equal each side
    for (int i = 0; i < kSlots; ++i) {
        const Rect& s = kSlotRects[static_cast<std::size_t>(i)];
        CHECK_UNARY(Inside(s, kPanel));
        CHECK_UNARY(s.x == 540.0f && s.y == 420.0f - 172.0f * static_cast<float>(i));
        CHECK_UNARY(s.Left() - kPanel.Left() >= kMinMarginX && kPanel.Right() - s.Right() >= kMinMarginX);
        CHECK_UNARY(s.Left() - kPanel.Left() == kPanel.Right() - s.Right());
    }
    CHECK_UNARY(kPanel.Top() - kSlotRects[0].Top() == kFoot.Bottom() - kPanel.Bottom());
    CHECK_UNARY(kPanel.Top() - kSlotRects[0].Top() >= kMinMarginY);
    for (const Rect& r : {kFoot, kNote, kFootLine, kKeyIcons[0], kKeyIcons[1]}) CHECK_UNARY(Inside(r, kPanel));
    CHECK_UNARY(kFoot.x == kSlotRects[6].x && kFoot.y == kSlotRects[6].y);
    CHECK_UNARY(kPanel.Top() < kColumnTop);
    for (const Rect& b : kButtons) CHECK_UNARY(b.Right() < kPanel.Left());
    CHECK_UNARY(kList7.Top() < kPanel.Bottom() + 60.0f);   // (Longshot Settings' eighth row: below the card, 0.14.0's place)
}

TEST_CASE("tab layout (native-tabs P1): each row kind shows its sub-panes") {
    CHECK_UNARY(!LookOf(Kind::kButton).box && LookOf(Kind::kButton).arrow_r && !LookOf(Kind::kButton).arrow_l);
    CHECK_UNARY(LookOf(Kind::kInfo).value && !LookOf(Kind::kInfo).arrow_l && !LookOf(Kind::kInfo).arrow_r);
    CHECK_UNARY(LookOf(Kind::kChoice).box && LookOf(Kind::kChoice).arrow_l && LookOf(Kind::kChoice).arrow_r);
    CHECK_UNARY(LookOf(Kind::kToggle).box && LookOf(Kind::kToggle).arrow_l && LookOf(Kind::kToggle).arrow_r);
    CHECK_UNARY(LookOf(Kind::kField).box && !LookOf(Kind::kField).arrow_r);
    CHECK_UNARY(!LookOf(Kind::kNote).strip && !LookOf(Kind::kNote).box);
    CHECK_UNARY(KindOf(true, true, true, true, true) == Kind::kNote);
    CHECK_UNARY(KindOf(false, true, false, true, true) == Kind::kField);
    CHECK_UNARY(KindOf(false, false, true, true, true) == Kind::kToggle);
    CHECK_UNARY(KindOf(false, false, false, true, true) == Kind::kChoice);
    CHECK_UNARY(KindOf(false, false, false, false, true) == Kind::kInfo);
    CHECK_UNARY(KindOf(false, false, false, false, false) == Kind::kButton);
}

static PageIn Rows(int n, bool note = false, bool paged = false, bool typed = false) {
    PageIn in;
    for (int i = 0; i < n; ++i) in.rows.push_back({Kind::kButton, i == 1});
    in.note = note, in.paged = paged, in.typed = typed;
    return in;
}

// #363 step 7 (lane 1, 2026-12-11): "In force" and every room-list row drew a blank value. The game's row has the
// value's words (T_Text_00) inside the box (W_Base_01): a row that shows its value must show its box.
TEST_CASE("tab layout: a row kind that shows its value shows the box the value sits in") {
    for (const Kind k : {Kind::kButton, Kind::kInfo, Kind::kChoice, Kind::kToggle, Kind::kField, Kind::kNote}) {
        CAPTURE(static_cast<int>(k));
        CHECK_UNARY(!LookOf(k).value || LookOf(k).box);
    }
}

TEST_CASE("tab layout (native-tabs P1): Look puts rows in slots, FOOT and slot 7 never together") {
    // a short page: rows from slot 1, no FOOT
    PageOut a = Look(Rows(3));
    CHECK_UNARY(a.rows_shown == 3 && !a.foot && !a.keys && a.slots[0].shown && a.slots[2].shown && !a.slots[3].shown);
    CHECK_UNARY(a.slots[1].alpha == kFixedAlpha && a.slots[0].alpha == 1.0f);
    // 7 rows fill every slot
    PageOut b = Look(Rows(7));
    CHECK_UNARY(b.rows_shown == 7 && b.slots[6].shown && !b.foot && b.rows_cut == 0);
    // a paged list: 6 rows + FOOT, never row 7 and FOOT together
    for (int n = 0; n <= 9; ++n) {
        for (int f = 0; f < 4; ++f) {
            const PageOut o = Look(Rows(n, false, (f & 1) != 0, (f & 2) != 0));
            CHECK_UNARY(!(o.foot && o.slots[6].shown));
            if (n > 7 || (o.foot && n > 6)) CHECK_UNARY(o.rows_cut > 0);
        }
    }
    PageOut c = Look(Rows(8, false, true));
    CHECK_UNARY(c.foot && c.keys && c.rows_shown == 6 && c.rows_cut == 2 && !c.slots[6].shown);
    PageOut t = Look(Rows(6, false, false, true));
    CHECK_UNARY(t.foot && !t.keys && t.rows_shown == 6);
    // a note: slots 1-2 are the note's, rows from slot 3
    PageOut d = Look(Rows(1, true));
    CHECK_UNARY(d.note && !d.slots[0].shown && !d.slots[1].shown && d.slots[2].shown && d.slots[2].row == 0);
    CHECK_UNARY(SlotRoom(true, false) == 5 && SlotRoom(false, true) == 6 && SlotRoom(true, true) == 4);
    // the old-pack case draws from the same Look(): the rows stand at the same places (2.1), nothing else needed
    CHECK_UNARY(std::strcmp(kNoPanelLine, "tabs: no N_CoopPanel_00, old pack: rows only") == 0);
}

TEST_CASE("tab layout (native-tabs P1): HitRow finds the shown row under a point") {
    const PageOut a = Look(Rows(3));
    CHECK_UNARY(HitRow(a, 540.0f, 420.0f) == 0);
    CHECK_UNARY(HitRow(a, -400.0f, 248.0f) == 1);
    CHECK_UNARY(HitRow(a, 540.0f, -96.0f) == -1);    // (slot 4 not shown)
    CHECK_UNARY(HitRow(a, -1330.0f, 338.0f) == -1);  // (a button of the column: not a row)
    CHECK_UNARY(HitRow(a, 540.0f, 334.0f) == -1);    // (between slots 1 and 2)
    const PageOut d = Look(Rows(2, true));
    CHECK_UNARY(HitRow(d, 540.0f, 420.0f) == -1);    // (the note's place)
    CHECK_UNARY(HitRow(d, 540.0f, 76.0f) == 0);
}

TEST_CASE("tab layout (native-tabs P1): the panel fits the window at every size") {
    // PANEL inside the window and clear of the column at every size (local co-op's 960 x 1032 too)
    const int sizes[][2] = {{960, 1032}, {1280, 720}, {1920, 1080}, {2560, 1080}};
    for (const auto& s : sizes) {
        const Px tl = WindowPoint(kPanel.Left(), kPanel.Top(), s[0], s[1]);
        const Px br = WindowPoint(kPanel.Right(), kPanel.Bottom(), s[0], s[1]);
        CHECK_UNARY(tl.x >= 0.0f && tl.y >= 0.0f && br.x <= static_cast<float>(s[0]) && br.y <= static_cast<float>(s[1]));
        const Px col = WindowPoint(kButtons[0].Right(), 0.0f, s[0], s[1]);
        CHECK_UNARY(col.x < tl.x);
        CHECK_UNARY(FitScale(s[0], s[1]) > 0.0f);
    }
    CHECK_UNARY(FitScale(1920, 1080) == 0.5f);
}

TEST_CASE("tab layout (native-tabs P1): the probe line") {
    const std::string l = ProbeLine("main", Look(Rows(5)), 0.5f);
    CHECK_UNARY(l == "tabs: page=main rows=5 panel=540,-96,2560,1360 first=540,420,1920,126 fit=0.500");
    const std::string n = ProbeLine("lobby", Look(Rows(1, true)), 0.25f);
    CHECK_UNARY(n == "tabs: page=lobby rows=1 panel=540,-96,2560,1360 first=540,76,1920,126 fit=0.250");
}

