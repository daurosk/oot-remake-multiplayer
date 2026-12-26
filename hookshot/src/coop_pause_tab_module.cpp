// SPDX-License-Identifier: GPL-3.0-or-later
// coop_pause_tab.h, the module's part: patch 0030's call for every menu
// screen's update, the game's fields read, the game's own calls made on that
// screen's thread (its panes shown or hidden, its tabs lit, texts from the
// pack's labels), the pad filtered, the log. Only in hookshot_coop.dll (the
// tests drive Page and Probe themselves).
#include "coop_i18n.h"
#include "coop_pause_tab.h"
#include "coop_fresh.h"
#include "coop_chat_history.h"
#include "coop_list_pages.h"
#include "coop_text_fit.h"
#include "coop_players_open.h"
#include "coop_title.h"
#include "coop_game_clock.h"
#include "coop_nav_lock.h"
#include "coop_show_step.h"
#include "coop_longshot_menu.h"
#include "coop_host_sym.h"
#include "coop_scene_flow.h"
#include "coop_pause_world.h"

#include <algorithm>
#include <array>
#include <map>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <vector>
#include <utility>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>

#include "common/logging.h"
#include "coop_hook.h"
#include "coop_hookshot.h"
#include "coop_objects.h"   // fix-title-stuck-session-world-0144: MadeLately (the answered-no-title line)
#include "coop_menu_tint.h"
#include "coop_puppet.h"
#include "coop/protocol/join_password.hpp"
#include "coop/protocol/messages/session.hpp"
#include "coop_lan.h"
#include "coop_map_page.h"
#include "coop_native_ui.h"   // ScreenLive: the strip calls into the pages' screen only while it is live
#include "coop_lan_net.h"
#include "coop_mod_screens.h"
#include "coop_pause.h"
#include "coop_pause_world.h"
#include "coop_room_list.h"
#include "coop_runtime.h"
#include "coop_lobby_game.h"
#include "coop_look.h"
#include "coop_char_colours.h"
#include "coop_mods_runtime.h"
#include "coop_mods_tab.h"
#include "coop_lobby_tab.h"
#include "coop_rando.h"
#include "coop_snail_custom.h"
#include "hos_coop_menu.h"
#include "coop_longshot_settings.h"
#include "coop_lobby.h"
#include "coop_save.h"
#include "coop_window_brand.h"
#include "coop_title_menu.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace CoopPauseTab {

namespace {

const HosCoopApi* g_api = nullptr;
std::mutex g_mutex;   // everything below: screen updates on several of the game's threads, the pad on its own
Probe g_probe;
Page g_page;
std::atomic<int> g_mouse{-2};       // Page::MousePage, for the mouse (it asks often, from any thread)
// The Players view's page, and the player whose view shows (their number; the views kPlayer, kPlayerHost).
std::atomic<int> g_players_page{0}, g_player{0};
// The Players / Chat view's chat list (row 282, design-menu-ux 3.3): the place read (CoopChatHistory::Place: rows back
// from the newest, and the rows there were then), the rows it shows (7, 6 on a pack with 7 list panes: LookMinusPage),
// and its "New" row's mark while it is shown.
std::atomic<int> g_chat_back{0}, g_chat_total{0};
std::atomic<int> g_chat_rows{7};
std::mutex g_chat_new_mutex;
CoopChatHistory::NewMark g_chat_new;   // g_chat_new_mutex
std::atomic<int> g_lan_page{0};   // the games on this network: the view's page
// The game picked on that list, for its own view (the old game's view; G3b: gone): where it is, and its row's words. g_mutex.
struct LanPick {
    std::string address, row;
    std::uint16_t port = 0;
};
LanPick g_lan_pick;
std::atomic<int> g_detail_page{0};   // row 223: the details list's page (0 session, 1 key items)
// Settings and look (the old Settings and look view; G3b: gone): co-op's menu's page shown on the list (kMenuTabNames' row), whether the list has the
// pad, the list's first row (MenuLines keeps the selected one in view), and each list line's menu row and whether it
// can be picked. Any thread.
std::atomic<int> g_menu_tab{0};
std::atomic<bool> g_menu_list{false};
std::atomic<int> g_menu_top{0};
// The page co-op's menu shows for this view (CoopPause::OpenNative; -1 none): FollowMenu's, on the pad's thread.
std::atomic<int> g_menu_open{-1};
// design-menu-ux G3a: the - menu's Multiplayer tab draws co-op's menu's tree (kTabTree, TreeRows; the menu's row under
// each button is taken from the menu at the press, TreeFollow: native-tabs P5, A7), whether the list's page was opened from a button (TreeFollow,
// the pad's thread only), when the pad last read with the tree shown (ShowLobby), and the Lobby tab asked for by the
// menu's Players row (1 the tab's Players page, 2 its Let in page; the pad's next read; F6 too).
bool g_tree_entered = false;
std::atomic<int> g_tree_go{-1};   // (F1's page for the tree, ShowRunPage; TreeFollow opens it)
std::atomic<std::uint64_t> g_tree_ms{0};   // (TreeSeenStamp at the pad's last read: 0 the tree not shown)
// native-tabs P3 (L6): the Lobby tab's page wanted from the Multiplayer tab (1 Players, 2 Let in), kept until one of
// our tabs shows (CoopLobbyTab::Want), never dropped by the menu closing in between. g_lobby_want_mutex.
std::mutex g_lobby_want_mutex;
CoopLobbyTab::Want g_lobby_want;
void WantLobby(int want, std::uint64_t now_ms) {
    std::lock_guard lock(g_lobby_want_mutex);
    g_lobby_want.Put(want, now_ms);
}
// design-menu-ux G3b: the - menu's Lobby tab draws CoopLobbyTab's pages (NativeNow), as the tree above: the top page's
// row under each button as MinusWords last drew them (g_mutex), the list's first line (MenuLines), and on the pad's
// thread only (LobbyFollow): whether a page was opened from a button, the tab shown at its last read (SHOW sent),
// its chat's history rows, and the page to open once it shows (g_lobby_want's 1 Players, 2 Let in).
std::array<int, kRows> g_lobby_rows{-1, -1, -1, -1, -1};
std::atomic<int> g_lobby_top{0};
bool g_lobby_entered = false, g_lobby_shown = false;
int g_lobby_chat_rows = 0, g_lobby_open = 0;
std::atomic<int> g_strip_state{0};            // row 199: the tab strip's state at its last update
std::atomic<std::uint64_t> g_strip_seen_ms{0};   // and when (GameMenuUp)
std::atomic<std::uint64_t> g_strip_seen_present{0};   // and at which present (CoopFresh::Presents, MenuUpFrom)
// Co-op's menu types into its row (a name, a port, the relay): the list's rows are the typing keys then, as for the
// page's own fields (TypingLines): the letter row picked, the letter in it, capitals (X) and the rows shown (empty
// while it does not type). g_mutex.
int g_menu_key = 0;
std::size_t g_menu_letter = 0;
bool g_menu_caps = false;
std::vector<ListLine> g_menu_typing_lines;
int g_menu_keys_skip = 0;   // native-tabs P3: the chat history lines above the keys in g_menu_typing_lines (L2)
// (the letters Letter offers on co-op's menu's rows; the menu itself takes only those its row allows, Menu::Char)
constexpr std::string_view kMenuLetters = CoopPauseTab::kMenuTypingLetters;
bool g_menu_typed_last = false;
std::uint64_t g_menu_pad_last = 0;
// The Mods tab's list on the - page as MinusWords read it (its view built at the page's refresh, not at each pad read),
// and the moves given to it (OnPad: after each, the reading is stale until the next refresh). g_mutex for the reading.
CoopMenuNav::ListReading g_mods_reading;
std::atomic<std::uint64_t> g_mods_sent{0};
// owner6 (2026-12-09: "the other enemy form button does not toggle at all when pressing on it", "buttons that don't do
// anything and highlights empty space"): the Mods tab's list is co-op's menu's own (raw): A goes to the tab's own pick.
// Longshot's mouse puts the game's cursor on the list pane under it and presses A there, so a click acted on the row
// the tab had picked, not the one clicked, and a click on an empty pane on that row too. MinusWords keeps the tab's
// row each pane shows (-1: nothing to pick there: empty, a heading, a note); a click picks the clicked pane's row
// before its A (ModsClick), and a click on a pane with nothing to pick is no press.
std::array<std::atomic<int>, kMenuMost + 1> g_mods_pane_rows{};
// The screen the - menu's page (Pa_CoopMinus_00) was found on: co-op's own CoopMenu_00, or the strip's when not native.
// Its list panes (Pa_List_NN) are that screen's buttons, not the + pages' (g_pages_screen): ModsClick reads them. 0: none.
std::atomic<std::uint64_t> g_minus_screen{0};
std::uint64_t g_mods_left_ms = 0;   // (pad thread) the mouse's left button last seen down
CoopMenuNav::Repeat g_menu_keys_repeat;   // co-op's menu's typing keys on the + page: held directions (coop_menu_nav.h)
std::atomic<bool> g_menu_host_rules{false};   // (Host settings: the page opens at its host rows, FollowMenu)
std::atomic<bool> g_menu_focus_reset{false};   // (the view came: the game's cursor's row then is no choice)
// The pad's and the mouse's last state for the cells (OnPad, g_mutex).
float g_cells_mouse_x = 0, g_cells_mouse_y = 0;
// native-tabs P5 (A10): the mouse's last place over the typing keys and when it was read (KbMouseMoved). g_mutex.
float g_kb_mouse_x = 0, g_kb_mouse_y = 0;
std::uint64_t g_kb_mouse_ms = 0;
// Whether the mouse moved since the keys' last read (a read 200 ms or more ago, as when typing begins: not a move, so
// a mouse resting where the keys come up picks nothing).
bool KbMouseMoved(float x, float y, std::uint64_t now) {
    const bool moved = now - g_kb_mouse_ms < 200 && (std::abs(x - g_kb_mouse_x) > 2 || std::abs(y - g_kb_mouse_y) > 2);
    g_kb_mouse_x = x, g_kb_mouse_y = y, g_kb_mouse_ms = now;
    return moved;
}
bool g_cells_held = false;
int g_cells_press = -1;
// What the page's last action came to when co-op did not start (CoopPause::PageSays), shown on the Session view from
// the update that saw it until another view shows; and the newest one seen. g_says_mutex (SetView runs under g_mutex
// and outside it).
std::atomic<bool> g_show_password{false};   // the host's Session view shows the join password (A on its row)
std::mutex g_says_mutex;
std::string g_says;
static_assert(kMuteVoice == CoopLobby::kVoice && kMuteChat == CoopLobby::kChat);
// Panes found, per opening of a screen (Page::Track's number; a menu reopened at the same address is looked up again,
// so no pane of a freed layout is used). *_ok: both looked up for that opening and parts; the page is usable only then.
std::uint64_t g_pages_gen = 0, g_pages_screen = 0, g_system_pane = 0;
std::uint64_t g_pages_play_gen = 0;   // CoopNativeUi::PlayUiGeneration at the pages' last update (PagesSoundScreen)
// System's button of ours (the pack's Pa_Button_05 of PaSystemMenu_00, or the next name beside a seed's own button:
// OurSystemButton; Longshot Settings; 0 with an older pack), its name, the other mods' buttons with their heights, and
// System's own buttons (Pa_Button_00..04) with their own heights (Options, Special Actions, Title Screen: moved to make
// room for ours, Title Screen last).
std::uint64_t g_settings_button = 0;
std::string g_settings_name;   // ("" none)
std::vector<std::pair<std::uint64_t, float>> g_sys_others;   // (in their names' order: under Title Screen)
std::array<std::uint64_t, kRows> g_sys_buttons{};
std::array<float, kRows> g_sys_rest_y{};
int g_settings_button_shown = -1;   // (whether System shows ours: 2 Longshot Settings, 0 none; -1 not set yet)
bool g_pages_looked = false, g_pages_ok = false;
std::uint64_t g_pages_layout = 0;  // the layout the pages' panes were looked up in (the early page switch checks it)

template <class T>
T Read(std::uint64_t a) {
    T v{};
    return CoopRuntime::Read(a, &v, sizeof v) ? v : T{};
}

std::uint64_t NowMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

bool CanCall() {
    return g_api != nullptr && g_api->call != nullptr && g_api->size >= offsetof(HosCoopApi, scratch) + sizeof(g_api->scratch) &&
           g_api->scratch != nullptr;
}

bool Call(void* ctx, std::uint64_t offset, std::uint64_t a0, std::uint64_t a1 = 0, std::uint64_t a2 = 0,
          std::uint64_t a3 = 0, std::uint64_t a4 = 0, std::uint64_t* x0 = nullptr) {
    HosCoopCall k{};
    k.function = CoopRuntime::MainBase() + offset;
    k.x[0] = a0, k.x[1] = a1, k.x[2] = a2, k.x[3] = a3, k.x[4] = a4;
    std::uint64_t r = 0;
    const bool ok = g_api->call(ctx, &k, &r);
    if (x0 != nullptr) *x0 = r;
    return ok;
}

void CallAlpha(void* ctx, std::uint64_t pane, float alpha) {
    HosCoopCall k{};
    k.function = CoopRuntime::MainBase() + kPaneAlpha;
    k.x[0] = pane;
    k.s0 = alpha;
    std::uint64_t r = 0;
    g_api->call(ctx, &k, &r);
}

// (layout, "name") -> the pane itself, a part's own pane too. kFindPane (main+0x76e2b0) hands a part's inner root
// instead (its layout's pane 0, the one the game hides a tab through); the pause tab's copies are stored hidden on the
// part's own pane, so that is the one shown. The same two calls kFindPane makes first (read from main, 2026-11-18):
// main+0x43c040(layout + 0x40) -> the layout's pane table, main+0x43e300(table, "name") -> the pane by name.
std::uint64_t FindOwnPane(void* ctx, std::uint64_t layout, const char* name) {
    std::uint64_t table = 0, pane = 0;
    if (!Call(ctx, kPaneTable, layout + 0x40, 0, 0, 0, 0, &table) || table == 0) return 0;
    const std::uint64_t at = g_api->scratch(ctx, name, std::strlen(name) + 1);
    return at != 0 && Call(ctx, kPaneByName, table, at, 0, 0, 0, &pane) ? pane : 0;
}

// A part's own layout, from the parts list of the layout holding it (the list kFindPane walks when the name table has
// no such pane, read from main 2026-11-18: sentinel table + 0x128, first [table + 0x130], next [node + 8], each node a
// layout whose name is at [node + 0x148]). `table` is a layout as kPaneTable gives it: its panes by name are kPaneByName.
std::uint64_t PartLayout(std::uint64_t table, const char* name) {
    if (table == 0) return 0;
    const std::uint64_t end = table + 0x128;
    std::uint64_t node = Read<std::uint64_t>(table + 0x130);
    for (int guard = 0; node != 0 && node != end && guard < 256; ++guard) {
        char got[64] = {};
        const std::uint64_t at = Read<std::uint64_t>(node + 0x148);
        if (at != 0 && CoopRuntime::Read(at, got, sizeof got - 1) && std::strcmp(got, name) == 0) return node;
        node = Read<std::uint64_t>(node + 8);
    }
    return 0;
}

std::uint64_t PaneIn(void* ctx, std::uint64_t table, const char* name) {
    if (table == 0) return 0;
    const std::uint64_t at = g_api->scratch(ctx, name, std::strlen(name) + 1);
    std::uint64_t pane = 0;
    return at != 0 && Call(ctx, kPaneByName, table, at, 0, 0, 0, &pane) ? pane : 0;
}

// A part's pane (kind 6 at +0xa8 bits 22..25, docs/game-ui.md): what the visibility call is made on.
bool IsPart(std::uint64_t pane) {
    return pane != 0 && ((Read<std::uint32_t>(pane + 0xa8) >> 22) & 0xf) == 6;
}

void SetVisible(void* ctx, std::uint64_t pane, bool on) {
    Call(ctx, kSetVisible, pane, on ? 1 : 0);
}

// Row 379 (one-frame flash, as the party HUD, map icons and name tags): one of our panes on these pages shown or hidden
// through CoopShowStep::Step. The game's calc skips a hidden pane, and the pages slide and their words change while one
// is hidden, so a pane shown straight after a plain hide drew one frame as its last calc left it (old place, old words).
// A hide fades its own alpha to 0 first and hides it at the next call; called every step until Fading() is false.
void FadeVisible(void* ctx, std::uint64_t pane, CoopShowStep::Fade& fade, bool want) {
    if (pane == 0) return;
    struct Ops {
        void* ctx;
        std::uint64_t pane;
        bool shown() { return (Read<std::uint32_t>(pane + 0xa8) & 1u) != 0; }
        std::optional<float> own() {
            float a = 0.0f;
            return CoopRuntime::Read(pane + 0x74, &a, sizeof a) ? std::optional<float>(a) : std::nullopt;
        }
        bool alpha(float a) {
            HosCoopCall k{};
            k.function = CoopRuntime::MainBase() + kPaneAlpha;
            k.x[0] = pane;
            k.s0 = a;
            std::uint64_t r = 0;
            return g_api->call(ctx, &k, &r);
        }
        bool show(bool on) { return Call(ctx, kSetVisible, pane, on ? 1 : 0); }
    } ops{ctx, pane};
    CoopShowStep::Step(ops, fade, want);
}

// A text pane's text from a label of the pack's (LayoutMsg/<file>), the way the game sets its own (coop_title.cpp's
// SetRowTexts): [0x00] the message ref, [0x20] &file, [0x28] &label, [0x30] file, [0x50] label, [0x90] the pane's path.
// (the game's call's own count of the panes it set; nullopt: the call could not be made. chartab-0121: Snail's
// Customize keys count as shown only when each of their panes took its text)
std::optional<std::uint64_t> SetTextCount(void* ctx, std::uint64_t layout, const std::string& path,
                                          const std::string& file, const std::string& label) {
    if (file.size() >= 0x20 || label.size() >= 0x40 || path.size() >= 0x40) return std::nullopt;
    std::uint8_t b[0xd0] = {};
    const std::uint64_t base = g_api->scratch(ctx, b, sizeof b);
    if (base == 0) return std::nullopt;
    const std::uint64_t at_file = base + 0x30, at_label = base + 0x50, at_path = base + 0x90;
    std::memcpy(b + 0x20, &at_file, 8);
    std::memcpy(b + 0x28, &at_label, 8);
    std::memcpy(b + 0x30, file.c_str(), file.size() + 1);
    std::memcpy(b + 0x50, label.c_str(), label.size() + 1);
    std::memcpy(b + 0x90, path.c_str(), path.size() + 1);
    if (g_api->scratch(ctx, b, sizeof b) != base) return std::nullopt;
    std::uint64_t set = 0;
    if (!Call(ctx, kMsgRefInit, base) || !Call(ctx, kMsgRefSet, base, base + 0x20, base + 0x28, 1) ||
        !Call(ctx, kPaneText, layout, at_path, base, 1, 0, &set))
        return std::nullopt;
    return set & 0xffffffffu;
}
bool SetText(void* ctx, std::uint64_t layout, const std::string& path, const std::string& file, const std::string& label) {
    return SetTextCount(ctx, layout, path, file, label).has_value();
}

// --- Live text: our own words in the game's text panes ---
// The rows' text panes are tagged "=T_Btn_00" (seen in a run, 2026-11-19, on both System's buttons and ours), and the
// game's pane-text call (kPaneText -> main+0x43b970) sets only "@"-tagged ones: it reaches the tab's word, never a
// row (0 panes set, its own count). So the module does what that call does for each pane it sets: the pane by the
// game's path lookup (kPathFind: the last part's layout and the name) and its name there (kPaneByName), then the
// pane's set-message call (kPaneSetMsg) with a reference {text, length in bytes, the message's attributes}, the
// attributes the pane's own (+0x10, where the call keeps them).
// The text box keeps that text where it is (a pointer and a length, not a copy: a run with every row's text in the
// same scratch memory showed every row the last one's words, cut to its own length), so each row's text lives in a
// message of the pack's (strings/en.txt: Coop_Live_00..07, 64 dots each, in LayoutMsg/PlusMenu_00): the module looks
// it up for each opening of the pages and writes its words there.
constexpr int kLiveSlots = 48;   // 0..4 the rows, 8..21 the browser's list, 22..40 the Settings page (the pack's 00..47)
constexpr std::uint32_t kLivePlaceholder = 64;   // the placeholder's bytes (strings/en.txt)
static_assert(kLivePlaceholder == kListTextBytes, "a list line's text is built within the placeholder's bytes");
struct LiveSlot {
    std::uint32_t room = kLivePlaceholder;   // the placeholder's bytes (the - page's help: kHelpPlaceholder)
    std::uint64_t gen = 0;      // the pages' opening it was looked up for (Page::Track): looked up again for each
    std::uint64_t text = 0;     // the placeholder's text in the loaded message file (0: not looked up)
    std::uint32_t extra = 0;    // what the game's length counts beyond the text (its 0 at the end: 1, else 0)
    std::uint64_t attrs = 0;    // the reference's third word, kept
    bool bad = false;           // looked up and not ours (an old pack): no live text
    std::string shown;          // what the pane shows now (per pages screen)
    // Fitted to the pane by its drawn width (FitPut, menu-polish-01113): the words asked for, the letter budget they are
    // cut to (0: whole), and whether the drawn width was read and fits.
    std::string fit_for;
    std::size_t fit_n = 0;
    bool fit_done = false;
    bool said_no_width = false;   // (row 429: the row's 'no width kept' said once)
    std::string learned_for;    // (row 429: a list value's words its drawn width was read for, FitPut; read once each)
    bool said_box = false;      // (rows-0131: the kept box read not as the game keeps it, said once)
    bool fit_brief = false;     // the words' brief tag shown in place of their tag (FitPut: the two were too wide)
};
std::mutex g_live_mutex;        // the slots (the pages' updates come on several threads)
LiveSlot g_live[kLiveSlots];
// Row 429: the font's scale on the lists' rows, learned on their values (FitPut), for the language it was learned in
// (another language may draw another font). g_live_mutex.
CoopTextFit::FontScale g_row_scale;
const CoopI18n::Lang* g_row_scale_lang = nullptr;
bool g_row_scale_said = false;

// The slot's placeholder, looked up again for each opening of the pages (the reference the game makes for it now): a
// message file loaded again (another language, the archive reloaded) is found where it is now, never written through
// an old address. Ours when its length is the placeholder's and its text is the placeholder's dots, or our own words at
// the address we wrote before (the same file still loaded).
// (any message file of the pack's placeholders: `file` "LayoutMsg/PlusMenu_00" and "Coop_Live_NN" for the pages' rows;
// "LayoutMsg/CharacterCustomize_00" and "Coop_Custom_NN" for Character Select's Customize screen, 0.11.9)
bool LiveLookupIn(void* ctx, LiveSlot& l, const std::string& file, const char* label, std::uint64_t gen) {
    if (l.bad) return false;
    if (l.gen == gen && l.text != 0) return true;
    std::uint8_t b[0x80] = {};
    const std::uint64_t base = g_api->scratch(ctx, b, sizeof b);
    if (base == 0) return false;
    const std::uint64_t at_file = base + 0x30, at_label = base + 0x60;
    std::memcpy(b + 0x20, &at_file, 8);
    std::memcpy(b + 0x28, &at_label, 8);
    std::memcpy(b + 0x30, file.c_str(), file.size() + 1);
    std::memcpy(b + 0x60, label, std::strlen(label) + 1);
    if (g_api->scratch(ctx, b, sizeof b) != base) return false;
    if (!Call(ctx, kMsgRefInit, base) || !Call(ctx, kMsgRefSet, base, base + 0x20, base + 0x28, 1)) return false;
    const std::uint64_t text = Read<std::uint64_t>(base);
    const std::uint32_t length = Read<std::uint32_t>(base + 8);
    char head[8] = {};
    CoopRuntime::Read(text, head, sizeof head);
    const bool dots = std::memcmp(head, "........", 8) == 0;
    if (text == 0 || (!dots && text != l.text) || length < l.room || length > l.room + 1) {
        const bool before = l.text != 0;
        l.text = 0, l.gen = 0;
        l.bad = !before;   // (never ours: an old pack; ours before: only this opening goes without, looked up again next)
        LOG_INFO(Core, "coop: pause tab: live text: {} is not the pack's placeholder (text {:#x}, length {}): the rows "
                       "keep their own words{}", label, text, length, before ? " this time" : " (build the puppet pack again)");
        return false;
    }
    const bool moved = l.text != 0 && l.text != text;
    const bool first = l.text == 0;
    l.gen = gen;
    l.text = text;
    l.extra = length - l.room;
    l.attrs = Read<std::uint64_t>(base + 0x10);
    if (first || moved) {
        LOG_INFO(Core, "coop: pause tab: live text: {} at {:#x}, the game counts {} byte(s) more than its text{}", label,
                 text, l.extra, moved ? " (the message file moved: found again)" : "");
    }
    return true;
}

// `utf8` (at most kLivePlaceholder - 1 bytes) in the text pane at `path` ("Part/Part/Pane"), through slot `slot`.
// True when shown.
bool LiveLookup(void* ctx, int slot, std::uint64_t gen) {
    if (slot < 0 || slot >= kLiveSlots) return false;   // (a slot past the table: never written through)
    char label[16];
    std::snprintf(label, sizeof label, "Coop_Live_%02d", slot);
    return LiveLookupIn(ctx, g_live[slot], "LayoutMsg/PlusMenu_00", label, gen);
}

// `utf8` in the text pane at `path` of `layout`, through the placeholder `l` (looked up with LiveLookupIn). `force`:
// set again even when it shows these words (another pane given the same placeholder). True when shown.
bool LiveTextIn(void* ctx, std::uint64_t layout, const std::string& path, LiveSlot& l, const std::string& utf8,
                bool force = false);
thread_local const char* g_live_why = "";   // (why LiveTextIn last returned false: named in the Customize line)

bool FitPut(void* ctx, std::uint64_t layout, const std::string& path, LiveSlot& l, const std::string& words,
            const std::function<bool(const std::string&)>& put, const std::string& tail = "",
            const std::string& brief = "");   // (below: after TextPaneAt)
// The text pane at `path` ("Part/Part/Pane") of `layout`, found as the game's pane-text call finds each pane it sets:
// the game's path lookup (kPathFind: the last part's layout and the pane's name there), then the pane by that name
// (kPaneByName). 0 when there is none (g_live_why says why). Uses the scratch memory: nothing of the caller's kept there.
std::uint64_t TextPaneAt(void* ctx, std::uint64_t layout, const std::string& path) {
    if (path.size() >= 0x40) return g_live_why = "path too long", 0;
    // [0x00] the path lookup's layout, [0x10] the path.
    std::uint8_t b[0x50] = {};
    std::memcpy(b + 0x10, path.c_str(), path.size() + 1);
    const std::uint64_t base = g_api->scratch(ctx, b, sizeof b);
    if (base == 0) return g_live_why = "no scratch", 0;
    std::uint64_t name = 0;
    if (!Call(ctx, kPathFind, base + 0x10, layout, base, 0, 0, &name) || name == 0) return g_live_why = "path not in the layout", 0;
    const std::uint64_t part = Read<std::uint64_t>(base);
    std::uint64_t table = 0, pane = 0;
    if (part == 0 || !Call(ctx, kPaneTable, part + 0x40, 0, 0, 0, 0, &table) || table == 0) return g_live_why = "no pane table", 0;
    if (!Call(ctx, kPaneByName, table, name, 0, 0, 0, &pane) || pane == 0) return g_live_why = "pane not found", 0;
    if (((Read<std::uint32_t>(pane + 0xa8) >> 22) & 0xf) != kTextPaneKind) return g_live_why = "not a text pane", 0;
    return pane;
}

// `words` on the text pane at `path` through `put` (which sets the words it is given), fitted to the pane by the width
// the game drew them (menu-polish-01113: a count of letters cannot know a proportional font; "Co-op came with the game"
// ran past its button). Once the game has drawn the words now shown, their drawn width (+0x13c) is read against the
// pane's own width (+0x58); too wide, they are cut to what fits (CoopTextFit::LettersForWidth, Fit's "...") and read
// again after the next set. One rule for every text box of our pages (the - page's rows and lines, the + page's rows,
// cells and settings). True when `put` set them.
// Words that end in a `tail` the player must read whole (ListLine::name_tail: a setting's " (restart)", a heading's
// page line) are cut before it, never in it (CoopTextFit::FitShown, menu-restart-c41); with a `brief` tag, too wide
// whole, the brief one takes the tail's place first (read again), and only then are the words before it cut.
bool FitPut(void* ctx, std::uint64_t layout, const std::string& path, LiveSlot& l, const std::string& words,
            const std::function<bool(const std::string&)>& put, const std::string& tail, const std::string& brief) {
    if (l.fit_for != words) l.fit_for = words, l.fit_n = 0, l.fit_done = false, l.fit_brief = false;
    const std::string shown = CoopTextFit::FitShown(words, tail, brief, l.fit_brief, l.fit_n);
    const bool drawn_before = l.shown == shown;   // (the game drew these words already: its width is theirs)
    if (!put(shown)) return false;
    // Row 429: a list value's drawn width teaches the font's scale on the lists' rows (once for each words it shows),
    // whatever its own fit needs: the names beside it are measured by it.
    const bool learn = drawn_before && RowValuePane(path) && l.learned_for != shown;
    if (!learn && (l.fit_done || !drawn_before || words.size() <= 4)) return true;
    const std::uint64_t pane = TextPaneAt(ctx, layout, path);
    if (pane == 0) return true;
    const float kept = Read<float>(pane + kPaneTextWidth);
    const float box = Read<float>(pane + kPaneBoxWidth);
    if (kept > 0.0f && !CoopTextFit::CentredBoxReads(Read<float>(pane + kPaneTextLeft), kept) && !l.said_box) {
        // (the offsets read something else than the game's kept box: no scale is learned from it; said once a row)
        l.said_box = true;
        LOG_WARNING(Core, "coop: pause tab: {}: its kept box (+{:#x}..+{:#x}) reads {:.1f} {:.1f} {:.1f} {:.1f}, not a "
                    "centred box (left -width/2): not the game's kept box?", path, kPaneTextBox, kPaneTextHeight,
                    Read<float>(pane + kPaneTextLeft), Read<float>(pane + kPaneTextBox + 4), kept,
                    Read<float>(pane + kPaneTextHeight));
    }
    if (learn) {
        l.learned_for = shown;
        if (CoopI18n::Current() != g_row_scale_lang) g_row_scale = {}, g_row_scale_lang = CoopI18n::Current();
        if (!l.said_box && g_row_scale.Learn(kept, CoopNativeUi::Width(shown)) && !g_row_scale_said) {
            g_row_scale_said = true;
            LOG_INFO(Core, "coop: pause tab: the lists' rows' font scale {:.4f} a measure unit (learned on {}: '{}' "
                     "drew {:.1f} wide)", g_row_scale.Of(1000) / 1000.0f, path, shown, kept);
        }
        if (l.fit_done || words.size() <= 4) return true;
    }
    // A list row's name: the game keeps no width for its left-aligned words, so they are measured with the font's
    // scale its values taught (none yet: read again at the next set).
    const bool measured = !(kept > 0.0f) && RowNamePane(path);
    const float drawn = measured ? g_row_scale.Of(CoopNativeUi::Width(shown)) : kept;
    if (!(drawn > 0.0f) || !(box > 10.0f)) {
        // Row 429: the game keeps no width (+0x13c) for left-aligned text. Said once per row with the pane's kept box,
        // so a run shows it (a list row's name: until a value of the lists taught the font's scale).
        if (!l.said_no_width) {
            l.said_no_width = true;
            LOG_INFO(Core, "coop: pause tab: {} not fitted yet: the game keeps no width for it (+{:#x} {:.1f}, box {:.1f}; "
                     "kept box {:.1f} {:.1f} {:.1f} {:.1f}){}", path, kPaneTextWidth, kept, box,
                     Read<float>(pane + kPaneTextLeft), Read<float>(pane + kPaneTextBox + 4), kept,
                     Read<float>(pane + kPaneTextHeight),
                     RowNamePane(path) ? " - measured once the lists' font scale is learned" : "");
        }
        return true;
    }
    if (!measured && box < drawn * 0.5f) {   // (a box read under half the drawn words: not the pane's real width; nothing cut, said once)
        l.fit_done = true;
        LOG_INFO(Core, "coop: pause tab: {} drew {:.0f} wide, its box read {:.0f}: not trusted, left whole", path, drawn, box);
        return true;
    }
    if (const std::size_t n = CoopTextFit::LettersForWidth(shown, drawn, box); n == 0) {
        l.fit_done = true;
    } else if (!l.fit_brief && !brief.empty() && CoopTextFit::FitShown(words, tail, brief, true, 0) != shown) {
        l.fit_brief = true;   // (the brief tag first: the words before it may fit whole beside it)
        LOG_INFO(Core, "coop: pause tab: {} {} {:.0f} wide in a box of {:.0f}: its tag made brief", path, measured ? "measured" : "drew", drawn, box);
    } else {
        l.fit_n = n;
        LOG_INFO(Core, "coop: pause tab: {} {} {:.0f} wide in a box of {:.0f}: cut to {} letters", path, measured ? "measured" : "drew", drawn, box, n);
    }
    return true;
}

bool LiveTextIn(void* ctx, std::uint64_t layout, const std::string& path, LiveSlot& l, const std::string& utf8,
                bool force) {
    if (!force && l.shown == utf8) return true;
    if (path.size() >= 0x40 || utf8.size() >= l.room || l.text == 0) {
        return g_live_why = "no placeholder", false;
    }
    const std::uint64_t pane = TextPaneAt(ctx, layout, path);
    if (pane == 0) return false;
    // [0x60] the reference (the scratch memory again: the path's lookup is done).
    std::uint8_t b[0x80] = {};
    const std::uint64_t base = g_api->scratch(ctx, b, sizeof b);
    if (base == 0) return g_live_why = "no scratch", false;
    std::string bytes = utf8;
    bytes.push_back('\0');
    if (!CoopRuntime::Write(l.text, bytes.data(), bytes.size())) return g_live_why = "not written", false;
    const std::uint64_t attrs = Read<std::uint64_t>(pane + 0x10);
    const std::uint32_t length = static_cast<std::uint32_t>(utf8.size()) + l.extra;
    std::uint8_t ref[0x18] = {};
    std::memcpy(ref + 0x00, &l.text, 8);
    std::memcpy(ref + 0x08, &length, 4);
    std::memcpy(ref + 0x10, &attrs, 8);
    if (!CoopRuntime::Write(base + 0x60, ref, sizeof ref)) return g_live_why = "reference not written", false;
    if (!Call(ctx, kPaneSetMsg, pane, base + 0x60, 0)) return g_live_why = "the game's set failed", false;
    l.shown = utf8;
    return true;
}

// The game's own message `label` of `file` ("StaticMsg/GuideKeyIcon", "ZL") on the text pane at `path` of `layout`: the
// reference the game makes for it (kMsgRefInit, kMsgRefSet: its text where the loaded file keeps it, its length and its
// attributes) set on the pane as the game's pane-text call sets one (kPaneSetMsg). For a pane of a copy of ours that no
// message of the game's names (the pane-text call sets only "@" panes). True when set.
bool GameMessageIn(void* ctx, std::uint64_t layout, const std::string& path, const std::string& file,
                   const std::string& label) {
    if (file.size() >= 0x30 || label.size() >= 0x40) return g_live_why = "name too long", false;
    const std::uint64_t pane = TextPaneAt(ctx, layout, path);
    if (pane == 0) return false;
    // [0x00] the message reference, [0x20] &file, [0x28] &label, [0x30] file, [0x60] label.
    std::uint8_t b[0xa0] = {};
    const std::uint64_t base = g_api->scratch(ctx, b, sizeof b);
    if (base == 0) return g_live_why = "no scratch", false;
    const std::uint64_t at_file = base + 0x30, at_label = base + 0x60;
    std::memcpy(b + 0x20, &at_file, 8);
    std::memcpy(b + 0x28, &at_label, 8);
    std::memcpy(b + 0x30, file.c_str(), file.size() + 1);
    std::memcpy(b + 0x60, label.c_str(), label.size() + 1);
    if (g_api->scratch(ctx, b, sizeof b) != base) return g_live_why = "no scratch", false;
    if (!Call(ctx, kMsgRefInit, base) || !Call(ctx, kMsgRefSet, base, base + 0x20, base + 0x28, 1)) {
        return g_live_why = "no message reference", false;
    }
    if (Read<std::uint64_t>(base) == 0) return g_live_why = "message not loaded", false;
    if (!Call(ctx, kPaneSetMsg, pane, base, 0)) return g_live_why = "the game's set failed", false;
    return true;
}

// --- Character Select's Customize screen with co-op's customization (0.11.9, coop_snail_custom.h) ---
// His screen (layout CharacterCustomize_00) is known by its own panes, looked at each opening (row 262). While it is
// open its texts are co-op's (through the pack's placeholders in his message file, LayoutMsg/CharacterCustomize_00 Coop_Custom_00..12,
// added at the kit's start by merge_tables.py), its keys co-op's but the d-pad, B and -. Fallback: when his texts
// cannot be set (no placeholders: a start without the merge), co-op keeps his keys but the d-pad, B and - from the
// game there, so none of his six dead rows changes anything. g_snail_mutex (the game's screen updates and the pad).
constexpr int kSnailSlots = 13;   // 0 the title, 1..6 the labels, 7..12 the values
std::mutex g_snail_mutex;
CoopSnailCustom::Driver g_snail;
bool g_snail_open = false, g_snail_fallback = false;
// A look chosen on his screen since it opened (a preview waiting): worn and sent when the screen is left, also when
// co-op stopped driving it meanwhile (the fallback, his panes gone). Row 198 (0.11.9): only a screen still driven at
// its close applied the look, so a change made before co-op let go of it stayed a preview, never sent nor saved.
bool g_snail_changed = false;
std::uint64_t g_snail_screen = 0, g_snail_layout = 0, g_snail_seen_ms = 0, g_snail_gen = 0, g_snail_pad_last = 0;
std::uint64_t g_snail_reads = 0;   // pad reads since his screen's last update (SnailPadFrom)
std::uint64_t g_snail_edge_ms = 0;   // when his screen's state was first seen open (0: not open), SnailEdgeFrom
// Which layouts are his Customize screen's: looked at again at each opening (CoopPauseTab::ScreenPanes, row 262).
ScreenPanes g_snail_layouts;
std::uint64_t g_snail_found_layout = 0;   // (the layout last said found: said once per layout and screen)
std::uint64_t g_snail_found_screen = 0;
std::array<LiveSlot, kSnailSlots> g_snail_live{};
CoopSnailCustom::Texts g_snail_shown;
std::string g_snail_failed_said;   // (the panes last named as not set: said once per list)
bool g_snail_wait = false;   // his screen open, his panes not found in its layout: co-op waits (keys kept from his rows)
CoopMenuNav::Repeat g_snail_repeat;     // his screen's held Up / Down (SnailPad)
std::uint64_t g_snail_repress = 0;     // a repeat let go at the last read, pressed again at this one (SnailPad)
std::uint64_t g_snail_kept = 0;        // a B, - or move co-op took, held back from him until let go (GameKeys)
std::atomic<bool> g_snail_driven{false};   // (CharacterCustomizeOpen: any thread)
// menu-customize-01113: his screen's keys as the game's guide keys (the pack's Pa_CoopKeyY_00 / Pa_CoopKeyA_00 in his
// layout, stored hidden: merge_tables.py add_snail_keys), looked up at each opening (0: not in this layout, a kit not
// merged again: the title keeps its worded hints). g_snail_keys_on: what each shows now (-1 not set yet).
std::uint64_t g_snail_key_page = 0, g_snail_key_mix = 0;
std::array<int, 2> g_snail_keys_on{-1, -1};
// His focus marker (N_Mark_00: the line under the value, ZL and ZR beside it), hidden while it stands on a place with
// no option (a page or the mixer opened with fewer than the one before had). g_snail_mark_on: what co-op last wrote
// (1 shown, 0 hidden; -1 not written at this opening: his animation may not key its visibility, so the first update writes).
std::uint64_t g_snail_mark = 0;
int g_snail_mark_on = -1;

// chartab-0121 (owner, v0.12.0: "no more indicator to pick the exact hue or change page"): a copied part's text panes
// are not given their "<part>-<pane>" labels by the game when its layout is made (the - tabs' copies Pa_Category_04..06
// are set by the module too: ApplyMinus), so the two keys showed with empty words and no button letter, nothing at
// all, while the title had dropped its worded hints for them. Each key's button letter and words are set here, as the
// game sets its own guide keys (kPaneText on the part's "@" panes: PaGuideKey_00 has @T_Icon_00 and @T_Guide_00), and
// the keys count as shown only when all four took their text; otherwise the title keeps the hints in words.
void SnailKeysLookUp(void* ctx, std::uint64_t layout) {
    g_snail_key_page = FindOwnPane(ctx, layout, "Pa_CoopKeyY_00");
    g_snail_key_mix = FindOwnPane(ctx, layout, "Pa_CoopKeyA_00");
    g_snail_keys_on = {-1, -1};
    g_snail_mark = FindOwnPane(ctx, layout, "N_Mark_00");
    g_snail_mark_on = -1;
    bool texts = g_snail_key_page != 0 && g_snail_key_mix != 0;
    std::string said;
    for (const char* key : CoopSnailCustom::kKeyParts) {
        for (const char* pane : CoopSnailCustom::kKeyPanes) {
            if (!texts) break;
            const std::string path = std::string(key) + "/" + pane, label = std::string(key) + "-" + pane;
            const auto n = SetTextCount(ctx, layout, path, "LayoutMsg/CharacterCustomize_00", label);
            said += fmt::format("{}{} {}", said.empty() ? "" : ", ", path, n ? static_cast<long long>(*n) : -1ll);
            texts = n.value_or(0) != 0;
        }
    }
    g_snail.SetKeysShown(CoopSnailCustom::KeysShownFrom(g_snail_key_page != 0, g_snail_key_mix != 0, texts));
    LOG_INFO(Core, "coop: characters: Character Select's Customize screen keys: Y part {:#x}, A part {:#x}, texts set "
                   "[{}]: {}",
             g_snail_key_page, g_snail_key_mix, said,
             g_snail_key_page != 0 && g_snail_key_mix != 0 && texts ? "shown as the game's guide keys"
                                                                    : "the title keeps its worded hints");
    if (!texts) g_snail_key_page = g_snail_key_mix = 0;   // (never shown empty)
}

// Each key shown while it does something (both hidden: on = {false, false}); only a change is written.
void SnailKeysShow(void* ctx, CoopSnailCustom::Driver::Keys on) {
    const std::array<std::pair<std::uint64_t, bool>, 2> keys{{{g_snail_key_page, on.page}, {g_snail_key_mix, on.mix}}};
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const auto [pane, want] = keys[i];
        if (pane == 0 || g_snail_keys_on[i] == (want ? 1 : 0)) continue;
        SetVisible(ctx, pane, want);
        g_snail_keys_on[i] = want ? 1 : 0;
    }
}

// Hidden at every update while it is to be (his moves play on it); shown again only after co-op hid it, or at the
// first update of an opening. leave: shown again only when co-op hid it (his pane as found).
void SnailMarkShow(void* ctx, bool shown, bool leave = false) {
    if (g_snail_mark == 0) return;
    if (shown && (leave ? g_snail_mark_on != 0 : g_snail_mark_on == 1)) return;
    SetVisible(ctx, g_snail_mark, shown);
    g_snail_mark_on = shown ? 1 : 0;
}

// His screen left while its layout is still there (it reads closed): the keys hidden, as his own panes close.
void SnailKeysHide(void* ctx) {
    if (g_snail_open) SnailKeysShow(ctx, {});
    SnailMarkShow(ctx, true, true);   // (left as found: shown again when co-op hid it, so his next opening has it)
    g_snail_key_page = g_snail_key_mix = 0;
    g_snail_mark = 0;
}
std::size_t CountOf(const std::string& text, const char* what) {
    std::size_t n = 0;
    for (std::size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) ++n;
    return n;
}

void SnailClose(const char* why) {
    if (!g_snail_open) return;
    g_snail_open = false, g_snail_wait = false;
    const bool driven = g_snail.Active();
    g_snail.Close();
    g_snail_driven = false;
    // (Link wears the look chosen, as when co-op's Customize closes; also one chosen before co-op let go of it)
    if (driven || std::exchange(g_snail_changed, false)) CoopLook::ApplyOnUnpause();
    g_snail_changed = false;
    LOG_INFO(Core, "coop: characters: Character Select's Customize screen left ({})", why);
}

// His screen's texts from co-op's (the placeholders looked up for this opening first). kNoPlaceholders: one of them is
// not in his message file (a start without the kit's merge: the fallback). Otherwise the panes whose text could not be
// set are named in `failed` and the rest show (2026-11-21, lane 035925: the screen opened again for Saria went to the
// fallback, "no co-op placeholders", on the same file: her fewer rows gave empty labels and values, which the game's
// set-message call does not take, and any one pane's failure was taken for the placeholders' absence).
enum class SnailWritten { kAll, kSome, kNoPlaceholders };
SnailWritten SnailWrite(void* ctx, const CoopSnailCustom::Texts& t, std::string& failed) {
    for (int i = 0; i < kSnailSlots; ++i) {
        char label[20];
        std::snprintf(label, sizeof label, "Coop_Custom_%02d", i);
        if (!LiveLookupIn(ctx, g_snail_live[static_cast<std::size_t>(i)], "LayoutMsg/CharacterCustomize_00", label,
                          g_snail_gen)) {
            failed = label;
            return SnailWritten::kNoPlaceholders;
        }
    }
    using CoopSnailCustom::PaneText;
    const auto set = [&](const char* path, LiveSlot& l, const std::string& text, bool force) {
        if (LiveTextIn(ctx, g_snail_layout, path, l, PaneText(text), force)) return true;
        failed += std::string(failed.empty() ? "" : ", ") + path + " (" + g_live_why + ")";
        return false;
    };
    set("T_Head_00", g_snail_live[0], t.title, false);
    char path[24];
    for (int f = 0; f < CoopSnailCustom::kOptions; ++f) {
        const std::size_t k = static_cast<std::size_t>(f);
        std::snprintf(path, sizeof path, "T_Label_%02d", f);
        set(path, g_snail_live[1 + k], t.labels[k], false);
        // (every value pane of the option: whichever his "Val" frame shows, co-op's value shows; the first one must
        // take it, the others stop at the first his layout does not have)
        std::snprintf(path, sizeof path, "T_Val_%02d_00", f);
        if (!set(path, g_snail_live[7 + k], t.values[k], false)) continue;
        for (int v = 1; v < 16; ++v) {
            std::snprintf(path, sizeof path, "T_Val_%02d_%02d", f, v);
            if (!LiveTextIn(ctx, g_snail_layout, path, g_snail_live[7 + k], PaneText(t.values[k]), true)) break;
        }
    }
    return failed.empty() ? SnailWritten::kAll : SnailWritten::kSome;
}

// One update of any game screen (OnScreen, before the kinds of ours): his Customize screen's.
void SnailScreen(void* ctx, std::uint64_t screen) {
    if (ctx == nullptr || !CanCall()) return;
    const std::uint64_t layout = Read<std::uint64_t>(screen + kScreenLayout);
    if (layout == 0) return;
    std::lock_guard lock(g_snail_mutex);
    const auto his_panes = [&] {
        return FindOwnPane(ctx, layout, "T_Val_00_00") != 0 && FindOwnPane(ctx, layout, "T_Label_00") != 0 &&
               FindOwnPane(ctx, layout, "N_Mark_00") != 0;
    };
    // (each opening of a screen looks at its panes again: CoopPauseTab::ScreenPanes. Lane 053539, 0.11.9: a layout
    // freed and made again at the same address is another screen's; row 262, 0.11.11: so is a screen and its layout
    // both made again at the same addresses, and a verdict kept per address pair missed his screen for good)
    const int state = Read<std::uint8_t>(screen + kScreenState);
    const bool open_now = state == 1 || state == 2;
    const bool his = g_snail_layouts.Update(layout, screen, open_now, NowMs(), his_panes);
    if (his && (layout != g_snail_found_layout || screen != g_snail_found_screen)) {
        g_snail_found_layout = layout, g_snail_found_screen = screen;
        LOG_INFO(Core, "coop: characters: Character Select's Customize screen found (screen {:#x}, layout {:#x})", screen,
                 layout);
    }
    if (!his) {
        // (a screen taken as his that now reads closed, or comes with other panes: left)
        if (g_snail_open && screen == g_snail_screen && layout == g_snail_layout) {
            g_snail_edge_ms = 0;
            if (!open_now) SnailKeysHide(ctx);   // (read closed: hidden; its panes gone: not touched)
            g_snail_key_page = g_snail_key_mix = 0;
            g_snail_mark = 0;
            SnailClose(open_now ? "its panes are gone" : "closed");
        }
        return;
    }
    if (!open_now) {
        g_snail_edge_ms = 0;
        if (screen == g_snail_screen && layout == g_snail_layout) SnailKeysHide(ctx);
        SnailClose("closed");
        return;
    }
    // (taken as open only inside a menu that is up: lane 062917, his layout read open for a second while the - menu
    // closed, and co-op kept his rows' keys from the field then. CoopPauseTab::SnailEdgeFrom)
    const std::uint64_t now = NowMs();
    if (g_snail_edge_ms == 0) g_snail_edge_ms = now;
    switch (SnailEdgeFrom(g_snail_open, g_snail_edge_ms, g_strip_state.load(), g_strip_seen_ms.load(), now)) {
        case SnailEdge::kWait: return;
        case SnailEdge::kClose:
            if (screen == g_snail_screen && layout == g_snail_layout) SnailKeysHide(ctx);
            SnailClose("the menu is closing");
            return;
        case SnailEdge::kOpen: break;
    }
    g_snail_seen_ms = now, g_snail_reads = 0;
    if (!g_snail_open || screen != g_snail_screen || layout != g_snail_layout) {
        g_snail_open = true, g_snail_fallback = false;
        g_snail_screen = screen, g_snail_layout = layout, ++g_snail_gen;
        g_snail_shown = {};
        g_snail_failed_said.clear();
        for (auto& l : g_snail_live) l.shown.clear();
        // (every opening looks at his panes again, the open edge itself: lane 061445, 0.11.9, Saria's 4th opening
        // came with the same screen and layout as the three before and none of his panes could be found in it, so a
        // check keyed on a changed address never ran. Not there: co-op waits, his keys kept from his rows meanwhile,
        // and looks again at each update)
        g_snail_wait = !his_panes();
        if (!g_snail_wait) g_snail.Open(CoopLook::Shown(), CoopCharColours::ShownCharacter());
        SnailKeysLookUp(ctx, layout);
        LOG_INFO(Core, "coop: characters: Character Select's Customize screen opened (screen {:#x}, layout {:#x}): {}",
                 screen, layout, g_snail_wait ? "his panes are not in its layout yet: co-op waits for them (his keys "
                                                "kept from his rows)" : "co-op's customization in it");
    } else if (g_snail_wait && his_panes()) {
        g_snail_wait = false, ++g_snail_gen;
        g_snail_shown = {};
        g_snail_failed_said.clear();
        for (auto& l : g_snail_live) l.shown.clear();
        g_snail.Open(CoopLook::Shown(), CoopCharColours::ShownCharacter());
        SnailKeysLookUp(ctx, layout);
        LOG_INFO(Core, "coop: characters: Character Select's Customize screen: his panes are there now: co-op's "
                       "customization in it");
    }
    g_snail_driven = !g_snail_wait && g_snail.Active();
    if (g_snail_wait || !g_snail.Active()) return;
    // npc-customize: the rows your character's model has (its look-up by the wardrobe; none known yet: every row)
    {
        const std::uint16_t character = CoopCharColours::ShownCharacter();
        g_snail.SetRows(CoopCharColours::TheWardrobe().OwnRows(character));
    }
    if (auto look = g_snail.TakeChange()) {
        CoopLook::SetPending(*look);   // (your Link wears it at once, a preview)
        g_snail_changed = true;
    }
    SnailKeysShow(ctx, g_snail.KeysNow());
    SnailMarkShow(ctx, g_snail.MarkShown());
    const auto t = g_snail.Shown();
    if (t == g_snail_shown) return;
    std::string failed;
    const SnailWritten w = SnailWrite(ctx, t, failed);
    if (w == SnailWritten::kNoPlaceholders) {
        SnailKeysShow(ctx, {});   // (his keys are the game's again: none of co-op's shown)
        SnailMarkShow(ctx, true);
        g_snail.Close();   // (his screen stays; its keys are kept from the game: the fallback)
        g_snail_fallback = true;
        LOG_INFO(Core, "coop: characters: Character Select's Customize screen: {} is not in its messages (start the "
                       "game from the kit, which adds co-op's placeholders): its keys are kept from it", failed);
        return;
    }
    if (w == SnailWritten::kSome && CountOf(failed, "(pane not found)") + CountOf(failed, "(path not in the layout)") ==
                                           static_cast<std::size_t>(kSnailSlots) && !his_panes()) {
        // (every pane gone from under co-op while open: wait for them as at an opening, his keys kept from his rows;
        // the key parts went with them: not touched)
        g_snail_key_page = g_snail_key_mix = 0;
        g_snail_mark = 0;
        g_snail.Close();
        g_snail_wait = true;
        LOG_INFO(Core, "coop: characters: Character Select's Customize screen: none of his panes is in its layout now: "
                       "co-op waits for them (his keys kept from his rows)");
        return;
    }
    if (w == SnailWritten::kSome) {
        // (the rest shows and co-op keeps the screen. Tried again every update until all are set: lane 0.11.9, a
        // reopen for Saria failed every pane on its opening update, and keeping that as shown left them unset. The
        // line is said once per different list, so a pane that never takes it is named once, not every frame.)
        if (failed != g_snail_failed_said) {
            g_snail_failed_said = failed;
            LOG_INFO(Core, "coop: characters: Character Select's Customize screen: the text of {} could not be set "
                           "(tried again at each update)", failed);
        }
        return;
    }
    if (!g_snail_failed_said.empty()) {
        g_snail_failed_said.clear();
        LOG_INFO(Core, "coop: characters: Character Select's Customize screen: every text set");
    }
    g_snail_shown = t;
}

// The pad while his screen is open: the buttons the game gets (or nothing to do: false).
bool SnailPad(std::uint64_t in, std::uint64_t* out) {
    std::lock_guard lock(g_snail_mutex);
    if (g_snail_reads < ~std::uint64_t{0}) ++g_snail_reads;
    const CoopPauseTab::SnailPadState seen = CoopPauseTab::SnailPadFrom(g_snail_seen_ms, NowMs(), g_snail_reads);
    if (g_snail_open && seen == CoopPauseTab::SnailPadState::kGone) SnailClose("not seen");
    std::uint64_t down = in & ~g_snail_pad_last;
    g_snail_pad_last = in;
    // (a held Up or Down steps again, as every list of ours (coop_menu_nav.h). His screen moves his marker from fresh
    // presses only (his graph's), and the driver follows his rule from what he is given, so a repeat is given to him
    // as a press: the direction let go for this read, pressed again at the next; the driver moves with that press)
    constexpr std::uint64_t kSnailVertical =
        CoopSnailCustom::kUp | CoopSnailCustom::kDown | CoopSnailCustom::kStickUp | CoopSnailCustom::kStickDown;
    std::uint64_t held_again = 0;
    g_snail_repeat.Presses(in, NowMs(), kSnailVertical, &held_again);
    std::uint64_t let_go = 0;
    const bool driving = g_snail_open && seen == CoopPauseTab::SnailPadState::kDrive;
    if (!driving) {
        g_snail_repress = 0;   // (none left over for his screen's next opening)
        g_snail_kept = 0;
    } else if (g_snail_repress != 0) {
        down |= g_snail_repress & in;   // (pressed again now: his step and the driver's)
        g_snail_repress = 0;
    } else if (held_again != 0) {
        g_snail_repress = held_again, let_go = held_again;   // (let go for this read)
    }
    // (not updated lately: a stall, or gone unseen. The game gets every key; co-op's page, focus and changes are kept
    // for the next update. Lane gc198-l5b: closed at 300 ms, each stall reopened it on page 1)
    if (!driving) return false;
    using namespace CoopSnailCustom;
    constexpr std::uint64_t kDirs = kUp | kDown | kLeft | kRight | kStickUp | kStickDown | kStickLeft | kStickRight;
    std::uint64_t pass = kDirs | kB | kMinus | kPadPlus;
    if (g_snail.Active()) {
        // (the driver's own word on what he gets: B out of the mixer is co-op's, at its press and while held)
        const std::uint64_t his = g_snail.Pad(down);
        pass = GameKeys(in, down, his, g_snail.Editing(), &g_snail_kept);
    } else {
        g_snail_kept = 0;
    }
    *out = in & pass & ~let_go;
    return true;
}

// The player whose view shows, in the session as it is now (null: they left, or no session).
const CoopLobby::PlayerSeen* ShownPlayer(const CoopLobby::Seen& seen) {
    if (!seen.connected) return nullptr;
    for (const CoopLobby::PlayerSeen& p : seen.players) {
        if (p.number == g_player.load()) return &p;
    }
    return nullptr;
}

// What the rows say now (co-op's host status and the Lobby's room, its players). No lock of ours held: they take
// their own.
SessionView ViewNow() {
    HosCoopStatus st{};
    st.size = sizeof st;
    CoopHookshot::HostMenu().Status(&st);
    SessionView v;
    v.s.menu_list = g_menu_list.load();
    v.s.by_launcher = CoopPause::ByLauncher();
    v.s.failed = st.state == HOS_COOP_FAILED;
    // (still starting: a host's rows already, not a guest's "Leave" for a moment)
    v.s.hosting = st.state == HOS_COOP_HOSTING || (st.state == HOS_COOP_STARTING && CoopPause::HostStarted());
    v.s.in_one = (st.state != HOS_COOP_IDLE && st.state != HOS_COOP_FAILED) || CoopSave::SessionLive();
    v.connecting = st.state == HOS_COOP_STARTING || st.state == HOS_COOP_JOINING || st.state == HOS_COOP_WAIT_HOST;
    std::string room = st.relay_room[0] != 0 ? st.relay_room : st.relay_code[0] != 0 ? st.relay_code : "";
    if (const auto at = room.find('@'); at != std::string::npos) room.resize(at);   // (the name friends type first)
    v.room = room;
    v.s.code = v.s.hosting && (!room.empty() || st.invite[0] != 0);
    v.s.invite = v.s.hosting && room.empty() && st.invite[0] != 0;
    v.s.wait_host = st.state == HOS_COOP_WAIT_HOST;
    v.s.can_resync = !v.s.hosting && CoopSave::CanResync();
    // (a guest in: co-op's status line is the join's old "connecting through it", left on the details list as three
    // lines of text; only while joining, waiting or failed it says something)
    const bool guest_in = v.s.in_one && !v.s.hosting && st.state == HOS_COOP_CONNECTED;
    if (!guest_in) v.why = std::string(st.message, strnlen(st.message, sizeof st.message));
    v.problem = st.problem;
    v.port_open = v.s.hosting && st.upnp_open != 0;
    v.port = v.s.hosting ? st.port : 0;
    v.note = CoopPause::PageNote();
    {   // (row 223: the key items, page 2 of the details list)
        v.tally_ok = CoopHookshot::KeyItemTallyNow(v.tally);
        v.detail_page = g_detail_page.load();
    }
    // (the folder named first: TitleOf returns its own static title, but gcc 13 -Wdangling-reference cannot tell that
    // from a reference into the temporary path)
    const std::filesystem::path game_dir = CoopRuntime::GameDir();
    if (const std::string& title = CoopWindowBrand::TitleOf(game_dir); title != CoopWindowBrand::kTitle) {
        v.version = title;   // the kit's release (0.11.6), as the title bar
    }
    const CoopLobby::Seen seen = CoopLobby::Now();
    if (!v.s.hosting && !seen.refused.empty()) {   // (turned away: co-op's menu says "Press Leave, then join again")
        v.turned_away = CoopTitleMenu::ShortReason(seen.refused);
        v.banned = seen.banned;
        v.link_loop = seen.link_loop;
        if (v.s.by_launcher) v.turned_next = seen.refused_next;
    } else if (CoopTitleMenu::ShownState(st.state, v.s.hosting, seen.connected) == HOS_COOP_JOINING) {
        // (told to connect, not yet taken in: still joining, as co-op's menu and the Lobby tab say; a host's approval
        // can take a while. A run showed "In a session" while the host had not let this game in yet)
        v.connecting = true;
    }
    v.players = seen.connected ? static_cast<int>(seen.players.size()) : 0;
    v.s.listed = v.players;
    v.s.page = g_players_page.load();
    if (seen.connected) {
        for (const CoopLobby::PlayerSeen& p : seen.players) {
            if (p.self && v.s.self < 0) v.s.self = static_cast<int>(&p - seen.players.data());
            if (p.host && !p.self) v.host_name = p.name;
        }
    }
    if (const CoopLobby::PlayerSeen* p = ShownPlayer(seen)) {
        v.s.player = p->self ? 1 : 2;
        v.player_name = p->name;
        v.own_mutes = p->own_mutes;
        v.host_mutes = p->host_mutes;
    }
    // (row 339b: the Host and Join views show the status card too, with these settings on it: DetailLines)
    if (!v.s.in_one && !v.s.by_launcher) {
        v.room_name = CoopPause::RoomName();
        v.s.list_room = CoopPause::ListRoom();
        v.s.auto_rejoin = CoopPause::AutoRejoin();
        v.s.rejoining = CoopPause::AutoRejoining();   // (a drop is tried again with the setting off too: reconnect)
    }
    {   // (the details list: the host's password on the status card)
        v.s.has_password = v.s.hosting && st.password[0] != 0;
        v.s.password_shown = v.s.has_password && g_show_password.load();
        if (v.s.password_shown) v.host_password.assign(st.password, strnlen(st.password, sizeof st.password));
    }
    {
        std::lock_guard lock(g_mutex);   // (the page's typing: the list's rows are its keys while a field is typed into)
        if (const int t = g_page.Typing(); t >= 0) {
            v.typing_lines = TypingLines(t, g_page.Field(t), g_page.TypingRows(), g_page.TypingKey(),
                                         g_page.TypingColumn(), g_page.TypingCaps());
            v.typing_key = g_page.TypingKey();
        } else if (!g_menu_typing_lines.empty()) {   // (co-op's menu types into its row: Settings and look)
            v.typing_lines = g_menu_typing_lines;
            v.typing_key = g_menu_key + g_menu_keys_skip;   // (the keys' lines start under the history's)
        }
    }
    if (v.s.hosting) v.asking = CoopLobby::Asking();
    v.s.asking = !v.asking.empty();
    return v;
}

// The rows' live texts while our page shows: at most every 250 ms (asked before co-op's status and the Lobby are read,
// so they are not copied every frame), at once for a new opening of the pages; a pane only when its words changed.
std::atomic<bool> g_live_poke{false};   // a field changed: the rows are due at their next update

// (the - page's list panes, Pa_List_00..07: kListRows, and the eighth, Pa_List_07: kMenuMost a page)
constexpr int kLinePanes = kMenuMost + 1;

// A part's animation by its path from `layout` (kAnimFind), 0 when it is not there.
std::uint64_t FindPartAnim(void* ctx, std::uint64_t layout, const std::string& path) {
    const std::uint64_t name = g_api->scratch(ctx, path.c_str(), path.size() + 1);
    std::uint64_t anim = 0;
    if (name == 0 || !Call(ctx, kAnimFind, layout, name, 0, 0, 0, &anim)) return 0;
    return anim;
}

// An animation found (FindPartAnim) stopped at its first frame or its last; nullptr when done, else why not.
const char* StopAnimAt(void* ctx, std::uint64_t anim, bool last) {
    if (anim == 0) return "not found";
    float frame = 0.0f;
    if (last) {
        const std::uint64_t player = Read<std::uint64_t>(anim + kAnimPlayer);
        std::uint64_t end = 0;
        if (player == 0 || !Call(ctx, kAnimLastFrame, player, 0, 0, 0, 0, &end)) return "no last frame";
        frame = static_cast<float>(static_cast<std::int32_t>(end));
    }
    HosCoopCall k{};
    k.function = CoopRuntime::MainBase() + kAnimStopAt;
    k.x[0] = anim;
    k.s0 = frame;
    std::uint64_t r = 0;
    return g_api->call(ctx, &k, &r) ? nullptr : "not stopped";
}

// One row's or list line's focus frame on a page of ours (player report 276): the game's own frame W_Select_00 (and the
// row's N_Cursor_00), shown and hidden by the button's Select animation (lane R1 20261121-085053: the pane alone made
// visible drew nothing), found once per opening. SetFrame puts it from the page's one cursor (CoopPauseTab::CursorAt) at
// every update: the panes' shown bits each time (the part's own animations may set them back), the animation when it
// changes, when it could not be stopped, and at once when the game's controller played Select / UnSelect on a copy of
// its button (W_Select_00's shown bit not ours at the update: native-tabs P5, A6). It used to be stopped again every
// 250 ms whatever happened, so a frame the game lit under the mouse (a heading, an empty pane) showed until the next
// stop and went again: it flashed.
struct FocusFrame {
    std::uint64_t select = 0, cursor = 0;   // W_Select_00, N_Cursor_00 (0: not in the part)
    std::uint64_t anim = 0;                 // the part's Select animation (0: not found; the panes alone then)
    bool select_own = false, cursor_own = false;   // W_Select_00, N_Cursor_00 shown at the opening (AllOwn)
    int set = -1;                           // the animation as last stopped: 1 its last frame, 0 its first, -1 not set
};

// `part` the part layout holding the button `name`; `layout` and `anim_path` its Select animation's.
FocusFrame LookFrame(void* ctx, std::uint64_t part, const char* name, std::uint64_t layout, const std::string& anim_path) {
    FocusFrame f;
    const std::uint64_t inner = PartLayout(part, name);
    if (inner == 0) return f;
    f.select = PaneIn(ctx, inner, "W_Select_00");
    f.cursor = PaneIn(ctx, inner, "N_Cursor_00");
    f.select_own = f.select != 0 && (Read<std::uint32_t>(f.select + 0xa8) & 1u) != 0;
    f.cursor_own = f.cursor != 0 && (Read<std::uint32_t>(f.cursor + 0xa8) & 1u) != 0;
    f.anim = layout != 0 ? FindPartAnim(ctx, layout, anim_path) : 0;
    return f;
}

// The frame shown (`on`) or not; `again` the animation stopped again even if unchanged. nullptr when done, else why not.
const char* SetFrame(void* ctx, FocusFrame& f, bool on, bool again) {
    // (the game played the part's Select / UnSelect since the last update: its frame's shown bit is not ours)
    if (f.select != 0 && ((Read<std::uint32_t>(f.select + 0xa8) & 1u) != 0) != on) again = true;
    if (f.select != 0) SetVisible(ctx, f.select, on);
    if (f.cursor != 0) SetVisible(ctx, f.cursor, on);
    if (f.anim == 0 || (f.set == (on ? 1 : 0) && !again)) return nullptr;
    const char* why = StopAnimAt(ctx, f.anim, on);
    f.set = why == nullptr ? (on ? 1 : 0) : -1;   // (not stopped: tried again at the next update)
    return why;
}

// Whether the layout showed every found frame's W_Select_00 (or N_Cursor_00) at the opening (GivenBackShown's all_own).
template <std::size_t N>
bool AllOwn(const std::array<FocusFrame, N>& frames, bool cursor) {
    bool any = false;
    for (const FocusFrame& q : frames) {
        if ((cursor ? q.cursor : q.select) == 0) continue;
        if (!(cursor ? q.cursor_own : q.select_own)) return false;
        any = true;
    }
    return any;
}

std::atomic<std::uint64_t> g_key_end_ms{0};   // when the PC's Enter or Esc last ended the page's typing
bool g_typing_seen = false;          // (the page typed at the last pad read; when typing last ended. g_mutex)
std::uint64_t g_typing_end_ms = 0;
// Back to the title (ToTitle): its phase (0 none; 1 the pause menu to System and its cursor to Title Screen; 2 Title
// Screen pressed, the question awaited; 3 the question answered), its times and steps: the rules in ToTitleDrive
// (coop_pause_tab.h). Its times are the game's clock (CoopGameClock: it runs only while the game runs its frames, so a
// held or stalled game does not use the waits up).
ToTitleDrive g_drive;
std::uint64_t g_tap = 0, g_tap_until = 0, g_tap_next = 0;   // (a button held for a tap, then let go; g_mutex)
// The last time the screen update saw System's question (UISystemWindowScreen) up (NowMs; rows 860 890's gate, OnPad).
std::atomic<std::uint64_t> g_system_window_ms{0};
std::atomic<int> g_question_focus{0};   // fix-title-stuck-black-0144: the question's focused button (1 yes, 2 other, 0 not read)
std::atomic<std::uint64_t> g_pages_seen_ms{0};
std::atomic<std::uint64_t> g_pages_seen_game_ms{0};   // (the same, on the game's clock: ToTitle)
std::atomic<std::uint64_t> g_pages_seen_present{0};   // (the same, at which present: CoopFresh::Presents, PagesUpFrom)
std::atomic<int> g_pages_seen_state{-1}, g_pages_seen_page{-1};
std::atomic<std::uint64_t> g_test_tab_in{0}, g_test_tab_out{0};   // (the last pad with buttons, in and out: TestState)
// The pages' panes, looked up once per opening (`calls`: ctx may call(); else looked up at a later update).
void LookPages(void* ctx, bool calls, const Facts& f, std::uint64_t gen) {
    g_pages_play_gen = CoopNativeUi::PlayUiGeneration();   // (in the pages' own update: f.screen is live now)
    if (gen != g_pages_gen) {
        g_pages_gen = gen, g_pages_screen = f.screen, g_pages_looked = false, g_pages_ok = false;
        g_system_pane = 0;
        g_settings_button = 0, g_settings_button_shown = -1, g_sys_buttons = {};
        g_settings_name.clear(), g_sys_others.clear();
    }
    if (g_pages_looked || !calls || f.layout == 0) return;
    g_pages_looked = true;
    g_system_pane = FindOwnPane(ctx, f.layout, "Pa_System_00");
    // (0.11.9, the owner: one home per thing: co-op's pages are the - menu's tabs, so the + menu has no Multiplayer
    // page and System no Multiplayer or Customize Link button; Longshot Settings is System's one page of ours)
    g_pages_ok = IsPart(g_system_pane);
    // System's button of ours, and System's own buttons with their heights
    {
        std::uint64_t table = 0;
        Call(ctx, kPaneTable, f.layout + 0x40, 0, 0, 0, 0, &table);
        const auto button = [&](const char* page, const char* name) {
            const std::uint64_t b = PaneIn(ctx, PartLayout(table, page), name);
            return IsPart(b) ? b : 0;
        };
        std::array<std::uint64_t, kOwnButtonNames> own{};
        std::array<bool, kOwnButtonNames> have{};
        const auto own_name = [](int n) { return "Pa_Button_0" + std::to_string(n); };
        for (int i = 0; i < kOwnButtonNames; ++i) {
            const std::size_t k = static_cast<std::size_t>(i);
            own[k] = button("Pa_System_00", own_name(kOwnButtonFirst + i).c_str());
            have[k] = own[k] != 0;
        }
        const int ours = OurSystemButton(button("Pa_System_00", "Pa_CoopHelp_00") != 0, have);
        g_settings_button = 0, g_settings_name.clear(), g_sys_others.clear();
        for (int i = 0; i < kOwnButtonNames; ++i) {
            const std::uint64_t b = own[static_cast<std::size_t>(i)];
            if (b == 0) continue;
            if (kOwnButtonFirst + i == ours) g_settings_button = b, g_settings_name = own_name(ours);
            else g_sys_others.emplace_back(b, Read<float>(b + kPaneOwnY));
        }
        for (int r = 0; r < kRows; ++r) {
            char name[16];
            std::snprintf(name, sizeof name, "Pa_Button_%02d", r);
            const std::size_t k = static_cast<std::size_t>(r);
            g_sys_buttons[k] = button("Pa_System_00", name);
            g_sys_rest_y[k] = g_sys_buttons[k] != 0 ? Read<float>(g_sys_buttons[k] + kPaneOwnY) : 0.0f;
        }
        g_settings_button_shown = -1;
        LOG_INFO(Core, "coop: pause tab: System's button of ours: Longshot Settings ({}) {:#x}{}; other mods' buttons there: {}",
                 g_settings_name.empty() ? "none" : g_settings_name, g_settings_button,
                 g_settings_button != 0 ? "" : " (not in the System page the game reads: build the pack again)",
                 g_sys_others.size());
    }
    g_pages_layout = f.layout;
    LOG_INFO(Core, "coop: pause tab: the pages' panes: Pa_System_00 {:#x}{}", g_system_pane, g_pages_ok ? "" : " (no System page: Longshot Settings stays off)");
    if (g_pages_ok) {
        // The rows say what they do only through the live texts (the pack's Coop_Live_NN): a pack without them would
        // show its fixed words over rows that do other things, so the page stays off then, as without its panes.
        std::lock_guard lock(g_live_mutex);
        if (!LiveLookup(ctx, 0, gen) && g_live[0].bad) {
            g_pages_ok = false;
            LOG_INFO(Core, "coop: pause tab: the pack has no live texts (Coop_Live_00): Longshot Settings stays off "
                           "(build the puppet pack again)");
        }
    }
}

void PlacePane(void* ctx, std::uint64_t pane, float x) {
    if (Read<float>(pane + 0x6c) == x) return;
    CoopRuntime::Write(pane + 0x6c, &x, sizeof x);
    Call(ctx, kPaneMoved, pane);   // (its matrices made again, as the game's own place setter ends)
}

// --- Settings and look: the pause menu's own Link on the page ---
// The pause menu draws a 3D model of its own (its "pouch actor": Link on Equipment, an item on Collection and Items,
// none on System) through the menu's 3D camera. The menu manager's object (+0x4e8) keeps the models in slots (+0x28,
// 0x20 each: a link to the actor, +0x10 its holder, +0x18 its id) and its display type at +0x228, which each page sets
// with f_80e01af0(object, type) (the page graph's SeqOneShotSetPouchActorDisplayType): 0 Equipment (slot 0, Link shown),
// 1 Collection and Items, 4 System. Read from main and tried in a run (2026-11-20): asked for 0 on System, Link stands
// on our page, his colours as painted (CoopLook's preview). While Customize Link shows, the module asks for 0, stands
// him on the right (the actor's place +0x31c, and +0x358 the place asked of an actor with no body, as the puppets'),
// turns him with the right stick (his back for a shield's part), and puts him back as he was when it goes; on System
// it asks for System's 4 again (another page has set its own by then).
constexpr std::uint64_t kPouchObject = 0x4e8, kPouchType = 0x228, kSetPouchType = 0xde1af0;
constexpr int kPouchEquipment = 0, kPouchSystem = 4;
constexpr std::uint64_t kPouchSlots = 0x28, kPouchSlotHolder = 0x10, kPouchSlotId = 0x18;
constexpr std::uint64_t kHolderActor = 0x40, kHolderId = 0x48;
constexpr std::uint64_t kActorPos = 0x31c, kActorRot = 0x328, kActorPosAsk = 0x358, kActorRotAsk = 0x364;
// His place on the right of the list (the menu's 3D units: x right, z toward the camera), set with a tester in a run
// (2026-11-20): the Equipment page has him at about (0.08, -0.2, 0.02); x 2.30 stands him in the middle of the space
// right of the moved list, z -1.3 a step back (about 5% smaller). Not lower and not further back: the menu's scene
// has a floor at his feet that hides what goes under it (lowered by 0.13 his soles went; at z -1.7 his boots, at
// -2.2 his legs to the knee).
constexpr float kModelX = 2.30f, kModelZ = -1.3f, kModelDropY = 0.0f;
// Child Link: the game stands him higher on Equipment (y about 0.30, adult about -0.2) and its camera is closer, so the
// adult's place is outside the picture (a tester's child save, 2026-11-20: no Link at all). His own, set with a tester.
constexpr float kChildModelX = 1.25f, kChildModelZ = -0.35f;
constexpr float kChildFromY = 0.05f;   // (his place's y on Equipment above this: child Link)
std::atomic<bool> g_model_test{false};   // model.now set the place (a test run's): it holds for either Link
// (a test run's own: model.now in the game's folder, "x drop z", read with LICHII_COOP_TEST_STATE=1: TestPouch)
std::atomic<float> g_model_x{kModelX}, g_model_drop{kModelDropY}, g_model_z{kModelZ};
constexpr float kModelTurnPerMs = 0.0035f;   // (the right stick at its end: a turn in about 1.8 s)
constexpr float kModelDragTurn = 0.0045f;    // (the mouse dragged across him: a turn per layout unit, ~1400 a turn)
struct MenuModelState {
    bool on = false;
    bool saved = false;          // his place and turn as they were, kept to put back
    std::uint64_t actor = 0;
    float pos[3] = {}, rot[9] = {};
    float yaw0 = 0, yaw = 0;     // his own turn when shown, and ours on top of it
    bool turned = false;         // the player turned him (the stick, the mouse): he stays so until another part's side
    bool back_was = false;
    std::uint64_t last_ms = 0;
    int type_was = -1;
    std::uint64_t shown_ms = 0;  // when shown: what the menu holds is logged once a second later (Said)
    bool said = false;
    int slot = 0;                // the slot whose actor is moved (0, Link's on Equipment; another when 0 is empty)
};
MenuModelState g_model;                 // (the pages' update: g_mutex)
std::atomic<float> g_model_spin{0.0f};  // the right stick's x (-1 .. 1), OnPad's
std::atomic<bool> g_model_back{false};  // a shield's part picked: his back to the camera
std::atomic<float> g_model_drag{0.0f};  // the mouse's turn since the last update (radians), OnPad's

std::uint64_t PouchActor(std::uint64_t obj, int slot) {
    const std::uint64_t at = obj + kPouchSlots + static_cast<std::uint64_t>(slot) * 0x20;
    const std::uint64_t holder = Read<std::uint64_t>(at + kPouchSlotHolder);
    if (holder == 0 || Read<std::uint32_t>(holder + kHolderId) != Read<std::uint32_t>(at + kPouchSlotId)) return 0;
    return Read<std::uint64_t>(holder + kHolderActor);
}

void PutModel(std::uint64_t actor, const float pos[3], const float rot[9]) {
    CoopRuntime::Write(actor + kActorPos, pos, 3 * sizeof(float));
    CoopRuntime::Write(actor + kActorPosAsk, pos, 3 * sizeof(float));
    CoopRuntime::Write(actor + kActorRot, rot, 9 * sizeof(float));
    CoopRuntime::Write(actor + kActorRotAsk, rot, 9 * sizeof(float));
}

void MenuModel(void* ctx, const Facts& f, bool want) {
    // (row 207: with Character Select, never the menu's Link model forced here: its code patches that model's making
    // for its own pages, and Customize is in its screen)
    want = want && !CoopCharColours::ModPresent();
    const std::uint64_t base = CoopRuntime::MainBase();
    const std::uint64_t manager = Read<std::uint64_t>(base + kMenuManager);
    const std::uint64_t obj = manager != 0 ? Read<std::uint64_t>(manager + kPouchObject) : 0;
    if (obj == 0) {
        g_model = MenuModelState{};
        return;
    }
    const std::uint64_t now = NowMs();
    if (want && !g_model.on) {
        g_model.type_was = Read<std::int32_t>(obj + kPouchType);
        Call(ctx, kSetPouchType, obj, kPouchEquipment);
        g_model.on = true, g_model.saved = false, g_model.yaw = 0, g_model.last_ms = now, g_model.shown_ms = now;
        LOG_INFO(Core, "coop: pause tab: settings and look: the menu's Link shown on the page (its display type was {})",
                 g_model.type_was);
    }
    if (!g_model.on) return;
    // (a tester's 4K game, 2026-11-20: Link not seen on the page though asked for; what the menu holds, said once)
    if (!g_model.said && now - g_model.shown_ms > 1000) {
        g_model.said = true;
        std::string held;
        for (int slot = 0; slot < 4; ++slot) {
            const std::uint64_t a = PouchActor(obj, slot);
            float at[3] = {};
            if (a != 0) CoopRuntime::Read(a + kActorPos, at, sizeof at);
            held += fmt::format("{}slot {}: {}", slot ? ", " : "", slot,
                                a == 0 ? std::string("none") : fmt::format("an actor at ({:.2f}, {:.2f}, {:.2f})", at[0], at[1], at[2]));
        }
        LOG_INFO(Core, "coop: pause tab: settings and look: the menu's model ({} Link): display type {}, {}; moved: slot {}",
                 !g_model.saved ? "no" : g_model.pos[1] > kChildFromY ? "child" : "adult",
                 Read<std::int32_t>(obj + kPouchType), held, g_model.slot);
    }
    std::uint64_t actor = PouchActor(obj, g_model.slot);
    if (actor == 0 && !g_model.saved) {   // (slot 0 empty: the first slot that has an actor)
        for (int slot = 1; slot < 4 && actor == 0; ++slot) {
            if ((actor = PouchActor(obj, slot)) != 0) g_model.slot = slot;
        }
    }
    if (!want) {
        if (g_model.saved && actor != 0 && actor == g_model.actor) PutModel(actor, g_model.pos, g_model.rot);
        if (f.page == kSystemPage && Read<std::int32_t>(obj + kPouchType) == kPouchEquipment) {
            Call(ctx, kSetPouchType, obj, kPouchSystem);   // (still System's page: none, as it has)
        }
        LOG_INFO(Core, "coop: pause tab: settings and look: the menu's Link put back ({})",
                 f.page == kSystemPage ? "System again" : "another page");
        g_model = MenuModelState{};
        return;
    }
    if (actor == 0) return;
    if (!g_model.saved || actor != g_model.actor) {
        CoopRuntime::Read(actor + kActorPos, g_model.pos, sizeof g_model.pos);
        CoopRuntime::Read(actor + kActorRot, g_model.rot, sizeof g_model.rot);
        g_model.actor = actor, g_model.saved = true;
        g_model.yaw0 = std::atan2(g_model.rot[2], g_model.rot[0]);   // (rows of 3: a turn about y is [c 0 s; 0 1 0; -s 0 c])
    }
    const float dt = static_cast<float>(std::min<std::uint64_t>(now - g_model.last_ms, 100));
    g_model.last_ms = now;
    const float spin = g_model_spin.load(), drag = g_model_drag.exchange(0.0f);
    const bool back = g_model_back.load();
    if (back != g_model.back_was) g_model.back_was = back, g_model.turned = false;   // (another part's side: turned to it)
    if (std::abs(spin) > 0.25f || drag != 0.0f) {
        g_model.yaw += (std::abs(spin) > 0.25f ? spin * kModelTurnPerMs * dt : 0.0f) + drag;
        g_model.turned = true;   // (the player's turn stays: no turning back by itself)
    } else if (!g_model.turned) {
        // (his face, or his back for a shield's part, turned to by itself)
        const float pi = 3.14159265f;
        const float target = back ? pi : 0.0f;
        const float d = std::remainder(target - g_model.yaw, 2.0f * pi);
        g_model.yaw += d * std::min(1.0f, 0.008f * dt);
    }
    const float a = g_model.yaw0 + g_model.yaw, c = std::cos(a), s = std::sin(a);
    const float rot[9] = {c, 0, s, 0, 1, 0, -s, 0, c};
    const bool child = !g_model_test.load() && g_model.pos[1] > kChildFromY;
    const float pos[3] = {child ? kChildModelX : g_model_x.load(), g_model.pos[1] + g_model_drop.load(),
                          child ? kChildModelZ : g_model_z.load()};
    PutModel(actor, pos, rot);
}

// The pages screen's one shown button the game's cursor is on (CursorOnState: the focus on it or coming to it; never
// the one it is leaving), by its name ("" none, or more than one): System's Longshot Settings button (g_settings_name) is
// not a row RowOfButton knows. (Player report 261: the one the focus left a moment ago counted too.)
std::string FocusedShownNameOn(std::uint64_t pages) {
    if (pages == 0) return {};
    const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
    std::string name;
    int found = 0;
    for (const std::uint64_t b : CoopModScreens::Buttons(read, pages)) {
        const std::uint8_t state = CoopModScreens::FocusState(read, b);
        if (!CursorOnState(state) || !CoopModScreens::HitBox(read, b)) continue;
        name = CoopModScreens::ButtonName(read, b);
        ++found;
    }
    return found == 1 ? name : std::string();
}
std::string FocusedShownName() { return FocusedShownNameOn(g_pages_screen); }

// Which of System's buttons of ours the game's cursor is on (1 Longshot Settings, -1 one of the game's own or none): SystemButtonOf over every shown button of the page, the game's own too, so an A on
// Title Screen just after the cursor left Longshot Settings is Title Screen's (player report 261: it opened our old
// Longshot Settings page). Two at the cursor while the focus moves (Longshot's mouse moved it just before its click's
// A): the one under the mouse, else the one the focus comes to; an A on ours that went to the game left the menu stuck
// open (a test run 2026-11-20). g_mutex.
int OurSystemButtonFocused() {
    const std::uint64_t pages = g_pages_screen;
    if (pages == 0) return -1;
    const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
    std::vector<SystemButtonSeen> seen;
    for (const std::uint64_t b : CoopModScreens::Buttons(read, pages)) {
        const std::uint8_t state = CoopModScreens::FocusState(read, b);
        const auto box = CoopModScreens::HitBox(read, b);
        if (state == 0 || (state & 0xfe) == 4 || !box) continue;
        const std::string name = CoopModScreens::ButtonName(read, b);
        int ours = -1;
        if (!g_settings_name.empty() && name == g_settings_name && g_page.SettingsUsable()) ours = 1;
        seen.push_back({ours, state, box->x0, box->y0, box->x1, box->y1});
    }
    float x = 0, y = 0;
    bool held = false;
    std::optional<std::pair<float, float>> mouse;
    if (LayoutCursor(&x, &y, &held)) mouse = std::make_pair(x, y);
    return SystemButtonOf(seen, mouse);
}

// System's button of ours at each update of the pages: Longshot Settings shown while it can be used (player report 261:
// it opens Longshot's own menu), System's lower buttons placed around it (Options, Special Actions, Longshot Settings,
// Title Screen). g_mutex.
void PlacePaneY(void* ctx, std::uint64_t pane, float y) {
    if (pane == 0 || Read<float>(pane + kPaneOwnY) == y) return;
    CoopRuntime::Write(pane + kPaneOwnY, &y, sizeof y);
    Call(ctx, kPaneMoved, pane);
}
// System's lower buttons in order, ours among them (`ours`: Longshot Settings shown); or all at their own places.
void PlaceSystemButtons(void* ctx, bool ours) {
    if (g_sys_buttons[2] == 0 || g_sys_buttons[3] == 0 || g_sys_buttons[4] == 0) return;
    if (!ours) {
        for (int r = 2; r < kRows; ++r) PlacePaneY(ctx, g_sys_buttons[static_cast<std::size_t>(r)], g_sys_rest_y[static_cast<std::size_t>(r)]);
        for (const auto& [b, y] : g_sys_others) PlacePaneY(ctx, b, y);
        return;
    }
    // (another mod's buttons, a seed's Save Warp, stay under Title Screen, where they were made)
    std::vector<std::uint64_t> order{g_sys_buttons[2], g_sys_buttons[3], g_settings_button, g_sys_buttons[4]};
    for (const auto& other : g_sys_others) order.push_back(other.first);
    const float top = g_sys_rest_y[2];
    const float step = SystemRowStep(top, g_sys_rest_y[2] - g_sys_rest_y[3], static_cast<int>(order.size()));
    for (std::size_t i = 0; i < order.size(); ++i) PlacePaneY(ctx, order[i], top - step * static_cast<float>(i));
}
void SystemButtons(void* ctx) {
    const int want = g_page.SettingsUsable() && g_settings_button != 0 ? 2 : 0;
    if (want == g_settings_button_shown) return;
    if (g_settings_button != 0) SetVisible(ctx, g_settings_button, want != 0);
    PlaceSystemButtons(ctx, want != 0);
    g_settings_button_shown = want;
    LOG_INFO(Core, "coop: pause tab: System's button of ours: Longshot Settings {}", want != 0 ? "shown" : "hidden");
}

// A screen's own menu sound for one of our acts (CoopMenuNav::kSound*), on an update (CoopModsRuntime::ScreenSound: the
// screen's sound user's search, then kScreenSound). Row 424: each screen's user knows only its own names
// (CoopMenuNav::SoundOn, the sound link file's table), so the act becomes that screen's name, and an act the screen
// has none for asks nothing (the game's own page is silent there too).
// It says what it did: kNoCall (no game call ran, so nothing played) lets the caller keep the sound for its next update.
CoopModScreens::Sound PlaySound(void* ctx, std::uint64_t screen, CoopMenuNav::SoundScreen where, const char* act) {
    const char* name = CoopMenuNav::SoundOn(where, act);
    const char* on = where == CoopMenuNav::SoundScreen::kStrip ? "the tab strip" : "the + pages";
    // (each act's first play on a screen, and each change of what it did, said once)
    static std::mutex said_mutex;
    static std::vector<std::pair<std::string, int>> said;
    const int got = name == nullptr ? -1 : static_cast<int>(CoopModsRuntime::ScreenSound(g_api, ctx, screen, name));
    const std::string key = std::string(on) + ":" + act;
    std::lock_guard lock(said_mutex);
    auto it = std::find_if(said.begin(), said.end(), [&](const auto& s) { return s.first == key; });
    const auto result = name == nullptr ? CoopModScreens::Sound::kUnknown : static_cast<CoopModScreens::Sound>(got);
    if (it != said.end() && it->second == got) return result;
    if (it == said.end()) said.emplace_back(key, got);
    else it->second = got;
    if (name == nullptr) {
        LOG_INFO(Core, "coop: pause tab: the menu sound for {} on {}: none (its sound user has no such sound)", act, on);
    } else {
        LOG_INFO(Core, "coop: pause tab: the menu sound {} ({}) on {} {}{}", name, act, on,
                 CoopModScreens::SoundSaid(static_cast<CoopModScreens::Sound>(got)),
                 result == CoopModScreens::Sound::kNoCall ? " (kept for the next update)" : "");
    }
    return result;
}

// The + pages' screen for a sound asked from the strip's update (the - menu's own page: its moves and choices; the
// strip's user knows only its tabs, the + pages' user knows button_on and button_decide, CoopMenuNav::SoundOn).
// PlusMenu_00 is Resident: the screen last seen, while live (CoopNativeUi::ScreenLive) with its layout; else 0 (no
// sound user: nothing asked, said once).
// Row 777: before the + pages have updated once this run (a - menu opened first after a load), or after a load made a
// new PlusMenu_00, the screen last seen is 0 or gone; the game's UI manager still holds the Resident PlusMenu_00, so the
// sound goes to that one (CoopNativeUi::ScreenByVtable, by its UIPlusMenuScreen vtable) instead of nowhere.
class ReadOnlyGame final : public CoopNativeUi::Game {
public:
    bool Read(std::uint64_t address, void* out, std::size_t size) override { return CoopRuntime::Read(address, out, size); }
    bool Write(std::uint64_t, const void*, std::size_t) override { return false; }
    std::optional<std::uint64_t> Call(std::uint64_t, const std::array<std::uint64_t, 5>&) override { return std::nullopt; }
    std::uint64_t Main() const override { return CoopRuntime::MainBase(); }
};

std::uint64_t PagesSoundScreen() {
    // (kept over a load or the title it may be freed, its old layout word still readable: the manager's list then)
    if (g_pages_screen != 0 && g_pages_play_gen == CoopNativeUi::PlayUiGeneration() &&
        CoopNativeUi::ScreenLive(g_pages_screen) &&
        Read<std::uint64_t>(g_pages_screen + kScreenLayout) == g_pages_layout) {
        return g_pages_screen;
    }
    ReadOnlyGame game;
    return CoopNativeUi::ScreenByVtable(game, kPagesVtable);
}

// --- The - menu's tabs of ours (0.11.9): Multiplayer, Lobby, Mods, right of Map ---
// The pack's Pa_Category_04..06 (pause_menu.py add_tab, stored hidden; the strip counts its Pa_Category_%02d parts up
// to the first missing, so ours follow the game's four) found once per opening of the strip, with the game's tabs to
// place ours one game step apart after the - menu's last shown tab: slot 3 with Character Select's header (his code
// shows four - tabs: Characters, Key Items, Threads of Time, Map), else slot 2 (the game hides slot 3 there). g_mutex.
std::uint64_t g_strip_gen = 0;
bool g_strip_looked = false;
// F6 (coop_players_open.h): the last - menu opening looked up had no tabs of ours (F6's drawn list then); a later
// opening that has them clears it (LookStrip).
std::atomic<bool> g_players_no_tabs{false};
std::atomic<bool> g_players_to_main{false};   // the run is F1's (Multiplayer, main view), not F6's (Players)
// The page the F1 run ends on (a CoopPauseMenu::Page; -1 its main view): the play-test bridge's `menu open PAGE` in free
// play (OpenMultiplayerOn, C #145). Only F1's run reads it. Not g_players_page (the Players view's list page, :92).
std::atomic<int> g_run_page{-1};
// A page below a Settings and look row's page (G2b: Co-op settings' six groups, set-you .. set-game) that F1's run ends
// on: FollowMenu goes there natively once the row's page is open (CoopPause::NativeGo, as the row's own press would).
std::atomic<int> g_menu_go{-1};
std::array<std::uint64_t, 4> g_game_tabs{};
std::array<float, 4> g_game_tabs_x{};
std::array<std::uint64_t, 4> g_game_words{};   // each game tab's T_Text_00: its drawn width, for the log only (ShowGameNames)
std::array<std::uint64_t, kMinusTabs> g_minus_panes{}, g_minus_words{};
// Ours sit under the strip's root (the pack's), the game's under N_MenuChange_00: the two frames apart by how far ours
// were packed from where the game's step puts them (their own places read at the lookup against the fourth tab's).
float g_minus_frame_x = 0.0f, g_minus_frame_y = 0.0f;
bool g_minus_frame = false;
bool g_minus_ok = false, g_minus_shown = false;
// The strip's control guide (LookStrip; GuideProbe reads it).
constexpr int kGuideParts = 5;
struct GuidePart {
    std::uint64_t part = 0, icon = 0, words = 0;
};
std::array<GuidePart, kGuideParts> g_guide{};
bool g_guide_logged = false;
// Row 339b: the footer's "A Select" key on our - pages (the game's own guide said only "Back" there): the pack's
// Pa_CoopGuide_00 (pause_menu.py GUIDE_KEY), a copy of the strip's Pa_Guide_04 under the footer's alignment pane, which
// places it beside the game's keys; stored hidden. Its letter is the pack's label (the game's A, U+E040), its words the
// game's own Guide_Select. 0: not in this strip or a text not set (the game's guide alone, as 0.12.0: never shown
// empty). g_coop_guide_on: what it shows now (-1 not set since the lookup); g_coop_guide_texts: its texts set (at its
// first showing, as the - tabs' words: the strip's message file is the one the game reads then).
std::uint64_t g_coop_guide = 0, g_coop_guide_layout = 0;
int g_coop_guide_on = -1;
bool g_coop_guide_texts = false;
int g_coop_guide_frames = 0;   // strip updates it has been shown (CoopGuideFits judges it at kGuideCheckFrames)
constexpr const char* kCoopGuide = "Pa_CoopGuide_00";

void CoopGuideLookUp(void* ctx, std::uint64_t layout) {
    g_coop_guide = FindOwnPane(ctx, layout, kCoopGuide);
    g_coop_guide_layout = layout, g_coop_guide_on = -1, g_coop_guide_texts = false, g_coop_guide_frames = 0;
    if (g_coop_guide == 0) {
        LOG_INFO(Core, "coop: pause tab: no footer A key in this strip (an older pack): the game's guide alone");
        return;
    }
    SetVisible(ctx, g_coop_guide, false);   // (a strip opened again on the same layout: hidden until ours is lit)
    g_coop_guide_on = 0;
}

// Shown while one of our tabs is lit (CoopPauseTab::MinusGuideKeyShown); only a change is written. Its letter and
// words are set before it first shows; when either is not set it stays hidden for this strip (said once).
// Whether the game laid our shown key clear of its own shown keys ("Back"; CoopPauseTab::FooterKeysClash): each
// shown Pa_Guide_00..04's global matrix against ours and our size. False, with the reason logged, on a clash or a read
// that failed.
bool CoopGuideFits() {
    float m[12] = {};
    const float w = Read<float>(g_coop_guide + 0x58), h = Read<float>(g_coop_guide + 0x5c);
    if (!CoopRuntime::Read(g_coop_guide + 0x28, m, sizeof m)) {
        LOG_INFO(Core, "coop: pause tab: footer A key: its place not readable: hidden, the game's guide alone");
        return false;
    }
    for (int i = 0; i < kGuideParts; ++i) {
        const std::uint64_t part = g_guide[static_cast<std::size_t>(i)].part;
        if (part == 0 || part == g_coop_guide || (Read<std::uint32_t>(part + 0xa8) & 1u) == 0) continue;
        float g[12] = {};
        const bool read = CoopRuntime::Read(part + 0x28, g, sizeof g);
        if (read && !FooterKeysClash(m, w, h, g)) continue;
        LOG_INFO(Core, "coop: pause tab: footer A key at ({:.0f}, {:.0f}) {:.0f} x {:.0f} on the game's guide {} at "
                       "({:.0f}, {:.0f}){}: hidden, the game's guide alone",
                 m[9], m[10], w, h, i, read ? g[9] : 0.0f, read ? g[10] : 0.0f, read ? "" : " (not readable)");
        return false;
    }
    LOG_INFO(Core, "coop: pause tab: footer A key at ({:.0f}, {:.0f}) {:.0f} x {:.0f}: clear of the game's keys", m[9],
             m[10], w, h);
    return true;
}

void CoopGuideShow(void* ctx, bool want) {
    if (g_coop_guide == 0) return;
    if (want && g_coop_guide_on == 1) {
        // (a few updates shown: where the game laid it, once per strip; on "Back" it goes for this strip)
        if (g_coop_guide_frames < kGuideCheckFrames && ++g_coop_guide_frames == kGuideCheckFrames && !CoopGuideFits()) {
            SetVisible(ctx, g_coop_guide, false);
            g_coop_guide = 0;
        }
        return;
    }
    if (g_coop_guide_on == (want ? 1 : 0)) return;
    if (want && !g_coop_guide_texts) {
        const std::string part = kCoopGuide;
        const auto icon = SetTextCount(ctx, g_coop_guide_layout, part + "/T_Icon_00", "LayoutMsg/MenuOverlay_00",
                                       part + "-T_Icon_00");
        const auto words = SetTextCount(ctx, g_coop_guide_layout, part + "/T_Guide_00", "LayoutMsg/MenuOverlay_00",
                                        "Guide_Select");
        const bool ok = icon.value_or(0) != 0 && words.value_or(0) != 0;
        LOG_INFO(Core, "coop: pause tab: footer A key {:#x}: letter {}, words {}: {}", g_coop_guide,
                 icon ? static_cast<long long>(*icon) : -1ll, words ? static_cast<long long>(*words) : -1ll,
                 ok ? "shown on our pages" : "texts not set, the game's guide alone");
        if (!ok) {
            g_coop_guide = 0;   // (never shown empty; stored hidden, and hidden at the lookup)
            return;
        }
        g_coop_guide_texts = true;
    }
    SetVisible(ctx, g_coop_guide, want);
    g_coop_guide_on = want ? 1 : 0;
}
// The game's tabs' names (N_MenuChangeTextIn_00 of Pa_Category_00..03: the pane the strip's "text in" fade shows), when
// this opening's strip was first seen open, and whether the names were named in the log (ShowGameNames).
std::array<std::uint64_t, 4> g_game_name_panes{};
std::uint64_t g_names_open_ms = 0;
bool g_names_logged = false;
float g_minus_page_x = 0.0f;   // Pa_CoopMinus_00's own x (LookMinusPage), the slide's offsets added to it
// The strip's L and R labels (T_BtnL_00, T_BtnR_00) and their own places; whether the row is laid out as ours now.
std::array<std::uint64_t, 2> g_strip_btns{};
std::array<float, 2> g_strip_btns_x{};
bool g_strip_moved = false;

void LookMinusPage(void* ctx, std::uint64_t layout, std::uint64_t gen);   // (below: the - menu's own page)
void ForgetCoopMenu(const char* why);   // (below: CoopMenu_00's page forgotten)
// Native mode (tabs-overhaul-01110 step 2, the pack's coop_menu.py): the strip has our tabs but no Pa_CoopMinus_00; our
// page is in co-op's own - menu screen CoopMenu_00 (Key Items' layout, opened and closed by the game's Map sequence),
// looked up and driven from that screen's own update (CoopMenuScreen), never from the strip's: the game frees its panes
// when it unloads the screen, whose update stops then.
bool g_minus_native = false;                     // (g_mutex) this strip opening's tabs are native (LookStrip)
std::atomic<bool> g_minus_native_now{false};     // (the same, for the other screens' updates)
std::atomic<std::uint64_t> g_strip_gen_now{0};   // the strip's opening (Page::Track), for CoopMenu_00's update
std::uint64_t g_coop_screen = 0, g_coop_layout = 0;   // (g_mutex) CoopMenu_00 as its page was looked up in
std::atomic<std::uint64_t> g_coop_open_ms{0}, g_coop_seen_ms{0};   // its page looked up, its last update (0: none)
std::atomic<std::uint64_t> g_coop_seen_present{0};   // (its last update's present, CoopFresh: a held game's kept)
std::atomic<std::uint32_t> g_minus_live_epoch{0};   // (each look-up: the page's texts set again, a new layout's panes)

void LookStrip(void* ctx, bool calls, const Facts& f, std::uint64_t gen) {
    if (gen != g_strip_gen) {
        g_strip_gen = gen, g_strip_looked = false;
        g_minus_screen = 0;   // (this opening's page: LookMinusPage or CoopMenu_00's opening sets it again; nit D2)
        g_game_tabs = {}, g_game_words = {}, g_minus_panes = {}, g_minus_words = {}, g_minus_ok = false,
        g_minus_shown = false;
        g_strip_btns = {}, g_strip_moved = false;
        g_game_name_panes = {}, g_names_open_ms = 0, g_names_logged = false;
        g_minus_native = false, g_minus_native_now = false;
        g_coop_guide = 0, g_coop_guide_layout = 0, g_coop_guide_on = -1, g_coop_guide_texts = false;
    }
    if (g_strip_looked || !calls || f.layout == 0) return;
    g_strip_looked = true;
    std::uint64_t table = 0;
    Call(ctx, kPaneTable, f.layout + 0x40, 0, 0, 0, 0, &table);
    for (int i = 0; i < 4; ++i) {
        char name[16];
        std::snprintf(name, sizeof name, "Pa_Category_%02d", i);
        const std::uint64_t tab = FindOwnPane(ctx, f.layout, name);
        if (IsPart(tab)) {
            g_game_tabs[static_cast<std::size_t>(i)] = tab;
            g_game_tabs_x[static_cast<std::size_t>(i)] = Read<float>(tab + 0x6c);
            const std::uint64_t part = PartLayout(table, name);
            g_game_words[static_cast<std::size_t>(i)] = PaneIn(ctx, part, "T_Text_00");
            g_game_name_panes[static_cast<std::size_t>(i)] = PaneIn(ctx, part, "N_MenuChangeTextIn_00");
        }
    }
    g_minus_ok = g_game_tabs[2] != 0;
    for (int i = 0; i < 2; ++i) {
        const std::uint64_t b = FindOwnPane(ctx, f.layout, i == 0 ? "T_BtnL_00" : "T_BtnR_00");
        g_strip_btns[static_cast<std::size_t>(i)] = b;
        if (b != 0) g_strip_btns_x[static_cast<std::size_t>(i)] = Read<float>(b + 0x6c);
    }
    // (the strip's control guide, Pa_Guide_00..04 = PaGuideKey_00: T_Icon_00 the button letter in External_00,
    // T_Guide_00 its words; menu-polish-01113's probe: how the game lays them out under our page, GuideProbe)
    for (int i = 0; i < kGuideParts; ++i) {
        char name[16];
        std::snprintf(name, sizeof name, "Pa_Guide_%02d", i);
        GuidePart& g = g_guide[static_cast<std::size_t>(i)];
        g.part = FindOwnPane(ctx, f.layout, name);
        const std::uint64_t part_layout = g.part != 0 ? PartLayout(table, name) : 0;
        g.icon = part_layout != 0 ? PaneIn(ctx, part_layout, "T_Icon_00") : 0;
        g.words = part_layout != 0 ? PaneIn(ctx, part_layout, "T_Guide_00") : 0;
    }
    g_guide_logged = false;
    CoopGuideLookUp(ctx, f.layout);
    for (int i = 0; i < kMinusTabs; ++i) {
        char name[16];
        std::snprintf(name, sizeof name, "Pa_Category_%02d", 4 + i);
        g_minus_panes[static_cast<std::size_t>(i)] = FindOwnPane(ctx, f.layout, name);
        g_minus_words[static_cast<std::size_t>(i)] = PaneIn(ctx, PartLayout(table, name), "N_MenuChangeTextIn_00");
        g_minus_ok = g_minus_ok && IsPart(g_minus_panes[static_cast<std::size_t>(i)]);
    }
    // (F6 and F1, and co-op's tabs in Longshot's F1 menu: whether this pack has our - tabs, known at any opening of the
    // pause menu (the strip is the + and the - menu's), not only after an F6 or F1 run: our tabs' parts are in the
    // strip's layout or not. Only when the game's own tabs were found: a failed lookup says nothing)
    if (g_game_tabs[2] != 0) {
        g_players_no_tabs = !g_minus_ok;
        // (a strip without them where the mods' order says they are there: the Characters page is held, never a lock)
        if (CoopRando::Rando* r = CoopModsRuntime::Rando(); !g_minus_ok && r != nullptr) r->StripWithoutOurs();
    }
    // (pause_menu.add_tab: ours i at the fourth tab's place plus (i + 1) steps, in the root's frame)
    // (once per pane: a strip opened again on the same layout has ours where FollowMinus last put them)
    static std::uint64_t framed = 0;
    if (g_minus_panes[0] != framed) g_minus_frame = false;
    if (!g_minus_frame && g_minus_ok && g_game_tabs[3] != 0 && g_game_tabs[0] != 0 && g_game_tabs[1] != 0) {
        framed = g_minus_panes[0];
        const float step = g_game_tabs_x[1] - g_game_tabs_x[0];
        const std::uint64_t first = g_minus_panes[0];
        g_minus_frame_x = Read<float>(first + 0x6c) - (g_game_tabs_x[3] + step);
        g_minus_frame_y = Read<float>(first + kPaneOwnY) - Read<float>(g_game_tabs[3] + kPaneOwnY);
        g_minus_frame = std::isfinite(g_minus_frame_x) && std::isfinite(g_minus_frame_y);
    }
    LOG_INFO(Core, "coop: pause tab: the - menu's tabs of ours (Pa_Category_04..06): {} (frames {:.1f}, {:.1f}; the "
                   "strip's tab objects {})",
             g_minus_ok ? "found" : "not in the pack (the - menu stays the game's)", g_minus_frame_x, g_minus_frame_y,
             f.tabs);
    g_minus_native = g_minus_ok && FindOwnPane(ctx, f.layout, "Pa_CoopMinus_00") == 0;
    g_minus_native_now = g_minus_native;
    if (g_minus_native) {
        ForgetCoopMenu("the strip opened again");
        LOG_INFO(Core, "coop: pause tab: the - menu's page: co-op's own screen CoopMenu_00 (native: the Map's R opens it)");
    } else if (g_minus_ok) {
        LookMinusPage(ctx, f.layout, gen);
        g_minus_screen = f.screen;
    }
}

// The strip's Do for ours: shown while the - menu's strip is open, filled once per opening as - tabs with our words,
// ours lit (the game's Map then not). WHAT THE LANE RUN MUST CONFIRM: the strip's tab objects 4..6 take kTabFill with a
// - category's look, and which screen draws these tabs' pages (R1); until then COOP_TEST_MINUS_TABS=1 only.
// The - menu's slide (tabs-overhaul-01110 (b), MinusSlideAt): from (-1 the Map), to, and when it began (0 none). Set
// on the strip's update (ApplyMinus), read on it (our page: ApplyMinusPage) and on the map screen's (FollowMapUnder).
std::atomic<int> g_mslide_from{-1}, g_mslide_to{-1};
std::atomic<std::uint64_t> g_mslide_ms{0};
int g_minus_lit_was = -1;   // (g_mutex) the tab of ours lit at the last set (-1 the Map or none)
bool MinusSliding(std::uint64_t now_ms) {
    const std::uint64_t at = g_mslide_ms.load();
    return at != 0 && now_ms >= at && now_ms - at < kSlideMs;
}
MinusSlideOffsets MinusSlideNow(std::uint64_t now_ms) {
    if (!MinusSliding(now_ms)) return {};
    return MinusSlideAt(g_mslide_from.load(), g_mslide_to.load(), SlideProgress(now_ms - g_mslide_ms.load()));
}

bool SnailCodeInGame();   // (below: whether Character Select's code fills the strip's slot 3)

void ApplyMinus(void* ctx, const Facts& f, const Page::Do& d) {
    const std::uint64_t tabs = Read<std::uint64_t>(f.screen + kStripTabArray);
    if (f.layout == 0 || tabs == 0 || !g_minus_ok || !d.set_minus) return;
    g_minus_shown = d.minus_shown;
    if (d.minus_slide != 0 && d.minus_shown && d.minus_lit != g_minus_lit_was) {
        // (the game's page slide, as its + pages: ours and the Map's content move together; the strip's own
        // mc_TabToRight / mc_TabToLeft is the Page's strip sound)
        g_mslide_from = g_minus_lit_was, g_mslide_to = d.minus_lit, g_mslide_ms = NowMs();
    }
    const int lit_before = g_minus_lit_was;
    g_minus_lit_was = d.minus_shown ? d.minus_lit : -1;
    if (!d.minus_shown) g_mslide_ms = 0;
    for (int i = 0; i < kMinusTabs; ++i) SetVisible(ctx, g_minus_panes[static_cast<std::size_t>(i)], d.minus_shown);
    CoopGuideShow(ctx, MinusGuideKeyShown(d.minus_shown, d.minus_lit));   // (row 339b: the footer's A key)
    if (!d.minus_shown) return;
    if (static_cast<int>(Read<std::uint32_t>(f.screen + kStripTabs)) < 4 + kMinusTabs) return;   // (an older strip)
    for (int i = 0; i < kMinusTabs; ++i) {
        const std::uint64_t tab = Read<std::uint64_t>(tabs + 8 * static_cast<std::uint64_t>(4 + i));
        if (tab == 0) continue;
        if (d.fill_minus) {
            Call(ctx, kTabFill, tab, kMapCategory, 1);   // (a - tab's look, as the game fills its own)
            char path[48], label[48];
            std::snprintf(path, sizeof path, "Pa_Category_%02d/T_Text_00", 4 + i);
            std::snprintf(label, sizeof label, "Pa_Category_%02d-T_Text_00", 4 + i);
            SetText(ctx, f.layout, path, "LayoutMsg/MenuOverlay_00", label);
            Call(ctx, kTabOpen, tab, 0);
            if (const std::uint64_t w = g_minus_words[static_cast<std::size_t>(i)]; w != 0) CallAlpha(ctx, w, 1.0f);
        }
        Call(ctx, kTabLight, tab, d.minus_lit == i ? 1 : 0, 0);
    }
    // (the game's Map tab: unlit while one of ours is; its slot is the last of the game's shown)
    for (int slot = 2; slot <= 3; ++slot) {
        const std::uint64_t t = Read<std::uint64_t>(tabs + 8 * static_cast<std::uint64_t>(slot));
        if (t != 0 && d.minus_lit >= 0) Call(ctx, kTabLight, t, 0, 0);
    }
    // (L from our first tab back to the Map, row 276: ours unlit above, and the Map the game's own current tab all along
    // (our R never reached it) but unlit by us when ours was lit; nothing lit it again, so the strip showed no tab lit
    // over the Map page. Lit again as the game has it. Native: the game's L closes CoopMenu_00 and the sequence lights it.)
    if (d.minus_lit < 0 && lit_before >= 0 && !g_minus_native && f.lit == kMapCategory) {
        const int slot = GameTabsShown(g_game_tabs[3] != 0 && (Read<std::uint32_t>(g_game_tabs[3] + 0xa8) & 1u) != 0,
                                       SnailCodeInGame()) - 1;
        const std::uint64_t t = slot >= 0 ? Read<std::uint64_t>(tabs + 8 * static_cast<std::uint64_t>(slot)) : 0;
        if (t != 0) Call(ctx, kTabLight, t, 1, 0);
        LOG_INFO(Core, "coop: pause tab: the - menu: the Map's tab (slot {}) lit again{}", slot, t != 0 ? "" : ": not there");
    }
    if (d.fill_minus) LOG_INFO(Core, "coop: pause tab: the - menu's tabs of ours shown and filled");
    if (d.minus_slide != 0) {
        LOG_INFO(Core, "coop: pause tab: the - menu: {} ({})", d.minus_lit >= 0 ? kMinusTabNames[d.minus_lit] : "Map",
                 d.minus_slide > 0 ? "R" : "L");
    }
}

// Whether the game holds Character Select's code (the game folder's exefs_patches.txt lists a code patch of his:
// GameTabsShown; only his code fills slot 3, another mod's code does not), read once: the list changes only with a
// game build, which needs the game started again.
bool SnailCodeInGame() {
    static const bool built = [] {
        const bool yes = CharselCodeBuiltIn(CoopPause::ExefsList());
        LOG_INFO(Core, "coop: pause tab: a Characters tab's code in the game (Character Select's or co-op's own; exefs_patches.txt): {} (the - strip's "
                       "slot 3 {})",
                 yes ? "yes" : "no", yes ? "counts when shown" : "never counts: the game's code fills three - tabs");
        return yes;
    }();
    return built;
}

// fix-ootrr-menu-3: the game's own tabs keep their names. The names are shown by the strip's "text in" fade; an OOTRR seed
// whose - menu sequence loads the strip anew at each opening had tabs with no names (ours, whose alpha we set, had
// theirs). A name still not shown once the fade is over is shown, on both menus, again when it drops while the strip
// stays open. Once per opening the log has each name's alphas and drawn width as the fade left them. g_mutex.
void ShowGameNames(void* ctx, const Facts& f) {
    const int state = Read<std::uint8_t>(f.screen + kScreenState);
    if (state != 2) {
        g_names_open_ms = 0;
        return;
    }
    const std::uint64_t now = NowMs();
    if (g_names_open_ms == 0) g_names_open_ms = now;
    const std::uint64_t open = now - g_names_open_ms;
    if (open <= kNameFadeMs) return;
    std::string said;
    int shown = 0;
    for (std::size_t i = 0; i < g_game_name_panes.size(); ++i) {
        const std::uint64_t pane = g_game_name_panes[i];
        if (pane == 0) continue;
        const float own = Read<float>(pane + 0x74), text = Read<float>(pane + kTextAlpha);
        if (!g_names_logged) {
            char one[64];
            std::snprintf(one, sizeof one, " %zu: %.2f %.2f %.0f", i, own, text,
                          g_game_words[i] != 0 ? Read<float>(g_game_words[i] + kPaneTextWidth) : -1.0f);
            said += one;
        }
        if (!NameStuck(state, open, own, text)) continue;
        if (own < 1.0f) CallAlpha(ctx, pane, 1.0f);
        if (text < 1.0f) CallAlpha(ctx, pane + kTextAlphaBlock, 1.0f);
        ++shown;
    }
    if (!g_names_logged) {
        LOG_INFO(Core, "coop: pause tab: the game's tab names after their fade (alpha, fade, width):{}; {} not shown by the "
                       "game, shown by co-op",
                 said.empty() ? " none found" : said, shown);
        g_names_logged = true;
    }
}

// The - strip as one row (R1, 2026-11-21: ours placed after Map ran past the strip's right end, Mods not seen, and the
// game's R label stayed on Multiplayer): the game's shown tabs and ours centred where the game's were, one game
// step apart (TabRowX), the L and R labels as far from the row's ends as the game has them. Everything back at the game's own places whenever ours are not shown (the + menu uses the same strip). Own X (+0x6c) only, as the game's own place setter.
// g_mutex.
void FollowMinus(void* ctx) {
    const auto put_back = [&] {
        if (!g_strip_moved) return;
        g_strip_moved = false;
        for (std::size_t i = 0; i < g_game_tabs.size(); ++i) {
            if (g_game_tabs[i] != 0) PlacePane(ctx, g_game_tabs[i], g_game_tabs_x[i]);
        }
        for (std::size_t i = 0; i < g_strip_btns.size(); ++i) {
            if (g_strip_btns[i] != 0) PlacePane(ctx, g_strip_btns[i], g_strip_btns_x[i]);
        }
    };
    if (!g_minus_shown || !g_minus_ok || !g_minus_frame || g_game_tabs[0] == 0 || g_game_tabs[1] == 0) {
        put_back();
        return;
    }
    // (the game's shown: slots 0..3 when a mod's code fills slot 3 (Character Select's Characters tab), else 0..2:
    // GameTabsShown)
    const int game = GameTabsShown(g_game_tabs[3] != 0 && (Read<std::uint32_t>(g_game_tabs[3] + 0xa8) & 1u) != 0,
                                   SnailCodeInGame());
    const float step = g_game_tabs_x[1] - g_game_tabs_x[0];
    if (!std::isfinite(step) || step == 0.0f) return;
    const float first = g_game_tabs_x[0], last = g_game_tabs_x[static_cast<std::size_t>(game - 1)];
    const int n = game + kMinusTabs;
    const std::vector<float> row = TabRowX(first, step, game, n);
    const auto x_of = [&](int k) { return row[static_cast<std::size_t>(k)]; };
    for (int k = 0; k < game; ++k) PlacePane(ctx, g_game_tabs[static_cast<std::size_t>(k)], x_of(k));
    // (ours in the root's frame: the game's places plus the frames' distance. R1 lane 12:52 had ours placed with the
    // game's own numbers, so they sat a header's distance off, over the Map)
    const float y = Read<float>(g_game_tabs[0] + kPaneOwnY) + g_minus_frame_y;
    for (int i = 0; i < kMinusTabs; ++i) {
        const std::uint64_t pane = g_minus_panes[static_cast<std::size_t>(i)];
        PlacePane(ctx, pane, x_of(game + i) + g_minus_frame_x);
        if (std::isfinite(y) && Read<float>(pane + kPaneOwnY) != y) {
            CoopRuntime::Write(pane + kPaneOwnY, &y, sizeof y);
            Call(ctx, kPaneMoved, pane);
        }
    }
    if (g_strip_btns[0] != 0) PlacePane(ctx, g_strip_btns[0], x_of(0) - (first - g_strip_btns_x[0]));
    if (g_strip_btns[1] != 0) PlacePane(ctx, g_strip_btns[1], x_of(n - 1) + (g_strip_btns_x[1] - last));
    g_strip_moved = true;
}


// --- The - menu's own page (0.11.9; pause_menu.py's Pa_CoopMinus_00, in the strip's layout) ---
// R1 found no screen of the game's for a page past Map, so the pack puts ours in the strip's layout (MenuOverlay_00),
// which shows over every - page: a part of the System page's own layout, where a shown + page sits. While Multiplayer
// or Lobby is lit it shows their rows on System's own buttons (Pa_Button_00..04, the game's PaCommonBtnThin_00: its
// frame, words and cursor), the rest of that layout hidden (the controller picture, the list rows, our System
// buttons), and the Map page under it hidden (MapMenu_00's root, the screen UIMapMenuScreen, put back the moment ours
// goes, at that screen's own next update). The rows' words: the pack's placeholders Coop_Minus_00..04 in
// LayoutMsg/MenuOverlay_00 (the strip's own message file, loaded while the strip shows). Mods: the page shows, empty
// (its own page is still the overlay's Mods tab), so no row shows that does nothing.
constexpr std::uint64_t kMapMenuVtable = 0x4be8300;   // main+: UIMapMenuScreen (MapMenu_00: the HUD and the Map page)
std::uint64_t g_minus_page = 0, g_minus_part = 0;      // Pa_CoopMinus_00's pane and its part layout (LookStrip). g_mutex
std::uint64_t g_minus_layout = 0;                       // the strip's layout they were found in (its animations by path)
bool g_minus_anim_said = false;                         // (the focus animations' result said once per opening)
std::uint64_t g_minus_page_gen = 0;                     // the strip's opening they were looked up for
std::array<std::uint64_t, kRows> g_minus_buttons{};
// Each button's and each list line's focus frame (FocusFrame: lane R1, a frame stayed on the last button copied and our
// N_Cursor_00 moved nothing; PaCommonBtnThin_00's Select / UnSelect animations show and hide W_Select_00), all set from
// the page's one cursor (g_minus_cursor, player report 276).
std::array<FocusFrame, kRows> g_minus_row_frames{};
std::array<FocusFrame, kLinePanes> g_minus_line_frames{};
CoopPauseTab::PageCursor g_minus_cursor{};   // the cursor as last set (-1s: none)
bool g_minus_cursor_set = false;             // (false: set again at the next update, the frames with it)
std::vector<std::uint64_t> g_minus_hide;               // (that layout's panes ours never shows)
// The page's list on the right (its Pa_List_00..07, the game's Options rows, as the + page's was): a view's details,
// the game browser's games, the typing keys, co-op's menu's page (Co-op settings) or the Mods tab's. Their panes, each
// one's value box and arrows (as an Options row has them), and the lines MinusWords set for ApplyMinusPage to show.
struct MinusList {
    std::uint64_t pane = 0, arrows = 0;
    std::array<std::uint64_t, 2> arrow{};   // N_Content_00's Pa_ArrowL_00, Pa_ArrowR_00 (each shown per the row's look)
    int arrow_vis = -1;                      // (bit 0 left, bit 1 right, as last set)
    std::array<std::uint64_t, 2> box{};
    std::array<bool, 2> box_own{};
    CoopShowStep::Fade vis;   // row 379: FadeVisible
    int box_vis = -1, arrows_vis = -1;
    float alpha = -1.0f;
    // design-menu-ux 3.4.1 (G1): its name's and value's text panes (T_Option_00, T_Text_00) and the tint each has now
    // (CoopMenuTint; -1 not set since the page was looked up: the next set writes it, the game's colours included)
    std::array<std::uint64_t, 2> text{};
    std::array<int, 2> tint_now{-1, -1};
};
std::array<MinusList, kLinePanes> g_minus_lists{};
// The game's own two colours of a list line's name and value text (PaOptionBtnLevel_00's T_Option_00 / T_Text_00 text
// boxes, CoopNativeUi::addr::kBoxColour0: two rgba at +0x1d4), read once before our first tint (the same for every line:
// one template), so tint 0 gives them back and kDim fades them. g_mutex
std::array<std::array<float, 8>, 2> g_list_text_game{};
std::array<bool, 2> g_list_text_saved{};

// A list line's text (`which` 0 name, 1 value) in `tint` (CoopMenuTint): a player's colour (CoopPuppet::NameColor, as the
// banner's SpeakerColours), the help's gold, the game's colours faded (kDim) or the game's own. The text box's own two
// colour setters (f_8152c740 / f_8152c810, as the banner's TextTint and the name tags'). Not a text box we know (its
// colours not colours: N1 of design-menu-ux): nothing set, the line keeps the game's colour. g_mutex.
void TintListText(void* ctx, MinusList& l, std::size_t which, std::uint8_t tint, std::uint8_t self) {
    if (l.tint_now[which] == tint || l.text[which] == 0 || !CanCall()) return;
    const std::uint64_t pane = l.text[which];
    if (((Read<std::uint32_t>(pane + 0xa8) >> 22) & 0xf) != 2) return;   // (a text pane, kind 2, docs/game-ui.md)
    const std::uint64_t inner = Read<std::uint64_t>(pane + 8);
    const std::uint64_t box = inner != 0 ? Read<std::uint64_t>(inner + 8) : 0;
    if (box == 0) return;
    if (!g_list_text_saved[which]) {
        std::array<float, 8> now{};
        if (!CoopRuntime::Read(box + CoopNativeUi::addr::kBoxColour0, now.data(), sizeof now)) return;
        for (const float c : now) {
            if (!std::isfinite(c) || c < 0.0f || c > 1.0f) {
                static bool said = false;
                if (!std::exchange(said, true)) LOG_WARNING(Core, "coop: pause tab: list text colours not readable: the chat's names keep the game's colour");
                return;
            }
        }
        g_list_text_game[which] = now, g_list_text_saved[which] = true;
    }
    std::array<float, 8> rgba = g_list_text_game[which];
    if (CoopMenuTint::IsPlayer(tint) || tint == CoopMenuTint::kGold) {
        const std::uint32_t rgb = tint == CoopMenuTint::kGold ? CoopMenuTint::kGoldRgb : (CoopPuppet::NameColor(tint, self) & 0xFFFFFF);
        for (std::size_t k = 0; k < 2; ++k) {
            rgba[4 * k] = static_cast<float>((rgb >> 16) & 0xFF) / 255.0f;
            rgba[4 * k + 1] = static_cast<float>((rgb >> 8) & 0xFF) / 255.0f;
            rgba[4 * k + 2] = static_cast<float>(rgb & 0xFF) / 255.0f;
        }
    } else if (tint == CoopMenuTint::kDim) {
        rgba[3] *= CoopMenuTint::kDimAlpha, rgba[7] *= CoopMenuTint::kDimAlpha;
    }
    const std::uint64_t at = g_api->scratch(ctx, rgba.data(), sizeof rgba);
    if (at == 0 || !Call(ctx, CoopNativeUi::addr::kSetColour0, box, at) || !Call(ctx, CoopNativeUi::addr::kSetColour1, box, at + 16)) return;
    l.tint_now[which] = tint;
}
std::array<std::array<int, 2>, kLinePanes> g_minus_box_seen = CoopPauseTab::NoneSeen<kLinePanes>();   // (row 355 (c): LayoutOwnShown)
// design-native-tabs-redesign P1: the list's paging keys, own parts of the game's PaControllerKeyL_00 / R_00 under the
// frame's panel (pause_menu.py add_page_keys, inside FOOT's ends): their labels hidden, each icon the game's own
// GuideKeyIcon message (Longshot points those letters at the player's own controls), the System page's texts for them
// when that file is not loaded. Shown with the foot line (Pa_CoopDeco_00) while the list pages. Nothing is placed:
// the pack put them (tab_layout.py KEY_PARTS). Looked up with the page (LookMinusPage); 0: an older pack, none.
struct PageKeys {
    std::array<std::uint64_t, 2> keys{};   // Pa_CoopPageL_00, Pa_CoopPageR_00
    int vis = -1;                           // which show as last set (bit 0 ZL, bit 1 ZR); -1 not set
    float alpha = -1.0f;
    bool icons_said = false;
};
PageKeys g_minus_page_keys;
constexpr const char* kPageKeyNames[] = {"Pa_CoopPageL_00", "Pa_CoopPageR_00"};
constexpr const char* kPageKeyLabels[] = {"T_GuideL_00", "T_GuideR_00"};
constexpr const char* kKeyIconPaths[] = {"Pa_CoopMinus_00/Pa_CoopPageL_00/T_IconL_00",
                                         "Pa_CoopMinus_00/Pa_CoopPageR_00/T_IconR_00"};
constexpr const char* kKeyIconLabels[] = {"ZL", "ZR"};
constexpr const char* kKeyIconSystem[] = {"Pa_System_00-Pa_SystemController_00-Pa_BtnZL_00-T_IconL_00",
                                          "Pa_System_00-Pa_SystemController_00-Pa_BtnZR_00-T_IconR_00"};
std::array<ListLine, kLinePanes> g_minus_lines{};       // (g_mutex) the lines shown; name "" not shown
// (g_mutex) what MinusWords last read for the cursor: the lines that can be picked, the line it had picked (co-op's
// menu's selection or a field's key; -1 none), whether the list's moves are co-op's menu's own (raw: its pick then,
// else the Page's line while the list has the pad, read at each update: ApplyMinusPage)
std::uint32_t g_minus_pickable = 0;
std::uint32_t g_minus_unusable = 0;   // (rows that cannot be used now: dim)
int g_minus_words_picked = -1;
bool g_minus_raw = false;
std::array<float, kLinePanes> g_minus_line_alpha{};      // (g_mutex) each line's alpha as last worked out (ApplyMinusPage)
std::array<float, kRows> g_minus_rows_set{};
bool g_minus_mods_shown = false;                          // the Mods tab's page told it shows (HOS_COOP_MENU_SHOW)
int g_minus_mods_top = 0;
int g_minus_vis = -1;                                   // the page shown (1) or not (0) as last set; -1 not set
int g_minus_page_tab = -1;                              // the tab its rows are for
std::uint32_t g_minus_shown_rows = ~0u;                 // the buttons shown as last set
std::uint64_t g_minus_rows_ms = 0;                      // the rows' words last read
std::array<std::string, kRows> g_minus_texts{};
// The rows' words (Coop_Minus_00..04) and the list's, a name and a value a line (Coop_Minus_05..20). (g_live_mutex)
constexpr int kMinusSlots = kRows + 2 * kLinePanes;
// The selected row's help (0.11.10): the game's caption text under the rows (pause_menu.py's Pa_CoopHelp_00, a part of
// PaActorCaption_00), its words through Coop_Minus_21 (512 dots: a few lines in any language).
constexpr int kMinusHelpSlot = kMinusSlots;
constexpr std::uint32_t kHelpPlaceholder = 512;
constexpr const char* kMinusHelpPath = "Pa_CoopMinus_00/Pa_CoopHelp_00/T_Caption_00";
// Row 339b: an empty list's note (CoopPauseTab::NoteLine) in the game's own empty-page message box over the list:
// CoopMenu_00's Pa_Message_00 (PaMenuMessage_00, Key Items' "not open yet" box; coop_menu.py stores it hidden at the
// list's place), its T_Message_00's words through Coop_Minus_22. Co-op's own screen only: with no box (the strip's
// page, an older pack) or its words not set, the note stays the list's line as before.
constexpr int kMinusNoteSlot = kMinusSlots + 1;
constexpr const char* kMinusNotePath = "Pa_CoopMinus_00/Pa_CoopNote_00/T_Message_00";
// Row 339b: the page's title (CoopPauseTab::PageTitle) in the game's item-name heading top-left of the page (pause_menu.py's
// Pa_CoopTitle_00, a part of PaActorInfo_00: its name PaActorName_00's T_Name_00 over its underline), its words through
// Coop_Minus_23. An older pack (no title): none, as 0.12.0.
constexpr int kMinusTitleSlot = kMinusSlots + 2;
constexpr const char* kMinusTitlePath = "Pa_CoopMinus_00/Pa_CoopTitle_00/Pa_Name_00/T_Name_00";
std::array<LiveSlot, kMinusSlots + 3> g_minus_live{};
std::uint64_t g_minus_help = 0;     // Pa_CoopHelp_00's pane (LookMinusPage; 0: an older pack). g_mutex
std::string g_minus_help_text;      // the help shown ("" none: hidden), MinusWords. g_mutex
CoopShowStep::Fade g_minus_help_vis;   // row 379: FadeVisible (shown as last set)
std::uint64_t g_minus_note = 0;     // Pa_CoopNote_00's pane, under the panel (LookMinusPage; 0: an older pack). g_mutex
std::string g_minus_note_text;      // the note shown in it ("" none: hidden), MinusWords. g_mutex
CoopShowStep::Fade g_minus_note_vis;   // row 379: FadeVisible (shown as last set)
// Row 339b: the list heading's ornament (pause_menu.py's Pa_CoopDeco_00, the game's list separator under the heading
// row), stored hidden in the pack. Row 365: no heading above the list any more (CoopPauseTab::BottomHeading), so it
// is kept hidden (LookMinusPage). 0: an older pack, none.
std::uint64_t g_minus_deco = 0;     // its pane in our page's part (LookMinusPage). g_mutex
CoopShowStep::Fade g_minus_deco_vis;   // (P1: the foot line, shown with FOOT)
// design-native-tabs-redesign P1: the frame. N_CoopPanel_00 (pause_menu.py frame_layout: a null pane, stored shown,
// every pane of the page's list under it at the table's rects); the card P_CoopCard_00 is the sheet, shown with the
// page; each Pa_List_NN shows the line CoopPauseTab::MapLines puts in its slot. No panel (an older or mixed pack):
// kNoPanelLine once, the same rows on Pa_List_NN by name, nothing placed. g_mutex
std::uint64_t g_minus_panel = 0;
std::uint64_t g_minus_card = 0;     // P_CoopCard_00 (LookMinusPage; 0: an older pack, none). g_mutex
CoopShowStep::Fade g_minus_card_vis;   // FadeVisible (shown as last set)
std::array<int, kLinePanes> g_minus_pane_line = [] {   // (g_mutex) each Pa_List_NN's line (MapLines; -1 none)
    std::array<int, kLinePanes> a{};
    a.fill(-1);
    return a;
}();
std::array<CoopTabLayout::Kind, kLinePanes> g_minus_pane_kind{};   // (g_mutex) its look (CoopTabLayout::LookOf)
// native-tabs P5 (A10, A11): the - page's line under the mouse (ReadCursor's units), from the frame's table and the
// lines MinusWords put in its slots (CoopPauseTab::FrameLineAt): -1 none. g_mutex.
int MinusLineAt(float x, float y) { return CoopPauseTab::FrameLineAt(g_minus_pane_line, g_minus_pane_kind, x, y); }
bool g_minus_foot_want = false;     // FOOT in use: the foot line shows (MapLines' look.foot). g_mutex
// Row 370: the list's ZL / ZR keys as MinusWords last said: the list pages (its heading's `paged`, read before
// BottomHeading). g_mutex
bool g_minus_keys_want = false;
// design-menu-ux G1: which of the two keys show (bit 0 ZL, bit 1 ZR), and whether the foot has no words (the chat's:
// the keys then take the list's own alpha, line 1's). g_mutex
std::uint8_t g_minus_keys_which = 3;
bool g_minus_keys_bare = false;
// Row 339b (2b): the Players rows' hearts (pause_menu.py's Pa_CoopHeart_00..03, parts of the game's file-select heart,
// stored hidden; inside each, the whole heart and its node shown once found); shown as CoopPauseTab::PlayerHearts says.
// 0: an older pack, none (0.12.0's rows).
std::array<std::uint64_t, CoopPauseTab::kHeartRows> g_minus_hearts{};   // g_mutex
std::array<bool, CoopPauseTab::kHeartRows> g_minus_hearts_want{};       // MinusWords' last say. g_mutex
// Row 434 (reports/design-heart-ring-434.md, as the party HUD's Hud::Light): each heart part is never shown by us while
// lit and never hidden: lit and put out by its own alpha alone, so the game calculates it every frame and its first lit
// frame is in place (a part shown in our step was drawn that frame from its last calc: never calculated = the canvas
// centre). An older pack's part (stored hidden) is made visible once at alpha 0 the first time it is lit ("primed") and
// lit from the next present on. g_mutex
struct HeartLit {
    int vis = -1;               // -1 not read yet, 0 stored hidden (not primed), 1 visible, 2 primed at present `primed`
    std::uint64_t primed = 0;
    float alpha = -1.0f;        // its own alpha as last set
    bool out_before = false;    // (the watch: held out at the last step too)
};
std::array<HeartLit, CoopPauseTab::kHeartRows> g_minus_hearts_lit{};
int g_heart_watch_lines = 0, g_heart_watch_closes = 0, g_heart_watch_state = -1;   // row 434 watch (log only)
bool g_heart_watch_drawn = false;   // one of the hearts drawn during this pause close (strip state 3)

// Row 434 watch (log only): a heart of ours drawn (visible, alpha with its parents' > 0 at the last calc) while it was
// held out at this step and the one before (not lit by us), at most 8 lines a session.
void WatchHeart(std::uint64_t pane, HeartLit& l, std::size_t row) {
    const bool out = l.alpha <= 0.0f;
    float drawn = 0.0f, own = -1.0f;
    const bool visible = pane != 0 && (Read<std::uint32_t>(pane + 0xa8) & 1u) != 0;
    if (visible) CoopRuntime::Read(pane + 0x78, &drawn, sizeof drawn), CoopRuntime::Read(pane + 0x74, &own, sizeof own);
    const bool is_drawn = visible && drawn > 0.0f;
    if (is_drawn && CoopPauseTab::StripState() == 3) g_heart_watch_drawn = true;
    if (is_drawn && out && l.out_before && g_heart_watch_lines < 8) {
        ++g_heart_watch_lines;
        LOG_INFO(Core, "coop: pause tab: watch (row 434): Pa_CoopHeart_{:02d} drawn while held out (menu state {}): "
                 "drawn alpha {:.2f}, own {:.2f}", row, CoopPauseTab::StripState(), drawn, own);
    }
    l.out_before = out;
}

// Row 434 watch: once per pause close (the strip leaving state 3), whether any Players heart was drawn while it closed.
void WatchHeartsClose() {
    const int state = CoopPauseTab::StripState();
    if (state != 3 && g_heart_watch_state == 3 && g_heart_watch_closes < 16 && g_minus_hearts[0] != 0) {
        ++g_heart_watch_closes;
        LOG_INFO(Core, "coop: pause tab: watch (row 434): pause closed: {}",
                 g_heart_watch_drawn ? "a Players heart was drawn while it closed" : "no Players heart drawn while it closed");
    }
    if (state != 3) g_heart_watch_drawn = false;
    g_heart_watch_state = state;
}

// Row 434: one Players heart lit (`want`) or put out by its own alpha (HeartLit).
void LightHeart(void* ctx, std::uint64_t pane, HeartLit& l, bool want, std::size_t row) {
    if (pane == 0) return;
    if (l.vis < 0) l.vis = (Read<std::uint32_t>(pane + 0xa8) & 1u) != 0 ? 1 : 0;
    const std::uint64_t now = CoopFresh::Presents();
    if (l.vis == 2 && now > l.primed) l.vis = 1;   // (a present went by: the game calculated it at alpha 0)
    const float a = want && l.vis == 1 ? 1.0f : 0.0f;
    if (l.alpha != a) CallAlpha(ctx, pane, a), l.alpha = a;
    if (want && l.vis == 0 && Call(ctx, kSetVisible, pane, 1)) {   // (its own alpha 0 just above: drawn as nothing)
        l.vis = 2, l.primed = now;
        LOG_INFO(Core, "coop: pause tab: Pa_CoopHeart_{:02d} stored hidden (an older pack): made visible at alpha 0, "
                 "lit from the next frame", row);
    }
    WatchHeart(pane, l, row);
}
// Row 339b: the buttons' column's panel (pause_menu.py's P_CoopColumn_00, a copy of the System page's own P_SystemBg_00
// behind its buttons), stored hidden; shown while any of the page's rows shows. 0: an older pack, none.
std::uint64_t g_minus_column = 0;   // its pane in our page's part (LookMinusPage). g_mutex
CoopShowStep::Fade g_minus_column_vis;   // row 379: FadeVisible (shown as last set)
std::uint64_t g_minus_title = 0;    // Pa_CoopTitle_00's pane in our page's part (LookMinusPage; 0: an older pack). g_mutex
std::string g_minus_title_text;     // its words shown ("" none: hidden), MinusWords. g_mutex
CoopShowStep::Fade g_minus_title_vis;   // row 379: FadeVisible (shown as last set)
std::atomic<bool> g_map_hide{false};                    // the Map page under ours to be hidden
std::atomic<bool> g_minus_on{false};                    // our page shown, its slide out back to the Map included
std::uint64_t g_map_layout = 0, g_map_screen = 0;   // the Map screen its panes were looked up in
int g_map_state = -1;                                 // that screen's state at its last update (LayoutLookAgain)
// The Map page's own content in MapMenu_00 (read from the game's layout, tabs-overhaul-01110 (a)): hidden under ours.
// Its RootPane is NOT hidden: it holds the - menu's full-screen BG_00 (3840 x 2160, an untextured BLACK picture) and
// the vignette (N_WorldMap_00/N_Vignette_00), which our page shows on as the game's own pages do (hiding the root left
// ours on nothing). Each pane's own shown bit is kept and given back as it was (MapPaneGiveBack).
// Row 355 (a): N_LocalMap_00 is not hidden whole any more: it holds the game's own "page not open" backdrop
// P_NotOpen_00 (4080 x 2160, MenuOpenBg_00's brown glow; stored hidden, the IsOpen animation shows it on a Map page not
// open yet), which shows under ours instead (kMapBackdrop), as on co-op's own screen CoopMenu_00 (coop_menu.py
// BACKDROP, row 339). Hiding all of N_LocalMap_00 left only BG_00: our tabs on black (rc8 hand shot 06) wherever the
// pack has no CoopMenu_00 (Character Select's mod in the mods: build.py makes it only with co-op's own Characters tab).
// Its other children are hidden instead: the parchment, the map, and the not-open message box.
// `kMapTypeKeyed`: MapType (the Map as the pause page or as the HUD's minimap) keys its shown bit (row 355 (b)).
// `kMapCounted`: in the bridge's menu.map_page count (Pa_Message_00 is hidden on an open Map page: not counted).
struct MapContentPane {
    const char* name;
    bool map_type_keyed;
    bool counted;
};
constexpr MapContentPane kMapContent[] = {
    {"P_MapBase_00", false, true},   {"N_LocalMapContents_00", false, true}, {"Pa_Message_00", false, false},
    {"N_MiniMap_00", false, true},   {"N_Common_00", false, true},           {"Pa_WorldMap_00", false, true},
    {"N_EventEndIn_01", true, true}, {"Pa_KeySmall_00", false, true}};
constexpr std::size_t kMapContentPanes = std::size(kMapContent);
constexpr const char* kMapBackdrop = "P_NotOpen_00";   // (row 355 (a): shown while ours hides the content)
constexpr const char* kMapBg = "BG_00";                // (shown: the Map is the pause page, not the minimap; MapType)
std::uint64_t g_map_backdrop = 0, g_map_bg = 0;        // (their panes in g_map_layout; 0 not found)
bool g_map_backdrop_was = false;                       // (its own bit when ours showed it)
std::array<std::uint64_t, kMapContentPanes> g_map_content{};
std::array<bool, kMapContentPanes> g_map_content_was{};
std::array<float, kMapContentPanes> g_map_content_x{};   // their own x when a slide began
bool g_map_sliding = false;
bool g_map_hidden = false;                              // (the map screen's updates: one thread)
std::atomic<int> g_map_page_panes{0}, g_map_page_shown{0};   // (MapPageNow: as its last update left them)
std::atomic<std::uint64_t> g_map_page_ms{0}, g_map_page_present{0};   // (and at which present: CoopFresh)

// The list's paging keys (PageKeys) in the page's part layout `part`: found, their labels hidden. g_mutex.
void LookPageKeys(void* ctx, std::uint64_t part) {
    g_minus_page_keys = PageKeys{};
    PageKeys k;
    for (std::size_t i = 0; i < 2; ++i) {
        k.keys[i] = PaneIn(ctx, part, kPageKeyNames[i]);
        if (!IsPart(k.keys[i])) return;   // (an older pack: no keys)
        if (const std::uint64_t label = PaneIn(ctx, PartLayout(part, kPageKeyNames[i]), kPageKeyLabels[i]); label != 0) {
            SetVisible(ctx, label, false);
        }
        SetVisible(ctx, k.keys[i], false);
    }
    g_minus_page_keys = k;
}

// The paging keys shown while `paged` (`which`: bit 0 ZL, bit 1 ZR), at `alpha`; their icons set each time they show
// (a new opening's panes). g_mutex.
void ApplyPageKeys(void* ctx, bool paged, float alpha, std::uint8_t which) {
    PageKeys& k = g_minus_page_keys;
    if (k.keys[0] == 0) return;
    const int vis = paged ? (which & 3) : 0;
    if (k.vis != vis) {
        if (vis != 0 && k.vis <= 0) {   // (their icons each time they show)
            std::string why;
            for (std::size_t i = 0; i < 2; ++i) {
                if (GameMessageIn(ctx, g_minus_layout, kKeyIconPaths[i], "StaticMsg/GuideKeyIcon", kKeyIconLabels[i]) ||
                    GameMessageIn(ctx, g_minus_layout, kKeyIconPaths[i], "LayoutMsg/PlusMenu_00", kKeyIconSystem[i])) {
                    continue;
                }
                why += std::string(why.empty() ? "" : ", ") + kKeyIconLabels[i] + " " + g_live_why;
            }
            if (!k.icons_said || !why.empty()) {
                k.icons_said = why.empty();
                LOG_INFO(Core, "coop: pause tab: the - menu's list: ZL / ZR icons at its foot: {}",
                         why.empty() ? std::string("set") : why);
            }
        }
        for (std::size_t i = 0; i < 2; ++i) SetVisible(ctx, k.keys[i], ((vis >> i) & 1) != 0);
        k.vis = vis, k.alpha = -1.0f;
    }
    if (vis != 0 && k.alpha != alpha) {
        for (const std::uint64_t q : k.keys) CallAlpha(ctx, q, alpha);
        k.alpha = alpha;
    }
}

void LookMinusPage(void* ctx, std::uint64_t layout, std::uint64_t gen) {
    g_minus_page_gen = gen;
    g_minus_layout = layout, g_minus_anim_said = false;
    g_minus_page = 0, g_minus_part = 0, g_minus_buttons = {}, g_minus_row_frames = {}, g_minus_line_frames = {};
    g_minus_hide.clear();
    g_minus_vis = -1, g_minus_page_tab = -1, g_minus_shown_rows = ~0u, g_minus_rows_ms = 0;
    g_minus_cursor_set = false, g_minus_pickable = 0, g_minus_unusable = 0, g_minus_words_picked = -1, g_minus_raw = false;
    g_minus_texts = {};
    g_map_hide = false, g_minus_on = false;   // (a new opening: nothing of ours shown yet)
    ++g_minus_live_epoch;                     // (its panes' texts set again: MinusWords)
    std::uint64_t table = 0;
    Call(ctx, kPaneTable, layout + 0x40, 0, 0, 0, 0, &table);
    const std::uint64_t page = FindOwnPane(ctx, layout, "Pa_CoopMinus_00");
    const std::uint64_t part = PartLayout(table, "Pa_CoopMinus_00");
    if (!IsPart(page) || part == 0) {
        LOG_INFO(Core, "coop: pause tab: the - menu's page (Pa_CoopMinus_00): not in the pack (build the puppet pack again)");
        return;
    }
    int found = 0;
    for (int r = 0; r < kRows; ++r) {
        char name[16];
        std::snprintf(name, sizeof name, "Pa_Button_%02d", r);
        const std::uint64_t b = PaneIn(ctx, part, name);
        if (!IsPart(b)) continue;
        g_minus_buttons[static_cast<std::size_t>(r)] = b;
        char anim[48];
        std::snprintf(anim, sizeof anim, "Pa_CoopMinus_00/Pa_Button_%02d/Select", r);
        g_minus_row_frames[static_cast<std::size_t>(r)] = LookFrame(ctx, part, name, layout, anim);
        ++found;
    }
    for (const char* name : {"Pa_SystemController_00", "Pa_Button_05", "Pa_Button_06", "Pa_Button_07"}) {
        if (const std::uint64_t q = PaneIn(ctx, part, name); q != 0) g_minus_hide.push_back(q);
    }
    int lists = 0;
    for (int i = 0; i < kLinePanes; ++i) {
        char name[16];
        std::snprintf(name, sizeof name, "Pa_List_%02d", i);
        MinusList& l = g_minus_lists[static_cast<std::size_t>(i)];
        l = MinusList{};
        const std::uint64_t q = PaneIn(ctx, part, name);
        if (!IsPart(q)) continue;
        l.pane = q, ++lists;
        SetVisible(ctx, q, false), l.vis.shown = 0;   // (shown line by line: ApplyMinusPage)
        const std::uint64_t row = PartLayout(part, name);
        if (const std::uint64_t mark = PaneIn(ctx, row, "P_CheckMark_00"); mark != 0) SetVisible(ctx, mark, false);
        l.arrows = PaneIn(ctx, row, "N_Content_00");
        l.arrow = {PaneIn(ctx, row, "Pa_ArrowL_00"), PaneIn(ctx, row, "Pa_ArrowR_00")};
        l.text = {PaneIn(ctx, row, "T_Option_00"), PaneIn(ctx, row, "T_Text_00")};   // (design-menu-ux G1: their tint)
        l.box = {PaneIn(ctx, row, "W_Base_01"), PaneIn(ctx, row, "W_Base_03")};
        for (std::size_t j = 0; j < 2; ++j) {   // (row 355 (c): the layout's own bit, LayoutOwnShown)
            const bool now = l.box[j] != 0 && (Read<std::uint32_t>(l.box[j] + 0xa8) & 1u) != 0;
            l.box_own[j] = l.box[j] != 0 && LayoutOwnShown(&g_minus_box_seen[static_cast<std::size_t>(i)][j], now);
        }
        char anim[48];
        std::snprintf(anim, sizeof anim, "Pa_CoopMinus_00/Pa_List_%02d/Select", i);
        g_minus_line_frames[static_cast<std::size_t>(i)] = LookFrame(ctx, part, name, layout, anim);
    }
    {   // (design-menu-ux G1: the chat list's rows, the panes under the foot's: 7, 6 on a pack with 7 list panes)
        int chat_rows = 0;
        while (chat_rows + 1 < kLinePanes && g_minus_lists[static_cast<std::size_t>(chat_rows + 1)].pane != 0) ++chat_rows;
        g_chat_rows = std::max(1, chat_rows);
    }
    // (design-native-tabs-redesign P1: the frame's panel; its rows stand where the pack laid them, never moved)
    g_minus_panel = PaneIn(ctx, part, "N_CoopPanel_00");
    {
        static bool said_none = false;
        if (g_minus_panel == 0 && !said_none) said_none = true, LOG_INFO(Core, "coop: {}", CoopTabLayout::kNoPanelLine);
        if (g_minus_panel != 0) SetVisible(ctx, g_minus_panel, true);   // (stored shown: a null pane, draws nothing)
    }
    g_minus_pane_line.fill(-1), g_minus_pane_kind = {}, g_minus_foot_want = false;
    g_minus_lines = {}, g_minus_line_alpha.fill(1.0f), g_minus_rows_set.fill(-1.0f);
    g_minus_card = PaneIn(ctx, part, "P_CoopCard_00"), g_minus_card_vis = {};   // (the sheet: shown with the page)
    if (g_minus_card != 0) SetVisible(ctx, g_minus_card, false), g_minus_card_vis.shown = 0;
    LookPageKeys(ctx, part);
    if (found == kRows) g_minus_page = page, g_minus_part = part, g_minus_page_x = Read<float>(page + 0x6c);
    g_minus_help = PaneIn(ctx, part, "Pa_CoopHelp_00"), g_minus_help_text.clear(), g_minus_help_vis = {};
    if (g_minus_help != 0) SetVisible(ctx, g_minus_help, false), g_minus_help_vis.shown = 0;   // (shown with a help: ApplyMinusPage)
    // (row 339b: the heading's ornament, a part of the game's list separator; hidden until a heading shows)
    g_minus_deco = PaneIn(ctx, part, "Pa_CoopDeco_00");
    g_minus_keys_want = false;
    if (!IsPart(g_minus_deco)) g_minus_deco = 0;
    if (g_minus_deco != 0) SetVisible(ctx, g_minus_deco, false), g_minus_deco_vis = {};   // (the foot line: shown with FOOT)
    // (row 339b, 2b: the Players rows' hearts; the heart inside each is stored hidden in the game's layout: shown here
    // once, the part itself hidden until a row names a player)
    int hearts = 0, stored_visible = 0;
    g_minus_hearts_want = {}, g_minus_hearts_lit = {};
    for (int i = 0; i < CoopPauseTab::kHeartRows; ++i) {
        char name[24];
        std::snprintf(name, sizeof name, "Pa_CoopHeart_%02d", i);
        std::uint64_t& h = g_minus_hearts[static_cast<std::size_t>(i)];
        h = PaneIn(ctx, part, name);
        if (!IsPart(h)) h = 0;
        if (h == 0) continue;
        const std::uint64_t inner = PartLayout(part, name);
        const std::uint64_t node = PaneIn(ctx, inner, "N_InOut_00"), whole = PaneIn(ctx, inner, "P_HeartNormal_00");
        if (node == 0 || whole == 0) {
            h = 0;   // (not the heart this was made for: none, as an older pack)
            continue;
        }
        // (row 434: the node and whole heart are stored hidden in the game's own heart layout (its file select uses it
        // too), so they are made visible here; the part itself is put out by its own alpha, never hidden. A part stored
        // visible at alpha 0 (the pack since design-heart-ring-434 P2) is calculated every frame, but inner panes shown
        // now were skipped by the last calc: the heart is lit only after a present went by (state 2, as a primed one),
        // so they are never drawn uncalculated)
        const bool part_up = (Read<std::uint32_t>(h + 0xa8) & 1u) != 0;
        bool inner_shown = false;
        for (const std::uint64_t in : {node, whole}) {
            if ((Read<std::uint32_t>(in + 0xa8) & 1u) != 0) continue;
            SetVisible(ctx, in, true), inner_shown = true;
        }
        HeartLit& lit = g_minus_hearts_lit[static_cast<std::size_t>(i)];
        lit.vis = !part_up ? 0 : inner_shown ? 2 : 1;
        lit.primed = CoopFresh::Presents();
        CallAlpha(ctx, h, 0.0f), lit.alpha = 0.0f;
        ++hearts, stored_visible += part_up ? 1 : 0;
    }
    if (hearts != CoopPauseTab::kHeartRows) g_minus_hearts.fill(0);   // (all or none: never a heart on some rows only)
    LOG_INFO(Core, "coop: pause tab: the - menu's page: the Players rows' hearts {} ({} stored visible at alpha 0)",
             hearts == CoopPauseTab::kHeartRows ? "found" : "not in the pack (or not whole)", stored_visible);
    // (row 339b: the page's title, the game's item-name heading; its caption under the name is not ours: hidden for
    // good, so the heading's alignment stacks the name and its underline alone. Hidden until its words are set)
    g_minus_title = PaneIn(ctx, part, "Pa_CoopTitle_00"), g_minus_title_text.clear(), g_minus_title_vis = {};
    if (!IsPart(g_minus_title)) g_minus_title = 0;
    g_minus_column = PaneIn(ctx, part, "P_CoopColumn_00"), g_minus_column_vis = {};   // (row 339b: with the rows)
    if (g_minus_column != 0) SetVisible(ctx, g_minus_column, false), g_minus_column_vis.shown = 0;
    LOG_INFO(Core, "coop: pause tab: the - menu's page: the buttons' column panel {}", g_minus_column != 0 ? "found" : "not in the pack");
    if (g_minus_title != 0) {
        if (const std::uint64_t cap = PaneIn(ctx, PartLayout(part, "Pa_CoopTitle_00"), "Pa_Caption_00"); cap != 0) {
            SetVisible(ctx, cap, false);
        }
        SetVisible(ctx, g_minus_title, false), g_minus_title_vis.shown = 0;
    }
    // (row 339b: the empty-page message box, only in co-op's own screen's layout: the strip's is the game's own)
    // (P1: the note box is the frame's own Pa_CoopNote_00, in both hosts of the page, under the panel)
    g_minus_note = PaneIn(ctx, part, "Pa_CoopNote_00");
    if (!IsPart(g_minus_note)) g_minus_note = 0;
    g_minus_note_text.clear(), g_minus_note_vis = {};
    if (g_minus_note != 0) SetVisible(ctx, g_minus_note, false), g_minus_note_vis.shown = 0;   // (shown with a note)
    int frames = 0, anims = 0, line_frames = 0, line_anims = 0;
    for (const FocusFrame& q : g_minus_row_frames) frames += q.select != 0 ? 1 : 0, anims += q.anim != 0 ? 1 : 0;
    for (const FocusFrame& q : g_minus_line_frames) line_frames += q.select != 0 ? 1 : 0, line_anims += q.anim != 0 ? 1 : 0;
    LOG_INFO(Core, "coop: pause tab: the - menu's page (Pa_CoopMinus_00): {} of {} buttons, {} focus frames (W_Select_00, "
                   "{} Select animations), {} list rows ({} frames, {} Select animations), {}, {}, {}{}{}",
             found, kRows, frames, anims, lists, line_frames, line_anims,
             g_minus_help != 0 ? "the help's caption" : "no help caption (an older pack)",
             g_minus_note != 0 ? "the empty list's message box" : "no message box (an empty list's note on its line)",
             g_minus_deco != 0 ? "the heading's ornament (kept hidden)" : "no heading ornament (an older pack)",
             g_minus_title != 0 ? ", the page's title" : ", no page title (an older pack)",
             found == kRows ? "" : " (not used)");
}

// The strip's update, g_mutex: the page shown while one of ours is lit, its buttons those with words (MinusWords, set
// after the lock), the cursor on the Page's row. The tab whose words are due (-1 none).
// The control guide's probe (menu-polish-01113): once per opening, a second after our page shows, each guide part's
// place, flags, alpha and its words' drawn width, for the guide filler (A select, B back, ZL / ZR page) to place its
// entries as the game places its own. Read only.
void GuideProbe(std::uint64_t now) {
    static std::uint64_t shown_ms = 0;
    if (g_guide_logged || !g_minus_on.load()) {
        if (!g_minus_on.load()) shown_ms = 0;
        return;
    }
    if (shown_ms == 0) shown_ms = now;
    if (now - shown_ms < 1000) return;
    g_guide_logged = true;
    for (int i = 0; i < kGuideParts; ++i) {
        const GuidePart& g = g_guide[static_cast<std::size_t>(i)];
        if (g.part == 0) continue;
        LOG_INFO(Core, "coop: pause tab: guide {}: x {:.0f} y {:.0f} flags {:#x} words {:.0f} wide (icon {}, words {})", i,
                 Read<float>(g.part + 0x6c), Read<float>(g.part + 0x70), Read<std::uint32_t>(g.part + 0xa8),
                 g.words != 0 ? Read<float>(g.words + kPaneTextWidth) : -1.0f, g.icon != 0 ? "found" : "none",
                 g.words != 0 ? "found" : "none");
    }
}

int ApplyMinusPage(void* ctx, std::uint64_t gen) {
    if (gen != g_minus_page_gen) {   // (another opening, not looked up: never through the old one's panes)
        g_minus_vis = -1, g_map_hide = false, g_minus_on = false;
        return -1;
    }
    const std::uint64_t now = NowMs();
    GuideProbe(now);
    const int tab = g_minus_shown ? g_page.MinusTab() : -1;
    // (L back to the Map: ours stays shown, its last tab's rows, while it slides out to the right)
    const bool leaving = tab < 0 && g_minus_shown && g_minus_page_tab >= 0 && MinusSliding(now) &&
                         g_mslide_to.load() < 0 && g_mslide_from.load() >= 0;
    const bool on = (tab >= 0 || leaving) && g_minus_page != 0;
    g_map_hide = tab >= 0 && g_minus_page != 0;
    g_minus_on = on;   // (OwnMinusPageShown: no map-page marks over ours while it slides out either, review-01110-c)
    if (g_minus_page != 0) PlacePane(ctx, g_minus_page, g_minus_page_x + (on ? MinusSlideNow(now).page : 0.0f));
    if ((on ? 1 : 0) != g_minus_vis) {
        if (on) {
            for (const std::uint64_t q : g_minus_hide) SetVisible(ctx, q, false);
        }
        g_minus_page_keys.vis = -1;   // (shown again with the page as its list says)
        SetVisible(ctx, g_minus_page, on);
        g_minus_vis = on ? 1 : 0;
        LOG_INFO(Core, "coop: pause tab: the - menu's page {}", on ? kMinusTabNames[tab >= 0 ? tab : g_minus_page_tab] : "gone");
    }
    if (!on) {
        g_minus_page_tab = -1;
        FadeVisible(ctx, g_minus_note, g_minus_note_vis, false);
        FadeVisible(ctx, g_minus_card, g_minus_card_vis, false);
        return -1;
    }
    // (P1: the note box, the card and the rows are the page part's own panes: they slide with it, nothing placed)
    if (tab < 0) return -1;   // (leaving: its rows as they were)
    if (tab != g_minus_page_tab) {   // (another tab: its rows read again before they show)
        g_minus_page_tab = tab, g_minus_rows_ms = 0, g_minus_shown_rows = ~0u, g_minus_cursor_set = false;
        g_minus_pickable = 0, g_minus_unusable = 0, g_minus_words_picked = -1, g_minus_raw = false;   // (the last tab's pick not this one's cursor)
        g_minus_texts = {}, g_minus_help_text.clear(), g_minus_note_text.clear(), g_minus_title_text.clear();
    }
    if (const bool note = !g_minus_note_text.empty(); g_minus_note != 0) {
        FadeVisible(ctx, g_minus_note, g_minus_note_vis, note);
    }
    // (row 339b: the page's title, shown once MinusWords set its words)
    FadeVisible(ctx, g_minus_title, g_minus_title_vis, !g_minus_title_text.empty());
    // (the help: shown while what is selected has one, its words set by MinusWords)
    FadeVisible(ctx, g_minus_help, g_minus_help_vis, !g_minus_help_text.empty());
    std::uint32_t rows = 0;
    for (int r = 0; r < kRows; ++r) rows |= g_minus_texts[static_cast<std::size_t>(r)].empty() ? 0u : 1u << r;
    g_page.SetMinusRows(rows);
    if (rows != g_minus_shown_rows) {
        for (int r = 0; r < kRows; ++r) SetVisible(ctx, g_minus_buttons[static_cast<std::size_t>(r)], ((rows >> r) & 1u) != 0);
        g_minus_shown_rows = rows, g_minus_cursor_set = false;
    }
    // (row 339b: the column's panel behind the rows while any shows, as the System page's behind its buttons; owner6:
    // and behind the title and the help, which stand in the same column: the Mods tab has no rows)
    FadeVisible(ctx, g_minus_column, g_minus_column_vis,
                CoopPauseTab::ColumnPanelShown(rows, !g_minus_title_text.empty(), !g_minus_help_text.empty()));
    // The page's one cursor (player report 276), read from the Page at this update: the rows' (MinusRow) or, while
    // the list or a field's keys have the pad, the list's line (the Page's MinusLine, or co-op's menu's own pick and a
    // key as MinusWords read them). The frame and every alpha below come from it, so the outline is on the one row or
    // line shown bright or on none (the brightness came from MinusWords' pass, up to 250 ms after the frame moved).
    const bool in_list = g_page.MinusInList();
    const bool list_now = in_list || g_page.Typing() >= 0;
    const int picked = !g_minus_raw && in_list ? g_page.MinusLine() : g_minus_words_picked;
    // (owner6: in co-op's own menus' lists only a line that can be picked is framed, never a heading, note or empty pane)
    const int framed = g_page.Typing() < 0 ? CoopPauseTab::FramedLine(picked, g_minus_pickable, g_minus_raw) : picked;
    const CoopPauseTab::PageCursor cursor = CoopPauseTab::CursorAt(g_page.MinusRow(), rows, list_now, framed);
    const bool moved = !g_minus_cursor_set || !(cursor == g_minus_cursor);
    // (the frame itself is the button's own Select animation, as the game's buttons show it: lane R1 20261121-085053, the
    // pane alone made visible drew nothing, as PaCommonBtnThin_00's FunctionalAnimSelect / UnSelect key it and no
    // button controller plays them on the strip's copies; native, on CoopMenu_00, the game's may: stopped again every
    // at once when it did (SetFrame, A6). The framed one's Select at its last frame, the others' at its first.)
    const bool again = moved;
    std::string anim_why;
    for (int r = 0; r < kRows; ++r) {
        const std::size_t k = static_cast<std::size_t>(r);
        if (g_minus_buttons[k] == 0) continue;
        if (const char* why = SetFrame(ctx, g_minus_row_frames[k], r == cursor.frame_row, again)) {
            anim_why += std::string(anim_why.empty() ? "" : ", ") + "row " + std::to_string(r) + " " + why;
        }
    }
    for (int i = 0; i < kLinePanes; ++i) {
        const std::size_t k = static_cast<std::size_t>(i);
        if (g_minus_lists[k].pane == 0) continue;
        const int line_here = g_minus_pane_line[k];   // (P1: the line this pane shows, MapLines)
        if (const char* why = SetFrame(ctx, g_minus_line_frames[k], line_here >= 0 && line_here == cursor.frame_line, again)) {
            anim_why += std::string(anim_why.empty() ? "" : ", ") + "line " + std::to_string(i) + " " + why;
        }
    }
    if (moved) {
        if (!g_minus_anim_said || !anim_why.empty()) {
            g_minus_anim_said = anim_why.empty();
            LOG_INFO(Core, "coop: pause tab: the - menu's page: the focus frames by the Select animations: {}",
                     anim_why.empty() ? std::string("set") : anim_why);
        }
        LOG_INFO(Core, "coop: pause tab: the - menu's page: the cursor on {} {}", cursor.list ? "line" : "row",
                 cursor.list ? cursor.frame_line : cursor.frame_row);
        g_minus_cursor = cursor, g_minus_cursor_set = true;
    }
    // (owner6 review: the bright line is the framed one: a heading or note the menu reports picked is neither framed nor lit)
    for (int i = 0; i < kLinePanes; ++i) {
        g_minus_line_alpha[static_cast<std::size_t>(i)] = CoopPauseTab::MinusLineAlpha(i, g_minus_pickable, framed, list_now, g_minus_unusable);
    }
    // (P1: each slot's pane shows the line MapLines put there, drawn by its kind (CoopTabLayout::LookOf): the value's
    // box, the arrows (both on a choice, the right one alone on a button); the line picked bright)
    for (int i = 0; i < kLinePanes; ++i) {
        const std::size_t k = static_cast<std::size_t>(i);
        MinusList& l = g_minus_lists[k];
        if (l.pane == 0) continue;
        const int ln = g_minus_pane_line[k];
        const bool shown = ln >= 0 && !g_minus_lines[static_cast<std::size_t>(ln)].name.empty();
        FadeVisible(ctx, l.pane, l.vis, shown);
        if (!shown) continue;
        const CoopTabLayout::RowLook look = CoopTabLayout::LookOf(g_minus_pane_kind[k]);
        if (const int box = look.box ? 1 : 0; l.box_vis != box) {
            for (std::size_t j = 0; j < 2; ++j) {
                if (l.box[j] != 0) SetVisible(ctx, l.box[j], box != 0 && l.box_own[j]);
            }
            l.box_vis = box;
        }
        const bool split = l.arrow[0] != 0 && l.arrow[1] != 0;   // (each arrow its own pane; else both or none)
        const int arrows = split ? (look.arrow_l ? 1 : 0) | (look.arrow_r ? 2 : 0) : (look.arrow_l && look.arrow_r ? 3 : 0);
        if (l.arrows != 0 && l.arrows_vis != (arrows != 0 ? 1 : 0)) SetVisible(ctx, l.arrows, arrows != 0), l.arrows_vis = arrows != 0 ? 1 : 0;
        if (split && l.arrow_vis != arrows) {
            for (std::size_t j = 0; j < 2; ++j) SetVisible(ctx, l.arrow[j], ((arrows >> j) & 1) != 0);
            l.arrow_vis = arrows;
        }
        const float alpha = g_minus_line_alpha[static_cast<std::size_t>(ln)];
        if (l.alpha != alpha) CallAlpha(ctx, l.pane, alpha), l.alpha = alpha;
    }
    // (row 339b, 2b: a heart beside each Players row that names a player)
    for (std::size_t i = 0; i < g_minus_hearts.size(); ++i) {
        LightHeart(ctx, g_minus_hearts[i], g_minus_hearts_lit[i], g_minus_hearts_want[i], i);
    }
    WatchHeartsClose();
    // (P1: the sheet with the page; the foot line with FOOT; the ZL / ZR keys at FOOT's ends while the list pages)
    FadeVisible(ctx, g_minus_card, g_minus_card_vis, true);
    FadeVisible(ctx, g_minus_deco, g_minus_deco_vis, g_minus_foot_want);
    ApplyPageKeys(ctx, g_minus_keys_want, g_minus_line_alpha[g_minus_keys_bare ? 1 : 0], g_minus_keys_which);
    // (the rows: the framed one and the open section's bright, the others a little dim)
    for (int r = 0; r < kRows; ++r) {
        const std::size_t k = static_cast<std::size_t>(r);
        const float alpha = CoopPauseTab::MinusRowAlpha(cursor, r);
        if (g_minus_buttons[k] == 0 || g_minus_rows_set[k] == alpha) continue;
        CallAlpha(ctx, g_minus_buttons[k], alpha);
        g_minus_rows_set[k] = alpha;
    }
    // (every 250 ms, and at once after a press changed something: g_live_poke, the + page's own not up meanwhile)
    return NowMs() - g_minus_rows_ms >= 250 || g_live_poke.exchange(false) ? tab : -1;
}

// After the lock, on the strip's update: the page's words for `tab`, set through the placeholders (a row whose words
// cannot be set does not show): the tab's own rows (G3b: the Multiplayer tab's tree, the Lobby's top page, the Mods
// tab's none), and the list on the right: the page of the row under the cursor or open (MenuLines), the typing keys
// (TypingLines) or the Mods tab's page.
// Which lines can be picked go to the Page (SetMinusLines).
// What MinusWords last drew, for the play-test bridge's `menu` state (MinusNow; its own lock: read from any thread).
std::mutex g_minus_drawn_mutex;
CoopMenuState::Minus g_minus_drawn;
#ifdef _WIN32
BOOL CALLBACK FindGameWindow(HWND h, LPARAM out);   // (below: the mouse's)
#endif
// The game window's client size in pixels (the probe line's fit); false (0 x 0) where there is none.
bool GameClientSize(int* w, int* h) {
#ifdef _WIN32
    HWND window = nullptr;
    EnumWindows(FindGameWindow, reinterpret_cast<LPARAM>(&window));
    RECT rc{};
    if (window == nullptr || !GetClientRect(window, &rc)) return false;
    *w = rc.right, *h = rc.bottom;
    return true;
#else
    (void)w, (void)h;
    return false;
#endif
}

void MinusWords(void* ctx, std::uint64_t layout, std::uint64_t gen, int tab) {
    if (tab < 0 || tab >= kMinusTabs) return;
    // (design-menu-ux G3a: the Multiplayer tab's own rows are co-op's menu's tree, its page on the list)
    const bool tree = tab == static_cast<int>(MinusPage::kMultiplayer);
    // (design-menu-ux G3b: the Lobby tab's rows are CoopLobbyTab's top page, its pages on the list)
    const bool lobby = tab == static_cast<int>(MinusPage::kLobby);
    bool in_list = false;
    int row_now = -1;   // (the rows' cursor, for the help)
    {
        std::lock_guard lock(g_mutex);
        in_list = g_page.MinusInList();
        row_now = g_page.MinusRow();
    }
    const SessionView v = ViewNow();
    const bool mods = tab == static_cast<int>(MinusPage::kMods);
    std::vector<std::string> rows(kRows);   // (G3b: every tab's rows are its own: the tree's, the Lobby's, the Mods')
    rows.resize(kRows);
    // (the list: its lines, which can be picked, whether its moves are co-op's menu's own, the line picked)
    std::vector<ListLine> lines;
    std::uint32_t pickable = 0;
    bool raw = false, raw_back = false;
    int picked = -1;
    const int per_page = g_minus_lists[kLinePanes - 1].pane != 0 ? kMenuMost : kCells;
    std::string page_title;  // (the shown page's own title, a mod's name on the Mods tab; "" the tab's name)
    std::array<int, kMenuMost + 1> menu_rows{};   // (owner6: the menu's row of each line, g_mods_pane_rows)
    menu_rows.fill(-1);
    const auto menu_list = [&](const CoopPauseMenu::View& mv, int menu_tab, int* top, const std::string& head) {
        MenuList ml = FrameMenuLines(mv, menu_tab, *top, in_list, per_page);
        menu_rows = ml.rows;
        if (!mv.title.empty()) page_title = mv.title;
        for (std::size_t k = 0; k < ml.lines.size() && k < static_cast<std::size_t>(kLinePanes); ++k) {
            if (g_minus_lists[k].arrows == 0) TypedArrows(&ml.lines[k]);   // (no arrows in the row: typed, as before)
        }
        *top = ml.top;
        if (!head.empty()) ml.lines[0].name = CoopI18n::Tr(head);
        lines = ml.lines;
        raw = true;
        for (std::size_t k = 0; k < static_cast<std::size_t>(kLinePanes) && k < ml.rows.size(); ++k) {
            if (ml.selectable[k]) pickable |= 1u << k;
        }
        picked = ml.picked >= 0 ? ml.picked + 1 : -1;
    };
    std::string menu_help;   // (co-op's menu's or the Mods tab's help for their row picked)
    std::vector<bool> mods_pickable;
    int mods_selected = -1;
    bool mods_read = false;
    const std::uint64_t mods_sent = g_mods_sent.load();   // (before the view is built: a move after it makes it stale)
    bool lobby_fresh = true;   // (the Lobby's snapshot read below holds every press queued so far: NativeNow().fresh)
    if (mods) {
        CoopPauseMenu::View mv;
        if (CoopModsTab::View(&mv, &raw_back)) {
            menu_list(mv, -1, &g_minus_mods_top, "Mods");
            menu_help = CoopPauseTab::HelpWithNote(CoopI18n::Tr(mv.gold), mv.help);
            for (const CoopPauseMenu::Row& r : mv.rows) {
                mods_pickable.push_back(r.kind != CoopPauseMenu::RowKind::kHeading && r.kind != CoopPauseMenu::RowKind::kNote);
            }
            mods_selected = mv.selected, mods_read = true;
        }
    } else if (tree) {
        // (G3a: the buttons the first page's rows; the list the page of the button under the cursor (a preview,
        // Menu::Child) or, while it has the pad, the page the menu shows; the help that row's or that page's row's)
        const TreeButtons b = TreeRows(CoopPause::NativeFirst());
        rows = b.rows;
        const int mrow = b.menu_row[static_cast<std::size_t>(std::clamp(row_now, 0, kRows - 1))];
        // (native-tabs P5, A8: the list has the pad but the menu still on its first page (TreeFollow opens the button's
        // page at the pad's next read): the button's page as previewed, not one frame of the first page)
        if (in_list && CoopPause::NativePage() != CoopPauseMenu::Page::kMain) {
            const CoopPauseMenu::View mv = CoopPause::NativeView();
            int top = g_menu_top.load();
            menu_list(mv, -1, &top, "");
            g_menu_top = top;
            menu_help = mv.help;
        } else {
            int top = 0;
            menu_list(CoopPause::NativeChild(mrow), -1, &top, "");
            picked = -1;
            menu_help = !b.note.empty() ? b.note : CoopPause::NativeFirst(mrow).help;
        }
    } else if (lobby) {
        // (G3b: the buttons the Lobby's top page (Players / Chat / Let in); the list the page of the button under the
        // cursor (Tab::Preview) or, while it has the pad, the page open; out of a game the top page's one note, which
        // goes to the game's message box (NoteLine); the help that row's or that page's row's)
        const CoopLobbyTab::Native ln = CoopLobbyTab::NativeNow();
        lobby_fresh = ln.fresh;
        const TreeButtons b = TreeRows(ln.top);
        rows = b.rows;
        const int mrow = b.menu_row[static_cast<std::size_t>(std::clamp(row_now, 0, kRows - 1))];
        int top = 0;
        if (in_list && !ln.at_top) {
            top = g_lobby_top.load();
            menu_list(ln.page, -1, &top, "");
            g_lobby_top = top;
            menu_help = CoopPauseTab::HelpWithNote(CoopI18n::Tr(ln.page.gold), ln.page.help);
        } else if (mrow < 0) {
            menu_list(ln.top, -1, &top, "");
            picked = -1;
            menu_help = b.note;
        } else {
            const auto at = static_cast<std::size_t>(mrow);
            menu_list(at < ln.preview.size() ? ln.preview[at] : CoopPauseMenu::View{}, -1, &top, "");
            picked = -1;
            menu_help = at < ln.help.size() ? ln.help[at] : b.note;
        }
        std::lock_guard lock(g_mutex);
        g_lobby_rows = b.menu_row;
    }
    // (owner8: a field typed into on the tree's or the Lobby's page (co-op's menu's row, Say something): the list is its
    // typing keys, the on-screen keyboard the pad types with (the pad block's g_menu_typing_lines), the field's name and
    // text at its foot, as the list was before G3a put the tree's and the Lobby's pages first and the keys were never
    // drawn again. The page stays the menu's own (raw): its list keeps the pad, the keys are not the Page's lines)
    if (!mods && !v.typing_lines.empty()) {
        lines = v.typing_lines;
        picked = v.typing_key + 1;
        pickable = 0;
        for (std::size_t k = 1; k < lines.size() && k < 32; ++k) {
            if (!lines[k].name.empty() && !lines[k].note) pickable |= 1u << k;   // (P3: not the chat's history)
        }
        raw = true;
    }
    {   // (the bridge's `menu` state: what this page draws now; DetailLines' own page rule, coop_pause_tab.cpp)
        CoopMenuState::Minus drawn;
        drawn.open = true;
        drawn.tab = tab == static_cast<int>(MinusPage::kMultiplayer) ? "multiplayer" : mods ? "mods" : "lobby";
        drawn.view = "main";   // (G3b: the old views are gone; the bridge's readers still get the field)
        drawn.keys = !mods && !v.typing_lines.empty();   // (row 297: the typing keys drawn on the list)
        if (drawn.keys) {   // (its first line's value: what is typed, as drawn; counted, never given)
            const std::string& typed = v.typing_lines[0].value;
            drawn.typed_chars = static_cast<int>(std::count_if(typed.begin(), typed.end(), [](char c) {
                return (static_cast<unsigned char>(c) & 0xC0) != 0x80;   // (UTF-8: one per character)
            }));
        }
        drawn.row = row_now, drawn.list = in_list;
        std::lock_guard lock(g_minus_drawn_mutex);
        g_minus_drawn = std::move(drawn);
    }
    lines.resize(kLinePanes);
    // (row 365: no heading above the list: line 0 is the list's foot; row 370: shown only as a row, a name and its
    // value box (the browser's Refresh, co-op's state, a field's words), and picked only for that Refresh (last in the
    // pad's order: Page's FootOrder). The ZL / ZR keys follow the list's pages, not what the foot keeps)
    // (design-menu-ux G1: the chat's line 0 has no words, only its keys, each while there is more that way)
    const bool keys_paged = lines[0].paged && (!lines[0].name.empty() || lines[0].keys != 0);
    const std::uint8_t keys_shown = lines[0].keys != 0 ? lines[0].keys : keys_paged ? 3 : 0;
    lines[0] = CoopPauseTab::BottomHeading(lines[0], !mods && !v.typing_lines.empty());
    if (lines[0].act != RowAction::kBrowseRefresh) pickable &= ~1u;
    // (the help of what is selected: a row's, the list's line's, co-op's menu's or the Mods tab's; CoopPauseTab::MinusHelp)
    HelpAt at;
    at.tab = static_cast<MinusPage>(tab), at.list = in_list, at.typing = !v.typing_lines.empty();
    at.menu = menu_help;
    const std::string help_en = MinusHelp(at);
    // (a help past the caption's 4 lines: a page at a time, never cut with "...", HelpPager. Since fix-menu-help-fit-0141
    // every help of ours fits the 4 lines (i18n_test "help pages"), so the pager only turns a mod's own long About)
    std::string help;
    {
        static std::mutex pager_mutex;
        static HelpPager pager;
        std::lock_guard pager_lock(pager_mutex);
        help = pager.Shown(help_en.empty() ? std::string() : CoopI18n::Tr(help_en), NowMs());
    }
    // (the words: the rows' Coop_Minus_00..04, the lines' 05.. a name and a value each)
    std::array<std::string, kRows> texts{};
    for (std::size_t k = 0; k < texts.size(); ++k) texts[k] = rows[k];
    std::string note;   // (row 339b: the note shown in the message box, "" none)
    bool note_box = false, title_pane = false, panel = false;
    {
        std::lock_guard lock(g_mutex);
        note_box = g_minus_note != 0, title_pane = g_minus_title != 0, panel = g_minus_panel != 0;
    }
    CoopPauseTab::FrameMap frame;   // (P1: which pane shows which line, MapLines)
    std::string title;   // (row 339b: the page's title, its words translated one by one; "" none)
    if (const CoopPauseTab::PageTitleWords t = CoopPauseTab::PageTitle(tab); title_pane && t.tab != nullptr) {
        title = CoopI18n::Tr(t.tab);
        if (!page_title.empty()) title = page_title;   // (the open page's name, already in the player's language)
    }
    {
        std::lock_guard lock(g_live_mutex);
        static std::uint32_t epoch_seen = 0;
        if (const std::uint32_t e = g_minus_live_epoch.load(); e != epoch_seen) {
            epoch_seen = e;
            for (LiveSlot& l : g_minus_live) l.shown.clear();
        }
        const auto put = [&](int slot, const std::string& path, const std::string& words) {
            char label[20];
            std::snprintf(label, sizeof label, "Coop_Minus_%02d", slot);
            LiveSlot& l = g_minus_live[static_cast<std::size_t>(slot)];
            return LiveLookupIn(ctx, l, "LayoutMsg/MenuOverlay_00", label, gen) && LiveTextIn(ctx, layout, path, l, words);
        };
        // (a row's or a line's words fitted to their pane by the width the game drew them: once shown, read; too wide,
        // cut to what fits ("..."), read again at the next pass. One rule for every text box of the page)
        // (a row's or a line's words fitted to their pane by the width the game drew them: FitPut, one rule for every
        // text box of our pages)
        const auto fit_put = [&](int slot, const std::string& path, const std::string& words,
                                 const std::string& tail = "", const std::string& brief = "") {
            return FitPut(
                ctx, layout, path, g_minus_live[static_cast<std::size_t>(slot)], words,
                [&](const std::string& shown) { return put(slot, path, shown); }, tail, brief);
        };
        for (std::size_t k = 0; k < texts.size(); ++k) {
            if (texts[k].empty()) continue;
            char path[64];
            std::snprintf(path, sizeof path, "Pa_CoopMinus_00/Pa_Button_%02d/T_Btn_00", static_cast<int>(k));
            if (!fit_put(static_cast<int>(k), path, texts[k])) texts[k].clear();
        }
        // (row 339b: an empty list's note in the game's message box over the list, its line then not shown; the box
        // not there or its words not set: the line, as before)
        if (const int k = note_box ? NoteLine(lines) : -1; k >= 0) {
            ListLine& line = lines[static_cast<std::size_t>(k)];
            if (fit_put(kMinusNoteSlot, kMinusNotePath, line.name)) note = line.name, line.name.clear();
        }
        // (P1: the lines into the frame's slots; a line with no slot (cut) or no pane is neither shown nor picked)
        frame = CoopPauseTab::MapLines(lines, !note.empty(), keys_paged, !mods && !v.typing_lines.empty());
        if (static bool cut_said = false; frame.look.rows_cut > 0 && !cut_said) {
            cut_said = true;
            LOG_WARNING(Core, "coop: pause tab: the - menu's list: {} row(s) past the frame's slots not shown (a page "
                              "longer than 7 rows)", frame.look.rows_cut);
        }
        for (int i = 0; i < kLinePanes; ++i) {
            if (frame.line_pane[static_cast<std::size_t>(i)] < 0) lines[static_cast<std::size_t>(i)].name.clear(), pickable &= ~(1u << i);
        }
        if (static std::uint64_t probe_key = ~0ull; panel) {   // (the probe line once per page opening and tab)
            const std::uint64_t key = (std::uint64_t{g_minus_live_epoch.load()} << 8) | static_cast<std::uint64_t>(tab);
            if (key != probe_key) {
                probe_key = key;
                int w = 0, h = 0;
                GameClientSize(&w, &h);
                LOG_INFO(Core, "coop: {}", CoopTabLayout::ProbeLine(kMinusTabNames[tab], frame.look, CoopTabLayout::FitScale(w, h)));
            }
        }
        bool self_known = false;
        std::uint8_t self_number = 0;
        for (int p = 0; p < kLinePanes; ++p) {
            const int i = frame.pane_line[static_cast<std::size_t>(p)];
            if (i < 0) continue;
            ListLine& line = lines[static_cast<std::size_t>(i)];
            if (line.name.empty() || g_minus_lists[static_cast<std::size_t>(p)].pane == 0) {
                line.name.clear();
                pickable &= ~(1u << i);
                continue;
            }
            char path[64];
            std::snprintf(path, sizeof path, "Pa_CoopMinus_00/Pa_List_%02d/T_Option_00", p);
            const bool named = fit_put(kRows + 2 * p, path, line.name, line.name_tail, line.name_brief);
            std::snprintf(path, sizeof path, "Pa_CoopMinus_00/Pa_List_%02d/T_Text_00", p);
            const bool valued = fit_put(kRows + 2 * p + 1, path, line.value.empty() ? std::string(" ") : line.value);
            if (!named || !valued) line.name.clear(), pickable &= ~(1u << i);   // (a line without its words: not shown)
            if (!line.name.empty()) {   // (design-menu-ux G1: a chat name in its player's colour, the time dim, "New" gold)
                if ((CoopMenuTint::IsPlayer(line.tint) || CoopMenuTint::IsPlayer(line.value_tint)) && !self_known) {
                    self_known = true;
                    for (const CoopLobby::PlayerSeen& seen : CoopLobby::Now().players) {
                        if (seen.self) self_number = seen.number;
                    }
                }
                MinusList& l = g_minus_lists[static_cast<std::size_t>(p)];
                TintListText(ctx, l, 0, line.tint, self_number);
                TintListText(ctx, l, 1, line.value_tint, self_number);
            }
        }
        if (!title.empty() && !fit_put(kMinusTitleSlot, kMinusTitlePath, title)) title.clear();   // (not set: hidden)
        g_minus_live[kMinusHelpSlot].room = kHelpPlaceholder;
        if (!help.empty() && !put(kMinusHelpSlot, kMinusHelpPath, help)) help.clear();   // (no caption: none shown)
    }
    // (a Lobby press not run yet when its snapshot was read: these words are older than it; read again at the next
    // update, not at the 250 ms clock, until the snapshot holds every press: MinusWordsAgain)
    const bool again = CoopPauseTab::MinusWordsAgain(lobby, lobby_fresh);
    std::lock_guard lock(g_mutex);
    if (g_minus_page_tab != tab || g_page.MinusTab() != tab) {   // (another tab meanwhile: its own turn)
        if (again) g_live_poke = true;
        return;
    }
    g_minus_texts = texts, g_minus_rows_ms = NowMs();
    if (again) g_live_poke = true;
    g_minus_help_text = help;
    g_minus_note_text = note;
    g_minus_title_text = title;
    g_minus_keys_want = keys_paged;
    g_minus_keys_which = keys_shown;
    g_minus_hearts_want = std::array<bool, CoopPauseTab::kHeartRows>{};
    g_minus_pane_line = frame.pane_line, g_minus_pane_kind = frame.kind, g_minus_foot_want = frame.look.foot;
    g_minus_keys_bare = keys_paged && lines[0].name.empty();
    g_page.SetMinusLines(pickable, raw);
    g_page.SetMinusRawBack(raw_back);
    g_page.SetMinusRawBackKeeps(tree || lobby);   // (G3b: the Lobby's pages too, LobbyFollow)   // (G3a: B one page back; the module gives the buttons the pad, TreeFollow)
    if (mods_read) {
        g_mods_reading.Fill(mods_sent, std::move(mods_pickable), mods_selected);
        for (std::size_t i = 0; i < g_mods_pane_rows.size(); ++i) {   // (owner6: only a pane shown with a row to pick)
            g_mods_pane_rows[i].store(((pickable >> i) & 1u) != 0 ? menu_rows[i] : -1);
        }
    }
    g_page.SetMinusPageable(lobby && in_list);   // (G3b: ZL / ZR, the Lobby's Players' pages and the chat's views)
    for (int i = 0; i < kLinePanes; ++i) g_minus_lines[static_cast<std::size_t>(i)] = lines[static_cast<std::size_t>(i)];
    // (the cursor's part of what was read: the frames and the alphas from it at each update, ApplyMinusPage)
    std::uint32_t unusable = 0;
    for (std::size_t i = 0; i < lines.size() && i < 32; ++i) {
        if (lines[i].unusable) unusable |= 1u << i;
    }
    g_minus_pickable = pickable, g_minus_unusable = unusable, g_minus_words_picked = picked, g_minus_raw = raw;
}

CoopPauseTab::CharactersHop g_hop;
// The - menu's current category (menu manager +0x52c), -1 when the manager is not there.
int MinusCategoryNow() {
    const std::uint64_t manager = Read<std::uint64_t>(CoopRuntime::MainBase() + kMenuManager);
    return manager != 0 ? Read<std::int32_t>(manager + 0x52c) : -1;
}
std::atomic<bool> g_hop_on{false};   // (a hop to the Characters tab runs: OnPad taps L for it)
// Row 288: the Characters page's layouts are not in the game this run (coop_rando.h OutsideLayouts, set at the
// randomizer's Start): the page is held (CharactersHoldPad in OnPad, no hop) and the chat says why when it is asked for.
CoopPauseTab::CharactersHold g_characters_hold;   // (OnPad, the input thread)
bool CharactersHeld() {
    const CoopRando::Rando* r = CoopModsRuntime::Rando();
    return r != nullptr && r->LayoutsMissing();
}
void SayCharactersHeld(const char* how) {
    static std::atomic<bool> said{false};
    if (said.exchange(true)) return;   // (once a run: the line is also in the chat from the start)
    LOG_WARNING(Core, "coop: pause tab: the Characters page is held ({}): the menus' layout archive the game reads "
                      "has not its layouts (see the randomizer line at the start), opening it would crash the game",
                how);
    if (CoopRando::Rando* r = CoopModsRuntime::Rando(); r != nullptr) r->SayLayouts();
}
// F6 (coop_players_open.h): the - menu opened on our Multiplayer tab's Players view. g_players_mutex: the run (F6 on the
// window's or present's thread, OnPad on the input thread). g_players_no_tabs: a - menu opened without tabs of ours.
std::mutex g_players_mutex;
CoopPlayersOpen::Run g_players_run;
// Free play as the module last read it (SetFreePlay: our Link in a scene, no event, no load), when and at which present:
// stale by FreePlayFresh (coop_pause_tab.h: kFreePlayFreshMs old AND presents went on without a new stamp).
std::atomic<bool> g_free_play{false};
std::atomic<std::uint64_t> g_free_play_ms{0};
std::atomic<std::uint64_t> g_free_play_present{0};
// The game's event manager: an event (cutscene, talk, item get) runs while [[main + 0x4e94840] + 0x68] is set
// (lichii/hook/coop_live_events.h kEventStatePtr / kEventSession, docs/dungeons-boss.md). Read at each Minus press.
constexpr std::uint64_t kEventStatePtr = 0x4e94840, kEventSession = 0x68;
bool EventNow() {
    const std::uint64_t manager = Read<std::uint64_t>(CoopRuntime::MainBase() + kEventStatePtr);
    return manager != 0 && Read<std::uint64_t>(manager + kEventSession) != 0;
}
bool FreePlayNow() {
    return FreePlayFresh(g_free_play.load(), g_free_play_ms.load(), NowMs(), g_free_play_present.load(),
                         CoopFresh::Presents()) &&
           !EventNow();
}

// fix-emerald-menu-stuck-0141: the Key Items "open performance" an event opens the - menu for (coop_pause_tab.h
// PerformanceWatch). Each change logged (one line per guess: the step it stopped at, whether the strip's reveal began,
// whether the world ran under it, whether an event ran, Key Items' screen running it), and the backstop: a step stuck
// below 6 for kPerformanceStuckMs while B or A is pressed is set to 6, the game's own end of it, so the game's own
// close takes the next press and the event goes on.
CoopPauseTab::PerformanceWatch g_perf;           // (the strip's update)
std::atomic<std::uint64_t> g_perf_presses{0};    // B or A pressed (OnPad: a count of presses)
std::uint64_t g_perf_presses_seen = 0;           // (the strip's update)
std::atomic<std::uint64_t> g_perf_pad_last{0};   // (OnPad: the buttons at its last read)

void NotePerformancePress(std::uint64_t buttons) {
    const std::uint64_t down = buttons & ~g_perf_pad_last.exchange(buttons);
    if ((down & (kPadA | kPadB)) != 0) g_perf_presses.fetch_add(1);
}

void WatchOpenPerformance(std::uint64_t screen, int state) {
    const bool on = (state == 1 || state == 2) && Read<std::uint8_t>(screen + CoopPauseTab::kStripPerformance) == 1;
    if (!on && !g_perf.on) return;   // (most updates: no performance, nothing read)
    const std::uint64_t manager = Read<std::uint64_t>(CoopRuntime::MainBase() + kMenuManager);
    const std::uint64_t pouch = manager != 0 ? Read<std::uint64_t>(manager + kPouchObject) : 0;
    const int step = on && pouch != 0 ? Read<std::int32_t>(pouch + CoopPauseTab::kPouchStep) : -1;
    const std::uint64_t presses = g_perf_presses.load();
    // (a B or A counts only while an event runs: the performance is an event's menu and closes back to it, so a stale
    // +0x35d under a player's own - menu can never get 6 written; review of 224f7cff0)
    const bool pressed = presses != g_perf_presses_seen && EventNow();
    g_perf_presses_seen = presses;
    switch (CoopPauseTab::PerformanceNext(g_perf, on, step, pressed, NowMs())) {
    case CoopPauseTab::PerformanceAct::kSay:
        if (!on) {
            LOG_INFO(Core, "coop: pause tab: the Key Items open performance (an event's menu, #emerald): ended");
        } else {
            LOG_INFO(Core, "coop: pause tab: the Key Items open performance (an event's menu, #emerald): step {} of {} "
                           "(strip reveal {}, Key Items running it {}, world runs {}, event {})",
                     step, CoopPauseTab::kPerformanceDone,
                     Read<std::uint8_t>(screen + CoopPauseTab::kStripRevealBegun) != 0 ? "begun" : "not begun",
                     pouch != 0 && Read<std::uint8_t>(pouch + CoopPauseTab::kPouchReady) == 1 ? "yes" : "no",
                     CoopPauseWorld::WorldRuns() ? "yes" : "no", EventNow() ? "yes" : "no");
        }
        break;
    case CoopPauseTab::PerformanceAct::kUnstick: {
        const std::int32_t done = CoopPauseTab::kPerformanceDone;
        const bool wrote = pouch != 0 && CoopRuntime::Write(pouch + CoopPauseTab::kPouchStep, &done, sizeof done);
        LOG_INFO(Core, "coop: pause tab: the Key Items open performance (#emerald): step {} unchanged for {} s and B or "
                       "A pressed: {}",
                 step, CoopPauseTab::kPerformanceStuckMs / 1000,
                 wrote ? "set to 6, the game's own end of it (B or A closes the menu now)" : "not written");
        break;
    }
    case CoopPauseTab::PerformanceAct::kNone: break;
    }
}
// Customize Link with Character Select in the game: its screen is the home of Link's look, so on to the Characters tab
// (row 288: its layouts not in the game: no hop, the chat says why). Not under g_mutex.
void HopToCharacters() {
    if (CharactersHeld()) {
        SayCharactersHeld("Customize Link");
        return;
    }
    std::lock_guard lock(g_mutex);
    if (g_hop_on.load()) return;   // (one runs: nothing new over it)
    g_hop = {};
    g_hop_on = true;
    LOG_INFO(Core, "coop: pause tab: Customize Link: on to the Characters tab (Character Select's Customize screen)");
}

void MinusDecide(int tab, int row) {
    (void)row;
    if (tab != static_cast<int>(MinusPage::kMultiplayer) && tab != static_cast<int>(MinusPage::kLobby)) return;
    // (G3a: a button of the tree: its page on the list, which has the pad; TreeFollow opens it in the menu. G3b: the
    // Lobby's buttons alike, LobbyFollow. The Mods tab takes its own.)
    std::lock_guard lock(g_mutex);
    g_page.MinusEnterList();
    g_live_poke = true;
}

// The Mods tab's page told it shows, or no more (after the lock: the tab takes its own).
void FollowMods(bool shown) {
    if (shown == g_minus_mods_shown) return;
    g_minus_mods_shown = shown;
    if (shown) g_minus_mods_top = 0;
    CoopModsTab::MenuInput(shown ? HOS_COOP_MENU_SHOW : HOS_COOP_MENU_HIDE, 0, 0);
    LOG_INFO(Core, "coop: pause tab: the - menu's Mods page {}", shown ? "shown" : "gone");
}

// The map screen's update (UIMapMenuScreen): the Map page under ours hidden while ours shows and the strip still
// updates, shown again otherwise (the menu closed, L back to Map). One thread (that screen's).
void FollowMapUnder(void* ctx, std::uint64_t screen) {
    const std::uint64_t layout = Read<std::uint64_t>(screen + kScreenLayout);
    if (layout == 0) return;
    const int state = g_strip_state.load();
    const std::uint64_t now = NowMs();
    // (by wall time AND presents, menu-tab-0121: a held or hitching game's menu stays up, the Map's content hidden)
    const std::uint64_t strip_seen = g_strip_seen_ms.load();
    const bool up = strip_seen != 0 && now >= strip_seen && (state == 1 || state == 2) &&
                    !CoopFresh::Stale(now - strip_seen, 300, g_strip_seen_present.load(), CoopFresh::Presents());
    // (a slide between the Map and ours: the Map's content shown, moved with ours; else hidden under ours. Native:
    // the Map sequence plays the Map's own animations, nothing moved; hidden once CoopMenu_00 has been up a while)
    const bool native = g_minus_native_now.load();
    const bool sliding = !native && up && MinusSliding(now) && (g_mslide_from.load() < 0 || g_mslide_to.load() < 0);
    const bool want = MapUnderHidden(g_map_hide.load(), up, sliding, native, g_coop_open_ms.load(), g_coop_seen_ms.load(), now,
                                     g_coop_seen_present.load(), CoopFresh::Presents());
    // (row 355 (b): the Map is still the pause page (BG_00 shown), not the HUD's minimap MapType made it meanwhile)
    const auto menu_mode = [&] { return g_map_bg != 0 && (Read<std::uint32_t>(g_map_bg + 0xa8) & 1u) != 0; };
    const auto give_back = [&] {
        const bool menu = menu_mode();
        for (std::size_t i = 0; i < kMapContentPanes; ++i) {
            if (g_map_content[i] != 0 && MapPaneGiveBack(g_map_content_was[i], kMapContent[i].map_type_keyed, menu))
                SetVisible(ctx, g_map_content[i], true);
        }
        if (g_map_backdrop != 0) SetVisible(ctx, g_map_backdrop, g_map_backdrop_was);   // (row 355 (a): as it was)
    };
    // (looked up again with another layout, and at every opening of a Map screen at the same addresses: one freed and
    // made again there has its own panes, the old ones are gone and never touched again; CoopPauseTab::LayoutLookAgain)
    const int map_state = Read<std::uint8_t>(screen + kScreenState);
    const bool reopened = layout == g_map_layout && LayoutLookAgain(true, g_map_screen, g_map_state, screen, map_state);
    g_map_state = map_state;
    if (layout != g_map_layout || reopened) {
        // (row 364: another layout = the HUD screen made again; its old panes went with it, never written to; only the
        // reopened look-up below gives panes back, each found at its own address)
        if (g_map_hidden && !MapOldPanesTouched(g_map_layout, layout, reopened)) {
            LOG_INFO(Core, "coop: pause tab: the Map screen was made again (layout {:#x} -> {:#x}) while ours hid its "
                           "page: the old panes are gone with it, not touched",
                     g_map_layout, layout);
        }
        // (row 295: L from ours, native, opens the SAME Map screen again; the panes found where they were are the ones
        // we hid or moved, so they are given back here, or the Map page stays blank, its backdrop only, until the
        // menu is opened again. A pane at another address is a new one: never touched)
        int found = 0, back = 0;
        const std::uint64_t backdrop_was = g_map_backdrop;
        g_map_backdrop = FindOwnPane(ctx, layout, kMapBackdrop), g_map_bg = FindOwnPane(ctx, layout, kMapBg);
        const bool menu = menu_mode();
        for (std::size_t i = 0; i < kMapContentPanes; ++i) {
            const std::uint64_t was = g_map_content[i];
            g_map_content[i] = FindOwnPane(ctx, layout, kMapContent[i].name);
            found += g_map_content[i] != 0 ? 1 : 0;
            if (!reopened) continue;
            const MapPaneBack b =
                MapPaneOnLookAgain(was, g_map_content[i], g_map_hidden, g_map_content_was[i], g_map_sliding);
            if (b.place) PlacePane(ctx, g_map_content[i], g_map_content_x[i]);
            if (b.show && MapPaneGiveBack(true, kMapContent[i].map_type_keyed, menu)) {
                SetVisible(ctx, g_map_content[i], true), ++back;
            }
        }
        // (row 355 (a): the backdrop we showed, found where it was: its own bit back)
        if (reopened && g_map_hidden && g_map_backdrop != 0 && g_map_backdrop == backdrop_was) {
            SetVisible(ctx, g_map_backdrop, g_map_backdrop_was);
        }
        g_map_layout = layout, g_map_screen = screen, g_map_hidden = false, g_map_sliding = false;
        LOG_INFO(Core, "coop: pause tab: the Map page's content: {} of {} panes found (its backdrop BG_00 stays){}", found,
                 kMapContentPanes, back != 0 ? fmt::format(", {} hidden by us shown again", back) : std::string{});
    }
    // (the slide: each content pane's own x when it began, the offset added; given back when it ends)
    if (sliding != g_map_sliding) {
        if (sliding) {
            for (std::size_t i = 0; i < kMapContentPanes; ++i) {
                if (g_map_content[i] != 0) g_map_content_x[i] = Read<float>(g_map_content[i] + 0x6c);
            }
        } else {
            for (std::size_t i = 0; i < kMapContentPanes; ++i) {
                if (g_map_content[i] != 0) PlacePane(ctx, g_map_content[i], g_map_content_x[i]);
            }
        }
        g_map_sliding = sliding;
    }
    if (sliding) {
        const float off = MinusSlideNow(now).map;
        for (std::size_t i = 0; i < kMapContentPanes; ++i) {
            if (g_map_content[i] != 0) PlacePane(ctx, g_map_content[i], g_map_content_x[i] + off);
        }
    }
    if (want != g_map_hidden) {
        if (want) {
            for (std::size_t i = 0; i < kMapContentPanes; ++i) {
                const std::uint64_t q = g_map_content[i];
                g_map_content_was[i] = q != 0 && (Read<std::uint32_t>(q + 0xa8) & 1u) != 0;
                if (g_map_content_was[i]) SetVisible(ctx, q, false);
            }
            // (row 355 (a): the game's "page not open" glow under ours, not BG_00's black)
            g_map_backdrop_was = g_map_backdrop != 0 && (Read<std::uint32_t>(g_map_backdrop + 0xa8) & 1u) != 0;
            if (g_map_backdrop != 0) SetVisible(ctx, g_map_backdrop, true);
        } else {
            give_back();
        }
        g_map_hidden = want;
        LOG_INFO(Core, "coop: pause tab: the Map page's content under the - menu's page {} ({}){}",
                 want ? "hidden" : "shown again", g_map_backdrop != 0 ? "its not-open backdrop P_NotOpen_00 under ours"
                                                                      : "no P_NotOpen_00: BG_00 under ours",
                 !want && !menu_mode() ? ", the Map is the minimap now: MapType's panes left to it" : "");
    }
    // (row 295: the play-test bridge's menu.map_page, the panes as this update leaves them)
    int panes = 0, shown = 0;
    for (std::size_t i = 0; i < kMapContentPanes; ++i) {
        const std::uint64_t q = g_map_content[i];
        if (q == 0 || !kMapContent[i].counted) continue;
        ++panes;
        shown += (Read<std::uint32_t>(q + 0xa8) & 1u) != 0 ? 1 : 0;
    }
    g_map_page_panes = panes, g_map_page_shown = shown, g_map_page_ms = now;
    g_map_page_present = CoopFresh::Presents();
}

// Native mode, the strip's update (g_mutex): R took ours but CoopMenu_00 never came (another mod's Map.module, or the
// pack's not loaded): the Map again at once, so no tab of ours is lit over the Map page. By wall time AND presents
// (CoopMenuGivenUp, menu-tab-0121): a held or hitching game never gives up an open CoopMenu_00 (a blank page, no tab).
void MinusNativeWatch(std::uint64_t now) {
    static std::uint64_t ours_since = 0, ours_present = 0;
    if (g_page.MinusTab() < 0) {
        ours_since = 0;
        return;
    }
    const std::uint64_t presents = CoopFresh::Presents();
    if (ours_since == 0) ours_since = now, ours_present = presents;
    if (!CoopMenuGivenUp(ours_since, ours_present, g_coop_seen_ms.load(), g_coop_seen_present.load(), now, presents)) return;
    g_page.MinusToMap();
    ours_since = 0;
    LOG_INFO(Core, "coop: pause tab: the - menu: CoopMenu_00 did not open after R (a mod's Map sequence?): the Map again");
}

// Forget CoopMenu_00's page (g_mutex): the screen closed or unloaded, its panes are the game's to free.
void ForgetCoopMenu(const char* why) {
    if (g_coop_screen == 0) return;
    g_coop_screen = 0, g_coop_layout = 0, g_minus_screen = 0;
    g_minus_page = 0, g_minus_part = 0, g_minus_buttons = {}, g_minus_row_frames = {}, g_minus_line_frames = {};
    g_minus_hide.clear();
    for (MinusList& l : g_minus_lists) l = MinusList{};
    g_minus_page_keys = PageKeys{}, g_minus_panel = 0, g_minus_deco = 0;
    g_minus_help = 0, g_minus_vis = -1, g_minus_page_tab = -1, g_minus_cursor_set = false;
    g_minus_note = 0, g_minus_note_text.clear(), g_minus_note_vis = {};
    g_minus_title = 0, g_minus_title_text.clear(), g_minus_title_vis = {};
    g_minus_column = 0, g_minus_column_vis = {};
    g_minus_card = 0, g_minus_card_vis = {};
    g_map_hide = false, g_minus_on = false, g_coop_open_ms = 0;
    LOG_INFO(Core, "coop: pause tab: CoopMenu_00 {}: its page forgotten", why);
}

// One update of a screen of no kind of ours while the - menu's tabs are native: CoopMenu_00's (its layout has
// Pa_CoopMinus_00 and Key Items' W_Window_00; looked at each opening of a screen not ours yet, as SnailScreen):
// its page looked up for each opening, shown and filled from here.
void CoopMenuScreen(void* ctx, std::uint64_t screen) {
    const std::uint64_t layout = Read<std::uint64_t>(screen + kScreenLayout);
    if (layout == 0) return;
    // (looked at again at each opening of a screen not taken as ours: CoopPauseTab::ScreenPanes, row 262)
    static ScreenPanes layouts;
    static std::mutex layouts_mutex;
    const int state = Read<std::uint8_t>(screen + kScreenState);
    {
        // (looked at again at every opening: CoopMenu_00 may come at the addresses another screen just freed, Character
        // Select's Customize screen in run 4620f3e7, whose "not ours" was kept; its panes may come late in its opening)
        std::lock_guard lock(layouts_mutex);
        const bool ours = layouts.Update(layout, screen, state == 1 || state == 2, NowMs(), [&] {
            return FindOwnPane(ctx, layout, "Pa_CoopMinus_00") != 0 && FindOwnPane(ctx, layout, "W_Window_00") != 0;
        });
        if (!ours) return;
    }
    const std::uint64_t now = NowMs();
    const std::uint64_t gen = g_strip_gen_now.load();
    int words = -1;
    {
        std::lock_guard lock(g_mutex);
        if (state != 1 && state != 2) {
            if (screen == g_coop_screen) ForgetCoopMenu(state == 3 ? "closing" : "closed");
            return;
        }
        // (a new opening: another screen or layout, a gap in its updates (unloaded and made again at the same place),
        // or another strip opening)
        // (the gap by wall time AND presents, CoopMenuNewOpening: a game held by the play-test bridge or in a hitch is the
        // same opening; menu-tab-0121, its page forgotten and looked up again at every held step)
        const std::uint64_t presents = CoopFresh::Presents();
        const std::uint64_t seen = g_coop_seen_ms.exchange(now), seen_present = g_coop_seen_present.exchange(presents);
        if (CoopMenuNewOpening(g_coop_screen != 0, screen == g_coop_screen && layout == g_coop_layout && gen == g_minus_page_gen,
                               seen, now, seen_present, presents)) {
            ForgetCoopMenu("opened again");
            LookMinusPage(ctx, layout, gen);
            g_minus_screen = screen;
            // (not every pane there: said once by LookMinusPage; ApplyMinusPage shows nothing then, until it opens again)
            g_coop_screen = screen, g_coop_layout = layout, g_coop_open_ms = now;
            LOG_INFO(Core, "coop: pause tab: CoopMenu_00 opened (screen {:#x}, layout {:#x}): our page in it", screen, layout);
        }
        words = ApplyMinusPage(ctx, gen);
    }
    if (words >= 0) MinusWords(ctx, layout, gen, words);
}

std::atomic<int> g_slow_logged{0};   // (trace: slow updates of ours logged so far; row 462: the strip's and the pages' threads)

#ifdef _WIN32
BOOL CALLBACK FindGameWindow(HWND h, LPARAM out) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    char cls[64] = {};
    if (pid == GetCurrentProcessId() && IsWindowVisible(h) && GetClassNameA(h, cls, sizeof cls) > 0 &&
        CoopWindowBrand::IsGameWindowClass(cls)) {
        *reinterpret_cast<HWND*>(out) = h;
        return FALSE;
    }
    return TRUE;
}
#endif

// Player report 261: System's Longshot Settings button opens Longshot's own menu (the F1 / Insert menu, its every row, tab
// and help). The module asks Hookshot's menu for it through the export it already asks each tick (hos_coop_menu_wanted:
// HOS_COOP_MENU_WANT_LONGSHOT, patch 0037), which opens it as Insert does but without a key press: the menu reads its
// keys only while the game's window is in front, so the F1 this used to post to the window did nothing with the window
// behind (a pad in hand, a second screen) and had no way at all on Linux (SDL's window gets no messages). Now one
// call for both systems and any window. Longshot v4 has no hos_coop_menu tabs and never reads that want: there the
// game's own game_insert_menu_show (patches-v4 0045, through host_sym) opens its Insert menu (coop_longshot_menu.h).
constexpr bool CanOpenLongshotMenu() { return true; }
bool OpenLongshotMenu() {
    static const auto show = reinterpret_cast<CoopLongshotMenu::ShowFn>(CoopHostSym::Find(CoopLongshotMenu::kShowName));
    return CoopLongshotMenu::Open(show, &CoopPause::WantLongshotMenu);
}

#ifdef _WIN32   // (ReadCursor / ReadClientCursor read the left button on Windows only)
// (a test run's, LICHII_COOP_TEST_STATE=1 only: the left button as the file mouse.now in the game's folder says it,
// "1" down, "0" up, when the PC's own state does not show a test's injected clicks; read at most every 15 ms)
bool TestLeftButton(bool held) {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_TEST_STATE");
        return v != nullptr && v[0] == '1';
    }();
    if (!on) return held;
    static std::atomic<std::uint64_t> next{0};
    static std::atomic<int> said{-1};
    if (const std::uint64_t now = NowMs(); now >= next.load()) {
        next = now + 15;
        int v = -1;
        if (FILE* f = std::fopen((CoopRuntime::GameDir() / "mouse.now").string().c_str(), "rb")) {
            const int c = std::fgetc(f);
            v = c == '1' ? 1 : c == '0' ? 0 : -1;
            std::fclose(f);
        }
        said = v;
    }
    return said.load() < 0 ? held : said.load() == 1;
}
#endif

// The cursor over the game's picture, in the layout's units, with the game's window in front (false otherwise), and
// the left button.
bool ReadCursor(float* x, float* y, bool* left) {
#ifdef _WIN32
    static HWND window = nullptr;
    if (window == nullptr || !IsWindow(window)) {
        window = nullptr;
        EnumWindows(FindGameWindow, reinterpret_cast<LPARAM>(&window));
        if (window == nullptr) return false;
    }
    if (GetForegroundWindow() != window) return false;
    POINT p{};
    RECT rc{};
    if (!GetCursorPos(&p) || !ScreenToClient(window, &p) || !GetClientRect(window, &rc)) return false;
    if (p.x < 0 || p.y < 0 || p.x >= rc.right || p.y >= rc.bottom) return false;
    std::tie(*x, *y) = LayoutPoint(p.x, p.y, rc.right, rc.bottom);
    *left = TestLeftButton((GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) & 0x8000) != 0);
    return true;
#else
    (void)x, (void)y, (void)left;
    return false;   // (Longshot's mouse in the game's menus is Windows' only)
#endif
}

// owner6: a click on the Mods tab's list (Longshot's mouse: the game's cursor on the pane under it, its A 50 ms after the
// left button went down, mostly before it is let go). Only around a click (the left button down now or in the last
// 300 ms): the pad's own moves never meet the game's cursor, wherever Longshot left it. The pane's row is picked first
// (the tab's Select, before this read's A is sent); a pane with nothing to pick (empty, a heading, a note) takes no A.
void ModsClick(std::uint32_t* minus_moves) {
    float x = 0, y = 0;
    bool left = false;
    const std::uint64_t now = NowMs();
    if (ReadCursor(&x, &y, &left) && left) g_mods_left_ms = now;
    if (g_mods_left_ms == 0 || now - g_mods_left_ms > 300) return;
    const CoopPauseTab::GameFrame g = CoopPauseTab::GameFrameOf(FocusedShownNameOn(g_minus_screen.load()));
    if (g.line < 0 || g.line >= static_cast<int>(g_mods_pane_rows.size())) return;   // (not on the list: as before)
    const int row = g_mods_pane_rows[static_cast<std::size_t>(g.line)].load();
    if (row < 0) {
        *minus_moves &= ~Page::kMinusMoveA;   // (empty space: nothing happens)
        return;
    }
    if ((*minus_moves & Page::kMinusMoveA) != 0) {
        CoopModsTab::MenuInput(HOS_COOP_MENU_SELECT, row, 0);
        g_mods_sent.fetch_add(1);
    }
}

// The cursor over the game window's client area, 0 to 1 across it, and the left button (the title's mouse reads it,
// coop_title.cpp). False when the game's window is not in front or the cursor is off it.
bool ReadClientCursor(float* fx, float* fy, bool* left) {
#ifdef _WIN32
    static HWND window = nullptr;
    if (window == nullptr || !IsWindow(window)) {
        window = nullptr;
        EnumWindows(FindGameWindow, reinterpret_cast<LPARAM>(&window));
        if (window == nullptr) return false;
    }
    if (GetForegroundWindow() != window) return false;
    POINT p{};
    RECT rc{};
    if (!GetCursorPos(&p) || !ScreenToClient(window, &p) || !GetClientRect(window, &rc)) return false;
    if (p.x < 0 || p.y < 0 || p.x >= rc.right || p.y >= rc.bottom || rc.right <= 0 || rc.bottom <= 0) return false;
    *fx = static_cast<float>(p.x) / static_cast<float>(rc.right), *fy = static_cast<float>(p.y) / static_cast<float>(rc.bottom);
    *left = TestLeftButton((GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) & 0x8000) != 0);
    return true;
#else
    (void)fx, (void)fy, (void)left;
    return false;
#endif
}

// What changes the list's typing keys show: the fields, their cursors, the key and the letter picked. g_mutex.
std::uint64_t TypingHash() {
    std::string all;
    for (int f = 0; f < Page::kFields; ++f) all += g_page.Field(f).text() + '\n' + std::to_string(g_page.Field(f).cursor()) + '\n';
    all += std::to_string(g_page.TypingKey()) + '\n' + g_page.TypingLetter();
    return std::hash<std::string>{}(all);
}
// The mouse on the typing keys (the list's rows): a key pressed where the left button went down and came up; Longshot's
// own A for the click (it presses A for a click in the game's menus) is not a second press. g_mutex.
bool g_kb_held = false;
int g_kb_press = -1;
std::uint64_t g_kb_click_ms = 0;






// Settings and look: co-op's menu shows the view's page (CoopPause::OpenNative, no overlay) while the view shows, and
// shuts with it; then Link wears the look chosen (as the overlay's menu does when it closes). On the pad's thread, no
// lock of ours held (co-op's menu takes its own).
static void FollowMenuGo() {
    const int go = g_menu_go.exchange(-1);
    if (go < 0) return;
    CoopPause::NativeGo(static_cast<CoopPauseMenu::Page>(go));
    LOG_INFO(Core, "coop: pause tab: settings and look: on its {} page",
             CoopPauseMenu::PageWord(static_cast<CoopPauseMenu::Page>(go)));
}

// tree: the - menu's Multiplayer tab shows its tree (G3a): co-op's menu on its first page (kTabTree).
void FollowMenu(bool tree = false) {
    const int want = tree ? kTabTree : -1;
    const int open = g_menu_open.load();
    if (want == open) {
        if (want >= 0) FollowMenuGo();   // (the row's page already open: F1's run asked a page below it)
        return;
    }
    g_menu_open = want;
    if (want < 0) {
        g_menu_go = -1;
        CoopPause::CloseNative();
        CoopLook::ApplyOnUnpause();
        g_menu_list = false;
        {
            std::lock_guard lock(g_mutex);
            g_menu_typing_lines.clear();
            g_menu_keys_skip = 0;
        }
        LOG_INFO(Core, "coop: pause tab: settings and look: closed (Link wears the look chosen)");
    } else {
        if (open < 0) CoopPause::OpenNative(MenuTabPage(want), false);   // (the files' settings read once, as the view opens)
        else CoopPause::NativeGo(MenuTabPage(want));              // (another of its pages: no files or devices read)
        g_menu_top = 0;
        if (g_menu_host_rules.exchange(false)) CoopPause::NativeSelectHostRules();   // (the list keeps it shown)
        LOG_INFO(Core, "coop: pause tab: settings and look: {} on the list",
                 want < kMenuTabs ? kMenuTabNames[static_cast<std::size_t>(want)] : "the Multiplayer tab's tree");
        FollowMenuGo();
    }
    g_live_poke = true;
}

// design-menu-ux G3a: the tree's list has the pad exactly while co-op's menu shows a page under its first one. The pad
// onto the list (Right, A on a button: MinusDecide) opens the page of the button under the cursor in the menu (its row
// selected and decided, as on the first page); the menu back on its first page (B from the page a button opened, a
// game that ended under Your game) gives the pad to the buttons; the buttons with the pad and the menu elsewhere (Left
// on a row Left does not change, another tab): the menu back on its first page. On the pad's thread, no lock of ours.
void TreeFollow() {
    bool in_list = false;
    int row = 0;
    {
        std::lock_guard lock(g_mutex);
        in_list = g_page.MinusInList(), row = g_page.MinusRow();
    }
    if (!CoopPause::NativeOpen()) return;
    using P = CoopPauseMenu::Page;
    const bool first = CoopPause::NativePage() == P::kMain;
    const auto leave = [] {
        std::lock_guard lock(g_mutex);
        g_page.MinusLeaveList();
    };
    if (const int go = g_tree_go.exchange(-1); go >= 0) {   // (F1's page, ShowRunPage: opened as its button opens it)
        const P page = static_cast<P>(go);
        if (page == P::kCustomize && CoopPause::SnailHome()) {   // (Customize Link: Character Select's)
            CoopPause::NativeGo(P::kMain);
            HopToCharacters();
            return;
        }
        CoopPause::NativeGo(page);
        g_tree_entered = CoopPause::NativePage() != P::kMain;
        if (g_tree_entered) {
            std::lock_guard lock(g_mutex);
            g_page.MinusEnterList();
        } else if (in_list) {
            leave();
        }
        g_menu_top = 0, g_live_poke = true;
        return;
    }
    if (!in_list) {
        g_tree_entered = false;
        // (the Squadala window over the - menu, F5: its presses move the same menu, so its page stays while it shows; the
        // first page again once it closes)
        if (!first && !CoopPause::TabShown()) CoopPause::NativeGo(P::kMain), g_live_poke = true;
        return;
    }
    if (!first) {
        // (beside the Title screen row Customize Link is on Settings > You: with Character Select's Customize screen it
        // goes on to the Characters tab from there too, as the first page's button does)
        if (CoopPause::NativePage() == P::kCustomize && CoopPause::SnailHome() && !CoopPause::TabShown()) {
            CoopPause::NativeGo(P::kMain);
            HopToCharacters();
            g_tree_entered = false;
            leave();
            g_menu_top = 0, g_live_poke = true;
            return;
        }
        g_tree_entered = true;
        return;
    }
    if (g_tree_entered) {   // (back on the first page: the buttons have the pad, the cursor on the button it was on)
        g_tree_entered = false;
        leave();
        g_live_poke = true;
        return;
    }
    // (native-tabs P5, A7: the menu's row under the button from the menu as it is now, not as the last draw had it: a
    // note row that came between the draw and this press shifted it by one for that press)
    const std::array<int, kRows> rows = TreeRows(CoopPause::NativeFirst()).menu_row;
    const int mrow = row >= 0 && row < kRows ? rows[static_cast<std::size_t>(row)] : -1;
    if (mrow >= 0) {
        CoopPause::NativeInput(HOS_COOP_MENU_SELECT, mrow);
        CoopPause::NativeInput(HOS_COOP_MENU_CONFIRM);
    }
    if (CoopPause::NativePage() == P::kCustomize && CoopPause::SnailHome()) {   // (Customize Link: Character Select's)
        CoopPause::NativeGo(P::kMain);
        HopToCharacters();
    }
    g_tree_entered = CoopPause::NativePage() != P::kMain;
    if (!g_tree_entered) leave();   // (a row that opened no page: the buttons keep the pad)
    g_menu_top = 0, g_live_poke = true;
    LOG_INFO(Core, "coop: pause tab: the Multiplayer tab's button {}: {}", row,
             g_tree_entered ? CoopPauseMenu::PageWord(CoopPause::NativePage()) : "no page");
}

// design-menu-ux G3b: the - menu's Lobby tab, as TreeFollow for the Multiplayer tab: SHOW when it comes (with the
// chat's history rows this pack's list has room for, above the 2 entry rows), HIDE when it goes. A or Right on a button
// (MinusDecide: the list has the pad) opens that button's page (its row selected and decided); the tab back on its top
// page (B from the page a button opened, the page's player gone) gives the buttons the pad; Left on a row Left does not
// change, or the buttons with the pad while a page is open: the top page again (SHOW). Your game's Players and "NAME
// asks to join" and F6 open their page at once (g_lobby_open). Each step waits for the snapshot that has every press
// queued before it (Native::fresh). On the pad's thread.
void LobbyFollow(bool now, bool left) {
    if (!now) {
        if (g_lobby_shown) CoopLobbyTab::NativeInput(HOS_COOP_MENU_HIDE);
        g_lobby_shown = false, g_lobby_entered = false, g_lobby_open = 0;
        (void)CoopLobbyTab::TakeToMultiplayer();   // (P3: a jump the tab did not live to take is not kept)
        return;
    }
    if (!g_lobby_shown) {
        const int per_page = g_minus_lists[kLinePanes - 1].pane != 0 ? kMenuMost : kCells;
        g_lobby_chat_rows = per_page - 2;
        CoopLobbyTab::NativeInput(HOS_COOP_MENU_SHOW, g_lobby_chat_rows);
        g_lobby_shown = true, g_lobby_entered = false, g_lobby_top = 0, g_live_poke = true;
        if (left) {
            std::lock_guard lock(g_mutex);
            g_page.MinusLeaveList();
        }
        return;
    }
    const CoopLobbyTab::Native ln = CoopLobbyTab::NativeNow();
    bool in_list = false;
    int row = 0;
    std::array<int, kRows> rows{};
    {
        std::lock_guard lock(g_mutex);
        if (left) g_page.MinusLeaveList(), g_live_poke = true;
        in_list = g_page.MinusInList(), row = g_page.MinusRow();
        rows = g_lobby_rows;
    }
    if (!ln.fresh) return;   // (a press not run yet: the snapshot is older than it)
    const auto open = [&](int mrow, const char* why) {
        CoopLobbyTab::NativeInput(HOS_COOP_MENU_SELECT, mrow);
        CoopLobbyTab::NativeInput(HOS_COOP_MENU_CONFIRM);
        g_lobby_entered = true, g_lobby_top = 0, g_live_poke = true;
        LOG_INFO(Core, "coop: pause tab: the Lobby tab's row {}: its page ({})", mrow, why);
    };
    // (Players, or Let in: the top page's rows are Players / Chat / Let in, the last only while somebody asks; out of a
    // game one note, which opens nothing)
    if (const int want = std::exchange(g_lobby_open, 0); want != 0) {
        const std::size_t i = want == 2 ? 2 : 0;
        if (i < ln.top.rows.size() && ln.top.rows[i].kind == CoopPauseMenu::RowKind::kAction) {
            if (!ln.at_top) CoopLobbyTab::NativeInput(HOS_COOP_MENU_SHOW, g_lobby_chat_rows);   // (from the top)
            open(static_cast<int>(i), want == 2 ? "asks to join" : "Players");
            std::lock_guard lock(g_mutex);
            g_page.MinusEnterList();
            return;
        }
    }
    const auto leave = [] {
        std::lock_guard lock(g_mutex);
        g_page.MinusLeaveList();
    };
    if (!in_list) {
        if (!ln.at_top) CoopLobbyTab::NativeInput(HOS_COOP_MENU_SHOW, g_lobby_chat_rows), g_live_poke = true;
        g_lobby_entered = false;
        return;
    }
    if (!ln.at_top) {
        g_lobby_entered = true;
        return;
    }
    if (g_lobby_entered) {   // (back on the top page: the buttons have the pad, the cursor on the button it was on)
        g_lobby_entered = false;
        leave();
        g_live_poke = true;
        return;
    }
    const int mrow = row >= 0 && row < kRows ? rows[static_cast<std::size_t>(row)] : -1;
    if (mrow >= 0) {
        open(mrow, "a button");
        return;
    }
    leave();   // (a button that opens nothing: the buttons keep the pad)
}

// Where F1's run ends (kShowPlayers): its main view, or (page >= 0, the bridge's `menu open PAGE`: OpenMultiplayerOn)
// that page in the Multiplayer tab's tree; a Co-op settings group
// (G2b, design-menu-ux 3.1) on the Co-op settings row and then that group's page (FollowMenu's NativeGo).
void ShowRunPage(int page) {
    // (design-menu-ux G3b: the page opens in the Multiplayer tab's tree, as its button would open it; TreeFollow takes
    // it once co-op's menu is on the tab. The old views are gone.)
    using P = CoopPauseMenu::Page;
    const P go = page < 0 ? P::kMain : static_cast<P>(page);
    g_tree_go = static_cast<int>(go);
    LOG_INFO(Core, "coop: pause tab: F1: the Multiplayer tab's {} page, after {} Minus press(es) and {} tap(s)",
             CoopPauseMenu::PageWord(go), g_players_run.presses(), g_players_run.taps());
}




}  // namespace

void Init(const HosCoopApi* api) {
    g_api = api;
}

// (a test run's view, LICHII_COOP_TEST_STATE=1 only) The pause menu's 3D model's display type (TestState's pouch:
// 0 Equipment's Link, 1 an item, 4 none), and Settings and look's Link moved by the file model.now in the game's
// folder ("x drop z": its place set with a tester, MenuModel's kModelX, kModelDropY, kModelZ).
std::atomic<int> g_test_pouch{-9};
void TestPouch(std::uint64_t manager) {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_TEST_STATE");
        return v != nullptr && v[0] == '1';
    }();
    if (!on || manager == 0) return;
    const std::uint64_t obj = Read<std::uint64_t>(manager + kPouchObject);
    g_test_pouch = obj != 0 ? Read<std::int32_t>(obj + kPouchType) : -8;
    static std::uint64_t next = 0;
    if (NowMs() < next) return;
    next = NowMs() + 200;
    std::error_code ec;
    if (const std::filesystem::path mf = CoopRuntime::GameDir() / "model.now"; std::filesystem::exists(mf, ec)) {
        float x = 0, dy = 0, z = 0;
        if (FILE* in = std::fopen(mf.string().c_str(), "rb")) {
            if (std::fscanf(in, "%f %f %f", &x, &dy, &z) == 3) g_model_x = x, g_model_drop = dy, g_model_z = z, g_model_test = true;
            std::fclose(in);
        }
        std::filesystem::remove(mf, ec);
        LOG_INFO(Core, "coop: pause tab: test: the menu's Link at x {:.2f}, drop {:.2f}, z {:.2f}", x, dy, z);
    }
}

// The - menu research (ui-tabs-0119): with COOP_TEST_SCREEN_PROBE=1 every screen update is counted (Census) and the
// changes logged, with the menu manager's Plus and Minus categories. Off: one cached read of the variable.
static void CensusUpdate(std::uint64_t screen, std::uint64_t vtable_offset) {
    static const bool on = [] {
        const char* v = std::getenv("COOP_TEST_SCREEN_PROBE");
        return v != nullptr && v[0] == '1';
    }();
    if (!on) return;
    static std::mutex census_mutex;
    static Census census;
    Census::Menu m;
    if (const std::uint64_t manager = Read<std::uint64_t>(CoopRuntime::MainBase() + kMenuManager); manager != 0) {
        m.plus = Read<std::int32_t>(manager + kManagerPage);
        m.minus = Read<std::int32_t>(manager + 0x52c);
        m.minus_on = Read<std::uint8_t>(manager + 0x53c);
    }
    const int state = Read<std::uint8_t>(screen + kScreenState);
    std::vector<std::string> lines;
    {
        std::lock_guard lock(census_mutex);
        lines = census.Seen(vtable_offset, state, m, NowMs());
    }
    for (const auto& l : lines) LOG_INFO(Core, "coop: pause tab: {}", l);
}

void OnScreen(void* ctx, std::uint64_t screen) noexcept {
    try {
        if (screen == 0) return;
        const ScreenGuard guard;   // (a screen update run again by one of our game calls, on this thread: skipped)
        if (guard.Nested()) return;
        const std::uint64_t base = CoopRuntime::MainBase();
        const std::uint64_t vtable = Read<std::uint64_t>(screen);
        if (vtable < base) return;
        Facts f;
        f.kind = KindOf(vtable - base);
        CensusUpdate(screen, vtable - base);   // (the - menu research: only with COOP_TEST_SCREEN_PROBE=1)
        // party-hud-crash-c126: this runs in `screen`'s own update (patch 0030): `screen` is live by definition. The
        // one call into ANOTHER screen (the strip's update into the pages' g_pages_layout, below) asks
        // CoopNativeUi::ScreenLive for the pages' screen first. (No whole-update gate on the scene load: the game's
        // Sequence_IsLoadingBanc is on through the whole title, where Character Select's Customize screen runs.)
        SnailScreen(ctx, screen);             // (Character Select's Customize screen: co-op's customization in it)
        if (vtable - base == kMapMenuVtable && ctx != nullptr && CanCall()) FollowMapUnder(ctx, screen);
        if (f.kind == Kind::kOther) {
            // (native - tabs: co-op's own screen CoopMenu_00, our page in it)
            if (g_minus_native_now.load() && ctx != nullptr && CanCall()) CoopMenuScreen(ctx, screen);
            return;
        }   // (most updates: the HUD's and the other screens', once a frame each)
        if (f.kind == Kind::kStrip) {   // (row 199: any thread may ask whether the menu is up, GameMenuUp)
            g_strip_state = Read<std::uint8_t>(screen + kScreenState);
            WatchOpenPerformance(screen, g_strip_state.load());   // (fix-emerald-menu-stuck-0141)
            g_strip_seen_ms = NowMs();
            g_strip_seen_present = CoopFresh::Presents();
        }
        f.screen = screen;
        f.state = Read<std::uint8_t>(screen + kScreenState);
        if (f.kind != Kind::kBlocker) f.layout = Read<std::uint64_t>(screen + kScreenLayout);
        if (f.kind == Kind::kStrip) {
            f.tabs = static_cast<int>(Read<std::uint32_t>(screen + kStripTabs));
            f.mode = Read<std::int32_t>(screen + kStripMode);
            f.lit = Read<std::int32_t>(screen + kStripLit);
        } else if (f.kind == Kind::kPages) {
            if (const std::uint64_t manager = Read<std::uint64_t>(base + kMenuManager); manager != 0) {
                f.page = Read<std::int32_t>(manager + kManagerPage);
                f.asked = Read<std::int32_t>(manager + kManagerAsked);
                TestPouch(manager);
            }
        }
        if (f.kind == Kind::kPages) {
            g_pages_seen_ms = NowMs(), g_pages_seen_state = f.state, g_pages_seen_page = f.page;
            g_pages_seen_game_ms = CoopGameClock::NowMs();
            g_pages_seen_present = CoopFresh::Presents();
            CoopPauseWorld::PagesSeen(f.state, f.page);   // (fix-title-stuck-session-world-0144: the same read, given once)
        }
        // (back to the title: the question "Return to the title screen?" open, its first button, Title Screen, chosen
        // as the player's A on it would)
        if (f.kind == Kind::kBlocker && vtable - base == kSystemWindowVtable) {
            g_system_window_ms = NowMs();
            CoopPauseWorld::QuestionSeen();   // (fix-title-stuck-session-world-0144: the same read, given once)
            // fix-title-stuck-black-0144 item 1: the question's focused button now (the pad's A answers it): its yes
            // (Pa_Button_00, Title Screen) or the other one; 0: not read (no single focused button)
            const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
            const std::uint64_t focused = CoopModScreens::FocusedButton(read, screen);
            g_question_focus = focused == 0 ? 0 : CoopModScreens::ButtonName(read, focused) == "Pa_Button_00" ? 1 : 2;
        }
        // (fix-title-stuck-session-world-0144: nor before the world's hold is in force under the question, 1 s at most)
        if (f.kind == Kind::kBlocker && vtable - base == kSystemWindowVtable && f.state == 2 && g_drive.Phase() == 2 &&
            !CoopSceneFlow::Underway() && !CoopPauseWorld::TitleHoldPending() && ctx != nullptr &&
            CanCall()) {   // (rows 860 890: not in a map change)
            const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
            std::string names;
            std::uint64_t yes = 0;
            for (const std::uint64_t b : CoopModScreens::Buttons(read, screen)) {
                const std::string name = CoopModScreens::ButtonName(read, b);
                names += (names.empty() ? "" : ", ") + name;
                if (name == "Pa_Button_00") yes = b;
            }
            // fix-title-stuck-root-0144 item 7: the phase 0 line at the drive's answer
            if (CoopPauseWorld::TitleHoldOn()) LOG_INFO(Core, "{}", CoopPauseWorld::TitleAnswerLine(g_drive.Phase()));
            std::uint64_t took = 0;
            const bool called = yes != 0 && Call(ctx, CoopModScreens::kButtonDecide, yes, 0, 0, 0, 0, &took);
            LOG_INFO(Core, "coop: pause tab: back to the title: the question's buttons {}: Title Screen (Pa_Button_00) "
                           "chosen{}",
                     names, called && (took & 1) != 0 ? "" : " (it did not take it)");
            g_drive.Answered(CoopGameClock::NowMs(), called && (took & 1) != 0);
            if (called && (took & 1) != 0) CoopPauseWorld::AnswerSeen(CoopPauseWorld::Answer::kYes);   // (item 1)
        }
        std::vector<std::string> lines;
        Page::Do d;
        int minus_words = -1, minus_tab = -1, minus_decide = -1;   // (the - menu's page: after the lock)
        std::uint64_t gen = 0;
        const bool calls = ctx != nullptr && CanCall();
        const std::uint64_t update_t0 = NowMs();   // (trace: a slow update of ours is logged, below)
        std::uint64_t locked_ms = 0;
        {
            std::lock_guard lock(g_mutex);
            lines = g_probe.Seen(f, NowMs());
            // This opening's panes first, so the page is usable only with the panes of the screens updating now (an
            // undrawn page never takes System's A: MousePage -2).
            gen = g_page.Track(f);
            if (f.kind == Kind::kStrip) {   // (the - menu's tabs of ours, 0.11.9: the pack's in this opening)
                LookStrip(ctx, calls, f, gen);
                static const bool minus_tabs = [] {   // (on: the one home of co-op's pages; COOP_TEST_MINUS_TABS=0 off)
                    const char* v = std::getenv("COOP_TEST_MINUS_TABS");
                    return v == nullptr || v[0] != '0';
                }();
                g_page.SetMinusTabsUsable(minus_tabs && g_minus_ok && (g_minus_page != 0 || g_minus_native) && CanCall());
                g_page.SetMinusNative(g_minus_native);
                g_strip_gen_now = gen;
            }
            (void)g_page.MinusTabChanged();   // (G3b: no views to drop on a tab change; the flag is taken)
            if (f.kind == Kind::kPages) LookPages(ctx, calls, f, gen);
            if (f.kind != Kind::kBlocker) g_page.SetUsable(CanCall() && g_pages_ok && g_settings_button != 0);
            if (f.kind != Kind::kBlocker) {   // (Longshot Settings: its page, System's button and Longshot's settings)
                // (player report 261: the button opens Longshot's own menu; offered only where the module can open it)
                g_page.SetLongshotMenu(CanOpenLongshotMenu());
                g_page.SetSettingsUsable(g_page.Usable() && g_settings_button != 0 && g_page.LongshotMenu());
            }
            d = g_page.OnScreen(f, NowMs());
            g_mouse = g_page.MousePage();
            if (f.kind == Kind::kStrip && calls) {   // (the - menu's tabs of ours: set, kept after Map, their sound)
                if (d.set_minus) ApplyMinus(ctx, f, d);
                FollowMinus(ctx);
                ShowGameNames(ctx, f);
                // (its own page: shown, rows, cursor; native: from CoopMenu_00's own update)
                if (!g_minus_native) minus_words = ApplyMinusPage(ctx, gen);
                else MinusNativeWatch(NowMs());
                minus_tab = g_page.MinusTab(), minus_decide = g_page.TakeMinusDecide();
                if (const char* sound = g_page.TakeStripSound()) {   // (row 424: each sound on the screen that knows it)
                    const bool strip = CoopMenuNav::SoundOn(CoopMenuNav::SoundScreen::kStrip, sound) != nullptr;
                    const auto got = strip ? PlaySound(ctx, screen, CoopMenuNav::SoundScreen::kStrip, sound)
                                           : PlaySound(ctx, PagesSoundScreen(), CoopMenuNav::SoundScreen::kPages, sound);
                    // (row 777: no game call ran, so nothing played: kept for the strip's next update, not lost)
                    if (got == CoopModScreens::Sound::kNoCall) g_page.KeepStripSound(sound);
                }
                // (row 424 review: the module's own presses, the - menu's typing keys (tree_keys, lobby_keys) and a
                // refused A on System's button: Page::Sound queues them for the + pages' update, which does not come
                // while the - menu shows; played here on the + pages' screen instead)
                if (const char* sound = g_page.TakePagesSound()) {
                    if (PlaySound(ctx, PagesSoundScreen(), CoopMenuNav::SoundScreen::kPages, sound) ==
                        CoopModScreens::Sound::kNoCall) {
                        g_page.KeepPagesSound(sound);
                    }
                }
            }
            if (f.kind == Kind::kPages && calls) SystemButtons(ctx);
            if (f.kind == Kind::kPages && calls) {
                MenuModel(ctx, f, false);   // (G3b: no Settings and look view: the model shows on the tree's own page)
            }
            // (the menu sounds of the presses the module took: the game starts none for them)
            if (ctx != nullptr && CanCall() && f.kind == Kind::kPages) {
                if (const char* sound = g_page.TakePagesSound()) {
                    if (PlaySound(ctx, screen, CoopMenuNav::SoundScreen::kPages, sound) == CoopModScreens::Sound::kNoCall) {
                        g_page.KeepPagesSound(sound);
                    }
                }
            }
        }
        locked_ms = NowMs() - update_t0;
        for (const std::string& line : lines) LOG_INFO(Core, "{}", line);
        if (f.kind == Kind::kStrip && calls) {
            if (minus_words >= 0) MinusWords(ctx, f.layout, gen, minus_words);
            if (minus_decide >= 0) MinusDecide(minus_tab, minus_decide);
            // (the games on this network and the relay's rooms heard while the - page's Find a game shows)
            CoopLanNet::Look(false, NowMs());   // (G3b: the tree's Join a game page looks itself)
            CoopRoomList::Look(CoopRoomList::Viewer::kFindAGame, false, NowMs(), {});
        }
        // (the games on this network heard while their view shows; the listener closes a while after)
        if (f.kind == Kind::kPages) {
            CoopLanNet::Look(false, NowMs());   // (G3b: no game browser view; the tree's Join a game page looks itself)
            // (the relay's list left, the page gone or the Local tab: its asks stop; ViewNow asks while it shows)
            CoopRoomList::Look(CoopRoomList::Viewer::kFindAGame, false, NowMs(), {});
        }
        // (trace) A tester saw the screen stop for a moment as the Multiplayer page opened: an update of ours that
        // took long is logged, with the part under our lock (the page's calls) and the rest (the rows' words).
        if (const std::uint64_t took = NowMs() - update_t0; took >= 25 && g_slow_logged.load() < 20) {
            g_slow_logged.fetch_add(1);
            LOG_INFO(Core, "coop: pause tab: an update ({}) took {} ms: {} ms the page's calls, {} ms the rows' words",
                     f.kind == Kind::kPages ? "pages" : f.kind == Kind::kStrip ? "tab strip" : "other", took, locked_ms,
                     took - locked_ms);
        }
    } catch (...) {
        // (a log line or a look lost is all: the game's update goes on)
    }
}

// A run's pad read for CoopNavLock (its edges logged): true while the player's input is held.
static bool NavStep(CoopNavLock::Run r, bool on, std::uint64_t player) {
    return CoopNavLock::Step(r, on, player, CoopGameClock::NowMs(),
                             [](const std::string& line) { LOG_INFO(Core, "{}", line); });
}

// One pad read of the way back to the title (ToTitle): the buttons the game gets (the player's wait), or kNoStep when
// it is over. g_mutex. The rules are ToTitleDrive's; here the game is read, the taps held and the lines logged.
constexpr std::uint64_t kNoStep = ~0ull;
// Every time here is the game's clock (CoopGameClock), so the waits count the game's frames, not the wall's.
std::uint64_t ToTitleStep() {
    const int phase = g_drive.Phase();
    ToTitleDrive::In in;
    in.now = CoopGameClock::NowMs();
    const std::uint64_t now = in.now;
    // (a stamp the game's thread took after `now` was read is seen, not 2^64 ms old)
    const std::uint64_t pages_at = g_pages_seen_game_ms.load();
    in.seen = pages_at >= now || now - pages_at < 400, in.open = in.seen && g_pages_seen_state.load() == 2;
    // An event in our game (a talk, a cutscene, the save's arrival) with the pause menu shut: the menu cannot open
    // until it ends, so the wait is held (a long event does not use it up) and the player's buttons reach the game (a
    // talk waits for them). With the menu up (seen) nothing is held: then it is not the event that keeps it.
    // Rows 860 890 (coop_scene_flow.h): nor while a map change is underway (the game's scene load, or an event's map
    // change waiting for its load), menu up or not: the question's Title Screen answered then had the game delete the
    // map in the middle of the load. Held the same way (no tap, the wait not counted) until it has run.
    in.map_change = phase != 3 && CoopSceneFlow::ToTitleWaits(CoopSceneFlow::Underway());
    in.hold_pending = phase == 2 && CoopPauseWorld::TitleHoldPending();   // (fix-title-stuck-session-world-0144)
    in.event = phase == 1 && !in.seen && EventNow();
    in.underway = CoopSceneFlow::Underway();
    in.title = CoopTitle::Up() || CoopSave::TitleScreen();
    in.tap_held = now < g_tap_until, in.tap_wait = now < g_tap_next;
    in.on_system = g_pages_seen_page.load() == kSystemPage;
    in.on_title_button = phase == 1 && in.open && in.on_system && !in.tap_held && !in.tap_wait &&
                         FocusedShownName() == "Pa_Button_04";
    const ToTitleDrive::Out out = g_drive.Step(in);
    static int hold_logged = 0;
    if (out.hold_changed && hold_logged < 40) {
        ++hold_logged;
        LOG_INFO(Core, "coop: pause tab: back to the title: {}",
                 !out.hold       ? "on: the event or the map change ended"
                 : in.map_change ? "held: a map change is underway (the game's scene load or an event's map change)"
                 : in.hold_pending ? "held: System's question waits for the world held and quiet (at most 8 s)"
                                   : "held: an event runs (the pause menu opens after it)");
    }
    switch (out.line) {
    case ToTitleDrive::Line::none: break;
    case ToTitleDrive::Line::given_up:
        LOG_INFO(Core, "coop: pause tab: back to the title: given up (the menu did not get there)");
        break;
    case ToTitleDrive::Line::title_up:
        LOG_INFO(Core, "coop: pause tab: back to the title: the title is up: the way there is over");
        break;
    case ToTitleDrive::Line::a_on_title: LOG_INFO(Core, "coop: pause tab: back to the title: A on System's Title Screen"); break;
    case ToTitleDrive::Line::cursor_never:
        LOG_INFO(Core, "coop: pause tab: back to the title: the cursor never reached Title Screen (on {})", FocusedShownName());
        break;
    case ToTitleDrive::Line::answered_no_title: {
        LOG_INFO(Core, "coop: pause tab: back to the title: answered: the title did not come");
        // fix-trial-title-answered-stuck-0144 phase 0: the game's state at that moment, so the next case names its cause
        AnsweredNoTitleState st;
        const CoopSceneFlow::Flow flow = CoopSceneFlow::FlowNow();
        st.loading = flow.loading, st.event_load_waits = flow.event_load_waits;
        st.event = EventNow();
        st.pages_ago_ms = pages_at == 0 ? -1 : static_cast<std::int64_t>(pages_at >= now ? 0 : now - pages_at);
        st.pages_state = g_pages_seen_state.load(), st.page = g_pages_seen_page.load();
        st.menu = CoopPauseWorld::MenuName(CoopPauseWorld::RunsKind());
        st.world_runs = CoopPauseWorld::WorldRuns();
        CoopHook::MapView v;
        if (CoopHook::CurrentMapView(v) && v.link) {
            st.link = true, st.scene = v.scene, st.x = v.self[0], st.y = v.self[1], st.z = v.self[2];
        }
        st.made_5s = CoopObjects::MadeLately(5000);
        st.title_hold = CoopPauseWorld::TitleHoldOn(), st.title_taken = CoopPauseWorld::TitleHoldTaken();
        LOG_INFO(Core, "{}", AnsweredNoTitleLine(st));
        break;
    }
    }
    const auto tap = [&](std::uint64_t b, std::uint64_t hold_ms, std::uint64_t gap) {
        g_tap = b, g_tap_until = now + hold_ms, g_tap_next = now + hold_ms + gap;
        return b;
    };
    switch (out.tap) {
    case ToTitleDrive::Tap::over: g_tap = 0; return kNoStep;
    case ToTitleDrive::Tap::hold: g_tap = 0, g_tap_until = 0, g_tap_next = 0; return kNoStep;   // (the player's pad)
    case ToTitleDrive::Tap::keep: return g_tap;   // (a tap held)
    case ToTitleDrive::Tap::none: g_tap = 0; return 0;
    case ToTitleDrive::Tap::plus: g_tap = 0; return tap(kPadPlus, 80, 1500);
    case ToTitleDrive::Tap::right: g_tap = 0; return tap(kPadR, 80, 500);
    case ToTitleDrive::Tap::a: g_tap = 0; return tap(kPadA, 80, 300);
    case ToTitleDrive::Tap::down: g_tap = 0; return tap(kPadDown, 80, 250);
    }
    return kNoStep;
}

// The left stick's directions for our pages (CoopMenuNav::StickDirs: one at a time, held past its line until let go),
// and the d-pad bits the game's cursor gets for them where it follows ours (fix-owner7-stick-nav).
CoopMenuNav::StickDirs g_stick_dirs;
constexpr CoopMenuNav::StickBits kStickDirBits{kPadStickUp, kPadStickDown, kPadStickLeft, kPadStickRight};
constexpr CoopMenuNav::StickBits kDpadDirBits{kPadUp, kPadDown, kPadLeft, kPadRight};

std::uint64_t OnPad(std::uint64_t buttons, std::int32_t stick[4]) noexcept {
    try {
        NotePerformancePress(buttons);   // (fix-emerald-menu-stuck-0141: the pad as read, before any of ours)
        std::uint64_t in = buttons;
        if (stick != nullptr) {   // (the left stick as our rows' directions; nn::hid: y up)
            in |= g_stick_dirs.Bits(stick[0], stick[1], kStickDirBits);
        }
        if (std::uint64_t snail = 0; SnailPad(in, &snail)) {   // (Character Select's Customize screen)
            g_tree_ms = 0;   // (L6: no - menu tree on that screen)
            // (his screen moves on the d-pad's presses, which the driver follows (a repeat given as a press again):
            // the stick's are given as the d-pad's and its axes kept from the game, or his screen walked the axes at
            // its own stick speed beside the driver's marker. The right stick stays: it turns Link)
            if (stick != nullptr) stick[0] = 0, stick[1] = 0;
            return (snail & ~(kPadStickUp | kPadStickDown | kPadStickLeft | kPadStickRight)) |
                   CoopMenuNav::StickAsDpad(snail, kStickDirBits, kDpadDirBits);
        }
        bool typing = false;
        bool nav_held = false;   // (a run of ours presses the game's menu: CoopNavLock)
        std::uint64_t out = 0;
        std::string new_password, new_relay;
        int new_port = 0;
        bool relay_typed = false, room_name_typed = false;
        
        std::string new_room_name;
        // Settings and look: co-op's menu as it shows now (its page open for the view), and what the pad and the mouse
        // do to it (sent after our lock: co-op's menu takes its own)
        struct MenuEvent {
            int event, arg, arg2;
        };
        std::vector<MenuEvent> menu_events;
        std::vector<std::uint32_t> menu_keys, menu_chars;
        bool menu_back = false;
        // The - menu's page (0.11.9): its tab, and what its pad did (Page's Take*), done after our lock
        int minus_tab = -1, minus_line = -1, minus_page_step = 0;
        std::uint32_t minus_moves = 0;
        bool minus_list_back = false;
        CoopPauseMenu::View mv;
        if (g_menu_open.load() >= 0) mv = CoopPause::NativeView();
        // (Customize Link: a shield's part picked, Link turns his back, where the shield is)
        g_model_back = g_menu_open.load() == 0 && mv.selected >= 0 &&
                       MenuHeadingOf(mv, mv.selected).find("Shield") != std::string::npos;
        // Rows 860 890 (coop_scene_flow.h, (B)): in a session the world runs under the menu, so the game's own map change
        // can be waiting under it; the player's A on System's buttons (Title Screen, Load, ...) or on its question is
        // kept from the game until that load has run (it deleted the map in the middle of the load). Solo: WorldRuns is
        // false, nothing is kept.
        // fix-title-stuck-session-world-0144: and in a session with the option in force, A on System's question waits
        // until the world's hold under it is in force (hold_pending; solo: never).
        // fix-title-stuck-root-0144 item 3: A on System's buttons too (the latch begins at the page), until every key the
        // menu let go is held again and no actor was made in the last 1 s (at most 8 s).
        const bool world_runs = CoopPauseWorld::WorldRuns(), underway = CoopSceneFlow::Underway();
        const bool hold_pending = (in & kPadA) != 0 && CoopPauseWorld::TitleHoldPending();
        if ((in & kPadA) != 0 && ((underway && world_runs) || hold_pending)) {
            const std::uint64_t now = NowMs();
            const bool system = g_pages_seen_page.load() == kSystemPage &&
                                PagesUpFrom(g_pages_seen_ms.load(), now, g_pages_seen_present.load(), CoopFresh::Presents());
            const bool question = now - g_system_window_ms.load() < 400;
            if (CoopSceneFlow::KeepMenuPick(world_runs, underway, system || question, hold_pending, system || question)) {
                in &= ~kPadA;
                static std::atomic<int> said{0}, said_hold{0};
                if (!(world_runs && underway)) {
                    if (said_hold.fetch_add(1) % 600 == 0) {
                        LOG_INFO(Core, "coop: scene flow: A on System's question kept from the game: hold_pending (the "
                                       "world is not yet held and quiet; at most 8 s)");
                    }
                } else if (said.fetch_add(1) == 0 || said.load() % 600 == 0) {
                    LOG_INFO(Core, "coop: scene flow: A on {} kept from the game: a map change is underway under the "
                                   "running world (it goes through once the load has run)",
                             question ? "System's question" : "System's page");
                }
            }
        }
        // fix-title-stuck-black-0144 item 1: the pad's answer as given to the game (a press of A or B, after the keep
        // above), while System's question is up: A on its yes button / the other one / not read; B: No
        {
            static std::atomic<std::uint64_t> given_before{0};
            const std::uint64_t given = in & (kPadA | kPadB);
            const std::uint64_t pressed = given & ~given_before.exchange(given);
            if (pressed != 0 && g_drive.Phase() == 0 && NowMs() - g_system_window_ms.load() < 400) {
                const int focus = g_question_focus.load();
                CoopPauseWorld::AnswerSeen((pressed & kPadA) == 0 ? CoopPauseWorld::Answer::kNo
                                           : focus == 1           ? CoopPauseWorld::Answer::kYes
                                           : focus == 2           ? CoopPauseWorld::Answer::kNo
                                                                  : CoopPauseWorld::Answer::kUnread,
                                           (pressed & kPadA) != 0);
            }
        }
        // fix-title-stuck-root-0144 item 7: the pad's answer to System's question (its A given to the game), once a question
        if ((in & kPadA) != 0 && g_drive.Phase() == 0 && CoopPauseWorld::TitleHoldOn() &&
            NowMs() - g_system_window_ms.load() < 400) {
            static std::atomic<std::uint64_t> said_q{0};
            const std::uint64_t q = CoopPauseWorld::QuestionStartUs();
            if (q != 0 && said_q.exchange(q) != q) LOG_INFO(Core, "{}", CoopPauseWorld::TitleAnswerLine(0));
        }
        {
            std::uint64_t steps = kNoStep;
            if (g_drive.Phase() != 0) {
                std::lock_guard lock(g_mutex);
                steps = ToTitleStep();
            }
            // (CoopNavLock: held while it presses; its event-held wait (kNoStep) gives the player the pad: a talk
            // waits for their A)
            const bool held = NavStep(CoopNavLock::kToTitle, steps != kNoStep, buttons);
            if (steps != kNoStep) {
                FollowMenu();   // (Settings and look shut on the way: co-op's menu's page with it)
                return held ? CoopNavLock::Locked(steps, stick) : steps | buttons;   // (past the cap: the player's too)
            }
        }
        {
            std::lock_guard lock(g_mutex);
            const int typing_was = g_page.Typing();
            const std::uint64_t field_was = TypingHash();
            // (A on System's Longshot Settings button opens its page: the button's name read only while A is held)
            {   // (which of System's buttons of ours the game's cursor is on: their names, read only while A is held)
                int on = -1;
                // (only while the pause menu's pages update: closed, System's layout keeps its last focus, and every A
                // in the game read as one on our button and was kept from it: nobody could roll or talk, four
                // testers 2026-11-20)
                if ((in & kPadA) != 0 &&
                    PagesUpFrom(g_pages_seen_ms.load(), NowMs(), g_pages_seen_present.load(), CoopFresh::Presents())) {
                    on = OurSystemButtonFocused();
                }
                g_page.SetSystemButton(on);
            }
            if (g_page.Typing() >= 0) {
                const std::uint64_t now = NowMs();
                float x = 0, y = 0;
                bool left = false;
                if (ReadCursor(&x, &y, &left)) {
                    // (native-tabs P5, A11: the frame's slot under the mouse, the table's rects; lines 1.. the letter rows)
                    const int line = MinusLineAt(x, y);
                    const int key = line >= 1 && line - 1 < static_cast<int>(g_page.TypingRows().rows.size()) ? line - 1 : -1;
                    if (KbMouseMoved(x, y, now) && key >= 0) g_page.HoverKey(key);   // (A10: moved onto a row: it picks it)
                    if (left && !g_kb_held) g_kb_press = key;
                    if (!left && g_kb_held && key >= 0 && g_kb_press == key) {
                        g_page.PressKey(key);
                        g_kb_click_ms = now;
                    }
                    g_kb_held = left;
                }
                if (g_kb_held || now - g_kb_click_ms < 400) in &= ~kPadA;
            }
            // (typing just ended, by Enter, OK or +: an A a moment after is that same press again, as the game saw it
            // (Enter is A to it), not a new one: it opened the keyboard again on the search, a test run 2026-11-20)
            {
                const bool typing_now = g_page.Typing() >= 0;
                if (g_typing_seen && !typing_now) g_typing_end_ms = NowMs();
#ifdef _WIN32
                // (the PC key that ended it still held: the moment lasts until it is let go)
                if (!typing_now && NowMs() - g_key_end_ms.load() < 400 &&
                    ((GetAsyncKeyState(VK_RETURN) | GetAsyncKeyState(VK_ESCAPE)) & 0x8000) != 0) {
                    g_key_end_ms = NowMs();
                }
#endif
                g_typing_seen = typing_now;
                if (!typing_now && NowMs() - g_typing_end_ms < 300) in &= ~kPadA;
                // (ended by the PC's Enter or Esc: the game reads them as + and B too, and they came after the keyboard
                // shut: + shut the menu, a test run 2026-11-20. Not after the pad's B: its second B goes back a view)
                if (!typing_now && NowMs() - g_key_end_ms.load() < 400) in &= ~(kPadA | kPadB | kPadPlus);
            }
            // Settings and look: co-op's menu types into its row (A on Your name, Port, Relay...): the on-screen
            // keyboard, as the page's own fields have it (the pad's arrows over its keys, A presses one, B is Cancel, Y
            // deletes, + is OK; the mouse presses a key it is let go on). The PC's keys go to co-op's menu itself
            // (CoopPause::Key, Char). Nothing reaches the page or the game meanwhile.
            {
                const bool tree_keys = g_page.MinusTab() == static_cast<int>(MinusPage::kMultiplayer);   // (G3a: the tree's pages type too)
                // (G3b: the Lobby's Say something: CoopPause::Key / Char hand its keys to CoopLobbyTab first)
                // (native-tabs P3, L1 / L2: only while it is typed with the pad: with a keyboard the tab's own page shows)
                const bool lobby_keys = g_page.MinusTab() == static_cast<int>(MinusPage::kLobby) && CoopLobbyTab::PadKeysTaken();
                const bool menu_typing = CoopPauseTab::MenuKeysOn(g_page.MinusTab(), g_page.Typing(),
                                                                  tree_keys || lobby_keys,
                                                                  mv.typing || lobby_keys);   // (row 297)
                const std::uint64_t now = NowMs();
                if (g_menu_typed_last && !menu_typing) {
                    // (the press that ended it, still held now (+, B, A on OK, Enter): not the page's or the game's.
                    // The masks above start at the next read; this one too, or + shut the pause menu, a test run)
                    g_key_end_ms = now, g_typing_end_ms = now;
                    in &= ~(kPadA | kPadB | kPadPlus);
                }
                if (!g_menu_typed_last && menu_typing) {
                    g_menu_key = CoopMenuNav::KeyRowsHome(CoopMenuNav::MakeKeyRows(kMenuLetters));   // (the q row)
                    g_menu_letter = 0, g_menu_caps = false, g_menu_keys_repeat.Forget(in);
                }
                g_menu_typed_last = menu_typing;
                const std::uint64_t mdown = in & ~g_menu_pad_last;
                g_menu_pad_last = in;
                if (menu_typing) {
                    // (the letter rows of every letter co-op's menu offers; the menu takes only those its row allows)
                    static const CoopMenuNav::KeyRows kMenuKeys = CoopMenuNav::MakeKeyRows(kMenuLetters);
                    const int nrows = static_cast<int>(kMenuKeys.rows.size());
                    const auto press = [&](int row) {   // (A on a letter row: its letter typed)
                        g_menu_key = row;
                        CoopMenuNav::KeyRowsStep(0, 0, false, kMenuKeys, &g_menu_key, &g_menu_letter);
                        if (const char c = CoopMenuNav::KeyAt(kMenuKeys, g_menu_key, g_menu_letter, g_menu_caps); c != 0) {
                            menu_chars.push_back(static_cast<unsigned char>(c));
                        }
                        g_page.Sound(CoopMenuNav::kSoundDecide);
                    };
                    float x = 0, y = 0;
                    bool left = false;
                    if (ReadCursor(&x, &y, &left)) {   // (a click on a key's row presses it, as on the page's fields)
                        // (native-tabs P5, A11: the frame's slot under the mouse; the letter rows under the chat's history)
                        const int line = MinusLineAt(x, y) - 1 - g_menu_keys_skip;
                        const int key = line >= 0 && line < nrows ? line : -1;
                        if (KbMouseMoved(x, y, now) && key >= 0 && key != g_menu_key) {   // (A10: moved onto a row picks it)
                            g_menu_key = key;
                            CoopMenuNav::KeyRowsStep(0, 0, false, kMenuKeys, &g_menu_key, &g_menu_letter);
                            g_page.Sound(CoopMenuNav::kSoundMove);
                        }
                        if (left && !g_kb_held) g_kb_press = key;
                        if (!left && g_kb_held && key >= 0 && g_kb_press == key) press(key), g_kb_click_ms = now;
                        g_kb_held = left;
                    }
                    std::uint64_t d = mdown;
                    if (g_kb_held || now - g_kb_click_ms < 400) d &= ~kPadA;
                    // (one cursor model, coop_menu_nav.h, as the - page's keys: up and down the letter row, round on a
                    // fresh press only; Left and Right the letter in it, round held too; a held direction repeats)
                    constexpr std::uint64_t kKeyDirs = kPadUp | kPadDown | kPadLeft | kPadRight | kPadStickUp |
                                                       kPadStickDown | kPadStickLeft | kPadStickRight;
                    std::uint64_t held_again = 0;
                    const std::uint64_t dirs = g_menu_keys_repeat.Presses(in, now, kKeyDirs, &held_again) & kKeyDirs;
                    const int dr = (dirs & (kPadDown | kPadStickDown)) != 0 ? 1 : (dirs & (kPadUp | kPadStickUp)) != 0 ? -1 : 0;
                    const int dc = (dirs & (kPadRight | kPadStickRight)) != 0 ? 1 : (dirs & (kPadLeft | kPadStickLeft)) != 0 ? -1 : 0;
                    if (CoopMenuNav::KeyRowsStep(dr, dc, (held_again & (kPadUp | kPadDown | kPadStickUp | kPadStickDown)) != 0,
                                                 kMenuKeys, &g_menu_key, &g_menu_letter)) {
                        g_page.Sound(CoopMenuNav::kSoundMove);
                    }
                    if ((d & kPadA) != 0) press(g_menu_key);
                    if ((d & kPadB) != 0) menu_keys.push_back(0x1B);
                    if ((d & kPadY) != 0) menu_keys.push_back(0x08);
                    if ((d & kPadX) != 0 && kMenuKeys.caps) g_menu_caps = !g_menu_caps, g_page.Sound(CoopMenuNav::kSoundMove);
                    if ((d & kPadPlus) != 0) menu_keys.push_back(0x0D);
                    // (the keys' foot: the field typed into, its name and text: the Lobby's Say something from the
                    // Lobby's page (owner8: co-op's menu's view is the tree's, not that page), else co-op's menu's row)
                    const CoopPauseMenu::View fv = lobby_keys ? CoopLobbyTab::NativeNow().page : mv;
                    // (native-tabs P3, L2, B8: Say something's keys keep the chat's last lines above them, the slots the
                    // letter rows leave; the typed text on FOOT)
                    const std::vector<CoopPauseMenu::Row> history =
                        lobby_keys ? CoopLobbyTab::TypingHistory(fv, CoopLobbyTab::HistoryAboveKeys(nrows))
                                   : std::vector<CoopPauseMenu::Row>{};
                    const bool sel_ok = fv.selected >= 0 && static_cast<std::size_t>(fv.selected) < fv.rows.size();
                    std::vector<ListLine> lines = KeyLines(kMenuKeys, g_menu_key, g_menu_letter, g_menu_caps);
                    lines[0] = {sel_ok ? fv.rows[static_cast<std::size_t>(fv.selected)].name : std::string("Type"),
                                sel_ok ? fv.rows[static_cast<std::size_t>(fv.selected)].value : std::string()};
                    // (the field's text is the player's own, a letter is not the table's word; a mod setting's caption is the mod's)
                    lines[0].own_value = true;
                    lines[0].own_name = sel_ok && fv.rows[static_cast<std::size_t>(fv.selected)].own_name;
                    const auto same = [](const std::vector<ListLine>& a, const std::vector<ListLine>& b) {
                        if (a.size() != b.size()) return false;
                        for (std::size_t i = 0; i < a.size(); ++i) {
                            if (a[i].name != b[i].name || a[i].value != b[i].value || a[i].arrows != b[i].arrows) return false;
                        }
                        return true;
                    };
                    if (!history.empty()) {
                        std::vector<ListLine> with(std::max(lines.size(), 1 + history.size() + static_cast<std::size_t>(nrows)));
                        with[0] = lines[0];
                        for (std::size_t h = 0; h < history.size(); ++h) {
                            ListLine& l = with[h + 1];
                            l.name = history[h].name, l.value = history[h].value;
                            l.own_name = l.own_value = true;   // (said as typed; notices already in the player's language)
                            l.tint = history[h].tint;
                            l.note = true;   // (read, never picked: the pad's cursor is on the keys)
                        }
                        for (int k = 0; k < nrows && k + 1 < static_cast<int>(lines.size()); ++k) {
                            with[history.size() + 1 + static_cast<std::size_t>(k)] = lines[static_cast<std::size_t>(k) + 1];
                        }
                        lines = std::move(with);
                    }
                    if (!same(lines, g_menu_typing_lines) || dr != 0) g_live_poke = true;
                    g_menu_keys_skip = static_cast<int>(history.size());
                    g_menu_typing_lines = std::move(lines);
                    in = 0;   // (the page sees no press: B is typing's Cancel, not the view's Back)
                    // (the list's own view of the mouse kept current meanwhile: the keys are its lines, and the last
                    // key clicked (OK) read as a move onto the line under it once typing ended, picking that part, so
                    // the next A opened its mixer: a test run, 2026-11-20)
                    g_cells_mouse_x = x, g_cells_mouse_y = y, g_cells_held = left;
                    g_cells_press = -1;
                } else if (!g_menu_typing_lines.empty()) {
                    g_menu_typing_lines.clear();
                    g_menu_keys_skip = 0;
                    g_live_poke = true;
                }
            }
            // (the hop's and F6's runs: while one runs the game and our page get its taps only, no stick (CoopNavLock);
            // nav_held keeps the sticks off below)
            if (NavStep(CoopNavLock::kCharacters, g_hop_on.load(), buttons)) in = 0, nav_held = true;
            {   // F6: the - menu on our Multiplayer tab, Players view (coop_players_open.h): the game's own Minus, R, L
                std::lock_guard players_lock(g_players_mutex);
                if (NavStep(CoopNavLock::kPlayers, g_players_run.On(), buttons)) in = 0, nav_held = true;
                if (g_players_run.On()) {
                    CoopPlayersOpen::Seen seen;
                    seen.strip_open = g_page.MinusStripOpen();
                    seen.our_tab = g_page.MinusTab();
                    // (this opening's lookup of our tabs: LookStrip for the strip's opening now, else not known yet)
                    seen.tabs = !(g_strip_looked && g_strip_gen == g_strip_gen_now.load()) ? CoopPlayersOpen::Tabs::kUnknown
                                : g_minus_ok                                                ? CoopPlayersOpen::Tabs::kYes
                                                                                            : CoopPlayersOpen::Tabs::kNo;
                    seen.free_play = !seen.strip_open && FreePlayNow();
                    seen.blocked = g_page.Typing() >= 0 || CoopHookshot::ChatOpen() || g_hop_on.load();
                    const bool was_open = g_players_run.opened_after_second();
                    switch (g_players_run.Next(seen, CoopGameClock::NowMs())) {
                    case CoopPlayersOpen::Step::kPressMinus: in |= kPadMinus; break;
                    case CoopPlayersOpen::Step::kTapL: in |= kPadL; break;
                    case CoopPlayersOpen::Step::kTapR: in |= kPadR; break;
                    case CoopPlayersOpen::Step::kShowPlayers:
                        // tabs-card-0121 (rc4 shots 19-25: F1 logged 'Join view', every page drawn the main one): the
                        // run's last R moved the tab at an earlier pad and the strip's update had not yet taken that
                        // change (MinusTabChanged: back to the main view), so it undid the view set here. The run's view
                        // is the one for the tab it landed on: the change is taken now.
                        (void)g_page.MinusTabChanged();
                        if (g_players_to_main.load()) {
                            ShowRunPage(g_run_page.exchange(-1));   // (it says which view)
                        } else {
                            WantLobby(1, NowMs());   // (design-menu-ux G3b: the Lobby tab's Players page, as Your game's row)
                            LOG_INFO(Core, "coop: pause tab: F6: to the Lobby tab's Players page, after {} Minus press(es) and {} tap(s)",
                                     g_players_run.presses(), g_players_run.taps());
                        }
                        break;
                    case CoopPlayersOpen::Step::kNoTabs:
                        g_players_no_tabs = true;
                        LOG_INFO(Core, "coop: pause tab: F6/F1: the - menu has no tabs of ours (build the puppet pack "
                                       "again): F6 shows the list over the picture, F1 Longshot's menu with co-op's tabs");
                        if (g_players_to_main.load()) OpenLongshotMenu();   // (F1: its menu, as before, co-op's tabs in it)
                        break;
                    case CoopPlayersOpen::Step::kNotFree:
                        LOG_INFO(Core, "coop: pause tab: F6: not in free play (an event, a load or another screen): "
                                       "Minus not pressed ({} pressed before)", g_players_run.presses());
                        break;
                    case CoopPlayersOpen::Step::kGiveUp:
                        LOG_INFO(Core, "coop: pause tab: F6: given up (the - menu did not come, was shut, or typing) "
                                       "after {} press(es), {} tap(s)",
                                 g_players_run.presses(), g_players_run.taps());
                        break;
                    default: break;
                    }
                    if (!was_open && g_players_run.opened_after_second()) {
                        LOG_INFO(Core, "coop: pause tab: F6: the - menu came only after the second Minus (a slow game): "
                                       "if it shut again, that press was the one");
                    }
                }
            }
            if (g_hop_on.load()) {   // (the hop: the game's own L, tapped; our page's L first, then the game's)
                const auto step = CoopPauseTab::CharactersHopNext(g_hop, g_page.MinusTab() >= 0,
                                                                    g_page.MinusStripOpen() && g_page.Typing() < 0 &&
                                                                        !CoopHookshot::ChatOpen(),
                                                                    MinusCategoryNow(), CoopGameClock::NowMs());
                if (step == CoopPauseTab::HopStep::kTapL) in |= kPadL;
                else if (step != CoopPauseTab::HopStep::kWait) {
                    g_hop_on = false;
                    LOG_INFO(Core, "coop: pause tab: the hop to the Characters tab {} after {} taps (strip lit {})",
                             step == CoopPauseTab::HopStep::kDone ? "arrived" : "given up", g_hop.taps, MinusCategoryNow());
                }
            }
            {   // (co-op's menu's or the Mods tab's own page on the - page: where a held Up or Down may still go, never round)
                bool can_up = false, can_down = false;
                if (g_page.MinusTab() == static_cast<int>(MinusPage::kMods)) {
                    // (the Mods tab's list as MinusWords last read it, at the page's refresh: never built here at
                    // each pad read; trusted only while no move went to it since: g_mods_sent)
                    const std::uint64_t sent = g_mods_sent.load();
                    can_up = g_mods_reading.CanRepeat(-1, sent), can_down = g_mods_reading.CanRepeat(1, sent);
                } else if (g_menu_open.load() >= 0 && mv.selected >= 0 && mv.selected < static_cast<int>(mv.rows.size())) {
                    const int n = static_cast<int>(mv.rows.size());
                    const auto pick = [&](int i) {
                        const auto kind = mv.rows[static_cast<std::size_t>(i)].kind;
                        return kind != CoopPauseMenu::RowKind::kHeading && kind != CoopPauseMenu::RowKind::kNote;
                    };
                    can_up = CoopMenuNav::CanStep(mv.selected, -1, n, pick);
                    can_down = CoopMenuNav::CanStep(mv.selected, 1, n, pick);
                }
                g_page.SetMinusRawEnds(can_up, can_down);
            }
            const bool minus_ours = g_page.MinusTab() >= 0;   // (before the pad: an L off our first tab is the game's)
            out = g_page.OnPad(in, NowMs());
            minus_tab = g_page.MinusTab();
            {   // design-host-approval-unanswered P2: the - menu opened while a player asks to join (only the host's game
                // has open knocks, CoopLobby::Asking): it shows the Lobby tab's Let in page, at once when the menu opens on
                // one of our tabs, else when L / R first reaches one (the want, as Your game's row's, kWantMs)
                static bool strip_was = false;
                const bool strip_now = g_page.MinusStripOpen();
                if (strip_now && !strip_was && !CoopLobby::Asking().empty()) {
                    WantLobby(2, NowMs());
                    LOG_INFO(Core, "coop: pause tab: the - menu opened with a player asking to join: the Lobby's Let in page");
                }
                strip_was = strip_now;
            }
            if (CharactersHeld()) {   // (row 288: no L of the game's on Key Items, where it opens the Characters page)
                bool held = false;
                out = CoopPauseTab::CharactersHoldPad(g_characters_hold, g_page.MinusStripOpen(),
                                                      minus_ours || minus_tab >= 0, MinusCategoryNow(), out, NowMs(),
                                                      &held);
                if (held) SayCharactersHeld("L on the tab left of it");
            }
            if (minus_tab >= 0) {
                minus_list_back = g_page.TakeMinusListBack();
                minus_line = g_page.TakeMinusLineDecide(), minus_moves = g_page.TakeMinusMoves();
                minus_page_step = g_page.TakeMinusPageStep();
                if (minus_tab == static_cast<int>(MinusPage::kMods) && g_page.MinusInList()) ModsClick(&minus_moves);
                // (G3a: Your game's Players row: the Lobby tab, as R would; its Let in view for "NAME asks to join")
                // (native-tabs P3, L6: from any of our tabs, the want kept until one shows)
                int want = 0;
                {
                    std::lock_guard want_lock(g_lobby_want_mutex);
                    want = g_lobby_want.Take(true, NowMs());
                }
                if (want == 2 && CoopLobby::Asking().empty()) want = 0;   // (answered meanwhile: no empty Let in page)
                if (want != 0) {
                    g_lobby_open = want;   // (LobbyFollow opens its page once the tab shows)
                    if (minus_tab != static_cast<int>(MinusPage::kLobby)) {
                        g_page.MinusShowTab(static_cast<int>(MinusPage::kLobby));
                        minus_tab = g_page.MinusTab();
                    }
                    minus_list_back = false, minus_line = -1, minus_moves = 0, minus_page_step = 0;
                    LOG_INFO(Core, "coop: pause tab: the Lobby tab from Your game's {} row", want == 2 ? "asks to join" : "Players");
                } else if (minus_tab == static_cast<int>(MinusPage::kLobby) && CoopLobbyTab::TakeToMultiplayer()) {
                    // (native-tabs P3, L8: the Lobby's "Host or join a game": the Multiplayer tab, on its buttons)
                    g_page.MinusShowTab(static_cast<int>(MinusPage::kMultiplayer));
                    g_page.MinusLeaveList();
                    minus_tab = g_page.MinusTab();
                    minus_list_back = false, minus_line = -1, minus_moves = 0, minus_page_step = 0;
                    LOG_INFO(Core, "coop: pause tab: the Multiplayer tab from the Lobby's Host or join a game");
                }
            }
            if (g_page.TakeOpenLongshotMenu()) {
                const bool opened = OpenLongshotMenu();
                LOG_INFO(Core, "coop: pause tab: Longshot Settings: {}",
                         opened ? "Longshot's Insert menu opened (game_insert_menu_show, patches-v4 0045)"
                                : "Longshot's own menu asked for (hos_coop_menu_wanted, whichever window is in front)");
            }
            if (g_page.TakeRefusedA()) {
                g_page.Sound(CoopMenuNav::kSoundRefused);   // (the game's "no effect", row 424)
                LOG_INFO(Core, "coop: pause tab: an A on System's button of ours while the page cannot show (usable {}, "
                               "panes {}, Longshot Settings button {:#x}, the menu seen {} ms ago in state {}): kept from the "
                               "game",
                         g_page.Usable(), g_pages_ok, g_settings_button, NowMs() - g_pages_seen_ms.load(),
                         g_pages_seen_state.load());
            }
            typing = g_page.Typing() >= 0;
            if (const int typed = g_page.TakeTyped(); typed == 2) {
                new_password = g_page.Field(2).text();
                g_page.Field(2).Clear();
            } else if (typed == 3) {
                new_port = g_page.Field(3).PortValue();
                if (new_port == 0) new_port = -1;   // (typed, but no port: said so below)
            } else if (typed == 4) {
                new_relay = g_page.Field(4).text(), relay_typed = true;
            } else if (typed == 5) {   // (a search: the list drawn again)
                g_live_poke = true;
            } else if (typed == 6) {
                new_room_name = g_page.Field(6).text(), room_name_typed = true;
            }
            const std::uint64_t field_now = TypingHash();
            if (typing_was != g_page.Typing() || field_was != field_now) g_live_poke = true;
            // (while typing, the mouse's presses are the keyboard's: one begun on the list before it opened (Longshot's
            // A opens it at the press) is forgotten, or its release after typing was a click again, a test run's search)
            if (typing) g_cells_held = false, g_cells_press = -1;
            g_mouse = g_page.MousePage();
        }
        // (row 297 and fix-owner7-stick-nav: our - menu tab has the pad, so the game gets no stick: its own focus
        // walked the axes at its stick speed under our tab's cursor, two highlights. The d-pad never reached it there)
        if (stick != nullptr && minus_tab >= 0 && g_page.MinusStripOpen()) {
            stick[0] = 0, stick[1] = 0, stick[2] = 0, stick[3] = 0;
        }
        if (nav_held) (void)CoopNavLock::Locked(0, stick);   // (F6's run or the hop: no stick)
        if (new_port != 0) {   // (the port typed on the details' Port line: saved, and hosting again on it)
            const bool taken = new_port > 0 && CoopPause::SetHostPort(new_port);
            LOG_INFO(Core, "coop: pause tab: a port typed: {}", taken ? std::to_string(new_port) : std::string("not a port (1 to 65535)"));
            g_live_poke = true;
        }
        if (room_name_typed) {   // (the room name typed on the main view's details: saved as Co-op Settings' Room name)
            const bool taken = CoopPause::SetRoomName(new_room_name);
            LOG_INFO(Core, "coop: pause tab: a room name typed: {}", taken ? "saved" : "not a room name (3 to 24 letters, digits, - or _)");
            g_live_poke = true;
        }
        if (relay_typed) {   // (the relay typed on the online list: saved as Co-op Settings' Relay)
            const bool taken = CoopPause::SetRelay(new_relay);
            LOG_INFO(Core, "coop: pause tab: a relay typed: {}", taken ? "saved" : "not a relay address");
            g_live_poke = true;
        }
        if (!new_password.empty()) {   // (the host's new join password, typed on the keyboard: never in the log)
            std::string why;
            const bool taken = CoopPause::SetJoinPassword(new_password, &why);
            LOG_INFO(Core, "coop: pause tab: a new join password typed: {}", taken ? "handed to the host" : "not taken: " + why);
            if (taken) g_show_password = true;
            g_live_poke = true;
        }
        // (the - menu's page: B back a view, a line picked, co-op's menu's or the Mods tab's own moves)
        const bool minus_mods = minus_tab == static_cast<int>(MinusPage::kMods);
        // (G3a: the Multiplayer tab's own rows are co-op's menu's tree: its moves are the menu's, Left on a row Left
        // does not change and B from the page a button opened give the buttons the pad, TreeFollow)
        const bool tree_minus = minus_tab == static_cast<int>(MinusPage::kMultiplayer);
        bool tree_left = false;
        // (G3b: the Lobby tab's pages: CoopLobbyTab's moves, queued for the game's main thread; LobbyFollow)
        const bool lobby_minus = minus_tab == static_cast<int>(MinusPage::kLobby);
        bool lobby_left = false;
        if (minus_tab >= 0) {
            const auto moves = [&](const std::function<void(int, int)>& send) {
                if ((minus_moves & Page::kMinusMoveUp) != 0) send(HOS_COOP_MENU_UP, 0);
                if ((minus_moves & Page::kMinusMoveDown) != 0) send(HOS_COOP_MENU_DOWN, 0);
                if ((minus_moves & Page::kMinusMoveLeft) != 0) send(HOS_COOP_MENU_LEFT, 0);
                if ((minus_moves & Page::kMinusMoveRight) != 0) send(HOS_COOP_MENU_RIGHT, 0);
                if ((minus_moves & Page::kMinusMoveA) != 0) send(HOS_COOP_MENU_CONFIRM, 0);
            };
            if (minus_mods) {
                FollowMods(true);
                moves([](int event, int arg) { CoopModsTab::MenuInput(event, arg, 0); });
                if (minus_moves != 0) g_mods_sent.fetch_add(1), g_live_poke = true;   // (its reading stale: read again soon)
                if (minus_list_back) CoopModsTab::MenuInput(HOS_COOP_MENU_BACK, 0, 0);
            } else if (tree_minus) {
                if ((minus_moves & Page::kMinusMoveLeft) != 0 && TreeLeftLeaves(mv)) {
                    minus_moves &= ~Page::kMinusMoveLeft, tree_left = true;
                }
                moves([&](int event, int arg) { menu_events.push_back({event, arg, 0}); });
                if (minus_list_back) menu_events.push_back({HOS_COOP_MENU_BACK, 0, 0});   // (one page back)
            } else if (lobby_minus) {
                const CoopLobbyTab::Native ln = CoopLobbyTab::NativeNow();
                if ((minus_moves & Page::kMinusMoveLeft) != 0 && !ln.at_top && TreeLeftLeaves(ln.page)) {
                    minus_moves &= ~Page::kMinusMoveLeft, lobby_left = true;
                }
                if (!ln.at_top) {   // (a page open: the moves are its own; ZL / ZR its pages or views)
                    moves([](int event, int arg) { CoopLobbyTab::NativeInput(event, arg); });
                    if (minus_list_back) CoopLobbyTab::NativeInput(HOS_COOP_MENU_BACK);   // (one page back)
                    if (minus_page_step != 0) CoopLobbyTab::NativeTurn(minus_page_step);
                }
            }
            if (minus_moves != 0 || minus_list_back || minus_line >= 0) g_live_poke = true;
        }
        if (!minus_mods) FollowMods(false);
        const bool tree_now = minus_tab == static_cast<int>(MinusPage::kMultiplayer);
        g_tree_ms = TreeSeenStamp(tree_now, NowMs());   // (L6: 0 once the tree is gone, not 500 ms later)
        FollowMenu(tree_now);
        for (const MenuEvent& e : menu_events) CoopPause::NativeInput(e.event, e.arg, e.arg2);
        for (const std::uint32_t k : menu_keys) CoopPause::Key(k, false);
        for (const std::uint32_t c : menu_chars) CoopPause::Char(c);
        if (menu_back && g_menu_open.load() >= 0) {
            const CoopPauseMenu::Page page = MenuTabPage(g_menu_open.load());
            CoopPause::NativeInput(HOS_COOP_MENU_BACK);
            if (CoopPause::NativePage() != page) {   // (out of the page: open again, the rows have the pad)
                CoopPause::OpenNative(page, false);
                g_menu_list = false, g_menu_top = 0, g_menu_focus_reset = true;
            }
            g_live_poke = true;
        }
        if (!menu_events.empty() || !menu_keys.empty() || !menu_chars.empty()) g_live_poke = true;
        if (tree_now) {
            if (tree_left) {   // (Left on a row Left does not change: the buttons)
                {
                    std::lock_guard lock(g_mutex);
                    g_page.MinusLeaveList();
                }
                g_live_poke = true;
            }
            TreeFollow();
        } else {
            g_tree_entered = false;
        }
        LobbyFollow(lobby_minus, lobby_left);
        // (the stick's direction bits we added are not the game's: only what it sent, filtered)
        constexpr std::uint64_t kStickDirs = kPadStickUp | kPadStickDown | kPadStickLeft | kPadStickRight;
        const std::uint64_t to_game = out & (buttons | ~kStickDirs);
        if (buttons != 0) g_test_tab_in = buttons, g_test_tab_out = to_game;   // (TestState)
        return to_game;
    } catch (...) {
        return buttons;
    }
}

bool LayoutCursor(float* x, float* y, bool* left) noexcept {
    try {
        return ReadCursor(x, y, left);
    } catch (...) {
        return false;
    }
}

bool ClientCursor(float* fx, float* fy, bool* left) noexcept {
    try {
        return ReadClientCursor(fx, fy, left);
    } catch (...) {
        return false;
    }
}

void CensusFromMenuState() noexcept {
    try {
        static const bool on = [] {
            const char* v = std::getenv("COOP_TEST_SCREEN_PROBE");
            return v != nullptr && v[0] == '1';
        }();
        if (!on) return;
        static std::uint64_t next_ms = 0;
        if (NowMs() < next_ms) return;
        next_ms = NowMs() + 50;
        const auto menu = CoopMapPage::MenuState();
        if (!menu) return;
        const std::uint64_t base = CoopRuntime::MainBase();
        for (std::uint32_t i = 0; i < menu->screen_count && i < menu->screens.size(); ++i) {
            const std::uint64_t screen = menu->screens[i];
            const std::uint64_t vtable = screen != 0 ? Read<std::uint64_t>(screen) : 0;
            if (vtable >= base) CensusUpdate(screen, vtable - base);
        }
    } catch (...) {
    }
}

bool CharacterCustomizeOpen() noexcept { return g_snail_driven.load(); }

int StripState() noexcept { return g_strip_state.load(); }

// (the pause world's trip wait for a yes with no drive is the drive's own answered wait)
static_assert(CoopPauseWorld::kTripMaxUs == kAnsweredMaxMs * 1000);

std::int64_t StripAgoMs() noexcept {
    const std::uint64_t seen = g_strip_seen_ms.load(), now = NowMs();
    return seen == 0 ? -1 : seen >= now ? 0 : static_cast<std::int64_t>(now - seen);
}

bool GameMenuUp() noexcept {
    return MenuUpFrom(g_strip_state.load(), g_strip_seen_ms.load(), NowMs(), g_strip_seen_present.load(),
                      CoopFresh::Presents());
}

void SetFreePlay(bool free_play) noexcept {
    g_free_play = free_play;
    g_free_play_ms = NowMs();
    g_free_play_present = CoopFresh::Presents();
}

bool ShowLobby(bool let_in) noexcept {
    // (the tree shown at the pad's last reads: the - menu's Multiplayer tab is up; else the caller says where)
    if (!TreeSeenUp(g_tree_ms.load(), NowMs())) return false;   // (L6: the caller's note says where the Lobby is)
    WantLobby(let_in ? 2 : 1, NowMs());   // (L6: kept until our tabs show, CoopLobbyTab::Want)
    g_live_poke = true;
    return true;
}

bool OpenPlayers() noexcept {
    if (g_players_no_tabs.load()) return false;
    try {
        std::lock_guard lock(g_players_mutex);
        if (!g_players_run.On()) {
            g_players_to_main = false;
            const bool menu_up = GameMenuUp();
            if (!menu_up && !FreePlayNow()) {   // (f1-event-c31: the held list, as a pack without our - tabs)
                LOG_INFO(Core, "coop: pause tab: F6: not in free play (an event, a load or another screen): the held list");
                return false;
            }
            g_players_run.Start(CoopGameClock::NowMs(), menu_up);
            LOG_INFO(Core, "coop: pause tab: F6: to the Players view ({})",
                     menu_up ? "a menu is up: no Minus" : "Minus opens the - menu");
        }
    } catch (...) {
    }
    return true;
}

// F1's run to the Multiplayer tab, ending on `page`'s view (-1: its main view; ShowRunPage). A run already going keeps
// on and takes the newest page.
static bool StartMultiplayerRun(int page) noexcept {
    if (g_players_no_tabs.load()) return false;
    try {
        std::lock_guard lock(g_players_mutex);
        if (!g_players_run.On()) {
            const bool menu_up = GameMenuUp();
            if (!menu_up && !FreePlayNow()) return false;   // (an event, a load: F1 stays Longshot's)
            g_players_to_main = true;
            g_run_page = page;
            g_players_run.Start(CoopGameClock::NowMs(), menu_up);
            LOG_INFO(Core, "coop: pause tab: F1: to the Multiplayer tab ({})",
                     menu_up ? "a menu is up: no Minus" : "Minus opens the - menu");
        } else if (g_players_to_main.load()) {
            g_run_page = page;
        }
        return true;
    } catch (...) {
    }
    return false;
}

bool OpenMultiplayer() noexcept {
    return StartMultiplayerRun(-1);
}

bool OpenMultiplayerOn(CoopPauseMenu::Page page) noexcept {
    return StartMultiplayerRun(static_cast<int>(page));
}

bool NoMinusTabs() noexcept {
    return g_players_no_tabs.load();
}

bool MinusMenuNow() noexcept {
    try {
        return !g_players_no_tabs.load() && (GameMenuUp() || FreePlayNow());
    } catch (...) {
    }
    return false;
}

bool OwnMinusPageShown() noexcept {
    return (g_map_hide.load() || g_minus_on.load()) &&
           MenuUpFrom(g_strip_state.load(), g_strip_seen_ms.load(), NowMs(), g_strip_seen_present.load(),
                      CoopFresh::Presents());
}

std::array<MenuActor, 4> MenuActors() noexcept {
    std::array<MenuActor, 4> out{};
    try {
        const std::uint64_t manager = Read<std::uint64_t>(CoopRuntime::MainBase() + kMenuManager);
        const std::uint64_t obj = manager != 0 ? Read<std::uint64_t>(manager + kPouchObject) : 0;
        if (obj == 0) return out;
        for (int slot = 0; slot < 4; ++slot) {
            const std::uint64_t at = obj + kPouchSlots + static_cast<std::uint64_t>(slot) * 0x20;
            out[static_cast<std::size_t>(slot)] = {PouchActor(obj, slot), Read<std::uint32_t>(at + kPouchSlotId)};
        }
    } catch (...) {
        out = {};
    }
    return out;
}

CoopMenuState::Screen CustomizeScreen() {
    std::lock_guard lock(g_snail_mutex);
    return CoopMenuState::FromDriver(g_snail, g_snail_open, !g_snail_wait && !g_snail_fallback);
}

bool CustomizeScreenOpen() {
    std::lock_guard lock(g_snail_mutex);
    return g_snail_open;
}

CoopMenuState::MapPage MapPageNow() {
    CoopMenuState::MapPage m;
    const std::uint64_t seen = g_map_page_ms.load(), now = NowMs();
    // (a held or stepped game: the last update kept until 2 presents passed without one, as MenuUpFrom)
    m.up = seen != 0 && now >= seen &&
           !CoopFresh::Stale(now - seen, 300, g_map_page_present.load(), CoopFresh::Presents());
    m.panes = g_map_page_panes.load(), m.shown = g_map_page_shown.load();
    return m;
}

CoopMenuState::Minus MinusNow() {
    int tab = -1;
    {
        std::lock_guard lock(g_mutex);
        tab = g_page.MinusTab();
    }
    if (tab < 0) return {};   // (none of ours shows: the last drawn page is gone)
    std::lock_guard lock(g_minus_drawn_mutex);
    return g_minus_drawn;
}

int MousePage() noexcept {
    return g_mouse.load();
}

bool Key(std::uint32_t vk, bool repeat) noexcept {
    try {
        std::lock_guard lock(g_mutex);
        const int was = g_page.Typing();
        const bool taken = g_page.Key(vk, repeat);
        if (was >= 0 && g_page.Typing() < 0) g_key_end_ms = NowMs();   // (Enter or Esc ended it: OnPad's moment)
        if (taken) g_live_poke = true;
        if ((vk == 0x0d || vk == 0x1b) && was >= 0) {   // (trace: Enter and Esc while typing)
            LOG_INFO(Core, "coop: pause tab: keyboard: {}{} while typing field {}: {}", vk == 0x0d ? "Enter" : "Esc",
                     repeat ? " (a repeat)" : "", was, g_page.Typing() < 0 ? "typing ended" : "still typing");
        }
        return taken;
    } catch (...) {
        return false;
    }
}

bool Char(std::uint32_t cp) noexcept {
    try {
        std::lock_guard lock(g_mutex);
        const bool taken = g_page.Char(cp);
        if (taken) g_live_poke = true;
        return taken;
    } catch (...) {
        return false;
    }
}

bool KeysTaken() noexcept {
    try {
        std::lock_guard lock(g_mutex);
        return g_page.Typing() >= 0;
    } catch (...) {
        return false;
    }
}

void ToTitle(const char* why) noexcept {
    if (!g_drive.Ask(CoopGameClock::NowMs())) return;
    LOG_INFO(Core, "coop: pause tab: back to the title: {}", why);
}

bool GoingToTitle() noexcept {
    return g_drive.Phase() != 0;
}

int ToTitlePhase() noexcept {
    return g_drive.Phase();
}

ToTitleEnd LastToTitleEnd() noexcept {
    return g_drive.End();
}

void CancelToTitle(const char* why) noexcept {
    try {
        std::lock_guard lock(g_mutex);
        if (!g_drive.Cancel()) return;
        g_tap = 0, g_tap_until = 0, g_tap_next = 0;
        LOG_INFO(Core, "coop: pause tab: back to the title: dropped ({})", why);
    } catch (...) {
    }
}

std::string TestState() {
    const std::uint64_t now = NowMs();
    const std::string pads = fmt::format(" tab_in={:#x} tab_out={:#x}", g_test_tab_in.load(), g_test_tab_out.load());
    const bool menu = now - g_pages_seen_ms.load() < 400;
    // (Settings and look: co-op's menu's selected row, its name and value (spaces as _), its rows, the list's first
    // shown and whether it has the pad, the page's row, and the menu's Link shown and his turn; read before our lock:
    // co-op's menu takes its own)
    std::string mpart;
    if (g_menu_open.load() >= 0) {
        const CoopPauseMenu::View mv = CoopPause::NativeView();
        const auto under = [](std::string t) {
            for (char& c : t) c = c == ' ' ? '_' : c;
            return t.empty() ? std::string("-") : t;
        };
        const bool ok = mv.selected >= 0 && static_cast<std::size_t>(mv.selected) < mv.rows.size();
        mpart = fmt::format(" msel={} mname={} mvalue={} mrows={} mtyping={} mpage={}", mv.selected,
                            ok ? under(mv.rows[static_cast<std::size_t>(mv.selected)].name) : std::string("-"),
                            !ok ? std::string("-")
                            : mv.rows[static_cast<std::size_t>(mv.selected)].name.find("assword") != std::string::npos
                                ? std::string("(hidden)")
                                : under(MenuValue(mv.rows[static_cast<std::size_t>(mv.selected)], false)),
                            mv.rows.size(), mv.typing ? 1 : 0, static_cast<int>(CoopPause::NativePage()));
    }
    std::lock_guard lock(g_mutex);
    mpart += fmt::format(" mtop={} mlist={} mtab={} mopen={} model={} yaw={:.2f}", g_menu_top.load(),
                         g_menu_list.load() ? 1 : 0, g_menu_tab.load(), g_menu_open.load(), g_model.on ? 1 : 0, g_model.yaw);
    return fmt::format("menu={} pages_state={} pages_page={} shown={} which={} view={} typing={} cell={} set_row={} "
                       "set_category={} focused={} to_title={} kb={} online={} pouch={}",
                       menu ? 1 : 0, menu ? g_pages_seen_state.load() : -1, menu ? g_pages_seen_page.load() : -1,
                       0 /* shown: native-tabs P5c, no + page */, 0 /* which */, 0 /* view: G3b, the main one only */, g_page.Typing(), -1 /* cell: G3b, no game browser */,
                       -1 /* set_row: P5c, no Settings page */, 0 /* set_category */, menu ? FocusedShownName() : std::string("-"),
                       g_drive.Phase(), !g_menu_typing_lines.empty() || g_page.Typing() >= 0 ? 1 : 0, 0 /* online: G3b, no game browser */,
                       g_test_pouch.load()) + pads + mpart;
}

}  // namespace CoopPauseTab
