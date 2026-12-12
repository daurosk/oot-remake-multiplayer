// SPDX-License-Identifier: GPL-3.0-or-later
// Row 299's PauseMgr reader (hookshot/src/coop_pause_world.h) against a made-up game memory: the GOT slot, the global,
// the manager, its holds.
#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "coop_pause_world.h"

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
        {K::kForms, 0xba597383u, P::Plan::kRelease},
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
        CHECK(gate.menu_up == (r.kind != K::kNone));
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
