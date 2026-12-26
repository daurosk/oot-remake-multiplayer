// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_map_page.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <fmt/format.h>

#include "common/logging.h"
#include "coop_host_sym.h"
#include "coop_hook.h"        // CurrentMapView: the places in the shake line
#include "coop_hud_layout.h"
#include "coop_map_shake.h"   // row 521 phase 1
#include "coop_native_ui.h"   // SceneLoading: no screen's layout called into while a scene loads
#include "coop_hookshot.h"    // GameBoolNow: the minimap probe
#include "coop_pause_files.h"
#include "coop_pause_tab.h"   // the path lookup, a pane's own size
#include "coop_pause_world.h"  // Take: the minimap probe's held holds
#include "coop_mapin_fallback.h"    // the minimap MapIn fallback's gate (fix-minimap-save-0140)
#include "coop_pause_world_mode.h"  // InForce: the minimap MapIn fallback (fix-owner8-minimap-6)
#include "coop_runtime.h"
#include "coop_screen_panes.h"

namespace CoopMapPage {
namespace {

namespace map = coop::overlay::map;

// patch 0018's export (host/oot_menu.c)
struct HosCoopMenuState {
    std::uint32_t size;
    std::int32_t map_page, menu_open, reserved;
    std::uint64_t hud_screen, panel_screen;
    std::int64_t hud_ran_ns_ago;  // (rows 63/76; an older exe answers with the struct up to here)
    std::uint32_t hud_refreshes, reserved2;
    std::uint32_t screen_count, reserved3;  // (row 141; an older exe answers with the struct up to here)
    std::uint64_t screens[24];
};
using MenuStateFn = int (*)(HosCoopMenuState*);

// One of patch 0018's exports, by name in the exe: dllexport on Windows; on Linux the exe's link exports it by name
// (patch 0001, as 0008's and 0015's) and dlsym finds it. Nothing in a Longshot without it.
// On Longshot v4 the bridge's HosCoopApi.host_sym answers first (coop_host_sym.h, design-longshot4-p4 R1).
void* FindExport(const char* name) { return CoopHostSym::Find(name); }

MenuStateFn FindMenuState() {
    static const MenuStateFn fn = [] {
        const auto f = reinterpret_cast<MenuStateFn>(FindExport("hos_coop_menu_state"));
        LOG_INFO(Core, "coop: map: {}", f ? "the game's menus are known (patch 0018): players on the Map page, the "
                                            "minimap's icons hidden behind menus"
                                          : "this Longshot has no menu state (patch 0018): nothing on the Map page, "
                                            "the minimap's icons stay over menus");
        return f;
    }();
    return fn;
}

// The panes found (0: not found), each with the screen whose layout it is in; and the screens looked in.
struct Found {
    std::atomic<std::uint64_t> pane{0}, from{0};
};
Found g_field, g_dungeon;
Found g_mini_dungeon, g_mini_field, g_mini_window, g_mini_field_window, g_mini_root;  // the HUD minimap's (HUD screen only)
std::atomic<std::uint64_t> g_searched_hud{0}, g_searched_panel{0};
// (each a new one of its screen: another screen or layout address, or a gap in Frame's updates, row 262 / review-01112-e:
// a screen freed and made again at the same address had kept the old one's panes, never searched again. Frame's thread)
CoopScreen::ScreenInstance g_hud_at, g_panel_at;

std::uint64_t NowMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

// A pane is used only while the screen it came from is one of the screens that run now (a new screen: its
// old panes may be freed).
std::uint64_t PaneNow(const Found& f, const Menu& menu) {
    const std::uint64_t from = f.from.load();
    return from != 0 && (from == menu.hud_screen || from == menu.panel_screen) ? f.pane.load() : 0;
}

void Forget(Found& f, std::uint64_t screen) {
    if (screen != 0 && f.from.load() == screen) {
        f.pane = 0;
        f.from = 0;
    }
}

std::uint64_t Read64(std::uint64_t a) {
    std::uint64_t v = 0;
    return CoopRuntime::Read(a, &v, sizeof v) ? v : 0;
}

bool CanCall(const HosCoopApi* api) {
    return api != nullptr && api->call != nullptr && api->size >= offsetof(HosCoopApi, scratch) + sizeof(api->scratch) &&
           api->scratch != nullptr;
}

std::uint64_t FindPane(void* ctx, const HosCoopApi* api, std::uint64_t layout, const char* name) {
    const std::size_t n = std::strlen(name) + 1;
    const std::uint64_t at = api->scratch(ctx, name, n);
    if (at == 0) {
        return 0;
    }
    HosCoopCall k{};
    k.function = CoopRuntime::MainBase() + kFindPane;
    k.x[0] = layout;
    k.x[1] = at;
    std::uint64_t pane = 0;
    return api->call(ctx, &k, &pane) ? pane : 0;
}

// The HUD minimap's panes in the HUD screen's layout.
void SearchMinimap(void* ctx, const HosCoopApi* api, std::uint64_t screen, std::uint64_t layout) {
    const struct {
        Found* f;
        const char* name;
    } want[] = {{&g_mini_dungeon, kMiniDungeonPane},
                {&g_mini_field, kMiniFieldPane},
                {&g_mini_window, kMiniWindowPane},
                {&g_mini_field_window, kMiniFieldWindowPane},
                {&g_mini_root, kMiniRootPane}};
    std::string found;
    for (const auto& w : want) {
        const std::uint64_t pane = FindPane(ctx, api, layout, w.name);
        if (pane != 0) w.f->pane = pane, w.f->from = screen;
        found += fmt::format(" {} {:#x}", w.name, pane);
    }
    LOG_INFO(Core, "coop: map: the HUD minimap's panes:{}", found);
}

// Looks for both panes in `screen`'s layout; keeps what it finds (a pane found before stays).
void Search(void* ctx, const HosCoopApi* api, std::uint64_t screen, const char* which) {
    const std::uint64_t layout = Read64(screen + kScreenLayout);
    if (layout == 0) {
        return;
    }
    if (std::strcmp(which, "HUD") == 0) {
        SearchMinimap(ctx, api, screen, layout);
    }
    const std::uint64_t field = FindPane(ctx, api, layout, kFieldPane);
    const std::uint64_t dungeon = FindPane(ctx, api, layout, kDungeonPane);
    if (field != 0) g_field.pane = field, g_field.from = screen;
    if (dungeon != 0) g_dungeon.pane = dungeon, g_dungeon.from = screen;
    float m[12] = {};
    const bool read = field != 0 && CoopRuntime::Read(field + kPaneMatrix, m, sizeof m);
    LOG_INFO(Core, "coop: map: the {} screen {:#x} (layout {:#x}): {} {:#x}, {} {:#x}{}", which, screen, layout,
             kFieldPane, field, kDungeonPane, dungeon,
             read ? fmt::format(" (matrix scale {:.3f},{:.3f} at {:.1f},{:.1f})", m[0], m[4], m[9], m[10])
                  : std::string());
}

// dungeon-maps-a (row 76, #146): LICHII_COOP_MAP_PROBE=1 logs the HUD screen's own map copy whenever it changes, read
// only: the mode (+0x1358: 0 field, 2 dungeon, ...), the floors shown (+0x1368: floor, count, lowest), the floors
// byte the minimap and the Map page draw (+0x1500, filled by the game's rebuild main+0xb28380: every floor when the
// dungeon's IsGetMap is set) and the cached IsGetMap, IsGetCompass, IsGetBossKey and 4th Bool (+0x1538..+0x153b).
// Research only: it says whether a map get (the game's own, another player's, the randomizer's) reached the copy.
void Probe(const Menu& menu) {
    static const bool on = CoopFiles::Env("LICHII_COOP_MAP_PROBE") == "1";
    if (!on || menu.hud_screen == 0) {
        return;
    }
    struct Copy {
        std::int32_t mode = 0, floor = 0, count = 0, lowest = 0;
        std::uint8_t floors = 0, cached[4]{};
        bool operator==(const Copy&) const = default;
    } now{};
    const std::uint64_t s = menu.hud_screen;
    std::int32_t f[3]{};
    if (!CoopRuntime::Read(s + 0x1358, &now.mode, sizeof now.mode) || !CoopRuntime::Read(s + kHudFloors, f, sizeof f) ||
        !CoopRuntime::Read(s + 0x1500, &now.floors, 1) || !CoopRuntime::Read(s + 0x1538, now.cached, 4)) {
        return;
    }
    now.floor = f[0], now.count = f[1], now.lowest = f[2];
    static Copy was{};
    static std::uint64_t was_screen = 0;
    if (now == was && s == was_screen) {
        return;
    }
    LOG_INFO(Core,
             "coop: map probe: the HUD screen {:#x}{}: mode {} floor {} of {} (lowest {}) floors 0x{:02x}, map {} "
             "compass {} boss key {} bool4 {} (menu {}, Map page {})",
             s, s != was_screen ? " (new)" : "", now.mode, now.floor, now.count, now.lowest, now.floors, now.cached[0],
             now.cached[1], now.cached[2], now.cached[3], menu.menu_open ? "open" : "closed",
             menu.map_page ? "shown" : "not shown");
    was = now, was_screen = s;
}

// Row 521 phase 1 (design-fix-521 section 4, coop_map_shake.h): every frame the HUD screen's map index, variant,
// name and floor (read only, no call); a value that comes back within 30 frames is a shake, said at most once per 10 s
// with our Link's and the other players' places. Floor flips with one name: the game's dungeon room (1d); name flips:
// the Location manager (1c). On by default (one line at most every 10 s, only while it shakes).
void Shake(const Menu& menu, std::uint64_t now_ms) {
    static CoopMapShake::Detector detector;
    static std::uint64_t was_screen = 0;
    const std::uint64_t s = menu.hud_screen;
    if (s != was_screen) detector.Reset(), was_screen = s;
    if (s == 0 || !menu.HudRuns()) return;  // (only a HUD screen that runs: never a freed one, GitHub #340)
    std::int32_t index = 0, variant = 0, floor = 0, length = 0;
    std::uint64_t name_at = 0;
    if (!CoopRuntime::Read(s + CoopMapShake::kHudMapIndex, &index, sizeof index) ||
        !CoopRuntime::Read(s + CoopMapShake::kHudVariant, &variant, sizeof variant) ||
        !CoopRuntime::Read(s + CoopMapShake::kHudFloor, &floor, sizeof floor) ||
        !CoopRuntime::Read(s + CoopMapShake::kHudName, &name_at, sizeof name_at) ||
        !CoopRuntime::Read(s + CoopMapShake::kHudName + 8, &length, sizeof length)) {
        return;
    }
    std::array<char, CoopMapShake::kNameMax + 1> name{};
    const std::size_t n = length > 0 ? (std::min)(static_cast<std::size_t>(length), CoopMapShake::kNameMax) : 0;
    if (name_at != 0 && n > 0 && !CoopRuntime::Read(name_at, name.data(), n)) return;
    const auto shake = detector.Push(CoopMapShake::MakeSample(std::string_view(name.data()), index, variant, floor), now_ms);
    if (!shake) return;
    std::string places;
    CoopHook::MapView view;
    if (CoopHook::CurrentMapView(view)) {
        places = fmt::format("; our Link ({:.1f},{:.1f},{:.1f})", view.self[0], view.self[1], view.self[2]);
        for (const auto& o : view.others) {
            places += fmt::format("; P{} body ({:.1f},{:.1f},{:.1f}){}", o.number, o.position[0], o.position[1],
                                  o.position[2], o.scene && *o.scene != view.scene ? " in " + *o.scene : std::string());
        }
    }
    const auto& a = shake->a;
    const auto& b = shake->b;
    LOG_INFO(Core, "coop: map: shake: the HUD map {}/{}/{}/floor {} <-> {}/{}/{}/floor {}, {} flips in {} frames{}",
             a.Name(), a.index, a.variant, a.floor, b.Name(), b.index, b.variant, b.floor, shake->flips,
             CoopMapShake::kWindow, places);
}

}  // namespace

std::optional<Menu> MenuState() {
    const auto fn = FindMenuState();
    if (fn == nullptr) {
        return std::nullopt;
    }
    HosCoopMenuState s{};
    s.size = sizeof s;
    if (!fn(&s)) {
        return std::nullopt;
    }
    Menu m{s.menu_open != 0, s.map_page != 0, s.hud_screen, s.panel_screen};
    if (s.size >= offsetof(HosCoopMenuState, screen_count)) m.hud_ran_ns_ago = s.hud_ran_ns_ago, m.hud_refreshes = s.hud_refreshes;
    if (s.size >= sizeof s) {  // (row 141: the running screens)
        m.screens_known = true;
        m.screen_count = (std::min<std::uint32_t>)(s.screen_count, static_cast<std::uint32_t>(m.screens.size()));
        std::copy(s.screens, s.screens + m.screen_count, m.screens.begin());
    }
    return m;
}

namespace {
// One of the screens that ran lately is of the class at `vtable_offset` and `shows` says yes to its state.
std::optional<bool> ScreenOpen(const Menu& menu, std::uint64_t vtable_offset, bool (*shows)(std::uint64_t, int)) {
    if (!menu.screens_known) {
        return std::nullopt;
    }
    const std::uint64_t main = CoopRuntime::MainBase();
    for (std::uint32_t i = 0; i < menu.screen_count && i < menu.screens.size(); ++i) {
        const std::uint64_t screen = menu.screens[i];
        const std::uint64_t vtable = screen != 0 ? Read64(screen) : 0;
        if (main == 0 || vtable < main || vtable - main != vtable_offset) {
            continue;
        }
        std::uint8_t state = 0;
        if (CoopRuntime::Read(screen + kScreenStateAt, &state, 1) && shows(vtable - main, state)) {
            return true;
        }
    }
    return false;
}
}  // namespace

std::optional<bool> QuickSwitchOpen(const Menu& menu) {
    return ScreenOpen(menu, kShortCutVtable, ShortCutShows);
}

std::optional<bool> GameOverOpen(const Menu& menu) {
    return ScreenOpen(menu, kGameOverVtable, GameOverShows);
}

namespace {
std::string HudCopy(std::uint64_t screen) {
    std::uint8_t floors = 0, held[4]{};
    if (screen == 0 || !CoopRuntime::Read(screen + 0x1500, &floors, 1) || !CoopRuntime::Read(screen + 0x1538, held, 4)) {
        return "not readable";
    }
    return fmt::format("floors 0x{:02x}, map {} compass {} boss key {}", floors, held[0], held[1], held[2]);
}
std::atomic<std::uint32_t> g_refresh_asked_at{0};  // hud_refreshes when the last one was asked
std::atomic<bool> g_refresh_pending{false};
}  // namespace

bool AskHudRefresh() {
    using Fn = int (*)();
    static const Fn fn = reinterpret_cast<Fn>(FindExport("hos_coop_hud_refresh"));
    static bool told = false;
    if (fn == nullptr) {
        if (!told) LOG_INFO(Core, "coop: map refresh: this Longshot's patch 0018 has no HUD refresh: not asked");
        told = true;
        return false;
    }
    const auto menu = MenuState();
    g_refresh_asked_at = menu ? menu->hud_refreshes : 0;
    g_refresh_pending = true;
    fn();
    LOG_INFO(Core, "coop: map refresh: asked (a dungeon item written by co-op); the HUD screen's copy {}",
             menu ? HudCopy(menu->hud_screen) : std::string("unknown"));
    return true;
}

namespace {
// Row 141: the player status screen (PlayerStatus_00) and its HUD panes; the screens already looked in.
std::atomic<std::uint64_t> g_status_screen{0};
Found g_status_dpad, g_status_hearts, g_status_magic, g_status_agony;
std::uint64_t g_status_layout = 0;   // its layout as it was found in
// The running screens looked in for the d-pad pane: each looked at again at each new one of it (another screen or layout,
// a gap in its running), for a second while its pane may still come (row 262 / review-01112-e: a screen was skipped
// whenever it had been looked in at the update before, so one made again at a gone one's address, or whose pane came a
// frame late, was never looked in again).
CoopScreen::ScreenPanes g_status_panes;
bool g_status_told = false;

void ForgetStatus() {
    for (Found* f : {&g_status_dpad, &g_status_hearts, &g_status_magic, &g_status_agony}) f->pane = 0, f->from = 0;
    g_status_screen = 0, g_status_layout = 0;
}

// Looks in each running screen not looked in before for the d-pad pane, only in a layout of the same kind as the HUD
// screen's (its object's vtable), so the game's lookup is never handed something that is not a layout.
void SearchStatus(void* ctx, const HosCoopApi* api, const Menu& menu) {
    const std::uint64_t had = g_status_screen.load();
    if (had != 0 && !menu.Runs(had)) {
        ForgetStatus();
        LOG_INFO(Core, "coop: hud: the player status screen {:#x} no longer runs: forgotten", had);
    } else if (had != 0 && Read64(had + kScreenLayout) != g_status_layout) {
        ForgetStatus();   // (another screen made at its address: its panes are not the ones found)
        LOG_INFO(Core, "coop: hud: the player status screen {:#x} has another layout now: forgotten", had);
    }
    // (the HUD's layout is read only while the HUD runs: issue 340)
    if (g_status_screen.load() != 0 || !menu.HudRuns() || menu.screen_count == 0) {
        return;
    }
    const std::uint64_t hud_layout = Read64(menu.hud_screen + kScreenLayout);
    const std::uint64_t layout_kind = hud_layout != 0 ? Read64(hud_layout) : 0;
    if (layout_kind == 0) {
        return;
    }
    const std::uint64_t now = NowMs();
    for (std::uint32_t i = 0; i < menu.screen_count && i < menu.screens.size(); ++i) {
        const std::uint64_t screen = menu.screens[i];
        if (screen == 0 || screen == menu.hud_screen || screen == menu.panel_screen) {
            continue;
        }
        const std::uint64_t layout = Read64(screen + kScreenLayout);
        if (layout == 0 || Read64(layout) != layout_kind) {
            continue;
        }
        std::uint64_t dpad = 0;
        if (!g_status_panes.Update(layout, screen, true, now, [&] {
                dpad = FindPane(ctx, api, layout, kStatusDpadPane);
                return dpad != 0;
            })) {
            continue;
        }
        if (dpad == 0) dpad = FindPane(ctx, api, layout, kStatusDpadPane);   // (taken before, not looked at now)
        if (dpad == 0) {
            continue;
        }
        const std::uint64_t hearts = FindPane(ctx, api, layout, kStatusHeartsPane);
        const std::uint64_t magic = FindPane(ctx, api, layout, kStatusMagicPane);
        const std::uint64_t agony = FindPane(ctx, api, layout, kStatusAgonyPane);
        g_status_dpad.pane = dpad, g_status_hearts.pane = hearts, g_status_magic.pane = magic, g_status_agony.pane = agony;
        for (Found* f : {&g_status_dpad, &g_status_hearts, &g_status_magic, &g_status_agony}) f->from = screen;
        g_status_screen = screen, g_status_layout = layout;
        LOG_INFO(Core, "coop: hud: the player status screen {:#x} (layout {:#x}): {} {:#x}, {} {:#x}, {} {:#x}, {} {:#x}",
                 screen, layout, kStatusDpadPane, dpad, kStatusHeartsPane, hearts, kStatusMagicPane, magic,
                 kStatusAgonyPane, agony);
        break;
    }
    if (g_status_screen.load() == 0 && !g_status_told) {
        g_status_told = true;
        LOG_INFO(Core, "coop: hud: no running screen has {} yet ({} screens): the player list starts at the fixed top "
                       "until one does", kStatusDpadPane, menu.screen_count);
    }
}
}  // namespace

namespace {
// GameHudBoxes: each screen known by a pane only it has (`marker`, checked in the game's layouts; the timer's is also in
// two like it, the co-op trial's timer among them, whose W_Base_01 is the same bar), and its pieces: a pane by its path
// ("Part/Pane": in the part's own layout), its own size, or `w` x `h` around (`x`, `y`) in it.
struct HudPiecePane {
    const char* path;
    float x = 0, y = 0, w = 0, h = 0;   // (w 0: the pane's own size)
};
struct HudScreenKind {
    const char* marker;
    std::vector<HudPiecePane> pieces;
};
const std::vector<HudScreenKind>& HudKinds() {
    static const std::vector<HudScreenKind> kinds = {
        {kStatusDpadPane,   // PlayerStatus_00
         {{"Pa_SelectItem_00"},
          {"N_SubItemBaseFishing_00", 0.0f, 0.0f, 332.0f, 180.0f},   // two buttons of 180, 152 apart
          {kStatusHeartsPane},
          {kStatusMagicPane},
          {kStatusAgonyPane},
          // the d-pad: its up and down slots, the ocarina left of them and the fairy right of them
          {kStatusDpadPane, (-1920.0f - 1566.0f) / 2, (37.0f + 567.0f) / 2, 1920.0f - 1566.0f, 567.0f - 37.0f}}},
        {"N_NumDisplaySecond_00", {{"Pa_Parts_00/P_NumBase_00"}, {"Pa_Parts_01/P_NumBase_00"}}},   // NumDisplay_00
        {"Pa_IconConst_05",   // HorseGauge_00
         {{"Pa_IconConst_00"}, {"Pa_IconConst_01"}, {"Pa_IconConst_02"}, {"Pa_IconConst_03"}, {"Pa_IconConst_04"},
          {"Pa_IconConst_05"}}},
        {"W_GoodBase_00", {{"W_Base_01"}}},   // MiniGameTimer_00
    };
    return kinds;
}
struct HudScreenFound {
    std::size_t kind = 0;
    std::uint64_t screen = 0, layout = 0;
    std::vector<std::uint64_t> panes;   // by HudScreenKind::pieces, 0: not found
};
std::mutex g_hud_found_mutex;
std::vector<HudScreenFound> g_hud_found;
std::vector<CoopScreen::ScreenPanes> g_hud_panes;   // by kind (Frame's thread)

void ForgetHud() {
    std::lock_guard lock(g_hud_found_mutex);
    g_hud_found.clear();
    g_hud_panes.clear();
}

// The pane at `path`: by its name, or for "Part/Pane" by the game's path lookup and the part's own pane table (as
// CoopPartyHud's PathPane).
std::uint64_t FindPanePath(void* ctx, const HosCoopApi* api, std::uint64_t layout, const char* path) {
    if (std::strchr(path, '/') == nullptr) return FindPane(ctx, api, layout, path);
    std::uint8_t b[0x50] = {};   // [0] the lookup's out word, [0x10] the path
    if (std::strlen(path) >= sizeof b - 0x10) return 0;
    std::memcpy(b + 0x10, path, std::strlen(path) + 1);
    const std::uint64_t base = api->scratch(ctx, b, sizeof b);
    if (base == 0) return 0;
    const auto call = [&](std::uint64_t f, std::uint64_t x0, std::uint64_t x1, std::uint64_t x2) {
        HosCoopCall k{};
        k.function = CoopRuntime::MainBase() + f;
        k.x[0] = x0, k.x[1] = x1, k.x[2] = x2;
        std::uint64_t r = 0;
        return api->call(ctx, &k, &r) ? r : 0;
    };
    const std::uint64_t name = call(CoopPauseTab::kPathFind, base + 0x10, layout, base);
    const std::uint64_t part = name != 0 ? Read64(base) : 0;
    const std::uint64_t table = part != 0 ? call(CoopPauseTab::kPaneTable, part + 0x40, 0, 0) : 0;
    return table != 0 ? call(CoopPauseTab::kPaneByName, table, name, 0) : 0;
}

// Finds the HUD kinds' screens among the running ones, as SearchStatus does (the same guards: only a layout of the HUD
// screen's kind is handed to the game's lookup, only while the HUD runs).
void SearchHud(void* ctx, const HosCoopApi* api, const Menu& menu) {
    {
        std::lock_guard lock(g_hud_found_mutex);
        std::erase_if(g_hud_found, [&](const HudScreenFound& f) {
            return !menu.Runs(f.screen) || Read64(f.screen + kScreenLayout) != f.layout;
        });
    }
    if (!menu.HudRuns()) return;
    const std::uint64_t hud_layout = Read64(menu.hud_screen + kScreenLayout);
    const std::uint64_t layout_kind = hud_layout != 0 ? Read64(hud_layout) : 0;
    if (layout_kind == 0) return;
    const auto& kinds = HudKinds();
    g_hud_panes.resize(kinds.size());
    const std::uint64_t now = NowMs();
    for (std::uint32_t i = 0; i < menu.screen_count && i < menu.screens.size(); ++i) {
        const std::uint64_t screen = menu.screens[i];
        if (screen == 0 || screen == menu.hud_screen || screen == menu.panel_screen) continue;
        const std::uint64_t layout = Read64(screen + kScreenLayout);
        if (layout == 0 || Read64(layout) != layout_kind) continue;
        for (std::size_t k = 0; k < kinds.size(); ++k) {
            if (!g_hud_panes[k].Update(layout, screen, true, now,
                                       [&] { return FindPane(ctx, api, layout, kinds[k].marker) != 0; })) {
                // (not that kind now: what was found for it in a screen made there before is not in this one)
                std::lock_guard lock(g_hud_found_mutex);
                std::erase_if(g_hud_found,
                              [&](const HudScreenFound& f) { return f.screen == screen && f.kind == k; });
                continue;
            }
            {
                std::lock_guard lock(g_hud_found_mutex);
                if (std::any_of(g_hud_found.begin(), g_hud_found.end(),
                                [&](const HudScreenFound& f) { return f.screen == screen; })) {
                    continue;
                }
            }
            HudScreenFound f{k, screen, layout, {}};
            std::string found;
            for (const auto& p : kinds[k].pieces) {
                f.panes.push_back(FindPanePath(ctx, api, layout, p.path));
                found += fmt::format(" {} {}", p.path, f.panes.back() != 0 ? "yes" : "NO");
            }
            LOG_INFO(Core, "coop: hud: the tags keep out of the game's pieces:{}", found);
            std::lock_guard lock(g_hud_found_mutex);
            g_hud_found.push_back(std::move(f));
        }
    }
}
}  // namespace

std::vector<CoopNativeTags::Box> GameHudBoxes() {
    std::vector<CoopNativeTags::Box> out;
    const auto menu = MenuState();
    if (!menu) return out;
    std::lock_guard lock(g_hud_found_mutex);
    for (const auto& f : g_hud_found) {
        if (!menu->Runs(f.screen) || Read64(f.screen + kScreenLayout) != f.layout) continue;
        const auto& pieces = HudKinds()[f.kind].pieces;
        for (std::size_t i = 0; i < pieces.size() && i < f.panes.size(); ++i) {
            const std::uint64_t pane = f.panes[i];
            float m[12] = {}, size[2] = {pieces[i].w, pieces[i].h}, alpha = 0.0f;
            std::uint32_t flags = 0;
            if (pane == 0 || !CoopRuntime::Read(pane + CoopNativeTags::addr::kPaneFlags, &flags, sizeof flags) ||
                (flags & 1u) == 0 || !CoopRuntime::Read(pane + kPaneAlpha, &alpha, sizeof alpha) || !(alpha > 0.01f) ||
                !CoopRuntime::Read(pane + kPaneMatrix, m, sizeof m) ||
                (size[0] == 0.0f && !CoopRuntime::Read(pane + CoopPauseTab::kPaneBoxWidth, size, sizeof size))) {
                continue;
            }
            if (const auto b = CoopNativeTags::PaneBox(m, pieces[i].x, pieces[i].y, size[0], size[1])) out.push_back(*b);
        }
    }
    return out;
}

std::optional<double> GameHudBottom() {
    static std::mutex mutex;
    static CoopHudLayout::Hold hold;
    const auto menu = MenuState();
    const std::uint64_t screen = g_status_screen.load();
    const bool runs = menu && screen != 0 && menu->Runs(screen);
    std::optional<double> now;
    if (runs) {
        std::vector<CoopHudLayout::HudPiece> pieces;
        const auto add = [&](const Found& f, auto&& piece) {
            const std::uint64_t pane = f.from.load() == screen ? f.pane.load() : 0;
            float m[12] = {};
            if (pane == 0 || !CoopRuntime::Read(pane + kPaneMatrix, m, sizeof m)) {
                return;
            }
            float alpha = 1.0f;
            if (!CoopRuntime::Read(pane + kPaneAlpha, &alpha, sizeof alpha) || !std::isfinite(alpha)) {
                alpha = 1.0f;  // (unreadable: counted as shown, the blocks rather lower than over it)
            }
            pieces.push_back(piece(m, alpha));
        };
        add(g_status_dpad, [](const float* m, float a) {
            CoopHudLayout::HudPiece p = CoopHudLayout::Centred(m, a, kDpadSlot, kDpadSlot);
            p.x0 += kDpadDownX, p.x1 += kDpadDownX, p.y0 += kDpadDownY, p.y1 += kDpadDownY;
            return p;
        });
        add(g_status_hearts, [](const float* m, float a) { return CoopHudLayout::Centred(m, a, kHeartsW, kHeartsH); });
        add(g_status_magic, [](const float* m, float a) { return CoopHudLayout::Centred(m, a, kMagicW, kMagicH); });
        add(g_status_agony, [](const float* m, float a) { return CoopHudLayout::Centred(m, a, kAgonySize, kAgonySize); });
        now = CoopHudLayout::HudBottom(pieces);
    }
    std::lock_guard lock(mutex);
    return hold.Update(now);
}

std::optional<float> HeartsBottom() {
    static std::mutex mutex;
    static std::optional<float> last;
    std::optional<float> now;
    const auto menu = MenuState();
    const std::uint64_t screen = g_status_screen.load();
    if (menu && screen != 0 && menu->Runs(screen)) {
        const std::uint64_t pane = g_status_hearts.from.load() == screen ? g_status_hearts.pane.load() : 0;
        float m[12] = {}, alpha = 0.0f;
        if (pane != 0 && CoopRuntime::Read(pane + kPaneMatrix, m, sizeof m) &&
            CoopRuntime::Read(pane + kPaneAlpha, &alpha, sizeof alpha) && alpha > 0.5f && std::isfinite(m[4]) &&
            m[4] > 0.0f && std::isfinite(m[10])) {
            now = m[10] - m[4] * kHeartsH / 2.0f;
        }
    }
    std::lock_guard lock(mutex);
    if (now) last = now;
    return last;
}

namespace {
// fix-owner8-minimap-6, fix-minimap-save-0140: on co-op with "World never pauses", a Continue load never shows the
// HUD minimap: N_InOut_00 stays at its own alpha 0 because the game never plays the minimap's MapIn (UIMapMenuScreen
// +0x2b0). The game plays it only with main+0x33dea80 from main+0x3287c20 once main+0x328a760 has armed it (not done
// on those loads) and while no event runs (coop_mapin_fallback.h; fix-minimap-dodongo-0140: that routine is not the
// HUD's and is no longer called, see MapInFallback). Fallback: once per load, when N_InOut_00's own
// alpha (+0x74) has stayed 0 for 3 s while the HUD runs with no menu, the minimap was found and no event runs, the
// pane's own alpha is set to 1 and, a second later, the parent chain is logged. Only while "World never pauses" is in force (a session): solo, co-op
// idle and the option off never come here. Once N_InOut_00 is above 0 in a load (the game played MapIn itself)
// nothing is done until the next load.
// The game's event session: an event runs while [[main + 0x4e94840] + 0x68] is set (coop_pause_tab_module.cpp
// EventNow). main+0x3287c20 plays the armed MapIn only while it is null; so does the fallback.
constexpr std::uint64_t kEventManagerPtr = 0x4e94840, kEventSessionOff = 0x68;
constexpr std::uint64_t kPaneOwnAlpha = 0x74;       // a pane's own alpha (float; the minimap probe's "own")
constexpr const char* kInOutPane = "N_InOut_00";
struct MapInFallbackState {
    CoopMapInFallback::Gate gate;   // this load: when the fallback's play is asked (once)
    std::uint64_t check_at = 0;     // ms: the fallback's look a second later (0: none due)
    std::uint64_t inout = 0, inout_from = 0;   // N_InOut_00 and the HUD screen it was found in
    std::uint64_t stale_since = 0;  // fix-minimap-load-0141: ms N_InOut_00 own > 0 but drawn 0 (no event/menu)
    bool repaired = false;          // the repair was asked this load (once)
    bool page_said = false;         // the Map page's alphas were logged this load (once)
};
MapInFallbackState g_mapin;   // (Frame's thread only)
// fix-minimap-load-0141 (NOT PROVEN 1 of the report, a log line): the HUD screen of the load before and whether the
// title was up since the last play (a title Continue) or only a scene load (an in-game save load, a warp, a death).
std::uint64_t g_mapin_prev_hud = 0;   // (Frame's thread only)
bool g_mapin_title_seen = false, g_mapin_via_title = false;
CoopMapInFallback::Handoff g_mapin_handoff;   // fix-crash-dodongo-0140: Frame asks, the HUD screen's update plays

// fix-owner8-minimap-8 (0.14.1, read-only): an old save kept the minimap hidden with N_InOut_00 forced to 1 while a
// new game showed it (owner 12-10), so another of N_MiniMap_00's parents holds it (fix-owner8-minimap-3: N_MiniMap_00 <
// N_InChallenge_00 (InChallenge +0x330) < N_MenuIn_00 (MenuIn +0x2b8) < N_EventEndIn_00 (EventEndIn +0x348) <
// N_InOut_00 (MapIn +0x2b0); FadeMiniMap +0x340). One line: each pane's own alpha, alpha with parents, hidden bit.
constexpr std::uint64_t kChainAlphaWithParents = 0x78, kChainFlags = 0xa8;
void LogMiniChain(void* ctx, const HosCoopApi* api, const Menu& menu) {
    static constexpr const char* kChain[] = {"N_InOut_00", "N_EventEndIn_00", "N_MenuIn_00", "N_InChallenge_00",
                                             "N_MiniMap_00"};
    const std::uint64_t layout = menu.hud_screen != 0 ? Read64(menu.hud_screen + kScreenLayout) : 0;
    if (layout == 0) return;
    std::string line;
    for (const char* name : kChain) {
        const std::uint64_t p = FindPane(ctx, api, layout, name);
        float own = -1.0f, with = -1.0f;
        std::uint8_t flags = 0;
        if (p != 0) {
            CoopRuntime::Read(p + kPaneOwnAlpha, &own, sizeof own);
            CoopRuntime::Read(p + kChainAlphaWithParents, &with, sizeof with);
            CoopRuntime::Read(p + kChainFlags, &flags, sizeof flags);
        }
        line += fmt::format(" {} {:.2f}/{:.2f}{}", name, own, with, p == 0 ? " (not found)" : (flags & 1) ? "" : " h");
    }
    LOG_INFO(Core, "coop: map: minimap MapIn fallback: chain (own/with parents, h hidden):{}", line);
}

std::uint64_t EventSession() {
    const std::uint64_t events = Read64(CoopRuntime::MainBase() + kEventManagerPtr);
    return events != 0 ? Read64(events + kEventSessionOff) : 0;
}

// fix-minimap-load-0141 (NOT PROVEN 2 of the report, a log line): the black pause Map page. Its panes are in the HUD
// screen's layout after N_InOut_00 (owner 0140-15 probe #2: N_InOut_00 own 1 drawn 0 after the raw write, and every
// pane after it, P_MapBase_00 and N_LocalMapContents_00 too, own 1 drawn 0). When the Map page opens, once a load,
// while in force: own/drawn alpha and the dirty word (pane+0, its bit 5 the alpha's) of those three.
void LogMapPage(void* ctx, const HosCoopApi* api, const Menu& menu) {
    auto& s = g_mapin;
    if (s.page_said || !menu.map_page || !CoopPauseWorldMode::InForce() || menu.hud_screen == 0 || !menu.HudRuns() ||
        Read64(menu.hud_screen) != CoopRuntime::MainBase() + kHudVtable) {
        return;
    }
    s.page_said = true;
    const std::uint64_t layout = Read64(menu.hud_screen + kScreenLayout);
    if (layout == 0) return;
    std::string line;
    for (const char* name : {kInOutPane, "P_MapBase_00", "N_LocalMapContents_00"}) {
        const std::uint64_t p = FindPane(ctx, api, layout, name);
        float own = -1.0f, drawn = -1.0f;
        std::uint32_t dirty = 0;
        if (p != 0) {
            CoopRuntime::Read(p + kPaneOwnAlpha, &own, sizeof own);
            CoopRuntime::Read(p + kChainAlphaWithParents, &drawn, sizeof drawn);
            CoopRuntime::Read(p, &dirty, sizeof dirty);
        }
        line += p == 0 ? fmt::format(" {} (not found)", name)
                       : fmt::format(" {} {:.2f}/{:.2f} dirty {:#x}", name, own, drawn, dirty);
    }
    LOG_INFO(Core, "coop: map: the Map page opened (HUD screen {:#x}, fallback gate {} this load): own/drawn:{}",
             menu.hud_screen, s.gate.Done() ? "looked" : "not yet", line);
}

void MapInFallback(void* ctx, const HosCoopApi* api, const Menu& menu, std::uint64_t now) {
    auto& s = g_mapin;
    if (s.check_at != 0 && now >= s.check_at) {   // (the look after the play; the same pane, same HUD screen)
        s.check_at = 0;
        float own = -1.0f, drawn = -1.0f;
        std::uint32_t dirty[2] = {};
        if (s.inout != 0 && s.inout_from == menu.hud_screen) {
            CoopRuntime::Read(s.inout + kPaneOwnAlpha, &own, sizeof own);
            CoopRuntime::Read(s.inout + kChainAlphaWithParents, &drawn, sizeof drawn);
            CoopRuntime::Read(s.inout, dirty, sizeof dirty);
        }
        LOG_INFO(Core, "coop: map: minimap fallback: a second later N_InOut_00 own {:.2f} drawn {:.2f} (dirty word "
                       "{:#x}, enable {:#x}; fix-minimap-load-0141)", own, drawn, dirty[0], dirty[1]);
        LogMiniChain(ctx, api, menu);
    }
    // fix-minimap-load-0141: own above 0 but never drawn (+0x78 at 0) for 3 s with no event, menu or Map page: a raw
    // write (an older dll swapped mid-session) left it so. Once a load: the game's setter 0 then 1 (the first marks it
    // dirty) on the HUD's update. Only while in force, on the same HUD screen of the HUD's class. It never shows a
    // minimap the game has not shown: own above 0 is the game's (or that old write's) own choice.
    if (!s.repaired && CoopPauseWorldMode::InForce() && s.inout != 0 && s.inout_from == menu.hud_screen &&
        !menu.menu_open && !menu.map_page && menu.HudRuns() &&
        Read64(menu.hud_screen) == CoopRuntime::MainBase() + kHudVtable) {
        float own = -1.0f, drawn = -1.0f;
        const bool stale = CoopRuntime::Read(s.inout + kPaneOwnAlpha, &own, sizeof own) &&
                           CoopRuntime::Read(s.inout + kChainAlphaWithParents, &drawn, sizeof drawn) &&
                           std::isfinite(own) && std::isfinite(drawn) && own > 0.0f && drawn <= 0.0f &&
                           EventSession() == 0;
        if (!stale) {
            s.stale_since = 0;
        } else if (s.stale_since == 0) {
            s.stale_since = now;
        } else if (now - s.stale_since >= CoopMapInFallback::kWaitMs) {
            s.repaired = true;
            g_mapin_handoff.Ask(menu.hud_screen, now, s.inout);
            LOG_INFO(Core, "coop: map: minimap fallback: N_InOut_00 {:#x} own {:.2f} but drawn 0 for {} ms: the game's "
                           "setter main+0x2d8ac0 asked 0 then 1 on the HUD's update (fix-minimap-load-0141 repair)",
                     s.inout, own, now - s.stale_since);
        }
    }
    LogMapPage(ctx, api, menu);
    if (s.gate.Done() || !CoopPauseWorldMode::InForce()) return;
    CoopMapInFallback::Input in;
    in.in_force = true;
    in.now = now;
    in.hud_up = !menu.menu_open && !menu.map_page && menu.HudRuns() && PaneNow(g_mini_root, menu) != 0;
    // review CHANGE 1: the game runs main+0x33dea80 only on a UIMapMenuScreen (main+0x3287c20 casts first); patch 0018
    // knows the HUD by its address alone, so another class made there (#340) is never looked in nor called.
    in.hud_class = in.hud_up && Read64(menu.hud_screen) == CoopRuntime::MainBase() + kHudVtable;
    if (in.hud_up && in.hud_class && s.inout_from != menu.hud_screen) {
        const std::uint64_t layout = Read64(menu.hud_screen + kScreenLayout);
        s.inout = layout != 0 ? FindPane(ctx, api, layout, kInOutPane) : 0;
        s.inout_from = menu.hud_screen;
        s.gate.Restart();
    }
    float own = -1.0f;
    in.readable = in.hud_up && s.inout != 0 && CoopRuntime::Read(s.inout + kPaneOwnAlpha, &own, sizeof own) &&
                  std::isfinite(own);
    in.own = own;
    const std::uint64_t session = in.readable && own <= 0.0f ? EventSession() : 0;
    in.event_runs = session != 0;
    const std::uint64_t zero_since = s.gate.ZeroSince();
    if (s.gate.Step(in) != CoopMapInFallback::Act::play) return;
    // fix-minimap-dodongo-0140: no game routine is called here any more. main+0x33dea80 is not the HUD's: its object
    // keeps floats at +0x2e0/+0x2e4, while the HUD screen keeps an anim pointer at +0x2e0. Run on the HUD it wrote MapIn's
    // frame count (6.0f, 0x40c00000) over that pointer's high half; the HUD's dungeon map set-up (mode 2: main+0x33e222c
    // -> main+0xb28380 -> main+0xf70d60) then used it and both owner games crashed in Dodongo's Cavern (owner 0140-14,
    // guest x0 0x40c000008cfd4630, x20 the HUD screen).
    // fix-minimap-load-0141: nothing is forced any more. The fallback never showed the minimap (its raw +0x74 write was
    // never drawn) and it swallowed the game's own later MapIn: after a Dodongo's Cavern reload, the game shows no
    // minimap until its entrance cutscene (owner 12-10: "no minimap for the dodongo cavern save until you walk forward
    // and get the cutscene"), the fallback wrote 1 before it, and the cutscene's MapIn then found "no change" and never
    // marked the pane dirty (no minimap, black pause Map page). A load where the game has no minimap yet looks the same
    // as one it never shows, so the game is left to show it: N_InOut_00 is not touched here, only logged.
    s.check_at = now + CoopMapInFallback::kLookMs;
    LOG_INFO(Core, "coop: map: minimap fallback: N_InOut_00 {:#x} at own alpha 0 for {} ms after the load (HUD screen "
                   "{:#x}), no event running for 1 s: left as the game has it (no minimap before an entrance "
                   "cutscene; nothing forced, fix-minimap-load-0141)",
             s.inout, now - zero_since, menu.hud_screen);
    // (NOT PROVEN 1: why the game played no MapIn: is the HUD screen made again on this load, and the load kind)
    LOG_INFO(Core, "coop: map: minimap fallback: load kind {}, HUD screen {:#x}, the last load's {:#x}: made again {}",
             g_mapin_via_title ? "title (Continue / file select)" : "in play (save load, warp, death, scene change)",
             menu.hud_screen, g_mapin_prev_hud,
             g_mapin_prev_hud == 0 ? "unknown (first load)" : g_mapin_prev_hud != menu.hud_screen ? "yes" : "no");
}
}  // namespace

// fix-crash-dodongo-0140: every game screen's update, on that screen's own thread (patch 0030's screen hook).
// fix-minimap-load-0141: the repair of a never-drawn N_InOut_00 runs here, in the HUD's update, through the game's own
// setter main+0x2d8ac0 (coop_mapin_fallback.h kOwnAlphaSetter): it marks the pane dirty so the layout draws it. Never
// main+0x33dea80 (fix-minimap-dodongo-0140: another class's routine, it broke the HUD's anim pointer).
void HudUpdate(void* ctx, const HosCoopApi* api, std::uint64_t screen) {
    if (!g_mapin_handoff.Pending()) return;
    if (!g_mapin_handoff.Take(screen, NowMs())) return;
    const std::uint64_t pane = g_mapin_handoff.Pane();
    if (ctx == nullptr || !CanCall(api) || pane == 0 || Read64(screen) != CoopRuntime::MainBase() + kHudVtable) {
        LOG_INFO(Core, "coop: map: minimap fallback: the ask of screen {:#x} dropped (not the HUD's class or no call)",
                 screen);
        return;
    }
    float own = -1.0f, drawn = -1.0f;
    std::uint32_t before = 0, after = 0;
    if (!CoopRuntime::Read(pane + kPaneOwnAlpha, &own, sizeof own) ||
        !CoopRuntime::Read(pane + kChainAlphaWithParents, &drawn, sizeof drawn) ||
        !CoopRuntime::Read(pane, &before, sizeof before)) {
        return;
    }
    const auto plan = CoopMapInFallback::PlanFor(own, drawn);
    for (int i = 0; i < plan.n; ++i) {
        HosCoopCall k{};
        k.function = CoopRuntime::MainBase() + CoopMapInFallback::kOwnAlphaSetter;
        k.x[0] = pane;
        k.s0 = plan.alpha[i];
        std::uint64_t r = 0;
        api->call(ctx, &k, &r);
    }
    CoopRuntime::Read(pane, &after, sizeof after);
    LOG_INFO(Core, "coop: map: minimap fallback: repair on the HUD's update: N_InOut_00 {:#x} own {:.2f} drawn {:.2f}: "
                   "{} setter call(s), dirty word {:#x} -> {:#x}", pane, own, drawn, plan.n, before, after);
}

void Frame(void* ctx, const HosCoopApi* api) {
    if (ctx == nullptr || !CanCall(api)) {
        return;
    }
    // party-hud-crash-c126: while no play scene runs (CoopNativeUi::PlayUiDown: the game's Sequence_IsLoadingBanc, or
    // the title's menu up, both set at the frame site before this) no FindPane into any screen (Search, SearchStatus,
    // the anew walk), and every pane found before is forgotten, so nothing reads one; after it each screen is a new one
    // (trackers reset). Nothing of the maps shows at the title or during a load.
    // party-hud-crash-c126-6: the title reached from play (the pause menu's Title Screen) has no scene load, and patch
    // 0018 keeps handing out the HUD and panel screens it last saw (forgotten only when their tracker slot is reused):
    // freed there, their layout word changed, the anew walk took that for a new screen and SearchMinimap called the
    // game's FindPane into a freed layout (both games crashed at the title). So the title counts too, and a screen is
    // looked in only while it runs (patch 0018's running screens / HUD ran time): a freed screen never runs.
    static bool load_said = false;   // (Frame's thread: said once per load or title)
    if (CoopNativeUi::PlayUiDown()) {
        for (Found* f : {&g_field, &g_dungeon, &g_mini_dungeon, &g_mini_field, &g_mini_window, &g_mini_field_window,
                         &g_mini_root}) {
            f->pane = 0, f->from = 0;
        }
        g_searched_hud = 0, g_searched_panel = 0;
        g_hud_at = {}, g_panel_at = {};
        ForgetStatus();
        g_status_panes = CoopScreen::ScreenPanes{};
        ForgetHud();
        if (g_mapin.inout_from != 0) g_mapin_prev_hud = g_mapin.inout_from;   // fix-minimap-load-0141 (a log)
        if (!CoopNativeUi::SceneLoading()) g_mapin_title_seen = true;
        g_mapin = MapInFallbackState{};   // fix-owner8-minimap-6: looked at again after the load
        g_mapin_handoff.Drop();           // fix-crash-dodongo-0140: an ask of the screen before the load is dropped
        if (!load_said) {
            LOG_INFO(Core, "coop: map: {}: the panes found are forgotten, looked for again after it",
                     CoopNativeUi::SceneLoading() ? "a scene loads" : "the title is up");
        }
        load_said = true;
        return;
    }
    if (load_said) g_mapin_via_title = g_mapin_title_seen, g_mapin_title_seen = false;   // fix-minimap-load-0141
    load_said = false;
    auto menu = MenuState();
    if (!menu) {
        return;
    }
    KeepListed(*menu, CoopRuntime::MainBase(), Read64);   // (a screen just freed is not looked in: issue 340)
    Probe(*menu);
    Shake(*menu, NowMs());  // row 521 phase 1
    SearchStatus(ctx, api, *menu);  // (row 141: the game's own HUD, for the player list's top)
    SearchHud(ctx, api, *menu);     // (the same HUD's pieces, for the name tags)
    if (g_refresh_pending && menu->hud_refreshes != g_refresh_asked_at) {  // rows 63/76: the asked refresh has run
        g_refresh_pending = false;
        LOG_INFO(Core, "coop: map refresh: run at the HUD screen's update; its copy now {}", HudCopy(menu->hud_screen));
    }
    const std::uint64_t now = NowMs();
    // (only a screen that runs now and still is that class is called into: the HUD screen ran in the last 100 ms, the
    // panel's is one of the running screens; a gap while it does not run makes its next run a new one, looked in again.
    // GitHub #340: patch 0018 knows a screen by its address alone, so another screen made at a freed HUD's address ran
    // as 'the HUD' and FindPane was handed what is not a map layout)
    const std::uint64_t main = CoopRuntime::MainBase();
    if (HudSearchDue(g_hud_at, *menu, main, now, Read64)) {
        const std::uint64_t old = g_searched_hud.exchange(menu->hud_screen);
        Forget(g_field, old), Forget(g_dungeon, old);
        for (Found* f : {&g_mini_dungeon, &g_mini_field, &g_mini_window, &g_mini_field_window, &g_mini_root}) Forget(*f, old);
        Search(ctx, api, menu->hud_screen, "HUD");
    }
    if (PanelSearchDue(g_panel_at, *menu, main, now, Read64)) {
        const std::uint64_t old = g_searched_panel.exchange(menu->panel_screen);
        Forget(g_field, old), Forget(g_dungeon, old);
        Search(ctx, api, menu->panel_screen, "panel's");
    }
    MapInFallback(ctx, api, *menu, now);   // fix-owner8-minimap-6
}

std::optional<Picture> Shown(bool dungeon) {
    const auto menu = MenuState();
    static PageWatch watch;
    std::uint64_t pad = 0;
    const bool y = CoopRuntime::PadButtons(pad) && (pad & kPadY) != 0;
    const bool ours = watch.Update(menu && menu->map_page, y);
    if (!menu || !menu->map_page || !ours) {
        return std::nullopt;
    }
    const std::uint64_t pane = PaneNow(dungeon ? g_dungeon : g_field, *menu);
    float m[12] = {};
    if (pane == 0 || !CoopRuntime::Read(pane + kPaneMatrix, m, sizeof m)) {
        return std::nullopt;
    }
    const auto box = dungeon ? PaneBox(m, kDungeonW, kDungeonH) : PaneBox(m, kFieldW, kFieldH);
    if (!box) {
        return std::nullopt;
    }
    Picture p;
    p.box = *box;
    p.dungeon = dungeon;
    std::int32_t f[3] = {};
    if (dungeon && menu->hud_screen != 0 && CoopRuntime::Read(menu->hud_screen + kHudFloors, f, sizeof f) && f[1] >= 1 &&
        f[1] <= 12) {
        p.floor = f[0], p.floors = f[1], p.lowest = f[2];
    }
    return p;
}

namespace {

// A pane as the game placed it, or none (not found in the HUD screen that runs, or not readable).
std::optional<map::Pane> ReadPane(const Found& f, const Menu& menu, float w, float h) {
    const std::uint64_t pane = PaneNow(f, menu);
    map::Pane p;
    if (pane == 0 || !CoopRuntime::Read(pane + kPaneMatrix, p.m.data(), sizeof(float) * p.m.size())) {
        return std::nullopt;
    }
    p.w = w, p.h = h;
    if (!CoopRuntime::Read(pane + kPaneAlpha, &p.alpha, sizeof p.alpha) || !std::isfinite(p.alpha)) {
        p.alpha = 0.0f;  // (unreadable: drawn as hidden)
    }
    return p;
}

// What the minimap panes hold besides their matrices, to learn the game's own shown flag from a run: the
// first 0x28 bytes and the 0x58 after the matrix of the minimap's root, its picture and its frame, logged when
// the minimap comes or goes (by its matrices) or those bytes change; at most kDiagLines lines a run.
constexpr int kDiagLines = 24;
void Diagnose(const Menu& menu, bool dungeon, bool placed) {
    static std::atomic<int> lines{0};
    static std::string last;
    static std::atomic<bool> busy{false};
    if (lines.load() >= kDiagLines || busy.exchange(true)) {
        return;
    }
    std::string now;
    for (const Found* f : {&g_mini_root, dungeon ? &g_mini_dungeon : &g_mini_field, dungeon ? &g_mini_window : &g_mini_field_window}) {
        const std::uint64_t pane = PaneNow(*f, menu);
        std::uint8_t b[0xb0] = {};
        if (pane == 0 || !CoopRuntime::Read(pane, b, sizeof b)) {
            now += " -";
            continue;
        }
        now += " ";
        for (std::size_t i = 0; i < sizeof b; ++i) {
            if (i >= kPaneMatrix && i < kPaneMatrix + 48) continue;  // (the matrix: logged below as numbers)
            now += fmt::format("{:02x}", b[i]);
            if (i == kPaneMatrix - 1) now += "|";
        }
    }
    now = (placed ? "placed" : "not placed") + now;
    if (now == last) {
        busy = false;
        return;
    }
    last = now;
    for (const Found* f : {dungeon ? &g_mini_dungeon : &g_mini_field, dungeon ? &g_mini_window : &g_mini_field_window}) {
        float m[12] = {};
        const std::uint64_t pane = PaneNow(*f, menu);
        if (pane != 0 && CoopRuntime::Read(pane + kPaneMatrix, m, sizeof m)) {
            now += fmt::format(" m[{:.3f} {:.3f} {:.3f} | {:.3f} {:.3f} {:.3f} | {:.3f} {:.3f} {:.3f} | {:.1f} {:.1f} {:.1f}]",
                               m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11]);
        }
    }
    {
        LOG_INFO(Core, "coop: map: minimap panes ({}, root/picture/frame bytes 0-27|58-af): {}",
                 dungeon ? "dungeon" : "area", now);
        ++lines;
    }
    busy = false;
}


// Owner8 minimap probe (fix-owner8-minimap-2): the minimap stays "not placed" on v4 (its root's own alpha 1, its alpha
// with its parents' 0 all session). Every pane of the root's layout as the game left it, named: own alpha (+0x74),
// alpha with parents (+0x78), shown bit (+0xa8 bit 0) and translation (+0x4c/+0x50); the layout's panes and names as
// Longshot v4.1.0's widescreen mod reads them (game/mods/widescreen/src/layout.rs: pane +0x18 its layout, layout +0x100
// the panes (0xb0 each), +0x13c their count, +0xf8 the resource, resource +0x20 the names). Which pane holds alpha 0
// (own 0: the one the game fades) or whether no pane has its alpha with parents' set (the layout not calculated) tells
// the cause. Logged at the first "not placed" and once more 2000 calls later (does anything change); a read only.
constexpr std::uint64_t kProbeLayoutOfPane = 0x18, kProbeLayoutPanes = 0x100, kProbeLayoutCount = 0x13c,
                        kProbeLayoutRes = 0xf8, kProbeResNames = 0x20, kProbePaneSize = 0xb0, kProbeMapIsMini = 0x2350;
// MapIconDeactivateByAreaActor (Longshot game-core layout/travel.rs MAP_ICON_DEACTIVATE): the live map-hiding Bool.
constexpr std::uint32_t kProbeMapIconHidden = 0x9a4dd779;
void ProbeTree(const Menu& menu, std::uint64_t root) {
    static std::atomic<int> calls{0};
    const int n = calls.fetch_add(1);
    if (n != 0 && n != 2000) return;
    const std::uint64_t layout = Read64(root + kProbeLayoutOfPane);
    const std::uint64_t panes = layout != 0 ? Read64(layout + kProbeLayoutPanes) : 0;
    std::uint32_t count = 0;
    if (layout != 0) CoopRuntime::Read(layout + kProbeLayoutCount, &count, sizeof count);
    count &= 0xffffu;
    const std::uint64_t res = layout != 0 ? Read64(layout + kProbeLayoutRes) : 0;
    const std::uint64_t names = res != 0 ? Read64(res + kProbeResNames) : 0;
    std::uint8_t mini = 0xff;
    if (menu.hud_screen != 0) CoopRuntime::Read(menu.hud_screen + kProbeMapIsMini, &mini, sizeof mini);
    LOG_INFO(Core, "coop: map: minimap probe #{}: root {:#x} layout {:#x} panes {:#x} count {} names {:#x}, hud screen "
                   "{:#x} +0x2350 (IsMiniMap) {}",
             n == 0 ? 1 : 2, root, layout, panes, count, names, menu.hud_screen, mini);
    {   // fix-owner8-minimap-3 (design-owner8-minimap plan step 1): the live map-hiding Bool and the holds held now
        const auto holds = CoopPauseWorld::Take(
            [](std::uint64_t a, void* out, std::size_t size) { return CoopRuntime::Read(a, out, size); },
            CoopRuntime::MainBase());
        std::string held;
        for (const auto& h : holds.held) held += fmt::format(" {:#x}x{}", h.key, h.count);
        LOG_INFO(Core, "coop: map: minimap probe #{}: MapIconDeactivateByAreaActor (live) {}, holds held:{}",
                 n == 0 ? 1 : 2, CoopHookshot::GameBoolNow(kProbeMapIconHidden),
                 !holds.ok ? " (not read: " + holds.why + ")" : held.empty() ? std::string(" none") : held);
    }
    if (panes == 0 || count == 0 || count > 2000) return;
    std::string line;
    int in_line = 0, lit = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint64_t p = panes + kProbePaneSize * i;
        float own = -1.0f, all = -1.0f, xy[2] = {};
        std::uint32_t flags = 0;
        CoopRuntime::Read(p + 0x74, &own, sizeof own);
        CoopRuntime::Read(p + 0x78, &all, sizeof all);
        CoopRuntime::Read(p + 0x4c, xy, sizeof xy);
        CoopRuntime::Read(p + 0xa8, &flags, sizeof flags);
        char name[33] = {};
        const std::uint64_t s = names != 0 ? Read64(names + 8 * i) : 0;
        if (s != 0) CoopRuntime::Read(s, name, 32);
        lit += all > 0.0f ? 1 : 0;
        line += fmt::format(" {}{}={:.2f}/{:.2f}{}@{:.0f},{:.0f}", p == root ? "*" : "", name[0] != 0 ? name : "?", own, all,
                            (flags & 1u) != 0 ? "" : "h", xy[0], xy[1]);
        if (++in_line == 16 || i + 1 == count) {
            LOG_INFO(Core, "coop: map: minimap probe #{} panes{}", n == 0 ? 1 : 2, line);
            line.clear(), in_line = 0;
        }
    }
    LOG_INFO(Core, "coop: map: minimap probe #{}: {} of {} panes with alpha with parents above 0 (own/with parents, h hidden)",
             n == 0 ? 1 : 2, lit, count);
}
}  // namespace

std::optional<map::MinimapPanes> Minimap(bool dungeon, bool diagnose) {
    const auto menu = MenuState();
    if (!menu || menu->hud_screen == 0) {
        return std::nullopt;
    }
    const auto picture = dungeon ? ReadPane(g_mini_dungeon, *menu, kMiniDungeonSize, kMiniDungeonSize)
                                 : ReadPane(g_mini_field, *menu, kMiniFieldSize, kMiniFieldSize);
    const auto window = dungeon ? ReadPane(g_mini_window, *menu, kMiniWindowSize, kMiniWindowSize)
                                : ReadPane(g_mini_field_window, *menu, kMiniFieldWindowSize, kMiniFieldWindowSize);
    float alpha = 0.0f;
    const std::uint64_t root = PaneNow(g_mini_root, *menu);
    if (root == 0 || !CoopRuntime::Read(root + kPaneAlpha, &alpha, sizeof alpha) || !std::isfinite(alpha)) {
        alpha = 0.0f;
    }
    const bool placed = picture && window && map::pane_usable(*picture) && map::pane_usable(*window) && alpha > 0.0f &&
                        picture->alpha > 0.0f && window->alpha > 0.0f;  // (the frame alone over no picture: none)
    if (diagnose) Diagnose(*menu, dungeon, placed);
    if (!placed) {
        if (diagnose && root != 0) ProbeTree(*menu, root);
        return std::nullopt;
    }
    map::MinimapPanes mm;
    mm.picture = *picture;
    mm.window = *window;
    mm.alpha = (std::min)(alpha, 1.0f);
    return mm;
}

}  // namespace CoopMapPage
