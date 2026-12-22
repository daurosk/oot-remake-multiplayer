// SPDX-License-Identifier: GPL-3.0-or-later
// Trial of Courage P2 (design-rogue-levelup): the run HUD (hookshot/src/coop_rogue_hud.h) and the result card
// (coop_rogue_result.h): their texts (and that they fit, Width), the card's pad and make rule, and the shared text
// screen against a pretend game: made with our own pane, opened, written (never into the slot a pane shows), closed,
// unloaded; nothing called while nothing is asked.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "coop_form_swap_screen.h"
#include "coop_rogue_hud.h"
#include "coop_rogue_result.h"
#include "coop_rogue_screens.h"
#include "coop_native_icon.h"
#include "coop_ui_heap.h"

namespace {

namespace nui = CoopNativeUi;
namespace rs = CoopRogueScreens;
namespace hud = CoopRogueHud;
namespace res = CoopRogueResult;
namespace fsa = CoopFormSwapScreen::addr;

constexpr std::uint64_t kMain = 0x80020000;
constexpr std::uint64_t kBlock = 0x90000000, kGlobal = 0x91000000, kManager = 0x91100000, kUiGlobal = 0x91200000,
                        kUiManager = 0x91300000, kScreens = 0x92000000, kOurs = 0x93000000, kLayout = 0x94000000,
                        kOpenFn = 0x804d6100, kCloseFn = 0x802f6990;
constexpr const char* kBuild = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348";

std::uint64_t At(std::uint64_t off) { return kMain + off; }

std::uint64_t PaneOf(const std::string& name) {
    std::uint64_t h = 0;
    for (char c : name) h = (h * 31 + static_cast<unsigned char>(c)) & 0xffffff;
    return 0x98000000 + h * 0x100;
}

struct FakeGame final : nui::Game {
    std::map<std::uint64_t, std::uint8_t> mem;
    struct Made {
        std::uint64_t function;
        std::array<std::uint64_t, 5> x;
    };
    std::vector<Made> calls;
    std::map<std::uint64_t, std::string> texts;        // text pane -> what it shows
    std::map<std::uint64_t, std::uint64_t> shown_ref;  // text pane -> the Ref it points at
    bool made = false;
    int pending_fill = -1;
    std::uint64_t next_block = kBlock;

    FakeGame() {
        nui::SetSceneLoading(false);
        nui::SetRunningScreens(std::vector<std::uint64_t>{}, true);
        for (const auto& [off, word] : rs::addr::kWords) Put<std::uint32_t>(At(off), word);
        Put<std::uint64_t>(At(rs::addr::kManagerSlot), kGlobal);
        Put<std::uint64_t>(kGlobal, kManager);
        Put<std::uint64_t>(At(nui::addr::kUiManagerGot), kUiGlobal);
        Put<std::uint64_t>(kUiGlobal, kUiManager);
        Put<std::uint64_t>(kUiManager + nui::addr::kUiScreens, kScreens);
        Put<std::uint64_t>(At(nui::addr::kInfoVtable) + 5 * 8, kOpenFn);
        Put<std::uint64_t>(At(nui::addr::kInfoVtable) + 6 * 8, kCloseFn);
        Put<std::uint64_t>(kOurs, At(nui::addr::kInfoVtable));
        Put<std::uint8_t>(kOurs + nui::addr::kScreenState, 0);
        Put<std::int8_t>(kOurs + nui::addr::kScreenRequest, 0);
        Put<std::uint64_t>(kOurs + nui::addr::kScreenLayout, kLayout);
        List();
    }
    void List() {
        std::vector<std::uint64_t> s;
        if (made) s.push_back(kOurs);
        Put<std::uint32_t>(kUiManager + nui::addr::kUiCount, static_cast<std::uint32_t>(s.size()));
        for (std::size_t i = 0; i < s.size(); ++i) Put<std::uint64_t>(kScreens + i * 8, s[i]);
    }
    void Frame() {
        if (pending_fill > 0 && --pending_fill == 0) {
            made = true;
            List();
        }
        if (mem[kOurs + nui::addr::kScreenState] == 3) Put<std::uint8_t>(kOurs + nui::addr::kScreenState, 0);
    }
    bool Read(std::uint64_t a, void* out, std::size_t n) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = mem.find(a + i);
            if (it == mem.end()) return false;
            o[i] = it->second;
        }
        return true;
    }
    bool Write(std::uint64_t a, const void* in, std::size_t n) override {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < n; ++i) mem[a + i] = p[i];
        return true;
    }
    std::string Text(std::uint64_t a) {
        std::string s;
        for (char c; Read(a + s.size(), &c, 1) && c != 0;) s.push_back(c);
        return s;
    }
    template <typename T>
    void Put(std::uint64_t a, T v) {
        Write(a, &v, sizeof v);
    }
    std::optional<std::uint64_t> Call(std::uint64_t f, const std::array<std::uint64_t, 5>& x) override {
        calls.push_back({f, x});
        if (f == At(nui::addr::kMalloc)) {
            const std::uint64_t b = next_block;
            next_block += 0x10000;
            return b;
        }
        if (f == At(fsa::kFindPane)) {
            const std::string name = Text(x[1]);
            if (x[0] != kLayout || name.rfind("T_", 0) != 0) return 0;
            Put<std::uint32_t>(PaneOf(name) + fsa::kPaneFlags, 2u << 22);
            return PaneOf(name);
        }
        if (f == At(fsa::kPaneSetMsg)) {
            std::uint64_t text = 0;
            Read(x[1], &text, sizeof text);
            texts[x[0]] = Text(text);
            shown_ref[x[0]] = x[1];
            return 1;
        }
        if (f == At(rs::addr::kMake)) {
            pending_fill = 1;
            return 0;
        }
        if (f == At(rs::addr::kUnload)) {
            made = false;
            List();
            return 0;
        }
        if (f == kOpenFn) Put<std::uint8_t>(x[0] + nui::addr::kScreenState, nui::addr::kStateOpen);
        if (f == kCloseFn) Put<std::uint8_t>(x[0] + nui::addr::kScreenState, 3);
        return 0;
    }
    std::uint64_t Main() const override { return kMain; }
    std::size_t Count(std::uint64_t f) const {
        return static_cast<std::size_t>(std::count_if(calls.begin(), calls.end(), [&](const Made& m) { return m.function == f; }));
    }
};

CoopRogue::RunInfo Run(std::uint16_t wave, std::uint16_t level, std::uint32_t xp, std::uint32_t need,
                       std::uint32_t kills, std::uint32_t ms) {
    CoopRogue::RunInfo r;
    r.state = CoopRogue::RunState::waves;
    r.wave = wave;
    r.party_level = level;
    r.xp = xp;
    r.xp_need = need;
    r.kills = kills;
    r.elapsed_ms = ms;
    return r;
}

}  // namespace

TEST_CASE("rogue hud: clock, wave, level and my picks") {
    CHECK(hud::Clock(0) == "0:00");
    CHECK(hud::Clock(754999) == "12:34");
    CHECK(hud::Clock(3723000) == "1:02:03");
    const auto t = hud::TextsFor(Run(7, 5, 34, 60, 0, 754000), {"Bomb Bloom 2", "Heart Container 1"}, {});
    REQUIRE(t.size() == hud::Panes().size());
    CHECK(t[0] == "12:34");
    CHECK(t[1] == "Wave 7");
    CHECK(t[2] == "Level 5   34 / 60");
    CHECK(t[3] == "Bomb Bloom 2, Heart Container 1");
    CHECK(hud::TextsFor(Run(0, 0, 0, 6, 0, 0), {}, {})[1] == "Get ready!");   // (the countdown)
    CHECK(hud::TextsFor(Run(0, 0, 0, 6, 0, 0), {}, {})[2] == "Level 1   0 / 6");
    CHECK(hud::Panes() == std::vector<std::string>{"T_NumLoop_00", "T_RogueHud_00", "T_RogueHud_01", "T_RogueHud_02"});
}

TEST_CASE("rogue hud: a long picks line fits its width, the rest as +N") {
    std::vector<std::string> many;
    for (int i = 0; i < 30; ++i) many.push_back("Great Fairy's Defence " + std::to_string(i % 3 + 1));
    const std::string line = hud::Fit(many, hud::kLineWidth);
    CHECK(nui::Width(line) <= hud::kLineWidth);
    REQUIRE(line.rfind(" +") != std::string::npos);
    const int rest = std::stoi(line.substr(line.rfind(" +") + 2));
    const auto shown = static_cast<int>(std::count(line.begin(), line.end(), ',')) + 1;
    CHECK(shown + rest == 30);
    CHECK(hud::Fit({}, hud::kLineWidth).empty());
    CHECK(hud::Fit({std::string(400, 'W')}, hud::kLineWidth) == "+1");   // (not even one fits)
}

TEST_CASE("rogue result: the run line and one line per player, +N past the lines") {
    const auto run = Run(7, 6, 0, 0, 85, 754000);
    auto t = res::TextsFor(run, {{"Saria", 5}, {"Link", 3}}, {});
    REQUIRE(t.size() == res::Panes().size());
    CHECK(t[0] == "Wave 7   Time 12:34   Defeated 85   Level 6");
    CHECK(t[1] == "Saria: 5 picks");
    CHECK(t[2] == "Link: 3 picks");
    CHECK(t[3].empty());
    CHECK(t[5].empty());
    std::vector<res::Player> five(5, {"P", 1}), seven(7, {"P", 1});
    CHECK(res::TextsFor(run, five, {})[5] == "P: 1 picks");      // (five fit the five lines)
    t = res::TextsFor(run, seven, {});
    CHECK(t[4] == "P: 1 picks");
    CHECK(t[5] == "+3 more");
    t = res::TextsFor(run, {{std::string(300, 'M'), 2}}, {});
    CHECK(nui::Width(t[1]) <= res::kLineWidth);
    CHECK(t[1].size() > 10);
    CHECK(t[1].substr(t[1].size() - 9) == ": 2 picks");
    CHECK(nui::Width(t[0]) <= res::kLineWidth);
}

TEST_CASE("rogue result: made only after the pick screen and the HUD are gone, not over the game's Game Over") {
    using St = rs::State;
    CHECK_FALSE(res::Want(false, St::none, St::none, St::none, false));
    CHECK(res::Want(true, St::none, St::none, St::none, false));
    CHECK_FALSE(res::Want(true, St::none, St::made, St::none, false));     // (pick still made)
    CHECK_FALSE(res::Want(true, St::none, St::none, St::closing, false));  // (HUD being unloaded)
    CHECK_FALSE(res::Want(true, St::none, St::none, St::none, true));      // (the game's own Game Over up)
    CHECK(res::Want(true, St::made, St::none, St::none, true));            // (made: stays)
    CHECK_FALSE(res::Want(false, St::made, St::none, St::none, false));    // (the run left over/result: unloaded)
}

TEST_CASE("rogue result: the card's pad holds everything, A closes it, that A stays held until let go") {
    res::Pad pad;
    std::int32_t stick[4] = {5, 6, 7, 8};
    CHECK(pad.OnPad(0x3, stick) == 0x3);   // (closed: as it came)
    CHECK(stick[0] == 5);
    pad.Open();
    CHECK(pad.OnPad(res::kPadA, stick) == 0);   // (an A held from before: does not close)
    CHECK(pad.IsOpen());
    CHECK(stick[0] == 0);
    CHECK(pad.OnPad(1ull << 12, stick) == 0);
    CHECK(pad.OnPad(res::kPadA, stick) == 0);   // (pressed now: closes)
    CHECK_FALSE(pad.IsOpen());
    CHECK(pad.TakeClosed());
    CHECK_FALSE(pad.TakeClosed());
    CHECK(pad.OnPad(res::kPadA | 0x2, stick) == 0x2);   // (the closing A held)
    CHECK(pad.OnPad(0, stick) == 0);
    CHECK(pad.OnPad(res::kPadA, stick) == res::kPadA);   // (a new A is Link's)
}

// fix-form-held-rearm-0144 F1: a button held over the card's close (the stick click, B, ...) is no new press.
TEST_CASE("rogue result F1: buttons held over the A close stay held until each is let go") {
    constexpr std::uint64_t kB = 1ull << 1, kLS = 1ull << 4;
    res::Pad pad;
    std::int32_t stick[4] = {1, 2, 3, 4};
    pad.Open();
    CHECK(pad.OnPad(kLS | kB, stick) == 0);                 // (open: everything held)
    CHECK(pad.OnPad(kLS | kB | res::kPadA, stick) == 0);    // A closes it
    CHECK(pad.TakeClosed());
    CHECK_FALSE(pad.IsOpen());
    CHECK(pad.OnPad(kLS | kB, stick) == 0);                 // (before F1: LS | B reached the forms and Link)
    CHECK(pad.OnPad(kLS, stick) == 0);                      // B let go, LS still held: still ours
    CHECK(pad.OnPad(kLS | kB, stick) == kB);                // a NEW B is Link's; LS still ours
    CHECK(pad.OnPad(0, stick) == 0);                        // all let go
    stick[0] = 9;
    CHECK(pad.OnPad(kLS, stick) == kLS);                    // a new LS: the game's
    CHECK(stick[0] == 9);                                   // (closed: the sticks as they came)
}

TEST_CASE("rogue result F1 (review): Holding() while a button down at the close is not let go (levels keep the pad then)") {
    constexpr std::uint64_t kB = 1ull << 1;
    res::Pad pad;
    std::int32_t stick[4] = {};
    CHECK_FALSE(pad.Holding());                             // (never opened: levels off = the pad as it came)
    pad.Open();
    CHECK(pad.OnPad(kB, stick) == 0);
    CHECK_FALSE(pad.Holding());                             // (open: not a hold over a close yet)
    CHECK(pad.OnPad(kB | res::kPadA, stick) == 0);
    CHECK(pad.Holding());                                   // B + A over the close
    CHECK(pad.OnPad(kB, stick) == 0);
    CHECK(pad.Holding());
    CHECK(pad.OnPad(0, stick) == 0);
    CHECK_FALSE(pad.Holding());                             // all let go: nothing kept, no dead button
    pad.Open();
    CHECK(pad.OnPad(kB, stick) == 0);
    pad.Close();                                            // (from outside under B)
    CHECK(pad.Holding());
    CHECK(pad.OnPad(0, stick) == 0);
    CHECK_FALSE(pad.Holding());
}

TEST_CASE("rogue result F1: A alone closes, that A held, a new A is Link's (today's rule)") {
    res::Pad pad;
    std::int32_t stick[4] = {};
    pad.Open();
    CHECK(pad.OnPad(0, stick) == 0);
    CHECK(pad.OnPad(res::kPadA, stick) == 0);
    CHECK(pad.TakeClosed());
    CHECK(pad.OnPad(res::kPadA, stick) == 0);
    CHECK(pad.OnPad(0, stick) == 0);
    CHECK(pad.OnPad(res::kPadA, stick) == res::kPadA);
}

TEST_CASE("rogue result F1: never opened, every button and the sticks as they came") {
    res::Pad pad;
    for (const std::uint64_t b : std::array<std::uint64_t, 6>{0, res::kPadA, 0x2, 0x10, 0x3FFFFF, ~std::uint64_t{0}}) {
        std::int32_t stick[4] = {-7, 8, -9, 10};
        CHECK(pad.OnPad(b, stick) == b);
        CHECK(stick[0] == -7);
        CHECK(stick[3] == 10);
    }
    CHECK_FALSE(pad.TakeClosed());
    pad.Close();   // (closed when not open: nothing held)
    std::int32_t stick[4] = {};
    CHECK(pad.OnPad(0x12, stick) == 0x12);
}

TEST_CASE("rogue result F1: an A held from before the card does not close it, nor is it Link's until let go") {
    res::Pad pad;
    std::int32_t stick[4] = {};
    pad.Open();
    for (int i = 0; i < 10; ++i) CHECK(pad.OnPad(res::kPadA, stick) == 0);
    CHECK(pad.IsOpen());
    CHECK_FALSE(pad.TakeClosed());
    CHECK(pad.OnPad(0, stick) == 0);
    CHECK(pad.OnPad(res::kPadA, stick) == 0);
    CHECK(pad.TakeClosed());
}

TEST_CASE("rogue result F1: closed from outside (the run left the result) under a hold: that hold stays held") {
    constexpr std::uint64_t kB = 1ull << 1, kLS = 1ull << 4;
    res::Pad pad;
    std::int32_t stick[4] = {};
    pad.Open();
    CHECK(pad.OnPad(kB | kLS, stick) == 0);
    pad.Close();
    CHECK_FALSE(pad.TakeClosed());                          // (not by A: the result is not taken)
    CHECK(pad.OnPad(kB | kLS, stick) == 0);
    CHECK(pad.OnPad(kLS, stick) == 0);
    CHECK(pad.OnPad(0, stick) == 0);
    CHECK(pad.OnPad(kB | kLS, stick) == (kB | kLS));
    pad.Open();                                             // (opened and closed with no read: nothing held)
    pad.Close();
    CHECK(pad.OnPad(kB, stick) == kB);
}

TEST_CASE("rogue hud: the text screen made, opened direct, written, never into a shown slot, closed, unloaded") {
    FakeGame g;
    rs::Lifetime life{hud::kScreen, hud::kOwnPane};
    hud::TextScreen screen{"hud", hud::Panes(), nui::addr::kInfoOpenDirect};
    std::uint64_t t = 1000;
    // nothing asked: nothing called
    for (int i = 0; i < 5; ++i, t += 16) {
        screen.Step(g, life.Screen(), std::nullopt, t);
        life.Step(g, false, kBuild, t);
    }
    CHECK(g.calls.empty());
    // asked: made, found by our own pane, opened mode 3, every pane written
    auto texts = hud::TextsFor(Run(1, 1, 0, 6, 0, 0), {}, {});
    for (int i = 0; i < 10 && !screen.IsOpen(); ++i, t += 16) {
        g.Frame();
        screen.Step(g, life.Screen(), life.Now() == rs::State::made ? std::optional(texts) : std::nullopt, t);
        life.Step(g, true, kBuild, t);
    }
    REQUIRE(screen.IsOpen());
    CHECK(g.Count(At(rs::addr::kMake)) == 1);
    REQUIRE(g.Count(kOpenFn) == 1);
    const auto open = std::find_if(g.calls.begin(), g.calls.end(), [](const auto& c) { return c.function == kOpenFn; });
    CHECK(open->x[1] == nui::addr::kInfoOpenDirect);
    for (std::size_t i = 0; i < texts.size(); ++i) CHECK(g.texts[PaneOf(hud::Panes()[i])] == texts[i]);
    // the same texts: nothing written again
    const std::size_t sets = g.Count(At(fsa::kPaneSetMsg));
    screen.Step(g, life.Screen(), texts, t += 16);
    CHECK(g.Count(At(fsa::kPaneSetMsg)) == sets);
    // the clock changing every frame: each write goes into a slot the pane does not show (and did not just show)
    std::set<std::uint64_t> used;
    for (int i = 0; i < 60; ++i, t += 16) {
        const std::uint64_t before = g.shown_ref[PaneOf("T_NumLoop_00")];
        texts[0] = hud::Clock(static_cast<std::uint32_t>(i) * 1000);
        screen.Step(g, life.Screen(), texts, t);
        const std::uint64_t after = g.shown_ref[PaneOf("T_NumLoop_00")];
        if (after != before) used.insert(after);
    }
    for (int i = 0; i < 30; ++i, t += 16) screen.Step(g, life.Screen(), texts, t);   // (a slot frees up: the last shows)
    CHECK(used.size() <= hud::TextScreen::kSlotsPerPane);
    CHECK(g.texts[PaneOf("T_NumLoop_00")] == "0:59");   // (the last one shown, once a slot was free)
    // closed, then unloaded only once closed
    for (int i = 0; i < 20 && life.Now() != rs::State::none; ++i, t += 16) {
        g.Frame();
        screen.Step(g, life.Screen(), std::nullopt, t);
        life.Step(g, false, kBuild, t);
    }
    CHECK_FALSE(screen.IsOpen());
    CHECK(g.Count(kCloseFn) == 1);
    CHECK(g.Count(At(rs::addr::kUnload)) == 1);
    CHECK(life.Now() == rs::State::none);
}

// ---- P5: the level bar ----

namespace {

// A pretend game for the bar: the HUD's layout with (or without) Pa_RogueBar_00 and its animations, float calls kept.
struct BarGame final : nui::Game {
    static constexpr std::uint64_t kLay = 0x94000000, kPane = 0x95000000, kPlayer = 0x96000000;
    std::map<std::uint64_t, std::uint8_t> mem;
    std::map<std::string, std::uint64_t> anims;   // path -> animation
    std::map<std::uint64_t, std::int32_t> last;   // player -> its last frame
    bool has_pane = true, floats = true;
    std::uint64_t part_layout = 0;   // F14: the bar part's own layout (kPathFind's out), 0 none
    std::vector<std::pair<std::uint64_t, float>> stops;
    std::vector<std::uint64_t> shows;
    std::size_t calls = 0;

    void Anim(const std::string& name, std::int32_t frames) {
        const std::uint64_t a = 0x97000000 + anims.size() * 0x100, p = kPlayer + anims.size() * 0x100;
        anims[std::string(hud::kBarPane) + "/" + name] = a;
        Write(a + hud::addr::kAnimPlayer, &p, sizeof p);
        last[p] = frames;
    }
    // F14: an animation made in code (not in the lookup's list).
    std::uint64_t CodeAnim(std::int32_t frames) {
        const std::uint64_t a = 0x9a000000 + code_anims * 0x100, p = 0x9b000000 + code_anims * 0x100;
        ++code_anims;
        Write(a + hud::addr::kAnimPlayer, &p, sizeof p);
        last[p] = frames;
        return a;
    }
    // F14: the parts list of layout's screen (layout+0x28; head screen+0x40, each linked at part+8) with these parts.
    struct Part {
        std::uint64_t vtable;
        std::string name;
        std::uint64_t fill = 0, trace = 0;
    };
    void Parts(std::uint64_t layout, const std::vector<Part>& parts) {
        const std::uint64_t screen = layout + 0x800000, head = screen + hud::addr::kScreenParts;
        Write(layout + hud::addr::kLayoutScreen, &screen, 8);
        std::uint64_t prev = head;
        for (const Part& p : parts) {
            const std::uint64_t at = 0x98000000 + next_part++ * 0x100, link = at + hud::addr::kPartLink,
                                name = at + 0x80;
            Write(at, &p.vtable, 8);
            Write(at + hud::addr::kPartName, &name, 8);
            Write(name, p.name.c_str(), p.name.size() + 1);
            Write(at + hud::addr::kGaugeFill, &p.fill, 8);
            Write(at + hud::addr::kGaugeTrace, &p.trace, 8);
            Write(prev + 8, &link, 8);
            prev = link;
        }
        Write(prev + 8, &head, 8);
    }
    std::uint64_t GaugeVtable() const { return kMain + hud::addr::kTraceGaugeVtable; }
    std::size_t code_anims = 0, next_part = 0;
    bool Read(std::uint64_t a, void* out, std::size_t n) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = mem.find(a + i);
            if (it == mem.end()) return false;
            o[i] = it->second;
        }
        return true;
    }
    bool Write(std::uint64_t a, const void* in, std::size_t n) override {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < n; ++i) mem[a + i] = p[i];
        return true;
    }
    std::string Text(std::uint64_t a) {
        std::string s;
        for (char c; Read(a + s.size(), &c, 1) && c != 0;) s.push_back(c);
        return s;
    }
    std::optional<std::uint64_t> Call(std::uint64_t f, const std::array<std::uint64_t, 5>& x) override {
        ++calls;
        if (f == At(nui::addr::kMalloc)) return 0x90000000;
        if (f == At(fsa::kFindPane)) return x[0] == kLay && has_pane && Text(x[1]) == hud::kBarPane ? kPane : 0;
        if (f == At(hud::addr::kAnimFind)) {
            const auto it = anims.find(Text(x[1]));
            return x[0] == kLay && it != anims.end() ? it->second : 0;
        }
        if (f == At(hud::addr::kPathFind)) {
            if (x[1] != kLay || part_layout == 0 || Text(x[0]).rfind(std::string(hud::kBarPane) + "/", 0) != 0) return 0;
            Write(x[2], &part_layout, sizeof part_layout);
            return x[0];
        }
        if (f == At(hud::addr::kAnimLastFrame)) {
            const auto it = last.find(x[0]);
            return it == last.end() ? 0 : static_cast<std::uint64_t>(static_cast<std::uint32_t>(it->second));
        }
        if (f == At(hud::addr::kPaneShow)) {
            if (x[1] == 1) shows.push_back(x[0]);
            return 0;
        }
        return 0;
    }
    std::optional<std::uint64_t> CallFloat(std::uint64_t f, std::uint64_t x0, float s0) override {
        ++calls;
        if (!floats || f != At(hud::addr::kAnimStopAt)) return std::nullopt;
        stops.emplace_back(x0, s0);
        return 0;
    }
    std::uint64_t Main() const override { return kMain; }
    std::uint64_t AnimOf(const char* name) const { return anims.at(std::string(hud::kBarPane) + "/" + name); }
};

}  // namespace

TEST_CASE("rogue hud bar: xp of need -> the fill's frame (full at 0, empty at the last frame)") {
    CHECK(hud::BarFrame(0, 60, 100) == doctest::Approx(100.0f));
    CHECK(hud::BarFrame(30, 60, 100) == doctest::Approx(50.0f));
    CHECK(hud::BarFrame(45, 60, 120) == doctest::Approx(30.0f));
    CHECK(hud::BarFrame(60, 60, 100) == doctest::Approx(0.0f));
    CHECK(hud::BarFrame(90, 60, 100) == doctest::Approx(0.0f));    // (never past full)
    CHECK(hud::BarFrame(5, 0, 100) == doctest::Approx(0.0f));      // (no need: full)
    CHECK(hud::BarFrame(30, 60, 0) == doctest::Approx(0.0f));      // (no last frame read)
    CHECK(hud::BarFrame(30, 60, -4) == doctest::Approx(0.0f));
}

TEST_CASE("rogue hud bar: found, its length at the gauge's last frame, fill and trail stopped, shown once") {
    BarGame g;
    g.Anim(hud::kBarFill, 100);
    g.Anim(hud::kBarTrace, 100);
    g.Anim(hud::kBarMax, 40);
    hud::Bar bar;
    bar.Step(g, BarGame::kLay, 15, 60);
    REQUIRE(g.stops.size() == 3);
    CHECK(g.stops[0] == std::make_pair(g.AnimOf(hud::kBarMax), 40.0f));
    CHECK(g.stops[1].first == g.AnimOf(hud::kBarFill));
    CHECK(g.stops[1].second == doctest::Approx(75.0f));
    CHECK(g.stops[2].first == g.AnimOf(hud::kBarTrace));
    CHECK(g.stops[2].second == doctest::Approx(75.0f));
    CHECK(g.shows == std::vector<std::uint64_t>{BarGame::kPane});
    CHECK(bar.Shown());
    const auto lines = bar.TakeLines();
    CHECK(std::find(lines.begin(), lines.end(), "rogue: hud bar: shown") != lines.end());

    const std::size_t calls = g.calls;
    bar.Step(g, BarGame::kLay, 15, 60);   // (the same xp: nothing called)
    CHECK(g.calls == calls);
    bar.Step(g, BarGame::kLay, 30, 60);
    REQUIRE(g.stops.size() == 5);
    CHECK(g.stops[3].second == doctest::Approx(50.0f));
    CHECK(g.shows.size() == 1);           // (shown once per layout)

    bar.Step(g, 0, 0, 0);                 // (the HUD closed: forgotten, nothing called)
    CHECK(!bar.Shown());
    CHECK(g.stops.size() == 5);
    bar.Step(g, BarGame::kLay, 30, 60);   // (open again: found again, shown again)
    CHECK(g.shows.size() == 2);
}

TEST_CASE("rogue hud bar: no fill animation, no bar pane or no float calls: hidden, the numbers only, said once") {
    SUBCASE("the fill animation is not in the lookup's list (read-rogue-icon-set NOT proven)") {
        BarGame g;
        g.Anim(hud::kBarMax, 40);
        hud::Bar bar;
        bar.Step(g, BarGame::kLay, 15, 60);
        CHECK(g.stops.empty());
        CHECK(g.shows.empty());
        const auto lines = bar.TakeLines();
        REQUIRE(lines.size() == 1);
        CHECK(lines[0] == "rogue: hud bar: no FunctionalAnimGaugeRatio in Pa_RogueBar_00: the numbers only");
        const std::size_t calls = g.calls;
        bar.Step(g, BarGame::kLay, 30, 60);   // (not looked for again on this layout)
        CHECK(g.calls == calls);
        CHECK(bar.TakeLines().empty());
    }
    SUBCASE("a pack before P5") {
        BarGame g;
        g.has_pane = false;
        g.Anim(hud::kBarFill, 100);
        hud::Bar bar;
        bar.Step(g, BarGame::kLay, 15, 60);
        CHECK(g.stops.empty());
        CHECK(g.shows.empty());
        CHECK(bar.TakeLines() == std::vector<std::string>{"rogue: hud bar: no Pa_RogueBar_00 (a pack before P5): the "
                                                          "numbers only"});
    }
    SUBCASE("a game with no float calls") {
        BarGame g;
        g.floats = false;
        g.Anim(hud::kBarFill, 100);
        hud::Bar bar;
        bar.Step(g, BarGame::kLay, 15, 60);
        CHECK(g.shows.empty());
        CHECK(!bar.Shown());
    }
}

// audit-trial-run-0144 F14 (LOG 48320 "no FunctionalAnimGaugeRatio in Pa_RogueBar_00: the numbers only"): the game makes
// the gauge's Functional animations in code, in its TraceGauge part on the screen's parts list; the lookup never lists them.
TEST_CASE("rogue hud bar: the fill made in code: found on the screen's TraceGauge named Pa_RogueBar_00, driven, shown") {
    BarGame g;
    g.Anim(hud::kBarMax, 40);
    const std::uint64_t fill = g.CodeAnim(100), trace = g.CodeAnim(100), other = g.CodeAnim(50);
    g.Parts(BarGame::kLay, {{0x1234, std::string(hud::kBarPane), other, other},       // (not a TraceGauge)
                            {g.GaugeVtable(), "Pa_MpGauge_00", other, other},         // (another gauge)
                            {g.GaugeVtable(), std::string(hud::kBarPane), fill, trace}});
    hud::Bar bar;
    bar.Step(g, BarGame::kLay, 15, 60);
    REQUIRE(g.stops.size() == 3);
    CHECK(g.stops[0] == std::make_pair(g.AnimOf(hud::kBarMax), 40.0f));
    CHECK(g.stops[1].first == fill);
    CHECK(g.stops[1].second == doctest::Approx(75.0f));
    CHECK(g.stops[2].first == trace);
    CHECK(g.stops[2].second == doctest::Approx(75.0f));
    CHECK(g.shows == std::vector<std::uint64_t>{BarGame::kPane});
    CHECK(bar.Shown());
    const auto lines = bar.TakeLines();
    CHECK(std::find(lines.begin(), lines.end(),
                    "rogue: hud bar: found its TraceGauge (fill last frame 100, trail, length 40)") != lines.end());
    bar.Step(g, BarGame::kLay, 45, 60);
    REQUIRE(g.stops.size() == 5);
    CHECK(g.stops[3] == std::make_pair(fill, 25.0f));
}

TEST_CASE("rogue hud bar: the TraceGauge on the bar part's own layout when the HUD's list has none") {
    BarGame g;
    g.part_layout = 0x9c000000;
    const std::uint64_t fill = g.CodeAnim(80);
    g.Parts(BarGame::kLay, {});
    g.Parts(g.part_layout, {{g.GaugeVtable(), std::string(hud::kBarPane), fill, 0}});
    hud::Bar bar;
    bar.Step(g, BarGame::kLay, 30, 60);
    REQUIRE(g.stops.size() == 1);   // (no length animation, no trail)
    CHECK(g.stops[0] == std::make_pair(fill, 40.0f));
    CHECK(bar.Shown());
}

TEST_CASE("rogue hud bar: a parts list with no TraceGauge of ours (or a list that never ends): the numbers only") {
    BarGame g;
    const std::uint64_t other = g.CodeAnim(50);
    g.Parts(BarGame::kLay, {{g.GaugeVtable(), "Pa_MpGauge_00", other, other}, {0x1234, std::string(hud::kBarPane), other, 0}});
    hud::Bar bar;
    bar.Step(g, BarGame::kLay, 15, 60);
    CHECK(g.stops.empty());
    CHECK(g.shows.empty());
    CHECK(bar.TakeLines() ==
          std::vector<std::string>{"rogue: hud bar: no FunctionalAnimGaugeRatio in Pa_RogueBar_00: the numbers only"});

    BarGame loop;   // (a list whose last link points back at its first part, never the head: the walk stops)
    loop.Parts(BarGame::kLay, {{0x1234, "x", 0, 0}});
    const std::uint64_t first = 0x98000000 + hud::addr::kPartLink;
    loop.Write(first + 8, &first, 8);
    hud::Bar bar2;
    bar2.Step(loop, BarGame::kLay, 15, 60);
    CHECK(!bar2.Shown());
}

// ---- design-trial-hud-icons-0152 Phase 1: my picks as the HUD's item buttons ----

namespace {

// A small table: 1 Bomb Bloom (3 levels), 2 Heart Container (1), 3 Boomerang (2), 4 a combo of 1 + 3, 5 an effect row
// (of 3, 2 levels), 9 a filler, 7 no picture.
std::optional<hud::RowInfo> TestRow(std::uint8_t id) {
    switch (id) {
        case 1: return hud::RowInfo{3, false, 0, 0, false};
        case 2: return hud::RowInfo{1, false, 0, 0, false};
        case 3: return hud::RowInfo{2, false, 0, 0, false};
        case 4: return hud::RowInfo{2, true, 1, 3, false};
        case 5: return hud::RowInfo{2, false, 0, 0, false};
        case 6: return hud::RowInfo{1, false, 0, 0, false};
        case 7: return hud::RowInfo{1, false, 0, 0, false};
        case 9: return hud::RowInfo{1, false, 0, 0, true};
        default: return std::nullopt;
    }
}

std::string TestPicture(std::uint8_t id, int level) {
    if (id == 7) return {};
    return "Pic" + std::to_string(id) + (level > 1 ? "_" + std::to_string(level) : "");
}

std::vector<std::uint8_t> Ids(const hud::SlotList& l) {
    std::vector<std::uint8_t> out;
    for (const auto& s : l.shown) out.push_back(s.id);
    return out;
}

}  // namespace

TEST_CASE("rogue hud icons: my picks as slots: first taken first, levels, +k past the slots") {
    const auto l = hud::SlotsFor({{1, 2}, {2, 1}, {3, 1}, {5, 2}, {6, 1}}, TestRow, TestPicture, 4);
    CHECK(!l.text);
    CHECK(Ids(l) == std::vector<std::uint8_t>{1, 2, 3, 5});   // (an effect row is its own slot)
    CHECK(l.more == 1);
    CHECK(l.shown[0].level == "2");
    CHECK(l.shown[0].picture == "Pic1_2");    // (the pick card's picture for that level)
    CHECK(l.shown[1].level.empty());          // (a one-level row: no count, as the game shows none on single items)
    CHECK(l.shown[2].level == "1");
    const auto all = hud::SlotsFor({{1, 2}, {2, 1}}, TestRow, TestPicture, 10);
    CHECK(Ids(all) == std::vector<std::uint8_t>{1, 2});
    CHECK(all.more == 0);
    CHECK(hud::SlotsFor({}, TestRow, TestPicture, 6) == hud::SlotList{});
}

TEST_CASE("rogue hud icons: a combo I own takes its first partner's place, both partners dropped") {
    const auto l = hud::SlotsFor({{2, 1}, {1, 3}, {6, 1}, {3, 2}, {4, 1}}, TestRow, TestPicture, 6);
    CHECK(Ids(l) == std::vector<std::uint8_t>{2, 4, 6});
    CHECK(l.shown[1].level == "1");
    CHECK(l.more == 0);
    // fillers and ids of another version are no slot (the names line left them out too)
    CHECK(Ids(hud::SlotsFor({{9, 1}, {200, 1}, {2, 1}}, TestRow, TestPicture, 6)) == std::vector<std::uint8_t>{2});
}

TEST_CASE("rogue hud icons: no slots or a row with no picture: the names line (one rule, no mixed row)") {
    CHECK(hud::SlotsFor({{1, 1}}, TestRow, TestPicture, 0).text);
    const auto l = hud::SlotsFor({{1, 1}, {7, 1}}, TestRow, TestPicture, 6);
    CHECK(l.text);
    CHECK(l.shown.empty());
}

TEST_CASE("rogue hud icons: the picks line is +k (or nothing) beside the buttons, the names line without them") {
    const auto run = Run(3, 2, 1, 6, 0, 1000);
    CHECK(hud::TextsFor(run, {"Bomb Bloom 2"}, {}, 3)[3] == "+3");
    CHECK(hud::TextsFor(run, {"Bomb Bloom 2"}, {}, 0)[3].empty());
    CHECK(hud::TextsFor(run, {"Bomb Bloom 2"}, {}, std::nullopt)[3] == "Bomb Bloom 2");
    CHECK(hud::TextsFor(run, {"Bomb Bloom 2"}, {})[3] == "Bomb Bloom 2");
    CHECK(hud::IconPath(3) == "Pa_RogueIcon_03");
}

namespace {

struct IconGame final : nui::Game {
    static constexpr std::uint64_t kLay = 0x94000000, kLay2 = 0x94100000, kPart = 0x96000000, kTable = 0x97000000;
    static constexpr std::uint64_t kUiHeap = 0x70300000;
    std::map<std::uint64_t, std::uint8_t> mem;
    struct Made {
        std::uint64_t function;
        std::array<std::uint64_t, 5> x;
        std::string text;
    };
    std::vector<Made> calls;
    int icons = 4;   // Pa_RogueIcon_00.. in the layout
    std::uint64_t next_obj = 0x9a000000, next_block = 0x90000000;
    std::string last_path;
    std::map<std::uint64_t, std::string> texts;   // text pane -> what it shows
    std::map<std::uint64_t, bool> shown;          // pane -> its last show

    IconGame() { PutUiHeap(); }
    bool Read(std::uint64_t a, void* out, std::size_t n) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = mem.find(a + i);
            if (it == mem.end()) return false;
            o[i] = it->second;
        }
        return true;
    }
    bool Write(std::uint64_t a, const void* in, std::size_t n) override {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < n; ++i) mem[a + i] = p[i];
        return true;
    }
    std::string Text(std::uint64_t a) {
        std::string s;
        for (char c; Read(a + s.size(), &c, 1) && c != 0;) s.push_back(c);
        return s;
    }
    template <typename T>
    void Put(std::uint64_t a, T v) {
        Write(a, &v, sizeof v);
    }
    void PutUiHeap() {
        Put<std::uint64_t>(At(CoopUiHeap::kUiScreensSlot), 0x70000000);
        Put<std::uint64_t>(0x70000000, 0x70100000);
        Put<std::uint64_t>(0x70100000 + CoopUiHeap::kMakerOffset, 0x70200000);
        Put<std::uint64_t>(0x70200000 + CoopUiHeap::kParentOffset, kUiHeap);
        Put<std::uint64_t>(kUiHeap, At(CoopUiHeap::kVtFrame));
        Put<std::uint64_t>(kUiHeap + 0x20, 0x70400000);
        Write(0x70400000, "StaticScreenHeap", 17);
        Put<std::uint64_t>(kUiHeap + 0x28, 0x60000000);
        Put<std::uint64_t>(kUiHeap + 0x30, 29ull << 20);
        Put<std::uint64_t>(kUiHeap + 0xb0, 0x60000000);
        Put<std::uint64_t>(kUiHeap + 0xb8, 0x60000000 + (8ull << 20));
    }
    void NoUiHeap() {
        for (std::uint64_t i = 0; i < 8; ++i) mem.erase(0x70100000 + CoopUiHeap::kMakerOffset + i);
    }
    std::optional<std::uint64_t> Call(std::uint64_t f, const std::array<std::uint64_t, 5>& x) override {
        Made m{f, x, {}};
        std::uint64_t r = 0;
        if (f == At(nui::addr::kMalloc)) {
            r = next_block;
            next_block += 0x10000;
        } else if (f == At(fsa::kFindPane)) {
            m.text = Text(x[1]);
            const bool ours = m.text.rfind("Pa_RogueIcon_", 0) == 0 && std::stoi(m.text.substr(13)) < icons;
            r = ours ? PaneOf(m.text) : 0;
        } else if (f == At(fsa::kPathFind)) {
            m.text = last_path = Text(x[0]);
            Put<std::uint64_t>(x[2], kPart);
            r = 1;
        } else if (f == At(fsa::kPaneTable)) {
            r = kTable;
        } else if (f == At(fsa::kTablePane)) {
            m.text = last_path;
            r = PaneOf(last_path);
            if (last_path.find("T_ItemNum_00") != std::string::npos) Put<std::uint32_t>(r + fsa::kPaneFlags, 2u << 22);
        } else if (f == At(CoopNativeIcon::addr::kNew)) {
            r = next_obj;
            next_obj += 0x100;
            Put<std::uint8_t>(r + CoopNativeIcon::addr::kFlags, 0);
        } else if (f == At(CoopNativeIcon::addr::kSet)) {
            std::uint64_t p = 0;
            Read(x[1], &p, sizeof p);
            m.text = Text(p);
        } else if (f == At(fsa::kPaneSetMsg)) {
            std::uint64_t t = 0;
            Read(x[1], &t, sizeof t);
            texts[x[0]] = Text(t);
        } else if (f == At(hud::addr::kPaneShow)) {
            shown[x[0]] = x[1] != 0;
        }
        calls.push_back(m);
        return r;
    }
    std::optional<std::uint64_t> CallWide(std::uint64_t f, const std::array<std::uint64_t, 8>& x) override {
        calls.push_back({f, {x[0], x[1], x[2], x[3], x[4]}, {}});
        if (f == At(CoopNativeIcon::addr::kCtor)) {
            Put<std::uint64_t>(x[0] + CoopNativeIcon::addr::kPane, x[0] + 0x10000);
            Put<std::uint64_t>(x[0] + CoopNativeIcon::addr::kHolder, x[0] + 0x20000);
        }
        return 0;
    }
    std::uint64_t Main() const override { return kMain; }
    std::size_t Count(std::uint64_t f) const {
        return static_cast<std::size_t>(std::count_if(calls.begin(), calls.end(), [&](const Made& c) { return c.function == f; }));
    }
    std::vector<std::string> Sets() const {
        std::vector<std::string> out;
        for (const auto& c : calls) {
            if (c.function == At(CoopNativeIcon::addr::kSet)) out.push_back(c.text);
        }
        return out;
    }
    static std::uint64_t Button(int i) { return PaneOf(hud::IconPath(i)); }
    static std::uint64_t Digits(int i) { return PaneOf(hud::IconPath(i) + "/T_ItemNum_00"); }
    static std::uint64_t CountNode(int i) { return PaneOf(hud::IconPath(i) + "/N_Num_00"); }
};

hud::SlotList Two() {
    return hud::SlotsFor({{1, 2}, {2, 1}}, TestRow, TestPicture, 4);
}

bool Said(std::vector<std::string> lines, const std::string& part) {
    return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
}

}  // namespace

TEST_CASE("rogue hud icons: the buttons found, pictures made once, set, levels in the count digits, the rest hidden") {
    IconGame g;
    hud::Icons icons;
    CHECK(icons.Slots() == 0);
    icons.Step(g, IconGame::kLay, Two(), 1000);
    CHECK(icons.Slots() == 4);
    CHECK(g.Count(At(CoopNativeIcon::addr::kCtor)) == 4);   // (one picture object per button, on the UI heap)
    CHECK(g.Sets() == std::vector<std::string>{"Pic1_2", "Pic2"});
    CHECK(g.texts[IconGame::Digits(0)] == "2");
    CHECK(g.texts.count(IconGame::Digits(1)) == 0);
    CHECK(g.shown[IconGame::CountNode(0)]);
    CHECK(!g.shown[IconGame::CountNode(1)]);   // (a one-level row: its count hidden)
    CHECK(g.shown[IconGame::Button(0)]);
    CHECK(g.shown[IconGame::Button(1)]);
    CHECK(!g.shown[IconGame::Button(2)]);
    CHECK(!g.shown[IconGame::Button(3)]);
    CHECK(Said(icons.TakeLines(), "rogue: hud icons: 4 slots"));
    // nothing changed: no game call at all
    std::size_t n = g.calls.size();
    icons.Step(g, IconGame::kLay, Two(), 1016);
    CHECK(g.calls.size() == n);
    // a level up: its digits written (into a slot the box does not show), and its picture when the card's differs
    icons.Step(g, IconGame::kLay, hud::SlotsFor({{1, 3}, {2, 1}}, TestRow, TestPicture, 4), 1032);
    CHECK(g.texts[IconGame::Digits(0)] == "3");
    CHECK(g.Sets() == std::vector<std::string>{"Pic1_2", "Pic2", "Pic1_3"});
    // the same picture at a new level (Heart Container's stays "Pic2" here: a one-level row has no digits): no Set
    n = g.Count(At(CoopNativeIcon::addr::kSet));
    icons.Step(g, IconGame::kLay, hud::SlotsFor({{1, 3}, {2, 1}}, TestRow, TestPicture, 4), 1048);
    CHECK(g.Count(At(CoopNativeIcon::addr::kSet)) == n);
    // a load (same layout): everything written again, no new picture object
    icons.Drop();
    n = g.Count(At(CoopNativeIcon::addr::kSet));
    icons.Step(g, IconGame::kLay, Two(), 2000);
    CHECK(g.Count(At(CoopNativeIcon::addr::kCtor)) == 4);
    CHECK(g.Count(At(CoopNativeIcon::addr::kSet)) == n + 2);
    // closed (the run's end): forgotten, no call; a new layout: made anew
    n = g.calls.size();
    icons.Step(g, 0, Two(), 3000);
    CHECK(g.calls.size() == n);
    CHECK(icons.Slots() == 0);
    icons.Step(g, IconGame::kLay2, Two(), 4000);
    CHECK(g.Count(At(CoopNativeIcon::addr::kCtor)) == 8);
}

TEST_CASE("rogue hud icons: the names line: every button hidden") {
    IconGame g;
    hud::Icons icons;
    icons.Step(g, IconGame::kLay, Two(), 1000);
    hud::SlotList text;
    text.text = true;
    icons.Step(g, IconGame::kLay, text, 1016);
    for (int i = 0; i < 4; ++i) CHECK(!g.shown[IconGame::Button(i)]);
}

TEST_CASE("rogue hud icons: an older pack (no buttons) or no picture heap: no slots, the names line, said once") {
    SUBCASE("older pack") {
        IconGame g;
        g.icons = 0;
        hud::Icons icons;
        icons.Step(g, IconGame::kLay, Two(), 1000);
        icons.Step(g, IconGame::kLay, Two(), 1016);
        CHECK(icons.Slots() == 0);
        CHECK(g.Count(At(CoopNativeIcon::addr::kCtor)) == 0);
        const auto lines = icons.TakeLines();
        CHECK(std::count_if(lines.begin(), lines.end(), [](const std::string& l) {
                  return l == "rogue: hud icons: none in the layout (older pack): the names line";
              }) == 1);
    }
    SUBCASE("no heap") {
        IconGame g;
        g.NoUiHeap();
        hud::Icons icons;
        icons.Step(g, IconGame::kLay, Two(), 1000);
        CHECK(icons.Slots() == 0);
        CHECK(g.Count(At(CoopNativeIcon::addr::kNew)) == 0);
        CHECK(Said(icons.TakeLines(), "no picture heap: the names line"));
    }
}
