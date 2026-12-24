// SPDX-License-Identifier: GPL-3.0-or-later
// Row 299's PauseMgr reader (hookshot/src/coop_pause_world.h) against a made-up game memory: the GOT slot, the global,
// the manager, its holds.
#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <utility>
#include <map>
#include <string>
#include <vector>

#include "coop_pause_world.h"
#include "coop_test_paths.hpp"

namespace {

namespace P = CoopPauseWorld;
constexpr P::MenuGate kUp{true, false};   // a menu in front
constexpr std::uint64_t kBase = 0x80020000;
constexpr std::uint64_t kGlobal = 0x85000000, kManager = 0x86000000, kArray = 0x86100000;

struct Memory {
    std::map<std::uint64_t, std::uint8_t> bytes;
    void Put(std::uint64_t a, const void* v, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) bytes[a + i] = static_cast<const std::uint8_t*>(v)[i];
    }
    void Put32(std::uint64_t a, std::uint32_t v) { Put(a, &v, 4); }
    void Put64(std::uint64_t a, std::uint64_t v) { Put(a, &v, 8); }
    P::ReadFn Reader() {
        return [this](std::uint64_t a, void* out, std::size_t n) {
            for (std::size_t i = 0; i < n; ++i) {
                const auto it = bytes.find(a + i);
                if (it == bytes.end()) return false;
                static_cast<std::uint8_t*>(out)[i] = it->second;
            }
            return true;
        };
    }
    // A manager with `n` holds, keys 0x100 + i, counts as given.
    void Manager(std::initializer_list<std::uint32_t> counts) {
        Put64(kBase + P::kPauseMgrSlot, kGlobal);
        Put64(kGlobal, kManager);
        Put32(kManager, static_cast<std::uint32_t>(counts.size()));
        Put64(kManager + P::kHolds, kArray);
        for (std::uint32_t w = 0; w < 4; ++w) Put32(kManager + P::kWords + 4 * w, w == 2 ? 1 : 0);
        std::uint32_t i = 0;
        for (const std::uint32_t c : counts) {
            const std::uint64_t at = kArray + P::kHoldSize * i;
            for (std::uint64_t b = 0; b < P::kHoldSize; b += 8) Put64(at + b, 0);
            Put32(at + P::kHoldKey, 0x100 + i);
            Put32(at + P::kHoldCount, c);
            ++i;
        }
    }
};

}  // namespace

TEST_CASE("pause world: the held holds and the manager's words") {
    Memory m;
    m.Manager({0, 2, 0, 1});
    const P::Snapshot s = P::Take(m.Reader(), kBase);
    REQUIRE(s.ok);
    CHECK(s.manager == kManager);
    CHECK(s.holds == 4);
    CHECK(s.words[2] == 1);
    REQUIRE(s.held.size() == 2);
    CHECK(s.held[0].index == 1);
    CHECK(s.held[0].key == 0x101);
    CHECK(s.held[0].count == 2);
    CHECK(s.held[1].index == 3);
    CHECK(P::Json(s) ==
          "{\"ok\":true,\"manager\":\"0x86000000\",\"holds\":4,\"words\":[0,0,1,0],\"held\":[{\"index\":1,\"key\":"
          "\"0x101\",\"count\":2},{\"index\":3,\"key\":\"0x103\",\"count\":1}]}");
    CHECK(P::AllHoldLines(m.Reader(), kBase).size() == 5);   // (the manager's line, then one per hold)
}

TEST_CASE("pause world: no manager yet, or a count no manager has, is not ok") {
    Memory m;
    CHECK_FALSE(P::Take(m.Reader(), kBase).ok);
    m.Put64(kBase + P::kPauseMgrSlot, kGlobal);
    m.Put64(kGlobal, 0);
    const P::Snapshot none = P::Take(m.Reader(), kBase);
    CHECK_FALSE(none.ok);
    CHECK(none.why == "no manager yet");
    CHECK(P::Json(none) == "{\"ok\":false,\"why\":\"no manager yet\"}");
    m.Manager({1});
    m.Put32(kManager, P::kMostHolds + 1);
    CHECK_FALSE(P::Take(m.Reader(), kBase).ok);
    CHECK_FALSE(P::Take(m.Reader(), 0).ok);
}

TEST_CASE("pause world: only the menu's own holds are let go, and the world is free only with none held") {
    CHECK(P::IsMenuHold(0xba597383u));   // (phase 0's run: the + menu open)
    CHECK(P::IsMenuHold(0xb584333eu));
    CHECK(P::IsMenuHold(0x90ddf88bu));
    CHECK_FALSE(P::IsMenuHold(0x7bf055fcu));   // (a hold screens test: not the menu's)
    Memory m;
    m.Manager({0, 1, 1});
    m.Put32(kArray + P::kHoldSize * 2 + P::kHoldKey, 0xba597383u);
    P::Snapshot s = P::Take(m.Reader(), kBase);
    REQUIRE(s.held.size() == 2);
    const P::Hold* h = P::MenuHeld(s);
    REQUIRE(h != nullptr);
    CHECK(h->index == 2);   // never hold 1 (an event's, Game Over's: not in the table)
    CHECK_FALSE(P::WorldFree(s));
    m.Put32(kArray + P::kHoldSize * 2 + P::kHoldCount, 0);
    s = P::Take(m.Reader(), kBase);
    CHECK(P::MenuHeld(s) == nullptr);
    CHECK_FALSE(P::WorldFree(s));   // hold 1 still holds the world: the menu player stays paused for the others
    m.Put32(kArray + P::kHoldSize * 1 + P::kHoldCount, 0);
    CHECK(P::WorldFree(P::Take(m.Reader(), kBase)));
    CHECK_FALSE(P::WorldFree(P::Snapshot{}));   // (not read: not free)
}

TEST_CASE("pause world: on by default, so every failure falls back to 0.12.0's pause and nothing half-runs") {
    Memory m;
    m.Manager({0, 1});
    m.Put32(kArray + P::kHoldSize * 1 + P::kHoldKey, 0xba597383u);
    const P::Snapshot held = P::Take(m.Reader(), kBase);
    REQUIRE(held.ok);
    // Not in force (the host turned it off, solo, co-op idle): nothing, whatever else is true.
    CHECK(P::PlanFor(false, true, false, held, kUp) == P::Plan::kIdle);
    CHECK(P::PlanFor(false, false, true, P::Snapshot{}, kUp) == P::Plan::kIdle);
    // In force: the menu's hold is let go.
    CHECK(P::PlanFor(true, true, false, held, kUp) == P::Plan::kRelease);
    // The fallbacks: an exe with no call/cas, a release that failed this session, a manager not read.
    CHECK(P::PlanFor(true, false, false, held, kUp) == P::Plan::kFallback);
    CHECK(P::PlanFor(true, true, true, held, kUp) == P::Plan::kFallback);
    CHECK(P::PlanFor(true, true, false, P::Take(Memory{}.Reader(), kBase), kUp) == P::Plan::kFallback);
    // Nothing of the menu's held (free play, or only an event's hold): wait, release nothing.
    m.Put32(kArray + P::kHoldSize * 1 + P::kHoldCount, 0);
    CHECK(P::PlanFor(true, true, false, P::Take(m.Reader(), kBase), kUp) == P::Plan::kWait);
    m.Put32(kArray + P::kHoldCount, 1);   // (hold 0, key 0x100: not the menu's)
    CHECK(P::PlanFor(true, true, false, P::Take(m.Reader(), kBase), kUp) == P::Plan::kWait);
}

// design-pause-run Changes 2026-12-03: the release is gated on a menu. The load check (LoadCheck) takes the same three
// holds with no menu in front once its load starts: it must pause as the game does. The ocarina (OcarinaPauseOn) takes
// them too: since design-pause-run-v2 phase 1a its notes screen is a menu kind (the next case).
TEST_CASE("pause world: the menu gate, Pre/GamePause only with a menu in front, PostGamePause also in its 1 s tail") {
    constexpr P::MenuGate none{false, false}, tail{false, true}, up{true, false};
    struct GateRow {
        std::uint32_t key;
        P::MenuGate gate;
        P::Plan plan;
    };
    const GateRow rows[] = {
        {0xb584333eu, none, P::Plan::kWait},    {0xba597383u, none, P::Plan::kWait},
        {0x90ddf88bu, none, P::Plan::kWait},    // (no menu, no tail: a load check)
        {0xb584333eu, tail, P::Plan::kWait},    {0xba597383u, tail, P::Plan::kWait},
        {0x90ddf88bu, tail, P::Plan::kRelease},   // (the closing state as the menu goes down)
        {0xb584333eu, up, P::Plan::kRelease},   {0xba597383u, up, P::Plan::kRelease},
        {0x90ddf88bu, up, P::Plan::kRelease},   {0x100u, up, P::Plan::kWait},   // (not the menu's: never)
    };
    for (const GateRow& r : rows) {
        Memory m;
        m.Manager({1});
        m.Put32(kArray + P::kHoldKey, r.key);
        const P::Snapshot s = P::Take(m.Reader(), kBase);
        REQUIRE(s.ok);
        CAPTURE(r.key);
        CAPTURE(r.gate.menu_up);
        CAPTURE(r.gate.tail);
        CHECK(P::PlanFor(true, true, false, s, r.gate) == r.plan);
        CHECK(P::MayGo(r.key, r.gate) == (r.plan == P::Plan::kRelease));
        CHECK(P::PlanFor(false, true, false, s, r.gate) == P::Plan::kIdle);   // (solo, idle: nothing either way)
    }
    // Pre held (a load check) and Post held in the tail: only Post goes.
    Memory m;
    m.Manager({1, 1});
    m.Put32(kArray + P::kHoldKey, 0xb584333eu);
    m.Put32(kArray + P::kHoldSize + P::kHoldKey, 0x90ddf88bu);
    const P::Snapshot both = P::Take(m.Reader(), kBase);
    const P::Hold* h = P::Releasable(both, tail);
    REQUIRE(h != nullptr);
    CHECK(h->key == 0x90ddf88bu);
    CHECK(P::Releasable(both, none) == nullptr);
    CHECK(P::Releasable(both, up)->key == 0xb584333eu);
    // The tail: 1 s after the last update with a menu in front, never before one, never on a clock that went back.
    CHECK_FALSE(P::InTail(0, 1000));
    CHECK(P::InTail(1000, 1000));
    CHECK(P::InTail(1000, 1000 + P::kTailUs));
    CHECK_FALSE(P::InTail(1000, 1001 + P::kTailUs));
    CHECK_FALSE(P::InTail(2000, 1000));
    CHECK(P::kTailUs == 1000000);
}

// design-pause-run-v2 phase 1a (owner 2026-12-03: nothing pauses in multiplayer): the ocarina's notes are a menu kind.
// In a session (in force) its holds go like a menu's; no menu kind in front, none of them goes (the tail aside); solo
// and co-op idle (not in force) keep the game's pause whatever is in front.
TEST_CASE("pause world: the ocarina's notes, released in a session, kept solo") {
    using K = P::MenuKind;
    struct KindRow {
        K kind;
        std::uint32_t key;
        P::Plan plan;   // in a session
    };
    const KindRow rows[] = {
        {K::kOcarina, 0xb584333eu, P::Plan::kRelease}, {K::kOcarina, 0xba597383u, P::Plan::kRelease},
        {K::kOcarina, 0x90ddf88bu, P::Plan::kRelease}, {K::kOcarina, 0x100u, P::Plan::kWait},   // (not the menu's)
        {K::kNone, 0xb584333eu, P::Plan::kWait},       {K::kNone, 0xba597383u, P::Plan::kWait},
        {K::kNone, 0x90ddf88bu, P::Plan::kWait},       {K::kNone, 0x100u, P::Plan::kWait},
        {K::kMenu, 0xba597383u, P::Plan::kRelease},    {K::kQuick, 0xba597383u, P::Plan::kRelease},
        {K::kForms, 0xba597383u, P::Plan::kWait},   // (design-pause-run phase 2: the strip takes no hold of its own)
    };
    for (const KindRow& r : rows) {
        Memory m;
        m.Manager({1});
        m.Put32(kArray + P::kHoldKey, r.key);
        const P::Snapshot s = P::Take(m.Reader(), kBase);
        REQUIRE(s.ok);
        CAPTURE(static_cast<int>(r.kind));
        CAPTURE(r.key);
        const P::MenuGate gate = P::GateFor(r.kind, false);
        CHECK(gate.menu_up == (r.kind != K::kNone && r.kind != K::kForms));
        CHECK_FALSE(gate.tail);
        CHECK(P::PlanFor(true, true, false, s, gate) == r.plan);              // (a session)
        CHECK(P::PlanFor(false, true, false, s, gate) == P::Plan::kIdle);     // (solo: the game's pause, kept)
    }
    // The tail is read only with no menu kind in front.
    CHECK(P::GateFor(K::kOcarina, true).menu_up);
    CHECK_FALSE(P::GateFor(K::kOcarina, true).tail);
    CHECK(P::GateFor(K::kNone, true).tail);
    CHECK_FALSE(P::GateFor(K::kNone, false).tail);
    // The open test: UIOcarinaScreen's vtable (main+0x4bea4f8) in state 1 (opening) or 2 (open), nothing else.
    CHECK(P::kOcarinaVtable == 0x4bea4f8);
    CHECK(P::kScreenState == 0x1a6);
    CHECK_FALSE(P::OcarinaShows(P::kOcarinaVtable, 0));
    CHECK(P::OcarinaShows(P::kOcarinaVtable, 1));
    CHECK(P::OcarinaShows(P::kOcarinaVtable, 2));
    CHECK_FALSE(P::OcarinaShows(P::kOcarinaVtable, 3));
    CHECK_FALSE(P::OcarinaShows(0x4bed430, 2));   // (UIShortCutScreen: the R item choice, its own kind)
    CHECK(std::string(P::MenuName(K::kOcarina)) == "ocarina");
}

// carry-rca-rc13 on pause-run-p1c: the notes are played with the Player's pad, so both input-off wraps (kWrapInputOff
// and the pad read main+0x574ab0) keep our Link's input on under the ocarina's notes, also while the world runs; every
// other menu kind cuts it while the world runs, and nothing cuts it while the world is held.
TEST_CASE("pause world: our Link's input stays on under the ocarina's notes") {
    using K = P::MenuKind;
    struct InputRow {
        bool world_runs;
        K kind;
        bool off;
    };
    const InputRow rows[] = {
        {true, K::kOcarina, false}, {true, K::kMenu, true},     {true, K::kQuick, true},
        {true, K::kForms, true},    {true, K::kNone, true},     // (the menu shut this update: WorldRuns goes false next)
        {false, K::kOcarina, false}, {false, K::kMenu, false},  {false, K::kQuick, false},
        {false, K::kForms, false},   {false, K::kNone, false},
    };
    for (const InputRow& r : rows) {
        CAPTURE(r.world_runs);
        CAPTURE(static_cast<int>(r.kind));
        CHECK(P::InputOff(r.world_runs, r.kind) == r.off);
    }
    static_assert(!P::InputOff(true, K::kOcarina), "the songs are played with our Link's pad");
}

// design-pause-run phase 2: the forms swap strip (row 342 P-MENU) takes no hold, opens no capture and makes no layer
// call. In a session it lets nothing go (a menu hold under it is the load check's or an event's), keeps no
// PostGamePause tail, and holds our Link's input off only while the world is free; solo (world_free false) never.
TEST_CASE("pause world: the forms swap strip lets nothing go and holds our Link's input off in a session") {
    using K = P::MenuKind;
    CHECK_FALSE(P::MenuLetsGo(K::kForms));
    CHECK_FALSE(P::MenuLetsGo(K::kNone));
    for (const K k : {K::kMenu, K::kQuick, K::kOcarina}) CHECK(P::MenuLetsGo(k));
    // the gate: as with no menu kind in front (only PostGamePause in a real menu's tail)
    for (const bool tail : {false, true}) {
        CAPTURE(tail);
        CHECK(P::GateFor(K::kForms, tail).menu_up == P::GateFor(K::kNone, tail).menu_up);
        CHECK(P::GateFor(K::kForms, tail).tail == P::GateFor(K::kNone, tail).tail);
        for (const std::uint32_t key : {0xb584333eu, 0xba597383u, 0x90ddf88bu, 0x100u}) {
            CAPTURE(key);
            CHECK(P::MayGo(key, P::GateFor(K::kForms, tail)) == (tail && key == P::kPostGamePause));
            Memory m;
            m.Manager({1});
            m.Put32(kArray + P::kHoldKey, key);
            const P::Snapshot s = P::Take(m.Reader(), kBase);
            REQUIRE(s.ok);
            if (!tail) CHECK(P::PlanFor(true, true, false, s, P::GateFor(K::kForms, tail)) == P::Plan::kWait);
            CHECK(P::PlanFor(false, true, false, s, P::GateFor(K::kForms, tail)) == P::Plan::kIdle);   // (solo)
        }
    }
    CHECK_FALSE(P::EventMenuNow(false, K::kForms, false, true));   // (never an event's menu)
    // input: only the strip, only with the world free
    CHECK(P::FormsInputOff(K::kForms, true));
    CHECK_FALSE(P::FormsInputOff(K::kForms, false));   // (solo / co-op idle, a held world, a failed session)
    for (const K k : {K::kNone, K::kMenu, K::kQuick, K::kOcarina}) {
        CHECK_FALSE(P::FormsInputOff(k, true));
        CHECK_FALSE(P::FormsInputOff(k, false));
    }
    // no backdrop, no layer write, the picture as with no menu kind
    CHECK(P::BackdropScreens(K::kForms) == 0);
    CHECK(P::WithScreens(K::kForms) == 0);
    CHECK(std::string(P::MenuName(K::kForms)) == "forms");
}

TEST_CASE("pause world: the world runs only while screen updates keep coming") {
    CHECK_FALSE(P::Fresh(0, 1000));   // (never updated)
    CHECK(P::Fresh(1000, 1000));
    CHECK(P::Fresh(1000, 1000 + P::kFreshUs));
    CHECK_FALSE(P::Fresh(1000, 1001 + P::kFreshUs));   // (the screens stopped: our Link's input is not kept off)
    CHECK_FALSE(P::Fresh(2000, 1000));   // (a clock that went back: not fresh)
}

// design-pause-live-world phase 1: the picture follows the world per open SCREEN (PicturePlan), for every menu kind x
// world runs x world free x layer read x open screens x what we already hold hidden; every drop restores every row.
TEST_CASE("pause world: PicturePlan, every row x open/shut x live x already hidden") {
    using K = P::MenuKind;
    constexpr auto kAllScreens = static_cast<P::ScreenSet>((1u << P::kPictureScreens.size()) - 1u);
    const P::PaneSet all = P::RowsOf(kAllScreens);
    CHECK(all == 0x3fff);   // (10 rows, phase 1; 2 rows, phase 2; 2 rows, fix-owner8-pause-live-3)
    CHECK(P::RowsOf(0x1) == 0x409);   // MenuBG_00: P_Capture_00 + P_Noise_00 + P_Equipment3DFade_00 (phase 2)
    CHECK(P::RowsOf(0x20) == 0x3800);  // PlusMenu_00: P_Equipment3DFade_00 (phase 2), P_3DFade_01/02 (cause 3)
    CHECK(P::WithScreens() == 0x20);  // (PlusMenu_00 comes with the + menu: counted only by its own open state)
    CHECK(P::WithScreens(K::kMenu) == 0x20);
    CHECK(P::WithScreens(K::kQuick) == 0);
    CHECK(P::WithScreens(K::kOcarina) == 0);
    CHECK(P::RowsOf(0x2) == 0x16);    // ShortCutBG_00: P_CaptureBG_00, P_CaptureClearBG_00, P_Grad_00
    CHECK(P::EssentialRows() == 0x7);  // (the menus' own frozen pictures: the session's fallback if not found)
    CHECK(P::BackdropScreens(K::kMenu) == 0x1);
    CHECK(P::BackdropScreens(K::kQuick) == 0x2);
    CHECK(P::BackdropScreens(K::kOcarina) == 0x2);   // (design-pause-run-v2 phase 1a: the item choice's backdrop)
    CHECK(P::BackdropScreens(K::kForms) == 0);
    CHECK(P::BackdropScreens(K::kNone) == 0);
    // hidden sets: per screen, and each row alone
    std::vector<P::PaneSet> hiddens;
    for (unsigned s = 0; s <= kAllScreens; ++s) hiddens.push_back(P::RowsOf(static_cast<P::ScreenSet>(s)));
    for (std::size_t i = 0; i < P::kPicturePanes.size(); ++i) hiddens.push_back(static_cast<P::PaneSet>(1u << i));
    for (const K kind : {K::kNone, K::kMenu, K::kQuick, K::kForms, K::kOcarina}) {
        const bool menu_front = kind == K::kMenu || kind == K::kQuick || kind == K::kOcarina;
        for (const bool runs : {false, true}) {
            for (const bool free : {false, true}) {
                for (const int layer : {-1, 0, 1}) {
                    for (unsigned screens = 0; screens <= kAllScreens; ++screens) {
                        const P::PaneSet open = P::RowsOf(static_cast<P::ScreenSet>(screens));
                        for (const P::PaneSet h : hiddens) {
                            const P::PictureOut out = P::PicturePlan(P::PictureIn{runs, kind, free, layer, open, h, false});
                            const bool layer_on = runs && menu_front;
                            // (PlusMenu_00's row, screen 5, counts only under the + / - menu: phase 2)
                            const P::PaneSet plus_rows = P::RowsOf(0x20);
                            const P::PaneSet loose = static_cast<P::PaneSet>(open & ~plus_rows);
                            P::PaneSet want = 0;
                            if (layer_on) {
                                want = static_cast<P::PaneSet>(loose | P::RowsOf(P::BackdropScreens(kind)) |
                                                               (kind == K::kMenu ? (open & plus_rows) : 0));
                            } else if (!menu_front && free && layer == 1) {
                                want = loose;
                            }
                            CAPTURE(static_cast<int>(kind));
                            CAPTURE(runs);
                            CAPTURE(free);
                            CAPTURE(layer);
                            CAPTURE(screens);
                            CAPTURE(h);
                            CHECK(out.layer_on == layer_on);   // (forms / none: never a layer write, design C2)
                            CHECK(out.hide == (want & ~h));
                            CHECK(out.restore == (h & ~want));
                            // After the plan we hold exactly what the live picture wants: nothing left hidden behind a
                            // screen whose world stopped, that shut, or whose layer reads hidden.
                            CHECK(static_cast<P::PaneSet>((h | out.hide) & ~out.restore) == want);
                            if (!runs && !free) CHECK(out.restore == h);   // (every drop of the world restores all)
                            // Owner question 3 answer a: a page that keeps the game's picture is the world-stopped row.
                            const P::PictureOut kept = P::PicturePlan(P::PictureIn{runs, kind, free, layer, open, h, true});
                            CHECK_FALSE(kept.layer_on);
                            CHECK(kept.hide == 0);
                            CHECK(kept.restore == h);
                        }
                    }
                }
            }
        }
    }
    // A screen with no menu kind (design C2): hidden only over a layer that READS visible, with the world free.
    const P::PaneSet system = P::RowsOf(0x4);
    CHECK(P::PicturePlan(P::PictureIn{false, K::kNone, true, 1, system, 0, false}).hide == system);
    CHECK(P::PicturePlan(P::PictureIn{false, K::kNone, true, 0, system, 0, false}).hide == 0);
    CHECK(P::PicturePlan(P::PictureIn{false, K::kNone, true, -1, system, 0, false}).hide == 0);
    CHECK(P::PicturePlan(P::PictureIn{false, K::kNone, false, 1, system, 0, false}).hide == 0);   // (a load: held)
    // The + menu's System dialog over the live world: the + menu's own rows and the dialog's.
    CHECK(P::PicturePlan(P::PictureIn{true, K::kMenu, true, -1, system, 0, false}).hide ==
          static_cast<P::PaneSet>(system | P::RowsOf(0x1)));
    // The table: one source, names and hashes as the romfs layouts give them (design section 2; hashes recomputed).
    CHECK(std::string(P::kPictureScreens[0].name) == "MenuBG_00");
    CHECK(P::kPictureScreens[0].hash == 0xf5b7168bu);
    CHECK(P::kPictureScreens[1].hash == 0xc5a49707u);
    CHECK(P::kPictureScreens[2].hash == 0x41d368beu);
    CHECK(P::kPictureScreens[3].hash == 0x8f87396du);
    CHECK(P::kPictureScreens[4].hash == 0x94d1edb3u);
    CHECK(std::string(P::kPictureScreens[5].name) == "PlusMenu_00");
    CHECK(P::kPictureScreens[5].hash == 0xc0a4dec4u);   // (docs/game-ui.md:118)
    CHECK(std::string(P::kPicturePanes[10].pane) == "P_Equipment3DFade_00");
    CHECK(P::kPicturePanes[10].screen == 0);
    CHECK(std::string(P::kPicturePanes[11].pane) == "P_Equipment3DFade_00");
    CHECK(P::kPicturePanes[11].screen == 5);
    CHECK(std::string(P::kPicturePanes[12].pane) == "P_3DFade_01");
    CHECK(P::kPicturePanes[12].screen == 5);
    CHECK(std::string(P::kPicturePanes[13].pane) == "P_3DFade_02");
    CHECK(P::kPicturePanes[13].screen == 5);
    CHECK_FALSE(P::kPicturePanes[10].essential);   // (not found: skipped and said once; the other rows work)
    CHECK_FALSE(P::kPicturePanes[11].essential);
    // Phase 2: the Equipment fills go under the + menu whose world runs, on every page (no page test: design C1 read);
    // PlusMenu_00's row never under the R item choice, the ocarina or a screen with no menu kind.
    const P::PaneSet plus = P::RowsOf(0x20);
    CHECK(P::PicturePlan(P::PictureIn{true, K::kMenu, true, -1, plus, 0, false}).hide ==
          static_cast<P::PaneSet>(plus | P::RowsOf(0x1)));
    CHECK((P::PicturePlan(P::PictureIn{true, K::kMenu, true, -1, 0, 0, false}).hide & 0x400) == 0x400);
    CHECK((P::PicturePlan(P::PictureIn{true, K::kQuick, true, -1, plus, 0, false}).hide & plus) == 0);
    CHECK((P::PicturePlan(P::PictureIn{true, K::kOcarina, true, -1, plus, 0, false}).hide & plus) == 0);
    CHECK(P::PicturePlan(P::PictureIn{false, K::kNone, true, 1, plus, 0, false}).hide == 0);
    CHECK(P::PicturePlan(P::PictureIn{false, K::kNone, true, 1, plus, plus, false}).restore == plus);
    // Q3 a stays ready: a page that keeps the game's picture restores both fills too.
    CHECK(P::PicturePlan(P::PictureIn{true, K::kMenu, true, -1, plus, 0xc00, true}).restore == 0xc00);
    CHECK(std::string(P::kPicturePanes[0].pane) == "P_Capture_00");
    CHECK(std::string(P::kPicturePanes[4].pane) == "P_Grad_00");
    for (const P::PicturePane& r : P::kPicturePanes) {
        CHECK(std::string(r.pane).rfind("C_", 0) != 0);   // (a capture source pane is never touched)
        CHECK(std::string(r.pane) != "P_Bg_00");          // (the dialog's backing stays, design C4)
        CHECK(std::string(r.pane) != "P_Black_00");
    }
    static_assert(sizeof(P::PaneSet) * 8 >= P::kPicturePanes.size());
    CHECK(std::string(P::MenuName(K::kQuick)) == "quick");
}

TEST_CASE("pause world: our Link's input is off under a dialog we made sharp, never under the ocarina's notes") {
    using K = P::MenuKind;
    CHECK(P::InputOff(false, K::kNone, true));    // (SystemBG_00 / MessageLog_01 / EnemyInfo_00 hidden by us)
    CHECK_FALSE(P::InputOff(false, K::kNone, false));
    CHECK_FALSE(P::InputOff(true, K::kOcarina, true));
    CHECK(P::InputOff(true, K::kMenu, false));
}

namespace {
// A fake UI manager: `mgr` with its screen array; each table screen s at slot 2 + s, screen 0x9000 + 0x1000 s, layout
// 0x50000 + 0x1000 s. The lookup and the pane search count their calls.
struct FakeUi {
    Memory m;
    std::uint64_t mgr = 0x7000, screens = 0x7800;
    int lookups = 0, finds = 0;
    std::uint32_t missing_hash = 0;
    void Screen(std::size_t s, std::uint64_t screen, std::uint64_t layout, std::uint8_t state) {
        m.Put64(screens + 8ull * (2 + s), screen);
        if (screen == 0) return;
        m.Put64(screen + P::kBackdropLayout, layout);
        m.Put(screen + P::kScreenState, &state, 1);
    }
    FakeUi() {
        m.Put64(mgr + P::kUiMgrScreens, screens);
        m.Put32(mgr + P::kUiMgrCount, 16);
        for (std::size_t s = 0; s < P::kPictureScreens.size(); ++s) Screen(s, 0x9000 + 0x1000 * s, 0x50000 + 0x1000 * s, 0);
    }
    P::ScreenGame Game() {
        P::ScreenGame g;
        g.read = m.Reader();
        g.index_of = [this](std::uint64_t, std::uint32_t hash) -> std::int32_t {
            ++lookups;
            if (hash == missing_hash) return -1;
            for (std::size_t s = 0; s < P::kPictureScreens.size(); ++s) {
                if (P::kPictureScreens[s].hash == hash) return static_cast<std::int32_t>(2 + s);
            }
            return -1;
        };
        g.find_pane = [this](std::uint64_t layout, const char* pane) -> std::uint64_t {
            ++finds;
            return layout + std::string(pane).size();
        };
        return g;
    }
};
constexpr auto kAll = static_cast<P::ScreenSet>((1u << P::kPictureScreens.size()) - 1u);
}  // namespace

// design C5 + review B1: resolve once, then reads only; a changed slot pointer or layout re-resolves; a failed read or a
// missing screen skips its rows.
TEST_CASE("pause world: the screen cache resolves once and reads only after") {
    FakeUi ui;
    P::ScreenCache c;
    const P::ScreenGame g = ui.Game();
    ui.Screen(2, 0xb000, 0x52000, 2);   // (SystemBG_00 open)
    P::ScreensNow n = P::ReadScreens(c, g, ui.mgr, 1, kAll);
    CHECK(n.ok);
    CHECK(n.valid == kAll);
    CHECK(n.open == P::RowsOf(0x4));
    CHECK(ui.lookups == 6);   // (one per table screen: 6 with PlusMenu_00, phase 2)
    for (int i = 0; i < 50; ++i) n = P::ReadScreens(c, g, ui.mgr, 2 + i, kAll);
    CHECK(ui.lookups == 6);   // (cache filled once over N updates: no game call per update)
    CHECK(P::PaneOf(c, g, 5) != 0);
    CHECK(P::PaneOf(c, g, 5) == P::PaneOf(c, g, 5));
    CHECK(ui.finds == 1);   // (a pane found once, kept with its layout)
    // The layout made anew: same screen, the pane found again on the new layout, no new lookup.
    ui.Screen(2, 0xb000, 0x62000, 1);
    n = P::ReadScreens(c, g, ui.mgr, 100, kAll);
    CHECK((n.valid & 0x4) != 0);
    CHECK(n.dropped == 0);
    CHECK(c.slots[2].layout == 0x62000);
    CHECK(P::PaneOf(c, g, 5) == 0x62000 + std::string("P_Capture_00").size());
    CHECK(ui.finds == 2);
    CHECK(ui.lookups == 6);
    // B1: the slot's pointer changes (a non-Resident screen freed and re-made): dropped, nothing kept on the old one,
    // looked up again by hash on the next update.
    ui.Screen(4, 0x1e000, 0x54000, 2);   // (not 0xe000: the fake's own slot of screen 5, PlusMenu_00)
    n = P::ReadScreens(c, g, ui.mgr, 200, kAll);
    CHECK((n.dropped & 0x10) != 0);
    CHECK((n.valid & 0x10) == 0);
    CHECK((n.open & P::RowsOf(0x10)) == 0);
    CHECK(c.panes[9] == 0);
    n = P::ReadScreens(c, g, ui.mgr, 201, kAll);
    CHECK(ui.lookups == 7);
    CHECK((n.open & P::RowsOf(0x10)) == P::RowsOf(0x10));
    // A read that fails: the screen dropped, its rows skipped (not open), tried again only after the retry time.
    ui.m.bytes.erase(0x1e000 + P::kBackdropLayout);
    n = P::ReadScreens(c, g, ui.mgr, 300, kAll);
    CHECK((n.valid & 0x10) == 0);
    CHECK((n.open & P::RowsOf(0x10)) == 0);
    const int before = ui.lookups;
    n = P::ReadScreens(c, g, ui.mgr, 301, kAll);
    CHECK(ui.lookups == before);   // (no lookup per update while it fails)
    ui.Screen(4, 0x1e000, 0x54000, 2);
    n = P::ReadScreens(c, g, ui.mgr, 300 + P::kResolveRetryUs, kAll);
    CHECK(ui.lookups == before + 1);
    CHECK((n.valid & 0x10) != 0);
    // Lookups only for the screens allowed now (never under a held world): a fresh cache with none allowed reads nothing.
    P::ScreenCache held;
    const int was = ui.lookups;
    n = P::ReadScreens(held, g, ui.mgr, 1, 0);
    CHECK(n.ok);
    CHECK(n.valid == 0);
    CHECK(ui.lookups == was);
    // A new manager (a title reload): everything resolved anew.
    P::ReadScreens(c, g, ui.mgr + 0x10, 400, kAll);
    CHECK(c.mgr == ui.mgr + 0x10);
}

TEST_CASE("pause world: a screen not found by its hash is skipped and said once, the others work") {
    FakeUi ui;
    ui.missing_hash = P::kPictureScreens[4].hash;
    ui.Screen(3, 0xc000, 0x53000, 2);
    P::ScreenCache c;
    const P::ScreenGame g = ui.Game();
    P::ScreensNow n = P::ReadScreens(c, g, ui.mgr, 1, kAll);
    CHECK(n.missing == 0x10);
    CHECK(n.valid == 0x2f);   // (every screen but EnemyInfo_00)
    CHECK(n.open == P::RowsOf(0x8));
    n = P::ReadScreens(c, g, ui.mgr, 1 + P::kResolveRetryUs, kAll);
    CHECK(n.missing == 0);   // (said once)
    CHECK(ui.lookups == 7);  // (tried again after the retry time only)
    // No manager / no screen array: nothing read, nothing open.
    CHECK_FALSE(P::ReadScreens(c, g, 0, 5, kAll).ok);
}

TEST_CASE("pause world: the menu layer's index, as SeqOneShotSetLayerVisible's run searches the registry") {
    Memory m;
    constexpr std::uint64_t kReg = 0x87000000, kG1 = 0x87100000, kG2 = 0x87200000, kT1 = 0x87300000,
                            kT2 = 0x87400000;
    m.Put32(kReg + P::kRegistryBits, (1u << 3) | (1u << 5));
    m.Put64(kReg + P::kRegistryGroups + 8 * 3, kG1);
    m.Put64(kReg + P::kRegistryGroups + 8 * 5, kG2);
    // Group 3: tags without the menu's.
    m.Put32(kG1 + P::kGroupCap, 4);
    m.Put32(kG1 + P::kGroupCount, 3);
    m.Put64(kG1 + P::kGroupTags, kT1);
    m.Put32(kT1, 0x10), m.Put32(kT1 + 4, 0x20), m.Put32(kT1 + 8, 0xfffffff0u);
    m.Put32(kG1 + P::kGroupIndex, 1);
    // Group 5: sorted tags with it.
    const std::uint32_t tags[] = {0x01000000u, 0x1b6ce343u, 0x450f9d67u, 0xabb747f4u, 0xb9f65e9au};
    m.Put32(kG2 + P::kGroupCap, 8);
    m.Put32(kG2 + P::kGroupCount, 5);
    m.Put64(kG2 + P::kGroupTags, kT2);
    for (std::uint32_t i = 0; i < 5; ++i) m.Put32(kT2 + 4 * i, tags[i]);
    m.Put32(kG2 + P::kGroupIndex, 7);
    CHECK(P::LayerIndex(m.Reader(), kReg, P::kMenuLayerTag) == 7);
    for (const std::uint32_t t : tags) CHECK(P::LayerIndex(m.Reader(), kReg, t) == 7);   // (every place of the search)
    CHECK(P::LayerIndex(m.Reader(), kReg, 0x20) == 1);
    CHECK(P::LayerIndex(m.Reader(), kReg, 0x12345678) == -1);
    // A group whose count is past its cap is skipped, as the run's `ccmp; b.hs`.
    m.Put32(kG2 + P::kGroupCount, 9);
    CHECK(P::LayerIndex(m.Reader(), kReg, P::kMenuLayerTag) == -1);
    m.Put32(kG2 + P::kGroupCount, 0);
    CHECK(P::LayerIndex(m.Reader(), kReg, P::kMenuLayerTag) == -1);
    // One tag: no loop, tags[0] alone.
    m.Put32(kG2 + P::kGroupCount, 1);
    m.Put32(kT2, P::kMenuLayerTag);
    CHECK(P::LayerIndex(m.Reader(), kReg, P::kMenuLayerTag) == 7);
    CHECK(P::LayerIndex(m.Reader(), 0, P::kMenuLayerTag) == -1);
    CHECK(P::LayerIndex(Memory{}.Reader(), kReg, P::kMenuLayerTag) == -1);
}

// fix-owner8-pause-live-3 (design-owner8-pause-live causes 2 and 3): the rows whose visible bit the game's own layout
// animations key (60 02: IsMask, the + pages' steps) are also held off screen by their place; PlusMenu_00's
// P_3DFade_01/02 (the model's captures) are hidden while the world runs under the + menu and shown at every drop.
TEST_CASE("pause world: the rows the game's animations show again are held by their place too") {
    using K = P::MenuKind;
    CHECK(P::MovedRows() == 0x3c01);   // MenuBG_00 P_Capture_00, both P_Equipment3DFade_00, P_3DFade_01/02
    CHECK((P::MovedRows() & P::RowsOf(0x1E)) == 0);   // (R item choice, System dialogs, log, enemy info: unchanged)
    CHECK(P::HeldX(-1080.0f) == -1080.0f + P::kHoldAway);
    CHECK(P::HeldX(1080.0f) - 1080.0f >= 3840.0f);   // (off a 3840-wide screen from any own x the panes have)
    CHECK(P::PutBack(P::HeldX(0.0f), P::HeldX(0.0f)));
    CHECK_FALSE(P::PutBack(5.0f, P::HeldX(0.0f)));   // (placed by the game since: left as it made it)
    CHECK(P::kPaneOwnX == 0x6c);
    CHECK(P::kPaneMovedFn == 0x152af50);
    const P::PaneSet fades = 0x3000;
    const P::PaneSet plus = P::RowsOf(0x20);
    // + menu up, world runs, PlusMenu_00 open: both fades hidden with the rest of the + rows and MenuBG_00's.
    P::PictureOut out = P::PicturePlan(P::PictureIn{true, K::kMenu, true, -1, plus, 0, false});
    CHECK(out.layer_on);
    CHECK((out.hide & fades) == fades);
    CHECK(out.hide == static_cast<P::PaneSet>(plus | P::RowsOf(0x1)));
    // Held: nothing more to hide, nothing to restore.
    out = P::PicturePlan(P::PictureIn{true, K::kMenu, true, -1, plus, out.hide, false});
    CHECK(out.hide == 0);
    CHECK(out.restore == 0);
    const P::PaneSet held = static_cast<P::PaneSet>(plus | P::RowsOf(0x1));
    // Every drop restores them the same update: the world held again, the menu shut, the session over.
    CHECK(P::PicturePlan(P::PictureIn{false, K::kMenu, false, -1, plus, held, false}).restore == held);
    CHECK(P::PicturePlan(P::PictureIn{false, K::kNone, false, -1, 0, held, false}).restore == held);
    CHECK(P::PicturePlan(P::PictureIn{true, K::kNone, true, 1, 0, held, false}).restore == held);
    // Not under another menu kind: the R item choice never hides PlusMenu_00's rows.
    CHECK((P::PicturePlan(P::PictureIn{true, K::kQuick, true, -1, plus, 0, false}).hide & fades) == 0);
    // Solo / world held under the + menu: nothing hidden (0.12.0's pause, the game's own picture).
    CHECK(P::PicturePlan(P::PictureIn{false, K::kMenu, true, -1, plus, 0, false}).hide == 0);
}

// fix-tp-event (NEXT2-101): a map change event taken while the world runs under a menu ran there, ended with no load
// and left a black screen. It is refused while the world runs under a menu, as the menu's hold keeps it in solo.
TEST_CASE("pause world: the map change event waits for the menu to shut while the world runs under it") {
    CHECK(P::RefuseMapChangeUnderMenu("Dm_SY_BancChangeGo", true));
    CHECK_FALSE(P::RefuseMapChangeUnderMenu("Dm_SY_BancChangeGo", false));   // no menu, or the menu pauses the world
    CHECK_FALSE(P::RefuseMapChangeUnderMenu("Dm_SY_BancChangeArrive", true)); // the arrival after a load
    CHECK_FALSE(P::RefuseMapChangeUnderMenu("Dm_SY_BancChangeGoX", true));    // exact name only
    CHECK_FALSE(P::RefuseMapChangeUnderMenu("", true));
}

// fix-emerald-menu-stuck-0141: the Kokiri Emerald's event opens the - menu on Key Items for its "open performance",
// which lets B or A close it only once its steps end; it was made for a paused world. A menu an event opened keeps the
// game's pause (no hold goes), through its closing tail; a menu the player opens lets them go as before.
TEST_CASE("pause world: a menu an event opened keeps the game's pause (#emerald)") {
    using K = P::MenuKind;
    // The latch: on while a menu kind is in front and an event runs; kept while that menu stays (the event's word may
    // flicker) and through its closing tail; gone once no menu kind is in front past the tail.
    CHECK_FALSE(P::EventMenuNow(false, K::kMenu, false, false));   // the player's own menu
    CHECK(P::EventMenuNow(false, K::kMenu, false, true));          // the event's menu
    CHECK(P::EventMenuNow(true, K::kMenu, false, false));          // still that menu
    CHECK(P::EventMenuNow(true, K::kNone, true, false));           // its closing tail
    CHECK_FALSE(P::EventMenuNow(true, K::kNone, false, true));     // gone past the tail (an event alone: no menu)
    CHECK_FALSE(P::EventMenuNow(false, K::kNone, true, true));     // no menu: never on
    // Only the + / - menu: the free ocarina is an event (Dm_SY_Ocarina), its notes and the item choice keep phase 1a
    // (their holds go in a session), latched before or not.
    CHECK_FALSE(P::EventMenuNow(false, K::kOcarina, false, true));
    CHECK_FALSE(P::EventMenuNow(false, K::kQuick, false, true));
    CHECK_FALSE(P::EventMenuNow(false, K::kForms, false, true));
    CHECK_FALSE(P::EventMenuNow(true, K::kOcarina, false, true));
    CHECK_FALSE(P::EventMenuNow(true, K::kQuick, true, true));
    CHECK(P::MayGo(0xba597383u, P::GateFor(K::kOcarina, false, P::EventMenuNow(false, K::kOcarina, false, true))));
    // The gate: under the event's menu no hold may go, not even PostGamePause in the tail.
    for (const std::uint32_t key : {0xb584333eu, 0xba597383u, 0x90ddf88bu}) {
        CAPTURE(key);
        CHECK_FALSE(P::MayGo(key, P::GateFor(K::kMenu, false, true)));
        CHECK_FALSE(P::MayGo(key, P::GateFor(K::kNone, true, true)));
        CHECK(P::MayGo(key, P::GateFor(K::kMenu, false, false)));   // the player's menu: as before
        Memory m;
        m.Manager({1});
        m.Put32(kArray + P::kHoldKey, key);
        const P::Snapshot s = P::Take(m.Reader(), kBase);
        REQUIRE(s.ok);
        CHECK(P::PlanFor(true, true, false, s, P::GateFor(K::kMenu, false, true)) == P::Plan::kWait);
        CHECK(P::PlanFor(true, true, false, s, P::GateFor(K::kMenu, false, false)) == P::Plan::kRelease);
    }
    // The 2-argument gate is unchanged (the player's menus).
    CHECK(P::GateFor(K::kMenu, false, false).menu_up == P::GateFor(K::kMenu, false).menu_up);
    CHECK(P::GateFor(K::kNone, true, false).tail == P::GateFor(K::kNone, true).tail);
}

// fix-quickswitch-camera-0144 (dauro 12-16): only the R item choice keeps the camera stick from the camera (its cursor
// reads that stick; it takes no hold, so the world and the camera run under it, solo too). The + / - menus, the
// ocarina's notes and the forms strip are covered elsewhere (their holds and InputOff, the songs, the strip's own pad).
TEST_CASE("pause world: the camera's input is off under the R item choice only") {
    using K = P::MenuKind;
    CHECK(P::CameraOff(K::kQuick));
    CHECK_FALSE(P::CameraOff(K::kNone));
    CHECK_FALSE(P::CameraOff(K::kMenu));
    CHECK_FALSE(P::CameraOff(K::kOcarina));
    CHECK_FALSE(P::CameraOff(K::kForms));
    // (and nothing about it changes InputOff: the move stick and the buttons keep their own rules)
    CHECK_FALSE(P::InputOff(false, K::kQuick));
}

// ---- fix-title-stuck-session-world-0144: System's questions hold the world (TitleHold, TakeBack) ----
namespace {
using K = P::MenuKind;
constexpr std::uint32_t kGamePause = 0xba597383u;
// A snapshot with the given (key, count) holds held (count > 0 only, as Take lists them).
P::Snapshot Held(std::initializer_list<std::pair<std::uint32_t, std::uint32_t>> holds) {
    P::Snapshot s;
    s.ok = true, s.manager = kManager, s.holds = 3;
    std::uint32_t i = 0;
    for (const auto& [key, count] : holds) {
        if (count != 0) s.held.push_back(P::Hold{i, key, count, {}});
        ++i;
    }
    return s;
}
// What TitleHold::After reads besides the snapshot.
P::TitleHold::AfterIn AI(bool runs, bool menu_up, int made = 0, int phase = 0, bool title = false, std::uint64_t now = 1) {
    P::TitleHold::AfterIn in;
    in.world_runs = runs, in.menu_up = menu_up, in.made_lately = made, in.drive_phase = phase, in.title_up = title;
    in.now_us = now;
    return in;
}
}  // namespace

TEST_CASE("title hold: a System question under the + menu: latch on, gate lets nothing go, plan kTake when the menu hold reads 0") {
    P::TitleHold t;
    t.MenuUp();
    t.LetGo(kGamePause);   // (the + menu's release let GamePause go: the world ran)
    const P::Snapshot free = Held({{kGamePause, 0}});
    CHECK_FALSE(t.WantsTake(free));   // (no question yet: nothing)
    CHECK(t.Latch(true, true, K::kMenu, false, true, true));
    CHECK(t.On());
    CHECK(t.Picture());   // (the world ran: the picture stays live)
    const P::MenuGate gate = P::GateFor(K::kMenu, false, t.On());
    CHECK_FALSE(gate.menu_up);
    CHECK_FALSE(gate.tail);
    const P::Snapshot held = Held({{kGamePause, 1}, {P::kPostGamePause, 1}});
    CHECK(P::PlanFor(true, true, false, held, gate) == P::Plan::kWait);   // (nothing goes under the latch)
    CHECK(t.WantsTake(free));
    CHECK(P::PlanFor(true, true, false, free, gate, t.WantsTake(free)) == P::Plan::kTake);
    CHECK_FALSE(t.WantsTake(held));   // (already above 0: nothing, never 2)
    // every System question is the same one condition; the latch needs the + / - menu in front
    P::TitleHold u;
    CHECK_FALSE(u.Latch(true, true, K::kQuick, false, false, true));
    CHECK_FALSE(u.Latch(true, true, K::kNone, false, false, true));
    CHECK_FALSE(u.On());
}

TEST_CASE("title hold: Take mirrors Release: count 0 -> 1, notify called with (sub, key, 1), count 1: no take") {
    Memory m;
    m.Manager({0, 0, 0});
    m.Put32(kArray + P::kHoldSize * 1 + P::kHoldKey, kGamePause);
    constexpr std::uint64_t kVt = 0x87000000, kFn = 0x88000000;
    m.Put64(kManager + P::kNotify, kVt);
    m.Put64(kVt, kFn);
    const P::Snapshot s = P::Take(m.Reader(), kBase);
    REQUIRE(s.ok);
    std::vector<std::array<std::uint64_t, 4>> calls;
    bool notify_ok = true;
    P::TakeIo io;
    io.read = m.Reader();
    io.cas = [&](std::uint64_t at, std::uint32_t expected, std::uint32_t desired, std::uint32_t* seen) {
        std::uint32_t now = 0;
        if (!m.Reader()(at, &now, 4)) return false;
        *seen = now;
        if (now == expected) m.Put32(at, desired);
        return true;
    };
    io.notify = [&](std::uint64_t fn, std::uint64_t sub, std::uint32_t key, std::uint32_t value) {
        std::uint32_t count = 0;
        m.Reader()(kArray + P::kHoldSize * 1 + P::kHoldCount, &count, 4);
        CHECK(count == 1);   // (the count moved BEFORE the notify, as the game's ask)
        calls.push_back({fn, sub, key, value});
        return notify_ok;
    };
    const P::TakeResult r = P::TakeBack(io, s, kGamePause);
    CHECK(r.took == P::Took::kYes);
    CHECK(r.index == 1);
    CHECK(r.before == 0);
    CHECK(r.after == 1);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0] == std::array<std::uint64_t, 4>{kFn, kManager + P::kNotify, kGamePause, 1});
    CHECK(r.line == "coop: pause world: menu hold 1 key 0xba597383: count 0 -> 1 (System's question): taken back");
    // count 1 now: no take, no notify
    const P::TakeResult again = P::TakeBack(io, P::Take(m.Reader(), kBase), kGamePause);
    CHECK(again.took == P::Took::kHeld);
    CHECK(calls.size() == 1);
    // take failed (the notify cannot be called): the count is put back, one line naming it
    m.Put32(kArray + P::kHoldSize * 1 + P::kHoldCount, 0);
    notify_ok = false;
    const P::TakeResult failed = P::TakeBack(io, P::Take(m.Reader(), kBase), kGamePause);
    CHECK(failed.took == P::Took::kFailed);
    std::uint32_t count = 9;
    m.Reader()(kArray + P::kHoldSize * 1 + P::kHoldCount, &count, 4);
    CHECK(count == 0);
    CHECK(failed.line.find("not taken back, the answer is not kept") != std::string::npos);
    // a key the manager has not: failed, nothing written
    CHECK(P::TakeBack(io, P::Take(m.Reader(), kBase), 0xdeadbeefu).took == P::Took::kFailed);
}

TEST_CASE("title hold: answer No (question gone, menu open): latch off, next update releases, WorldRuns true again") {
    P::TitleHold t;
    t.MenuUp();
    t.LetGo(kGamePause);
    REQUIRE(t.Latch(true, true, K::kMenu, false, true, true));
    t.Taken(kGamePause, true, false);
    CHECK(t.TakenKey() == kGamePause);
    const P::Snapshot held = Held({{kGamePause, 1}});
    CHECK(t.After(held, AI(false, true)) == 0);
    CHECK_FALSE(t.Latch(true, true, K::kMenu, false, true, true));   // (still up: stays)
    CHECK(t.Latch(true, false, K::kMenu, false, true, true));        // (No: gone, the menu open)
    CHECK_FALSE(t.On());
    CHECK_FALSE(t.Picture());
    const P::MenuGate gate = P::GateFor(K::kMenu, false, t.On());
    CHECK(P::PlanFor(true, true, false, held, gate, t.WantsTake(held)) == P::Plan::kRelease);
    CHECK(P::Releasable(held, gate)->key == kGamePause);
    const P::Snapshot free = Held({{kGamePause, 0}});
    CHECK(P::WorldFree(free));   // (released: the module's WorldRuns = menu up, let go, nothing held)
    CHECK(t.After(free, AI(true, true)) == 0);
    CHECK(t.TakenKey() == 0);    // (let go: nothing of ours left)
}

TEST_CASE("title hold: answered yes: latch through state 3 and the tail, PostGamePause not let go, the game's own release brings the count to 0, none left") {
    P::TitleHold t;
    t.MenuUp();
    t.LetGo(kGamePause);
    REQUIRE(t.Latch(true, true, K::kMenu, false, true, true));
    t.Taken(kGamePause, true, false);
    // yes: the question goes, the menu shuts (pages not open): the latch stays
    CHECK_FALSE(t.Latch(true, false, K::kMenu, false, false, false));
    CHECK(t.On());
    // the game's own release at state 2 -> 3 finds 1 and lets it go; it takes PostGamePause
    const P::Snapshot closing = Held({{kGamePause, 0}, {P::kPostGamePause, 1}});
    CHECK_FALSE(t.WantsTake(closing));   // (once per latch: never a second take)
    CHECK(P::PlanFor(true, true, false, closing, P::GateFor(K::kMenu, false, t.On()), t.WantsTake(closing)) ==
          P::Plan::kWait);
    CHECK(t.After(closing, AI(false, true)) == 0);
    CHECK(t.TakenKey() == 0);
    // the tail: no menu kind, PostGamePause held: not let go (the game's own)
    CHECK_FALSE(t.Latch(true, false, K::kNone, true, false, false));
    CHECK(t.On());
    const P::MenuGate tail = P::GateFor(K::kNone, true, t.On());
    CHECK_FALSE(P::MayGo(P::kPostGamePause, tail));
    CHECK(P::PlanFor(true, true, false, closing, tail) == P::Plan::kWait);
    CHECK(P::MayGo(P::kPostGamePause, P::GateFor(K::kNone, true)));   // (without the latch it would have gone)
    // past the tail: off
    CHECK(t.Latch(true, false, K::kNone, false, false, false));
    CHECK_FALSE(t.On());
}

TEST_CASE("title hold: option off / solo / co-op idle: no take, no latch") {
    P::TitleHold t;
    t.MenuUp();
    t.LetGo(kGamePause);
    CHECK_FALSE(t.Latch(false, true, K::kMenu, false, true, false));
    CHECK_FALSE(t.On());
    CHECK_FALSE(t.WantsTake(Held({{kGamePause, 0}})));
    CHECK(P::PlanFor(false, true, false, Held({{kGamePause, 0}}), P::GateFor(K::kMenu, false, t.On()),
                     t.WantsTake(Held({{kGamePause, 0}}))) == P::Plan::kIdle);
    CHECK_FALSE(P::HoldPending(false, true, false, false, 0));   // (solo / idle: A never kept)
    // the session ended with the latch on: Idle clears the latch and the key
    REQUIRE(t.Latch(true, true, K::kMenu, false, true, true));
    t.Idle();
    CHECK_FALSE(t.On());
    CHECK(t.LetKey() == 0);
}

TEST_CASE("title hold: take failed: logged once, A not kept, no retry") {
    P::TitleHold t;
    t.MenuUp();
    t.LetGo(kGamePause);
    REQUIRE(t.Latch(true, true, K::kMenu, false, true, true));
    t.Taken(kGamePause, false, true);
    CHECK(t.Failed());
    CHECK(t.On());   // (the latch stays: nothing is let go under it)
    CHECK_FALSE(t.WantsTake(Held({{kGamePause, 0}})));
    CHECK_FALSE(P::HoldPending(true, true, t.HeldSeen(), t.Failed(), 0));
    t.NewQuestion();   // (the next question tries again)
    CHECK_FALSE(t.Failed());
}

TEST_CASE("title hold: the answer waits until the hold is seen in force for 2 updates, 8 s at most") {
    P::TitleHold t;
    t.MenuUp();
    t.LetGo(kGamePause);
    REQUIRE(t.Latch(true, true, K::kMenu, false, true, true));
    CHECK(P::HoldPending(true, true, t.HeldSeen(), t.Failed(), 0));
    t.Taken(kGamePause, true, false);
    const P::Snapshot held = Held({{kGamePause, 1}});
    t.After(held, AI(false, true, 0, 0, false, 1));
    CHECK(P::HoldPending(true, true, t.HeldSeen(), t.Failed(), 100000));   // (1 update)
    t.After(held, AI(false, true, 0, 0, false, 16701));
    CHECK_FALSE(t.HeldSeen());   // (fix-title-stuck-quiet-0144: 2 updates under the 1 s floor wait)
    t.After(held, AI(false, true, 0, 0, false, 1000001));
    CHECK_FALSE(t.HeldSeen());   // (1 update past the floor)
    t.After(held, AI(false, true, 0, 0, false, 1016701));
    CHECK(t.HeldSeen());
    CHECK_FALSE(P::HoldPending(true, true, t.HeldSeen(), t.Failed(), 100000));
    CHECK(P::HoldPending(true, true, false, false, P::kHoldPendingMaxUs - 1));
    CHECK_FALSE(P::HoldPending(true, true, false, false, P::kHoldPendingMaxUs));   // (the cap: A passes as before)
    CHECK_FALSE(P::HoldPending(true, false, false, false, 0));                     // (no question under the menu)
    // a world still running is never 'held'
    P::TitleHold w;
    w.MenuUp();
    REQUIRE(w.Latch(true, true, K::kMenu, false, true, true));
    w.After(Held({{kGamePause, 0}}), AI(true, true));
    w.After(Held({{kGamePause, 0}}), AI(true, true));
    CHECK_FALSE(w.HeldSeen());
}

TEST_CASE("title hold: picture: panes stay hidden under the title hold, restored at close as before") {
    // under the latch the module asks the picture as live (world held): the same plan as while the world ran
    const P::PictureIn ran{true, K::kMenu, true, -1, 0, 0, false};
    const P::PictureIn held{true, K::kMenu, false, -1, 0, P::RowsOf(P::BackdropScreens(K::kMenu)), false};
    CHECK(P::PicturePlan(ran).layer_on);
    CHECK(P::PicturePlan(held).layer_on);
    CHECK(P::PicturePlan(held).restore == 0);   // (nothing shown again: no blur, no pop)
    // the menu closed (no menu kind): every row we hold comes back, as before
    const P::PictureIn closed{false, K::kNone, false, -1, 0, P::RowsOf(P::BackdropScreens(K::kMenu)), false};
    CHECK(P::PicturePlan(closed).restore == P::RowsOf(P::BackdropScreens(K::kMenu)));
    // the world never ran under this menu (an event's): no live picture under the latch
    P::TitleHold t;
    REQUIRE(t.Latch(true, true, K::kMenu, false, true, false));
    CHECK_FALSE(t.Picture());
    // our Link's input stays off (picture_live)
    CHECK(P::InputOff(false, K::kMenu, true));
}

// fix-title-stuck-root-0144 item 6: no guard of 30 updates; a hold we took is ours until the trip is over.
TEST_CASE("title hold: a hold we took is not let go before the trip's end (no 30-update guard)") {
    P::TitleHold t;
    t.MenuUp();
    t.LetGo(kGamePause);
    REQUIRE(t.Latch(true, true, K::kMenu, false, false, true));
    t.Taken(kGamePause, true, false);
    const P::Snapshot held = Held({{kGamePause, 1}});
    P::TitleHold::AfterIn q = AI(false, true);
    q.question_up = true;
    q.yes_side = true;      // (the pad's yes to the question: a trip)
    CHECK(t.After(held, q) == 0);
    REQUIRE(t.Latch(true, false, K::kNone, false, false, false));   // (gone with no menu, past the tail)
    constexpr std::uint64_t t0 = 5000000;
    for (unsigned i = 0; i < 200; ++i) CHECK(t.After(held, AI(false, false, 0, 0, false, t0 + i * 16000)) == 0);
    CHECK(t.After(held, AI(false, false, 0, 0, false, t0 + P::kTripMaxUs - 1)) == 0);
    // the pad's trip with no title: kTripMaxUs after the latch and the menu went, let go once so the game is playable
    CHECK(t.After(held, AI(false, false, 0, 0, false, t0 + P::kTripMaxUs)) == kGamePause);
    CHECK(t.After(held, AI(false, false, 0, 0, false, t0 + P::kTripMaxUs + 1)) == 0);
    CHECK(t.TakenCount() == 0);
}

// review-0144-jn: a yes trip whose menu comes back and goes again: kTripMaxUs counts from the last close, not the first.
TEST_CASE("title hold: a yes trip, the menu back and gone again: the 20 s count from the last close") {
    P::TitleHold t;
    t.MenuUp();
    t.LetGo(kGamePause);
    REQUIRE(t.Latch(true, true, K::kMenu, false, false, true));
    t.Taken(kGamePause, true, false);
    const P::Snapshot held = Held({{kGamePause, 1}});
    P::TitleHold::AfterIn q = AI(false, true, 0, 0, false, 1000);
    q.yes_side = true;
    CHECK(t.After(held, q) == 0);
    REQUIRE(t.Latch(true, false, K::kNone, false, false, false));
    constexpr std::uint64_t t0 = 1000000, t1 = 3000000;
    CHECK(t.After(held, AI(false, false, 0, 0, false, t0)) == 0);   // (the first close)
    q.now_us = 2000000;
    CHECK(t.After(held, q) == 0);                                    // (a menu in front again)
    CHECK(t.After(held, AI(false, false, 0, 0, false, t1)) == 0);   // (gone again)
    CHECK(t.After(held, AI(false, false, 0, 0, false, t0 + P::kTripMaxUs)) == 0);
    CHECK(t.After(held, AI(false, false, 0, 0, false, t1 + P::kTripMaxUs)) == kGamePause);
}

// review-0144-jh: the System page's latch with no question under it (the menu shut with B): no trip, our taken keys go at
// once (a key a question let go earlier in this menu may have no claim of the game's left: a frozen world for 20 s).
TEST_CASE("title hold: the page's latch with no question, the menu shut: taken keys let go at once") {
    constexpr std::uint32_t kMenuOpen = P::kMenuHolds[0];   // (hold 14, the menu's own)
    P::TitleHold t;
    t.MenuUp();
    t.LetGo(kMenuOpen);
    t.LetGo(kGamePause);   // (an earlier question's hold, its question gone: the game claims it no more)
    REQUIRE(t.Latch(true, true, K::kMenu, false, false, true));   // (the page asks: no question up)
    t.Taken(kMenuOpen, true, false);
    t.Taken(kGamePause, true, false);
    const P::Snapshot both = Held({{kMenuOpen, 1}, {kGamePause, 1}});
    CHECK(t.After(both, AI(false, true)) == 0);
    // B: the game's close lets its menu hold go; the stale one stays at 1
    const P::Snapshot stale = Held({{kMenuOpen, 0}, {kGamePause, 1}});
    CHECK_FALSE(t.Latch(true, false, K::kNone, true, false, false));   // (the tail: on)
    CHECK(t.After(stale, AI(false, false, 0, 0, false, 1000)) == 0);
    REQUIRE(t.Latch(true, false, K::kNone, false, false, false));     // (past the tail: off)
    CHECK(t.After(stale, AI(false, false, 0, 0, false, 2000)) == kGamePause);
    CHECK(t.TakenCount() == 0);
}

TEST_CASE("title hold: our drive's trip: kept while the drive runs, let go when it ends with no title") {
    P::TitleHold t;
    t.MenuUp();
    t.LetGo(kGamePause);
    REQUIRE(t.Latch(true, true, K::kMenu, false, false, true));
    t.Taken(kGamePause, true, false);
    const P::Snapshot held = Held({{kGamePause, 1}});
    CHECK(t.After(held, AI(false, true, 0, 3, false, 1000)) == 0);   // (the menu up, answered)
    REQUIRE(t.Latch(true, false, K::kNone, false, false, false));
    for (unsigned i = 0; i < 100; ++i) CHECK(t.After(held, AI(false, false, 0, 3, false, 2000 + i * P::kTripMaxUs)) == 0);
    CHECK(t.After(held, AI(false, false, 0, 0, false, 3000)) == kGamePause);   // (gave up / left with no title)
    CHECK(t.TakenCount() == 0);
}

TEST_CASE("title hold: the title up lets go only a taken key the manager still holds") {
    P::TitleHold t;
    t.MenuUp();
    t.LetGo(kGamePause);
    t.LetGo(P::kMenuHolds[0]);
    REQUIRE(t.Latch(true, true, K::kMenu, false, false, true));
    t.Taken(kGamePause, true, false);
    t.Taken(P::kMenuHolds[0], true, false);
    REQUIRE(t.TakenCount() == 2);
    REQUIRE(t.Latch(true, false, K::kNone, false, false, false));
    // the game's own release took GamePause down; the other one still held
    const P::Snapshot one = Held({{P::kMenuHolds[0], 1}, {kGamePause, 0}});
    CHECK(t.After(one, AI(false, false, 0, 0, true, 10)) == P::kMenuHolds[0]);
    CHECK(t.TakenCount() == 0);
    CHECK(t.After(Held({{P::kMenuHolds[0], 0}}), AI(false, false, 0, 0, true, 11)) == 0);
    // the title up with nothing of ours held: nothing
    P::TitleHold u;
    u.MenuUp();
    u.LetGo(kGamePause);
    REQUIRE(u.Latch(true, true, K::kMenu, false, false, true));
    u.Taken(kGamePause, true, false);
    REQUIRE(u.Latch(true, false, K::kNone, false, false, false));
    CHECK(u.After(Held({{kGamePause, 0}}), AI(false, false, 0, 0, true, 10)) == 0);
    CHECK(u.TakenCount() == 0);
}

// item 2: every key this menu let go is kept and taken back, one per update.
TEST_CASE("title hold: two keys let go -> both taken back, one per update") {
    constexpr std::uint32_t kMenuOpen = P::kMenuHolds[0];   // (hold 14, let go at the open)
    P::TitleHold t;
    t.MenuUp();
    t.LetGo(kMenuOpen);
    t.LetGo(kGamePause);
    t.LetGo(kMenuOpen);   // (again: kept once)
    CHECK(t.LetCount() == 2);
    REQUIRE(t.Latch(true, true, K::kMenu, false, false, true));
    CHECK(t.WantsTake(Held({{kMenuOpen, 0}, {kGamePause, 0}})) == kMenuOpen);
    t.Taken(kMenuOpen, true, false);
    CHECK(t.WantsTake(Held({{kMenuOpen, 1}, {kGamePause, 0}})) == kGamePause);
    t.Taken(kGamePause, true, false);
    CHECK(t.WantsTake(Held({{kMenuOpen, 1}, {kGamePause, 1}})) == 0);
    CHECK(t.TakenCount() == 2);
    // a tried key that reads 0 again is not taken twice under this latch
    CHECK(t.WantsTake(Held({{kMenuOpen, 0}, {kGamePause, 1}})) == 0);
    // MenuUp (a new menu past the tail) learns the keys anew
    t.MenuUp();
    CHECK(t.LetCount() == 0);
}

// item 3: held_seen = every let-go key held AND quiet (no actor made lately), kHeldUpdates updates.
TEST_CASE("title hold: held-and-quiet: another key held is not enough, actors made lately wait, the cap passes") {
    constexpr std::uint32_t kMenuOpen = P::kMenuHolds[0];
    P::TitleHold t;
    t.MenuUp();
    t.LetGo(kGamePause);
    REQUIRE(t.Latch(true, true, K::kMenu, false, false, true));
    const P::Snapshot other = Held({{kMenuOpen, 1}, {kGamePause, 0}});   // (the boot's or the open's other hold only)
    std::uint64_t now = 1;
    const auto step = [&](P::TitleHold& h, const P::Snapshot& s, int made) {
        h.After(s, AI(false, true, made, 0, false, now));
        now += 16700;
    };
    for (int i = 0; i < 4; ++i) step(t, other, 0);
    CHECK_FALSE(t.HeldSeen());
    const P::Snapshot held = Held({{kMenuOpen, 1}, {kGamePause, 1}});
    for (int i = 0; i < 70; ++i) step(t, held, 3);   // (the re-make loop: 3 actors in the last 1 s, past the floor)
    CHECK_FALSE(t.HeldSeen());
    CHECK(P::HoldPending(true, true, t.HeldSeen(), t.Failed(), 0));
    step(t, held, 0);
    CHECK_FALSE(t.HeldSeen());   // (1 update)
    step(t, held, 0);
    CHECK(t.HeldSeen());
    CHECK_FALSE(P::HoldPending(true, true, t.HeldSeen(), t.Failed(), 0));
    step(t, held, 1);   // (quiet no more: waits again)
    CHECK_FALSE(t.HeldSeen());
    CHECK(P::kHoldPendingMaxUs == 8000000);
    CHECK(P::HoldPending(true, true, false, false, P::kHoldPendingMaxUs - 1));
    CHECK_FALSE(P::HoldPending(true, true, false, false, P::kHoldPendingMaxUs));   // (the cap: the answer passes)
    // nothing let go (our drive: the menu held from its open, as in solo): held as soon as it is quiet
    P::TitleHold d;
    d.MenuUp();
    REQUIRE(d.Latch(true, true, K::kMenu, false, false, false));
    d.After(other, AI(false, true, 0, 0, false, 1));         // (the latch's first update: the floor counts from here)
    d.After(other, AI(false, true, 0, 0, false, 500000));
    CHECK_FALSE(d.HeldSeen());
    d.After(other, AI(false, true, 0, 0, false, 1000001));
    d.After(other, AI(false, true, 0, 0, false, 1016701));
    CHECK(d.HeldSeen());
}

// fix-title-stuck-black-0144 item 1: yes / No from the answer itself, not from counting page updates.
TEST_CASE("title hold: the answer decides: yes stays latched through any number of state-2 pages, No unlatches") {
    using A = P::Answer;
    // a yes is never No, however long the menu's pages stay in state 2 (the fade after a yes: 22379 -> 22417)
    CHECK_FALSE(P::AnswerSaysNo(A::kYes, true, 0));
    CHECK_FALSE(P::AnswerSaysNo(A::kYes, true, 10 * P::kNoAfterUs));
    CHECK(P::AnswerSaysNo(A::kNo, true, 0));       // (the other button / B: at once)
    CHECK(P::AnswerSaysNo(A::kNo, false, 0));
    // the button not read (or no answer seen): yes-side for 1 s of state-2 pages, then No; never with the menu closing
    CHECK_FALSE(P::AnswerSaysNo(A::kUnread, true, P::kNoAfterUs - 1));
    CHECK(P::AnswerSaysNo(A::kUnread, true, P::kNoAfterUs));
    CHECK_FALSE(P::AnswerSaysNo(A::kUnread, false, 5 * P::kNoAfterUs));
    CHECK_FALSE(P::AnswerSaysNo(A::kNone, true, P::kNoAfterUs - 1));
    CHECK(P::AnswerSaysNo(A::kNone, true, P::kNoAfterUs));
    CHECK(P::AnswerSaysYes(A::kYes, false));
    CHECK(P::AnswerSaysYes(A::kUnread, true));      // (an A, then the menu closing: a yes)
    CHECK_FALSE(P::AnswerSaysYes(A::kUnread, false));
    CHECK_FALSE(P::AnswerSaysYes(A::kNone, true));   // (no answer: the menu shut with B, not a yes)
    CHECK_FALSE(P::AnswerSaysYes(A::kNo, true));
    P::TitleHold t;
    REQUIRE(t.Latch(true, true, K::kMenu, false, false, true));
    t.AnsweredYes();
    for (int i = 0; i < 12; ++i) {   // (10+ state-2 page updates after the yes: still on)
        CHECK_FALSE(t.Latch(true, false, K::kMenu, false, P::AnswerSaysNo(A::kYes, true, i * 100000u), false));
    }
    CHECK(t.On());
    CHECK_FALSE(t.Latch(true, false, K::kNone, true, false, false));   // (the menu gone, inside the tail)
    CHECK(t.Latch(true, false, K::kNone, false, false, false));        // (past the tail: off)
    CHECK_FALSE(t.Latch(true, true, K::kMenu, false, false, false));   // (after a yes: no new latch until MenuUp)
    CHECK_FALSE(t.On());
    t.MenuUp();
    CHECK(t.Latch(true, true, K::kMenu, false, false, false));         // (a new menu: asks again)
    P::TitleHold n;
    REQUIRE(n.Latch(true, true, K::kMenu, false, false, true));
    CHECK(n.Latch(true, false, K::kMenu, false, P::AnswerSaysNo(A::kNo, true, 0), false));   // (No: off in that update)
    CHECK_FALSE(n.On());
}

// item 2: a closing menu asks nothing; the question's tail alone asks nothing; no take after a yes or while not asking.
TEST_CASE("title hold: no latch and no take on a closing menu, none after a yes") {
    CHECK_FALSE(P::HoldAsks(true, true, true, false));    // (pages state 3: nothing asks)
    CHECK_FALSE(P::HoldAsks(true, false, false, true));   // (the question's tail only, not live)
    CHECK(P::HoldAsks(false, true, false, true));         // (the question live, the menu open)
    P::TitleHold t;
    t.MenuUp();
    t.LetGo(P::kMenuHolds[0]);
    t.LetGo(kGamePause);
    REQUIRE(t.Latch(true, true, K::kMenu, false, false, true));
    const P::Snapshot none = Held({{P::kMenuHolds[0], 0}, {kGamePause, 0}});
    CHECK(t.WantsTake(none, false) == 0);                 // (not asking this update: no take)
    CHECK(t.WantsTake(none, true) == P::kMenuHolds[0]);
    t.AnsweredYes();
    CHECK(t.WantsTake(none, true) == 0);                  // (after the yes: the closing menu's holds are the game's)
    CHECK(t.YesGiven());
    t.MenuUp();
    CHECK_FALSE(t.YesGiven());
}

// item 3: a take is never forgotten while held: GiveBack returns each, Idle keeps what is not yet given back.
TEST_CASE("title hold: kFallback / kIdle with two keys taken: both given back before the state is forgotten") {
    constexpr std::uint32_t kMenuOpen = P::kMenuHolds[0];
    P::TitleHold t;
    t.MenuUp();
    t.LetGo(kMenuOpen);
    t.LetGo(kGamePause);
    REQUIRE(t.Latch(true, true, K::kMenu, false, false, true));
    t.Taken(kMenuOpen, true, false);
    t.Taken(kGamePause, true, false);
    REQUIRE(t.TakenCount() == 2);
    t.Idle();                       // (kIdle before the give-back: the takes are kept)
    CHECK_FALSE(t.On());
    CHECK(t.TakenCount() == 2);
    const P::Snapshot both = Held({{kMenuOpen, 1}, {kGamePause, 1}});
    CHECK(t.GiveBack(both) == kMenuOpen);
    CHECK(t.GiveBack(Held({{kMenuOpen, 0}, {kGamePause, 1}})) == kGamePause);
    CHECK(t.GiveBack(Held({{kMenuOpen, 0}, {kGamePause, 0}})) == 0);
    CHECK(t.TakenCount() == 0);
    // a key the game already let go is dropped, not released
    P::TitleHold u;
    u.MenuUp();
    u.LetGo(kGamePause);
    REQUIRE(u.Latch(true, true, K::kMenu, false, false, true));
    u.Taken(kGamePause, true, false);
    CHECK(u.GiveBack(Held({{kGamePause, 0}})) == 0);
    CHECK(u.TakenCount() == 0);
}

TEST_CASE("title hold: the phase 0 answer line") {
    P::AnswerState a;
    a.let = {0xb584333eu, 0xba597383u, 0};
    a.let_n = 2;
    a.held = {0xb584333eu, 0xba597383u};
    a.held_n = 2;
    a.held_ms = 1200, a.made = 0, a.drive_phase = 2, a.waited_ms = 340;
    CHECK(P::AnswerLine(a) == "coop: pause world: title answer: keys let go 0xb584333e 0xba597383, held 0xb584333e "
                              "0xba597383, held for 1200 ms, actors made in the last 1 s: 0, drive phase 2, waited 340 ms");
    P::AnswerState none;
    none.cap = true, none.waited_ms = 8000;
    CHECK(P::AnswerLine(none) == "coop: pause world: title answer: keys let go none, held none, held for no ms, actors "
                                 "made in the last 1 s: not read, drive phase 0, waited 8000 ms (the 8 s cap passed: "
                                 "answered without held-and-quiet)");
}

TEST_CASE("title hold: step 2's switch: the latch at the System page") {
    CHECK(P::kHoldAtSystemPage);   // (fix-title-stuck-root-0144: step 2 ships: the page)
    CHECK(P::HoldAsks(P::kHoldAtSystemPage, true, false, true));
    CHECK(P::HoldAsks(P::kHoldAtSystemPage, false, true, true));
    CHECK_FALSE(P::HoldAsks(false, false, true, true));   // (the page answered No: asks no more until left)
    CHECK(P::HoldAsks(true, false, true, true));   // (kHoldAtSystemPage true: latch on at page 5)
    P::TitleHold t;
    CHECK(t.Latch(true, P::HoldAsks(true, false, true, true), K::kMenu, false, true, true));
    CHECK_FALSE(t.Latch(true, P::HoldAsks(true, false, true, true), K::kMenu, false, true, true));   // (stays on page 5)
    CHECK(t.Latch(true, P::HoldAsks(true, false, false, true), K::kMenu, false, true, true));        // (another page: off)
}

// ---- fix-title-stuck-quiet-0144: the HELD FLOOR (1 s) decides; the made count (always on) only catches a busy world ----
namespace {
// Updates of 16.7 ms from `now`: every one After(s, made) at its time.
struct Clock {
    std::uint64_t now = 1;
    void Step(P::TitleHold& h, const P::Snapshot& s, int made = 0) {
        h.After(s, AI(false, true, made, 0, false, now));
        now += 16700;
    }
};
}  // namespace

TEST_CASE("title hold: a release game: made_lately always 0: the 1 s floor decides, not 2 updates") {
    CHECK(P::kHeldFloorUs == 1000000);
    CHECK(P::kHeldUpdates == 2);
    P::TitleHold t;
    t.MenuUp();
    t.LetGo(kGamePause);
    REQUIRE(t.Latch(true, true, K::kMenu, false, true, true));
    const P::Snapshot held = Held({{kGamePause, 1}});
    Clock c;
    const std::uint64_t start = c.now;
    c.Step(t, held);
    c.Step(t, held);
    CHECK_FALSE(t.HeldSeen());   // (cef2f6b75: true here = review-0144-jh's finding)
    CHECK(P::HoldPending(true, true, t.HeldSeen(), t.Failed(), c.now - start));
    while (c.now - start < 900000) c.Step(t, held);
    CHECK_FALSE(t.HeldSeen());   // (900 ms)
    CHECK(P::HoldPending(true, true, t.HeldSeen(), t.Failed(), c.now - start));
    while (c.now - start < P::kHeldFloorUs) {
        c.Step(t, held);
        CHECK_FALSE(t.HeldSeen());
    }
    c.Step(t, held);   // (the first update at >= 1 s: 1 of 2)
    CHECK_FALSE(t.HeldSeen());
    c.Step(t, held);
    CHECK(t.HeldSeen());
    CHECK_FALSE(P::HoldPending(true, true, t.HeldSeen(), t.Failed(), c.now - start));
    CHECK(t.HeldSinceUs() == start);   // (the phase 0 line's 'held for' reads the same stamp)
}

TEST_CASE("title hold: the floor restarts at a break, a busy world waits past it, the cap, the drive's old latch") {
    // a key drops at 600 ms then holds again: the floor counts from the re-hold
    P::TitleHold t;
    t.MenuUp();
    t.LetGo(kGamePause);
    REQUIRE(t.Latch(true, true, K::kMenu, false, true, true));
    const P::Snapshot held = Held({{kGamePause, 1}}), let = Held({{kGamePause, 0}});
    Clock c;
    const std::uint64_t start = c.now;
    while (c.now - start < 600000) c.Step(t, held);
    c.Step(t, let);
    CHECK(t.HeldSinceUs() == 0);
    const std::uint64_t rehold = c.now;
    while (c.now - start < 1100000) c.Step(t, held);
    CHECK_FALSE(t.HeldSeen());   // (1.1 s from the first hold: the old floor would have passed)
    CHECK(t.HeldSinceUs() == rehold);
    while (c.now - rehold < P::kHeldFloorUs) {
        c.Step(t, held);
        CHECK_FALSE(t.HeldSeen());
    }
    c.Step(t, held);
    c.Step(t, held);
    CHECK(t.HeldSeen());
    // held from the start, but actors made in the last 1 s at 1.5 s: waits; quiet: 2 updates and it passes
    P::TitleHold b;
    b.MenuUp();
    b.LetGo(kGamePause);
    REQUIRE(b.Latch(true, true, K::kMenu, false, true, true));
    Clock cb;
    while (cb.now < 1500000) cb.Step(b, held, 2);
    CHECK_FALSE(b.HeldSeen());
    CHECK(P::HoldPending(true, true, b.HeldSeen(), b.Failed(), cb.now));
    cb.Step(b, held, 0);
    CHECK_FALSE(b.HeldSeen());
    cb.Step(b, held, 0);
    CHECK(b.HeldSeen());
    // never held: the 8 s cap passes (the module's phase 0 line says cap)
    CHECK(P::HoldPending(true, true, false, false, P::kHoldPendingMaxUs - 1));
    CHECK_FALSE(P::HoldPending(true, true, false, false, P::kHoldPendingMaxUs));
    P::AnswerState capped;
    capped.cap = true;
    CHECK(P::AnswerLine(capped).find("the 8 s cap passed") != std::string::npos);
    // the drive: nothing let go, the latch already 1 s old: passes at once (2 updates)
    P::TitleHold d;
    d.MenuUp();
    REQUIRE(d.Latch(true, true, K::kMenu, false, false, false));
    const P::Snapshot other = Held({{P::kMenuHolds[0], 1}});
    d.After(other, AI(false, true, 0, 0, false, 1));
    d.After(other, AI(false, true, 0, 0, false, 1200000));
    CHECK_FALSE(d.HeldSeen());
    d.After(other, AI(false, true, 0, 0, false, 1216700));
    CHECK(d.HeldSeen());
    // MenuUp (a new menu) starts the floor again
    d.MenuUp();
    CHECK(d.HeldSinceUs() == 0);
}

namespace {
std::string ReadRepo(const char* rel) {
    std::ifstream in(std::string(COOP_TEST_SOURCE_DIR) + "/../" + rel, std::ios::binary);
    REQUIRE(in.good());
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}
// The block that opens at the first '{' at or after `from`, to its matching '}'.
std::string BlockAt(const std::string& s, std::size_t from) {
    const std::size_t open = s.find('{', from);
    if (open == std::string::npos) return {};
    int depth = 0;
    for (std::size_t i = open; i < s.size(); ++i) {
        if (s[i] == '{') ++depth;
        if (s[i] == '}' && --depth == 0) return s.substr(open, i - open + 1);
    }
    return s.substr(open);
}
}  // namespace

TEST_CASE("title hold: the made count is the always-on scan's, never the debug walk's (source)") {
    const std::string src = ReadRepo("lichii/hook/coop_objects.cpp");
    int calls = 0;
    for (std::size_t at = src.find("NoteMade("); at != std::string::npos; at = src.find("NoteMade(", at + 1)) {
        if (at >= 5 && src.compare(at - 5, 5, "void ") == 0) continue;   // (its definition)
        ++calls;
    }
    CHECK(calls == 1);
    const std::size_t walk = src.find("void Walk(");
    REQUIRE(walk != std::string::npos);
    CHECK(BlockAt(src, walk).find("NoteMade") == std::string::npos);
    for (std::size_t at = src.find("if (debug_)"); at != std::string::npos; at = src.find("if (debug_)", at + 1)) {
        CHECK(BlockAt(src, at).find("NoteMade") == std::string::npos);
    }
    const std::size_t collect = src.find("bool Collect(Reader& r");
    REQUIRE(collect != std::string::npos);
    const std::string body = BlockAt(src, collect);
    CHECK(body.find("made_diff_.Scan(") != std::string::npos);
    CHECK(body.find("NoteMade()") != std::string::npos);
}

// fix-trial-pick-nav-0144 (rc item 8): the Trial party's pause takes the game's GamePause hold and lets it go.
TEST_CASE("party pause: GamePause taken while wanted (notify 1), let go after (notify 0), never a hold of the game's") {
    Memory m;
    m.Manager({0, 0, 0});
    const std::uint64_t count_at = kArray + P::kHoldSize * 1 + P::kHoldCount;
    m.Put32(kArray + P::kHoldSize * 1 + P::kHoldKey, P::kPartyHoldKey);
    constexpr std::uint64_t kVt = 0x87000000, kFn = 0x88000000;
    m.Put64(kManager + P::kNotify, kVt);
    m.Put64(kVt, kFn);
    std::vector<std::array<std::uint64_t, 4>> calls;
    P::TakeIo io;
    io.read = m.Reader();
    io.cas = [&](std::uint64_t at, std::uint32_t expected, std::uint32_t desired, std::uint32_t* seen) {
        std::uint32_t now = 0;
        if (!m.Reader()(at, &now, 4)) return false;
        *seen = now;
        if (now == expected) m.Put32(at, desired);
        return true;
    };
    io.notify = [&](std::uint64_t fn, std::uint64_t sub, std::uint32_t key, std::uint32_t value) {
        calls.push_back({fn, sub, key, value});
        return true;
    };
    const auto count = [&] {
        std::uint32_t c = 9;
        m.Reader()(count_at, &c, 4);
        return c;
    };
    const auto step = [&](bool want, bool taken) { return P::PartyHoldStep(io, P::Take(m.Reader(), kBase), want, taken); };
    // nothing wanted, nothing taken: nothing read or written
    CHECK(step(false, false).line.empty());
    CHECK(calls.empty());
    // a pick opens: taken
    auto r = step(true, false);
    CHECK(r.taken);
    CHECK(count() == 1);
    REQUIRE(calls.size() == 1);
    CHECK(calls[0] == std::array<std::uint64_t, 4>{kFn, kManager + P::kNotify, P::kPartyHoldKey, 1});
    // still wanted: nothing more
    r = step(true, true);
    CHECK(r.taken);
    CHECK(r.line.empty());
    CHECK(count() == 1);
    CHECK(calls.size() == 1);
    // let go by someone meanwhile (count 0): taken again
    m.Put32(count_at, 0);
    r = step(true, true);
    CHECK(r.taken);
    CHECK(count() == 1);
    CHECK(r.line.find("taken again") != std::string::npos);
    // every player picked: ours let go
    r = step(false, true);
    CHECK_FALSE(r.taken);
    CHECK(count() == 0);
    REQUIRE(calls.size() == 3);
    CHECK(calls[2] == std::array<std::uint64_t, 4>{kFn, kManager + P::kNotify, P::kPartyHoldKey, 0});
    // the game's own hold (a + menu): wanted takes nothing, and nothing of the game's is let go after
    m.Put32(count_at, 1);
    r = step(true, false);
    CHECK_FALSE(r.taken);
    CHECK(count() == 1);
    CHECK(step(false, r.taken).line.empty());
    CHECK(count() == 1);
    CHECK(calls.size() == 3);
    // ours over the game's (count 2): let go leaves the game's 1
    m.Put32(count_at, 0);
    REQUIRE(step(true, false).taken);
    m.Put32(count_at, 2);
    CHECK_FALSE(step(false, true).taken);
    CHECK(count() == 1);
}

// fix-join-inside-black-0152: what an open menu is owed when the setting goes off.
TEST_CASE("title hold: the open hold is owed once per release, never after a yes, and the menu's own after a second") {
    const P::Snapshot free = Held({{kGamePause, 0}}), held = Held({{kGamePause, 1}});
    P::TitleHold t;
    t.MenuUp();
    CHECK(t.OwedToMenu(free) == 0);             // (nothing let go: solo)
    t.LetGo(P::kMenuHolds[0]);
    CHECK(t.OwedToMenu(free) == 0);             // (the opening state's hold: over once the menu is open)
    t.LetGo(kGamePause);
    CHECK(t.OwedToMenu(held) == 0);
    CHECK(t.OwedToMenu(free) == kGamePause);
    t.PutBackToMenu(true, false);
    CHECK(t.OwedToMenu(free) == 0);             // (put back once: gone again, the game let it go itself)
    CHECK(t.TakenCount() == 1);
    t.MenuKeeps(held, 1000);
    t.MenuKeeps(held, 1000 + P::kHeldFloorUs - 1);
    CHECK(t.TakenCount() == 1);
    t.MenuKeeps(held, 1000 + P::kHeldFloorUs);
    CHECK(t.TakenCount() == 0);
    t.LetGo(kGamePause);                        // (the next session in the same menu)
    CHECK(t.OwedToMenu(free) == kGamePause);
    t.AnsweredYes();
    CHECK(t.OwedToMenu(free) == 0);
}
