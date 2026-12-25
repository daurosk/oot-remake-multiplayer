// SPDX-License-Identifier: GPL-3.0-or-later
// What stands behind a result card (hookshot/src/coop_card_cover.h), on a pretend game.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <optional>
#include <vector>

#include "coop_card_cover.h"
#include "coop_native_tags.h"

namespace ui = CoopNativeUi;
namespace tags = CoopNativeTags::addr;

namespace {

constexpr std::uint64_t kMain = 0x80020000, kGot = 0x1000, kManager = 0x2000, kList = 0x3000;

struct CoverGame final : ui::Game {
    std::map<std::uint64_t, std::uint8_t> mem;
    std::uint32_t count = 0;
    int calls = 0;
    std::uint64_t root_at = 0x1000;             // a layout's root pane: the layout + this (moved: made again)
    std::vector<std::uint64_t> shown_calls;     // the panes the game's "pane visible" call was given

    CoverGame() {
        ui::SetSceneLoading(false);
        ui::SetRunningScreens(std::vector<std::uint64_t>{}, true);
        Put<std::uint64_t>(kMain + ui::addr::kUiManagerGot, kGot);
        Put<std::uint64_t>(kGot, kManager);
        Put<std::uint64_t>(kManager + ui::addr::kUiScreens, kList);
        Put<std::uint32_t>(kManager + ui::addr::kUiCount, 0);
    }
    ~CoverGame() override { ui::SetSceneLoading(false); }
    template <typename T>
    void Put(std::uint64_t at, T v) {
        std::uint8_t b[sizeof v];
        std::memcpy(b, &v, sizeof v);
        for (std::size_t i = 0; i < sizeof v; ++i) mem[at + i] = b[i];
    }
    bool Read(std::uint64_t a, void* out, std::size_t n) override {
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = mem.find(a + i);
            if (it == mem.end()) return false;
            static_cast<std::uint8_t*>(out)[i] = it->second;
        }
        return true;
    }
    bool Write(std::uint64_t, const void*, std::size_t) override { return false; }
    std::optional<std::uint64_t> Call(std::uint64_t f, const std::array<std::uint64_t, 5>& x) override {
        ++calls;
        if (f == kMain + tags::kPartRootPane) return x[0] - 0x40 + root_at;   // (the root of the layout at x0 - 0x40)
        if (f == kMain + tags::kPaneShow) shown_calls.push_back(x[0]);
        if (f == kMain + tags::kPaneShow) Put<std::uint32_t>(x[0] + tags::kPaneFlags, x[1] != 0 ? 1u : 0u);
        return 0;
    }
    std::uint64_t Main() const override { return kMain; }

    std::uint64_t Add(std::uint64_t vtable, std::uint8_t state = 2, bool shown = true) {
        const std::uint64_t screen = 0x100000 + 0x10000ull * count;
        Put<std::uint64_t>(screen, kMain + vtable);
        Put<std::uint8_t>(screen + ui::addr::kScreenState, state);
        Layout(screen, screen + 0x4000, shown);
        Put<std::uint64_t>(kList + 8ull * count, screen);
        Put<std::uint32_t>(kManager + ui::addr::kUiCount, ++count);
        return screen;
    }
    void Layout(std::uint64_t screen, std::uint64_t layout, bool shown) {
        Put<std::uint64_t>(screen + ui::addr::kScreenLayout, layout);
        Put<std::uint32_t>(layout + root_at + tags::kPaneFlags, shown ? 1u : 0u);
    }
    bool Lit(std::uint64_t screen) {
        std::uint64_t layout = 0;
        std::uint32_t flags = 0;
        Read(screen + ui::addr::kScreenLayout, &layout, sizeof layout);
        Read(layout + root_at + tags::kPaneFlags, &flags, sizeof flags);
        return (flags & 1u) != 0;
    }
};

constexpr std::uint64_t kHud = 0x4be8300, kStatus = 0x4beb710, kBanner = 0x4bed7c8, kBalloons = 0x4be42e8,
                        kQuestion = 0x4befbf8, kUnnamed = 0x4b00000;

}  // namespace

TEST_CASE("card cover: the HUD, the notices and unnamed screens are hidden behind a card and shown again after") {
    CoverGame g;
    const auto hud = g.Add(kHud), status = g.Add(kStatus), place = g.Add(kUnnamed), card = g.Add(kBanner);
    const auto question = g.Add(kQuestion), balloons = g.Add(kBalloons);
    const auto closed = g.Add(kBanner, 0), dark = g.Add(kUnnamed, 2, false);
    CoopCardCover::Cover cover;
    cover.Step(g, {}, false);
    CHECK(g.calls == 0);   // (no card: nothing asked of the game)
    cover.Step(g, {card}, false);
    CHECK_FALSE(g.Lit(hud));
    CHECK_FALSE(g.Lit(status));
    CHECK_FALSE(g.Lit(place));
    CHECK(g.Lit(card));
    CHECK(g.Lit(question));
    CHECK(g.Lit(balloons));
    CHECK(g.Lit(closed));
    const auto late = g.Add(kBanner);   // (a notice that opens under the card)
    cover.Step(g, {card}, false);
    CHECK_FALSE(g.Lit(late));
    CHECK(cover.hidden() == 4);
    cover.Step(g, {}, false);
    for (const auto s : {hud, status, place, late}) CHECK(g.Lit(s));
    CHECK_FALSE(g.Lit(dark));   // (the game had it hidden: left so)
    CHECK(cover.hidden() == 0);
}

TEST_CASE("card cover: over a load nothing is called, after it the same layout is shown again, a new one left alone") {
    CoverGame g;
    const auto hud = g.Add(kHud), status = g.Add(kStatus), card = g.Add(kBanner);
    CoopCardCover::Cover cover;
    cover.Step(g, {card}, false);
    REQUIRE(cover.hidden() == 2);
    ui::SetSceneLoading(true);
    const int before = g.calls;
    cover.Step(g, {}, false);
    CHECK(g.calls == before);
    CHECK(cover.hidden() == 2);
    g.Layout(status, 0x900000, false);   // (made again by the load, hidden by the game)
    ui::SetSceneLoading(false);
    ui::SetRunningScreens(std::vector<std::uint64_t>{}, true);
    cover.Step(g, {}, false);
    CHECK(g.Lit(hud));
    CHECK_FALSE(g.Lit(status));
    CHECK(cover.hidden() == 0);
}

TEST_CASE("card cover: after a load the old root pane is never called, the live layout is asked for its own") {
    CoverGame g;
    const auto hud = g.Add(kHud), status = g.Add(kStatus), card = g.Add(kBanner);
    CoopCardCover::Cover cover;
    cover.Step(g, {card}, false);
    REQUIRE(cover.hidden() == 2);
    const std::uint64_t old_hud = hud + 0x4000 + g.root_at, old_status = status + 0x4000 + g.root_at;
    ui::SetSceneLoading(true);
    cover.Step(g, {}, false);
    // The same screen and layout addresses with new roots, hidden; the status screen's place has another class now.
    g.root_at = 0x2000;
    g.Layout(hud, hud + 0x4000, false);
    g.Layout(status, status + 0x4000, false);
    g.Put<std::uint64_t>(status, kMain + kUnnamed);
    ui::SetSceneLoading(false);
    ui::SetRunningScreens(std::vector<std::uint64_t>{}, true);
    g.shown_calls.clear();
    cover.Step(g, {}, false);
    CHECK(std::count(g.shown_calls.begin(), g.shown_calls.end(), old_hud) == 0);
    CHECK(std::count(g.shown_calls.begin(), g.shown_calls.end(), old_status) == 0);
    CHECK(g.Lit(hud));
    CHECK_FALSE(g.Lit(status));
    CHECK(cover.hidden() == 0);
}

TEST_CASE("card cover: with the pause menu up nothing is hidden, and what was hidden is shown") {
    CoverGame g;
    const auto hud = g.Add(kHud), strip = g.Add(kUnnamed), card = g.Add(kBanner);
    CoopCardCover::Cover cover;
    cover.Step(g, {card}, true);
    CHECK(g.calls == 0);
    cover.Step(g, {card}, false);
    CHECK_FALSE(g.Lit(strip));
    cover.Step(g, {card}, true);
    CHECK(g.Lit(hud));
    CHECK(g.Lit(strip));
    cover.Step(g, {card}, false);
    CHECK_FALSE(g.Lit(hud));
}
