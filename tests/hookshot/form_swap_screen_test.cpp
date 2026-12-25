// SPDX-License-Identifier: GPL-3.0-or-later
// Row 342 P-MENU: the form swap screen (hookshot/src/coop_form_swap_screen.h) against a pretend game.
#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "coop_form_swap_screen.h"
#include "coop_native_icon.h"
#include "coop_ui_heap.h"

namespace fs = CoopFormSwapScreen;
namespace nui = CoopNativeUi;
namespace eui = CoopEnemyFormsUi;

namespace {

constexpr std::uint64_t kMain = 0x80020000;
constexpr std::uint64_t kBlock = 0x90000000, kManager = 0x91000000, kScreens = 0x92000000, kSwap = 0x93000000,
                        kLayout = 0x94000000, kPick = 0x93800000, kPickLayout = 0x94800000, kPart = 0x96000000, kTable = 0x97000000,
                        kOpenFn = 0x804d6100, kCloseFn = 0x802f6990;

std::uint64_t At(std::uint64_t off) { return kMain + off; }

// A pane address per path (or per pane name for kFindPane), stable through a test.
std::uint64_t PaneOf(const std::string& path) {
    std::uint64_t h = 0x98000000;
    for (char c : path) h = (h * 31 + static_cast<unsigned char>(c)) & 0xffffff;
    return 0x98000000 + h * 0x100;
}

struct FakeGame final : nui::Game {
    FakeGame() {
        nui::SetSceneLoading(false);
        nui::SetRunningScreens(std::vector<std::uint64_t>{}, true);
    }
    std::map<std::uint64_t, std::uint8_t> mem;
    struct Made {
        std::uint64_t function;
        std::array<std::uint64_t, 5> x;
        std::string text;   // the path or name string at x[0] / x[1] when the call reads one
    };
    std::vector<Made> calls;
    bool has_own = true;   // kSwap's layout has our Pa_FormSlot_00 (the pack made CoopFormSwap_00)
    bool icon_fail = false;   // the picture object's ctor makes no texture holder
    std::uint64_t next_obj = 0x9a000000;
    std::string last_path;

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
        Made m{f, x, {}};
        std::uint64_t r = 0;
        if (f == At(nui::addr::kMalloc)) {
            r = kBlock;
        } else if (f == At(fs::addr::kFindPane)) {
            m.text = Text(x[1]);
            // (the pick page: the same list part, none of our slots)
            const bool own = m.text.rfind("Pa_FormSlot_", 0) == 0;
            r = own && (x[0] == kPickLayout || !has_own) ? 0 : PaneOf(m.text);
        } else if (f == At(fs::addr::kPathFind)) {
            m.text = last_path = Text(x[0]);
            Put<std::uint64_t>(x[2], kPart);
            r = 1;
        } else if (f == At(fs::addr::kPaneTable)) {
            r = kTable;
        } else if (f == At(fs::addr::kTablePane)) {
            r = PaneOf(last_path);
            m.text = last_path;
        } else if (f == At(CoopNativeIcon::addr::kAnimFind)) {
            m.text = Text(x[1]);
            r = PaneOf(m.text);
        } else if (f == At(CoopNativeIcon::addr::kNew)) {
            r = next_obj;
            next_obj += 0x100;
            Put<std::uint8_t>(r + CoopNativeIcon::addr::kFlags, 0x80);
            Put<std::uint32_t>(r + CoopNativeIcon::addr::kType, 7);
        } else if (f == At(CoopNativeIcon::addr::kSet)) {
            std::uint64_t p = 0;
            Read(x[1], &p, sizeof p);
            m.text = Text(p);
        } else if (f == kOpenFn) {
            Put<std::uint8_t>(x[0] + nui::addr::kScreenState, nui::addr::kStateOpen);
        } else if (f == kCloseFn) {
            Put<std::uint8_t>(x[0] + nui::addr::kScreenState, 0);
        }
        calls.push_back(m);
        return r;
    }
    std::optional<std::uint64_t> CallWide(std::uint64_t f, const std::array<std::uint64_t, 8>& x) override {
        Made m{f, {x[0], x[1], x[2], x[3], x[4]}, {}};
        if (f == At(CoopNativeIcon::addr::kCtor)) {
            std::uint64_t p = 0;
            Read(x[2], &p, sizeof p);
            m.text = Text(p);
            wide.push_back(x);
            Put<std::uint64_t>(x[0] + CoopNativeIcon::addr::kPane, x[0] + 0x10000);
            Put<std::uint64_t>(x[0] + CoopNativeIcon::addr::kHolder, icon_fail ? 0 : x[0] + 0x20000);
            Put<std::uint32_t>(x[0] + CoopNativeIcon::addr::kLoadState, 3);
            Put<float>(x[0] + 0x10000 + fs::addr::kPaneAlphaAll, 1.0f);
        }
        calls.push_back(m);
        return 0;
    }
    std::vector<std::array<std::uint64_t, 8>> wide;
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
    std::map<std::uint64_t, float> stops;   // animation -> the frame it was stopped at last
    std::optional<std::uint64_t> CallFloat(std::uint64_t f, std::uint64_t x0, float s0) override {
        if (f == At(CoopNativeIcon::addr::kAnimStopAt)) stops[x0] = s0;
        return 0;
    }
    std::uint64_t Main() const override { return kMain; }
    std::vector<std::string> Sets() const {
        std::vector<std::string> out;
        for (const auto& c : To(At(CoopNativeIcon::addr::kSet))) out.push_back(c.text);
        return out;
    }
    std::vector<Made> To(std::uint64_t f) const {
        std::vector<Made> out;
        for (const auto& c : calls) {
            if (c.function == f) out.push_back(c);
        }
        return out;
    }
    // The visibility last set on a pane (none: never set).
    std::optional<bool> Visible(const std::string& path) const {
        std::optional<bool> v;
        for (const auto& c : calls) {
            if (c.function == At(fs::addr::kSetVisible) && c.x[0] == PaneOf(path)) v = c.x[1] != 0;
        }
        return v;
    }
    void Setup() {
        Put<std::uint64_t>(At(nui::addr::kUiManagerGot), kManager + 0x100);
        Put<std::uint64_t>(kManager + 0x100, kManager);
        Put<std::uint32_t>(kManager + nui::addr::kUiCount, 1);
        Put<std::uint64_t>(kManager + nui::addr::kUiScreens, kScreens);
        Put<std::uint64_t>(kScreens, kSwap);
        Put<std::uint64_t>(kSwap, At(nui::addr::kInfoVtable));
        Put<std::uint64_t>(At(nui::addr::kInfoVtable) + nui::addr::kSlotOpen * 8ull, kOpenFn);
        Put<std::uint64_t>(At(nui::addr::kInfoVtable) + nui::addr::kSlotClose * 8ull, kCloseFn);
        Put<std::uint64_t>(kSwap + nui::addr::kScreenLayout, kLayout);
        Put<std::uint8_t>(kSwap + nui::addr::kScreenState, 0);
        Put<std::int8_t>(kSwap + nui::addr::kScreenRequest, 0);
        Put<std::uint32_t>(PaneOf(fs::kNamePath) + fs::addr::kPaneFlags, 2u << 22);   // (a text pane)
        PutUiHeap(8ull << 20);
        Put<std::uint64_t>(PaneOf(fs::kNamePath) + fs::addr::kPaneMsgAttrs, 0x1234);
    }
    // The Trial's pick page made (CoopRoguePick_00: the banner's class, the same game layout), before ours in the table.
    void MakePick() {
        Put<std::uint32_t>(kManager + nui::addr::kUiCount, 2);
        Put<std::uint64_t>(kScreens, kPick);
        Put<std::uint64_t>(kScreens + 8, kSwap);
        Put<std::uint64_t>(kPick, At(nui::addr::kInfoVtable));
        Put<std::uint64_t>(kPick + nui::addr::kScreenLayout, kPickLayout);
        Put<std::uint8_t>(kPick + nui::addr::kScreenState, 0);
        Put<std::int8_t>(kPick + nui::addr::kScreenRequest, 0);
    }
    void UnloadPick() {
        Put<std::uint32_t>(kManager + nui::addr::kUiCount, 1);
        Put<std::uint64_t>(kScreens, kSwap);
    }
    // Every open and close went to our screen, and nothing was looked up in the pick page but our own pane's name.
    bool PickUntouched() const {
        for (const auto& c : calls) {
            if ((c.function == kOpenFn || c.function == kCloseFn) && c.x[0] != kSwap) return false;
            if (c.function == At(fs::addr::kPathFind) && c.x[1] == kPickLayout) return false;
            if (c.function == At(fs::addr::kFindPane) && c.x[0] == kPickLayout && c.text != fs::kOwnPane) return false;
        }
        return true;
    }
    std::string LastName() {
        const auto sets = To(At(fs::addr::kPaneSetMsg));
        if (sets.empty()) return {};
        nui::Ref r;
        Read(sets.back().x[1], &r, sizeof r);
        CHECK(r.end == 0x1234);   // (the pane's own attributes)
        CHECK(sets.back().x[0] == PaneOf(fs::kNamePath));
        return Text(r.text);
    }
};

eui::SwapView View(std::size_t cursor, std::vector<std::string> names) {
    eui::SwapView v;
    v.cursor = cursor;
    v.actors.assign(names.size(), "");
    v.names = std::move(names);
    v.slots = eui::SwapWindow(v.names.size(), cursor);
    return v;
}

// Link, a Stalchild and a Moblin, each enemy with its form actor (the picture's texture name).
eui::SwapView Forms(std::size_t cursor) {
    eui::SwapView v = View(cursor, {"Link", "Stalchild", "Moblin"});
    v.actors = {"", "CoopForm_Stalchild", "CoopForm_Moblin"};
    return v;
}

bool Has(const std::vector<std::string>& lines, const std::string& part) {
    for (const auto& l : lines) {
        if (l.find(part) != std::string::npos) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("P-MENU swap screen: opens on the strip, its slots, name and arrows set, closes with it") {
    FakeGame g;
    g.Setup();
    fs::Screen s;
    s.Step(g, std::nullopt);
    CHECK(g.calls.empty());   // (closed: nothing called)
    s.Step(g, View(0, {"Link", "Stalchild", "Moblin"}));
    CHECK(g.To(kOpenFn).size() == 1);
    CHECK(g.To(kOpenFn)[0].x[1] == nui::addr::kInfoOpenMode);
    CHECK(g.LastName() == "Link");
    for (std::size_t i = 0; i < eui::kSwapSlots; ++i) {
        CHECK(g.Visible(fs::SlotPath(i)) == (i >= 3 && i <= 5));
        CHECK(g.Visible(fs::SlotPanePath(i, fs::kSlotPicture)) == false);   // (no form actor: no picture)
        CHECK(g.Visible(fs::SlotPanePath(i, fs::kSlotCount)) == false);
    }
    CHECK(g.Visible(fs::kArrowLeftPath) == false);
    CHECK(g.Visible(fs::kArrowRightPath) == true);
    // A move: the list slides under the cursor; only what changed is written.
    const std::size_t before = g.calls.size();
    s.Step(g, View(1, {"Link", "Stalchild", "Moblin"}));
    CHECK(g.LastName() == "Stalchild");
    CHECK(g.Visible(fs::SlotPath(2)) == true);
    CHECK(g.Visible(fs::SlotPath(5)) == false);
    CHECK(g.Visible(fs::kArrowLeftPath) == true);
    CHECK(g.To(kOpenFn).size() == 1);   // (not opened again)
    const std::size_t after = g.calls.size();
    s.Step(g, View(1, {"Link", "Stalchild", "Moblin"}));
    CHECK(g.calls.size() - after < after - before);   // (the same view: no pane written again)
    s.Step(g, std::nullopt);
    CHECK(g.To(kCloseFn).size() == 1);
    CHECK(g.To(kCloseFn)[0].x[1] == ~0ull);
    s.Step(g, std::nullopt);
    CHECK(g.To(kCloseFn).size() == 1);   // (closed once)
}

TEST_CASE("P-MENU swap screen: a pack without CoopFormSwap_00 opens nothing and writes no pane") {
    FakeGame g;
    g.Setup();
    g.has_own = false;   // (no layout with Pa_FormSlot_00)
    fs::Screen s;
    s.Step(g, View(0, {"Link", "Stalchild"}));
    CHECK(g.To(kOpenFn).empty());
    CHECK(g.To(At(fs::addr::kSetVisible)).empty());
    CHECK(g.To(At(fs::addr::kPaneSetMsg)).empty());
    CHECK_FALSE(s.Present(g, 0));
    s.Publish(g, 0);
    CHECK_FALSE(s.can_show());   // (the banner keeps the strip's line)
    CHECK(g.To(At(CoopNativeIcon::addr::kNew)).empty());
    CHECK(g.To(At(CoopNativeIcon::addr::kCtor)).empty());
    CHECK(g.To(At(CoopNativeIcon::addr::kSet)).empty());
    const auto lines = s.TakeLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("not found") != std::string::npos);
}

TEST_CASE("fix-trial-swap-opens-picks-0152: the strip opens its own screen, never the Trial's pick page") {
    FakeGame g;
    g.Setup();
    g.MakePick();   // (a run: the page is made and shut, no pick open)
    fs::Screen s;
    s.Publish(g, 0);
    CHECK(s.can_show());
    s.Step(g, View(1, {"Link", "Stalchild"}));
    REQUIRE(g.To(kOpenFn).size() == 1);
    CHECK(g.To(kOpenFn)[0].x[0] == kSwap);
    CHECK(g.LastName() == "Stalchild");
    s.Step(g, std::nullopt);
    REQUIRE(g.To(kCloseFn).size() == 1);
    CHECK(g.To(kCloseFn)[0].x[0] == kSwap);
    CHECK(g.PickUntouched());
}

TEST_CASE("fix-trial-swap-opens-picks-0152: the page made or gone under an open strip changes nothing for it") {
    FakeGame g;
    g.Setup();
    fs::Screen s;
    s.Step(g, View(0, {"Link", "Stalchild"}));   // (outside a run)
    g.MakePick();                                // (the run's page comes)
    s.Step(g, View(1, {"Link", "Stalchild"}));
    CHECK(g.LastName() == "Stalchild");
    s.Step(g, std::nullopt);
    s.Step(g, View(1, {"Link", "Stalchild"}));   // (again in the run)
    g.UnloadPick();                              // (the run ends)
    s.Step(g, std::nullopt);
    s.Step(g, View(0, {"Link", "Stalchild"}));   // (after the run)
    CHECK(g.LastName() == "Link");
    CHECK(g.To(kOpenFn).size() == 3);
    CHECK(g.To(kCloseFn).size() == 2);
    CHECK(g.PickUntouched());
}

TEST_CASE("fix-trial-swap-opens-picks-0152: a pack with the pick page and no swap screen opens nothing") {
    FakeGame g;
    g.Setup();
    g.MakePick();
    g.has_own = false;
    fs::Screen s;
    s.Publish(g, 0);
    CHECK_FALSE(s.can_show());   // (the strip's line stays on the banner)
    s.Step(g, View(0, {"Link", "Stalchild"}));
    CHECK(g.To(kOpenFn).empty());
    CHECK(g.To(At(fs::addr::kPaneSetMsg)).empty());
}

TEST_CASE("P-MENU swap screen: what a view shows") {
    const auto a = fs::ShownFor(View(0, {"Link"}));
    CHECK(a.name == "Link");
    CHECK_FALSE(a.left);
    CHECK_FALSE(a.right);
    CHECK(a.slots == std::array<bool, eui::kSwapSlots>{false, false, false, true, false, false, false});
    const auto b = fs::ShownFor(View(2, {"Link", "Stalchild", "Moblin", "Stalfos"}));
    CHECK(b.name == "Moblin");
    CHECK(b.left);
    CHECK(b.right);
    CHECK(b.slots == std::array<bool, eui::kSwapSlots>{false, true, true, true, true, false, false});
    CHECK(fs::SlotPath(3) == "Pa_FormSlot_03");
    CHECK(fs::SlotPanePath(6, fs::kSlotPicture) == "Pa_FormSlot_06/N_ReplaceIcon_00");
}

TEST_CASE("fix-form-swap-screen-0144: each enemy slot shows its picture, set through the game's picture object") {
    FakeGame g;
    g.Setup();
    fs::Screen s;
    s.Step(g, Forms(0), 100);   // (slots 3 Link, 4 Stalchild, 5 Moblin)
    // one object per slot, made on the slot's picture part as the game's part make makes it
    REQUIRE(g.wide.size() == eui::kSwapSlots);
    for (const auto& c : g.To(At(CoopNativeIcon::addr::kCtor))) CHECK(c.text == "P_ReplaceIcon_00");
    int hidden = 0;   // (fix-trial-images-0152: each slot's pictureless shadow pane, a black box, hidden)
    for (const auto& c : g.To(At(fs::addr::kSetVisible))) {
        if (c.x[0] == PaneOf("P_ReplaceIconSh_00")) hidden += c.x[1] == 0 ? 1 : 1000;
    }
    CHECK(hidden == static_cast<int>(eui::kSwapSlots));
    CHECK(g.wide[0][1] == kPart);
    CHECK(g.wide[0][3] == FakeGame::kUiHeap);   // (fault 9c: the name buffer and holder from the UI heap, never 0)
    CHECK(g.wide[0][5] == 0x40);
    CHECK(g.wide[0][6] == 2);
    const std::uint64_t obj = g.wide[4][0];
    std::uint64_t vtable = 0;
    std::uint8_t flags = 0;
    std::uint32_t type = 9;
    g.Read(obj, &vtable, sizeof vtable);
    g.Read(obj + CoopNativeIcon::addr::kFlags, &flags, sizeof flags);
    g.Read(obj + CoopNativeIcon::addr::kType, &type, sizeof type);
    CHECK(vtable == At(CoopNativeIcon::addr::kVtable));
    CHECK(flags == 0x81);
    CHECK(type == 0);
    bool path_seen = false;
    for (const auto& c : g.To(At(fs::addr::kPathFind))) {
        path_seen |= c.text == "Pa_FormSlot_04/Pa_ReplaceIcon_00/P_ReplaceIcon_00";
    }
    CHECK(path_seen);
    CHECK(g.Sets() == std::vector<std::string>{"CoopForm_Stalchild", "CoopForm_Moblin"});
    const auto sets = g.To(At(CoopNativeIcon::addr::kSet));
    CHECK(sets[0].x[0] == obj);
    CHECK(sets[0].x[2] == 1);   // (hidden until the texture is in)
    CHECK(g.Visible(fs::SlotPanePath(3, fs::kSlotPicture)) == false);   // (no name for Link: an older glue)
    CHECK(g.Visible(fs::SlotPanePath(4, fs::kSlotPicture)) == true);
    CHECK(g.Visible(fs::SlotPanePath(5, fs::kSlotPicture)) == true);
    CHECK(g.Visible(fs::SlotPanePath(6, fs::kSlotPicture)) == false);   // (past the list's end)
    CHECK(g.Visible(fs::SlotPanePath(4, fs::kSlotCount)) == false);
    auto lines = s.TakeLines();
    CHECK(Has(lines, "pictures: 2 set, first CoopForm_Stalchild, load state 3, pane alpha 1.00"));
    // a move: only the slots whose picture changed are set (3 Link -> Stalchild, 4 Stalchild -> Moblin)
    s.Step(g, Forms(1), 600);
    CHECK(g.Sets().size() == 4);
    CHECK(g.Sets()[2] == "CoopForm_Stalchild");
    CHECK(g.To(At(CoopNativeIcon::addr::kSet))[2].x[0] == g.wide[3][0]);
    CHECK(g.Sets()[3] == "CoopForm_Moblin");
    CHECK(g.Visible(fs::SlotPanePath(2, fs::kSlotPicture)) == false);
    CHECK(g.Visible(fs::SlotPanePath(3, fs::kSlotPicture)) == true);
    CHECK(g.Visible(fs::SlotPanePath(5, fs::kSlotPicture)) == false);
    CHECK(s.TakeLines().empty());
    s.Step(g, Forms(1), 1200);   // (the same view: nothing set again; the second pictures line)
    CHECK(g.Sets().size() == 4);
    lines = s.TakeLines();
    CHECK(Has(lines, "pictures 1 s later: "));
    CHECK(g.To(At(CoopNativeIcon::addr::kCtor)).size() == eui::kSwapSlots);   // (made once per layout)
    // closed and opened again: every picture set again, no new objects
    s.Step(g, std::nullopt, 1300);
    s.Step(g, Forms(1), 1400);
    CHECK(g.Sets().size() == 6);
    CHECK(g.To(At(CoopNativeIcon::addr::kCtor)).size() == eui::kSwapSlots);
}

TEST_CASE("build-forms-link-slot-picture-0145: Link's slot shows his tunic's icon, counted in the pictures line") {
    FakeGame g;
    g.Setup();
    fs::Screen s;
    eui::SwapView v = Forms(0);   // (slots 3 Link, 4 Stalchild, 5 Moblin)
    v.actors[0] = "Obj_Armor_Child_Normal";
    s.Step(g, v, 100);
    CHECK(g.Sets() == std::vector<std::string>{"Obj_Armor_Child_Normal", "CoopForm_Stalchild", "CoopForm_Moblin"});
    CHECK(g.Visible(fs::SlotPanePath(3, fs::kSlotPicture)) == true);
    CHECK(g.Visible(fs::SlotPanePath(4, fs::kSlotPicture)) == true);
    CHECK(g.Visible(fs::SlotPanePath(5, fs::kSlotPicture)) == true);
    CHECK(Has(s.TakeLines(), "pictures: 3 set, first Obj_Armor_Child_Normal"));
    // (fix-trial-images-0152: each picture sized to its box; a move sizes the slots that changed)
    const auto at = [&](std::size_t i) { return g.stops[PaneOf(fs::SlotPath(i) + "/ItemPattern")]; };
    CHECK(at(3) == 4.0f);
    CHECK(at(4) == 28.0f);
    CHECK(at(5) == 28.0f);
    eui::SwapView moved = Forms(1);
    moved.actors[0] = "Obj_Armor_Child_Normal";
    s.Step(g, moved, 600);
    CHECK(at(2) == 4.0f);
    CHECK(at(3) == 28.0f);
    const auto shown = fs::ShownFor(v);
    CHECK(shown.pictures[3] == "Obj_Armor_Child_Normal");
    CHECK(shown.pictures[4] == "CoopForm_Stalchild");
}

TEST_CASE("build-forms-link-slot-picture-0145: an older glue's shorter actors list: no picture, no crash") {
    eui::SwapView v = View(0, {"Link", "Stalchild", "Moblin"});
    v.actors = {"Obj_Armor_Child_Normal"};   // (shorter than names)
    const auto shown = fs::ShownFor(v);
    CHECK(shown.pictures[3] == "Obj_Armor_Child_Normal");
    CHECK(shown.pictures[4].empty());
    CHECK(shown.pictures[5].empty());
    v.actors.clear();
    CHECK(fs::ShownFor(v).pictures[3].empty());
    FakeGame g;
    g.Setup();
    fs::Screen s;
    s.Step(g, v, 100);
    CHECK(g.Sets().empty());
    CHECK(g.LastName() == "Link");
}

TEST_CASE("fix-form-swap-screen-0144: no picture object made: said once, names and arrows as before") {
    FakeGame g;
    g.Setup();
    g.icon_fail = true;
    fs::Screen s;
    s.Step(g, Forms(0));
    CHECK(g.Sets().empty());
    CHECK(g.LastName() == "Link");
    CHECK(g.Visible(fs::kArrowRightPath) == true);
    for (std::size_t i = 0; i < eui::kSwapSlots; ++i) {
        CHECK(g.Visible(fs::SlotPanePath(i, fs::kSlotPicture)) == false);
    }
    auto lines = s.TakeLines();
    CHECK(Has(lines, "picture object not made (slot 4)"));
    s.Step(g, std::nullopt);
    s.Step(g, Forms(1));
    lines = s.TakeLines();
    CHECK_FALSE(Has(lines, "picture object not made"));
    CHECK(g.LastName() == "Stalchild");
}

TEST_CASE("fix-form-swap-screen-0144: CanShow (the banner's strip line off) while the screen is there and opens") {
    FakeGame g;
    g.Setup();
    fs::Screen s;
    s.Publish(g, 0);
    CHECK(s.can_show());
    g.Put<std::uint64_t>(At(nui::addr::kInfoVtable) + nui::addr::kSlotOpen * 8ull, 0);   // (its open fails)
    s.Step(g, Forms(0));
    CHECK_FALSE(s.can_show());
    s.Publish(g, 10);
    CHECK_FALSE(s.can_show());   // (until the next good open)
    g.Put<std::uint64_t>(At(nui::addr::kInfoVtable) + nui::addr::kSlotOpen * 8ull, kOpenFn);
    s.Step(g, Forms(0));
    s.Publish(g, 20);
    CHECK(s.can_show());
}
