// SPDX-License-Identifier: GPL-3.0-or-later
// Trial of Courage P0 (design-rogue-levelup): the pick screen (hookshot/src/coop_rogue_pick_ui.h) and our screens' run
// lifetime (coop_rogue_screens.h) against a pretend game: made on the dev trigger, opened, filled, A picks, closed,
// unloaded; nothing called with no trigger (mode off); refused on another build; a make that never fills.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop_form_swap_screen.h"
#include "coop_rogue_arsenal.h"
#include "coop_rogue_level.h"
#include "coop_rogue_pick_ui.h"
#include "coop_rogue_screens.h"
#include "coop_ui_heap.h"

namespace {

namespace nui = CoopNativeUi;
namespace rs = CoopRogueScreens;
namespace ru = CoopRoguePickUi;
namespace pk = CoopRoguePick;
namespace fsa = CoopFormSwapScreen::addr;

constexpr std::uint64_t kMain = 0x80020000;
constexpr std::uint64_t kBlock = 0x90000000, kGlobal = 0x91000000, kManager = 0x91100000, kUiGlobal = 0x91200000,
                        kUiManager = 0x91300000, kScreens = 0x92000000, kOurs = 0x93000000, kBanner = 0x93100000,
                        kLayout = 0x94000000, kBannerLayout = 0x94100000, kPart = 0x96000000, kTable = 0x97000000,
                        kOpenFn = 0x804d6100, kCloseFn = 0x802f6990;

std::uint64_t At(std::uint64_t off) { return kMain + off; }

std::uint64_t PaneOf(const std::string& path) {
    std::uint64_t h = 0;
    for (char c : path) h = (h * 31 + static_cast<unsigned char>(c)) & 0xffffff;
    return 0x98000000 + h * 0x100;
}

struct FakeGame final : nui::Game {
    std::map<std::uint64_t, std::uint8_t> mem;
    struct Made {
        std::uint64_t function;
        std::array<std::uint64_t, 5> x;
    };
    std::vector<Made> calls;
    std::map<std::uint64_t, std::string> texts;   // text pane -> what was set
    std::map<std::uint64_t, bool> visible;
    std::map<std::uint64_t, std::string> pictures;   // icon part -> the name set
    void IconWords() {
        for (const auto& [off, word] : ru::addr::kIconWords) Put<std::uint32_t>(At(off), word);
    }
    std::string last_path;
    int fill_after = 1;       // steps after the make before the slot fills (-1: never)
    int pending_fill = -1;
    bool made = false;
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
        for (std::uint64_t s : {kOurs, kBanner}) {
            Put<std::uint64_t>(s, At(nui::addr::kInfoVtable));
            Put<std::uint8_t>(s + nui::addr::kScreenState, 0);
            Put<std::int8_t>(s + nui::addr::kScreenRequest, 0);
        }
        Put<std::uint64_t>(kOurs + nui::addr::kScreenLayout, kLayout);
        Put<std::uint64_t>(kBanner + nui::addr::kScreenLayout, kBannerLayout);
        List();
        PutUiHeap(8ull << 20);
    }
    // fault 9: the UI screens' parent heap (coop_ui_heap.h), a frame heap with 'largest' bytes free
    static constexpr std::uint64_t kUiHeap = 0x70300000;
    std::uint64_t ui_manager = 0;   // (the slot is the screens' manager's GOT slot: an existing chain is followed)
    void PutUiHeap(std::uint64_t largest) {
        std::uint64_t global = 0;
        if (!Read(At(CoopUiHeap::kUiScreensSlot), &global, sizeof global)) {
            global = 0x70000000;
            Put<std::uint64_t>(At(CoopUiHeap::kUiScreensSlot), global);
            Put<std::uint64_t>(global, 0x70100000);
        }
        Read(global, &ui_manager, sizeof ui_manager);
        Put<std::uint64_t>(ui_manager + CoopUiHeap::kMakerOffset, 0x70200000);
        Put<std::uint64_t>(0x70200000 + CoopUiHeap::kParentOffset, kUiHeap);
        Put<std::uint64_t>(kUiHeap, At(CoopUiHeap::kVtFrame));
        Put<std::uint64_t>(kUiHeap + 0x20, 0x70400000);
        Write(0x70400000, "StaticScreenHeap", 17);
        Put<std::uint64_t>(kUiHeap + 0x28, 0x60000000);
        Put<std::uint64_t>(kUiHeap + 0x30, 29ull << 20);
        Put<std::uint64_t>(kUiHeap + 0xb0, 0x60000000);
        Put<std::uint64_t>(kUiHeap + 0xb8, 0x60000000 + largest);
    }
    void NoUiHeap() {
        for (std::uint64_t i = 0; i < 8; ++i) mem.erase(ui_manager + CoopUiHeap::kMakerOffset + i);
    }
    void List() {   // the manager's table: the banner always, ours while made
        std::vector<std::uint64_t> s{kBanner};
        if (made) s.push_back(kOurs);
        Put<std::uint32_t>(kUiManager + nui::addr::kUiCount, static_cast<std::uint32_t>(s.size()));
        for (std::size_t i = 0; i < s.size(); ++i) Put<std::uint64_t>(kScreens + i * 8, s[i]);
    }
    void Frame() {   // the game's own frame: a make in flight fills its slot
        if (pending_fill > 0 && --pending_fill == 0) {
            made = true;
            List();
        }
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
        if (f == At(fsa::kFindPane)) {   // (also kPaneByName: one function)
            const std::string name = Text(x[1]);
            if (x[0] == kBannerLayout) return name == "T_Text_00" ? PaneOf("banner") : 0;
            return x[0] == kLayout ? PaneOf(name) : 0;
        }
        if (f == At(fsa::kPathFind)) {
            last_path = Text(x[0]);
            Put<std::uint64_t>(x[2], kPart);
            return 1;
        }
        if (f == At(CoopNativeIcon::addr::kAnimFind)) return x[0] == kLayout ? PaneOf(Text(x[1])) : 0;
        if (f == At(fsa::kPaneTable)) return kTable;
        if (f == At(fsa::kTablePane)) {
            const std::uint64_t p = PaneOf(last_path);
            if (last_path.find("/T_") != std::string::npos) Put<std::uint32_t>(p + fsa::kPaneFlags, 2u << 22);
            return p;
        }
        if (f == At(fsa::kPaneSetMsg)) {
            std::uint64_t text = 0;
            Read(x[1], &text, sizeof text);
            texts[x[0]] = Text(text);
            return 1;
        }
        if (f == At(fsa::kSetVisible)) {
            visible[x[0]] = x[1] != 0;
            return 0;
        }
        if (f == At(ru::addr::kIconPartMake)) {   // (the item choice's make: the picture and its shadow)
            std::uint64_t holder = 0;
            Read(x[0] + ru::addr::kIconLayoutAt, &holder, sizeof holder);
            if (holder == kPart) {
                Put<std::uint64_t>(x[0] + ru::addr::kIconAt, x[0] + 0x1000);
                Put<std::uint64_t>(x[0] + ru::addr::kIconShadowAt, x[0] + 0x2000);
            }
            return 0;
        }
        if (f == At(ru::addr::kIconPartSet)) {
            std::uint64_t name = 0;
            Read(x[1], &name, sizeof name);
            pictures[x[0]] = Text(name);
            return 0;
        }
        if (f == At(rs::addr::kMake)) {
            if (fill_after >= 0) pending_fill = fill_after;
            return 0;
        }
        if (f == At(rs::addr::kUnload)) {
            made = false;
            pending_fill = -1;
            List();
            return 0;
        }
        if (f == kOpenFn) Put<std::uint8_t>(x[0] + nui::addr::kScreenState, nui::addr::kStateOpen);
        if (f == kCloseFn) Put<std::uint8_t>(x[0] + nui::addr::kScreenState, 3);   // (closing: closed a frame later)
        return 0;
    }
    std::map<std::uint64_t, float> stops;   // animation -> the frame it was stopped at last
    std::optional<std::uint64_t> CallFloat(std::uint64_t f, std::uint64_t x0, float s0) override {
        if (f == At(CoopNativeIcon::addr::kAnimStopAt)) stops[x0] = s0;
        return 0;
    }
    std::uint64_t Main() const override { return kMain; }
    std::vector<Made> To(std::uint64_t f) const {
        std::vector<Made> out;
        for (const auto& c : calls) {
            if (c.function == f) out.push_back(c);
        }
        return out;
    }
    bool CalledOn(std::uint64_t screen) const {
        return std::any_of(calls.begin(), calls.end(), [&](const Made& m) {
            return (m.function == kOpenFn || m.function == kCloseFn) && m.x[0] == screen;
        });
    }
};

constexpr const char* kBuild = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348";

// Steps the dev and the pretend game until `done` or n frames (16 ms each).
template <typename F>
std::uint64_t Run(ru::Dev& dev, FakeGame& g, std::uint64_t t, int n, F done) {
    for (int i = 0; i < n && !done(); ++i, t += 16) {
        g.Frame();
        if (g.mem[kOurs + nui::addr::kScreenState] == 3) g.Put<std::uint8_t>(kOurs + nui::addr::kScreenState, 0);
        dev.Step(g, t, kBuild, true);
    }
    return t;
}

bool Has(const std::vector<std::string>& lines, const std::string& part) {
    return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
}

}  // namespace

TEST_CASE("rogue screens: the game's screen name hash (MurmurHash3 x86_32, seed 0)") {
    CHECK(rs::NameHash("CharacterMenu_00") == 0x0B98B9E5u);        // (patch 0087's)
    CHECK(rs::NameHash("CharacterCustomize_00") == 0xCCDEBFEAu);
    CHECK(rs::NameHash("LoadingFade_00") == 0x012ea343u);          // (patch 0079's)
}

TEST_CASE("rogue pick ui: the view's slots, arrows, name and lines") {
    pk::View v;
    v.slots = {pk::kNone, 0, 1};
    v.caption = "Bomb Bloom";
    v.level = 3;
    v.seconds_left = 12;
    v.arrows = true;
    const ru::Shown s = ru::ShownFor(v);
    CHECK(s.slots == std::array<bool, 3>{false, true, true});
    CHECK(s.arrows);
    CHECK(s.name == "Bomb Bloom");
    CHECK(s.lines[0] == "Choose one");
    CHECK(s.lines[1] == "Level 3   12 s");
    CHECK(s.reroll.empty());   // (no rerolls left in this view)
    CHECK(s.skip == "Skip");
    CHECK(ru::SlotPath(2) == "Pa_RogueSlot_02");
    CHECK(ru::LineText(1, 1) == "Pa_RogueLine_1/T_Text_01");
}

TEST_CASE("rogue pick ui: '/rogue offer <id>' takes a card id 1-255 in decimal, and nothing is forced unless set") {
    CHECK(ru::OfferId("239") == std::optional<std::uint8_t>(239));
    CHECK(ru::OfferId("1") == std::optional<std::uint8_t>(1));
    CHECK(ru::OfferId("255") == std::optional<std::uint8_t>(255));
    CHECK_FALSE(ru::OfferId(""));
    CHECK_FALSE(ru::OfferId("0"));
    CHECK_FALSE(ru::OfferId("256"));
    CHECK_FALSE(ru::OfferId("0xEF"));
    CHECK_FALSE(ru::OfferId("-1"));
    CHECK_FALSE(ru::OfferId("2390"));
    CHECK(ru::TakeForced() == 0);   // (no dev switch in the tests: OnChat says false, so nothing is ever set)
    CHECK_FALSE(ru::OnChat("/rogue offer 239"));
    CHECK(ru::TakeForced() == 0);
}

TEST_CASE("rogue pick ui: mode off (no trigger): nothing is made, nothing called") {
    FakeGame g;
    ru::Dev dev;
    Run(dev, g, 1000, 200, [] { return false; });
    CHECK(g.calls.empty());
    CHECK(dev.ScreenState() == rs::State::none);
    CHECK_FALSE(dev.Busy());
    std::int32_t s[4] = {5, 6, 7, 8};
    CHECK(dev.OnPad(pk::kPadA | pk::kPadLeft, s, 2000) == (pk::kPadA | pk::kPadLeft));   // (the pad as it came)
    CHECK(s[0] == 5);
}

TEST_CASE("rogue pick ui: the trigger makes the screen, opens and fills it, A picks, it closes, then unloads") {
    FakeGame g;
    g.fill_after = 3;
    ru::Dev dev;
    dev.Request();
    std::uint64_t t = Run(dev, g, 1000, 10, [&] { return dev.ScreenState() == rs::State::made; });
    REQUIRE(dev.ScreenState() == rs::State::made);
    const auto makes = g.To(At(rs::addr::kMake));
    REQUIRE(makes.size() == 1);
    CHECK(makes[0].x[0] == kManager);
    CHECK(makes[0].x[1] == rs::NameHash("CoopRoguePick_00"));
    auto lines = dev.TakeLines();
    CHECK(Has(lines, "rogue: pick asked: level 2"));
    CHECK(Has(lines, "rogue: screen CoopRoguePick_00 made after"));
    CHECK(dev.TakeHeapAsk());
    t = Run(dev, g, t, 3, [] { return false; });
    CHECK(g.To(kOpenFn).size() == 1);
    CHECK(g.To(kOpenFn)[0].x[0] == kOurs);
    CHECK_FALSE(g.CalledOn(kBanner));   // (never a screen not ours)
    CHECK(g.texts[PaneOf("Pa_RogueLine_0/T_Text_00")] == "Choose one");
    CHECK(g.texts[PaneOf("Pa_RogueLine_1/T_Text_01")] == "Level 2   30 s");
    CHECK(g.texts[PaneOf("Pa_Guide_01/T_Guide_00")] == "Reroll (2)");
    CHECK(g.texts[PaneOf("Pa_Guide_02/T_Guide_00")] == "Skip");
    CHECK(g.visible[PaneOf("A_Guide_00")]);            // (the X guide shows, the heading in its place not)
    CHECK_FALSE(g.visible[PaneOf("Pa_RogueLine_0")]);
    CHECK(g.To(At(ru::addr::kIconPartMake)).empty());  // (the icon calls' words not as checked: no pictures)
    CHECK(Has(dev.TakeLines(), "pictures off"));
    CHECK_FALSE(g.texts[PaneOf("Pa_SlideListB_00/T_Text_00")].empty());
    CHECK(g.visible[PaneOf("Pa_RogueSlot_00")]);
    CHECK_FALSE(g.visible[PaneOf("Pa_RogueSlot_01/N_ReplaceIcon_00")]);
    t += pk::kGuardMs;   // (up long enough for a press to count: fix-trial-pick-press-guard-0153)
    // Link stands still: the pad is held while it is open
    std::int32_t s[4] = {100, 100, 100, 100};
    CHECK(dev.OnPad(pk::kPadRight, s, t) == 0);
    CHECK(s[0] == 0);
    t = Run(dev, g, t, 1, [] { return false; });
    CHECK(dev.OnPad(0, s, t) == 0);
    CHECK(dev.OnPad(pk::kPadA, s, t + 1) == 0);
    lines = dev.TakeLines();
    CHECK(Has(lines, "rogue: pick 1 ("));
    CHECK(dev.OnPad(pk::kPadA, s, t + 2) == 0);           // (the picking A held until let go)
    CHECK(dev.OnPad(0, s, t + 3) == 0);
    CHECK(dev.OnPad(pk::kPadA, s, t + 4) == pk::kPadA);   // (Link's again)
    t = Run(dev, g, t, 20, [&] { return dev.ScreenState() == rs::State::none; });
    CHECK(dev.ScreenState() == rs::State::none);
    CHECK(g.To(kCloseFn).size() == 1);
    const auto unloads = g.To(At(rs::addr::kUnload));
    REQUIRE(unloads.size() == 1);
    CHECK(unloads[0].x[1] == rs::NameHash("CoopRoguePick_00"));
    CHECK_FALSE(g.made);
    lines = dev.TakeLines();
    CHECK(Has(lines, "rogue: pick screen: closed"));
    CHECK(Has(lines, "unloaded (not needed)"));
    // (unloaded only once closed: the close came first)
    std::size_t close_at = 0, unload_at = 0;
    for (std::size_t i = 0; i < g.calls.size(); ++i) {
        if (g.calls[i].function == kCloseFn) close_at = i;
        if (g.calls[i].function == At(rs::addr::kUnload)) unload_at = i;
    }
    CHECK(close_at < unload_at);
    CHECK_FALSE(dev.Busy());
}

TEST_CASE("rogue pick ui: at timer 0 the auto-pick, and a second pick makes the screen again") {
    FakeGame g;
    ru::Dev dev;
    dev.Request();
    std::uint64_t t = Run(dev, g, 1000, 10, [&] { return dev.ScreenState() == rs::State::made; });
    t = Run(dev, g, t, 3000, [&] { return !dev.Busy(); });
    CHECK(Has(dev.TakeLines(), ", auto)"));
    dev.Request();
    Run(dev, g, t, 10, [&] { return dev.ScreenState() == rs::State::made; });
    CHECK(g.To(At(rs::addr::kMake)).size() == 2);
}

TEST_CASE("rogue pick ui: another build or another word: nothing called, the pick taken by its auto-pick") {
    for (const bool word : {false, true}) {
        FakeGame g;
        if (word) g.Put<std::uint32_t>(At(0x3bc723c), 0xd503201f);
        ru::Dev dev;
        dev.Request();
        for (int i = 0; i < 5; ++i) dev.Step(g, 1000 + i * 16, word ? kBuild : "0123456789abcdef", true);
        CHECK(g.To(At(rs::addr::kMake)).empty());
        CHECK(g.To(At(rs::addr::kUnload)).empty());
        CHECK(Has(dev.TakeLines(), "not made"));
        const auto notices = dev.TakeNotices();
        REQUIRE(notices.size() == 1);
        CHECK(notices[0].find("no pick screen") != std::string::npos);
        CHECK_FALSE(dev.Busy());
    }
}

TEST_CASE("rogue pick ui: a make that never fills: polled up to 3 s, then not made and unloaded") {
    FakeGame g;
    g.fill_after = -1;
    ru::Dev dev;
    dev.Request();
    std::uint64_t t = 1000;
    dev.Step(g, t, kBuild, true);
    CHECK(g.To(At(rs::addr::kMake)).size() == 1);
    dev.Step(g, t + rs::kMakeWaitMs - 1, kBuild, true);
    CHECK(g.To(At(rs::addr::kUnload)).empty());
    dev.Step(g, t + rs::kMakeWaitMs, kBuild, true);
    CHECK(g.To(At(rs::addr::kUnload)).size() == 1);
    const auto lines = dev.TakeLines();
    CHECK(Has(lines, "rogue: screen CoopRoguePick_00 not made"));
    CHECK(Has(lines, ", auto)"));
    CHECK(g.To(kOpenFn).empty());
}

TEST_CASE("rogue pick ui P4: the game's icon name of an offer") {
    namespace lv = CoopRogueLevel;
    CHECK(ru::PictureOf(lv::kGrantBow, 1) == "Weapon_Range_Bow");
    CHECK(ru::PictureOf(lv::kGrantBow, 3) == "Item_Quiver_Large");
    CHECK(ru::PictureOf(lv::kGrantSlingshot, 1) == "Weapon_Range_SlingShot");
    CHECK(ru::PictureOf(lv::kGrantMagic, 2) == "Item_FairyBless_MPDouble");
    CHECK(ru::PictureOf(lv::kGrantMirrorShield, 1) == "Weapon_Shield_Mirror");
    CHECK(ru::PictureOf(lv::kGrantFairy, 1) == "Item_Bottle_Fairy");   // (design-rogue-core-p2-rows-0145 A)
    CHECK(ru::PictureOf(0, 1).empty());
}

TEST_CASE("rogue pick ui P4: pictures made once per slot and set by name, X rerolls, B skips") {
    FakeGame g;
    g.IconWords();
    ru::Dev dev;
    dev.Request();
    std::uint64_t t = Run(dev, g, 1000, 10, [&] { return dev.ScreenState() == rs::State::made; });
    t = Run(dev, g, t, 3, [] { return false; });
    const auto makes = g.To(At(ru::addr::kIconPartMake));
    REQUIRE(makes.size() == 3);
    for (const auto& m : makes) {
        std::uint64_t holder = 0;
        g.Read(m.x[0] + ru::addr::kIconLayoutAt, &holder, sizeof holder);
        CHECK(holder == kPart);
        CHECK(m.x[1] == FakeGame::kUiHeap);   // (fault 9: never heap 0, the thread's current heap)
    }
    const auto sets = g.To(At(ru::addr::kIconPartSet));
    REQUIRE_FALSE(sets.empty());
    for (const auto& s : sets) CHECK(s.x[2] == 1);   // (hidden until the texture is in)
    int shown = 0;
    for (int i = 0; i < 3; ++i) {
        const std::string slot = ru::SlotPath(i);
        if (g.visible[PaneOf(slot + "/N_ReplaceIcon_00")]) ++shown;
    }
    CHECK(shown == static_cast<int>(g.pictures.size()));
    for (const auto& [part, name] : g.pictures) CHECK(name.rfind("Item_", 0) == 0);
    std::int32_t s[4] = {0, 0, 0, 0};
    t += pk::kGuardMs;   // (up long enough for a press to count: fix-trial-pick-press-guard-0153)
    CHECK(dev.OnPad(pk::kPadX, s, t) == 0);
    t = Run(dev, g, t, 2, [] { return false; });
    auto lines = dev.TakeLines();
    CHECK(Has(lines, "rogue: reroll 1 level 2, offers"));
    CHECK(Has(lines, ", 1 left"));
    CHECK(g.texts[PaneOf("Pa_Guide_01/T_Guide_00")] == "Reroll (1)");
    CHECK(g.To(At(ru::addr::kIconPartMake)).size() == 3);   // (made once per layout)
    t += pk::kRerollGuardMs;
    CHECK(dev.OnPad(0, s, t) == 0);
    CHECK(dev.OnPad(pk::kPadB, s, t + 1) == 0);
    lines = dev.TakeLines();
    CHECK(Has(lines, "rogue: pick skipped (level 2)"));
    CHECK_FALSE(Has(lines, "rogue: pick 0 ("));
}

TEST_CASE("rogue pick ui: each card's picture at its item's own size (fix-trial-images-0152)") {
    FakeGame g;
    g.IconWords();
    g.made = true;
    g.List();
    ru::Screen screen;
    ru::Shown s;
    s.slots = {true, true, true};
    s.pictures = {"Item_DekuNut", "Weapon_Range_SlingShot", "Item_Boomerang"};
    screen.Step(g, kOurs, s);
    const auto at = [&](int slot) { return g.stops[PaneOf(ru::SlotPath(slot) + "/ItemPattern")]; };
    CHECK(at(0) == 6.0f);   // (the game's own frames: f_80a96170)
    CHECK(at(1) == 1.0f);
    CHECK(at(2) == 3.0f);
    s.pictures[0] = "Item_Bombchu";   // (a reroll: the new item's)
    screen.Step(g, kOurs, s);
    CHECK(at(0) == 5.0f);
    CHECK(at(1) == 1.0f);
    // no card's picture is left at frame 0, scale 1.0: far over its box
    for (int id = 1; id < 256; ++id) {
        for (int level = 1; level <= 3; ++level) {
            const auto name = ru::PictureOf(static_cast<std::uint8_t>(id), level);
            if (name.empty()) continue;
            INFO(name);
            CHECK(CoopNativeIcon::TileFrame(name) >= 1.0f);
        }
    }
    for (const auto name : ru::kMadeNames) CHECK(CoopNativeIcon::TileFrame(name) == 1.0f);
    CHECK(CoopNativeIcon::TileFrame("Item_Bomb") == 4.0f);
    CHECK(CoopNativeIcon::TileFrame("Item_BombBag_Small") == 1.0f);
    CHECK(CoopNativeIcon::TileFrame("Item_Bottle_Fairy") == 23.0f);
    CHECK(CoopNativeIcon::TileFrame("Armor_Child_Mask_Goron") == 28.0f);
}

TEST_CASE("rogue pick ui P4: after a load the pictures are made again, with no rerolls left the heading shows") {
    FakeGame g;
    g.IconWords();
    g.made = true;
    g.List();
    ru::Screen screen;
    ru::Shown s;
    s.slots = {true, true, true};
    s.pictures = {"Item_Bomb", "", "Weapon_Range_Bow"};
    s.reroll = "Reroll (2)";
    s.skip = "Skip";
    screen.Step(g, kOurs, s);
    CHECK(g.To(At(ru::addr::kIconPartMake)).size() == 3);
    CHECK(g.To(At(ru::addr::kIconPartSet)).size() == 2);
    CHECK_FALSE(g.visible[PaneOf("Pa_RogueSlot_01/N_ReplaceIcon_00")]);
    CHECK(g.visible[PaneOf("Pa_RogueSlot_02/N_ReplaceIcon_00")]);
    screen.Step(g, kOurs, s);   // (nothing new: nothing called)
    CHECK(g.To(At(ru::addr::kIconPartSet)).size() == 2);
    screen.DropPictures();   // (a load: the same layout keeps its objects, names set again; fault 9d)
    screen.Step(g, kOurs, s);
    CHECK(g.To(At(ru::addr::kIconPartMake)).size() == 3);
    CHECK(g.To(At(ru::addr::kIconPartSet)).size() == 4);
    screen.ForgetPictures();   // (the screen made again: made anew)
    screen.Step(g, kOurs, s);
    CHECK(g.To(At(ru::addr::kIconPartMake)).size() == 6);
    CHECK(g.To(At(ru::addr::kIconPartSet)).size() == 6);
    s.reroll.clear();
    screen.Step(g, kOurs, s);
    CHECK_FALSE(g.visible[PaneOf("A_Guide_00")]);
    CHECK(g.visible[PaneOf("Pa_RogueLine_0")]);
}

TEST_CASE("rogue pick ui: closed after a load or the title: only the screen found again is called") {
    FakeGame g;
    g.made = true;
    g.List();
    ru::Screen screen;
    ru::Shown s;
    s.slots = {true, true, true};
    screen.Step(g, kOurs, s);
    REQUIRE(screen.IsOpen());
    screen.Step(g, 0, std::nullopt);   // (kept-screen-close-0153: not found since: perhaps freed)
    CHECK_FALSE(screen.IsOpen());
    CHECK(g.To(kCloseFn).empty());
    screen.Step(g, kOurs, std::nullopt);
    screen.Step(g, kOurs, std::nullopt);
    CHECK(g.To(kCloseFn).size() == 1);
}

TEST_CASE("rca-trial-levelup-crash-0144 fault 9: a heap that is not StaticScreenHeap: no make, names only") {
    FakeGame g;
    g.IconWords();
    g.made = true;
    g.List();
    g.PutUiHeap(1ull << 20);
    g.Write(0x70400000, "OtherHeap", 10);   // (a wrong pointer chain: never handed to the game's allocator)
    ru::Screen screen;
    ru::Shown s;
    s.slots = {true, true, true};
    s.pictures = {"Item_Bomb", "", ""};
    screen.Step(g, kOurs, s);
    CHECK(g.To(At(ru::addr::kIconPartMake)).empty());
    CHECK(screen.IsOpen());
    CHECK(Has(screen.TakeLines(), "rogue: pick screen: pictures off: not the screens' heap"));
}

TEST_CASE("rca-trial-levelup-crash-0144 fault 9: no readable heap or a full one: no make, names only, the screen filled") {
    for (const bool readable : {false, true}) {
        FakeGame g;
        g.IconWords();
        g.made = true;
        g.List();
        if (readable) g.PutUiHeap(16 * 1024);   // (largest block 16 KB: under CoopNativeIcon::kMinBlock)
        else g.NoUiHeap();
        ru::Screen screen;
        ru::Shown s;
        s.slots = {true, true, true};
        s.name = "Bombs";
        s.pictures = {"Item_Bomb", "", "Weapon_Range_Bow"};
        screen.Step(g, kOurs, s);
        CHECK(g.To(At(ru::addr::kIconPartMake)).empty());
        CHECK(g.To(At(ru::addr::kIconPartSet)).empty());
        CHECK(screen.IsOpen());
        CHECK(g.texts[PaneOf("Pa_SlideListB_00/T_Text_00")] == "Bombs");
        CHECK_FALSE(g.visible[PaneOf("Pa_RogueSlot_00/N_ReplaceIcon_00")]);
        const auto lines = screen.TakeLines();
        CHECK(Has(lines, readable ? "rogue: pick screen: pictures off: heap full: ui screens' heap"
                                  : "rogue: pick screen: pictures off: no heap"));
        CHECK(Has(lines, "rogue: pick screen: slot 0 picture Item_Bomb not shown"));   // (fault 12: never silent)
        CHECK_FALSE(Has(lines, "rogue: pick screen: slot 1 picture"));
    }
    FakeGame g;   // (a readable heap with room: the line names it)
    g.IconWords();
    g.made = true;
    g.List();
    ru::Screen screen;
    ru::Shown s;
    s.slots = {true, true, true};
    s.pictures = {"Item_Bomb", "", ""};
    screen.Step(g, kOurs, s);
    CHECK(Has(screen.TakeLines(), "rogue: pick screen: pictures on ui screens' heap 0x70300000"));
}

TEST_CASE("rogue pick ui P1b: an item upgrade shows its item's own icon") {
    namespace lv = CoopRogueLevel;
    auto id_of = [](std::string_view arsenal) -> std::uint8_t {
        for (const auto& r : lv::Table()) {
            if (lv::ArsenalId(r.id) == arsenal) return r.id;
        }
        return 0;
    };
    CHECK(ru::PictureOf(id_of("bomb_arrows"), 1) == "Item_Arrow_Normal");
    CHECK(ru::PictureOf(id_of("razor_boomerang"), 2) == "Item_Boomerang");
    CHECK(ru::PictureOf(id_of("heavy_hammer"), 1) == "Item_Hammer");
    CHECK(ru::PictureOf(id_of("spin_burst"), 1) == "Weapon_Sword_Kokiri");
    CHECK(ru::PictureOf(id_of("bloom_echo"), 1) == "Item_Bomb");     // (W2: Bomb Bloom's own)
    CHECK(ru::PictureOf(id_of("bloom_powder"), 2) == "Item_Bomb");
}

TEST_CASE("rogue pick ui W1b: the card says what the offer does, with and without rerolls left") {
    pk::View v;
    v.slots = {pk::kNone, 0, 1};
    v.caption = "Titan's Hammer  Lv 1";
    v.about = "Hammer blows take far more";
    v.level = 3;
    v.seconds_left = 12;
    ru::Shown s = ru::ShownFor(v);
    CHECK(s.lines[0] == "Hammer blows take far more");
    CHECK(s.lines[1] == "Level 3   12 s");
    v.rerolls_left = 2;   // (the X guide is in the heading's place: the line under the name says it)
    s = ru::ShownFor(v);
    CHECK(s.lines[1] == "Hammer blows take far more   12 s");
    v.about.clear();
    s = ru::ShownFor(v);
    CHECK(s.lines[0] == "Choose one");
    CHECK(s.lines[1] == "Level 3   12 s");
    // Every caption of the table fits whole; a longer one is cut at a space.
    for (const auto& a : CoopRogueArsenal::kRows) {
        CAPTURE(std::string(a.id));
        v.about = std::string(a.caption);
        if (v.about.empty()) continue;
        s = ru::ShownFor(v);
        CHECK(s.lines[0] == v.about);
        CHECK(s.lines[1] == v.about + "   12 s");
        CHECK(s.lines[1].size() < ru::Screen::kTextBytes);
    }
    v.about.clear();
    for (int i = 0; i < 60; ++i) v.about += "word ";
    s = ru::ShownFor(v);
    for (const auto& line : s.lines) {
        CHECK(nui::Width(line) <= ru::kLineWidth);
        CHECK(line.find("word...") != std::string::npos);
    }
}

TEST_CASE("rogue pick ui W1b: the arms' and the weapon rows' pictures") {
    namespace lv = CoopRogueLevel;
    CHECK(ru::PictureOf(lv::kGrantBiggoron, 1) == "Weapon_Sword_Biggoron");
    CHECK(ru::PictureOf(lv::kGrantHammer, 1) == "Item_Hammer");
    CHECK(ru::PictureOf(lv::kGrantSticks, 1) == "Item_DekuStick");
    CHECK(ru::PictureOf(lv::kGrantBoomerang, 1) == "Item_Boomerang");
    for (const auto& r : lv::Table()) {   // (every item row shows its item)
        if (r.kind == lv::Kind::item) CHECK_MESSAGE(!ru::PictureOf(r.id, 1).empty(), std::string(r.name));
        if (lv::ArsenalId(r.id) == "master_edge") CHECK(ru::PictureOf(r.id, 1) == "Weapon_Sword_Master");
        if (lv::ArsenalId(r.id) == "great_edge") CHECK(ru::PictureOf(r.id, 1) == "Weapon_Sword_Biggoron");
    }
}

// The game's own UI/Tex/Icon (1.1.1), all 129 files, read from the .nup's file list 12-18 (tools/puppet_pack/nup.py
// listdir): a picture name not in it is an empty frame in game (rca-trial-pick-picture-0144 fault 12).
constexpr std::array<std::string_view, 129> kGameIcons{
    "Animal_Fish_Bass", "Armor_Adult_Gauntlet_Gold", "Armor_Adult_Gauntlet_Silver", "Armor_Adult_Goron",
    "Armor_Adult_HeavyBoot", "Armor_Adult_HoverBoot", "Armor_Adult_Normal", "Armor_Adult_Zora",
    "Armor_Child_Gauntlet_Goron", "Armor_Child_Mask_Amiibo0", "Armor_Child_Mask_Amiibo1", "Armor_Child_Mask_Bunny",
    "Armor_Child_Mask_Gerudo", "Armor_Child_Mask_Goron", "Armor_Child_Mask_Keaton", "Armor_Child_Mask_Skull",
    "Armor_Child_Mask_Spooky", "Armor_Child_Mask_Truth", "Armor_Child_Mask_Zora", "Armor_GlassTruth",
    "Item_AgonyStone", "Item_AlarmCucco", "Item_Arrow_Fire", "Item_Arrow_Fire_PouchIcon", "Item_Arrow_Ice",
    "Item_Arrow_Ice_PouchIcon", "Item_Arrow_Light", "Item_Arrow_Light_PouchIcon", "Item_Arrow_Normal",
    "Item_Arrow_Normal_PouchIcon", "Item_Bomb", "Item_BombBag_Large", "Item_BombBag_Medium", "Item_BombBag_Small",
    "Item_Bombchu", "Item_Boomerang", "Item_Bottle", "Item_Bottle_BigPoe", "Item_Bottle_BlueFire",
    "Item_Bottle_BluePotion", "Item_Bottle_Bug", "Item_Bottle_Fairy", "Item_Bottle_Fish", "Item_Bottle_GreenPotion",
    "Item_Bottle_HalfMilk", "Item_Bottle_Letter", "Item_Bottle_Milk", "Item_Bottle_Poe", "Item_Bottle_RedPotion",
    "Item_BrokenSword", "Item_BulletBag_Large", "Item_BulletBag_Medium", "Item_BulletBag_Small", "Item_ClaimCheck",
    "Item_CojiroCucco", "Item_DekuNut", "Item_DekuSeed", "Item_DekuStick", "Item_DinFire", "Item_Dungeon_BossKey",
    "Item_Dungeon_Compass", "Item_Dungeon_Map", "Item_Dungeon_SmallKey", "Item_EyeDrop", "Item_EyeballFrog",
    "Item_FairyBless_DefenseDouble", "Item_FairyBless_MP", "Item_FairyBless_MPDouble", "Item_FaroreWind",
    "Item_FishingRod", "Item_Hammer", "Item_Hammer_PouchIcon", "Item_Hookshot", "Item_Longshot", "Item_MagicBean",
    "Item_NayruLove", "Item_NutBag_Large", "Item_NutBag_Medium", "Item_NutBag_Small", "Item_Ocarina_Fairy",
    "Item_Ocarina_Time", "Item_Ocarina_Time_PouchIcon", "Item_OddMushroom", "Item_OddPowder", "Item_PoacherSaw",
    "Item_PocketCucco", "Item_PocketEgg", "Item_Prescription", "Item_Quiver_Large", "Item_Quiver_Medium",
    "Item_Quiver_Small", "Item_Scale_Gold", "Item_Scale_Silver", "Item_ScrubBusinessSeed", "Item_StickBag_Large",
    "Item_StickBag_Medium", "Item_StickBag_Small", "Item_Token_Gerudo", "Item_Token_Gold", "Item_Wallet_Large",
    "Item_Wallet_Medium", "Item_Wallet_Small", "Item_WeirdEgg", "Item_ZeldaLetter",
    "Land_Gerudo_HorsebackArcheryTarget_A_01", "Obj_Armor_Child_Normal", "Obj_Rupee_Blue", "Obj_Rupee_Gold",
    "Obj_Rupee_Green", "Obj_Rupee_Purple", "Obj_Rupee_Red", "Obj_Shop_TargetPrize_A_01",
    "Obj_ZoraDomain_DivingGame_A_01", "Pouch_FishingRod_SinkingLure", "Pouch_Range_BowAndArrow_Fire",
    "Pouch_Range_BowAndArrow_Ice", "Pouch_Range_BowAndArrow_Light", "Weapon_Lure", "Weapon_Range_Bow",
    "Weapon_Range_SlingShot", "Weapon_Shield_Deku", "Weapon_Shield_Hylian", "Weapon_Shield_Mirror",
    "Weapon_SinkingLure", "Weapon_Sword_Biggoron", "Weapon_Sword_BrokenGiant", "Weapon_Sword_Giant",
    "Weapon_Sword_Kokiri", "Weapon_Sword_Master",
};

TEST_CASE("rca-trial-pick-picture-0144 fault 12: every row of the table has a picture of the game's own icons") {
    namespace lv = CoopRogueLevel;
    namespace ar = CoopRogueArsenal;
    const auto in_game = [](std::string_view name) {
        return std::find(kGameIcons.begin(), kGameIcons.end(), name) != kGameIcons.end();
    };
    for (std::size_t i = 0; i < ar::kRows.size(); ++i) {   // (live and trial rows: the dev pick shows trial ones)
        const auto id = static_cast<std::uint8_t>(i + 1);
        for (int level = 1; level <= ar::kRows[i].max_level; ++level) {
            CAPTURE(std::string(ar::kRows[i].id));
            CAPTURE(level);
            const std::string_view pic = ru::PictureOf(id, level);
            CHECK_FALSE(pic.empty());
            CHECK(in_game(pic));
        }
    }
    for (const auto& r : lv::Table()) {   // (grants and fillers too)
        for (int level = 1; level <= r.max_level; ++level) {
            CAPTURE(std::string(r.name));
            CAPTURE(level);
            const std::string_view pic = ru::PictureOf(r.id, level);
            CHECK_FALSE(pic.empty());
            CHECK(in_game(pic));
        }
    }
    CHECK(ru::PictureOf(lv::kGrantHeart, 1) == "Item_Bottle_RedPotion");   // (the stand-ins: no heart icon in the game)
    CHECK(ru::PictureOf(lv::kFillerAmmo, 1) == "Item_Quiver_Small");
    // An id of another version: no picture, said once.
    CHECK(ru::PictureOf(0, 1).empty());
    CHECK(ru::NoPictureLine(0, "?") == "rogue: pick screen: no picture for kind 0 ?");
    CHECK(ru::NoPictureLine(0, "?").empty());
    CHECK(ru::NoPictureLine(lv::kGrantHeart, "Heart Container").empty());   // (a row with a picture: no line)
}

TEST_CASE("design-trial-pictures-0145: the pack's made pictures (PackPictures, PictureFor, PackLine)") {
    namespace lv = CoopRogueLevel;
    namespace ar = CoopRogueArsenal;
    // PackPictures: the "pick_icons" list, as PackMarks reads its own.
    CHECK(ru::PackPictures(R"({"maps": 3, "pick_icons": ["CoopPick_Heart", "CoopPick_MagicJar_Large"], "x": 1})") ==
          std::vector<std::string>{"CoopPick_Heart", "CoopPick_MagicJar_Large"});
    CHECK(ru::PackPictures(R"({"maps": 3, "talk_marks": ["typing"]})").empty());   // (an older pack: no key)
    CHECK(ru::PackPictures(R"({"pick_icons": []})").empty());
    CHECK(ru::PackPictures(R"({"pick_icons": ["CoopPick_Heart", "CoopPick_Ma)").empty());   // (broken: no end)
    CHECK(ru::PackPictures(R"({"pick_icons": ["CoopPick_Heart, "x"]})").empty());          // (broken: odd quotes)
    CHECK(ru::PackPictures(R"({"pick_icons": "CoopPick_Heart"})").empty());               // (not a list)
    CHECK(ru::PackPictures(R"({"pick_icons": ["CoopPick_Heart"], "other": ["CoopPick_MagicJar_Small"]})") ==
          std::vector<std::string>{"CoopPick_Heart"});   // (only its own list)

    const auto id_of = [](std::string_view row) {
        for (std::size_t i = 0; i < ar::kRows.size(); ++i) {
            if (ar::kRows[i].id == row) return static_cast<std::uint8_t>(i + 1);
        }
        return std::uint8_t{0};
    };
    struct Case {
        std::uint8_t id;
        std::string_view made;   // ("" : a KEEP row)
    };
    const std::vector<Case> rows{
        {lv::kGrantHeart, "CoopPick_HeartContainer"}, {id_of("heart_vessel"), "CoopPick_HeartContainer"},
        {lv::kFillerHeart, "CoopPick_Heart"},         {lv::kFillerMagic, "CoopPick_MagicJar_Small"},
        {id_of("magic_font"), "CoopPick_MagicJar_Large"},
        {lv::kFillerAmmo, ""},                        {id_of("fairys_favor"), ""},
        {id_of("fairy_fountain"), ""},                {id_of("embrace"), ""},
        {id_of("great_fairys_gift"), ""},             {id_of("fortitude"), ""},
        {id_of("magnet"), ""},                        {id_of("swiftness"), ""},
    };
    REQUIRE(rows.size() == 13);
    const std::vector<std::string> none;
    const std::vector<std::string> full{"CoopPick_HeartContainer", "CoopPick_Heart", "CoopPick_MagicJar_Small",
                                        "CoopPick_MagicJar_Large"};
    const std::vector<std::string> heart_only{"CoopPick_Heart"};
    int made = 0;
    for (const auto& c : rows) {
        CAPTURE(int(c.id));
        REQUIRE(c.id != 0);
        CHECK_FALSE(ru::PictureOf(c.id, 1).empty());
        CHECK(ru::PictureFor(c.id, 1, none) == ru::PictureOf(c.id, 1));
        CHECK(ru::PictureFor(c.id, 1, full) == (c.made.empty() ? ru::PictureOf(c.id, 1) : c.made));
        CHECK(ru::PictureFor(c.id, 1, heart_only) ==
              (c.made == "CoopPick_Heart" ? std::string_view("CoopPick_Heart") : ru::PictureOf(c.id, 1)));
        made += c.made.empty() ? 0 : 1;
    }
    CHECK(made == 5);
    // A listed name that is no made name of ours is ignored (here or on another row).
    const std::vector<std::string> odd{"CoopPick_Sword", "Item_Bomb", "CoopForm_Octorok"};
    for (const auto& c : rows) CHECK(ru::PictureFor(c.id, 1, odd) == ru::PictureOf(c.id, 1));
    CHECK(ru::PictureFor(lv::kGrantBow, 2, full) == ru::PictureOf(lv::kGrantBow, 2));   // (a non-stand-in row)
    CHECK(ru::PictureFor(0, 1, full).empty());

    // The start line.
    CHECK(ru::PackLine(none) == "rogue: pick screen: pack pictures 0 of 4 (older pack: stand-ins)");
    CHECK(ru::PackLine(odd) == "rogue: pick screen: pack pictures 0 of 4 (older pack: stand-ins)");
    CHECK(ru::PackLine(full) == "rogue: pick screen: pack pictures 4 of 4 (CoopPick_HeartContainer, CoopPick_Heart, "
                                "CoopPick_MagicJar_Small, CoopPick_MagicJar_Large)");
    CHECK(ru::PackLine({"CoopPick_MagicJar_Large", "x", "CoopPick_Heart"}) ==
          "rogue: pick screen: pack pictures 2 of 4 (CoopPick_Heart, CoopPick_MagicJar_Large)");

    // The module's list for this start: empty until set (the stand-ins), then what was set.
    CHECK(ru::Pack().empty());
    ru::SetPack(heart_only);
    CHECK(ru::Pack() == heart_only);
    ru::SetPack({});
}
