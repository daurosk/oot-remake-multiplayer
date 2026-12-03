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

namespace fs = CoopFormSwapScreen;
namespace nui = CoopNativeUi;
namespace eui = CoopEnemyFormsUi;

namespace {

constexpr std::uint64_t kMain = 0x80020000;
constexpr std::uint64_t kBlock = 0x90000000, kManager = 0x91000000, kScreens = 0x92000000, kSwap = 0x93000000,
                        kLayout = 0x94000000, kVtable = 0x95000000, kPart = 0x96000000, kTable = 0x97000000,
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
    bool has_list = true;   // the screen's layout has Pa_SlideListB_00 (the pack made CoopFormSwap_00)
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
            if (x[1] == At(fs::addr::kNamePa_SlideListB_00)) {
                m.text = "Pa_SlideListB_00";
                r = has_list ? PaneOf(m.text) : 0;
            } else {
                m.text = Text(x[1]);
                r = PaneOf(m.text);
            }
        } else if (f == At(fs::addr::kPathFind)) {
            m.text = last_path = Text(x[0]);
            Put<std::uint64_t>(x[2], kPart);
            r = 1;
        } else if (f == At(fs::addr::kPaneTable)) {
            r = kTable;
        } else if (f == At(fs::addr::kTablePane)) {
            r = PaneOf(last_path);
            m.text = last_path;
        } else if (f == kOpenFn) {
            Put<std::uint8_t>(kSwap + nui::addr::kScreenState, nui::addr::kStateOpen);
        } else if (f == kCloseFn) {
            Put<std::uint8_t>(kSwap + nui::addr::kScreenState, 0);
        }
        calls.push_back(m);
        return r;
    }
    std::uint64_t Main() const override { return kMain; }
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
        Put<std::uint64_t>(PaneOf(fs::kNamePath) + fs::addr::kPaneMsgAttrs, 0x1234);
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
        CHECK(g.Visible(fs::SlotPanePath(i, fs::kSlotPicture)) == false);   // (P-ICONS' picture)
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
    g.has_list = false;   // (only the banner and the chat window: no layout with Pa_SlideListB_00)
    fs::Screen s;
    s.Step(g, View(0, {"Link", "Stalchild"}));
    CHECK(g.To(kOpenFn).empty());
    CHECK(g.To(At(fs::addr::kSetVisible)).empty());
    CHECK(g.To(At(fs::addr::kPaneSetMsg)).empty());
    CHECK_FALSE(s.Present(g, 0));
    const auto lines = s.TakeLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("not found") != std::string::npos);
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
