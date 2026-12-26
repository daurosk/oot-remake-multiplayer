// SPDX-License-Identifier: GPL-3.0-or-later
// The others on the game's own map icons (hookshot/src/coop_map_icons.h): the clip's inverse, the plan, and the steps
// against a made-up game memory (the UI manager, the map screen, its layout, the copies and their part layouts).
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "coop_map_icons.h"
#include "coop_native_ui.h"
#include "coop_pane_alpha.h"

namespace {

namespace M = CoopMapIcons;
namespace T = CoopNativeTags;
constexpr std::uint64_t kBase = 0x80020000;
// The pause tab's route (coop_pause_tab.h): kPaneTable (layout + 0x40) -> table, kPaneByName (table, name) -> own pane,
// kPaneText (layout, "part/pane", &ref, 1, 0).
constexpr std::uint64_t kPaneTable = 0x43c040, kOwnPane = 0x43e300, kPathText = 0xa67d30;

struct FakeGame final : T::Game {
    // A pretend game in play: its play UI is up, so its listed screens are live (CoopNativeUi::ScreenLive, which
    // ScreenByVtable asks since party-hud-crash-c126; as native_tags_test.cpp's FakeGame).
    FakeGame() {
        CoopNativeUi::SetSceneLoading(false);
        CoopNativeUi::SetRunningScreens(std::vector<std::uint64_t>{}, true);
    }
    std::map<std::uint64_t, std::uint8_t> mem;
    std::map<std::pair<std::uint64_t, std::string>, std::uint64_t> panes;   // (layout, name) -> pane
    std::map<std::uint64_t, int> shown;                                     // pane -> last kPaneShow
    std::vector<std::pair<std::string, std::string>> texts;                 // (path, text) set
    std::map<std::uint64_t, std::uint64_t> tables;                          // layout -> its pane table
    std::vector<std::uint64_t> touched;                                     // panes shown, hidden or marked
    std::vector<std::uint64_t> opened;                                      // part objects opened (kLayoutOpen)
    std::map<std::string, std::uint64_t> anims;                             // kAnimFind path -> animation
    std::vector<std::pair<std::uint64_t, float>> stops;                     // kAnimStopAt (animation, frame)
    std::vector<std::uint64_t> copy_turns;                                  // each copy's N_PlayerRotate_00
    bool no_anims = false;                                                  // kAnimFind finds none (a fallback)
    // Row 379: panes hidden while still lit (shown, own alpha not 0): the game draws such a pane, shown again, one
    // frame where and as its last calc left it.
    int hidden_lit = 0;
    std::map<std::uint64_t, std::uint64_t> parents;   // pane -> its parent (CoopPaneAlpha::kParent)
    std::vector<std::uint64_t> again;                 // panes marked to be worked out again (kMarkAgain)
    std::uint64_t next = 0xc0000000;
    std::uint64_t game_icon = 0, game_arrow = 0;   // the layout's own Pa_MapIcon_00 (its parts-list node), its arrow

    std::uint64_t MainBase() const override { return kBase; }
    bool Read(std::uint64_t a, void* out, std::size_t n) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = mem.find(a + i);
            o[i] = it == mem.end() ? 0 : it->second;
        }
        return true;
    }
    bool Write(std::uint64_t a, const void* in, std::size_t n) override {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < n; ++i) mem[a + i] = p[i];
        return true;
    }
    std::string Str(std::uint64_t a) {
        std::string s;
        for (char ch; Read(a, &ch, 1) && ch != 0; ++a) s.push_back(ch);
        return s;
    }
    std::optional<std::uint64_t> Call(std::uint64_t f, const std::array<std::uint64_t, 5>& x) override {
        if (f == kBase + T::addr::kMalloc) return 0x90000000;
        if (f == kBase + T::addr::kPaneByName) {
            const auto it = panes.find({x[0], Str(x[1])});
            return it == panes.end() ? 0 : it->second;
        }
        if (f == kBase + kPaneTable) {
            const auto it = tables.find(x[0] - 0x40);
            return it == tables.end() ? 0 : it->second;
        }
        if (f == kBase + kOwnPane) {
            const auto it = panes.find({x[0], Str(x[1])});
            return it == panes.end() ? 0 : it->second;
        }
        if (f == kBase + T::addr::kPaneShow) {   // as f_8022aea0: bit 0 of the pane's flags
            shown[x[0]] = static_cast<int>(x[1]);
            std::uint32_t flags = 0;
            float own = 0.0f;
            Read(x[0] + T::addr::kPaneFlags, &flags, 4);
            Read(x[0] + T::addr::kPaneOwnAlpha, &own, 4);
            hidden_lit += x[1] == 0 && (flags & 1u) != 0 && own != 0.0f;
            Put<std::uint32_t>(x[0] + T::addr::kPaneFlags, x[1] != 0 ? flags | 1u : flags & ~1u);
        }
        if (f == kBase + T::addr::kPaneShow || f == kBase + T::addr::kPaneMarkB) touched.push_back(x[0]);
        if (f == kBase + CoopPaneAlpha::kParent) {
            const auto it = parents.find(x[0]);
            return it == parents.end() ? 0 : it->second;
        }
        if (f == kBase + CoopPaneAlpha::kMarkAgain) {
            again.push_back(x[0]);
            CalcAlpha(x[0]);
        }
        if (f == kBase + T::addr::kLayoutOpen) {
            opened.push_back(x[0]);
            Put<std::uint8_t>(x[0] + T::addr::kLayoutState, 2);
        }
        if (f == kBase + M::kAnimFind) {
            const std::string path = Str(x[1]);
            if (no_anims || path.size() < 26 || path.compare(path.size() - 26, 26, "/Pa_Player_00/PlayerRotate") != 0) return 0;
            auto& a = anims[path];
            if (a == 0) {
                a = next += 0x1000;
                Put<std::uint64_t>(a + M::kAnimPlayer, next += 0x1000);
            }
            return a;
        }
        if (f == kBase + M::kAnimLastFrame) return 100;   // (PlayerRotate's in the romfs)
        if (f == kBase + kPathText) {
            std::uint64_t text = 0;
            Read(x[2], &text, 8);
            texts.emplace_back(Str(x[1]), Str(text));
        }
        return 0;
    }
    std::optional<std::uint64_t> CallFloat(std::uint64_t f, std::uint64_t x0, float s0) override {
        if (f == kBase + M::kAnimStopAt) stops.emplace_back(x0, s0);
        if (f == kBase + T::addr::kPaneAlpha) Put<float>(x0 + T::addr::kPaneOwnAlpha, s0);   // (main+0x2d8ac0)
        return 0;
    }
    // As the game's alpha calc (main+0x152c890) on a marked pane: drawn = own x the parent's drawn.
    void CalcAlpha(std::uint64_t pane) {
        float own = 0.0f, over = 0.0f;
        Read(pane + CoopPaneAlpha::kOwn, &own, 4);
        Read(parents[pane] + CoopPaneAlpha::kDrawn, &over, 4);
        Put<float>(pane + CoopPaneAlpha::kDrawn, own * over);
    }
    template <typename V>
    void Put(std::uint64_t a, V v) { Write(a, &v, sizeof v); }
    std::uint64_t Pane(std::uint64_t layout, const std::string& name) {
        const std::uint64_t p = next += 0x1000;
        panes[{layout, name}] = p;
        Put<float>(p + T::addr::kPaneOwnAlpha, 1.0f);   // (a pane's own alpha as the layout made it)
        return p;
    }
    // A pane table with an empty parts list (sentinel +0x128, first +0x130).
    std::uint64_t Table() {
        const std::uint64_t t = next += 0x1000;
        Put<std::uint64_t>(t + 0x130, t + 0x128);
        return t;
    }
    // The part pane `name` in `table` (its own pane) and its layout: a node of the table's parts list (next +8, the
    // part's name at +0x148), itself a pane table.
    std::uint64_t Part(std::uint64_t table, const std::string& name) {
        Pane(table, name);
        const std::uint64_t node = Table(), text = next += 0x1000;
        Write(text, name.c_str(), name.size() + 1);
        Put<std::uint64_t>(node + 0x148, text);
        std::uint64_t first = 0;
        Read(table + 0x130, &first, 8);
        Put<std::uint64_t>(node + 8, first);
        Put<std::uint64_t>(table + 0x130, node);
        Put<std::uint64_t>(node + M::kPartObjectAt, next += 0x1000);   // (its part object: closed, state 0)
        return node;
    }
};

constexpr std::uint64_t kScreen = 0xa0002000, kLayout = 0xa0008000;

// The map screen with its layout, the clip at the identity (the layout's middle) and `copies` copies made by the pack.
void SetUp(FakeGame& g, std::size_t copies, std::uint64_t layout = kLayout) {
    g.Put<std::uint64_t>(kBase + T::addr::kUiManagerGot, 0xa0000f00);
    g.Put<std::uint64_t>(0xa0000f00, 0xa0000000);
    g.Put<std::uint32_t>(0xa0000000 + T::addr::kUiCount, 1);
    g.Put<std::uint64_t>(0xa0000000 + T::addr::kUiScreens, 0xa0001000);
    g.Put<std::uint64_t>(0xa0001000, kScreen);
    g.Put<std::uint64_t>(kScreen, kBase + T::kMapMenuVtable);
    g.Put<std::uint64_t>(kScreen + T::addr::kScreenLayout, layout);
    const std::uint64_t clip = g.Pane(layout, M::kClipPane);
    const std::uint64_t table = g.tables[layout] = g.Table();
    const std::uint64_t game_icon = g.game_icon = g.Part(table, "Pa_MapIcon_00");
    g.game_arrow = g.Pane(g.Part(game_icon, "Pa_Player_00"), "N_PlayerRotate_00");
    const float id[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    g.Write(clip + M::kPaneMatrix, id, sizeof id);
    for (std::size_t i = 0; i < copies; ++i) {
        char name[32];
        std::snprintf(name, sizeof name, M::kCopyName, static_cast<int>(i));
        const std::uint64_t icon = g.Part(table, name);
        for (const char* n : {"N_Door_00", "N_Player_00", "N_Entrance_00", "N_Ruto_00"}) g.Pane(icon, n);
        const std::uint64_t player = g.Part(icon, "Pa_Player_00");
        g.copy_turns.push_back(g.Pane(player, "N_PlayerRotate_00"));
        g.Pane(player, "N_Type_01");
        const std::uint64_t entrance = g.Part(icon, "Pa_Entrance_00");
        g.Pane(entrance, "T_Location_00");
        g.Pane(entrance, "N_Mini_00");
    }
}

float OwnAlpha(FakeGame& g, std::uint64_t pane) {
    float a = -1.0f;
    g.Read(pane + T::addr::kPaneOwnAlpha, &a, sizeof a);
    return a;
}

M::Mark At(std::uint8_t n, float x, float y, std::string name = "") {
    M::Mark m;
    m.number = n, m.x = x, m.y = y, m.name = std::move(name);
    return m;
}

}  // namespace

TEST_CASE("map icons: the clip's inverse takes a layout point into its frame (scaled, moved, turned)") {
    const float id[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    auto inv = M::Inverse(id);
    REQUIRE(inv);
    auto p = M::ToLocal(*inv, 1920, 1080);   // the layout's middle
    CHECK(p[0] == doctest::Approx(0.0f));
    CHECK(p[1] == doctest::Approx(0.0f));
    p = M::ToLocal(*inv, 2020, 980);         // right 100, up 100 (y down in, y up out)
    CHECK(p[0] == doctest::Approx(100.0f));
    CHECK(p[1] == doctest::Approx(100.0f));
    // scale 2 at (1536, -690) (the minimap's corner): a point there is the frame's 0, 100 further is 50
    const float sm[12] = {2, 0, 0, 0, 2, 0, 0, 0, 1, 1536, -690, 0};
    inv = M::Inverse(sm);
    REQUIRE(inv);
    p = M::ToLocal(*inv, 1920 + 1536 + 100, 1080 + 690);
    CHECK(p[0] == doctest::Approx(50.0f));
    CHECK(p[1] == doctest::Approx(0.0f));
    // turned a quarter counter-clockwise: the layout's up is the frame's right
    const float tm[12] = {0, 1, 0, -1, 0, 0, 0, 0, 1, 0, 0, 0};
    inv = M::Inverse(tm);
    REQUIRE(inv);
    p = M::ToLocal(*inv, 1920, 1080 - 100);
    CHECK(p[0] == doctest::Approx(100.0f));
    CHECK(p[1] == doctest::Approx(0.0f));
    const float zero[12] = {};
    CHECK_FALSE(M::Inverse(zero));
    float nan[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    nan[9] = std::nanf("");
    CHECK_FALSE(M::Inverse(nan));
}

TEST_CASE("map icons: one copy per player, at most 15, past the edge left out, turned their way, P<n> unnamed") {
    const float id[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    const auto inv = *M::Inverse(id);
    M::Frame f;
    for (int i = 1; i <= 17; ++i) f.marks.push_back(At(static_cast<std::uint8_t>(i), 100.0f * i, 100.0f, "N" + std::to_string(i)));
    f.marks[0].clamped = true;                 // past the map's edge: the game's clip would cut it
    f.marks[1].angle = -1.57079632679f;        // facing up the screen: not turned
    f.marks[2].angle = 0.0f;                   // facing right: a quarter clockwise (-pi/2)
    f.marks[3].name.clear();
    f.marks[4].floor_delta = 1;                // another floor: the name, no arrow
    const auto plan = M::Plan(f, inv);
    REQUIRE(plan.size() == M::kCopies);
    CHECK(plan[0].name == "N2");
    CHECK(plan[0].copy == 0);
    REQUIRE(plan[0].turn);
    CHECK(*plan[0].turn == doctest::Approx(0.0f));
    REQUIRE(plan[1].turn);
    CHECK(*plan[1].turn == doctest::Approx(-1.57079632679f));
    CHECK(plan[2].name == "P4");
    CHECK_FALSE(plan[3].arrow);
    CHECK(plan[4].arrow);
    CHECK_FALSE(plan[4].turn);                 // no facing known: not turned
    CHECK(plan[14].name == "N16");             // the 17th has no copy
    CHECK(plan[1].at[0] == doctest::Approx(300.0f - 1920.0f));
    CHECK(plan[1].at[1] == doctest::Approx(1080.0f - 100.0f));
    CHECK(M::Plan(M::Frame{}, inv).empty());   // solo: nothing
}

TEST_CASE("map icons: overlapping arrows show only the name of the one nearer to us") {
    const float id[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    const auto inv = *M::Inverse(id);
    M::Frame f;
    f.marks = {At(2, 1000, 1000, "far"), At(3, 1010, 1000, "near"), At(4, 1500, 1000, "alone")};
    f.self = std::array<float, 2>{1100.0f, 1000.0f};
    auto plan = M::Plan(f, inv);
    REQUIRE(plan.size() == 3);
    CHECK_FALSE(plan[0].name_shown);
    CHECK(plan[1].name_shown);
    CHECK(plan[2].name_shown);
    f.self.reset();   // our place not known: the lower number keeps its name
    plan = M::Plan(f, inv);
    CHECK(plan[0].name_shown);
    CHECK_FALSE(plan[1].name_shown);
}

TEST_CASE("map icons: the steps show a copy per player with the name on its label, hide the rest, then hide all") {
    FakeGame g;
    SetUp(g, M::kCopies);
    M::Icons icons;
    M::Frame f;
    f.marks = {At(2, 2020, 980, "Saria"), At(3, 1000, 500, "Mido")};
    REQUIRE(icons.Step(g, f));
    CHECK(icons.Up());
    CHECK(icons.shown() == 2);
    const std::uint64_t c0 = icons.copy(0), c1 = icons.copy(1);
    CHECK(g.shown[c0] == 1);
    CHECK(g.shown[c1] == 1);
    float xy[2] = {};
    g.Read(c0 + T::addr::kPaneXY, xy, sizeof xy);
    CHECK(xy[0] == doctest::Approx(100.0f));
    CHECK(xy[1] == doctest::Approx(100.0f));
    REQUIRE(g.texts.size() == 2);
    CHECK(g.texts[0].second == "Saria");
    CHECK(g.texts[0].first == "Pa_CoopMapIcon_00/Pa_Entrance_00/T_Location_00");
    CHECK(g.texts[1].second == "Mido");
    // the arrow turned at kPaneTurn (no facing given here: not turned); the state says what is shown
    const std::string js = M::Json(icons.Snapshot(g));
    CHECK(js.find("\"up\":true") != std::string::npos);
    CHECK(js.find("\"game_arrow\":true") != std::string::npos);
    CHECK(js.find("\"name\":\"Saria\",\"name_set\":true") != std::string::npos);
    // A277: the arrow's alpha, pane by pane, and its parts' open state
    CHECK(js.find("\"open\":[2,2,2],\"alphas\":[{\"pane\":\"S_MapIcon_00\",\"own\":1.0000,") != std::string::npos);
    CHECK(js.find("{\"pane\":\"N_PlayerRotate_00\",\"own\":1.0000,") != std::string::npos);
    CHECK(js.find("\"anims\":[{\"name\":\"icon in\",") != std::string::npos);
    CHECK(js.find("{\"name\":\"arrow in\",\"frame\":") != std::string::npos);
    // the icon types not ours hidden (in the two copies used), the arrow and the label shown, the other look hidden
    int doors = 0, players = 0, minis = 0;
    for (const auto& [key, pane] : g.panes) {
        const auto it = g.shown.find(pane);
        if (it == g.shown.end()) continue;
        doors += key.second == "N_Door_00" && it->second == 0;
        players += key.second == "N_Player_00" && it->second == 1;
        minis += key.second == "N_Mini_00" && it->second == 0;
    }
    CHECK(doors == 2);
    CHECK(players == 2);
    CHECK(minis == 2);
    // Mido leaves: his copy faded (row 379), hidden at the next step, Saria's name is not set again
    f.marks.pop_back();
    REQUIRE(icons.Step(g, f));
    CHECK(icons.shown() == 1);
    CHECK(g.shown[c1] == 1);
    CHECK(OwnAlpha(g, c1) == 0.0f);
    CHECK_FALSE(icons.Settled());
    REQUIRE(icons.Step(g, f));
    CHECK(g.shown[c1] == 0);
    CHECK(OwnAlpha(g, c1) == 1.0f);   // (put back while hidden: the next calc after a show has it)
    CHECK(icons.Settled());
    CHECK(g.texts.size() == 2);
    icons.HideAll(g);
    CHECK(g.shown[c0] == 1);
    CHECK(OwnAlpha(g, c0) == 0.0f);
    CHECK(icons.shown() == 0);
    icons.HideAll(g);
    CHECK(g.shown[c0] == 0);
    CHECK(icons.Settled());
    CHECK(g.hidden_lit == 0);
}

TEST_CASE("map icons: row 379, a copy or arrow is never hidden lit, so shown again it draws no frame at its old place") {
    FakeGame g;
    SetUp(g, 2);
    M::Icons icons;
    M::Frame f;
    f.marks = {At(2, 2020, 980, "Saria"), At(3, 1000, 500, "Mido")};
    REQUIRE(icons.Step(g, f));
    const std::uint64_t c1 = icons.copy(1);
    // Mido leaves and comes back while his copy fades: shown again at once, its own alpha back, never hidden.
    f.marks.pop_back();
    REQUIRE(icons.Step(g, f));
    CHECK(OwnAlpha(g, c1) == 0.0f);
    f.marks.push_back(At(3, 1200, 600, "Mido"));
    REQUIRE(icons.Step(g, f));
    CHECK(g.shown[c1] == 1);
    CHECK(OwnAlpha(g, c1) == 1.0f);
    // He leaves again for good; then comes back after it was hidden: its stale frame is the stored alpha 0.
    f.marks.pop_back();
    REQUIRE(icons.Step(g, f));
    REQUIRE(icons.Step(g, f));
    CHECK(g.shown[c1] == 0);
    f.marks.push_back(At(3, 1000, 500, "Mido"));
    REQUIRE(icons.Step(g, f));
    CHECK(g.shown[c1] == 1);
    // The clip not placed (a map closing): every copy faded, then hidden on the next step.
    const std::uint64_t clip = g.panes[{kLayout, M::kClipPane}];
    const float zero[12] = {};
    g.Write(clip + M::kPaneMatrix, zero, sizeof zero);
    icons.Step(g, f);
    CHECK(g.shown[c1] == 1);
    CHECK_FALSE(icons.Settled());
    icons.Step(g, f);
    CHECK(g.shown[c1] == 0);
    CHECK(icons.Settled());
    CHECK(g.hidden_lit == 0);
}

TEST_CASE("map icons: a copy worked out while the screen fades in after a load is worked out again, by the game") {
    FakeGame g;
    SetUp(g, 2);
    M::Icons icons;
    M::Frame f;
    f.marks = {At(2, 2020, 980, "Saria")};
    const std::uint64_t clip = g.panes[{kLayout, M::kClipPane}];
    REQUIRE(icons.Step(g, f));
    const std::uint64_t copy = icons.copy(0);
    const auto drawn = [&] {
        float a = -1.0f;
        g.Read(copy + CoopPaneAlpha::kDrawn, &a, sizeof a);
        return a;
    };
    g.parents[copy] = clip;
    g.Put<std::uint32_t>(copy + CoopPaneAlpha::kFlags, 0x8199404B);   // (as read in the game: shown, own alpha used)
    // The screen at 0.3 as the copy is shown: right for now, nothing asked.
    g.Put<float>(clip + CoopPaneAlpha::kDrawn, 0.3f);
    g.CalcAlpha(copy);
    REQUIRE(icons.Step(g, f));
    CHECK(g.again.empty());
    // The screen fully in, the copy still at 0.3: the game is asked once, and it is full.
    g.Put<float>(clip + CoopPaneAlpha::kDrawn, 1.0f);
    REQUIRE(icons.Step(g, f));
    REQUIRE(g.again == std::vector<std::uint64_t>{copy});
    CHECK(drawn() == 1.0f);
    REQUIRE(icons.Step(g, f));
    CHECK(g.again.size() == 1);
    // A pane that does not take its parent's alpha, or hidden, or with no parent is left alone.
    g.again.clear();
    g.Put<float>(copy + CoopPaneAlpha::kDrawn, 0.3f);
    g.Put<std::uint32_t>(copy + CoopPaneAlpha::kFlags, 0x8199405B);
    CHECK_FALSE(CoopPaneAlpha::Refresh(g, kBase, copy));
    g.Put<std::uint32_t>(copy + CoopPaneAlpha::kFlags, 0x8199404A);
    CHECK_FALSE(CoopPaneAlpha::Refresh(g, kBase, copy));
    g.Put<std::uint32_t>(copy + CoopPaneAlpha::kFlags, 0x8199404B);
    g.parents[copy] = 0;
    CHECK_FALSE(CoopPaneAlpha::Refresh(g, kBase, copy));
    CHECK(g.again.empty());
}

TEST_CASE("map icons: a game without the pack's copies has nothing touched and says so") {
    FakeGame g;
    SetUp(g, 0);
    M::Icons icons;
    M::Frame f;
    f.marks = {At(2, 2020, 980, "Saria")};
    CHECK_FALSE(icons.Step(g, f));
    CHECK_FALSE(icons.Up());
    CHECK(icons.why().find("Pa_CoopMapIcon_00") != std::string::npos);
    CHECK(g.shown.empty());
    CHECK(g.texts.empty());
}

TEST_CASE("map icons: with no PlayerRotate animation found, a facing turns the copy's arrow at the turn place") {
    FakeGame g;
    g.no_anims = true;
    SetUp(g, 1);
    M::Icons icons;
    icons.TurnAt(0x68);   // (the value under trial: LICHII_COOP_MAP_TURN_AT=68; kPaneTurn stays 0 until proven)
    M::Frame f;
    f.marks = {At(2, 2020, 980, "Saria")};
    f.marks[0].angle = 0.0f;   // facing right on the screen: a quarter turn clockwise from up
    REQUIRE(icons.Step(g, f));
    const M::State st = icons.Snapshot(g);
    REQUIRE(st.shown.size() == 1);
    REQUIRE(st.shown[0].turn.has_value());
    REQUIRE(st.shown[0].wrote_turn.has_value());
    CHECK(*st.shown[0].turn == doctest::Approx(*st.shown[0].wrote_turn));
    CHECK(*st.shown[0].turn == doctest::Approx(-1.5707963f));
    CHECK(st.turn_at == 0x68);
}

TEST_CASE("map icons: no turn place known (kPaneTurn 0, or TURN_AT=0): the arrow's turn is never written") {
    FakeGame g;
    SetUp(g, 1);
    M::Icons icons;
    CHECK(M::kPaneTurn == 0);
    M::Frame f;
    f.marks = {At(2, 2020, 980, "Saria")};
    f.marks[0].angle = 0.0f;
    REQUIRE(icons.Step(g, f));
    M::State st = icons.Snapshot(g);
    REQUIRE(st.shown.size() == 1);
    CHECK_FALSE(st.shown[0].wrote_turn.has_value());
    icons.TurnAt(0x68);
    icons.TurnAt(0);      // (LICHII_COOP_MAP_TURN_AT=0 switches a trial off again)
    REQUIRE(icons.Step(g, f));
    st = icons.Snapshot(g);
    CHECK_FALSE(st.shown[0].wrote_turn.has_value());
}

namespace {
std::uint64_t CopyZero(FakeGame& g) { return g.panes.at({g.tables.at(kLayout), "Pa_CoopMapIcon_00"}); }
std::uint32_t WordAt(FakeGame& g, std::uint64_t a) {
    std::uint32_t w = 0;
    g.Read(a, &w, sizeof w);
    return w;
}
}  // namespace

TEST_CASE("map icons: the pack's turn mark on copy 0 proves kTurnMarkAt, is put back to 0, then the arrows turn") {
    FakeGame g;
    g.no_anims = true;   // (the word fallback; the animation's turn: the PlayerRotate case)
    SetUp(g, 2);
    g.Put<std::uint32_t>(CopyZero(g) + M::kTurnMarkAt, M::kTurnMarkBits);   // (map_icons.py TURN_MARK_BITS at +0x18)
    M::Icons icons;
    CHECK_FALSE(icons.TurnProven().has_value());
    const auto proven = icons.CheckTurn(g);
    REQUIRE(proven.has_value());
    CHECK(*proven);
    CHECK(icons.TurnMarkSeen() == M::kTurnMarkBits);
    CHECK(WordAt(g, CopyZero(g) + M::kTurnMarkAt) == 0);   // the copy keeps no turn of its own
    CHECK(g.shown.empty());                                // nothing shown by the check
    CHECK(g.texts.empty());
    CHECK(M::TurnPlace("check", proven) == M::kTurnMarkAt);   // (LICHII_COOP_MAP_TURN_AT=check)
    CHECK(M::TurnPlace("", proven) == M::kTurnMarkAt);        // no env: the same, on by default (row 311)
    CHECK(M::TurnPlace("0", proven) == 0);                    // TURN_AT=0: off, the v0.12.0 path even when proven
    CHECK(M::TurnPlace("off", proven) == 0);                  // (and "off" the same)
    CHECK(M::TurnChecks(""));
    CHECK(M::TurnChecks("check"));
    CHECK_FALSE(M::TurnChecks("0"));
    CHECK_FALSE(M::TurnChecks("off"));
    CHECK_FALSE(M::TurnChecks("68"));
    icons.TurnAt(M::TurnPlace("check", proven));
    M::Frame f;
    f.marks = {At(2, 2020, 980, "Saria")};
    f.marks[0].angle = 0.0f;
    REQUIRE(icons.Step(g, f));
    const M::State st = icons.Snapshot(g);
    REQUIRE(st.shown.size() == 1);
    REQUIRE(st.shown[0].wrote_turn.has_value());
    CHECK(*st.shown[0].wrote_turn == doctest::Approx(-1.5707963f));
    CHECK(st.turn_at == 0x68);
    // a new screen (a load: the layout read from the file again, the mark back): Step's copy 0 clears it again, before
    // anything is shown, and the boot stays proven
    icons.Forget();
    g.Put<std::uint32_t>(CopyZero(g) + M::kTurnMarkAt, M::kTurnMarkBits);
    REQUIRE(icons.Step(g, f));
    CHECK(WordAt(g, CopyZero(g) + M::kTurnMarkAt) == 0);
    CHECK(icons.TurnProven() == std::optional<bool>(true));
}

TEST_CASE("map icons: no turn mark (an old pack) is the v0.12.0 path: no place, nothing of the game's written or shown") {
    FakeGame g;
    SetUp(g, 2);   // (copy 0's +0x68 is the file's own 0: the pack before map-icons-255-5)
    M::Icons icons;
    const auto proven = icons.CheckTurn(g);
    REQUIRE(proven.has_value());
    CHECK_FALSE(*proven);
    CHECK(icons.TurnMarkSeen() == 0);
    CHECK(g.shown.empty());
    CHECK(g.texts.empty());
    CHECK(g.touched.empty());   // (no pane shown, hidden or marked moved)
    // no place: MapIcons does not step the copies, the overlay's turned arrows stay (as kPaneTurn 0 in v0.12.0)
    CHECK(M::TurnPlace("check", proven) == 0);
    CHECK(M::TurnPlace("check", std::nullopt) == 0);   // (not decided yet: the same)
    CHECK(M::TurnPlace("", std::nullopt) == 0);        // (no env, the default: not decided yet, the overlay's arrows)
    CHECK(M::TurnPlace("", proven) == 0);              // (no env, mark not seen: the overlay's arrows stay)
    // decided once for the boot: a later screen is not read again
    g.Put<std::uint32_t>(CopyZero(g) + M::kTurnMarkAt, M::kTurnMarkBits);
    CHECK(icons.CheckTurn(g) == std::optional<bool>(false));
    // another word than the mark is no mark (a near float is not it)
    FakeGame g2;
    SetUp(g2, 1);
    g2.Put<std::uint32_t>(CopyZero(g2) + M::kTurnMarkAt, M::kTurnMarkBits + 1);
    M::Icons other;
    CHECK(other.CheckTurn(g2) == std::optional<bool>(false));
    CHECK(WordAt(g2, CopyZero(g2) + M::kTurnMarkAt) == M::kTurnMarkBits + 1);   // left as it was
}

TEST_CASE("map icons: the turn mark is not decided with no map screen or no copy 0, the trial env wins") {
    FakeGame none;   // (no UI manager: no map screen)
    M::Icons icons;
    CHECK_FALSE(icons.CheckTurn(none).has_value());
    FakeGame g;
    SetUp(g, 0);     // (a map screen, no pack: no Pa_CoopMapIcon_00)
    CHECK_FALSE(icons.CheckTurn(g).has_value());
    CHECK(M::TurnPlace("68", std::nullopt) == 0x68);   // LICHII_COOP_MAP_TURN_AT=68
    CHECK(M::TurnPlace("0", std::optional<bool>(true)) == 0);   // TURN_AT=0: not turned, even when proven
}

TEST_CASE("map icons: a new layout at the same screen address (a load) forgets the old panes, no call into them") {
    FakeGame g;
    SetUp(g, 2);
    M::Icons icons;
    M::Frame f;
    f.marks = {At(2, 2020, 980, "Saria")};
    REQUIRE(icons.Step(g, f));
    const std::uint64_t old_copy = icons.copy(0);
    std::vector<std::uint64_t> old_panes;
    for (const auto& [key, pane] : g.panes) old_panes.push_back(pane);
    // the load: the screen's memory reused by the new screen, with a new layout and new panes
    SetUp(g, 2, 0xa0400000);
    g.touched.clear();
    REQUIRE(icons.Step(g, f));
    CHECK(icons.copy(0) != old_copy);
    for (const std::uint64_t t : g.touched) {
        CHECK(std::find(old_panes.begin(), old_panes.end(), t) == old_panes.end());
    }
    // Forget (the glue calls it at a load) drops everything with no game call
    g.touched.clear();
    icons.Forget();
    CHECK(icons.shown() == 0);
    CHECK(g.touched.empty());
}

// A layout object at `at` named `name` as LayoutName reads it (layout+0xf8 -> resource, +0x18 -> the name).
static void NamedLayout(FakeGame& g, std::uint64_t at, const std::string& name) {
    const std::uint64_t res = g.next += 0x1000, text = g.next += 0x1000;
    g.Write(text, name.c_str(), name.size() + 1);
    g.Put<std::uint64_t>(res + 0x18, text);
    g.Put<std::uint64_t>(at + 0xf8, res);
}

TEST_CASE("map icons: the turn probe reads the game's own arrows fresh, solo, with nothing shown, written or kept") {
    FakeGame g;
    SetUp(g, 0);   // (no pack copies needed: the probe reads the game's own Pa_MapIcon_00)
    // the template part's arrow: words +0x60.. = 0, 1, 2, ...
    const std::uint64_t table = g.tables[kLayout];
    std::uint64_t icon = 0, player = 0, name_at = 0;
    g.Read(table + 0x130, &icon, 8);   // (no copies: the parts list holds Pa_MapIcon_00 only, its own Pa_Player_00)
    g.Read(icon + 0x148, &name_at, 8);
    REQUIRE(g.Str(name_at) == "Pa_MapIcon_00");
    g.Read(icon + 0x130, &player, 8);
    const std::uint64_t turn = g.panes[{player, "N_PlayerRotate_00"}];
    REQUIRE(turn != 0);
    for (int i = 0; i < 8; ++i) g.Put<float>(turn + 0x60 + 4 * i, static_cast<float>(i));
    // one run-time copy held by the screen: a part object whose layout (+0x40) is a PaMapIcon_00, holding a part
    // object whose layout is a PaMapIconPlayer_00 with its own N_PlayerRotate_00 (+0x68 = 1.5)
    const std::uint64_t run = 0xb0000000, run_player = 0xb0010000;
    NamedLayout(g, run + 0x40, "PaMapIcon_00");
    NamedLayout(g, run_player + 0x40, "PaMapIconPlayer_00");
    g.Put<std::uint64_t>(run + 0x200, run_player);
    g.Put<std::uint64_t>(kScreen + 0x100, run);
    const std::uint64_t run_turn = g.Pane(run_player + 0x40, "N_PlayerRotate_00");
    g.Put<float>(run_turn + 0x68, 1.5f);
    g.Put<float>(run_turn + 0x28, 0.5f);    // probe v2: the copy's global matrix m[0], m[1] (a turned arrow)
    g.Put<float>(run_turn + 0x2c, -0.25f);
    g.Put<float>(run_turn + 0xbc, 9.0f);    // the last raw word
    M::Icons icons;
    const M::State st = icons.ProbeArrow(g);
    CHECK(st.probe);
    CHECK(st.table);
    CHECK(st.game_arrow);
    CHECK(st.game_arrow_words[2] == doctest::Approx(2.0f));
    REQUIRE(st.run_arrow_words.size() == 1);
    CHECK(st.run_arrow_words[0][2] == doctest::Approx(1.5f));
    // probe v2: raw +0x28..+0xbc, [0] the template's, [1] the copy's; +0x60 is raw index 14
    REQUIRE(st.arrow_raw.size() == 2);
    CHECK(st.arrow_raw[0][14 + 2] == doctest::Approx(2.0f));
    CHECK(st.arrow_raw[1][0] == doctest::Approx(0.5f));
    CHECK(st.arrow_raw[1][1] == doctest::Approx(-0.25f));
    CHECK(st.arrow_raw[1][16] == doctest::Approx(1.5f));
    CHECK(st.arrow_raw[1][M::State::kRawWords - 1] == doctest::Approx(9.0f));
    CHECK(st.shown.empty());
    CHECK(g.touched.empty());
    CHECK(g.texts.empty());
    CHECK_FALSE(icons.Up());
    CHECK(icons.shown() == 0);
    const std::string js = M::Json(st);
    CHECK(js.find("\"probe\":true") != std::string::npos);
    CHECK(js.find("\"run_arrow_words\":[[0.0000,0.0000,1.5000,") != std::string::npos);
    CHECK(js.find("\"arrow_raw\":[[") != std::string::npos);
    CHECK(js.find(",[0.5000,-0.2500,") != std::string::npos);
    // no map screen: says so, reads nothing more
    g.Put<std::uint64_t>(kScreen, 0);
    CHECK(icons.ProbeArrow(g).why == "probe: no map screen");
}

namespace {

// The game's layout computing a pane (map-icons-0121): its flags' shown bit, its alpha with its parents' and its
// global matrix (unscaled, at x, y), as Icons::CheckDrawn reads them.
void Computed(FakeGame& g, std::uint64_t pane, float x, float y, bool shown = true, float alpha = 1.0f) {
    g.Put<std::uint32_t>(pane + T::addr::kPaneFlags, shown ? 1u : 0u);
    g.Put<float>(pane + M::kPaneGlobalAlpha, alpha);
    const float m[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, x, y, 0};
    g.Write(pane + M::kPaneMatrix, m, sizeof m);
}

}  // namespace

TEST_CASE("map icons: the overlay's arrows stay until the game is seen drawing a copy, then for the boot") {
    FakeGame g;
    SetUp(g, 1);
    M::Icons icons;
    M::Frame f;
    f.marks = {At(2, 2020, 980, "Saria")};   // (the clip at the identity: the copy's spot is (100, 100))
    REQUIRE(icons.Step(g, f));
    CHECK(icons.Up());
    CHECK_FALSE(icons.Drawn());   // (found and shown is not drawn: rc1's zero icons)
    const std::uint64_t c0 = icons.copy(0), arrow = g.copy_turns.at(0);
    REQUIRE(arrow != 0);
    for (int i = 0; i < M::kDrawnChecks; ++i) {
        CHECK_FALSE(icons.Drawn());
        Computed(g, c0, 100, 100);
        Computed(g, arrow, 100, 100);
        REQUIRE(icons.Step(g, f));
    }
    CHECK(icons.Drawn());
    CHECK(icons.DrawWhy().empty());
    icons.Forget();   // (a load: the proof stays)
    CHECK(icons.Drawn());
}

TEST_CASE("map icons: a copy the game never computes, hides again or computes elsewhere is not drawn, and says so") {
    struct Case {
        const char* what;
        bool calc, shown;
        float x, alpha;
        const char* said;
    };
    for (const Case k : {Case{"never computed", false, true, 100, 1, "not drawn: shown 1 alpha 0.00"},   // (shown bit set by the show call)
                         Case{"hidden again", true, false, 100, 1, "not drawn: shown 0 alpha 1.00"},
                         Case{"faded out", true, true, 100, 0, "not drawn: shown 1 alpha 0.00"},
                         Case{"in another frame", true, true, 2020, 1, "at (2020.0, 100.0) for (100.0, 100.0)"}}) {
        CAPTURE(k.what);
        FakeGame g;
        SetUp(g, 1);
        M::Icons icons;
        M::Frame f;
        f.marks = {At(2, 2020, 980, "Saria")};
        REQUIRE(icons.Step(g, f));
        const std::uint64_t c0 = icons.copy(0), arrow = g.copy_turns.at(0);
        REQUIRE(arrow != 0);
        for (int i = 0; i < M::kDrawnGiveUp + 1; ++i) {
            if (k.calc) {
                Computed(g, c0, k.x, 100, k.shown, k.alpha);
                Computed(g, arrow, k.x, 100, k.shown, k.alpha);
            }
            REQUIRE(icons.Step(g, f));
        }
        CHECK_FALSE(icons.Drawn());
        CHECK(icons.DrawWhy().find("Pa_CoopMapIcon_00") != std::string::npos);
        CHECK(icons.DrawWhy().find(k.said) != std::string::npos);
        CHECK(icons.why().empty());   // (the copy itself was shown and moved: Step's own reason stays empty)
    }
}

TEST_CASE("map icons: a copy that cannot be moved is said, not a silent zero icons") {
    FakeGame g;
    SetUp(g, 1);
    M::Icons icons;
    M::Frame f;
    f.marks = {At(2, 2020, 980, "Saria")};
    REQUIRE(icons.Step(g, f));   // (finds copy 0)
    icons.HideAll(g);
    g.Put<std::uint32_t>(icons.copy(0) + T::addr::kPaneFlags, 1u << 8);   // (a pane the game's mover places another way)
    f.marks = {At(2, 1000, 500, "Saria")};
    REQUIRE(icons.Step(g, f));
    CHECK(icons.shown() == 0);
    CHECK(icons.why().find("Pa_CoopMapIcon_00: not moved (flags 0x100)") != std::string::npos);
}

TEST_CASE("map icons: a shown copy's parts are opened (the icon's, the arrow's, the label's), once, as the game's own") {
    FakeGame g;
    SetUp(g, 2);
    M::Icons icons;
    M::Frame f;
    f.marks = {At(2, 2020, 980, "Saria")};
    REQUIRE(icons.Step(g, f));
    REQUIRE(g.opened.size() == 3);   // (copy 1 unused: not opened)
    for (const std::uint64_t part : g.opened) CHECK(part >= 0xc0000000);
    REQUIRE(icons.Step(g, f));
    CHECK(g.opened.size() == 3);     // (open now: not opened again)
    // a part the game left open is not opened again either; a new screen (a load) has closed ones again
    icons.Forget();
    SetUp(g, 1, kLayout + 0x10000);
    REQUIRE(icons.Step(g, f));
    CHECK(g.opened.size() == 6);
}

TEST_CASE("map icons: the arrow turns by the part's own PlayerRotate animation, the frame a turn's share of its last") {
    CHECK(M::RotateFrame(0.0f, 100) == doctest::Approx(0.0f));
    CHECK(M::RotateFrame(1.5707963f, 100) == doctest::Approx(25.0f));
    CHECK(M::RotateFrame(-1.5707963f, 100) == doctest::Approx(75.0f));
    CHECK(M::RotateFrame(6.2831853f, 100) < 0.01f);
    CHECK(M::RotateFrame(1.0f, 0) == 0.0f);
    FakeGame g;
    SetUp(g, 1);
    M::Icons icons;
    icons.TurnAt(M::kTurnMarkAt);
    M::Frame f;
    M::Mark m = At(2, 2020, 980, "Saria");
    m.angle = 0.0f;   // (facing right on the screen: a quarter turn clockwise from up)
    f.marks = {m};
    REQUIRE(icons.Step(g, f));
    REQUIRE(g.anims.count("Pa_CoopMapIcon_00/Pa_Player_00/PlayerRotate") == 1);
    REQUIRE(g.stops.size() == 1);
    CHECK(g.stops[0].first == g.anims["Pa_CoopMapIcon_00/Pa_Player_00/PlayerRotate"]);
    CHECK(g.stops[0].second == doctest::Approx(75.0f));
    float word = 0;   // (no pane word written: the animation would write over it)
    g.Read(g.copy_turns.at(0) + M::kTurnMarkAt, &word, sizeof word);
    CHECK(word == 0.0f);
    REQUIRE(icons.Step(g, f));
    CHECK(g.stops.size() == 1);   // (same frame: not set again)
    f.marks[0].angle = 1.5707963f;   // (facing down: a half turn)
    REQUIRE(icons.Step(g, f));
    REQUIRE(g.stops.size() == 2);
    CHECK(g.stops[1].second == doctest::Approx(50.0f));
}

TEST_CASE("map icons: row 383, a matrix's scale and a copy's scale for kOtherScale of the game's own arrow") {
    const float id[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    CHECK(*M::MatrixScale(id) == doctest::Approx(1.0f));
    const float turned[12] = {0, 2, 0, -2, 0, 0, 0, 0, 1, 50, 60, 0};   // (2 x, a quarter turn, moved)
    CHECK(*M::MatrixScale(turned) == doctest::Approx(2.0f));
    const float zero[12] = {};
    CHECK_FALSE(M::MatrixScale(zero).has_value());
    const float bad[12] = {NAN, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    CHECK_FALSE(M::MatrixScale(bad).has_value());
    // the map zoomed 3 x (the clip), the game's arrow drawn at 0.6: a copy's pane at 0.75 x 0.6 / 3
    CHECK(*M::CopyScale(3.0f, 1.0f, 0.6f) == doctest::Approx(0.15f));
    CHECK(*M::CopyScale(1.0f, 0.5f, 1.0f) == doctest::Approx(1.5f));   // (the arrow's own 0.5 under the pane)
    CHECK(*M::CopyScale(0.001f, 1.0f, 1.0f) == M::kMaxScale);
    CHECK(*M::CopyScale(1000.0f, 1.0f, 1.0f) == M::kMinScale);
    CHECK_FALSE(M::CopyScale(0.0f, 1.0f, 1.0f).has_value());
    CHECK_FALSE(M::CopyScale(1.0f, -1.0f, 1.0f).has_value());
    CHECK_FALSE(M::CopyScale(1.0f, 1.0f, NAN).has_value());
    CHECK(M::kOtherScale < 1.0f);   // (smaller than the own player's arrow)
}

namespace {
// The game's own arrow drawn: its icon pane, N_Player_00 and arrow shown, lit, its global matrix at `scale`.
void GameArrowDrawn(FakeGame& g, float scale) {
    const std::uint64_t part = g.panes.at({g.tables.at(kLayout), "Pa_MapIcon_00"});
    const std::uint64_t holder = g.Pane(g.game_icon, "N_Player_00");
    for (const std::uint64_t p : {part, holder, g.game_arrow}) g.Put<std::uint32_t>(p + T::addr::kPaneFlags, 1u);
    g.Put<float>(g.game_arrow + M::kPaneGlobalAlpha, 1.0f);
    const float m[12] = {scale, 0, 0, 0, scale, 0, 0, 0, 1, 10, 20, 0};
    g.Write(g.game_arrow + M::kPaneMatrix, m, sizeof m);
}
// The view cone pane of copy `i`'s arrow part (made here: SetUp makes none).
std::uint64_t ConeOf(FakeGame& g, std::size_t i) {
    for (const auto& [key, pane] : g.panes) {
        if (pane == g.copy_turns.at(i)) return g.Pane(key.first, M::kOwnOnlyPane);
    }
    return 0;
}
float ScaleAt(FakeGame& g, std::uint64_t pane, int k = 0) {
    float v[2] = {};
    g.Read(pane + M::kPaneScaleAt, v, sizeof v);
    return v[k];
}
}  // namespace

TEST_CASE("map icons: row 383, with the pack's scale mark the copies are drawn 0.75 of the game's arrow, no view cone") {
    FakeGame g;
    SetUp(g, 2);
    const float clip2[12] = {2, 0, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0};   // (the map zoomed 2 x)
    g.Write(g.panes.at({kLayout, M::kClipPane}) + M::kPaneMatrix, clip2, sizeof clip2);
    g.Put<std::uint32_t>(CopyZero(g) + M::kPaneScaleAt, M::kScaleMarkBits);   // (map_icons.py SCALE_MARK_BITS)
    g.Put<float>(CopyZero(g) + M::kPaneScaleAt + 4, 1.0f);
    const std::uint64_t cone0 = ConeOf(g, 0), cone1 = ConeOf(g, 1);
    GameArrowDrawn(g, 0.8f);
    M::Icons icons;
    M::Frame f;
    f.marks = {At(2, 2020, 980, "Saria"), At(3, 1700, 900, "Mido")};
    REQUIRE(icons.Step(g, f));
    REQUIRE(icons.ScaleProven() == std::optional<bool>(true));
    CHECK(icons.ScaleNote().find("scaled") != std::string::npos);
    // 0.75 x 0.8 / 2 (the zoom), both words, both copies; the cone of each copy hidden
    for (std::size_t i = 0; i < 2; ++i) {
        CHECK(ScaleAt(g, icons.copy(i)) == doctest::Approx(0.3f));
        CHECK(ScaleAt(g, icons.copy(i), 1) == doctest::Approx(0.3f));
    }
    CHECK(g.shown.at(cone0) == 0);
    CHECK(g.shown.at(cone1) == 0);
    // the game computes the arrow at that scale x its own 0.5 under the pane: the next measure brings it to 0.6
    for (int step = 0; step < 3; ++step) {
        for (std::size_t i = 0; i < 2; ++i) {
            const float s = 2.0f * ScaleAt(g, icons.copy(i)) * 0.5f;
            const float a[12] = {s, 0, 0, 0, s, 0, 0, 0, 1, 0, 0, 0};
            g.Write(g.copy_turns.at(i) + M::kPaneMatrix, a, sizeof a);
            g.Put<float>(g.copy_turns.at(i) + M::kPaneGlobalAlpha, 1.0f);
        }
        REQUIRE(icons.Step(g, f));
    }
    CHECK(ScaleAt(g, icons.copy(0)) == doctest::Approx(0.6f));
    // the map zoomed out to 1 x: the copies follow at once (the game's arrow keeps its size on the screen). The game
    // computes the clip and the arrows in one pass: both read from that pass.
    const float clip1[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    g.Write(g.panes.at({kLayout, M::kClipPane}) + M::kPaneMatrix, clip1, sizeof clip1);
    for (std::size_t i = 0; i < 2; ++i) {
        const float s = 1.0f * ScaleAt(g, icons.copy(i)) * 0.5f;
        const float a[12] = {s, 0, 0, 0, s, 0, 0, 0, 1, 0, 0, 0};
        g.Write(g.copy_turns.at(i) + M::kPaneMatrix, a, sizeof a);
    }
    REQUIRE(icons.Step(g, f));
    CHECK(ScaleAt(g, icons.copy(1)) == doctest::Approx(1.2f));
    // the game's arrow gone (Link on another floor): the last size seen stays
    g.Put<std::uint32_t>(g.game_arrow + T::addr::kPaneFlags, 0u);
    REQUIRE(icons.Step(g, f));
    CHECK(ScaleAt(g, icons.copy(1)) == doctest::Approx(1.2f));
}

TEST_CASE("map icons: row 383, no scale mark (an old pack) leaves every copy at the pack's scale") {
    FakeGame g;
    SetUp(g, 1);
    g.Put<float>(CopyZero(g) + M::kPaneScaleAt, 1.0f);
    g.Put<float>(CopyZero(g) + M::kPaneScaleAt + 4, 1.0f);
    GameArrowDrawn(g, 0.8f);
    M::Icons icons;
    M::Frame f;
    f.marks = {At(2, 2020, 980, "Saria")};
    REQUIRE(icons.Step(g, f));
    REQUIRE(icons.ScaleProven() == std::optional<bool>(false));
    CHECK(icons.ScaleNote().find("not proven") != std::string::npos);
    REQUIRE(icons.Step(g, f));
    CHECK(ScaleAt(g, icons.copy(0)) == 1.0f);
    CHECK(ScaleAt(g, icons.copy(0), 1) == 1.0f);
}

TEST_CASE("map icons: row 383, a scale proof is per screen: a new screen without the mark gets no scale written") {
    FakeGame g;
    SetUp(g, 1);
    g.Put<std::uint32_t>(CopyZero(g) + M::kPaneScaleAt, M::kScaleMarkBits);
    GameArrowDrawn(g, 0.8f);
    M::Icons icons;
    M::Frame f;
    f.marks = {At(2, 2020, 980, "Saria")};
    REQUIRE(icons.Step(g, f));
    CHECK(ScaleAt(g, icons.copy(0)) == doctest::Approx(0.6f));   // (0.75 x 0.8, the clip at 1)
    // a load: the layout read again, this time with no mark (another pack's pane): the boot's proof writes nothing
    icons.Forget();
    g.Put<float>(CopyZero(g) + M::kPaneScaleAt, 1.0f);
    REQUIRE(icons.Step(g, f));
    CHECK(icons.ScaleProven() == std::optional<bool>(true));
    CHECK(ScaleAt(g, icons.copy(0)) == 1.0f);
    REQUIRE(icons.Step(g, f));
    CHECK(ScaleAt(g, icons.copy(0)) == 1.0f);
    // the next screen shows the mark again: proven there, scaled there
    icons.Forget();
    g.Put<std::uint32_t>(CopyZero(g) + M::kPaneScaleAt, M::kScaleMarkBits);
    REQUIRE(icons.Step(g, f));
    CHECK(ScaleAt(g, icons.copy(0)) == doctest::Approx(0.6f));
}

TEST_CASE("map icons: row 468, a copy shown before a scene load and not planned after it is hidden") {
    // The map screen and its panes may live through a load; Forget drops which copies were shown with no game call,
    // so a copy shown before and not placed after kept its last state (its old place) on the map.
    FakeGame g;
    SetUp(g, M::kCopies);
    M::Icons icons;
    M::Frame f;
    f.marks = {At(2, 2020, 980, "Saria"), At(3, 1000, 500, "Mido")};
    REQUIRE(icons.Step(g, f));
    const std::uint64_t c0 = icons.copy(0), c1 = icons.copy(1);
    REQUIRE(g.shown[c0] == 1);
    REQUIRE(g.shown[c1] == 1);
    // The load (as coop_hookshot.cpp's MapIcons: Forget while it loads), the same screen and layout found after it.
    CoopNativeUi::SetSceneLoading(true);
    icons.Forget();
    CHECK_FALSE(icons.Settled());   // (the steps keep coming, also with nobody on the map)
    icons.Step(g, f);
    CoopNativeUi::SetSceneLoading(false);
    CoopNativeUi::SetRunningScreens(std::vector<std::uint64_t>{}, true);
    f.marks.pop_back();
    REQUIRE(icons.Step(g, f));
    CHECK(icons.shown() == 1);
    CHECK(OwnAlpha(g, c1) == 0.0f);   // (row 379: faded first)
    REQUIRE(icons.Step(g, f));
    CHECK(g.shown[c0] == 1);
    CHECK(g.shown[c1] == 0);
    CHECK(OwnAlpha(g, c1) == 1.0f);
    CHECK(icons.Settled());
    CHECK(g.hidden_lit == 0);
    // Nobody on the map after another load: the copy left lit is hidden all the same.
    CoopNativeUi::SetSceneLoading(true);
    icons.Forget();
    CoopNativeUi::SetSceneLoading(false);
    CoopNativeUi::SetRunningScreens(std::vector<std::uint64_t>{}, true);
    f.marks.clear();
    for (int step = 0; step < 5 && !(icons.shown() == 0 && icons.Settled()); ++step) icons.Step(g, f);
    CHECK(g.shown[c0] == 0);
    CHECK(icons.Settled());
    CHECK(g.hidden_lit == 0);
}
