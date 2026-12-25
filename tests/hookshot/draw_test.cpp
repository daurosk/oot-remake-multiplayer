// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op over Hookshot's picture (hookshot/src/coop_draw.h): what is drawn,
// through a canvas that records the calls.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "coop_dbno_draw.h"
#include "coop_native_ui.h"
#include "coop_draw.h"
#include "coop_hud_layout.h"
#include "coop_map_page.h"
#include "coop_map_drawn.h"

namespace {

struct Call {
    std::string kind;
    float x = 0, y = 0, px = 0;  // an image: px is its width
    std::uint32_t rgba = 0;
    std::string text;            // an image: its id
    int font = 0;                // a text: the font it was drawn with
    float angle = 0;             // a turned image: radians clockwise
};

struct Canvas {
    std::vector<Call> calls;
    int font = 0;
    HosCoopDraw d{};

    Canvas(float w, float h) {
        d.width = w;
        d.height = h;
        d.user = this;
        d.rect = [](void* u, float x0, float y0, float, float, std::uint32_t rgba, float) {
            static_cast<Canvas*>(u)->calls.push_back({"rect", x0, y0, 0, rgba, {}});
        };
        d.circle = [](void* u, float x, float y, float r, std::uint32_t rgba, float) {
            static_cast<Canvas*>(u)->calls.push_back({"circle", x, y, r, rgba, {}});
        };
        d.triangle = [](void* u, float x0, float y0, float, float, float, float, std::uint32_t rgba) {
            static_cast<Canvas*>(u)->calls.push_back({"triangle", x0, y0, 0, rgba, {}});
        };
        d.text = [](void* u, float x, float y, float px, std::uint32_t rgba, const char* s) {
            auto* c = static_cast<Canvas*>(u);
            c->calls.push_back({"text", x, y, px, rgba, s, c->font});
        };
        d.text_width = [](void*, float px, const char* s) {
            return static_cast<float>(std::string(s).size()) * px * 0.5f;  // half the size per byte
        };
        // hos_coop_draw2's calls (the game look).
        d.font = [](void*, const char*) { return 0; };
        d.use_font = [](void* u, int id) { static_cast<Canvas*>(u)->font = id; };
        d.image = [](void*, int, int, const std::uint8_t*) { return 0; };
        d.draw_image = [](void* u, int id, float x0, float y0, float x1, float, std::uint32_t tint) {
            static_cast<Canvas*>(u)->calls.push_back({"image", x0, y0, x1 - x0, tint, std::to_string(id)});
        };
        // hos_coop_draw3's: a picture turned about its middle (recorded as an image, its box before the turn).
        d.draw_image_turned = [](void* u, int id, float cx, float cy, float hw, float, float radians, std::uint32_t tint) {
            static_cast<Canvas*>(u)->calls.push_back({"image", cx - hw, cy, 2 * hw, tint, std::to_string(id), 0, radians});
        };
    }

    std::vector<Call> Of(const std::string& kind) const {
        std::vector<Call> out;
        for (const auto& c : calls) {
            if (c.kind == kind) out.push_back(c);
        }
        return out;
    }
};

int AlphaOf(std::uint32_t rgba) {
    return static_cast<int>(rgba >> 24);
}

// The game look's ids, as Hookshot's calls would give them: fonts 1 and 2, hearts 11 (empty) to 15 (full).
CoopDraw::Look GameLook() {
    CoopDraw::Look l;
    l.regular = 1;
    l.medium = 2;
    l.hearts = {11, 12, 13, 14, 15};
    return l;
}

}  // namespace

TEST_CASE("hookshot map page: Game Over is UIGameOverScreen opening, open or closing (A253)") {
    using CoopMapPage::GameOverShows;
    CHECK_FALSE(GameOverShows(CoopMapPage::kGameOverVtable, 0));
    for (const int state : {1, 2, 3}) CHECK(GameOverShows(CoopMapPage::kGameOverVtable, state));
    CHECK_FALSE(GameOverShows(CoopMapPage::kShortCutVtable, 2));
}

TEST_CASE("hookshot map page: the quick-switch item menu is UIShortCutScreen opening or open (row 164 follow-up)") {
    using CoopMapPage::ShortCutShows;
    CHECK(CoopMapPage::kShortCutVtable == 0x84c0d430ull - 0x80020000ull);  // docs/game-ui.md, main at 0x80020000
    CHECK(ShortCutShows(CoopMapPage::kShortCutVtable, 1));   // opening
    CHECK(ShortCutShows(CoopMapPage::kShortCutVtable, 2));   // open
    CHECK_FALSE(ShortCutShows(CoopMapPage::kShortCutVtable, 0));  // closed
    CHECK_FALSE(ShortCutShows(CoopMapPage::kShortCutVtable, 3));  // closing: the world runs again
    CHECK_FALSE(ShortCutShows(0x4be4a18, 2));  // UIChallengeMenuScreen (Threads of Time), the other N_SlideList_00
    CHECK_FALSE(ShortCutShows(0x4be8300, 2));  // the HUD (UIMapMenuScreen): runs every frame in play
    CoopMapPage::Menu older;  // an exe whose patch 0018 does not say the running screens: not known
    CHECK_FALSE(older.screens_known);
}

TEST_CASE("hookshot map page: a screen the game has just freed is dropped, though it ran in the last 100 ms (issue 340)") {
    constexpr std::uint64_t main = 0x80020000ull, global = 0x5000, manager = 0x6000, list = 0x7000;
    constexpr std::uint64_t hud = 0x100, panel = 0x200, status = 0x300, freed = 0x400;
    std::map<std::uint64_t, std::uint64_t> memory{
        {main + CoopNativeTags::addr::kUiManagerGot, global}, {global, manager},
        {manager + CoopNativeTags::addr::kUiCount, 0xabcd00000004ull},   // (a u32: what is after it does not count)
        {manager + CoopNativeTags::addr::kUiScreens, list},
        {list, hud}, {list + 8, 0}, {list + 16, status}, {list + 24, panel}};
    const auto read = [&](std::uint64_t a) { return memory.count(a) ? memory[a] : 0; };
    CoopMapPage::Menu play;
    play.hud_screen = hud, play.panel_screen = panel;
    play.screens_known = true, play.screen_count = 4, play.screens = {freed, hud, status, panel};

    CoopMapPage::Menu now = play;
    CoopMapPage::KeepListed(now, main, read);
    CHECK(now.hud_screen == hud);
    CHECK(now.panel_screen == panel);
    CHECK(now.screen_count == 3);
    CHECK(now.Runs(status));
    CHECK_FALSE(now.Runs(freed));

    memory[list + 24] = 0;   // the panel is freed too
    now = play;
    CoopMapPage::KeepListed(now, main, read);
    CHECK(now.panel_screen == 0);
    CHECK_FALSE(now.Runs(panel));
    CHECK(now.hud_screen == hud);

    memory[global] = 0;   // no list to read: nothing is looked in
    now = play;
    CoopMapPage::KeepListed(now, main, read);
    CHECK(now.hud_screen == 0);
    CHECK(now.screen_count == 0);
}

TEST_CASE("hookshot map page: no pane lookup on a screen the game has dropped (issue 340: quit to the title, Continue)") {
    using CoopMapPage::HudSearchDue;
    using CoopMapPage::PanelSearchDue;
    constexpr std::uint64_t main = 0x80020000ull;
    CHECK(CoopMapPage::kHudVtable == 0x84c08300ull - main);     // patch 0018's HUD_SCREEN_VTABLE
    CHECK(CoopMapPage::kPanelVtable == 0x84c08aa0ull - main);   // and PANEL_FRAME_VTABLE
    constexpr std::uint64_t hud = 0x7e4c35c0, panel = 0x7e9d35a8;
    std::map<std::uint64_t, std::uint64_t> memory{
        {hud, main + CoopMapPage::kHudVtable}, {hud + CoopMapPage::kScreenLayout, 0x7e4c59c0},
        {panel, main + CoopMapPage::kPanelVtable}, {panel + CoopMapPage::kScreenLayout, 0x7e9d3960}};
    const auto read = [&](std::uint64_t a) { return memory.count(a) ? memory[a] : 0; };

    CoopMapPage::Menu play;  // in play, the panel open: both run
    play.hud_screen = hud, play.panel_screen = panel, play.hud_ran_ns_ago = 16'000'000;
    play.screens_known = true, play.screen_count = 2, play.screens = {hud, panel};
    CoopScreen::ScreenInstance at_hud, at_panel;
    CHECK(HudSearchDue(at_hud, play, main, 1000, read));
    CHECK(PanelSearchDue(at_panel, play, main, 1000, read));
    CHECK_FALSE(HudSearchDue(at_hud, play, main, 1033, read));  // the same one: searched once
    CHECK_FALSE(PanelSearchDue(at_panel, play, main, 1033, read));

    // The title, then Continue: patch 0018 still says both addresses, neither runs, and the load writes over the memory.
    CoopMapPage::Menu loading;
    loading.hud_screen = hud, loading.panel_screen = panel, loading.hud_ran_ns_ago = 60'000'000'000;
    loading.screens_known = true;
    memory[hud + CoopMapPage::kScreenLayout] = 0xffffffffffffffffull;
    memory[panel + CoopMapPage::kScreenLayout] = 0xffffffffffffffffull;
    CHECK_FALSE(HudSearchDue(at_hud, loading, main, 61'000, read));
    CHECK_FALSE(PanelSearchDue(at_panel, loading, main, 61'000, read));

    // Another screen made at the old address runs (patch 0018 keeps calling the address the HUD's): not a HUD, not asked.
    memory[hud] = main + 0x4be4a18, memory[panel] = main + 0x4be4a18;
    CHECK_FALSE(HudSearchDue(at_hud, play, main, 62'000, read));
    CHECK_FALSE(PanelSearchDue(at_panel, play, main, 62'000, read));

    // The game's new screens, at the same two addresses with the same layout addresses: searched again.
    memory[hud] = main + CoopMapPage::kHudVtable, memory[hud + CoopMapPage::kScreenLayout] = 0x7e4c59c0;
    memory[panel] = main + CoopMapPage::kPanelVtable, memory[panel + CoopMapPage::kScreenLayout] = 0x7e9d3960;
    CHECK(HudSearchDue(at_hud, play, main, 63'000, read));
    CHECK(PanelSearchDue(at_panel, play, main, 63'000, read));

    CoopMapPage::Menu older;  // an exe whose patch 0018 says neither: nothing is called on a screen
    older.hud_screen = hud, older.panel_screen = panel;
    CoopScreen::ScreenInstance fresh_hud, fresh_panel;
    CHECK_FALSE(HudSearchDue(fresh_hud, older, main, 64'000, read));
    CHECK_FALSE(PanelSearchDue(fresh_panel, older, main, 64'000, read));
}

TEST_CASE("hookshot draw: IM_COL32 layout") {
    CHECK(CoopDraw::Rgba(0x11, 0x22, 0x33, 0x44) == 0x44332211u);
}

TEST_CASE("hookshot draw: chat lines show 8 s, fade in 1 s, then go") {
    using CoopHook::ChatLine;
    const auto shown = CoopDraw::ShownChat({ChatLine{"Saria: hi", false, 100}, ChatLine{"Mido joined", true, 8500},
                                            ChatLine{"old", false, 9000}, ChatLine{"older", false, 20000}});
    REQUIRE(shown.size() == 2);
    CHECK(shown[0].text == "Saria: hi");
    CHECK(shown[0].alpha == doctest::Approx(1.0f));
    CHECK(shown[1].notice);
    CHECK(shown[1].alpha == doctest::Approx(0.5f));
    CoopDraw::Scene s;
    CHECK_FALSE(CoopDraw::Wanted(s));
    s.markers = CoopHook::Markers{640, 360, {}};
    CHECK_FALSE(CoopDraw::Wanted(s));
    s.chat = shown;
    CHECK(CoopDraw::Wanted(s));
}

TEST_CASE("hookshot draw: chat at the bottom left, oldest first, long lines wrapped") {
    Canvas c(1280, 720);
    CoopDraw::Scene s;
    s.chat = {{"Saria: hi", false, 1.0f}, {"Mido joined", true, 0.5f}, {std::string(300, 'x'), false, 1.0f}};
    CoopDraw::Draw(c.d, s);
    const auto texts = c.Of("text");
    // A line longer than the room takes rows of its own (it used to end at "..." and
    // the rest was never drawn: the difficulty notice lost its end that way).
    REQUIRE(texts.size() > 3);
    CHECK(texts[0].text == "Saria: hi");
    CHECK(texts[0].x == doctest::Approx(16.0f));
    CHECK(texts[0].y < texts[1].y);
    CHECK(texts[texts.size() - 1].y + texts[texts.size() - 1].px < 720.0f - 16.0f + 1.0f);  // above the margin
    CHECK(AlphaOf(texts[1].rgba) == 127);                     // the notice, half faded
    CHECK(texts[1].rgba != texts[0].rgba);                    // notices in the highlight colour
    // Every row of the long line reads: no row is cut.
    for (std::size_t i = 1; i < texts.size(); ++i) {
        CHECK(texts[i].text.find("...") == std::string::npos);
    }
    std::string joined;
    for (std::size_t i = 2; i < texts.size(); ++i) {
        joined += texts[i].text;
    }
    CHECK(joined == std::string(300, 'x'));
    CHECK(c.Of("rect").empty());  // no box behind the rows (owner 2026-11-21: nothing drawn but text)
}

TEST_CASE("hookshot draw: a long notice breaks after a space, and the space is not drawn") {
    Canvas c(1280, 720);
    CoopDraw::Scene s;
    std::string words;
    for (int i = 0; i < 60; ++i) {
        words += (i == 0 ? "" : " ") + std::string("word");
    }
    s.chat = {{words, true, 1.0f}};
    CoopDraw::Draw(c.d, s);
    const auto texts = c.Of("text");
    REQUIRE(texts.size() > 1);
    std::size_t letters = 0;
    for (const auto& t : texts) {
        // a row ends at a word: its backing is no wider than its text
        CHECK(t.text.back() != ' ');
        CHECK(t.text.front() != ' ');
        letters += t.text.size() - static_cast<std::size_t>(std::count(t.text.begin(), t.text.end(), ' '));
    }
    CHECK(letters == 60 * 4);   // no word lost
}

TEST_CASE("hookshot draw: a chat line in Chinese wraps between characters") {
    // Chinese has no spaces to break at, so a row breaks where the next character
    // would pass the room (the difficulty notice is ~70 characters wide).
    Canvas c(1280, 720);
    CoopDraw::Scene s;
    const std::string notice =
        "难度：自动（1 名玩家）：生命 100%，伤害 100%，敌人 100%；Boss：生命 100%，伤害 100%";
    s.chat = {{notice, true, 1.0f}};
    CoopDraw::Draw(c.d, s);
    const auto texts = c.Of("text");
    REQUIRE(texts.size() >= 2);
    std::string joined;
    for (const auto& t : texts) {
        CHECK(t.text.find("...") == std::string::npos);
        // a row ends on a whole character, not in the middle of one: each lead
        // byte's sequence ends inside the row
        bool whole = true;
        for (std::size_t i = 0; i < t.text.size();) {
            const unsigned char b = static_cast<unsigned char>(t.text[i]);
            const std::size_t n = b < 0x80 ? 1 : (b & 0xE0) == 0xC0 ? 2 : (b & 0xF0) == 0xE0 ? 3 : 4;
            whole = whole && i + n <= t.text.size();
            i += n;
        }
        CHECK(whole);
        // a row broken at a space does not draw that space
        CHECK(t.text.front() != ' ');
        CHECK(t.text.back() != ' ');
        joined += t.text;
    }
    // nothing lost, nothing repeated (only the spaces the rows broke at are not drawn)
    std::string bare = notice;
    bare.erase(std::remove(bare.begin(), bare.end(), ' '), bare.end());
    joined.erase(std::remove(joined.begin(), joined.end(), ' '), joined.end());
    CHECK(joined == bare);
}

TEST_CASE("hookshot draw: name tags scaled from the scene target to the picture") {
    // The scene target is 640x360, the window 1280x720: twice the size.
    CoopHook::Markers m{640, 360, {}};
    CoopHook::Marker head;
    head.x = 320;
    head.y = 180;
    head.tag = "Saria";
    head.tag_x = 320;
    head.tag_y = 150;
    head.tag_head = true;
    CoopHook::Marker dot = head;
    dot.tag_head = false;
    dot.size = 10;
    dot.tag = "";
    CoopHook::Marker edge = head;
    edge.edge = true;
    edge.tag = "Mido";
    CoopHook::Marker gone = head;
    gone.alpha = 0;
    m.items = {head, dot, edge, gone};
    Canvas c(1280, 720);
    CoopDraw::Scene s;
    s.markers = m;
    CoopDraw::Draw(c.d, s);
    // No drawn shapes (B3): no edge arrow, no dot; the edge player gets no text either (it is off screen).
    CHECK(c.Of("triangle").empty());
    CHECK(c.Of("circle").empty());
    const auto texts = c.Of("text");
    REQUIRE(texts.size() == 9);  // one tag: 8 outline copies + the fill
    const auto& fill = texts[8];
    CHECK(fill.text == "Saria");
    CHECK(fill.px == doctest::Approx(25.2f));  // 3.5% of 720
    // Centred on tag_x * 2, its bottom at tag_y * 2.
    CHECK(fill.x + 5 * fill.px * 0.5f / 2 == doctest::Approx(640.0f));
    CHECK(fill.y + fill.px == doctest::Approx(300.0f));
}

TEST_CASE("hookshot draw: a table without every function draws nothing") {
    Canvas c(1280, 720);
    c.d.triangle = nullptr;
    CoopDraw::Scene s;
    s.chat = {{"Saria: hi", false, 1.0f}};
    CoopDraw::Draw(c.d, s);
    CHECK(c.calls.empty());
}

TEST_CASE("hookshot draw: the player list while F6 is held, as the co-op window's") {
    CoopHook::PlayerRow me;
    me.number = 1;
    me.name = "Saria";
    me.self = true;
    me.state = "connected";
    me.ms = 42;
    me.scene = "KokiriForest_Child";
    CoopHook::PlayerRow other;
    other.number = 2;
    other.name = "Mido";
    other.state = "reconnecting";
    other.ms = 120;
    const auto cells = CoopDraw::PlayerCells({me, other});
    REQUIRE(cells.size() == 3);
    CHECK(cells[0] == std::vector<std::string>{"#", "Player", "State", "Ping", "Scene"});
    CHECK(cells[1] == std::vector<std::string>{"P1", "Saria (you)", "connected", "42 ms", "KokiriForest_Child"});
    CHECK(cells[2] == std::vector<std::string>{"P2", "Mido", "reconnecting", "~120 ms", "?"});

    Canvas c(1280, 720);
    CoopDraw::Scene s;
    s.players = std::vector<CoopHook::PlayerRow>{me, other};
    CHECK(CoopDraw::Wanted(s));
    CoopDraw::Draw(c.d, s);
    // Each cell outlined (eight dark copies, then the word): no box (ui-audit-01112 B5).
    const auto all = c.Of("text");
    REQUIRE(all.size() == 15 * 9);
    std::vector<Call> texts;
    for (std::size_t i = 8; i < all.size(); i += 9) {
        texts.push_back(all[i]);
    }
    CHECK(texts[0].text == "#");
    CHECK(texts[0].y > 720.0f / 6);              // below a sixth of the height
    CHECK(texts[10].rgba != texts[5].rgba);     // the reconnecting row is dim
    CHECK(c.Of("rect").empty());
    CHECK(c.Of("circle").empty());
}

TEST_CASE("hookshot draw: the F6 list fits a narrow picture and 16 players, smaller, never past an edge") {
    // 16 players with long names and places: the list as drawn stays inside the picture.
    std::vector<CoopHook::PlayerRow> rows;
    for (std::uint8_t n = 1; n <= 16; ++n) {
        CoopHook::PlayerRow r;
        r.number = n;
        r.name = "A rather long player name " + std::to_string(n);
        r.self = n == 1;
        r.state = "connected";
        r.ms = 100;
        r.scene = "Lost Woods, Sacred Forest Meadow";
        rows.push_back(r);
    }
    for (const auto& [w, h] : std::vector<std::pair<int, int>>{{1280, 720}, {640, 720}, {800, 1200}, {1920, 1080}}) {
        Canvas c(w, h);
        CoopDraw::Scene s;
        s.players = rows;
        CoopDraw::Draw(c.d, s);
        const auto texts = c.Of("text");
        REQUIRE_FALSE(texts.empty());
        for (const auto& t : texts) {
            const float tw = static_cast<float>(t.text.size()) * t.px * 0.5f;   // Canvas's text_width
            CHECK(t.x >= 0.0f);
            CHECK(t.x + tw <= static_cast<float>(w) + 0.5f);
            CHECK(t.y + t.px <= static_cast<float>(h) + 0.5f);
        }
        CHECK(c.Of("rect").empty());
    }
    // The pure fit: a list that fits keeps its size; one too wide shrinks to the room; never under the least size.
    const auto measure = [](float px) { return std::vector<float>{px * 10, px * 20}; };
    const auto fits = CoopDraw::PlayerListAt(1920, 1080, 180, 3, 20, 1.25f, measure);
    CHECK(fits.px == doctest::Approx(20.0f));
    const auto narrow = CoopDraw::PlayerListAt(600, 1080, 180, 3, 20, 1.25f, measure);
    CHECK(narrow.px < 20.0f);
    CHECK(narrow.width <= 600 - 2 * 16.0f + 0.5f);
    const auto tiny = CoopDraw::PlayerListAt(50, 60, 10, 16, 20, 1.25f, measure);
    CHECK(tiny.px == doctest::Approx(CoopDraw::kListLeastPx));
}

TEST_CASE("hookshot draw: the panel at the top left, and F7 turns it over on each press") {
    Canvas c(1280, 720);
    CoopDraw::Scene s;
    s.panel = std::vector<CoopHook::OverlayLine>{{"coop: connected", false}, {"P2 Mido: other scene", true}};
    CoopDraw::Draw(c.d, s);
    const auto texts = c.Of("text");
    REQUIRE(texts.size() == 2);
    CHECK(texts[0].x < 40.0f);
    CHECK(texts[0].y < 40.0f);
    CHECK(texts[1].rgba != texts[0].rgba);  // dim
    CoopDraw::Keys k;
    k.Update(false, true);
    CHECK(k.panel);
    k.Update(false, true);  // still held: no change
    CHECK(k.panel);
    k.Update(true, false);
    CHECK(k.list);
    CHECK(k.list_press);   // F6 went down: the - menu's Players view is asked once (coop_players_open.h)
    CHECK(k.panel);
    k.Update(true, false);
    CHECK(k.list);
    CHECK_FALSE(k.list_press);   // still held: not again
    k.Update(false, true);
    CHECK_FALSE(k.panel);
    CHECK_FALSE(k.list);
}

TEST_CASE("hookshot draw: game look name tags in the players' colours, over the game's shadow") {
    CoopHook::Markers m{640, 360, {}};
    CoopHook::Marker other;
    other.x = 320;
    other.y = 180;
    other.tag = "Saria";
    other.tag_x = 320;
    other.tag_y = 150;
    other.tag_head = true;
    CoopHook::Marker self = other;
    self.self = true;
    self.tag = "you";
    CoopHook::Marker edge = other;
    edge.edge = true;
    edge.tag = "P3";
    m.items = {other, self, edge};
    CoopDraw::Scene s;
    s.markers = m;
    s.colours["Saria"] = CoopDraw::Lifted(0xFF0000);
    CHECK(CoopDraw::Lifted(0xFF0000) == CoopDraw::Rgba(255, 89, 89, 255));  // 35% of the way to white
    Canvas c(1280, 720);
    CoopDraw::Draw(c.d, s, GameLook());
    const auto texts = c.Of("text");
    REQUIRE(texts.size() == 12);  // Saria and you; the edge player P3 gets nothing (B3: no arrows)
    CHECK(texts[5].text == "Saria");
    CHECK(texts[5].rgba == CoopDraw::Lifted(0xFF0000));
    CHECK(texts[5].font == 2);
    CHECK(texts[5].px == doctest::Approx(25.2f * 1.1f));  // the game's font a little bigger
    CHECK(texts[11].rgba == CoopDraw::Rgba(255, 210, 60, 255));  // yourself
    CHECK(c.Of("triangle").empty());
}

TEST_CASE("hookshot draw: game look chat, the name in its colour, no boxes, the box without a box") {
    CoopDraw::Scene s;
    s.chat = {{"Saria: hi", false, 1.0f}, {"Mido joined", true, 0.5f}};
    s.colours["Saria"] = CoopDraw::Lifted(0x00FF00);
    Canvas c(1280, 720);
    CoopDraw::Draw(c.d, s, GameLook());
    auto texts = c.Of("text");
    REQUIRE(texts.size() == 18);  // "Saria:", " hi", "Mido joined"
    CHECK(texts[5].text == "Saria:");
    CHECK(texts[5].rgba == CoopDraw::Lifted(0x00FF00));
    CHECK(texts[5].font == 1);
    CHECK(texts[5].x == doctest::Approx(40.0f));  // the HUD blocks' left edge (32) + the pad
    CHECK(texts[11].text == " hi");
    CHECK(texts[11].x > texts[5].x);
    CHECK(texts[11].rgba == CoopDraw::Rgba(255, 255, 255, 255));
    CHECK(texts[17].rgba == CoopDraw::Rgba(255, 206, 82, 127));  // a notice: the highlight colour, half faded
    CHECK(texts[17].px == doctest::Approx(23.0f));
    CHECK(c.Of("rect").empty());

    Canvas b(1280, 720);
    s.box = CoopDraw::ChatBoxView{"hello", true};
    CoopDraw::Draw(b.d, s, GameLook());
    texts = b.Of("text");
    REQUIRE(texts.size() == 24);
    CHECK(texts[5].text == "hello_");                           // the box first
    CHECK(texts[5].rgba == CoopDraw::Rgba(255, 122, 106, 255));  // refused: red text, no red frame
    CHECK(texts[23].y < texts[5].y);                            // the lines above it
    CHECK(b.Of("rect").empty());
}

TEST_CASE("hookshot draw: game look player list, no box, Place, the header highlighted") {
    CoopHook::PlayerRow me;
    me.number = 1;
    me.name = "Saria";
    me.self = true;
    me.state = "connected";
    me.scene = "Kokiri Forest";
    const auto cells = CoopDraw::PlayerCells({me}, true);
    CHECK(cells[0][4] == "Place");
    CHECK(cells[1][4] == "Kokiri Forest");
    CoopDraw::Scene s;
    s.players = std::vector<CoopHook::PlayerRow>{me};
    Canvas c(1280, 720);
    CoopDraw::Draw(c.d, s, GameLook());
    const auto texts = c.Of("text");
    REQUIRE(texts.size() == 60);  // ten cells, each with the game's shadow
    CHECK(texts[5].text == "#");
    CHECK(texts[5].rgba == CoopDraw::kHighlight);
    CHECK(texts[5].px == doctest::Approx(24.0f));
    CHECK(c.Of("rect").empty());
}

TEST_CASE("hookshot draw: no game look without every piece, or with an older Hookshot's table") {
    const auto look = GameLook();
    Canvas c(1280, 720);
    CHECK(CoopDraw::GameLook(c.d, look));
    CoopDraw::Look missing = look;
    missing.hearts[2] = 0;  // a heart picture that did not load
    CHECK_FALSE(CoopDraw::GameLook(c.d, missing));
    CHECK_FALSE(CoopDraw::GameLook(c.d, CoopDraw::Look{}));
    Canvas old(1280, 720);
    old.d.font = nullptr;
    old.d.use_font = nullptr;
    old.d.image = nullptr;
    old.d.draw_image = nullptr;
    CHECK_FALSE(CoopDraw::GameLook(old.d, look));
    CoopDraw::Scene s;
    s.chat = {{"Saria: hi", false, 1.0f}};
    CoopDraw::Draw(old.d, s, look);
    CHECK(old.Of("rect").empty());  // the plain look: no box behind the line either
    CHECK(old.Of("text").size() == 1);
}

TEST_CASE("hookshot draw: the chat box at the bottom left, the lines above it and unfaded") {
    using CoopHook::ChatLine;
    const auto all = CoopDraw::ShownChat({ChatLine{"old", false, 30000}, ChatLine{"new", false, 100}}, true);
    REQUIRE(all.size() == 2);  // the box is open: every kept line
    CHECK(all[0].alpha == doctest::Approx(1.0f));

    Canvas c(1280, 720);
    CoopDraw::Scene s;
    s.box = CoopDraw::ChatBoxView{"", false};
    CHECK(CoopDraw::Wanted(s));
    CoopDraw::Draw(c.d, s);
    auto texts = c.Of("text");
    REQUIRE(texts.size() == 1);
    CHECK(texts[0].text == CoopDraw::kChatPlaceholder);
    CHECK(AlphaOf(texts[0].rgba) == 160);

    Canvas t(1280, 720);
    s.box = CoopDraw::ChatBoxView{"hello", true};
    s.chat = all;
    CoopDraw::Draw(t.d, s);
    texts = t.Of("text");
    REQUIRE(texts.size() == 3);
    CHECK(texts[0].text == "hello_");               // the box (drawn first), with its caret
    CHECK(texts[2].text == "new");
    CHECK(texts[2].y + texts[2].px < texts[0].y);    // the lines above it
    CHECK(t.Of("rect").empty());                     // no box, no red frame, no line boxes: text only
    CHECK(texts[0].rgba == CoopDraw::Rgba(255, 122, 106, 255));  // refused: red text

    Canvas l(1280, 720);
    s.box = CoopDraw::ChatBoxView{std::string(300, 'y'), false};
    s.chat.clear();
    CoopDraw::Draw(l.d, s);
    const auto tail = l.Of("text")[0].text;
    CHECK(tail.substr(0, 3) == "...");               // the end shows, where the typing is
    CHECK(tail.substr(tail.size() - 2) == "y_");
}

TEST_CASE("hookshot draw: the item cheats panel at the top right, the chosen row marked") {
    Canvas c(1280, 720);
    CoopDraw::Scene s;
    CoopDraw::CheatsView v;
    v.filter = "boom";
    v.rows = {"IsGet.Item_Boomerang", "PouchData.Item_Boomerang.StockNum"};
    v.selected = 1;
    v.result = "gave PouchData.Item_Boomerang.StockNum";
    s.cheats = v;
    CHECK(CoopDraw::Wanted(s));
    CoopDraw::Draw(c.d, s);
    const auto texts = c.Of("text");
    REQUIRE(texts.size() == 6);  // title, find line, heading, two rows, result
    CHECK(texts[1].text == "Find: boom_");
    CHECK(texts[3].text == "IsGet.Item_Boomerang");
    CHECK(texts[0].x > 1280.0f - 16.0f - 560.0f * 15.84f / 14.0f);  // right-aligned at the margin
    CHECK(texts[0].x < 1280.0f - 600.0f);
    const auto rects = c.Of("rect");
    REQUIRE(rects.size() == 2);  // the panel and the chosen row
    CHECK(rects[1].y > texts[3].y);  // the second row is the chosen one
}

TEST_CASE("hookshot draw: the mouse finds the cheats panel's rows where they are drawn") {
    CoopDraw::CheatsView v;
    v.rows = {"IsGet.Item_Boomerang", "PouchData.Item_Boomerang.StockNum", "PlayerStatus.MaxLife"};
    v.selected = 0;
    Canvas c(1280, 720);
    CoopDraw::Scene s;
    s.cheats = v;
    CoopDraw::Draw(c.d, s);
    const auto texts = c.Of("text");
    REQUIRE(texts.size() == 6);  // title, find line, heading, three rows
    const auto box = CoopDraw::CheatsAt(1280, 720, v);
    CHECK(c.Of("rect")[0].x == doctest::Approx(box.left));
    for (std::size_t i = 0; i < 3; ++i) {
        const auto& row = texts[3 + i];
        CHECK(row.y == doctest::Approx(box.rows_top + static_cast<float>(i) * box.line));
        const auto hit = CoopDraw::CheatsRowAt(1280, 720, v, row.x + 10, row.y + row.px / 2);
        REQUIRE(hit);
        CHECK(*hit == i);
    }
    CHECK_FALSE(CoopDraw::CheatsRowAt(1280, 720, v, box.left - 5, texts[3].y + 5));  // left of the panel
    CHECK_FALSE(CoopDraw::CheatsRowAt(1280, 720, v, texts[3].x, texts[0].y + 5));   // the title
    CHECK_FALSE(CoopDraw::CheatsRowAt(1280, 720, v, texts[3].x, texts[5].y + box.line + 5));  // below the last row
}

TEST_CASE("hookshot draw: a title screen line, with or without the Minus button") {
    {
        Canvas c(1280, 720);
        CoopDraw::Scene s;
        s.title = CoopDraw::TitleView{"Loading Saria's save..."};   // (the host's save loading: no button)
        CHECK(CoopDraw::Wanted(s));
        CoopDraw::Draw(c.d, s, GameLook());
        bool said = false;
        for (const auto& t : c.Of("text")) {
            said |= t.text == "Loading Saria's save...";
        }
        CHECK(said);
        CHECK(c.Of("circle").empty());   // no button: nothing to press
        for (const auto& t : c.Of("text")) CHECK(t.text != CoopDraw::kMinusText);
    }
    {
        Canvas c(1280, 720);
        CoopDraw::Scene s;
        s.title = CoopDraw::TitleView{"Multiplayer", true};
        CoopDraw::Draw(c.d, s, GameLook());
        // The Minus button as words, no drawn shapes (B10)
        CHECK(c.Of("circle").empty());
        CHECK(c.Of("rect").empty());
        bool minus = false;
        for (const auto& t : c.Of("text")) minus |= t.text == CoopDraw::kMinusText;
        CHECK(minus);
    }
    CoopDraw::Scene none;
    none.title = CoopDraw::TitleView{};
    CHECK_FALSE(CoopDraw::Wanted(none));
}

namespace {

// A font file with only the tables MetricsOf reads: hhea (ascender, descender), head (unitsPerEm) and OS/2 (version,
// sCapHeight); os2_version 0: no OS/2 table.
std::vector<std::uint8_t> FakeFont(int ascender, int descender, int em, int os2_version, int cap) {
    std::vector<std::uint8_t> b;
    auto put = [&](std::uint64_t v, int n) {   // (n up to 6: the 0 padding; 64 bits so v >> 40 is defined)
        for (int i = n - 1; i >= 0; --i) {
            b.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        }
    };
    const int tables = os2_version ? 3 : 2;
    put(0x4F54544Fu, 4), put(static_cast<std::uint32_t>(tables), 2), put(0, 6);
    const std::uint32_t dir_end = 12 + 16 * static_cast<std::uint32_t>(tables);
    put(0x68686561u, 4), put(0, 4), put(dir_end, 4), put(36, 4);             // hhea
    put(0x68656164u, 4), put(0, 4), put(dir_end + 36, 4), put(54, 4);        // head
    if (os2_version) {
        put(0x4F532F32u, 4), put(0, 4), put(dir_end + 90, 4), put(96, 4);   // OS/2
    }
    std::vector<std::uint8_t> hhea(36), head(54), os2(96);
    auto set = [](std::vector<std::uint8_t>& t, std::size_t at, int v) {
        t[at] = static_cast<std::uint8_t>((v >> 8) & 0xFF), t[at + 1] = static_cast<std::uint8_t>(v & 0xFF);
    };
    set(hhea, 4, ascender), set(hhea, 6, descender);
    set(head, 18, em);
    set(os2, 0, os2_version), set(os2, 88, cap);
    b.insert(b.end(), hhea.begin(), hhea.end());
    b.insert(b.end(), head.begin(), head.end());
    if (os2_version) {
        b.insert(b.end(), os2.begin(), os2.end());
    }
    return b;
}

}  // namespace

TEST_CASE("hookshot draw: a font's metrics from its hhea, head and OS/2 tables") {
    const auto m = CoopDraw::MetricsOf(FakeFont(880, -120, 1000, 4, 700));
    CHECK(m.ascent == doctest::Approx(0.88f));
    CHECK(m.cap == doctest::Approx(0.70f));
    const auto no_cap = CoopDraw::MetricsOf(FakeFont(800, -200, 1000, 1, 0));   // OS/2 version 1: no sCapHeight
    CHECK(no_cap.ascent == doctest::Approx(0.8f));
    CHECK(no_cap.cap == doctest::Approx(0.7f));   // Longshot's 0.7 em
    const auto no_os2 = CoopDraw::MetricsOf(FakeFont(1900, -500, 2048, 0, 0));
    CHECK(no_os2.ascent == doctest::Approx(1900.0f / 2400.0f));
    CHECK(no_os2.cap == doctest::Approx(0.7f * 2048 / 2400.0f).epsilon(0.01));
    const CoopDraw::FontMetrics plain;
    for (const auto& junk : {std::vector<std::uint8_t>{}, std::vector<std::uint8_t>(40, 0xFF), FakeFont(0, 0, 1000, 4, 700)}) {
        const auto j = CoopDraw::MetricsOf(junk);
        CHECK(j.ascent == plain.ascent);
        CHECK(j.cap == plain.cap);
    }
}

TEST_CASE("hookshot draw: the title's Minus button and its word share a middle at every window shape") {
    const CoopDraw::TitleView t{"Multiplayer", true};
    const CoopDraw::FontMetrics fonts[] = {{}, {0.88f, 0.70f}, {0.75f, 0.52f}, {0.97f, 0.70f}};
    // 16:9 (720p, 1080p, 4K), 16:10, 21:9 and 32:9 ultrawide, a 4:3 window, a small window.
    const float sizes[][2] = {{1280, 720}, {1920, 1080}, {3840, 2160}, {1920, 1200}, {2560, 1080}, {5120, 1440}, {1024, 768}, {640, 480}};
    for (const auto& f : fonts) {
        for (const auto& wh : sizes) {
            const auto b = CoopDraw::TitleAt(wh[0], wh[1], t, f);
            const float caps_mid = b.text_top + f.ascent * b.px - 0.5f * f.cap * b.px;   // baseline minus half the capitals
            CHECK(std::abs(caps_mid - b.cy) < 0.01f);
            // The 16:9 picture's units: the same look, only bigger or smaller.
            const float u = std::min(wh[0] / 16.0f, wh[1] / 9.0f) * 9.0f / 720.0f;
            const float left = (wh[0] - 16.0f * u * 80.0f) / 2;
            CHECK(b.cx - b.r == doctest::Approx(left + 48.0f * u));
            CHECK(b.text_x - (b.cx + b.r) == doctest::Approx(10.0f * u));   // the word after the button, a gap
            CHECK(b.cy + b.r < wh[1]);                                       // on the window
        }
    }
    // Without the button the word starts where the button would.
    const auto plain = CoopDraw::TitleAt(1920, 1080, CoopDraw::TitleView{"Loading Saria's save..."}, {});
    const auto with = CoopDraw::TitleAt(1920, 1080, t, {});
    CHECK(plain.text_x == doctest::Approx(with.cx - with.r));
    CHECK(plain.text_top == doctest::Approx(with.text_top));
}

TEST_CASE("hookshot draw: the title prompt draws its word where TitleAt says, on the button's middle") {
    Canvas c(1920, 1080);
    CoopDraw::Scene s;
    s.title = CoopDraw::TitleView{"Multiplayer", true};
    auto look = GameLook();
    look.regular_metrics = {0.86f, 0.66f};
    CoopDraw::Draw(c.d, s, look);
    const auto b = CoopDraw::TitleAt(1920, 1080, *s.title, look.regular_metrics);
    CHECK(c.Of("circle").empty());
    bool word = false, minus = false;
    for (const auto& t : c.Of("text")) {
        if (t.text == CoopDraw::kMinusText && t.rgba == CoopDraw::Rgba(255, 255, 255, 255)) {   // centred on the button
            minus = true;
            CHECK(t.x + 3 * t.px * 0.5f / 2 == doctest::Approx(b.cx));
            CHECK(t.y == doctest::Approx(b.text_top));
        }
        if (t.text == "Multiplayer" && t.rgba == CoopDraw::Rgba(255, 255, 255, 255)) {   // (the fill, not its shadow)
            word = true;
            CHECK(t.x == doctest::Approx(b.text_x));
            CHECK(t.y == doctest::Approx(b.text_top));
            CHECK(t.px == doctest::Approx(b.px));
        }
    }
    CHECK(word);
    CHECK(minus);
}

// Down but not out (hookshot/src/coop_dbno_draw.h).
TEST_CASE("dbno line: the caption says who, the line adds the clock and the revive's share") {
    using View = CoopDbno::View;
    CHECK(CoopDbnoDraw::Caption(View{View::Kind::downed, "", 0, 0, false}) == "You are down");
    CHECK(CoopDbnoDraw::Caption(View{View::Kind::downed, "Saria", 0, 0, false}) == "Saria is reviving you");
    CHECK(CoopDbnoDraw::Caption(View{View::Kind::reviving, "Saria", 0, 0, false}) == "Hold B to revive Saria");
    CHECK(CoopDbnoDraw::Caption(View{View::Kind::reviving, "Saria", 0, 0, true}) == "Reviving Saria");
    CHECK(CoopDbnoDraw::Progress(0.0f).empty());
    CHECK(CoopDbnoDraw::Progress(-1.0f).empty());
    CHECK(CoopDbnoDraw::Progress(0.5f) == "50%");
    CHECK(CoopDbnoDraw::Progress(0.999f) == "99%");
    CHECK(CoopDbnoDraw::Progress(1.0f) == "100%");
    CHECK(CoopDbnoDraw::Progress(7.0f) == "100%");
    CHECK(CoopDbnoDraw::Line(View{View::Kind::downed, "", 32'000'000, 0.0f, false}) == "You are down  0:32");
    CHECK(CoopDbnoDraw::Line(View{View::Kind::downed, "Saria", 32'000'000, 0.25f, false}) ==
          "Saria is reviving you  0:32  25%");
    CHECK(CoopDbnoDraw::Line(View{View::Kind::reviving, "Saria", 5'000'000, 0.0f, false}) ==
          "Hold B to revive Saria  0:05");
    CHECK(CoopDbnoDraw::Line(View{View::Kind::reviving, "Saria", 5'000'000, 0.6f, true}) == "Reviving Saria  0:05  60%");
    // A share left from a let-go A is not shown while A is not held.
    CHECK(CoopDbnoDraw::Line(View{View::Kind::reviving, "Saria", 5'000'000, 0.6f, false}) ==
          "Hold B to revive Saria  0:05");
    View watch{View::Kind::spectating, "Saria", 0, 0, false};
    CHECK(CoopDbnoDraw::Line(watch) == "Watching Saria  A: next player");
    // Row 330: downed, nobody reviving, a teammate up: the give up hold, then its share.
    View down{View::Kind::downed, "", 32'000'000, 0.0f, false};
    down.can_give_up = true;
    CHECK(CoopDbnoDraw::Line(down) == "You are down  0:32  Hold A: give up");
    down.give_up = 0.5f;
    CHECK(CoopDbnoDraw::Line(down) == "You are down  0:32  Giving up 50%");
    CHECK(CoopDbnoDraw::BannerLine(down, 10000) == "You are down  0:32  Giving up 50%");
    // Being revived: no give up shown.
    View helped{View::Kind::downed, "Saria", 32'000'000, 0.25f, false};
    helped.can_give_up = true;
    CHECK(CoopDbnoDraw::Line(helped) == "Saria is reviving you  0:32  25%");
}

TEST_CASE("dbno banner line: always fits the game's banner, the clock / share / next player never cut") {
    using View = CoopDbno::View;
    const std::string ascii16 = "Abcdefghijklmnop";                                    // 16 letters, 16 columns
    std::string wide16;                                                                 // 16 wide letters, 32 columns
    for (int i = 0; i < 16; ++i) wide16 += "\xE5\xAD\x97";                              // (U+5B57)
    CHECK(CoopNativeUi::Width(wide16) == 16 * CoopNativeUi::kWideWidth);   // (16 wide letters: the zh case)
    CoopNativeUi::ResetFontWidths();
    const std::size_t cols = CoopNativeUi::kBannerWidth;
    for (const char* lang : {"en", "zh-Hans"}) {
        CoopI18n::ForceLanguage(lang);
        for (const std::string& name : {std::string("Saria"), ascii16, wide16}) {
            const std::vector<View> views{
                View{View::Kind::downed, "", 32'000'000, 0.0f, false},
                View{View::Kind::downed, name, 32'000'000, 0.6f, false},
                View{View::Kind::reviving, name, 5'000'000, 0.0f, false},
                View{View::Kind::reviving, name, 5'000'000, 0.6f, true},
                View{View::Kind::spectating, name, 0, 0.0f, false, false},
                View{View::Kind::spectating, name, 0, 0.0f, false, true},
            };
            for (const auto& v : views) {
                const std::string line = CoopDbnoDraw::BannerLine(v, cols);
                INFO(lang << " " << line);
                CHECK(CoopNativeUi::Width(line) <= cols);
                // One page on the banner as its step cuts it: the whole line, nothing lost.
                const auto pages = CoopNativeUi::Wrap(CoopNativeUi::Clean(line, CoopNativeUi::kTextBytes), cols, 1);
                REQUIRE_FALSE(pages.empty());
                CHECK(pages.front() == line);
                if (v.kind == View::Kind::spectating) {
                    CHECK(line.size() >= CoopI18n::Tr("A: next player").size());
                    CHECK(line.compare(line.size() - CoopI18n::Tr("A: next player").size(), std::string::npos,
                                       CoopI18n::Tr("A: next player")) == 0);
                } else {
                    CHECK(line.find(CoopDbno::Clock(v.left_us)) != std::string::npos);
                    if (v.progress > 0 && (v.kind == View::Kind::downed ? !v.name.empty() : v.holding)) {
                        CHECK(line.size() >= 3);
                        CHECK(line.compare(line.size() - 3, 3, "60%") == 0);
                    }
                }
            }
        }
    }
    CoopI18n::ForceLanguage(nullptr);
    // A short line is the drawn line, word for word.
    const View short_one{View::Kind::reviving, "Saria", 5'000'000, 0.6f, true};
    CHECK(CoopDbnoDraw::BannerLine(short_one, cols) == CoopDbnoDraw::Line(short_one));
    // Too long: "(out of sight)" goes before the name is cut; the name is cut with "...".
    const View far{View::Kind::spectating, ascii16, 0, 0.0f, false, true};
    const std::string far_line = CoopDbnoDraw::BannerLine(far, cols);
    CHECK(far_line.find("(out of sight)") == std::string::npos);
    CHECK(far_line.find(ascii16) != std::string::npos);
    const std::string cut = CoopDbnoDraw::BannerLine(View{View::Kind::downed, wide16, 32'000'000, 0.6f, false}, 1500);
    CHECK(cut.find("...") != std::string::npos);
    CHECK(CoopNativeUi::Width(cut) <= 1500);
}

TEST_CASE("dbno banner hold: downed and reviving always, spectating a few seconds after each change") {
    using View = CoopDbno::View;
    CoopDbnoDraw::BannerHold h;
    View down{View::Kind::downed, "", 32'000'000, 0, false};
    View reviving{View::Kind::reviving, "Saria", 5'000'000, 0, true};
    CHECK(h.Step(down, 0));
    CHECK(h.Step(reviving, 100'000));
    View watch{View::Kind::spectating, "Saria", 0, 0, false, false};
    CHECK(h.Step(watch, 1000));
    CHECK(h.Step(watch, 1000 + CoopDbnoDraw::kSpectateHoldMs - 1));
    CHECK_FALSE(h.Step(watch, 1000 + CoopDbnoDraw::kSpectateHoldMs));   // let go: notices go on
    CHECK_FALSE(h.Step(watch, 600'000));
    watch.name = "Mido";                                               // A: the next player
    CHECK(h.Step(watch, 600'001));
    CHECK_FALSE(h.Step(watch, 600'001 + CoopDbnoDraw::kSpectateHoldMs));
    watch.elsewhere = true;                                            // out of sight now: said again
    CHECK(h.Step(watch, 700'000));
    h.Reset();                                                         // up again, later down and watching again
    watch.elsewhere = false;
    CHECK(h.Step(watch, 900'000));
}

TEST_CASE("dbno banner hold: why we watch and what brings us back first, then whom we watch, nothing left once up") {
    using CoopDbno::Back;
    using CoopDbno::Why;
    using View = CoopDbno::View;
    using CoopDbnoDraw::kSpectateHoldMs;
    using CoopDbnoDraw::kWhyHoldMs;
    CoopDbnoDraw::BannerHold h;
    // The line on the banner at `ms`; "" when it is let go.
    const auto at = [&](View v, std::uint64_t ms) {
        return h.Step(v, ms) ? CoopDbnoDraw::BannerLine(v, CoopNativeUi::kBannerWidth) : std::string();
    };
    const View down{View::Kind::downed, "", 32'000'000, 0, false};
    View watch{View::Kind::spectating, "Saria", 0, 0, false, false};
    watch.why = Why::gave_up;
    // Down, give up, watch, up.
    CHECK(at(down, 0) == "You are down  0:32");
    CHECK(at(watch, 1000) == "You gave up: back when no enemy is near");
    CHECK(at(watch, 1000 + kWhyHoldMs - 1) == "You gave up: back when no enemy is near");
    CHECK(at(watch, 1000 + kWhyHoldMs) == "Watching Saria  A: next player");
    CHECK(at(watch, 1000 + kWhyHoldMs + kSpectateHoldMs - 1) == "Watching Saria  A: next player");
    CHECK(at(watch, 1000 + kWhyHoldMs + kSpectateHoldMs).empty());
    // The next player much later: only whom we watch.
    watch.name = "Mido";
    CHECK(at(watch, 60'000) == "Watching Mido  A: next player");
    // Up in the middle of the first line, down again and picked up in the last second: no "You gave up".
    h.Reset();
    watch.why = Why::bled_out;
    CHECK(at(watch, 100'000) == "Time ran out: back when no enemy is near");
    h.Reset();
    CHECK(at(down, 101'000) == "You are down  0:32");
    CHECK(at(View{View::Kind::downed, "Saria", 1'000'000, 0.9f, false}, 102'000) == "Saria is reviving you  0:01  90%");
    h.Reset();
    // A pressed at once: the first line keeps its time, then the player picked last has theirs.
    watch.why = Why::gave_up;
    watch.name = "Saria";
    watch.back = Back::boss;
    CHECK(at(watch, 200'000) == "You gave up: back when the boss falls");
    watch.name = "Ruto";
    CHECK(at(watch, 200'100) == "You gave up: back when the boss falls");
    CHECK(at(watch, 200'000 + kWhyHoldMs) == "Watching Ruto  A: next player");
    CHECK(at(watch, 200'000 + kWhyHoldMs + kSpectateHoldMs).empty());
    h.Reset();
    // The boss wakes while we watch: said once.
    watch.back = Back::quiet;
    CHECK_FALSE(at(watch, 300'000).empty());
    CHECK(at(watch, 330'000).empty());
    watch.back = Back::boss;
    CHECK(at(watch, 340'000) == "The fight is on: back when the boss falls");
    CHECK(at(watch, 340'000 + kWhyHoldMs) == "Watching Ruto  A: next player");
    CHECK(at(watch, 380'000).empty());
    // It falls within those seconds: "The fight is on" goes at once, whom we watch has its own time.
    watch.back = Back::quiet;
    CHECK(at(watch, 390'000).empty());
    watch.back = Back::boss;
    CHECK(at(watch, 400'000) == "The fight is on: back when the boss falls");
    watch.back = Back::quiet;
    CHECK(at(watch, 401'000) == "Watching Ruto  A: next player");
    CHECK(at(watch, 401'000 + kSpectateHoldMs).empty());
    watch.back = Back::boss;
    CHECK(at(watch, 500'000) == "The fight is on: back when the boss falls");
    CHECK(at(watch, 540'000).empty());
    // Every such line whole on the banner's own width, in each language.
    for (const char* lang : {"en", "zh-Hans", "zh-Hant"}) {
        CoopI18n::ForceLanguage(lang);
        for (const Why why : {Why::gave_up, Why::bled_out, Why::boss}) {
            for (const Back back : {Back::quiet, Back::boss, Back::wave}) {
                View v = watch;
                v.why = why;
                v.back = back;
                INFO(lang << " " << CoopDbnoDraw::Caption(v));
                CHECK(CoopDbnoDraw::BannerLine(v, CoopNativeUi::kBannerWidth) == CoopDbnoDraw::Caption(v));
            }
        }
    }
    CoopI18n::ForceLanguage(nullptr);
    // Nobody to watch: up again at once, so only why; in a run the next wave still.
    watch.name.clear();
    watch.why = Why::gave_up;
    watch.back = Back::quiet;
    CHECK(CoopDbnoDraw::Caption(watch) == "You gave up");
    watch.back = Back::wave;
    CHECK(CoopDbnoDraw::Caption(watch) == "You gave up: back at the next wave");
}

TEST_CASE("dbno banner pace: the reviver's ring steps the banner's text ten times a second, a new caption at once") {
    // owner5c symptom 7: the reviver's ring counts every frame (P4); a banner text set every frame blinks (row 404).
    using View = CoopDbno::View;
    CoopDbnoDraw::BannerPace pace;
    View rev{View::Kind::reviving, "Saria", 30'000'000, 0.0f, false};
    CHECK(pace.Text(rev, CoopDbnoDraw::Line(rev), 0) == "Hold B to revive Saria  0:30");
    CHECK(pace.CaptionChanged());
    rev.holding = true;                                    // B pressed: "Reviving" at once
    rev.progress = 0.25f;
    CHECK(pace.Text(rev, CoopDbnoDraw::Line(rev), 16) == "Reviving Saria  0:30  25%");
    CHECK(pace.CaptionChanged());
    int sets = 0;
    std::string last = "Reviving Saria  0:30  25%";
    for (std::uint64_t ms = 33; ms <= 1016; ms += 17) {   // one second at 60 fps, the ring counting each frame
        rev.progress = 0.25f + static_cast<float>(ms) / 5000.0f;
        const std::string t = pace.Text(rev, CoopDbnoDraw::Line(rev), ms);
        CHECK_FALSE(pace.CaptionChanged());
        if (t != last) {
            ++sets;
            last = t;
        }
    }
    CHECK(sets <= 10);                                    // ten a second at most (was ~20: one per new percent)
    CHECK(sets >= 9);                                     // and it still moves
    rev.holding = false;                                   // let go: "Hold B" at once, not up to 100 ms late
    CHECK(pace.Text(rev, CoopDbnoDraw::Line(rev), 1020) == "Hold B to revive Saria  0:30");
    // The downed player's give-up share counts every frame too (row 330): the same pace.
    View down{View::Kind::downed, "", 32'000'000, 0.0f, false};
    down.can_give_up = true;
    down.give_up = 0.10f;
    CHECK(pace.Text(down, CoopDbnoDraw::Line(down), 2000) == "You are down  0:32  Giving up 10%");
    down.give_up = 0.125f;
    CHECK(pace.Text(down, CoopDbnoDraw::Line(down), 2017) == "You are down  0:32  Giving up 10%");
    CHECK(pace.Text(down, CoopDbnoDraw::Line(down), 2100) == "You are down  0:32  Giving up 12%");
    pace.Reset();                                          // down ended: the next line is taken at once
    CHECK(pace.Text(rev, CoopDbnoDraw::Line(rev), 2101) == "Hold B to revive Saria  0:30");
    CHECK(pace.CaptionChanged());
}

TEST_CASE("dbno line: fits the picture's width, smaller on a narrow one, never under 12 px") {
    // 16:9, a short line: the game look's size.
    CHECK(CoopDbnoDraw::LinePx(1920, 1080, 20, 300) == doctest::Approx(32.4f));
    // A narrow picture: the size that makes the line 90% of the width.
    const float px = CoopDbnoDraw::LinePx(640, 1080, 20, 900);
    CHECK(px * 900 / 20 <= 0.9f * 640 + 0.01f);
    CHECK(px >= 12.0f);
    CHECK(CoopDbnoDraw::LinePx(100, 1080, 20, 5000) == 12.0f);
    CHECK(CoopDbnoDraw::LinePx(1280, 720, 0, 0) == doctest::Approx(21.6f));
}

TEST_CASE("dbno line: drawn as text only (no ring, no box), wanted for it alone") {
    CoopDraw::Scene s;
    CHECK_FALSE(CoopDraw::Wanted(s));
    s.dbno = CoopDbno::View{CoopDbno::View::Kind::downed, "", 32'000'000, 0.25f, false};
    CHECK(CoopDraw::Wanted(s));
    Canvas c(1280, 720);
    CoopDraw::Draw(c.d, s);
    CHECK(c.Of("circle").empty());
    CHECK(c.Of("rect").empty());
    CHECK(c.Of("triangle").empty());
    const auto texts = c.Of("text");
    REQUIRE_FALSE(texts.empty());
    for (const auto& call : texts) {
        CHECK(call.text == "You are down  0:32");
    }
    // Inside the picture.
    const float w = static_cast<float>(texts.back().text.size()) * texts.back().px * 0.5f;
    CHECK(texts.back().x >= 0.0f);
    CHECK(texts.back().x + w <= 1280.0f);
}

namespace {

// A player at (x, z) in HyruleField.
coop::overlay::map::Player OnMap(std::uint8_t n, float x, float z, std::uint32_t rgb) {
    coop::overlay::map::Player p;
    p.number = n;
    p.position = {x, 0, z};
    p.scene = "HyruleField";
    p.rgb = rgb;
    return p;
}

// An unturned pane `size` across at (x, y) from the layout's middle (y up), scaled by `k`.
coop::overlay::map::Pane Pane(float size, float x, float y, float k = 1.0f) {
    coop::overlay::map::Pane p;
    p.w = p.h = size;
    p.m = {k, 0, 0, 0, k, 0, 0, 0, 1, x, y, 0};
    return p;
}

// The game's minimap as its layout has it: the frame 552 across at (1536, -690), the area picture (960) under
// it at half size: 480 layout units for the map's 240 m, so 1 picture pixel a metre at 1920 x 1080.
coop::overlay::map::MinimapPanes GameMinimap() {
    coop::overlay::map::MinimapPanes mm;
    mm.picture = Pane(960, 1536, -690, 0.5f);
    mm.window = Pane(552, 1536, -690);
    return mm;
}

coop::overlay::map::Capture Field() {
    coop::overlay::map::Capture field;
    field.location = "HyruleField";
    field.height = 240;
    field.floors.push_back({});
    return field;
}

}  // namespace

namespace {
// A map label's fill (the last of its outline's nine calls) and its centre (the canvas: half the size a byte wide).
std::optional<Call> MapLabel(const Canvas& c, const std::string& text) {
    std::optional<Call> out;
    for (const auto& t : c.Of("text")) {
        if (t.text == text) out = t;
    }
    return out;
}
float CentreX(const Call& t) { return t.x + static_cast<float>(t.text.size()) * t.px * 0.25f; }
float CentreY(const Call& t) { return t.y + t.px / 2; }
}  // namespace

TEST_CASE("hookshot draw: the others on the minimap where the game's picture has them: their names, no shapes") {
    const auto field = Field();
    Canvas c(1920, 1080);
    CoopDraw::Scene s;
    CoopDraw::MapShown m;
    m.scene = "HyruleField";
    m.capture = &field;
    m.minimap = GameMinimap();
    m.players = {OnMap(2, 10, -20, 0xFF0000), OnMap(3, 0, 0, 0x00FF00)};
    m.players[0].rotation = coop::overlay::map::Quat{0, 0, 0, 1};  // looks +Z: an arrow
    m.names = {"Saria", "Darunia"};
    s.map = &m;
    CHECK(CoopDraw::Wanted(s));
    CoopDraw::Draw(c.d, s);
    // No drawn shapes (the owner's UI rule): no dot, no arrow, no box.
    CHECK(c.Of("triangle").empty());
    CHECK(c.Of("circle").empty());
    CHECK(c.Of("rect").empty());
    // The frame's centre on a 1920 x 1080 picture: (1920 + 1536, 1080 + 690) / 2 = (1728, 885); each name centred
    // where the player is, in their colour.
    const auto saria = MapLabel(c, "Saria");
    REQUIRE(saria);
    CHECK(saria->rgba == CoopDraw::Rgba(255, 0, 0, 255));
    CHECK(CentreX(*saria) == doctest::Approx(1738).epsilon(0.001));
    CHECK(CentreY(*saria) == doctest::Approx(865).epsilon(0.001));
    const auto darunia = MapLabel(c, "Darunia");
    REQUIRE(darunia);
    CHECK(darunia->rgba == CoopDraw::Rgba(0, 255, 0, 255));
    CHECK(CentreX(*darunia) == doctest::Approx(1728).epsilon(0.001));
    CHECK(CentreY(*darunia) == doctest::Approx(885).epsilon(0.001));

    // Names off: "P<n>" marks them, still no shapes. No one: nothing wanted.
    Canvas quiet(1920, 1080);
    m.names.clear();
    CoopDraw::Draw(quiet.d, s);
    CHECK(MapLabel(quiet, "P2"));
    CHECK(MapLabel(quiet, "P3"));
    CHECK_FALSE(MapLabel(quiet, "Saria"));
    CHECK(quiet.Of("circle").empty());
    CHECK(quiet.Of("triangle").empty());
    m.players.clear();
    CHECK_FALSE(CoopDraw::Wanted(s));
}

TEST_CASE("hookshot draw: the game's map arrow turned the way each player faces (regression 0c034da5b)") {
    // The turn: the game's arrow points up; a facing right (0) is a quarter turn, down (pi/2) a half, up a none;
    // any angle, not steps (0.11.12's drawn arrow turned freely: regress-fps-map-2).
    constexpr float kPi = 3.14159265f;
    CHECK(CoopDraw::MapArrowTurn(-kPi / 2) == doctest::Approx(0));
    CHECK(CoopDraw::MapArrowTurn(0) == doctest::Approx(kPi / 2));
    CHECK(CoopDraw::MapArrowTurn(kPi / 2) == doctest::Approx(kPi));
    CHECK(CoopDraw::MapArrowTurn(kPi) == doctest::Approx(3 * kPi / 2));
    CHECK(CoopDraw::MapArrowTurn(-kPi) == doctest::Approx(3 * kPi / 2));
    CHECK(CoopDraw::MapArrowTurn(0.1f) == doctest::Approx(kPi / 2 + 0.1f));   // (a few degrees: a few degrees)
    CHECK(CoopDraw::MapArrowTurn(0.1f) != CoopDraw::MapArrowTurn(0.05f));

    const auto field = Field();
    CoopDraw::Look look = GameLook();
    look.map_arrow = 100;        // the rim
    look.map_arrow_fill = 200;   // the inside
    CoopDraw::Scene s;
    CoopDraw::MapShown m;
    m.scene = "HyruleField";
    m.capture = &field;
    m.minimap = GameMinimap();
    m.players = {OnMap(2, 0, 0, 0x00FF00), OnMap(3, 10, -20, 0xFF0000)};
    m.players[0].rotation = coop::overlay::map::Quat{0, 0, 0, 1};  // looks +Z: down on the map
    m.names = {"Darunia", "Saria"};   // (player 3 has no rotation yet: the name alone)
    s.map = &m;
    Canvas c(1920, 1080);
    CoopDraw::Draw(c.d, s, look);
    CHECK(c.Of("triangle").empty());
    CHECK(c.Of("circle").empty());
    CHECK(c.Of("rect").empty());
    const auto images = c.Of("image");
    REQUIRE(images.size() == 2);
    CHECK(images[0].text == "100");   // the rim, as it is
    CHECK(images[0].rgba == CoopDraw::Rgba(255, 255, 255, 255));
    CHECK(images[0].angle == doctest::Approx(kPi).epsilon(0.001));   // down: a half turn
    CHECK(images[1].text == "200");   // the inside, in the player's colour, turned the same
    CHECK(images[1].rgba == CoopDraw::Rgba(0, 255, 0, 255));
    CHECK(images[1].angle == doctest::Approx(kPi).epsilon(0.001));
    // Centred where the player is (the frame's centre, 1728 x 885), the name under it.
    CHECK(images[0].x + images[0].px / 2 == doctest::Approx(1728).epsilon(0.001));
    const auto darunia = MapLabel(c, "Darunia");
    REQUIRE(darunia);
    CHECK(CentreX(*darunia) == doctest::Approx(1728).epsilon(0.001));
    CHECK(darunia->y > 885);
    const auto saria = MapLabel(c, "Saria");   // no facing yet: centred where they are
    REQUIRE(saria);
    CHECK(CentreY(*saria) == doctest::Approx(865).epsilon(0.001));

    // Another facing, another turn: a quarter turn of the player turns the arrow a quarter.
    const float q = 0.70710678f;
    m.players[0].rotation = coop::overlay::map::Quat{0, q, 0, q};
    Canvas turned(1920, 1080);
    CoopDraw::Draw(turned.d, s, look);
    const auto images2 = turned.Of("image");
    REQUIRE(images2.size() == 2);
    const float quarter = std::fmod(images2[0].angle - images[0].angle + 2 * kPi, 2 * kPi);
    CHECK((quarter == doctest::Approx(kPi / 2).epsilon(0.01) || quarter == doctest::Approx(3 * kPi / 2).epsilon(0.01)));

    // The bridge's map_icons (coop_map_drawn.h): what this present drew, as drawn.
    std::uint64_t presents = 0;
    const CoopMapDrawn::Frame drawn = CoopMapDrawn::Last(&presents);
    CHECK(presents > 0);
    CHECK(drawn.view == "minimap");
    CHECK(drawn.width == 1920);
    CHECK(drawn.height == 1080);
    REQUIRE(drawn.icons.size() == 2);
    CHECK(drawn.icons[0].number == 2);
    CHECK(drawn.icons[0].arrow);
    REQUIRE(drawn.icons[0].turn);
    CHECK(*drawn.icons[0].turn == doctest::Approx(images2[0].angle).epsilon(0.001));
    CHECK(drawn.icons[0].x == doctest::Approx(images2[0].x + images2[0].px / 2).epsilon(0.001));
    CHECK(drawn.icons[0].label == "Darunia");
    CHECK(drawn.icons[1].number == 3);
    CHECK_FALSE(drawn.icons[1].arrow);   // no facing yet: the name alone
    CHECK_FALSE(drawn.icons[1].turn);
    const std::string json = CoopMapDrawn::Json(drawn, presents);
    CHECK(json.find("\"view\":\"minimap\"") != std::string::npos);
    CHECK(json.find("\"number\":2,") != std::string::npos);
    CHECK(json.find("\"arrow\":true") != std::string::npos);
    CHECK(json.find("\"turn\":null,\"arrow\":false") != std::string::npos);
    CHECK(json.find("\"label\":\"Darunia\"") != std::string::npos);

    // A Hookshot that cannot turn pictures (hos_coop_draw2's table): the names alone, no unturned arrow.
    Canvas flat(1920, 1080);
    flat.d.draw_image_turned = nullptr;
    CoopDraw::Draw(flat.d, s, look);
    CHECK(flat.Of("image").empty());
    REQUIRE(MapLabel(flat, "Darunia"));

    // A pack without the arrows (made before them): the names alone, as before.
    CoopDraw::Look old = GameLook();
    Canvas plain(1920, 1080);
    CoopDraw::Draw(plain.d, s, old);
    CHECK(plain.Of("image").empty());
    REQUIRE(MapLabel(plain, "Darunia"));
    CHECK(CentreY(*MapLabel(plain, "Darunia")) == doctest::Approx(885).epsilon(0.001));
}

TEST_CASE("hookshot draw: no minimap from the game, no icons (and none without our place's map)") {
    const auto field = Field();
    CoopDraw::MapShown m;
    m.scene = "HyruleField";
    m.capture = &field;
    m.players = {OnMap(2, 10, -20, 0xFF0000)};
    CoopDraw::Scene s;
    s.map = &m;
    m.minimap.reset();  // the game shows no minimap (not placed, a menu, no camera)
    CHECK_FALSE(CoopDraw::Wanted(s));
    Canvas none(1920, 1080);
    CoopDraw::Draw(none.d, s);
    CHECK(none.calls.empty());
    m.minimap = GameMinimap();
    m.capture = nullptr;
    CHECK_FALSE(CoopDraw::Wanted(s));
}

TEST_CASE("hookshot draw: a player far off the minimap is held at the frame's edge, paler") {
    const auto field = Field();
    Canvas c(1920, 1080);
    CoopDraw::Scene s;
    CoopDraw::MapShown m;
    m.scene = "HyruleField";
    m.capture = &field;
    m.minimap = GameMinimap();
    m.players = {OnMap(2, 5000, 0, 0x0000FF)};
    s.map = &m;
    CoopDraw::Draw(c.d, s);
    CHECK(c.Of("circle").empty());
    const auto p2 = MapLabel(c, "P2");
    REQUIRE(p2);
    const float right = 1728 + 552.0f / 4;  // the frame's right edge on this picture
    CHECK(CentreX(*p2) < right);
    CHECK(CentreX(*p2) > right - 20);
    CHECK(CentreY(*p2) == doctest::Approx(885).epsilon(0.001));
    CHECK(AlphaOf(p2->rgba) < 255);
}

TEST_CASE("hookshot map page: a pane's box from its global matrix, in the layout's units") {
    float m[12] = {};
    m[0] = 1.0f, m[4] = 1.0f, m[9] = 0.0f, m[10] = 0.0f;  // the middle, unscaled
    auto b = CoopMapPage::PaneBox(m, CoopMapPage::kFieldW, CoopMapPage::kFieldH);
    REQUIRE(b);
    CHECK(b->cx() == doctest::Approx(1920));
    CHECK(b->cy() == doctest::Approx(1080));
    CHECK(b->w == doctest::Approx(2600));
    m[0] = m[4] = 2.0f, m[9] = 100.0f, m[10] = 200.0f;  // zoomed in twice, moved right and up
    b = CoopMapPage::PaneBox(m, 2600, 1872);
    REQUIRE(b);
    CHECK(b->cx() == doctest::Approx(2020));
    CHECK(b->cy() == doctest::Approx(880));
    CHECK(b->h == doctest::Approx(3744));
    m[0] = 0.0f;  // not shown
    CHECK_FALSE(CoopMapPage::PaneBox(m, 2600, 1872));
    m[0] = std::nanf("");
    CHECK_FALSE(CoopMapPage::PaneBox(m, 2600, 1872));
    const auto s = CoopDraw::LayoutToScreen({0, 0, 3840, 2160}, 1920, 1080);
    CHECK(s.w == doctest::Approx(1920));
    CHECK(s.x == doctest::Approx(0));
}

TEST_CASE("hookshot draw: the Map page's map shows everyone in our place's map, and the minimap hides with the game's") {
    coop::overlay::map::Capture field;
    field.location = "HyruleField";
    field.height = 100;
    field.floors.push_back({});
    CoopDraw::MapShown m;
    m.scene = "HyruleField";
    m.capture = &field;
    m.players = {OnMap(2, 25, 0, 0xFF0000)};  // a quarter of the picture's width right of its centre
    m.names = {"Saria"};
    m.page = coop::overlay::map::Box{1920 - 1000, 1080 - 500, 2000, 1000};  // the 100 m square capture's middle: 100 m across
    CoopDraw::Scene s;
    s.map = &m;
    CHECK(CoopDraw::Wanted(s));
    Canvas c(1920, 1080);
    CoopDraw::Draw(c.d, s);
    CHECK(c.Of("circle").empty());
    CHECK(c.Of("triangle").empty());
    const auto saria = MapLabel(c, "Saria");
    REQUIRE(saria);
    CHECK(CentreX(*saria) == doctest::Approx(960 + 0.25f * 1000).epsilon(0.001));  // 25 of 100 m: 1/4 of the picture
    CHECK(CentreY(*saria) == doctest::Approx(540).epsilon(0.001));

    m.page.reset();
    m.minimap.reset();  // a game menu in front (the game shows no minimap), no Map page: nothing
    CHECK_FALSE(CoopDraw::Wanted(s));
    Canvas none(1920, 1080);
    CoopDraw::Draw(none.d, s);
    CHECK(none.calls.empty());
}

TEST_CASE("hookshot draw: a player on another floor is paler, the floors after the name") {
    CHECK(CoopDraw::FloorWords(0).empty());
    CHECK(CoopDraw::FloorWords(1) == " (1 below)");
    CHECK(CoopDraw::FloorWords(-2) == " (2 above)");
    coop::overlay::map::Capture jabu;
    jabu.location = "InsideJabuJabuBelly";
    jabu.scenes = {"InsideJabuJabuBelly"};
    jabu.camera_y = 200;
    jabu.height = 300;
    jabu.dungeon = true;
    jabu.floors = {{}, {93.0f, 105.0f}, {128.0f, 133.0f}};
    CoopDraw::MapShown m;
    m.scene = "InsideJabuJabuBelly";
    m.self = {0, 100, 0};
    m.capture = &jabu;
    m.minimap = GameMinimap();
    m.minimap_floor = 1;  // ours (y 100)
    m.players = {OnMap(2, 5, 0, 0x00FF00)};
    m.players[0].scene = "InsideJabuJabuBelly";
    m.players[0].position[1] = 68;  // floor 2: one below ours
    m.names = {"Ruto"};
    CoopDraw::Scene s;
    s.map = &m;
    Canvas c(1920, 1080);
    CoopDraw::Draw(c.d, s);
    CHECK(c.Of("circle").empty());
    const auto ruto = MapLabel(c, "Ruto (1 below)");
    REQUIRE(ruto);
    CHECK(AlphaOf(ruto->rgba) < 160);
}

TEST_CASE("hookshot draw: map_icons says none on a present with no map, and counts presents") {
    std::uint64_t before = 0;
    CoopMapDrawn::Last(&before);
    CoopDraw::Scene s;   // no map
    Canvas c(1280, 720);
    CoopDraw::Draw(c.d, s);
    std::uint64_t after = 0;
    const CoopMapDrawn::Frame drawn = CoopMapDrawn::Last(&after);
    CHECK(after == before + 1);
    CHECK(drawn.view == "none");
    CHECK(drawn.icons.empty());
    CHECK(CoopMapDrawn::Json(drawn, after).rfind("{\"view\":\"none\",\"presents\":", 0) == 0);
}

TEST_CASE("hookshot map page: our place's map until Y turns it to the World Map, and back") {
    CoopMapPage::PageWatch w;
    CHECK_FALSE(w.Update(false, false));  // no page
    CHECK(w.Update(true, false));         // opens on our place
    CHECK(w.Update(true, false));
    CHECK_FALSE(w.Update(true, true));    // Y: the World Map
    CHECK_FALSE(w.Update(true, true));    // (held: one press)
    CHECK_FALSE(w.Update(true, false));
    CHECK(w.Update(true, true));          // Y again: Current Location
    CHECK(w.Update(true, false));
    CHECK_FALSE(w.Update(true, true));    // World Map again, then the page closes
    CHECK_FALSE(w.Update(false, false));
    CHECK(w.Update(true, true));          // a new page opens on our place, even with Y still held
    CHECK(w.Update(true, false));
}

TEST_CASE("hookshot map page: a tap held for one present counts as a press, like a long one") {
    CoopMapPage::PageWatch w;
    CHECK(w.Update(true, false));
    CHECK_FALSE(w.Update(true, true));  // the mouse's tap on the Y prompt: one present
    CHECK_FALSE(w.Update(true, false));
    CHECK_FALSE(w.Update(true, false));
    CHECK(w.Update(true, true));        // and back
    CHECK(w.Update(true, false));
}

TEST_CASE("hookshot draw: the voice state as words after a name") {
    CHECK(CoopDraw::VoiceWords(CoopVoice::Icon::none).empty());
    CHECK(CoopDraw::VoiceWords(CoopVoice::Icon::idle).empty());
    CHECK(CoopDraw::VoiceWords(CoopVoice::Icon::talking) == " (talking)");
    CHECK(CoopDraw::VoiceWords(CoopVoice::Icon::muted) == " (muted)");
    // our own line while the microphone is open and quiet
    CHECK(CoopDraw::MicOnWords(0, true) == " (mic on)");
    CHECK(CoopDraw::MicOnWords(0, false).empty());     // closed (solo, not connected, push to talk let go)
    CHECK(CoopDraw::MicOnWords(2, true).empty());      // talking: its own mark shows
    CHECK(CoopDraw::MicOnWords(4, true).empty());      // muted: its own mark shows
    CHECK(CoopDraw::MicOffWords() == " (mic off)");     // voice off (the default, row 401): "You (mic off)"
}
