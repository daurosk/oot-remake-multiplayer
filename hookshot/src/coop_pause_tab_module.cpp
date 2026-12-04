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
#include "coop_browse.h"
#include "coop_title.h"
#include "coop_game_clock.h"
#include "coop_show_step.h"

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
#include "coop/protocol/join_password.hpp"
#include "coop/protocol/messages.hpp"
#include "coop_lan.h"
#include "coop_map_page.h"
#include "coop_native_ui.h"   // ScreenLive: the strip calls into the pages' screen only while it is live
#include "coop_lan_net.h"
#include "coop_mod_screens.h"
#include "coop_pause.h"
#include "coop_room_list.h"
#include "coop_runtime.h"
#include "coop_lobby_game.h"
#include "coop_look.h"
#include "coop_char_colours.h"
#include "coop_mods_runtime.h"
#include "coop_mods_tab.h"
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
std::atomic<int> g_view{static_cast<int>(View::kMain)};   // the rows' view (View); kMain whenever the page goes

View ViewShown() {
    return static_cast<View>(g_view.load());
}
// A second A (Leave, Kick, Ban): until when it is waited for (0: not), and on which row of which view. Any thread.
std::atomic<std::uint64_t> g_confirm_until{0};
std::atomic<int> g_confirm_row{-1}, g_confirm_view{0};
std::atomic<bool> g_confirm_by_mouse{false};   // (the waiting A came from a click: SecondA)
bool g_act_clicked = false;                    // (Act's row came from a click; Act's thread only)
// The Players view's page, and the player whose view shows (their number; the views kPlayer, kPlayerHost).
std::atomic<int> g_players_page{0}, g_player{0};
std::atomic<int> g_chat_page{CoopChatHistory::kNewest};   // the Players view's chat list: its page (row 282)
std::atomic<int> g_lan_page{0};   // the games on this network: the view's page
// The game picked on that list, for its own view (View::kLanGame): where it is, and its row's words. g_mutex.
struct LanPick {
    std::string address, row;
    std::uint16_t port = 0;
};
LanPick g_lan_pick;
// The game browser (View::kLan): its list (the relay's rooms, else this network's games), its page of cells, and the
// cell picked with the pad or the mouse (-1: the rows have the pad). Any thread.
std::atomic<bool> g_online{false};
std::atomic<int> g_browse_filter{0}, g_browse_sort{0};   // the browser's filter and order (CoopBrowse)
std::atomic<int> g_browse_listed{0};        // the games the browser's list keeps now (its pages)
std::atomic<std::uint64_t> g_head_click_ms{0};   // the left button last down on the browser's heading
std::atomic<int> g_cell_page{0};
std::atomic<int> g_detail_page{0};   // row 223: the details list's page (0 session, 1 key items)
std::atomic<int> g_cell{-1};
std::atomic<int> g_cell_games{0};   // the cells on this page that hold a game (LiveCells)
// Settings and look (View::kMenu): co-op's menu's page shown on the list (kMenuTabNames' row), whether the list has the
// pad, the list's first row (MenuLines keeps the selected one in view), and each list line's menu row and whether it
// can be picked (LiveCells, from what it showed). Any thread.
std::atomic<int> g_menu_tab{0};
std::atomic<bool> g_menu_list{false};
std::atomic<int> g_menu_top{0};
std::array<std::atomic<int>, kMenuMost + 1> g_menu_line_row{};
std::array<std::atomic<bool>, kMenuMost + 1> g_menu_line_pick{};
// The page co-op's menu shows for this view (CoopPause::OpenNative; -1 none): FollowMenu's, on the pad's thread.
std::atomic<int> g_menu_open{-1};
std::atomic<int> g_strip_state{0};            // row 199: the tab strip's state at its last update
std::atomic<std::uint64_t> g_strip_seen_ms{0};   // and when (GameMenuUp)
std::atomic<std::uint64_t> g_strip_seen_present{0};   // and at which present (CoopFresh::Presents, MenuUpFrom)
// Co-op's menu types into its row (a name, a port, the relay): the list's rows are the typing keys then, as for the
// page's own fields (TypingLines): the key picked, Letter's letter (its place in kMenuLetters) and the rows shown
// (empty while it does not type). g_mutex.
int g_menu_key = 0;
std::size_t g_menu_letter = 0;
std::vector<ListLine> g_menu_typing_lines;
// (the letters Letter offers on co-op's menu's rows; the menu itself takes only those its row allows, Menu::Char)
constexpr std::string_view kMenuLetters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.: ";
bool g_menu_typed_last = false;
std::uint64_t g_menu_pad_last = 0;
// The Mods tab's list on the - page as MinusWords read it (its view built at the page's refresh, not at each pad read),
// and the moves given to it (OnPad: after each, the reading is stale until the next refresh). g_mutex for the reading.
CoopMenuNav::ListReading g_mods_reading;
std::atomic<std::uint64_t> g_mods_sent{0};
CoopMenuNav::Repeat g_menu_keys_repeat;   // co-op's menu's typing keys on the + page: held directions (coop_menu_nav.h)
std::atomic<bool> g_menu_host_rules{false};   // (Host settings: the page opens at its host rows, FollowMenu)
std::atomic<bool> g_menu_focus_reset{false};   // (the view came: the game's cursor's row then is no choice)
int g_menu_focus_seen = -2;                     // the game's cursor's row as last followed. g_mutex
std::uint64_t g_menu_click_ms = 0;   // the left button last down on the list or Link (Longshot's A for it: not one)
bool g_model_dragging = false;       // the left button went down on Link (Customize Link): its moves turn him
float g_model_drag_x = 0.0f;
// The Multiplayer page's rows with nothing on them (bit per row, LiveRows), not shown (the game's cursor on one goes on
// to a shown one: RowSkip); none hidden while a moment's hiding goes on (SystemButtons: it shows its rows again
// itself).
std::atomic<std::uint32_t> g_rows_blank{0};
std::atomic<bool> g_rows_moment{false};
std::array<std::atomic<std::uint64_t>, kCells + 1> g_cell_pane_at{};   // the cells' panes in our page, this opening
std::atomic<std::uint64_t> g_head_pane_at{0};                      // (and the list's first line's, above the cells)
bool g_lines_held = false;   // (the details list's own click: the left button as last read, the line it went down on)
int g_lines_press = -1;
// The pad's and the mouse's last state for the cells (OnPad, g_mutex).
std::uint64_t g_browse_last = 0;
CoopMenuNav::Repeat g_lists_repeat;   // the + page's lists (Find a game cells, Settings, Settings and look): OnPad
float g_cells_mouse_x = 0, g_cells_mouse_y = 0;
bool g_cells_held = false;
int g_cells_press = -1;
// What the page's last action came to when co-op did not start (CoopPause::PageSays), shown on the Session view from
// the update that saw it until another view shows; and the newest one seen. g_says_mutex (SetView runs under g_mutex
// and outside it).
std::atomic<bool> g_show_password{false};   // the host's Session view shows the join password (A on its row)
std::mutex g_says_mutex;
std::string g_says;
std::uint64_t g_says_seen = 0;
static_assert(kMuteVoice == CoopLobby::kVoice && kMuteChat == CoopLobby::kChat);
// Panes found, per opening of a screen (Page::Track's number; a menu reopened at the same address is looked up again,
// so no pane of a freed layout is used). *_ok: both looked up for that opening and parts; the page is usable only then.
std::uint64_t g_pages_gen = 0, g_pages_screen = 0, g_system_pane = 0, g_coop_pane = 0;
std::uint64_t g_settings_pane = 0;   // the Settings page (Pa_Settings_00; 0 with an older pack)
// System's two buttons of ours (the pack's Pa_Button_05, Longshot Settings, and Pa_Button_06, Multiplayer, of
// PaSystemMenu_00), and the same two in our pages (copies of System's page: all hidden but Longshot Settings' sixth
// row, its Debug category); 0 with an older pack. Each page's own rows (Pa_Button_00..04), and System's lower buttons'
// own heights (Options, Special Actions, Title Screen: moved to make room for ours, Title Screen last).
std::uint64_t g_settings_button = 0, g_settings_button_coop = 0, g_settings_button_set = 0;
std::uint64_t g_mp_button = 0, g_mp_button_coop = 0, g_mp_button_set = 0;
// Customize Link (Pa_Button_07): Settings and look's Customize page straight from System (a tester found it too deep
// under Multiplayer, 2026-11-20). Its page is the Multiplayer page, opened on that view; B there is System again.
std::uint64_t g_cl_button = 0, g_cl_button_coop = 0, g_cl_button_set = 0;
std::atomic<bool> g_customize_direct{false};   // the page shows because of that button (B: System, not the rows)
std::array<std::uint64_t, kRows> g_set_buttons{}, g_coop_buttons{}, g_sys_buttons{};
std::array<float, kRows> g_sys_rest_y{};
int g_settings_button_shown = -1;   // (which of ours System shows: 1 Multiplayer, 2 Longshot Settings; -1 not set yet)
bool g_sys_hidden = false;          // (System's own buttons hidden: one of our pages is in its place, SystemButtons)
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
std::uint64_t g_live_gen = 0, g_live_ms = 0;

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
bool LiveText(void* ctx, std::uint64_t layout, std::uint64_t gen, const std::string& path, int slot,
              const std::string& utf8, const std::string& tail = "", const std::string& brief = "") {
    if (slot < 0 || slot >= kLiveSlots) return false;
    LiveSlot& l = g_live[slot];
    return FitPut(
        ctx, layout, path, l, utf8,
        [&](const std::string& shown) {
            if (l.shown == shown) return true;
            if (path.size() >= 0x40 || shown.size() >= kLivePlaceholder || !LiveLookup(ctx, slot, gen)) return false;
            return LiveTextIn(ctx, layout, path, l, shown);
        },
        tail, brief);
}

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
std::uint64_t g_snail_kept = 0;        // a B or - co-op took (its mixer), held back from him until let go (GameKeys)
std::atomic<bool> g_snail_driven{false};   // (CharacterCustomizeOpen: any thread)
// menu-customize-01113: his screen's keys as the game's guide keys (the pack's Pa_CoopKeyY_00 / Pa_CoopKeyA_00 in his
// layout, stored hidden: merge_tables.py add_snail_keys), looked up at each opening (0: not in this layout, a kit not
// merged again: the title keeps its worded hints). g_snail_keys_on: what each shows now (-1 not set yet).
std::uint64_t g_snail_key_page = 0, g_snail_key_mix = 0;
std::array<int, 2> g_snail_keys_on{-1, -1};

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

// His screen left while its layout is still there (it reads closed): the keys hidden, as his own panes close.
void SnailKeysHide(void* ctx) {
    if (g_snail_open) SnailKeysShow(ctx, {});
    g_snail_key_page = g_snail_key_mix = 0;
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
    const auto t = g_snail.Shown();
    if (t == g_snail_shown) return;
    std::string failed;
    const SnailWritten w = SnailWrite(ctx, t, failed);
    if (w == SnailWritten::kNoPlaceholders) {
        SnailKeysShow(ctx, {});   // (his keys are the game's again: none of co-op's shown)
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

// A second A on this row of this view is waited for.
bool Confirming(View view, int row) {
    return NowMs() < g_confirm_until.load() && g_confirm_view.load() == static_cast<int>(view) &&
           g_confirm_row.load() == row;
}

// The player whose view shows, in the session as it is now (null: they left, or no session).
const CoopLobby::PlayerSeen* ShownPlayer(const CoopLobby::Seen& seen) {
    if (!seen.connected) return nullptr;
    for (const CoopLobby::PlayerSeen& p : seen.players) {
        if (p.number == g_player.load()) return &p;
    }
    return nullptr;
}

// The relay's rooms and this network's games the browser lists (its search, filter and order: CoopBrowse), in its
// order; the cells and a pick read the same lists.
std::vector<CoopRoomList::Room> SearchedRooms(const std::string& search) {
    const std::vector<CoopRoomList::Room> all = CoopRoomList::Now().rooms;
    std::vector<CoopBrowse::Entry> entries;
    for (const CoopRoomList::Room& r : all) {
        entries.push_back({r.room, r.host, r.players, r.max, r.protocol == coop::protocol::kProtocolVersion});
    }
    std::vector<CoopRoomList::Room> kept;
    for (const int i : CoopBrowse::Order(entries, search, g_browse_filter.load(), g_browse_sort.load())) {
        kept.push_back(all[static_cast<std::size_t>(i)]);
    }
    return kept;
}

std::vector<CoopLan::Heard> SearchedGames(const std::string& search) {
    const std::vector<CoopLan::Heard> all = CoopLanNet::Games(NowMs());
    std::vector<CoopBrowse::Entry> entries;
    for (const CoopLan::Heard& h : all) {
        entries.push_back({h.game.name + "'s game" + (h.game.room.empty() ? "" : ": " + h.game.room), h.game.name,
                           h.game.players, h.game.max, h.game.protocol == coop::protocol::kProtocolVersion});
    }
    std::vector<CoopLan::Heard> kept;
    for (const int i : CoopBrowse::Order(entries, search, g_browse_filter.load(), g_browse_sort.load())) {
        kept.push_back(all[static_cast<std::size_t>(i)]);
    }
    return kept;
}

std::string BrowseSearch() {
    std::lock_guard lock(g_mutex);   // (the search is the page's field; no other lock of ours is held by the callers)
    return g_page.Field(5).text();
}

// What the rows say now (co-op's host status and the Lobby's room, its players). No lock of ours held: they take
// their own.
SessionView ViewNow(View view) {
    HosCoopStatus st{};
    st.size = sizeof st;
    CoopHookshot::HostMenu().Status(&st);
    SessionView v;
    if (view == View::kMenu) {
        v.menu = CoopPause::NativeView();
        v.menu_tab = g_menu_tab.load(), v.menu_top = g_menu_top.load();
    }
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
    if (view == View::kMain || view == View::kSession) {   // (row 223: the key items, page 2 of the details list)
        v.tally_ok = CoopHookshot::KeyItemTallyNow(v.tally);
        v.detail_page = g_detail_page.load();
    }
    if (const std::string& title = CoopWindowBrand::TitleOf(CoopRuntime::GameDir()); title != CoopWindowBrand::kTitle) {
        v.version = title;   // the kit's release (0.11.6), as the title bar
    }
    v.confirm_leave = Confirming(View::kHost, kHostRowStop) || Confirming(View::kJoin, kJoinRowLeave);
    v.confirm_kick = Confirming(View::kPlayerHost, 2);
    v.confirm_ban = Confirming(View::kPlayerHost, 3);
    v.confirm_click = g_confirm_by_mouse.load();
    const CoopLobby::Seen seen = CoopLobby::Now();
    if (!v.s.hosting && !seen.refused.empty()) {   // (turned away: co-op's menu says "Press Leave, then join again")
        v.turned_away = CoopTitleMenu::ShortReason(seen.refused);
        v.banned = seen.banned;
    } else if (CoopTitleMenu::ShownState(st.state, v.s.hosting, seen.connected) == HOS_COOP_JOINING) {
        // (told to connect, not yet taken in: still joining, as co-op's menu and the Lobby tab say; a host's approval
        // can take a while. A run showed "In a session" while the host had not let this game in yet)
        v.connecting = true;
    }
    v.players = seen.connected ? static_cast<int>(seen.players.size()) : 0;
    v.s.listed = v.players;
    v.s.page = g_players_page.load();
    if ((view == View::kPlayers || view == View::kChat) && v.s.in_one) {   // (the session's chat to look back at, row 282;
                                                                          // the Chat view's too, row 340)
        v.s.chat_page = g_chat_page.load();
        for (const CoopHook::ChatLine& l : CoopHook::ChatHistory()) {   // ("12:03 Saria: hi", chat-box-340)
            v.chat.push_back(CoopChatHistory::Stamped(l.age_ms, l.notice ? CoopI18n::Tr(l.text) : l.text));
        }
    }
    if (seen.connected) {
        for (const CoopLobby::PlayerSeen& p : seen.players) {
            if (p.self && v.s.self < 0) v.s.self = static_cast<int>(&p - seen.players.data());
            if (view == View::kPlayers) v.names.push_back(p.name + (p.self ? " (you)" : p.host ? " (host)" : ""));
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
    if ((view == View::kMain || view == View::kHost || view == View::kJoin) && !v.s.in_one && !v.s.by_launcher) {
        v.room_name = CoopPause::RoomName();
        v.s.list_room = CoopPause::ListRoom();
        v.s.auto_rejoin = CoopPause::AutoRejoin();
        v.s.rejoining = CoopPause::AutoRejoining();   // (a drop is tried again with the setting off too: reconnect)
    }
    if (view == View::kLan) {
        v.search = BrowseSearch();
        v.s.browse_filter = g_browse_filter.load(), v.s.browse_sort = g_browse_sort.load();
        const auto games = SearchedGames(v.search);
        v.s.lan_listed = static_cast<int>(games.size());
        v.s.lan_page = g_lan_page.load();
        for (std::size_t i = 0; i < games.size(); ++i) {
            const CoopLan::Heard& h = games[i];
            v.lan_rows.push_back(CoopLan::RowText(h, coop::protocol::kProtocolVersion));
            v.lan_list.push_back(ListLine{h.game.name + "'s game" + (h.game.room.empty() ? "" : ": " + h.game.room),
                                          ListValue(h.game.players, h.game.max,
                                                    h.game.protocol == coop::protocol::kProtocolVersion)});
            if (i < 32 && CoopLan::Joinable(h, coop::protocol::kProtocolVersion)) v.s.lan_joinable |= 1u << i;
        }
        const std::vector<CoopRoomList::Room> rooms = SearchedRooms(v.search);
        for (const CoopRoomList::Room& r : rooms) {
            v.online_rows.push_back(CoopRoomList::CellText(r, coop::protocol::kProtocolVersion));
            // (the same words as the Lobby tab's Public games: CoopRoomList::DetailText)
            v.online_list.push_back(ListLine{ListName(r.host, r.room),
                                             CoopI18n::Tr(CoopRoomList::DetailText(r, coop::protocol::kProtocolVersion)),
                                             RowAction::kNone, false, true, true});   // (the room's name is its own; the detail is already ours)
        }
        const CoopRoomList::Snapshot all = CoopRoomList::Now();
        v.online_state = all.state.empty() ? std::string() : CoopI18n::Tr(all.state);
        v.s.online_listed = static_cast<int>(rooms.size());
        v.s.online = g_online.load();
        g_browse_listed = BrowseListed(v.s);
        v.browse_all_out = v.s.online ? rooms.empty() && !all.rooms.empty()
                                      : games.empty() && !CoopLanNet::Games(NowMs()).empty();
        v.s.cell_page = g_cell_page.load();
        v.s.list_room = CoopPause::ListRoom();   // (the files' setting; read only while this view shows)
        v.relay_set = CoopPause::RelaySet();   // (no relay: the online list's line types one)
        v.cell = g_cell.load();
        // (the relay asked again while the Online list shows: at most every CoopRoomList::kEveryMs, from its own thread)
        CoopRoomList::Look(CoopRoomList::Viewer::kFindAGame, v.s.online && !v.s.in_one && !v.s.by_launcher, NowMs(),
                           CoopPause::Relay());
    }
    if (view == View::kJoin) {
        v.s.rejoin = CoopPause::Rejoin(&v.rejoin_host);
        v.relay_set = CoopPause::RelaySet();   // (co-op's own lock: before ours, never inside it)
    }
    if (view == View::kSession || view == View::kMain || view == View::kPassword ||
        view == View::kHost) {   // (the details list; row 339b: the Host view's card)
        v.s.has_password = v.s.hosting && st.password[0] != 0;
        v.s.password_shown = v.s.has_password && g_show_password.load();
        if (v.s.password_shown) v.host_password.assign(st.password, strnlen(st.password, sizeof st.password));
    }
    if (view == View::kSession) {
        std::lock_guard lock(g_says_mutex);
        v.says = g_says;
    }
    if (view == View::kJoin || view == View::kLanGame) {
        std::lock_guard lock(g_mutex);   // (the fields are the page's; no other lock of ours is held here)
        v.typing = g_page.Typing();
        v.room_field = g_page.Field(0).Shown(v.typing == 0, kRowChars - (v.typing == 0 ? 12 : 4));   // ("Room or IP: " typing, else "To: ")
        v.join_address = g_page.Field(0).text().find_first_of(".:") != std::string::npos;
        if (const std::string& f = g_page.Field(0).text(); v.join_address) {
            const auto colon = f.rfind(':');
            v.join_port = colon != std::string::npos ? std::atoi(f.c_str() + colon + 1) : coop::protocol::kDefaultPort;
        }
        v.password_field = g_page.Field(1).Shown(v.typing == 1, kRowChars - 10);  // ("Password: ")
        v.room_ready = v.s.room_ready = g_page.Field(0).Ready();
        v.s.lan_password = !g_page.Field(1).text().empty();
        v.lan_game = g_lan_pick.row;
    }
    {
        std::lock_guard lock(g_mutex);   // (the page's typing: the list's rows are its keys while a field is typed into)
        if (const int t = g_page.Typing(); t >= 0) {
            v.typing_lines = TypingLines(t, g_page.Field(t), g_page.TypingLetter());
            v.typing_key = g_page.TypingKey();
        } else if (!g_menu_typing_lines.empty()) {   // (co-op's menu types into its row: Settings and look)
            v.typing_lines = g_menu_typing_lines;
            v.typing_key = g_menu_key;
        }
    }
    if (v.s.hosting) v.asking = CoopLobby::Asking();
    v.s.asking = !v.asking.empty();
    return v;
}

// The rows' live texts while our page shows: at most every 250 ms (asked before co-op's status and the Lobby are read,
// so they are not copied every frame), at once for a new opening of the pages; a pane only when its words changed.
std::atomic<bool> g_live_poke{false};   // a field changed: the rows are due at their next update

bool LiveDue(std::uint64_t gen) {
    std::lock_guard lock(g_live_mutex);
    const std::uint64_t now = NowMs();
    if (gen != g_live_gen) {
        g_live_gen = gen;
        for (LiveSlot& l : g_live) l.shown.clear();   // (a new opening: its panes show the pack's words again)
    } else if (now - g_live_ms < 250 && !g_live_poke.exchange(false)) {
        return false;
    }
    g_live_ms = now;
    return true;
}

// The game browser's list (View::kLan): the header and a page of games in the pack's Options rows (Pa_List_00..06 in our
// page's own layout), each its name on the left and its players on the right; the arrows between which an Options row
// shows its value hidden. The row picked bright and the others dimmed while the pad or the mouse is in the list; all
// hidden on every other view. Looked up once an opening; an older pack has none, and the browser lists nothing then.
// g_live_mutex.
std::uint64_t g_cells_gen = 0;
// (the list's panes: kListRows, and the eighth, Pa_List_07, only Settings and look shows: kMenuMost a page)
constexpr int kLinePanes = kMenuMost + 1;
std::array<std::uint64_t, kLinePanes> g_list_panes{};
std::array<CoopShowStep::Fade, kLinePanes> g_list_vis{};   // row 379: FadeVisible
std::array<float, kLinePanes> g_list_alpha{};
std::array<float, kLinePanes> g_list_home{};   // their own x (+0x6c) as the layout puts them (Settings and look moves them)
// Our page's five rows: dimmed while the list has the pad (the game's cursor frame stays on its row there); on the
// browser, the list not shown dimmed too, as a tab.
std::array<std::uint64_t, kRows> g_row_panes{};
std::array<float, kRows> g_rows_alpha{};
std::atomic<bool> g_rows_alpha_stale{false};   // (a moment's hiding changed one: LiveCells sets them all again)
std::uint64_t g_rows_keep = 0;   // (the button left shown in a moment's hiding, see-through: HideRowsAMoment)
// Each list row's value box (W_Base_01 and W_Base_03 in PaOptionBtnLevel_00): shown for a line with a value, not for a
// line of text (the details' header and their problem or hint), as Longshot Settings' header.
std::array<std::array<std::uint64_t, 2>, kLinePanes> g_list_box{};
std::array<std::array<bool, 2>, kLinePanes> g_list_box_own{};   // (as the layout has them: shown again so)
// (row 355 (c): each box's own bit as the first opening read it, -1 not yet: LayoutOwnShown. The panes live on across
// openings with the bits we set, so a later reading is ours, not the layout's)
std::array<std::array<int, 2>, kLinePanes> g_list_box_seen = CoopPauseTab::NoneSeen<kLinePanes>();
std::array<int, kLinePanes> g_list_box_vis{};
// Each list row's own value arrows (N_Content_00): shown only on a line that changes with Left and Right (ListLine::
// arrows: the typing keys' Letter).
std::array<std::uint64_t, kLinePanes> g_list_arrows{};
std::array<int, kLinePanes> g_list_arrows_vis{};
// Settings and look: the list moved left, beside the page's rows, so the menu's Link stands on the right (a tester: the
// model on the right, the options on the left, not so wide). In the layout's units (3840 across).
constexpr float kMenuListShift = -400.0f;   // (-520 overlapped the rows' panel, a tester)
std::atomic<int> g_menu_per_page{kCells};   // (seven with the pack's eighth list row)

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
// changes, when it could not be stopped, and every kFrameAgainMs (the game's controller may play Select / UnSelect on
// a copy of its button: the frame then followed the game's focus, not ours, until our cursor moved again).
struct FocusFrame {
    std::uint64_t select = 0, cursor = 0;   // W_Select_00, N_Cursor_00 (0: not in the part)
    std::uint64_t anim = 0;                 // the part's Select animation (0: not found; the panes alone then)
    bool select_own = false, cursor_own = false;   // W_Select_00, N_Cursor_00 shown at the opening (AllOwn)
    int set = -1;                           // the animation as last stopped: 1 its last frame, 0 its first, -1 not set
};
constexpr std::uint64_t kFrameAgainMs = 250;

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
    if (f.select != 0) SetVisible(ctx, f.select, on);
    if (f.cursor != 0) SetVisible(ctx, f.cursor, on);
    if (f.anim == 0 || (f.set == (on ? 1 : 0) && !again)) return nullptr;
    const char* why = StopAnimAt(ctx, f.anim, on);
    f.set = why == nullptr ? (on ? 1 : 0) : -1;   // (not stopped: tried again at the next update)
    return why;
}

// The frame left to the game again: W_Select_00 and N_Cursor_00 shown or not as the page's give-back says
// (CoopPauseTab::GivenBackShown: the one the game's cursor is on now), the animation at its first frame if ours had it
// at its last.
void GiveFrameBack(void* ctx, FocusFrame& f, bool select_shown, bool cursor_shown) {
    if (f.select != 0) SetVisible(ctx, f.select, select_shown);
    if (f.cursor != 0) SetVisible(ctx, f.cursor, cursor_shown);
    if (f.anim != 0 && f.set == 1) StopAnimAt(ctx, f.anim, false);
    f.set = -1;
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

// The + page's (Pa_Coop_00's) frames (player report 276). Its rows are copies of System's buttons and the game's focus
// manager frames the one its cursor is on; while the list has the pad (a game, a key or co-op's menu's line picked:
// LiveCells' `picked`) that cursor stays on the rows' button, dimmed, while a line of the list is the one lit. Then the
// rows' frames are hidden and the picked line's own frame (its Options row's W_Select_00 and Select animation) is ours;
// with the rows' pad they are the game's again. g_live_mutex.
std::array<FocusFrame, kRows> g_plus_row_frames{};
std::array<FocusFrame, kLinePanes> g_plus_line_frames{};
CoopPauseTab::PageCursor g_plus_cursor{};   // from LiveCells' pick (frame_line: the list's pane; list: it has the pad)
bool g_plus_frames_ours = false;            // the frames set by PlusFrames (false: the game's)
std::uint64_t g_plus_frames_ms = 0;
CoopPauseTab::PageCursor g_plus_cursor_set{};

// The rows with nothing on them not shown; the game's cursor on one goes on to the nearest shown (RowSkip, OnPad).
// g_live_mutex.
void ApplyBlankRows(void* ctx) {
    if (g_rows_moment.load()) return;
    const std::uint32_t blank = g_rows_blank.load();
    for (int r = 0; r < kRows; ++r) {
        const std::uint64_t pane = g_row_panes[static_cast<std::size_t>(r)];
        if (pane == 0) continue;
        const bool want = (blank & (1u << r)) == 0;
        if (((Read<std::uint32_t>(pane + 0xa8) & 1u) != 0) != want) {
            SetVisible(ctx, pane, want);
        }
    }
}

void PlacePane(void* ctx, std::uint64_t pane, float x);   // (below: the pages' slide's)

void LiveCells(void* ctx, std::uint64_t layout, std::uint64_t gen, const SessionView& v) {
    if (g_cells_gen != gen) {
        g_cells_gen = gen;
        g_plus_row_frames = {}, g_plus_line_frames = {}, g_plus_frames_ours = false;   // (this opening's panes)
        std::uint64_t table = 0;
        Call(ctx, kPaneTable, layout + 0x40, 0, 0, 0, 0, &table);
        const std::uint64_t ours = PartLayout(table, "Pa_Coop_00");
        int found = 0;
        for (int i = 0; i < kLinePanes; ++i) {
            char name[16];
            std::snprintf(name, sizeof name, "Pa_List_%02d", i);
            const std::uint64_t pane = PaneIn(ctx, ours, name);
            const std::size_t k = static_cast<std::size_t>(i);
            g_list_panes[k] = IsPart(pane) ? pane : 0;
            if (i > 0) g_cell_pane_at[k - 1] = g_list_panes[k];
            if (i == 0) g_head_pane_at = g_list_panes[k];
            g_list_vis[k] = {}, g_list_alpha[k] = -1, g_list_box_vis[k] = -1, g_list_box[k] = {};
            g_list_arrows[k] = 0, g_list_arrows_vis[k] = 0;
            g_list_home[k] = IsPart(pane) ? Read<float>(pane + 0x6c) : 0.0f;
            if (!IsPart(pane)) continue;
            if (i < kListRows) ++found;
            // (inside the row: the value's arrows and the check mark an Options row has, never ours; its value box)
            const std::uint64_t row = PartLayout(ours, name);
            for (const char* inner : {"N_Content_00", "P_CheckMark_00"}) {
                if (const std::uint64_t in = PaneIn(ctx, row, inner); in != 0) SetVisible(ctx, in, false);
            }
            g_list_arrows[k] = PaneIn(ctx, row, "N_Content_00");
            g_list_box[k] = {PaneIn(ctx, row, "W_Base_01"), PaneIn(ctx, row, "W_Base_03")};
            char anim[48];
            std::snprintf(anim, sizeof anim, "Pa_Coop_00/Pa_List_%02d/Select", i);
            g_plus_line_frames[k] = LookFrame(ctx, ours, name, layout, anim);
            for (std::size_t j = 0; j < 2; ++j) {
                const std::uint64_t b = g_list_box[k][j];
                g_list_box_own[k][j] = b != 0 && LayoutOwnShown(&g_list_box_seen[k][j], (Read<std::uint32_t>(b + 0xa8) & 1u) != 0);
            }
        }
        for (int r = 0; r < kRows; ++r) {
            char name[16];
            std::snprintf(name, sizeof name, "Pa_Button_%02d", r);
            const std::uint64_t pane = PaneIn(ctx, ours, name);
            g_row_panes[static_cast<std::size_t>(r)] = IsPart(pane) ? pane : 0;
            if (IsPart(pane)) g_plus_row_frames[static_cast<std::size_t>(r)] = LookFrame(ctx, ours, name, 0, "");
        }
        g_rows_alpha.fill(-1);
        g_menu_per_page = g_list_panes[kLinePanes - 1] != 0 ? kMenuMost : kCells;
        LOG_INFO(Core, "coop: pause tab: the game browser's list rows: {} of {}{}{}", found, kListRows,
                 found == kListRows ? "" : " (build the puppet pack again for the browser)",
                 g_list_panes[kLinePanes - 1] != 0 ? "; the eighth for Settings and look" : "");
    }
    // (the browser's games; on the main view and the Session view the session's details, DetailLines)
    const View view = ViewShown();
    // (a field typed into: the list is its keys, TypingLines, whatever the view; the page's own fields and Settings
    // and look's alike)
    const bool keys = !v.typing_lines.empty();
    const bool browse = !keys && view == View::kLan;
    const bool menu = view == View::kMenu;
    MenuList ml;
    if (menu) {   // (co-op's menu's page: its rows; the lines' menu rows kept for the pad and the mouse)
        ml = MenuLines(v.menu, v.menu_tab, v.menu_top, v.s.menu_list, g_menu_per_page.load());
        for (std::size_t k = 0; k < ml.lines.size() && k < static_cast<std::size_t>(kLinePanes); ++k) {
            if (g_list_arrows[k] == 0) TypedArrows(&ml.lines[k]);   // (no arrows in the row: typed, as before)
        }
        // (kept within the rows, or with the selected row in view; not over a header click made since the view was
        // read: a review's lost update)
        int was = v.menu_top;
        g_menu_top.compare_exchange_strong(was, ml.top);
        for (std::size_t k = 0; k < static_cast<std::size_t>(kLinePanes); ++k) {
            g_menu_line_row[k] = keys ? -1 : ml.rows[k], g_menu_line_pick[k] = !keys && ml.selectable[k];
        }
    }
    std::vector<ListLine> lines = keys ? v.typing_lines : browse ? ListLines(v) : menu ? ml.lines : DetailLines(view, v);
    lines.resize(kLinePanes);   // (the eighth: Settings and look's only)
    // (the list beside the rows on Settings and look, where it was on the others)
    for (std::size_t k = 0; k < static_cast<std::size_t>(kLinePanes); ++k) {
        if (g_list_panes[k] != 0) PlacePane(ctx, g_list_panes[k], g_list_home[k] + (menu ? kMenuListShift : 0.0f));
    }
    int games = 0;
    for (int c = 0; c < kCells; ++c) games += CellIndex(v.s, c) >= 0 ? 1 : 0;
    g_cell_games = browse ? games : 0;
    const int picked = keys ? v.typing_key : browse ? g_cell.load() : menu ? ml.picked : -1;
    // (the page's one cursor, player report 276: the line picked has the frame while the list has the pad, PlusFrames)
    g_plus_cursor = CoopPauseTab::CursorAt(-1, 0, picked >= 0, picked >= 0 ? picked + 1 : -1);
    for (int i = 0; i < kLinePanes; ++i) {
        const std::size_t k = static_cast<std::size_t>(i);
        const std::uint64_t pane = g_list_panes[k];
        if (pane == 0) continue;
        const bool on = !lines[k].name.empty();
        if (on) {
            // (the live text slots: 8..21 the first seven lines' name and value, 44 and 45 the eighth's)
            const int name_slot = i < kListRows ? 8 + 2 * i : 44, value_slot = i < kListRows ? 9 + 2 * i : 45;
            char path[64];
            std::snprintf(path, sizeof path, "Pa_Coop_00/Pa_List_%02d/T_Option_00", i);
            // The browser's own words (the header, "Looking for games...", a relay's state) in the
            // player's language; a game's name is the player's own and comes back unchanged.
            // (a line the page built is already in the player's language: own_name and own_value, never looked up
            // again, which would turn a player called "Link" into 林克)
            LiveText(ctx, layout, gen, path, name_slot, lines[k].own_name ? lines[k].name : CoopI18n::Tr(lines[k].name),
                     lines[k].name_tail, lines[k].name_brief);
            std::snprintf(path, sizeof path, "Pa_Coop_00/Pa_List_%02d/T_Text_00", i);
            LiveText(ctx, layout, gen, path, value_slot,
                     lines[k].value.empty()  ? std::string(" ")
                     : lines[k].own_value    ? lines[k].value
                                             : CoopI18n::Tr(lines[k].value));
            if (const int box = lines[k].value.empty() ? 0 : 1; g_list_box_vis[k] != box) {
                for (std::size_t j = 0; j < 2; ++j) {   // (with a value: as the layout has them; a line of text: none)
                    if (const std::uint64_t b = g_list_box[k][j]; b != 0) SetVisible(ctx, b, box != 0 && g_list_box_own[k][j]);
                }
                g_list_box_vis[k] = box;
            }
        }
        FadeVisible(ctx, pane, g_list_vis[k], on);
        if (const int arrows = on && lines[k].arrows ? 1 : 0; g_list_arrows[k] != 0 && g_list_arrows_vis[k] != arrows) {
            SetVisible(ctx, g_list_arrows[k], arrows != 0), g_list_arrows_vis[k] = arrows;
        }
        // (the header a little dim, as a table's; a game bright when picked, or all of them when the rows have the pad;
        // the details, which nothing picks, as Longshot Settings' lines not picked: an Options row's value box is the
        // game's bright orange, dimmed to its brown)
        const float alpha = keys                            ? (i == 0 || picked == i - 1 ? 1.0f : 0.45f)
                            : i == 0                        ? 0.7f
                            : menu && !ml.selectable[k]     ? 0.55f   // (a heading, a note)
                            : !browse && !menu              ? 0.55f
                            : picked < 0 || picked == i - 1 ? 1.0f
                                                            : 0.45f;
        if (on && g_list_alpha[k] != alpha) CallAlpha(ctx, pane, alpha), g_list_alpha[k] = alpha;
    }
    if (!g_rows_moment.load() && g_rows_alpha_stale.exchange(false)) g_rows_alpha.fill(-1);
    for (int r = 0; r < kRows; ++r) {
        const std::size_t k = static_cast<std::size_t>(r);
        const bool other_list = false;   // (one List row now: nothing dimmed for the list not shown)
        const float alpha = picked >= 0 ? 0.45f : other_list ? 0.55f : 1.0f;
        if (g_rows_moment.load()) break;   // (a moment's hiding: SystemButtons sets them back, then they are set again)
        if (g_row_panes[k] != 0 && g_rows_alpha[k] != alpha) CallAlpha(ctx, g_row_panes[k], alpha), g_rows_alpha[k] = alpha;
    }
}

// The + page's frames from its one cursor (g_plus_cursor), at every update of the pages screen while ours shows: while
// the list has the pad, no frame on the rows (the game's cursor stays on their button there) and the picked line's
// frame ours; else every frame the game's again, from where its cursor is now. `gen` the opening LiveCells looked up.
void PlusFrames(void* ctx, std::uint64_t gen, bool shown) {
    std::lock_guard lock(g_live_mutex);
    if (gen != g_cells_gen) return;   // (not looked up for this opening yet: LiveCells)
    const CoopPauseTab::PageCursor c = g_plus_cursor;
    const bool ours = shown && c.list;
    if (!ours) {
        if (!g_plus_frames_ours) return;
        // (given back from where the game's cursor is now, not as each was at the opening: review-01112-h, two outlines
        // after B from the list)
        const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
        const std::string game_on =
            g_pages_screen != 0 ? CoopModScreens::ButtonName(read, CoopModScreens::FocusedButton(read, g_pages_screen)) : "";
        const CoopPauseTab::GameFrame g = CoopPauseTab::GameFrameOf(game_on);
        const bool rows_sel = AllOwn(g_plus_row_frames, false), rows_cur = AllOwn(g_plus_row_frames, true);
        const bool lines_sel = AllOwn(g_plus_line_frames, false), lines_cur = AllOwn(g_plus_line_frames, true);
        for (int r = 0; r < kRows; ++r) {
            GiveFrameBack(ctx, g_plus_row_frames[static_cast<std::size_t>(r)], CoopPauseTab::GivenBackShown(rows_sel, r, g.row),
                          CoopPauseTab::GivenBackShown(rows_cur, r, g.row));
        }
        for (int i = 0; i < kLinePanes; ++i) {
            GiveFrameBack(ctx, g_plus_line_frames[static_cast<std::size_t>(i)],
                          CoopPauseTab::GivenBackShown(lines_sel, i, g.line), CoopPauseTab::GivenBackShown(lines_cur, i, g.line));
        }
        g_plus_frames_ours = false;
        LOG_INFO(Core, "coop: pause tab: the page's frames the game's again (the rows have the pad): the game's cursor on {} "
                       "(row {}, line {}; all shown as the layout had them: rows {}, lines {})",
                 game_on.empty() ? std::string("none") : game_on, g.row, g.line, rows_sel, lines_sel);
        return;
    }
    const std::uint64_t now = NowMs();
    const bool moved = !g_plus_frames_ours || !(c == g_plus_cursor_set);
    const bool again = moved || now - g_plus_frames_ms >= kFrameAgainMs;
    if (again) g_plus_frames_ms = now;
    for (FocusFrame& q : g_plus_row_frames) SetFrame(ctx, q, false, again);
    std::string why_all;
    for (int i = 0; i < kLinePanes; ++i) {
        if (const char* why = SetFrame(ctx, g_plus_line_frames[static_cast<std::size_t>(i)], i == c.frame_line, again)) {
            if (i == c.frame_line) why_all = why;
        }
    }
    if (moved) {
        LOG_INFO(Core, "coop: pause tab: the page's cursor on its list's line {} (the rows' frames hidden){}{}", c.frame_line,
                 why_all.empty() ? "" : ": its Select animation ", why_all);
    }
    g_plus_frames_ours = true, g_plus_cursor_set = c;
}

// --- The Settings page (the sixth tab: Longshot's options; coop_pause_tab.h "The Settings page") ---
// The category is the row the game's cursor is on while the rows have the pad; the list's page and its row picked
// (-1: the rows have the pad). Any thread.
std::atomic<int> g_set_category{0}, g_set_page{0}, g_set_row{-1};
std::atomic<int> g_set_count{0};   // the category's settings (the list's length)
// The rows' cursor as last read on the Settings page, in this opening of the pages: when it moves (the pad, or the
// mouse's steps), the category follows and the rows have the pad. g_mutex.
std::uint64_t g_set_seen_gen = 0;
int g_set_seen_row = -1;
constexpr std::uint64_t kMouseAMs = 400;   // an A this soon after the left button was down is the mouse's
std::uint64_t g_set_left_ms = 0;          // the left button last seen down on Longshot Settings. g_mutex.
std::uint64_t g_list_focus_fix_ms = 0;    // a Left last sent to bring the game's cursor back from the list. g_mutex.
// (that Left lands on the category beside the list's row, not the one shown: the category kept, and the steps back to
// it until then. A test run 2026-11-20: a click on the last setting's arrow turned the category to Debug. g_mutex)
std::atomic<std::uint64_t> g_key_end_ms{0};
std::uint64_t g_set_enter_ms = 0;   // when the settings list was entered (Right or A on a category). g_mutex   // when the PC's Enter or Esc last ended the page's typing
bool g_typing_seen = false;          // (the page typed at the last pad read; when typing last ended. g_mutex)
std::uint64_t g_typing_end_ms = 0;
// Back to the title (ToTitle): 0 none; 1 the pause menu to System and its cursor to Title Screen; 2 Title Screen
// pressed, the question awaited; 3 the question answered. With when it began, the last tap, and the pages as last seen.
std::atomic<int> g_to_title{0};
// Its times are the game's clock (CoopGameClock: it runs only while the game runs its frames, so a held or stalled game
// does not use the waits up); `held` the time an event held it (the menu cannot open then), `look` its last pad read.
std::atomic<std::uint64_t> g_to_title_ms{0}, g_to_title_phase_ms{0}, g_to_title_held_ms{0}, g_to_title_look_ms{0};
std::atomic<bool> g_to_title_holding{false};
std::uint64_t g_tap = 0, g_tap_until = 0, g_tap_next = 0;   // (a button held for a tap, then let go; g_mutex)
std::atomic<int> g_tap_downs{0};   // (the steps toward Title Screen so far)
std::atomic<std::uint64_t> g_pages_seen_ms{0};
std::atomic<std::uint64_t> g_pages_seen_game_ms{0};   // (the same, on the game's clock: ToTitle)
std::atomic<std::uint64_t> g_pages_seen_present{0};   // (the same, at which present: CoopFresh::Presents, PagesUpFrom)
std::atomic<int> g_pages_seen_state{-1}, g_pages_seen_page{-1};
std::atomic<std::uint64_t> g_test_tab_in{0}, g_test_tab_out{0};   // (the last pad with buttons, in and out: TestState)
int g_set_keep = -1;
float g_set_mouse_x = 0, g_set_mouse_y = 0;   // (the mouse's last place, when it last moved: settings)
std::uint64_t g_set_mouse_ms = 0;
std::uint64_t g_set_keep_until = 0, g_set_keep_step_ms = 0;
std::uint64_t g_set_click_ms = 0;          // our click on a setting (its arrow or its row): Longshot's A after it is not one
// Longshot's settings as last read (every 2 s while the page shows, and after a change). g_set_mutex.
std::mutex g_set_mutex;
std::vector<SettingRow> g_set_all;
std::uint64_t g_set_read_ms = 0;

std::vector<SettingRow> SettingsNow(std::uint64_t now_ms, bool fresh = false) {
    std::lock_guard lock(g_set_mutex);
    if (fresh || g_set_read_ms == 0 || now_ms - g_set_read_ms > 2000) {
        g_set_all.clear();
        for (const CoopLongshotSettings::Setting& x : CoopLongshotSettings::All()) {
            g_set_all.push_back(SettingRow{x.key, x.name, x.text, x.tab, x.value, x.lo, x.hi, x.step, x.restart, x.fixed});
            // (Debug tools turns on only in Longshot's own menu, which asks first: set through the bridge it only raises
            // that question there. Shown, dimmed, as one with nothing to choose here)
            if (x.key == "debug_tools") g_set_all.back().fixed = true, g_set_all.back().name = "Debug tools (F1 menu only)";
        }
        g_set_read_ms = now_ms;
    }
    return g_set_all;
}

// A setting moved as a press asks (SettingNext), on past a value Longshot does not take here (a list row walks only to
// the choices this PC has: the Upscaler to its engines): each next step that way, until one changes the setting. Nothing
// when no step does (its end, or nothing else here).
std::optional<CoopLongshotSettings::Setting> StepSetting(const SettingRow& r, int dir) {
    SettingRow at = r;
    for (int tries = 0; tries < 64; ++tries) {
        const int want = SettingNext(at, dir);
        if (want == at.value || want == r.value) return std::nullopt;
        if (auto after = CoopLongshotSettings::Set(r.key, want); after && after->value != r.value) return after;
        at.value = want;
    }
    return std::nullopt;
}

// (test, COOP_TEST_LONGSHOT_SETTINGS=1 only) Once a run, as Longshot Settings first shows: every setting Longshot lists
// is found in one category, and each one that can change is set a step (Right, or Left at its end) the way the page
// sets it, checked, and set back, checked; the log says each one and a summary. On a thread of its own: each set saves
// Longshot's options file. A tester's options are theirs to back up first (a Quality preset moved and put back sets
// its rows again).
std::atomic<bool> g_settings_test_ran{false};
void TestSettingsOnce() {
    const char* on = std::getenv("COOP_TEST_LONGSHOT_SETTINGS");
    if (on == nullptr || std::string_view(on) != "1" || g_settings_test_ran.exchange(true)) return;
    std::thread([] {
        const std::vector<CoopLongshotSettings::Setting> all = CoopLongshotSettings::All();
        std::vector<SettingRow> rows;
        for (const auto& x : all) {
            rows.push_back(SettingRow{x.key, x.name, x.text, x.tab, x.value, x.lo, x.hi, x.step, x.restart, x.fixed});
            if (x.key == "debug_tools") rows.back().fixed = true;   // (as SettingsNow: Longshot's own menu only)
        }
        int changed = 0, fixed = 0, failed = 0, nowhere = 0;
        std::string per;
        for (int c = 0; c < kSettingRows; ++c) {
            per += std::string(" ") + kSettingTabs[static_cast<std::size_t>(c)] + " " +
                   std::to_string(SettingsOf(rows, c).size());
        }
        for (const SettingRow& r : rows) {
            int in = 0;
            for (int c = 0; c < kSettingRows; ++c) {
                for (const SettingRow& o : SettingsOf(rows, c)) in += o.key == r.key ? 1 : 0;
            }
            if (in != 1) {
                ++nowhere;
                LOG_WARNING(Core, "coop: settings test: {} (tab {}) is in {} categories", r.key, r.tab, in);
            }
            if (r.fixed || r.hi <= r.lo) {
                ++fixed;
                LOG_INFO(Core, "coop: settings test: {} ({}, {}): {} - nothing to choose here", r.key, r.tab, r.name, r.text);
                continue;
            }
            auto there = StepSetting(r, 1);   // (as the page's Right, or Left at its end)
            if (!there) there = StepSetting(r, -1);
            const auto back = CoopLongshotSettings::Set(r.key, r.value);
            const bool went = there && there->value != r.value, returned = back && back->value == r.value;
            if (went && returned) {
                ++changed;
            } else {
                ++failed;
            }
            LOG_INFO(Core, "coop: settings test: {} ({}, {}): {} -> {} -> {}: {}", r.key, r.tab, r.name, r.text,
                     there ? there->text : std::string("(refused)"), back ? back->text : std::string("(refused)"),
                     went && returned ? "ok" : !went ? "NOT CHANGED" : "NOT PUT BACK");
        }
        LOG_INFO(Core, "coop: settings test: {} settings: {} changed and put back, {} with nothing to choose, {} failed, {} "
                       "not in exactly one category; by category:{}",
                 rows.size(), changed, fixed, failed, nowhere, per);
        g_live_poke = true;
    }).detach();
}

// A setting of the category's list set as a press asks (dir: -1 Left, +1 Right, 0 A). After the lock, as Act.
void ChangeSetting(int index, int dir) {
    const std::vector<SettingRow> rows = SettingsOf(SettingsNow(NowMs()), g_set_category.load());
    if (index < 0 || index >= static_cast<int>(rows.size())) return;
    const SettingRow& r = rows[static_cast<std::size_t>(index)];
    if (r.fixed || SettingNext(r, dir) == r.value) return;
    const auto after = StepSetting(r, dir);
    LOG_INFO(Core, "coop: pause tab: settings: {} from {} to {}{}{}", r.key, r.text, after ? after->text : r.text,
             after ? "" : " (Longshot took no step that way)", after && after->restart ? " (after a restart)" : "");
    SettingsNow(NowMs(), true);
    g_live_poke = true;
}

// The Settings page's words: its rows (the categories) and the list (a page of the category's settings), its picked
// row bright and the others dimmed while the list has the pad, a fixed one dimmed always, the rows dimmed then too.
// Live texts 22..26 and 41 (the six rows) and 27..40 (the list: a name and a value each). g_live_mutex.
std::uint64_t g_set_gen = 0;
std::array<std::uint64_t, kSettingListRows> g_set_list{};
std::array<std::uint64_t, kSettingRows> g_set_rows{};
std::array<CoopShowStep::Fade, kSettingListRows> g_set_vis{};   // row 379: FadeVisible
std::array<float, kSettingListRows> g_set_alpha{};
// Settings a page: seven when the pack's page has its eighth list row (Pa_List_07), else six. Any thread.
std::atomic<int> g_set_per_page{kSettingsPerPage};
// The live text slots of the list's row i: its name, its value (27..40 for the first seven, 42 and 43 the eighth's).
int SetNameSlot(int i) { return i < 7 ? 27 + 2 * i : 42; }
int SetValueSlot(int i) { return i < 7 ? 28 + 2 * i : 43; }
std::array<float, kSettingRows> g_set_rows_alpha{};

void LiveSettings(void* ctx, std::uint64_t layout, std::uint64_t gen) {
    if (g_settings_pane == 0) return;
    if (g_set_gen != gen) {
        g_set_gen = gen;
        std::uint64_t table = 0;
        Call(ctx, kPaneTable, layout + 0x40, 0, 0, 0, 0, &table);
        const std::uint64_t page = PartLayout(table, "Pa_Settings_00");
        for (int i = 0; i < kSettingListRows; ++i) {
            char name[16];
            std::snprintf(name, sizeof name, "Pa_List_%02d", i);
            const std::uint64_t pane = PaneIn(ctx, page, name);
            g_set_list[static_cast<std::size_t>(i)] = IsPart(pane) ? pane : 0;
            g_set_vis[static_cast<std::size_t>(i)] = {}, g_set_alpha[static_cast<std::size_t>(i)] = -1;
            if (const std::uint64_t mark = PaneIn(ctx, PartLayout(page, name), "P_CheckMark_00"); mark != 0) {
                SetVisible(ctx, mark, false);   // (an Options row's check mark: never ours)
            }
            if (i == 0) {   // (the header: no value box and no arrows, so it never looks like a setting with no value)
                for (const char* inner : {"W_Base_01", "W_Base_03", "N_Content_00"}) {
                    if (const std::uint64_t in = PaneIn(ctx, PartLayout(page, name), inner); in != 0) SetVisible(ctx, in, false);
                }
            }
        }
        for (int r = 0; r < kSettingRows; ++r) {
            char name[16];
            std::snprintf(name, sizeof name, "Pa_Button_%02d", r);
            const std::uint64_t pane = PaneIn(ctx, page, name);
            g_set_rows[static_cast<std::size_t>(r)] = IsPart(pane) ? pane : 0;
            g_set_rows_alpha[static_cast<std::size_t>(r)] = -1;
        }
    }
    for (int r = 0; r < kSettingRows; ++r) {
        char path[64];
        std::snprintf(path, sizeof path, "Pa_Settings_00/Pa_Button_%02d/T_Btn_00", r);
        // (the category's words in the player's language, as the pack's labels are)
        LiveText(ctx, layout, gen, path, r < kRows ? 22 + r : 41,
                 CoopI18n::Tr(kSettingTabs[static_cast<std::size_t>(r)]));
    }
    const std::vector<SettingRow> rows = SettingsOf(SettingsNow(NowMs()), g_set_category.load());
    g_set_count = static_cast<int>(rows.size());
    const int page = g_set_page.load(), picked = g_set_row.load(), category = g_set_category.load();
    const int per_page = g_set_list[kSettingListRows - 1] != 0 ? kSettingsPerPageMost : kSettingsPerPage;
    g_set_per_page = per_page;
    const std::vector<ListLine> lines = SettingLines(
        rows, page, category >= 0 && category < kSettingRows ? kSettingTabs[static_cast<std::size_t>(category)] : "", per_page);
    const int pages = SettingPages(static_cast<int>(rows.size()), per_page), at_page = (page % pages + pages) % pages;
    for (int i = 0; i < kSettingListRows; ++i) {
        const std::size_t k = static_cast<std::size_t>(i);
        const std::uint64_t pane = g_set_list[k];
        if (pane == 0) continue;
        const bool on = !lines[k].name.empty();
        if (on) {
            char path[64];
            std::snprintf(path, sizeof path, "Pa_Settings_00/Pa_List_%02d/T_Option_00", i);
            // The setting's name and its value in the player's language (coop_i18n.h): the rows are
            // built in English in coop_pause_tab.cpp, and each is looked up as it is handed over.
            LiveText(ctx, layout, gen, path, SetNameSlot(i), CoopI18n::Tr(lines[k].name), lines[k].name_tail,
                     lines[k].name_brief);
            std::snprintf(path, sizeof path, "Pa_Settings_00/Pa_List_%02d/T_Text_00", i);
            LiveText(ctx, layout, gen, path, SetValueSlot(i),
                     lines[k].value.empty() ? std::string(" ") : CoopI18n::Tr(lines[k].value));
        }
        FadeVisible(ctx, pane, g_set_vis[k], on);
        // (the header a little dim, as the browser's; a setting bright when picked, or all while the rows have the pad)
        const std::size_t at = static_cast<std::size_t>(at_page * per_page + i - 1);
        const bool fixed = i > 0 && at < rows.size() && rows[at].fixed;
        const float alpha = i == 0 ? 0.7f : fixed ? 0.4f : picked < 0 || picked == i - 1 ? 1.0f : 0.5f;
        if (on && g_set_alpha[k] != alpha) CallAlpha(ctx, pane, alpha), g_set_alpha[k] = alpha;
    }
    for (int r = 0; r < kSettingRows; ++r) {
        const std::size_t k = static_cast<std::size_t>(r);
        const float alpha = picked >= 0 ? 0.45f : 1.0f;
        if (g_set_rows[k] != 0 && g_set_rows_alpha[k] != alpha) CallAlpha(ctx, g_set_rows[k], alpha), g_set_rows_alpha[k] = alpha;
    }
}

// The settings list's rows where the game puts them now (as ReadCellBoxes: an Options row's bar, 1880 wide), and the
// x of a row's two arrows from its centre (PaOptionBtnLevel_00: its value at +500, the arrows 360 either side of it).
constexpr float kArrowLeftX = 140.0f, kArrowRightX = 860.0f, kArrowReach = 90.0f;
std::array<RowBox, kSettingListRows> ReadSettingBoxes() {
    std::array<RowBox, kSettingListRows> boxes{};
    for (int i = 0; i < kSettingListRows; ++i) {
        const std::uint64_t pane = g_set_list[static_cast<std::size_t>(i)];
        float m[12] = {};
        if (pane == 0 || !CoopRuntime::Read(pane + 0x28, m, sizeof m) || !(m[0] > 1e-3f) || !(m[4] > 1e-3f)) continue;
        if ((Read<std::uint32_t>(pane + 0xa8) & 1u) == 0) continue;
        boxes[static_cast<std::size_t>(i)] = RowBox{true, m[9] - 940.0f * m[0], m[10] - 70.0f * m[4],
                                                    m[9] + 940.0f * m[0], m[10] + 70.0f * m[4]};
    }
    return boxes;
}

void LiveRows(void* ctx, std::uint64_t layout, std::uint64_t gen, const SessionView& v) {
    std::lock_guard lock(g_live_mutex);
    if (layout == 0 || gen != g_live_gen) return;   // (another opening came meanwhile: its own turn sets them)
    const std::vector<std::string> rows = RowTexts(ViewShown(), v);
    std::uint32_t blank = 0;
    for (int i = 0; i < kRows && i < kLiveSlots; ++i) {
        char path[64];
        std::snprintf(path, sizeof path, "Pa_Coop_00/Pa_Button_%02d/T_Btn_00", i);
        // The row's words in the player's language (coop_i18n.h). The rows are built in English in
        // coop_pause_tab.cpp (its tests read them so), and each whole row is looked up here, as it is
        // handed to the game: the rows with a value ("Room: 3", "Kick Saria") are the table's shapes.
        const std::string& text = rows[static_cast<std::size_t>(i)];
        if (text.empty()) blank |= 1u << i;
        LiveText(ctx, layout, gen, path, i, text.empty() ? std::string(" ") : text);   // (a pane's text is never empty; the rows are already in the player's language: RowTexts, whose bare player names must not be looked up)
    }
    g_rows_blank = blank;
    LiveCells(ctx, layout, gen, v);
    ApplyBlankRows(ctx);   // (after LiveCells: it finds the rows' panes)
    // (player report 261: never filled now: Longshot Settings opens Longshot's own menu, the page never shows)
    if (g_page.SettingsUsable() && g_page.Shown() && g_page.Which() == 1) LiveSettings(ctx, layout, gen);
}

// The pages' panes, looked up once per opening (`calls`: ctx may call(); else looked up at a later update).
void LookPages(void* ctx, bool calls, const Facts& f, std::uint64_t gen) {
    if (gen != g_pages_gen) {
        g_pages_gen = gen, g_pages_screen = f.screen, g_pages_looked = false, g_pages_ok = false;
        g_system_pane = 0, g_coop_pane = 0;
        g_settings_button = g_settings_button_coop = g_settings_button_set = 0, g_settings_button_shown = -1, g_set_buttons = {};
        g_mp_button = g_mp_button_coop = g_mp_button_set = 0, g_coop_buttons = {}, g_sys_buttons = {};
        g_cl_button = g_cl_button_coop = g_cl_button_set = 0;
        g_sys_hidden = false;   // (a new opening: System's buttons as the game shows them)
        g_rows_keep = 0;        // (an older opening's pane: never called on)
    }
    if (g_pages_looked || !calls || f.layout == 0) return;
    g_pages_looked = true;
    g_system_pane = FindOwnPane(ctx, f.layout, "Pa_System_00");
    // (0.11.9, the owner: one home per thing: co-op's pages are the - menu's tabs, so the + menu has no Multiplayer
    // page and System no Multiplayer or Customize Link button; Longshot Settings is System's one page of ours)
    g_coop_pane = 0;
    g_pages_ok = IsPart(g_system_pane);
    g_settings_pane = FindOwnPane(ctx, f.layout, "Pa_Settings_00");
    if (!IsPart(g_settings_pane)) g_settings_pane = 0;
    // System's two buttons of ours and the same two in our pages, the pages' own rows, and System's own lower buttons
    // with their heights
    {
        std::uint64_t table = 0;
        Call(ctx, kPaneTable, f.layout + 0x40, 0, 0, 0, 0, &table);
        const auto button = [&](const char* page, const char* name) {
            const std::uint64_t b = PaneIn(ctx, PartLayout(table, page), name);
            return IsPart(b) ? b : 0;
        };
        g_settings_button = button("Pa_System_00", "Pa_Button_05");
        g_settings_button_coop = button("Pa_Coop_00", "Pa_Button_05");
        g_settings_button_set = button("Pa_Settings_00", "Pa_Button_05");
        // (an older pack's Multiplayer and Customize Link buttons, Pa_Button_06 and 07: hidden, as the pack stores them)
        g_mp_button_set = button("Pa_Settings_00", "Pa_Button_06");
        g_cl_button_set = button("Pa_Settings_00", "Pa_Button_07");
        for (int r = 0; r < kRows; ++r) {
            char name[16];
            std::snprintf(name, sizeof name, "Pa_Button_%02d", r);
            const std::size_t k = static_cast<std::size_t>(r);
            g_set_buttons[k] = button("Pa_Settings_00", name);
            g_coop_buttons[k] = button("Pa_Coop_00", name);
            g_sys_buttons[k] = button("Pa_System_00", name);
            g_sys_rest_y[k] = g_sys_buttons[k] != 0 ? Read<float>(g_sys_buttons[k] + kPaneOwnY) : 0.0f;
        }
        g_settings_button_shown = -1;
        LOG_INFO(Core, "coop: pause tab: System's button of ours: Longshot Settings (Pa_Button_05) {:#x}{}",
                 g_settings_button, g_settings_button != 0 ? "" : " (not in the pack: build it again)");
    }
    g_pages_layout = f.layout;
    LOG_INFO(Core, "coop: pause tab: the pages' panes: Pa_System_00 {:#x}, Pa_Settings_00 {:#x}{}", g_system_pane,
             g_settings_pane, g_pages_ok ? "" : " (no System page: Longshot Settings stays off)");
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

// The pages: our page over System's, or System's alone. The rows' texts once per opening.
// The pages' slide (Page::Do::slide, SlideOffsets): our page and System's both shown and moved from their own places
// each update of the pages, then the one that went hidden and both back at their places. g_mutex.
struct Slide {
    int dir = 0;                  // 0: none
    std::uint64_t start_ms = 0, gen = 0;
    // The two pages (the one to the right: the later tab; the one to the left), their own places (+0x6c) as they were
    // when it began, and which one stays shown at its end.
    std::uint64_t right = 0, left = 0, stays = 0;
    float right_x = 0, left_x = 0;
};
Slide g_slide;

// A page of Page::Do's numbering: 0 System's, 1 the Multiplayer page, 2 the Settings page (0 when the pack has none).
std::uint64_t PageOf(int page) {
    return page == 0 ? g_system_pane : page == 1 ? g_coop_pane : g_settings_pane;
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

void EndSlide(void* ctx) {
    if (g_slide.dir == 0) return;
    if (g_slide.gen == g_pages_gen) {   // (a new opening has its own panes, at their places)
        PlacePane(ctx, g_slide.right, g_slide.right_x);
        PlacePane(ctx, g_slide.left, g_slide.left_x);
    }
    g_slide.dir = 0;
}

// Each update of the pages while a slide goes on; at its end the page that went is hidden.
void StepSlide(void* ctx, std::uint64_t now_ms) {
    if (g_slide.dir == 0) return;
    if (g_slide.gen != g_pages_gen || !g_pages_ok) {
        g_slide.dir = 0;
        return;
    }
    const float p = SlideProgress(now_ms - g_slide.start_ms);
    const auto [right, left] = SlideOffsets(g_slide.dir, p);
    PlacePane(ctx, g_slide.right, g_slide.right_x + right);
    PlacePane(ctx, g_slide.left, g_slide.left_x + left);
    if (p >= 1.0f) {
        const Slide was = g_slide;
        EndSlide(ctx);
        SetVisible(ctx, was.right, was.stays == was.right);
        SetVisible(ctx, was.left, was.stays == was.left);
    }
}

// Our page shown (no slide going on): it alone of the three, at each update of the pages. Seen in a run (2026-11-19):
// with the menu opened again on the Settings page, two Pa_Button_00 handed the focus to each other at every update
// and the pad's up and down did nothing, as if System's page were shown too; a slide from Multiplayer was right. A
// page found shown that should not be is hidden, and logged the first times.
int g_page_fixes = 0;
void KeepPageShown(void* ctx, int which) {
    const std::uint64_t want = which == 1 ? g_settings_pane : g_coop_pane;
    if (want == 0) return;
    for (const std::uint64_t pane : {g_system_pane, g_coop_pane, g_settings_pane}) {
        if (pane == 0) continue;
        const bool shown = (Read<std::uint32_t>(pane + 0xa8) & 1u) != 0;
        if (shown == (pane == want)) continue;
        SetVisible(ctx, pane, pane == want);
        if (++g_page_fixes <= 8) {
            LOG_INFO(Core, "coop: pause tab: the {} page was {}: {} again ({} so far)",
                     pane == g_system_pane ? "System" : pane == g_coop_pane ? "Multiplayer" : "Settings",
                     shown ? "shown" : "hidden", shown ? "hidden" : "shown", g_page_fixes);
        }
    }
}

// The pages screen's one shown button the game's cursor is on (CursorOnState: the focus on it or coming to it; never
// the one it is leaving), by its name ("" none, or more than one): System's Longshot Settings button (Pa_Button_05) is
// not a row RowOfButton knows. (Player report 261: the one the focus left a moment ago counted too.)
std::string FocusedShownName() {
    const std::uint64_t pages = g_pages_screen;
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

// Which of System's buttons of ours the game's cursor is on (0 Multiplayer, 1 Longshot Settings, 2 Customize Link, -1
// one of the game's own or none): SystemButtonOf over every shown button of the page, the game's own too, so an A on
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
        if (name == "Pa_Button_06" && g_mp_button != 0) ours = 0;   // (0.11.9: never; an old pack's)
        if (name == "Pa_Button_05" && g_page.SettingsUsable()) ours = 1;
        if (name == "Pa_Button_07" && g_cl_button != 0) ours = 2;
        seen.push_back({ours, state, box->x0, box->y0, box->x1, box->y1});
    }
    float x = 0, y = 0;
    bool held = false;
    std::optional<std::pair<float, float>> mouse;
    if (LayoutCursor(&x, &y, &held)) mouse = std::make_pair(x, y);
    return SystemButtonOf(seen, mouse);
}

// System's two buttons of ours, at each update of the pages: Multiplayer shown while our pages can be used, Longshot
// Settings while it can (with its page's sixth row, its Debug category), System's lower buttons placed around them
// (Options, Special Actions, Multiplayer, Longshot Settings, Title Screen). The game's cursor is never moved by a call:
// moved onto System's button with f_8088ffc0 as a page was left, neither B nor + closed the menu any more (a run,
// 2026-11-19). The game carries its cursor by the buttons' names, else to the nearest shown: so a page opening hides
// its rows but the first (ApplyPages), and a page left by B hides System's other buttons, until the cursor is on the
// one it should be (kRowsBackMs at most). Where it went is logged. g_mutex.
constexpr std::uint64_t kRowsBackMs = 400;
constexpr float kSystemTightStep = 160.0f;   // (the lower group with ours: five rows from Options down)
std::uint64_t g_rows_back_ms = 0;            // the hidden ones shown again then (0: none hidden)
int g_rows_back_logged = 0;                  // (how soon they came back, logged the first times)
std::string g_rows_back_when;                // ... or as soon as the game's cursor is on this button
std::vector<std::pair<std::uint64_t, bool>> g_rows_hidden;   // (a pane, and whether it is shown again)
int g_open_trace = 0, g_left_trace = 0;  // (trace) the game's cursor's button logged this many more times
std::uint64_t g_open_since = 0, g_left_since = 0;
std::string g_open_said, g_left_said;
void TraceCursor(const char* when, int* left, std::uint64_t since, std::string* said, std::uint64_t now) {
    if (*left <= 0 || now - since < 100) return;
    const std::string name = FocusedShownName();
    if (name != *said) {
        *said = name;
        LOG_INFO(Core, "coop: pause tab: {}, the game's cursor on {}", when, name.empty() ? std::string("no one shown button") : name);
        --*left;
    }
    if (now - since > 5000) *left = 0, said->clear();
}
// `keep`: the one button left shown for the game's cursor to land on, see-through meanwhile, so that the page's
// buttons come all at once: the game puts its cursor there only ~250 ms after (a run's log), and that button alone
// showed first, then the others (a tester: "it loads menu items top to bottom").
constexpr float kKeepAlpha = 0.02f;   // (the landing button's: not 0, which the game's cursor skips)
void HideRowsAMoment(void* ctx, std::vector<std::pair<std::uint64_t, bool>> panes, const char* until,
                     std::uint64_t keep) {
    for (const auto& [pane, back] : panes) {
        if (pane != 0) SetVisible(ctx, pane, false);
    }
    if (keep != 0) CallAlpha(ctx, keep, kKeepAlpha);
    g_rows_keep = keep;
    g_rows_hidden = std::move(panes), g_rows_back_when = until, g_rows_back_ms = NowMs() + kRowsBackMs;
    g_rows_moment = true;
}
void PlacePaneY(void* ctx, std::uint64_t pane, float y) {
    if (pane == 0 || Read<float>(pane + kPaneOwnY) == y) return;
    CoopRuntime::Write(pane + kPaneOwnY, &y, sizeof y);
    Call(ctx, kPaneMoved, pane);
}
// System's lower buttons in order, ours among them (shown: 1 Multiplayer, 2 Longshot Settings); or all at their own
// places with none of ours.
void PlaceSystemButtons(void* ctx, int shown) {
    if (g_sys_buttons[2] == 0 || g_sys_buttons[3] == 0 || g_sys_buttons[4] == 0) return;
    std::vector<std::uint64_t> order{g_sys_buttons[2], g_sys_buttons[3]};
    if ((shown & 4) != 0) order.push_back(g_cl_button);
    if ((shown & 1) != 0) order.push_back(g_mp_button);
    if ((shown & 2) != 0) order.push_back(g_settings_button);
    order.push_back(g_sys_buttons[4]);
    if (shown == 0) {
        for (int r = 2; r < kRows; ++r) PlacePaneY(ctx, g_sys_buttons[static_cast<std::size_t>(r)], g_sys_rest_y[static_cast<std::size_t>(r)]);
        return;
    }
    const float top = g_sys_rest_y[2], step = order.size() > 4 ? kSystemTightStep : g_sys_rest_y[2] - g_sys_rest_y[3];
    for (std::size_t i = 0; i < order.size(); ++i) PlacePaneY(ctx, order[i], top - step * static_cast<float>(i));
}
// System's own buttons (and its two of ours) hidden while one of our pages is in System's place (g_sys_hidden): hidden
// with their page only, the game's cursor and Longshot's mouse still went to them (a run, 2026-11-19: an A on the
// Multiplayer page's Session view chose System's Longshot Settings button, under Back, once System's lower buttons
// were placed lower).
bool SystemOwn(std::uint64_t pane) {
    return pane != 0 && (pane == g_mp_button || pane == g_settings_button || pane == g_cl_button ||
                         std::find(g_sys_buttons.begin(), g_sys_buttons.end(), pane) != g_sys_buttons.end());
}
void SystemButtons(void* ctx) {
    const std::uint64_t now = NowMs();
    const int want = (g_page.Usable() && g_mp_button != 0 ? 1 : 0) | (g_page.SettingsUsable() && g_settings_button != 0 ? 2 : 0) |
                     (g_page.Usable() && g_cl_button != 0 && !CoopCharColours::ModPresent() ? 4 : 0);   // (row 207: with
                                                                // Character Select, Customize is in its own screen)
    const bool over = g_page.Shown();
    if (want != g_settings_button_shown || over != g_sys_hidden) {
        if (over != g_sys_hidden) {
            for (const std::uint64_t b : g_sys_buttons) {
                if (b != 0) SetVisible(ctx, b, !over);
            }
            g_sys_hidden = over;
        }
        if (g_mp_button != 0) SetVisible(ctx, g_mp_button, !over && (want & 1) != 0);
        if (g_settings_button != 0) SetVisible(ctx, g_settings_button, !over && (want & 2) != 0);
        if (g_cl_button != 0) SetVisible(ctx, g_cl_button, !over && (want & 4) != 0);
        if (g_rows_back_ms == 0 && g_settings_button_set != 0) SetVisible(ctx, g_settings_button_set, (want & 2) != 0);
        if (want != g_settings_button_shown) {
            PlaceSystemButtons(ctx, want);
            g_settings_button_shown = want;
            LOG_INFO(Core, "coop: pause tab: System's buttons of ours: Customize Link {}, Multiplayer {}, Longshot Settings {}",
                     (want & 4) != 0 ? "shown" : g_cl_button == 0 ? "not in the pack" : "hidden",
                     (want & 1) != 0 ? "shown" : "hidden", (want & 2) != 0 ? "shown" : "hidden");
        }
    }
    // (the rows hidden for an opening or a leaving back once the game's cursor is where it should be; not System's
    // own while our page is back over it, nor our page's rows with nothing on them, ApplyBlankRows'. The focused
    // button's own name: the one shown button in a focus state (FocusedShownName) came only with the 400 ms, as
    // others were still in a focus state, so a tester saw System's Multiplayer button alone half a second after B, and
    // the page's rows come in one after another as it opened, 2026-11-19)
    bool landed = false;
    if (g_rows_back_ms != 0 && g_pages_screen != 0) {
        const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
        landed = CoopModScreens::ButtonName(read, CoopModScreens::FocusedButton(read, g_pages_screen)) == g_rows_back_when;
    }
    if (g_rows_back_ms != 0 && (now >= g_rows_back_ms || landed)) {
        if (++g_rows_back_logged <= 8) {
            LOG_INFO(Core, "coop: pause tab: the rows hidden a moment shown again after {} ms ({})",
                     now + kRowsBackMs - g_rows_back_ms, landed ? "the game's cursor on " + g_rows_back_when : "time");
        }
        g_rows_back_ms = 0;
        const std::uint32_t blank = g_rows_blank.load();
        for (const auto& [pane, back] : g_rows_hidden) {
            if (pane == 0 || !back || (g_sys_hidden && SystemOwn(pane))) continue;
            bool empty = false;
            for (int r = 0; r < kRows; ++r) {
                if (g_coop_buttons[static_cast<std::size_t>(r)] == pane) empty = (blank & (1u << r)) != 0;
            }
            if (!empty) SetVisible(ctx, pane, true);
        }
        g_rows_hidden.clear();
        if (g_rows_keep != 0) CallAlpha(ctx, g_rows_keep, 1.0f), g_rows_keep = 0, g_rows_alpha_stale = true;
        g_rows_moment = false;
    }
    if (g_page.TakeOpened()) {
        if (g_page.Which() == 1) {
            g_set_page = 0, g_set_row = -1, g_set_seen_row = -1, g_live_poke = true;   // (the category: the cursor's row)
            TestSettingsOnce();   // (COOP_TEST_LONGSHOT_SETTINGS=1 only)
        } else {
            g_live_poke = true;
        }
        g_open_trace = 4, g_open_since = now, g_open_said.clear();
        LOG_INFO(Core, "coop: pause tab: {} opened from System", g_page.Which() == 1 ? "Longshot Settings" : "the Multiplayer page");
    }
    if (g_page.TakeLeft()) {
        // (B: System's other buttons hidden a moment, so the game's cursor comes back to the page's button)
        const bool settings = g_page.Which() == 1;
        const bool customize = !settings && g_page.OpenedFrom() == 2;   // (back onto the Customize Link button)
        std::vector<std::pair<std::uint64_t, bool>> others;
        for (const std::uint64_t b : g_sys_buttons) others.emplace_back(b, true);
        if (!settings) others.emplace_back(g_settings_button, (want & 2) != 0);
        if (settings || customize) others.emplace_back(g_mp_button, (want & 1) != 0);
        if (!customize && g_cl_button != 0) others.emplace_back(g_cl_button, (want & 4) != 0);
        // (the button to land on all but see-through, so the page's buttons come all at once: at alpha 0 the game's
        // cursor never landed on it and every page change waited the whole 400 ms, a run's log 2026-11-19; 0.02 is
        // tried, and the log line after says whether it landed)
        HideRowsAMoment(ctx, std::move(others), settings ? "Pa_Button_05" : customize ? "Pa_Button_07" : "Pa_Button_06",
                        settings ? g_settings_button : customize ? g_cl_button : g_mp_button);
        g_left_trace = 4, g_left_since = now, g_left_said.clear();
        LOG_INFO(Core, "coop: pause tab: {} left (B): System again", settings ? "Longshot Settings" : "the Multiplayer page");
    }
    TraceCursor("as the page opened", &g_open_trace, g_open_since, &g_open_said, now);
    TraceCursor("after the page", &g_left_trace, g_left_since, &g_left_said, now);
}

// Where a page sits in the slides: System and Longshot Settings (in System's place) at 0, Multiplayer to the right.
int SlidePlace(int page) {
    return page == 1 ? 1 : 0;
}

void ApplyPages(void* ctx, const Facts& f, const Page::Do& d) {
    const std::uint64_t layout = f.layout;
    if (layout == 0 || !g_pages_ok) return;
    if (d.set_page) {
        EndSlide(ctx);   // (one going on: both back at their places first)
        const std::uint64_t from = PageOf(d.page_from), to = PageOf(d.page_to);
        if (d.slide != 0 && from != 0 && to != 0 && from != to) {
            g_slide.dir = d.slide, g_slide.start_ms = NowMs(), g_slide.gen = g_pages_gen;
            const bool to_right = SlidePlace(d.page_to) > SlidePlace(d.page_from);
            g_slide.right = to_right ? to : from, g_slide.left = to_right ? from : to;
            g_slide.stays = to;
            g_slide.right_x = Read<float>(g_slide.right + 0x6c), g_slide.left_x = Read<float>(g_slide.left + 0x6c);
            for (const std::uint64_t pane : {g_system_pane, g_coop_pane, g_settings_pane}) {
                if (pane != 0) SetVisible(ctx, pane, pane == from || pane == to);
            }
            StepSlide(ctx, g_slide.start_ms);
            LOG_INFO(Core, "coop: pause tab: the pages slide from page {} to page {} (places x {:.0f} and {:.0f})",
                     d.page_from, d.page_to, g_slide.left_x, g_slide.right_x);
        } else {
            for (const std::uint64_t pane : {g_system_pane, g_coop_pane, g_settings_pane}) {
                if (pane != 0) SetVisible(ctx, pane, pane == (to != 0 ? to : g_system_pane));
            }
            // (a page of ours opening from its System button: its rows but the first hidden a moment, so the game's
            // cursor lands on the first: carried by the button's name it went to Longshot Settings' sixth row, Debug,
            // and with that one hidden to the nearest, Motion (runs, 2026-11-19); SystemButtons shows them again)
            if (d.page_from == 0 && (d.page_to == 1 || d.page_to == 2)) {
                const auto& rows = d.page_to == 2 ? g_set_buttons : g_coop_buttons;
                std::vector<std::pair<std::uint64_t, bool>> hide;
                for (int r = 1; r < kRows; ++r) hide.emplace_back(rows[static_cast<std::size_t>(r)], true);
                if (d.page_to == 2) hide.emplace_back(g_settings_button_set, g_page.SettingsUsable());
                HideRowsAMoment(ctx, std::move(hide), "Pa_Button_00", rows[0]);   // (as above)
            }
        }
    }
    if (d.set_texts) {
        // (the rows' words are the live texts', LiveRows: the pane-text call never reaches their "=T_Btn_00" panes)
        // Inside our copy: its controller picture (System's, not ours) hidden.
        std::uint64_t table = 0;
        Call(ctx, kPaneTable, layout + 0x40, 0, 0, 0, 0, &table);
        for (const char* page : {"Pa_Coop_00", "Pa_Settings_00"}) {
            const std::uint64_t ours = PartLayout(table, page);
            if (ours == 0) continue;
            const std::uint64_t controller = PaneIn(ctx, ours, "Pa_SystemController_00");
            if (IsPart(controller)) SetVisible(ctx, controller, false);
            LOG_INFO(Core, "coop: pause tab: {}'s controller picture {}", page, IsPart(controller) ? "hidden" : "not found");
        }
        // (and the Longshot Settings button our copies of System's page have too: the Multiplayer page's stays hidden;
        // Longshot Settings' Longshot Settings button is its sixth category row, SystemButtons')
        for (const std::uint64_t b : {g_settings_button_coop, g_mp_button_coop, g_mp_button_set, g_cl_button_coop,
                                      g_cl_button_set}) {
            if (b != 0) SetVisible(ctx, b, false);
        }
    }
}

// A screen's own menu sound by name, on its update (CoopModsRuntime::ScreenSound: the screen's sound user's search,
// then kScreenSound; row 424: kScreenSound returns nothing, so the search says whether the game knows the name).
void PlaySound(void* ctx, std::uint64_t screen, const char* name) {
    const CoopModScreens::Sound got = CoopModsRuntime::ScreenSound(g_api, ctx, screen, name);
    // (each name's first play, and each change of what it did, said once; menu-polish-01113: B's "button_cancel" was
    // never heard in a run, a name the game does not know is silent)
    static std::mutex said_mutex;
    static std::vector<std::pair<std::string, CoopModScreens::Sound>> said;
    std::lock_guard lock(said_mutex);
    auto it = std::find_if(said.begin(), said.end(), [&](const auto& s) { return s.first == name; });
    if (it != said.end() && it->second == got) return;
    if (it == said.end()) said.emplace_back(name, got);
    else it->second = got;
    LOG_INFO(Core, "coop: pause tab: the menu sound {} {}", name, CoopModScreens::SoundSaid(got));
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
std::array<std::uint64_t, 4> g_game_tabs{};
std::array<float, 4> g_game_tabs_x{};
std::array<std::uint64_t, 4> g_game_words{};   // each game tab's T_Text_00: its drawn width says whether the tab shows a word
std::array<std::uint64_t, kMinusTabs> g_minus_panes{}, g_minus_words{};
std::array<std::uint64_t, kMinusTabs> g_minus_tab_words{};   // each of ours' T_Text_00 (its drawn width: TabRowX)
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
        g_game_tabs = {}, g_game_words = {}, g_minus_panes = {}, g_minus_words = {}, g_minus_tab_words = {}, g_minus_ok = false,
        g_minus_shown = false;
        g_strip_btns = {}, g_strip_moved = false;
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
            g_game_words[static_cast<std::size_t>(i)] = PaneIn(ctx, PartLayout(table, name), "T_Text_00");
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
        g_minus_tab_words[static_cast<std::size_t>(i)] = PaneIn(ctx, PartLayout(table, name), "T_Text_00");
        g_minus_ok = g_minus_ok && IsPart(g_minus_panes[static_cast<std::size_t>(i)]);
    }
    // (F6 and F1, and co-op's tabs in Longshot's F1 menu: whether this pack has our - tabs, known at any opening of the
    // pause menu (the strip is the + and the - menu's), not only after an F6 or F1 run: our tabs' parts are in the
    // strip's layout or not. Only when the game's own tabs were found: a failed lookup says nothing)
    if (g_game_tabs[2] != 0) g_players_no_tabs = !g_minus_ok;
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

// The - strip as one row (R1, 2026-11-21: ours placed after Map ran past the strip's right end, Mods not seen, and the
// game's R label stayed on Multiplayer): the game's shown tabs and ours centred where the game's were, packed by their
// words (TabRowX, charsel-tab-0119: one game step apart spread seven tabs over the bar), the L and R labels as far
// from the row's ends as the game has them. Everything back at the game's own places whenever ours are not shown (the + menu uses the same strip). Own X (+0x6c) only, as the game's own place setter.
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
    // (one compact row by the words' widths: TabRowX)
    std::vector<float> widths;
    const auto width_of = [&](std::uint64_t text) { return text != 0 ? Read<float>(text + kPaneTextWidth) : 0.0f; };
    for (int k = 0; k < game; ++k) widths.push_back(width_of(g_game_words[static_cast<std::size_t>(k)]));
    for (int i = 0; i < kMinusTabs; ++i) widths.push_back(width_of(g_minus_tab_words[static_cast<std::size_t>(i)]));
    const std::vector<float> row = TabRowX(first, step, game, widths);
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
std::uint64_t g_minus_frames_ms = 0;         // the frames' animations last stopped again (kFrameAgainMs)
std::vector<std::uint64_t> g_minus_hide;               // (that layout's panes ours never shows)
// The page's list on the right (its Pa_List_00..07, the game's Options rows, as the + page's was): a view's details,
// the game browser's games, the typing keys, co-op's menu's page (Co-op settings) or the Mods tab's. Their panes, each
// one's value box and arrows (as LiveCells has them), and the lines MinusWords set for ApplyMinusPage to show.
struct MinusList {
    std::uint64_t pane = 0, arrows = 0;
    std::array<std::uint64_t, 2> box{};
    std::array<bool, 2> box_own{};
    CoopShowStep::Fade vis;   // row 379: FadeVisible
    int box_vis = -1, arrows_vis = -1;
    float alpha = -1.0f;
};
std::array<MinusList, kLinePanes> g_minus_lists{};
std::array<std::array<int, 2>, kLinePanes> g_minus_box_seen = CoopPauseTab::NoneSeen<kLinePanes>();   // (row 355 (c), as g_list_box_seen)
// The list's ZL and ZR (row 264): the game's own button icons beside the heading of a list with pages. The game shows a
// button as a letter of its button-icon font (External_00) in an icon pane of its own, never inside words
// (coop_list_pages.h: in our heading's words pane the letters drew as empty boxes). Our page is a copy of the System
// page's layout, so it has that page's controller picture (Pa_SystemController_00, hidden on ours), whose ZL and ZR keys
// (PaControllerKeyL_00 / R_00: the icon T_IconL_00 / T_IconR_00 in External_00 beside a label) are those icons: while
// the heading has pages the picture shows with only those two keys, their labels hidden, each key's icon the game's own
// GuideKeyIcon message (Longshot points those letters at the player's own controls), one left and one right of the
// heading row, as the strip's L and R stand either side of its tabs. Looked up with the page (LookMinusPage).
// Row 339b: the same picture's card (its paper window P_BG_00, drawn through its capture C_Base_00 into P_Base_00: the
// System page's own dark burnt-paper card behind its controller picture) is the list's panel (ListCardShown): the
// picture then shows with the card alone, or with the card and the keys.
struct MinusKeys {
    std::uint64_t picture = 0;              // Pa_SystemController_00's pane (0: not found, the heading alone)
    std::array<std::uint64_t, 2> keys{};    // its Pa_BtnZL_00, Pa_BtnZR_00
    std::array<std::uint64_t, 2> card{};    // its C_Base_00, P_Base_00 (0: not found, no card)
    std::vector<std::uint64_t> hide;        // the picture's other panes, and the two keys' labels
    int vis = -1;                           // what shows as last set (bit 0 the keys, bit 1 the card); -1 not set
    float alpha = -1.0f;
    bool icons_said = false;
};
MinusKeys g_minus_keys;
// The picture's panes other than the ZL and ZR keys and the card (PaSystemController_00: N_All_00's and N_Basic_00's
// children).
constexpr const char* kKeysOthers[] = {"N_CapGuide_00", "N_CapGuideSh_00", "P_ReCapGuide_00", "P_Guide_00", "N_L_00",
                                       "N_R_00", "N_Minus_00", "N_Plus_00", "N_LStick_00", "N_ABXY_00", "N_CrossKey_00",
                                       "N_RStick_00"};
constexpr const char* kCardPanes[] = {"C_Base_00", "P_Base_00"};
// tabs-card-0121 (rc4 shots 18 / 34: the controller drawn over our list): the capture C_Base_00 holds, beside the card
// P_BG_00, the System page's controls guide: its title A_Title_00, the controller picture Pa_Controller_00 and the
// guide's label lines N_Guide_00 (the game's PaSystemController_00). Ours hides them, so only the card is captured;
// the System page's own picture is another copy of the part, untouched. Any of them missing: no card (keys alone).
constexpr const char* kCardOthers[] = {"A_Title_00", "Pa_Controller_00", "N_Guide_00"};
// The card where the list is: in the game's place (the picture at (540, -146) on the page, PaSystemMenu_00; P_Base_00 at
// (0, 60) in it, 2560 x 1360) it spans y -766..594, but the list's eight rows (pause_menu.py: ROW_TOP 420, ROW_STEP
// -172, 126 high) span 483..-847, centre -182. So the picture goes kCardDrop lower (its y kPictureY - kCardDrop): the
// card centred on the rows, -862..498 (15 to spare each end; x -740..1820 around the rows' -420..1500, clear of the
// buttons' column at -1690..-970 and of the title's shown name and underline, whose bottom is near 570).
constexpr float kPictureY = -146.0f, kCardDrop = 96.0f;
// Each key's part in its own N_ZL_00 / N_ZR_00 (the game's at (-+268, 0)): the picture at (540, -146 - kCardDrop) on
// the page, N_Basic_00 at (0, 230) in it, N_ZL_00 / N_ZR_00 at (-+580, 210), each key's icon 213.28 inward of its part
// and 8 up; so with the key at y kKeyY + kCardDrop the ZL icon's centre stands at (-490, 420) and ZR's at (1570, 420):
// level with the heading row (pause_menu.py: the rows at x 540, 1880 wide, the heading at y 420), 90 outside its ends.
// ZL's x is -kKeyX, ZR's kKeyX.
constexpr float kKeyX = 663.0f, kKeyY = 118.0f;
// The keys' icons: the game's own messages (StaticMsg/GuideKeyIcon's ZL and ZR), or the System page's own texts for
// them (LayoutMsg/PlusMenu_00) when that file is not loaded.
constexpr const char* kKeyIconPaths[] = {"Pa_CoopMinus_00/Pa_SystemController_00/Pa_BtnZL_00/T_IconL_00",
                                         "Pa_CoopMinus_00/Pa_SystemController_00/Pa_BtnZR_00/T_IconR_00"};
constexpr const char* kKeyIconLabels[] = {"ZL", "ZR"};
constexpr const char* kKeyIconSystem[] = {"Pa_System_00-Pa_SystemController_00-Pa_BtnZL_00-T_IconL_00",
                                          "Pa_System_00-Pa_SystemController_00-Pa_BtnZR_00-T_IconR_00"};
std::array<ListLine, kLinePanes> g_minus_lines{};       // (g_mutex) the lines shown; name "" not shown
// (g_mutex) what MinusWords last read for the cursor: the lines that can be picked, the line it had picked (co-op's
// menu's selection or a field's key; -1 none), whether the list's moves are co-op's menu's own (raw: its pick then,
// else the Page's line while the list has the pad, read at each update: ApplyMinusPage)
std::uint32_t g_minus_pickable = 0;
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
constexpr const char* kMinusNotePath = "Pa_Message_00/T_Message_00";
// Row 339b: the page's title (CoopPauseTab::PageTitle) in the game's item-name heading top-left of the page (pause_menu.py's
// Pa_CoopTitle_00, a part of PaActorInfo_00: its name PaActorName_00's T_Name_00 over its underline), its words through
// Coop_Minus_23. An older pack (no title): none, as 0.12.0.
constexpr int kMinusTitleSlot = kMinusSlots + 2;
constexpr const char* kMinusTitlePath = "Pa_CoopMinus_00/Pa_CoopTitle_00/Pa_Name_00/T_Name_00";
std::array<LiveSlot, kMinusSlots + 3> g_minus_live{};
std::uint64_t g_minus_help = 0;     // Pa_CoopHelp_00's pane (LookMinusPage; 0: an older pack). g_mutex
std::string g_minus_help_text;      // the help shown ("" none: hidden), MinusWords. g_mutex
CoopShowStep::Fade g_minus_help_vis;   // row 379: FadeVisible (shown as last set)
std::uint64_t g_minus_note = 0;     // Pa_Message_00's pane (LookMinusPage, co-op's own screen; 0: none). g_mutex
float g_minus_note_x = 0.0f;        // its own x as the pack placed it (the page's slide added, as the rows')
std::string g_minus_note_text;      // the note shown in it ("" none: hidden), MinusWords. g_mutex
CoopShowStep::Fade g_minus_note_vis;   // row 379: FadeVisible (shown as last set)
// Row 339b: the list heading's ornament (pause_menu.py's Pa_CoopDeco_00, the game's list separator under the heading
// row), stored hidden in the pack. Row 365: no heading above the list any more (CoopPauseTab::BottomHeading), so it
// is kept hidden (LookMinusPage). 0: an older pack, none.
std::uint64_t g_minus_deco = 0;     // its pane in our page's part (LookMinusPage). g_mutex
bool g_minus_card_want = false;     // row 339b: the list's card (MinusKeys) as MinusWords last said. g_mutex
// Row 370: the list's ZL / ZR keys as MinusWords last said: the list pages (its heading's `paged`, read before
// BottomHeading, which shows no heading of words: "Chat  Page 3/3" is not drawn, its keys are). g_mutex
bool g_minus_keys_want = false;
// Row 365: how far line 0's pane went down, from the top place to the bottom one (LookMinusPage, ListPlaces); the
// ZL / ZR keys go down as far, so they stay level with it. g_mutex
float g_minus_head_drop = 0.0f;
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

// The page's controller picture's ZL and ZR keys (MinusKeys), in the page's part layout `part`: found, the rest of the
// picture and the keys' labels hidden, the keys placed beside the heading; the picture itself then shown by
// ApplyMinusKeys, no longer among the panes ours always hides. Anything not found: no keys, the picture stays hidden.
void LookMinusKeys(void* ctx, std::uint64_t part) {
    g_minus_keys = MinusKeys{};
    const std::uint64_t picture = PaneIn(ctx, part, "Pa_SystemController_00");
    const std::uint64_t inner = IsPart(picture) ? PartLayout(part, "Pa_SystemController_00") : 0;
    MinusKeys k;
    const char* names[] = {"Pa_BtnZL_00", "Pa_BtnZR_00"};
    const char* labels[] = {"T_GuideL_00", "T_GuideR_00"};
    for (std::size_t i = 0; i < 2 && inner != 0; ++i) {
        const std::uint64_t key = PaneIn(ctx, inner, names[i]);
        const std::uint64_t label = IsPart(key) ? PaneIn(ctx, PartLayout(inner, names[i]), labels[i]) : 0;
        if (label == 0) break;
        k.keys[i] = key;
        k.hide.push_back(label);
    }
    for (const char* name : kKeysOthers) {
        const std::uint64_t q = k.keys[1] != 0 ? PaneIn(ctx, inner, name) : 0;
        if (q == 0) break;
        k.hide.push_back(q);
    }
    if (k.hide.size() != 2 + std::size(kKeysOthers)) {
        LOG_INFO(Core, "coop: pause tab: the - menu's page: no ZL / ZR keys in its controller picture: the list's heading alone");
        return;
    }
    for (const std::uint64_t q : k.hide) SetVisible(ctx, q, false);
    for (std::size_t i = 0; i < 2; ++i) k.card[i] = PaneIn(ctx, inner, kCardPanes[i]);
    std::vector<std::uint64_t> card_others;
    for (const char* name : kCardOthers) {
        if (const std::uint64_t q = PaneIn(ctx, inner, name); q != 0) card_others.push_back(q);
    }
    if (card_others.size() == std::size(kCardOthers)) {
        for (const std::uint64_t q : card_others) k.hide.push_back(q), SetVisible(ctx, q, false);
    }
    const bool picture_off = card_others.size() == std::size(kCardOthers);   // (never the card with the picture on it)
    if (k.card[0] == 0 || k.card[1] == 0 || !picture_off) {   // (no card: the keys alone, in the game's place)
        for (const std::uint64_t q : k.card) {
            if (q != 0) k.hide.push_back(q), SetVisible(ctx, q, false);
        }
        k.card = {};
        LOG_INFO(Core, "coop: pause tab: the - menu's page: no card in its controller picture: the list on the backdrop");
    }
    const float drop = k.card[0] != 0 ? kCardDrop : 0.0f;   // (the card centred on the rows: kCardDrop)
    PlacePaneY(ctx, picture, kPictureY - drop);
    for (std::size_t i = 0; i < 2; ++i) {   // (row 365: level with line 0's pane, at the list's foot)
        PlacePane(ctx, k.keys[i], i == 0 ? -kKeyX : kKeyX);
        PlacePaneY(ctx, k.keys[i], kKeyY + drop + g_minus_head_drop);
    }
    k.picture = picture;
    std::erase(g_minus_hide, picture);   // (shown with the keys alone: ApplyMinusKeys)
    SetVisible(ctx, picture, false);
    g_minus_keys = std::move(k);
}

// The keys shown while `paged` (the list's heading has pages, the page shown), at the heading's alpha; their icons set
// each time they show (a new opening's panes). The card shown while `card` (ListCardShown), at full alpha. g_mutex.
void ApplyMinusKeys(void* ctx, bool paged, bool card, float alpha) {
    MinusKeys& k = g_minus_keys;
    if (k.picture == 0) return;
    card = card && k.card[0] != 0;
    const int vis = (paged ? 1 : 0) | (card ? 2 : 0);
    if (k.vis != vis) {
        if (paged || card) {
            for (const std::uint64_t q : k.hide) SetVisible(ctx, q, false);   // (the part's own animations may show them)
        }
        for (const std::uint64_t q : k.keys) SetVisible(ctx, q, paged);
        for (const std::uint64_t q : k.card) {
            if (q != 0) SetVisible(ctx, q, card);
        }
        if (paged && (k.vis < 0 || (k.vis & 1) == 0)) {   // (their icons each time they show)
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
                LOG_INFO(Core, "coop: pause tab: the - menu's list: ZL / ZR icons beside its heading: {}",
                         why.empty() ? std::string("set") : why);
            }
        }
        SetVisible(ctx, k.picture, paged || card);
        if (paged || card) CallAlpha(ctx, k.picture, 1.0f);   // (the card at full alpha; the keys at the heading's)
        k.vis = vis, k.alpha = -1.0f;
    }
    if (paged && k.alpha != alpha) {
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
    g_minus_cursor_set = false, g_minus_frames_ms = 0, g_minus_pickable = 0, g_minus_words_picked = -1, g_minus_raw = false;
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
        l.box = {PaneIn(ctx, row, "W_Base_01"), PaneIn(ctx, row, "W_Base_03")};
        for (std::size_t j = 0; j < 2; ++j) {   // (row 355 (c): the layout's own bit, LayoutOwnShown)
            const bool now = l.box[j] != 0 && (Read<std::uint32_t>(l.box[j] + 0xa8) & 1u) != 0;
            l.box_own[j] = l.box[j] != 0 && LayoutOwnShown(&g_minus_box_seen[static_cast<std::size_t>(i)][j], now);
        }
        char anim[48];
        std::snprintf(anim, sizeof anim, "Pa_CoopMinus_00/Pa_List_%02d/Select", i);
        g_minus_line_frames[static_cast<std::size_t>(i)] = LookFrame(ctx, part, name, layout, anim);
    }
    // Row 365: the lines moved up one place, line 0's pane to the bottom place (CoopPauseTab::BottomHeading). The
    // places are the panes' own y as the pack laid them, whichever pane holds which now (a layout opened again keeps
    // where this put them), so the move is the same every time.
    {
        std::array<float, kLinePanes> ys{};
        for (int i = 0; i < kLinePanes; ++i) {
            const std::uint64_t q = g_minus_lists[static_cast<std::size_t>(i)].pane;
            ys[static_cast<std::size_t>(i)] = q != 0 ? Read<float>(q + kPaneOwnY) : 0.0f;
        }
        std::uint32_t have = 0;
        for (int i = 0; i < kLinePanes; ++i) have |= g_minus_lists[static_cast<std::size_t>(i)].pane != 0 ? 1u << i : 0u;
        const CoopPauseTab::ListPlaces places = CoopPauseTab::FootHeadingPlaces(ys, have);
        g_minus_head_drop = places.ok ? places.head_drop : 0.0f;
        for (int i = 0; i < kLinePanes && places.ok; ++i) {
            PlacePaneY(ctx, g_minus_lists[static_cast<std::size_t>(i)].pane, places.y[static_cast<std::size_t>(i)]);
        }
        LOG_INFO(Core, "coop: pause tab: the - menu's list: {}",
                 places.ok ? "line 1 on the top row, the heading's pane at the foot (row 365)"
                           : "lines not as the pack lays them: left in place");
    }
    g_minus_lines = {}, g_minus_line_alpha.fill(1.0f), g_minus_rows_set.fill(-1.0f);
    LookMinusKeys(ctx, part);
    if (found == kRows) g_minus_page = page, g_minus_part = part, g_minus_page_x = Read<float>(page + 0x6c);
    g_minus_help = PaneIn(ctx, part, "Pa_CoopHelp_00"), g_minus_help_text.clear(), g_minus_help_vis = {};
    if (g_minus_help != 0) SetVisible(ctx, g_minus_help, false), g_minus_help_vis.shown = 0;   // (shown with a help: ApplyMinusPage)
    // (row 339b: the heading's ornament, a part of the game's list separator; hidden until a heading shows)
    g_minus_deco = PaneIn(ctx, part, "Pa_CoopDeco_00");
    g_minus_card_want = false, g_minus_keys_want = false;
    if (!IsPart(g_minus_deco)) g_minus_deco = 0;
    if (g_minus_deco != 0) SetVisible(ctx, g_minus_deco, false);   // (row 365: never shown, no heading above the list)
    // (row 339b, 2b: the Players rows' hearts; the heart inside each is stored hidden in the game's layout: shown here
    // once, the part itself hidden until a row names a player)
    int hearts = 0;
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
        // (row 434: the node and whole heart an older pack stores hidden, made visible only while the part is hidden,
        // so they are first drawn after a calc; the part itself is put out by its own alpha, never hidden)
        const bool part_up = (Read<std::uint32_t>(h + 0xa8) & 1u) != 0;
        for (const std::uint64_t in : {node, whole}) {
            if ((Read<std::uint32_t>(in + 0xa8) & 1u) != 0) continue;
            if (part_up) LOG_INFO(Core, "coop: pause tab: {} has a hidden inner pane under a visible part (shown now)", name);
            SetVisible(ctx, in, true);
        }
        HeartLit& lit = g_minus_hearts_lit[static_cast<std::size_t>(i)];
        lit.vis = part_up ? 1 : 0;
        CallAlpha(ctx, h, 0.0f), lit.alpha = 0.0f;
        ++hearts;
    }
    if (hearts != CoopPauseTab::kHeartRows) g_minus_hearts.fill(0);   // (all or none: never a heart on some rows only)
    LOG_INFO(Core, "coop: pause tab: the - menu's page: the Players rows' hearts {}",
             hearts == CoopPauseTab::kHeartRows ? "found" : "not in the pack (or not whole)");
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
    g_minus_note = g_minus_native ? FindOwnPane(ctx, layout, "Pa_Message_00") : 0;
    if (!IsPart(g_minus_note)) g_minus_note = 0;
    g_minus_note_text.clear(), g_minus_note_vis = {};
    if (g_minus_note != 0) {
        g_minus_note_x = Read<float>(g_minus_note + 0x6c);
        SetVisible(ctx, g_minus_note, false), g_minus_note_vis.shown = 0;   // (shown with a note: ApplyMinusPage)
    }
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
        g_minus_keys.vis = -1;   // (shown again with the page as its list says)
        SetVisible(ctx, g_minus_page, on);
        g_minus_vis = on ? 1 : 0;
        LOG_INFO(Core, "coop: pause tab: the - menu's page {}", on ? kMinusTabNames[tab >= 0 ? tab : g_minus_page_tab] : "gone");
    }
    if (!on) {
        g_minus_page_tab = -1;
        FadeVisible(ctx, g_minus_note, g_minus_note_vis, false);
        return -1;
    }
    // (row 339b: the empty list's message box slides with the rows)
    if (g_minus_note != 0 && g_minus_note_vis.shown != 0) PlacePane(ctx, g_minus_note, g_minus_note_x + MinusSlideNow(now).page);
    if (tab < 0) return -1;   // (leaving: its rows as they were)
    if (tab != g_minus_page_tab) {   // (another tab: its rows read again before they show)
        g_minus_page_tab = tab, g_minus_rows_ms = 0, g_minus_shown_rows = ~0u, g_minus_cursor_set = false;
        g_minus_pickable = 0, g_minus_words_picked = -1, g_minus_raw = false;   // (the last tab's pick not this one's cursor)
        g_minus_texts = {}, g_minus_help_text.clear(), g_minus_note_text.clear(), g_minus_title_text.clear();
    }
    if (const bool note = !g_minus_note_text.empty(); g_minus_note != 0) {
        if (note && g_minus_note_vis.shown != 1) PlacePane(ctx, g_minus_note, g_minus_note_x + MinusSlideNow(now).page);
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
    // (row 339b: the column's panel behind the rows while any shows, as the System page's behind its buttons)
    FadeVisible(ctx, g_minus_column, g_minus_column_vis, rows != 0);
    // The page's one cursor (player report 276), read from the Page at this update: the rows' (MinusRow) or, while
    // the list or a field's keys have the pad, the list's line (the Page's MinusLine, or co-op's menu's own pick and a
    // key as MinusWords read them). The frame and every alpha below come from it, so the outline is on the one row or
    // line shown bright or on none (the brightness came from MinusWords' pass, up to 250 ms after the frame moved).
    const bool in_list = g_page.MinusInList();
    const bool list_now = in_list || g_page.Typing() >= 0;
    const int picked = !g_minus_raw && in_list ? g_page.MinusLine() : g_minus_words_picked;
    const CoopPauseTab::PageCursor cursor = CoopPauseTab::CursorAt(g_page.MinusRow(), rows, list_now, picked);
    const bool moved = !g_minus_cursor_set || !(cursor == g_minus_cursor);
    // (the frame itself is the button's own Select animation, as the game's buttons show it: lane R1 20261121-085053, the
    // pane alone made visible drew nothing, as PaCommonBtnThin_00's FunctionalAnimSelect / UnSelect key it and no
    // button controller plays them on the strip's copies; native, on CoopMenu_00, the game's may: stopped again every
    // kFrameAgainMs. The framed one's Select at its last frame, the others' at its first.)
    const bool again = moved || now - g_minus_frames_ms >= kFrameAgainMs;
    if (again) g_minus_frames_ms = now;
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
        if (const char* why = SetFrame(ctx, g_minus_line_frames[k], i == cursor.frame_line, again)) {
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
    for (int i = 0; i < kLinePanes; ++i) {
        g_minus_line_alpha[static_cast<std::size_t>(i)] = CoopPauseTab::MinusLineAlpha(i, g_minus_pickable, picked, list_now);
    }
    // (the list on the right: each line shown with its words (MinusWords set them), its value box only with a value,
    // its arrows only where Left and Right change it; the line picked bright, as the + page's list)
    for (int i = 0; i < kLinePanes; ++i) {
        const std::size_t k = static_cast<std::size_t>(i);
        MinusList& l = g_minus_lists[k];
        if (l.pane == 0) continue;
        const ListLine& line = g_minus_lines[k];
        const bool shown = !line.name.empty();
        FadeVisible(ctx, l.pane, l.vis, shown);
        if (!shown) continue;
        if (const int box = line.value.empty() ? 0 : 1; l.box_vis != box) {
            for (std::size_t j = 0; j < 2; ++j) {
                if (l.box[j] != 0) SetVisible(ctx, l.box[j], box != 0 && l.box_own[j]);
            }
            l.box_vis = box;
        }
        if (const int arrows = line.arrows ? 1 : 0; l.arrows != 0 && l.arrows_vis != arrows) {
            SetVisible(ctx, l.arrows, arrows != 0), l.arrows_vis = arrows;
        }
        if (l.alpha != g_minus_line_alpha[k]) CallAlpha(ctx, l.pane, g_minus_line_alpha[k]), l.alpha = g_minus_line_alpha[k];
    }
    // (row 339b, 2b: a heart beside each Players row that names a player)
    for (std::size_t i = 0; i < g_minus_hearts.size(); ++i) {
        LightHeart(ctx, g_minus_hearts[i], g_minus_hearts_lit[i], g_minus_hearts_want[i], i);
    }
    WatchHeartsClose();
    // (the heading's ZL and ZR icons beside it while its list has pages)
    // (and the list's card behind it while any line shows, ListCardShown)
    ApplyMinusKeys(ctx, g_minus_lists[0].pane != 0 && g_minus_keys_want, g_minus_card_want, g_minus_line_alpha[0]);
    // (the rows: the framed one bright, the others a little dim, all dimmed while the list has the pad)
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
// cannot be set does not show): the tab's own rows (RowTexts(MinusPage)) or, once a row opened one, its view's rows
// (RowTexts(View)), and the list on the right: the view's details (DetailLines), the game browser's games
// (ListLines), the typing keys (TypingLines), co-op's menu's page (Co-op settings, MenuLines) or the Mods tab's page.
// Which lines can be picked go to the Page (SetMinusLines), as whether a view shows (SetMinusInView).
void FollowSays();
int g_minus_view_seen = -1;   // the view MinusWords last showed (g_mutex)
// What MinusWords last drew, for the play-test bridge's `menu` state (MinusNow; its own lock: read from any thread).
std::mutex g_minus_drawn_mutex;
CoopMenuState::Minus g_minus_drawn;
void MinusWords(void* ctx, std::uint64_t layout, std::uint64_t gen, int tab) {
    if (tab < 0 || tab >= kMinusTabs) return;
    if (tab != static_cast<int>(MinusPage::kMods)) FollowSays();   // (a Host or Join refused: why, on the Session view)
    const View view = ViewShown();
    bool in_list = false;
    int row_now = -1, line_now = -1;   // (the rows' cursor and the list's line, for the help)
    {
        std::lock_guard lock(g_mutex);
        if (static_cast<int>(view) != g_minus_view_seen) {   // (another view: its first row, Co-op settings' its page's)
            g_minus_view_seen = static_cast<int>(view);
            g_page.MinusViewChanged(view == View::kMenu ? g_menu_tab.load() : 0);
        }
        in_list = g_page.MinusInList();
        row_now = g_page.MinusRow(), line_now = g_page.MinusLine();
    }
    if (view == View::kMenu) g_menu_list = in_list;   // (co-op's menu's selected row in view while the list has the pad)
    const SessionView v = ViewNow(view);
    const bool mods = tab == static_cast<int>(MinusPage::kMods);
    std::vector<std::string> rows = mods                 ? std::vector<std::string>(kRows)
                                    : view == View::kMain ? RowTexts(static_cast<MinusPage>(tab), v)
                                                          : RowTexts(view, v);
    rows.resize(kRows);
    // (the list: its lines, which can be picked, whether its moves are co-op's menu's own, the line picked)
    std::vector<ListLine> lines;
    std::uint32_t pickable = 0;
    bool raw = false, raw_back = false;
    int picked = -1;
    const int per_page = g_minus_lists[kLinePanes - 1].pane != 0 ? kMenuMost : kCells;
    const auto menu_list = [&](const CoopPauseMenu::View& mv, int menu_tab, int* top, const std::string& head) {
        MenuList ml = MenuLines(mv, menu_tab, *top, in_list, per_page);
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
    if (mods) {
        CoopPauseMenu::View mv;
        if (CoopModsTab::View(&mv, &raw_back)) {
            menu_list(mv, -1, &g_minus_mods_top, "Mods"), menu_help = mv.help;
            for (const CoopPauseMenu::Row& r : mv.rows) {
                mods_pickable.push_back(r.kind != CoopPauseMenu::RowKind::kHeading && r.kind != CoopPauseMenu::RowKind::kNote);
            }
            mods_selected = mv.selected, mods_read = true;
        }
    } else if (!v.typing_lines.empty()) {
        lines = v.typing_lines;   // (the keys: the Page's typing has the pad, the key picked bright)
        picked = v.typing_key + 1;
    } else if (view == View::kLan) {
        lines = ListLines(v);
        for (std::size_t k = 0; k < lines.size() && k < 32; ++k) {
            const bool game = k >= 1 && CellIndex(v.s, static_cast<int>(k) - 1) >= 0;
            if (game || (!lines[k].name.empty() && lines[k].act != RowAction::kNone)) pickable |= 1u << k;
        }
    } else if (view == View::kMenu) {
        int top = v.menu_top;
        menu_list(v.menu, v.menu_tab, &top, "");
        menu_help = v.menu.help;
        int was = v.menu_top;
        g_menu_top.compare_exchange_strong(was, top);
    } else {
        lines = DetailLines(view, v);
        for (std::size_t k = 0; k < lines.size() && k < 32; ++k) {
            if (!lines[k].name.empty() && lines[k].act != RowAction::kNone) pickable |= 1u << k;
        }
    }
    {   // (the bridge's `menu` state: what this page draws now; DetailLines' own page rule, coop_pause_tab.cpp)
        CoopMenuState::Minus drawn;
        drawn.open = true;
        drawn.tab = tab == static_cast<int>(MinusPage::kMultiplayer) ? "multiplayer" : mods ? "mods" : "lobby";
        drawn.view = ViewWord(view);
        drawn.keys = !mods && !v.typing_lines.empty();   // (row 297: the typing keys drawn on the list)
        if (drawn.keys) {   // (its first line's value: what is typed, as drawn; counted, never given)
            const std::string& typed = v.typing_lines[0].value;
            drawn.typed_chars = static_cast<int>(std::count_if(typed.begin(), typed.end(), [](char c) {
                return (static_cast<unsigned char>(c) & 0xC0) != 0x80;   // (UTF-8: one per character)
            }));
        }
        drawn.row = row_now, drawn.list = in_list;
        if (!mods && v.typing_lines.empty()) {   // (the details list drawn: DetailLines' own page rule)
            const DetailPaging paging = DetailPages(view, v);
            drawn.details_pages = paging.pages, drawn.details_page = paging.page;
            if (paging.pages > 1 && paging.page == 1) {
                for (std::size_t k = 1; k < lines.size(); ++k) {   // (line 0: the "Key items  Page 2/2" heading)
                    if (!lines[k].name.empty()) drawn.key_items.push_back({lines[k].name, lines[k].value});
                }
            }
        }
        std::lock_guard lock(g_minus_drawn_mutex);
        g_minus_drawn = std::move(drawn);
    }
    lines.resize(kLinePanes);
    // (row 365: no heading above the list: line 0 is the list's foot; row 370: shown only as a row, a name and its
    // value box (the browser's Refresh, co-op's state, a field's words), and picked only for that Refresh (last in the
    // pad's order: Page's FootOrder). The ZL / ZR keys follow the list's pages, not what the foot keeps)
    const bool keys_paged = lines[0].paged && !lines[0].name.empty();
    lines[0] = CoopPauseTab::BottomHeading(lines[0], !mods && !v.typing_lines.empty());
    if (lines[0].act != RowAction::kBrowseRefresh) pickable &= ~1u;
    // (the help of what is selected: a row's, the list's line's, co-op's menu's or the Mods tab's; CoopPauseTab::MinusHelp)
    HelpAt at;
    at.view = view, at.tab = static_cast<MinusPage>(tab), at.list = in_list, at.typing = !v.typing_lines.empty();
    at.row = rows[static_cast<std::size_t>(std::clamp(row_now, 0, kRows - 1))].empty() ? -1 : row_now;
    at.menu = menu_help;
    at.copied = NoteSaysCopied(v.note);   // (row 339b, 2b: the copy's confirm in the caption)
    if (const int pick = raw ? picked : line_now; in_list && pick >= 0 && pick < kLinePanes) {
        at.line = lines[static_cast<std::size_t>(pick)].act;
        at.game = view == View::kLan && pick >= 1 && CellIndex(v.s, pick - 1) >= 0;
    }
    const std::string help_en = MinusHelp(at, v.s);
    // (a help past the caption's 4 lines: a page at a time, never cut with "...", HelpPager)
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
    bool note_box = false, title_pane = false;
    {
        std::lock_guard lock(g_mutex);
        note_box = g_minus_note != 0, title_pane = g_minus_title != 0;
    }
    std::string title;   // (row 339b: the page's title, its words translated one by one; "" none)
    if (const CoopPauseTab::PageTitleWords t = CoopPauseTab::PageTitle(tab, view); title_pane && t.tab != nullptr) {
        title = CoopI18n::Tr(t.tab);
        if (t.view != nullptr) title += " - " + CoopI18n::Tr(t.view);
    }
    if (const std::string who = CoopPauseTab::LetInTitle(view, v); title_pane && !who.empty())
        title = CoopI18n::Tr(who);   // (row 339b, 2b: who asks, in the heading's big letters)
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
        for (int i = 0; i < kLinePanes; ++i) {
            ListLine& line = lines[static_cast<std::size_t>(i)];
            if (line.name.empty() || g_minus_lists[static_cast<std::size_t>(i)].pane == 0) {
                line.name.clear();
                pickable &= ~(1u << i);
                continue;
            }
            char path[64];
            std::snprintf(path, sizeof path, "Pa_CoopMinus_00/Pa_List_%02d/T_Option_00", i);
            const bool named = fit_put(kRows + 2 * i, path, line.name, line.name_tail, line.name_brief);
            std::snprintf(path, sizeof path, "Pa_CoopMinus_00/Pa_List_%02d/T_Text_00", i);
            const bool valued = fit_put(kRows + 2 * i + 1, path, line.value.empty() ? std::string(" ") : line.value);
            if (!named || !valued) line.name.clear(), pickable &= ~(1u << i);   // (a line without its words: not shown)
        }
        if (!title.empty() && !fit_put(kMinusTitleSlot, kMinusTitlePath, title)) title.clear();   // (not set: hidden)
        g_minus_live[kMinusHelpSlot].room = kHelpPlaceholder;
        if (!help.empty() && !put(kMinusHelpSlot, kMinusHelpPath, help)) help.clear();   // (no caption: none shown)
    }
    std::lock_guard lock(g_mutex);
    if (g_minus_page_tab != tab || g_page.MinusTab() != tab) return;   // (another tab meanwhile: its own turn)
    g_minus_texts = texts, g_minus_rows_ms = NowMs();
    g_minus_help_text = help;
    g_minus_note_text = note;
    g_minus_title_text = title;
    g_minus_keys_want = keys_paged;
    g_minus_hearts_want = mods ? std::array<bool, CoopPauseTab::kHeartRows>{} : CoopPauseTab::PlayerHearts(view, v);
    g_minus_card_want = CoopPauseTab::ListCardShown(lines, !mods && view == View::kPlayers, !note.empty());
    g_page.SetMinusInView(!mods && view != View::kMain);
    g_page.SetMinusLines(pickable, raw);
    g_page.SetMinusRawBack(raw_back);
    if (mods_read) g_mods_reading.Fill(mods_sent, std::move(mods_pickable), mods_selected);
    g_page.SetMinusPageable(!mods && ((view == View::kLan && CellPages(BrowseListed(v.s)) > 1) ||
                                      ((view == View::kPlayers || view == View::kChat) && keys_paged) ||   // (row 282)
                                       ((view == View::kMain || view == View::kSession) && v.tally_ok)));
    for (int i = 0; i < kLinePanes; ++i) g_minus_lines[static_cast<std::size_t>(i)] = lines[static_cast<std::size_t>(i)];
    // (the cursor's part of what was read: the frames and the alphas from it at each update, ApplyMinusPage)
    g_minus_pickable = pickable, g_minus_words_picked = picked, g_minus_raw = raw;
    // (co-op's menu's view: its rows are the menu's pages, the cursor's row the page on the list, as on the + page)
    if (view == View::kMenu && !g_page.MinusInList()) {
        const int row = g_page.MinusRow();
        if (row >= 0 && row < kMenuTabs && row != g_menu_tab.load()) g_menu_tab = row, g_menu_top = 0, g_live_poke = true;
    }
}

// A row picked on our page (after the lock): its action, the tab's own row's (ActionFor(MinusPage)) or its view's
// (Act); a view it opens shows on the same page.
void Act(int row, int line, bool clicked, RowAction forced);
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
void MinusDecide(int tab, int row) {
    if (tab < 0 || tab >= kMinusTabs) return;
    if (ViewShown() == View::kMenu) {
        if (row == 0 && CoopPause::SnailHome()) {   // (Customize Link, with Character Select in the game: its screen is the home)
            if (CharactersHeld()) {   // (row 288: its layouts are not in the game: no hop, the chat says why)
                SayCharactersHeld("Customize Link");
                return;
            }
            std::lock_guard lock(g_mutex);
            g_hop = {};
            g_hop_on = true;
            LOG_INFO(Core, "coop: pause tab: Customize Link: on to the Characters tab (Character Select's Customize screen)");
            return;
        }   // (Co-op settings: the row's page on the list, and the list has the pad)
        if (row >= 0 && row < kMenuTabs && g_menu_tab.exchange(row) != row) g_menu_top = 0;
        std::lock_guard lock(g_mutex);
        g_page.MinusEnterList();
        g_live_poke = true;
        return;
    }
    if (ViewShown() != View::kMain) {   // (a view's row: as the view's own)
        Act(row, -1, false, RowAction::kNone);
        return;
    }
    const SessionView v = ViewNow(View::kMain);
    const RowAction a = ActionFor(static_cast<MinusPage>(tab), row, v.s);
    LOG_INFO(Core, "coop: pause tab: the - menu's {} row {} chosen: {}", kMinusTabNames[tab], row, ActionWords(a));
    if (a == RowAction::kNone) return;
    Act(row, -1, false, a);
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
    g_coop_screen = 0, g_coop_layout = 0;
    g_minus_page = 0, g_minus_part = 0, g_minus_buttons = {}, g_minus_row_frames = {}, g_minus_line_frames = {};
    g_minus_hide.clear();
    for (MinusList& l : g_minus_lists) l = MinusList{};
    g_minus_keys = MinusKeys{};
    g_minus_help = 0, g_minus_vis = -1, g_minus_page_tab = -1, g_minus_cursor_set = false;
    g_minus_note = 0, g_minus_note_text.clear(), g_minus_note_vis = {};
    g_minus_title = 0, g_minus_title_text.clear(), g_minus_title_vis = {};
    g_minus_column = 0, g_minus_column_vis = {};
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
            // (not every pane there: said once by LookMinusPage; ApplyMinusPage shows nothing then, until it opens again)
            g_coop_screen = screen, g_coop_layout = layout, g_coop_open_ms = now;
            LOG_INFO(Core, "coop: pause tab: CoopMenu_00 opened (screen {:#x}, layout {:#x}): our page in it", screen, layout);
        }
        words = ApplyMinusPage(ctx, gen);
    }
    if (words >= 0) MinusWords(ctx, layout, gen, words);
}

// The row of ours under the game's cursor frame (0..4): the pages screen's focused button, by the focus manager's walk
// (CoopModScreens::FocusedButton, as the mods' screens) and its name, System's Pa_Button_00..04 (RowOfButton); -1 none.
// The game focuses no button for a frame or two while the cursor steps: the row it had last in this opening of the
// pages is kept then. (Read in a run, 2026-11-19: the walk names Pa_Button_00, 01, 02 as the cursor steps down. The
// System page object's button array this read before, +0x320 then +0x38, gave no focus state there, so every A was
// row 0's.)
int FocusedRow() {
    static std::uint64_t last_gen = 0;
    static int last_row = -1;
    const std::uint64_t pages = g_pages_screen;
    if (pages == 0) return -1;
    const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
    const int row = RowOfButton(CoopModScreens::ButtonName(read, CoopModScreens::FocusedButton(read, pages)));
    if (last_gen != g_pages_gen) last_gen = g_pages_gen, last_row = -1;   // (a new opening: nothing kept)
    if (row >= 0) last_row = row;
    return last_row;
}

// The game's cursor's button as a row of the pages screen (Pa_Button_NN: NN, System's 05 and 06 too), -1 none or
// another, and whether that button is hidden now (no hit box), for RowSkip. g_mutex.
int FocusedButtonRow(bool* hidden) {
    *hidden = false;
    const std::uint64_t pages = g_pages_screen;
    if (pages == 0) return -1;
    const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
    const std::uint64_t b = CoopModScreens::FocusedButton(read, pages);
    if (b == 0) return -1;
    const std::string name = CoopModScreens::ButtonName(read, b);
    if (name.size() != 12 || name.compare(0, 10, "Pa_Button_") != 0 || name[10] < '0' || name[10] > '9' ||
        name[11] < '0' || name[11] > '9') {
        return -1;
    }
    *hidden = !CoopModScreens::HitBox(read, b);
    return (name[10] - '0') * 10 + (name[11] - '0');
}

// (trace) The pages screen's buttons in a focus state: name, state, shown or not; logged when that changes while
// `why` (the Settings page) shows, so a run says which button the rows' cursor is read from. g_mutex.
void TraceFocus(const char* why) {
    static std::string last;
    const std::uint64_t pages = g_pages_screen;
    if (pages == 0) return;
    const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
    std::string now;
    for (const std::uint64_t b : CoopModScreens::Buttons(read, pages)) {
        const std::uint8_t state = CoopModScreens::FocusState(read, b);
        if (state == 0) continue;
        char at[24];
        std::snprintf(at, sizeof at, "@%llx", static_cast<unsigned long long>(b & 0xfffff));
        now += CoopModScreens::ButtonName(read, b) + at + "=" + std::to_string(state) +
               (CoopModScreens::HitBox(read, b) ? "(shown) " : "(hidden) ");
    }
    if (now == last) return;
    last = now;
    LOG_INFO(Core, "coop: pause tab: {}: buttons in a focus state: {}; the rows' cursor read as row {}", why,
             now.empty() ? std::string("none") : now, FocusedRow());
}

// --- The mouse over our rows (MouseRows): the cursor and the rows' boxes, read at each pad read. g_mutex. ---
MouseRows g_mouse_rows;
std::uint64_t g_b_list_last = 0;    // (the pad's last read, for B on the list: OnPad)
bool g_b_swallow = false;           // (that B, held: not the page's)
std::uint64_t g_list_left_ms = 0;    // (the mouse's Left off the list: the last one)
std::uint64_t g_page_since_ms = 0;
int g_mouse_steps_logged = 0;        // (trace: the mouse's steps logged so far)
MouseHold g_mouse_hold;   // (Longshot's mouse has the game's cursor: none of our steps move it then, report 296)
std::atomic<int> g_slow_logged{0};   // (trace: slow updates of ours logged so far; row 462: the strip's and the pages' threads)
RowSkip g_row_skip;          // (the game's cursor kept off hidden buttons on the Multiplayer page)
int g_skip_logged = 0;       // (its steps logged the first times)
std::uint64_t g_row_buttons_gen = 0;
// Every button of the pages screen named Pa_Button_00..05 (System's, the Multiplayer page's, Longshot Settings'), by
// row; found once an opening.
std::array<std::vector<std::uint64_t>, kButtonRows> g_row_buttons{};

// The shown page's rows' boxes where the game puts them now. Each row is the button (of those of its name) whose box
// holds that page's own row pane's place: the first of the name was System's at times, whose lower buttons sit lower
// now (a tester's run, 2026-11-19: the mouse's steps went to the wrong row and the cursor went up and down without
// end). A row of the page not shown (one with nothing on it, ApplyBlankRows) has no box. g_mutex.
RowBoxes ReadRowBoxes(std::uint64_t now_ms) {
    (void)now_ms;
    RowBoxes boxes{};
    const std::uint64_t pages = g_pages_screen;
    if (pages == 0) return boxes;
    const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
    if (g_row_buttons_gen != g_pages_gen) {
        g_row_buttons_gen = g_pages_gen, g_row_buttons = {};
        for (const std::uint64_t b : CoopModScreens::Buttons(read, pages)) {
            const int row = RowOfButton(CoopModScreens::ButtonName(read, b));
            if (row >= 0) g_row_buttons[static_cast<std::size_t>(row)].push_back(b);
        }
    }
    const bool settings = g_page.Which() == 1;
    for (int i = 0; i < kButtonRows; ++i) {
        const std::size_t k = static_cast<std::size_t>(i);
        const std::uint64_t pane = i < kRows ? (settings ? g_set_buttons[k] : g_coop_buttons[k])
                                             : (settings ? g_settings_button_set : 0);
        if (pane == 0 || (Read<std::uint32_t>(pane + 0xa8) & 1u) == 0) continue;   // (not on the page, or hidden)
        float m[12] = {};
        if (!CoopRuntime::Read(pane + 0x28, m, sizeof m)) continue;   // (its global matrix: the place at [9], [10])
        const float cx = m[9], cy = m[10];
        float best = 1e30f;
        for (const std::uint64_t b : g_row_buttons[k]) {
            const auto box = CoopModScreens::HitBox(read, b);
            if (!box) continue;
            const float dx = (box->x0 + box->x1) / 2 - cx, dy = (box->y0 + box->y1) / 2 - cy;
            if (const float d = dx * dx + dy * dy; d < best) {
                best = d;
                boxes[k] = RowBox{true, box->x0, box->y0, box->x1, box->y1};
            }
        }
    }
    return boxes;
}

// The browser's game rows where the game puts them now: each pane's global matrix (+0x28: the scales at [0] and [4],
// the place at [9] and [10], as the map page reads its panes) and an Options row's bar (1880 wide).
std::array<RowBox, kCells> ReadCellBoxes() {
    std::array<RowBox, kCells> boxes{};
    for (int i = 0; i < kCells; ++i) {
        const std::uint64_t pane = g_cell_pane_at[static_cast<std::size_t>(i)].load();
        float m[12] = {};
        if (pane == 0 || !CoopRuntime::Read(pane + 0x28, m, sizeof m) || !(m[0] > 1e-3f) || !(m[4] > 1e-3f)) continue;
        if ((Read<std::uint32_t>(pane + 0xa8) & 1u) == 0) continue;   // (hidden: bit 0 of its flags, kSetVisible's)
        const float hw = 940.0f * m[0], hh = 70.0f * m[4];   // (an Options row: 1880 wide, its bar about 140 tall)
        boxes[static_cast<std::size_t>(i)] = RowBox{true, m[9] - hw, m[10] - hh, m[9] + hw, m[10] + hh};
    }
    return boxes;
}

// The list's first line's box (the heading), or none shown.
RowBox HeadBox() {
    const std::uint64_t pane = g_head_pane_at.load();
    float m[12] = {};
    if (pane == 0 || !CoopRuntime::Read(pane + 0x28, m, sizeof m) || !(m[0] > 1e-3f) || !(m[4] > 1e-3f)) return {};
    if ((Read<std::uint32_t>(pane + 0xa8) & 1u) == 0) return {};
    const float hw = 940.0f * m[0], hh = 70.0f * m[4];
    return RowBox{true, m[9] - hw, m[10] - hh, m[9] + hw, m[10] + hh};
}

// The list's eighth line's box (Settings and look's seventh row), or none shown.
RowBox LastLineBox() {
    const std::uint64_t pane = g_cell_pane_at[kCells].load();
    float m[12] = {};
    if (pane == 0 || !CoopRuntime::Read(pane + 0x28, m, sizeof m) || !(m[0] > 1e-3f) || !(m[4] > 1e-3f)) return {};
    if ((Read<std::uint32_t>(pane + 0xa8) & 1u) == 0) return {};
    const float hw = 940.0f * m[0], hh = 70.0f * m[4];
    return RowBox{true, m[9] - hw, m[10] - hh, m[9] + hw, m[10] + hh};
}

// The list's line under x, y (its first, the header, then the cells' lines, the eighth too), or -1.
int LineAt(float x, float y) {
    const std::array<RowBox, kCells> cells = ReadCellBoxes();
    if (const int c = CellAt(cells, x, y); c >= 0) return c + 1;
    if (const RowBox b = LastLineBox(); b.shown && x >= b.x0 && x <= b.x1 && y >= b.y0 && y <= b.y1) return kCells + 1;
    const std::uint64_t pane = g_head_pane_at.load();
    float m[12] = {};
    if (pane == 0 || !CoopRuntime::Read(pane + 0x28, m, sizeof m) || !(m[0] > 1e-3f) || !(m[4] > 1e-3f)) return -1;
    if ((Read<std::uint32_t>(pane + 0xa8) & 1u) == 0) return -1;
    const float hw = 940.0f * m[0], hh = 70.0f * m[4];
    return std::abs(x - m[9]) <= hw && std::abs(y - m[10]) <= hh ? 0 : -1;
}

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
// call for both systems and any window.
constexpr bool CanOpenLongshotMenu() { return true; }
bool OpenLongshotMenu() {
    CoopPause::WantLongshotMenu();
    return true;
}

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

// A click's own A after a view or the page came: the same click, not the row's that took its place under the mouse
// (a tester's click on Join a game opened the Join view and then the keyboard of its Room or IP row, there).
std::atomic<std::uint64_t> g_view_ms{0}, g_click_down_ms{0};
bool g_click_held = false;
constexpr std::uint64_t kClickThroughMs = 450;

void SetView(View v) {
    if (const int was = g_view.exchange(static_cast<int>(v)); was != static_cast<int>(v)) {
        g_live_poke = true;       // (its rows and list at the next update: the list's place too)
        // (the Players view opens its chat on the newest page; back from a player's view it stays where it was)
        // (and the Chat view on the newest page, where a quick message just said shows; back from it, the newest too)
        if ((v == View::kPlayers && was != static_cast<int>(View::kPlayer) && was != static_cast<int>(View::kPlayerHost)) ||
            v == View::kChat) {
            g_chat_page = CoopChatHistory::kNewest;
        }
        g_view_ms = NowMs();
        g_confirm_until = 0;      // (a new view: no A waited)
        g_show_password = false;  // (and the password hidden again)
        g_cell = -1;              // (the browser's cells give the pad back)
    }
    if (v != View::kSession) {
        std::lock_guard lock(g_says_mutex);
        g_says.clear();
    }
}

// A new word from the page's last action (CoopPause::PageSays): the Session view shows it. Outside g_mutex (co-op's
// own lock is taken).
void FollowSays() {
    std::uint64_t gen = 0;
    std::string says = CoopPause::PageSays(&gen);
    {
        std::lock_guard lock(g_says_mutex);
        if (gen == g_says_seen) return;
        g_says_seen = gen;
    }
    SetView(View::kSession);
    std::lock_guard lock(g_says_mutex);
    g_says = std::move(says);
    g_live_poke = true;
}

// A row that wants a second A: true on that second A (within kConfirmMs, the cursor still on the row), else it waits.
bool SecondA(View view, int row) {
    if (Confirming(view, row)) {
        g_confirm_until = 0;
        return true;
    }
    g_confirm_view = static_cast<int>(view), g_confirm_row = row;
    // (a click's: the game's cursor may not be on that row yet, the mouse steps it there; the wait stays until the
    // second click or its time. Kept while the cursor was elsewhere, a tester's Stop hosting never took its second A)
    g_confirm_by_mouse = g_act_clicked;
    g_confirm_until = NowMs() + kConfirmMs;   // (the row says "A again" until then)
    return false;
}

// A cell of the game browser chosen (A on it, or a click): that game's own view. A game on this network: its view
// (its password, then Join this game). A room on the relay: the Join view with its name typed in (its password next).
// After the lock, as Act.
void ActCell(int cell) {
    const SessionView v = ViewNow(View::kLan);
    const int i = CellIndex(v.s, cell);
    if (i < 0) return;
    if (v.s.online) {
        const std::vector<CoopRoomList::Room> rooms = SearchedRooms(v.search);   // (as the cells list them)
        if (i >= static_cast<int>(rooms.size())) return;
        const CoopRoomList::Room& r = rooms[static_cast<std::size_t>(i)];
        if (!CoopRoomList::Joinable(r, coop::protocol::kProtocolVersion)) {
            LOG_INFO(Core, "coop: pause tab: cell {} chosen: that room cannot be joined from here (full, or another "
                           "version)", cell);
            return;
        }
        if (r.is_public) {
            // A public game: joined at once, no password to type (its password is the room's, as its host made it).
            LOG_INFO(Core, "coop: pause tab: cell {} chosen: a public game on the list, joining it", cell);
            CoopPause::JoinRoomNow(r.room, coop::protocol::public_join_password(r.room));
            return;
        }
        // A private game (or an older kit's listing, which may lock out wrong passwords): never tried with the
        // public password; the Join view with the room typed, for the host's password.
        LOG_INFO(Core, "coop: pause tab: cell {} chosen: a private game on the list (needs the host's password), to "
                       "the Join view", cell);
        {
            std::lock_guard lock(g_mutex);
            g_page.Field(0).Clear();
            for (const char c : r.room) g_page.Field(0).Type(static_cast<unsigned char>(c));
            g_page.Field(1).Clear();
            g_live_poke = true;
        }
        SetView(View::kJoin);
        return;
    }
    const auto games = SearchedGames(v.search);   // (as the cells list them)
    if (i >= static_cast<int>(games.size())) return;
    const CoopLan::Heard& h = games[static_cast<std::size_t>(i)];
    if (!CoopLan::Joinable(h, coop::protocol::kProtocolVersion)) {
        LOG_INFO(Core, "coop: pause tab: cell {} chosen: that game cannot be joined from here (full, or another "
                       "version)", cell);
        return;
    }
    LOG_INFO(Core, "coop: pause tab: cell {} chosen: a game on this network, to its view", cell);
    {
        std::lock_guard lock(g_mutex);
        g_lan_pick = LanPick{h.address, CoopLan::RowText(h, coop::protocol::kProtocolVersion), h.game.port};
    }
    SetView(View::kLanGame);   // (its view: Join this game, a password typed first if its host asks one)
}

// Settings and look: co-op's menu shows the view's page (CoopPause::OpenNative, no overlay) while the view shows, and
// shuts with it; then Link wears the look chosen (as the overlay's menu does when it closes). On the pad's thread, no
// lock of ours held (co-op's menu takes its own).
void FollowMenu(bool shown) {
    const int want = shown && ViewShown() == View::kMenu ? g_menu_tab.load() : -1;
    const int open = g_menu_open.load();
    if (want == open) return;
    g_menu_open = want;
    if (want < 0) {
        CoopPause::CloseNative();
        CoopLook::ApplyOnUnpause();
        g_menu_list = false;
        {
            std::lock_guard lock(g_mutex);
            g_menu_typing_lines.clear();
        }
        LOG_INFO(Core, "coop: pause tab: settings and look: closed (Link wears the look chosen)");
    } else {
        if (open < 0) CoopPause::OpenNative(MenuTabPage(want));   // (the files' settings read once, as the view opens)
        else CoopPause::NativeGo(MenuTabPage(want));              // (another of its pages: no files or devices read)
        g_menu_top = 0;
        if (g_menu_host_rules.exchange(false)) CoopPause::NativeSelectHostRules();   // (the list keeps it shown)
        LOG_INFO(Core, "coop: pause tab: settings and look: {} on the list", kMenuTabNames[static_cast<std::size_t>(want)]);
    }
    g_live_poke = true;
}

// Where F1's run ends (kShowPlayers): its main view, or (page >= 0, the bridge's `menu open PAGE`: OpenMultiplayerOn)
// that page's view, set as the Multiplayer tab's own row for it sets it (RunRow: kViewJoin, kViewHost, kViewLan,
// kViewMenu and kViewLocal), Settings and look on the page's row of kMenuTabNames (MenuTabPage).
void ShowRunPage(int page) {
    using P = CoopPauseMenu::Page;
    const char* said = "main";
    switch (page < 0 ? P::kMain : static_cast<P>(page)) {
    case P::kJoin: SetView(View::kJoin), said = "Join"; break;
    case P::kHost: SetView(View::kHost), said = "Host"; break;
    case P::kFind:
        g_lan_page = 0, g_cell_page = 0, g_cell = -1;
        SetView(View::kLan);
        CoopLanNet::Look(true, NowMs());
        said = "game browser";
        break;
    case P::kCustomize:
    case P::kSettings:
    case P::kCommands:
    case P::kLocal:
        for (int tab = 0; tab < kMenuTabs; ++tab) {
            if (MenuTabPage(tab) != static_cast<P>(page)) continue;
            g_menu_tab = tab, g_menu_list = false, g_menu_top = 0, g_menu_focus_reset = true;
            said = kMenuTabNames[static_cast<std::size_t>(tab)];
        }
        SetView(View::kMenu);
        break;
    default: SetView(View::kMain); break;
    }
    LOG_INFO(Core, "coop: pause tab: F1: the Multiplayer tab's {} view, after {} Minus press(es) and {} tap(s)", said,
             g_players_run.presses(), g_players_run.taps());
}

// A row's action, or (line >= 0) a line of the details list's (DetailLines' act: their Auto-rejoin) (after the lock:
// co-op's menu, the Lobby and the chat take their own).
// The Players view's chat list: how many pages its rows take (coop_chat_history.h).
static int ChatPages(const SessionView& v) {
    return CoopChatHistory::Pages(static_cast<int>(CoopChatHistory::Rows(v.chat, kListLineChars).size()));
}

void Act(int row, int line = -1, bool clicked = false, RowAction forced = RowAction::kNone) {
    g_act_clicked = clicked;
    const View view = ViewShown();
    const SessionView v = ViewNow(view);
    RowAction a = forced;
    if (forced != RowAction::kNone) {
        // (a row of the - menu's page: MinusDecide named its action)
    } else if (line >= 0) {
        const std::vector<ListLine> lines = view == View::kLan ? ListLines(v) : DetailLines(view, v);
        if (line < static_cast<int>(lines.size())) a = lines[static_cast<std::size_t>(line)].act;
        LOG_INFO(Core, "coop: pause tab: details line {} chosen (view {}): {}", line, static_cast<int>(view), ActionWords(a));
    } else {
        a = ActionFor(view, row, v.s);
        LOG_INFO(Core, "coop: pause tab: row {} chosen (view {}): {}", row, static_cast<int>(view), ActionWords(a));
    }
    const std::uint8_t player = static_cast<std::uint8_t>(g_player.load());
    const auto host_action = [player](coop::protocol::LobbyActionKind kind) {
        CoopLobby::Ask(coop::protocol::LobbyAction{kind, player});   // (the server's answer shows in the Lobby, the chat)
    };
    using Lobby = coop::protocol::LobbyActionKind;
    switch (a) {
    case RowAction::kViewPlayers:
        g_players_page = 0;
        SetView(View::kPlayers);
        break;
    case RowAction::kViewPlayer: {
        const CoopLobby::Seen seen = CoopLobby::Now();
        const int i = PlayerIndex(static_cast<int>(seen.players.size()), v.s.page, row, PlayerSlots(v.s));
        if (seen.connected && i >= 0 && i < static_cast<int>(seen.players.size())) {
            g_player = seen.players[static_cast<std::size_t>(i)].number;
            SetView(View::kPlayer);
        }
        break;
    }
    case RowAction::kMorePlayers: g_players_page = (v.s.page + 1) % PlayerPages(v.s.listed, PlayerSlots(v.s)); break;
    case RowAction::kViewChat: SetView(View::kChat); break;   // (row 340)
    case RowAction::kQuickChat:
        if (const char* said = QuickChat(row)) {   // (said in the player's language, as typed with T: one path)
            const bool sent = CoopHook::SendChat(CoopI18n::Tr(said));
            LOG_INFO(Core, "coop: multiplayer tab: quick chat {}{}", said, sent ? "" : " (not sent)");
            g_chat_page = CoopChatHistory::kNewest;   // (the list shows it)
            g_live_poke = true;
        }
        break;
    case RowAction::kChatPage:   // (the chat list's heading: older lines, round)
        g_chat_page = CoopChatHistory::Step(v.s.chat_page, ChatPages(v), -1);
        g_live_poke = true;
        break;
    case RowAction::kHostControls: SetView(View::kPlayerHost); break;
    case RowAction::kViewLetIn: SetView(View::kLetIn); break;
    case RowAction::kViewJoin: SetView(View::kJoin); break;
    case RowAction::kViewSession: SetView(View::kSession); break;
    case RowAction::kViewHost: SetView(View::kHost); break;
    case RowAction::kBack: SetView(BackOf(view)); break;
    case RowAction::kTeleport: CoopHook::SendChat("/teleport " + v.player_name); break;   // (as the Lobby tab's)
    case RowAction::kOwnVoice: CoopLobby::SetOwnMute(player, CoopLobby::kVoice, (v.own_mutes & kMuteVoice) == 0); break;
    case RowAction::kOwnChat: CoopLobby::SetOwnMute(player, CoopLobby::kChat, (v.own_mutes & kMuteChat) == 0); break;
    case RowAction::kHostVoice: host_action((v.host_mutes & kMuteVoice) != 0 ? Lobby::unmute_voice : Lobby::mute_voice); break;
    case RowAction::kHostChat: host_action((v.host_mutes & kMuteChat) != 0 ? Lobby::unmute_chat : Lobby::mute_chat); break;
    case RowAction::kKick:
        if (SecondA(view, row)) {
            LOG_INFO(Core, "coop: pause tab: the second A: player {} kicked", player);
            host_action(Lobby::kick);
        }
        break;
    case RowAction::kBan:
        if (SecondA(view, row)) {
            LOG_INFO(Core, "coop: pause tab: the second A: player {} banned for this session", player);
            host_action(Lobby::ban);
        }
        break;
    case RowAction::kResync: CoopSave::RequestResync(); break;   // (the chat says how it goes)
    case RowAction::kDeny: CoopHook::SendChat("/deny"); break;   // (its answer shows in the chat)
    case RowAction::kJoinPaste:
        SetView(View::kMain);   // (a join asked: the five rows follow it; a refusal shows the Session view, FollowSays)
        CoopPause::JoinPasteNow();
        break;
    case RowAction::kViewLan:
        g_lan_page = 0, g_cell_page = 0, g_cell = -1;
        SetView(View::kLan);
        CoopLanNet::Look(true, NowMs());   // (the listener opens at once: the first games come within two seconds)
        break;
    case RowAction::kMoreLan: g_lan_page = g_lan_page.load() + 1; break;
    case RowAction::kBrowseLan:
    case RowAction::kBrowseOnline: {
        // (the list already shown: A goes into its cells, as Right does; the other: the cells show it)
        const bool online = a == RowAction::kBrowseOnline;
        if (online == v.s.online) {
            if (g_cell_games.load() > 0) g_cell = 0, g_live_poke = true;
            break;
        }
        g_online = online, g_cell_page = 0, g_cell = -1;
        if (!online) CoopLanNet::Look(true, NowMs());
        break;
    }
    case RowAction::kBrowseRefresh:
        g_cell = -1;
        if (v.s.online) {
            CoopRoomList::AskNow();
        } else {
            CoopLanNet::Forget();
        }
        break;
    case RowAction::kBrowsePage:
        g_cell_page = CoopListPages::Step(v.s.cell_page, CellPages(BrowseListed(v.s)), 1), g_cell = -1;
        break;
    case RowAction::kBrowseList:
        g_online = !v.s.online, g_cell_page = 0, g_cell = -1;
        if (v.s.online) CoopLanNet::Look(true, NowMs());   // (this network's games: heard from now)
        g_live_poke = true;
        break;
    case RowAction::kBrowseFilter:
        g_browse_filter = (v.s.browse_filter + 1) % CoopBrowse::kFilters, g_cell_page = 0, g_cell = -1, g_live_poke = true;
        break;
    case RowAction::kBrowseSort:
        g_browse_sort = (v.s.browse_sort + 1) % CoopBrowse::kSorts, g_cell_page = 0, g_cell = -1, g_live_poke = true;
        break;
    case RowAction::kTypeRoomName: {   // (this game's room name on the keyboard; OnPad saves it)
        const std::string name = CoopPause::RoomName();   // (co-op's own lock: before ours)
        std::lock_guard lock(g_mutex);
        if (g_page.Typing() == 6) break;
        g_page.Field(6).Set(name);
        g_page.StartTyping(6);
        g_live_poke = true;
        break;
    }
    case RowAction::kListRoom: CoopPause::SetListRoom(!v.s.list_room); break;
    case RowAction::kJoinLan: {
        const auto games = CoopLanNet::Games(NowMs());
        const int i = PlayerIndex(static_cast<int>(games.size()), v.s.lan_page, row);
        if (i >= 0 && i < static_cast<int>(games.size())) {
            const CoopLan::Heard& h = games[static_cast<std::size_t>(i)];
            {
                std::lock_guard lock(g_mutex);
                g_lan_pick = LanPick{h.address, CoopLan::RowText(h, coop::protocol::kProtocolVersion), h.game.port};
            }
            SetView(View::kLanGame);   // (its view: Join this game, a password typed first if its host asks one)
        }
        break;
    }
    case RowAction::kJoinLanGame: {
        LanPick pick;
        std::string password;
        {
            std::lock_guard lock(g_mutex);
            pick = g_lan_pick, password = g_page.Field(1).text();
            g_page.Field(1).Clear();   // (not kept once used, as after a room's join)
            g_live_poke = true;
        }
        if (!pick.address.empty()) {
            SetView(View::kMain);
            CoopPause::JoinLanNow(pick.address, pick.port, password);
        }
        break;
    }
    case RowAction::kAutoRejoin: CoopPause::SetAutoRejoin(!CoopPause::AutoRejoin()); break;
    case RowAction::kShowPassword: g_show_password = !g_show_password.load(); break;
    case RowAction::kViewPassword: SetView(View::kPassword); break;
    case RowAction::kChangePort: {   // (the port on the keyboard, the one now to start from; OnPad hands it over)
        std::lock_guard lock(g_mutex);
        g_page.Field(3).Set(v.port > 0 ? std::to_string(v.port) : std::string());
        g_page.StartTyping(3);
        g_live_poke = true;
        break;
    }
    case RowAction::kTypeSearch: {   // (the online list's search on the keyboard; the list follows it as typed)
        std::lock_guard lock(g_mutex);
        if (g_page.Typing() == 5) break;   // (a click's and Longshot's A for the same row: once)
        g_page.StartTyping(5);
        g_live_poke = true;
        break;
    }
    case RowAction::kTypeRelay: {   // (the relay's address on the keyboard; OnPad saves it)
        const std::string relay = CoopPause::Relay();   // (co-op's own lock: before ours)
        std::lock_guard lock(g_mutex);
        g_page.Field(4).Set(relay);
        g_page.StartTyping(4);
        g_live_poke = true;
        break;
    }
    case RowAction::kChangePassword: {   // (a new one on the keyboard; TakeTyped hands it to the host, OnPad)
        std::lock_guard lock(g_mutex);
        g_page.Field(2).Clear();
        g_page.StartTyping(2);
        g_live_poke = true;
        break;
    }
    case RowAction::kTypeRoom:
    case RowAction::kTypePassword: {
        std::lock_guard lock(g_mutex);
        g_page.StartTyping(a == RowAction::kTypePassword ? 1 : 0);
        g_live_poke = true;
        break;
    }
    case RowAction::kJoinRoom: {
        std::string room, password;
        {
            std::lock_guard lock(g_mutex);
            room = g_page.Field(0).text(), password = g_page.Field(1).text();
            g_page.Field(1).Clear();   // (the password is not kept once used; the room name stays for a retry)
            g_live_poke = true;
        }
        SetView(View::kMain);
        if (room.find_first_of(".:") != std::string::npos) {   // (an address, its port after a colon: joined directly)
            std::string host = room;
            int port = coop::protocol::kDefaultPort;
            if (const auto colon = room.rfind(':'); colon != std::string::npos) {
                host = room.substr(0, colon);
                port = std::atoi(room.c_str() + colon + 1);
            }
            if (!host.empty() && port >= 1 && port <= 65535) {
                CoopPause::JoinLanNow(host, static_cast<std::uint16_t>(port), password);
            } else {
                LOG_INFO(Core, "coop: pause tab: the Join view's address has no usable port");
            }
            break;
        }
        CoopPause::JoinRoomNow(room, password);   // (refused: the Session view says why, FollowSays)
        break;
    }
    case RowAction::kRejoin:
        SetView(View::kMain);
        CoopPause::RejoinNow();
        break;
    case RowAction::kHost: CoopPause::HostNow(); break;
    case RowAction::kConfirmLeave:
        if (SecondA(view, row)) {
            LOG_INFO(Core, "coop: pause tab: the second A: co-op stops");
            CoopPause::LeaveNow();
        }
        break;
    case RowAction::kOpenMain: CoopPause::Open(CoopPauseMenu::Page::kMain); break;
    case RowAction::kCopyCode: CoopPause::PageCopyNow(CoopPause::PageCopy::kCode); break;
    case RowAction::kCopyAnswer: CoopPause::PageCopyNow(CoopPause::PageCopy::kAnswer); break;
    case RowAction::kCopyLan: CoopPause::PageCopyNow(CoopPause::PageCopy::kLan); break;
    case RowAction::kCopyVpn: CoopPause::PageCopyNow(CoopPause::PageCopy::kVpn); break;
    case RowAction::kViewMenu:   // (Co-op settings: its own page; Customize Link is System's button)
        g_menu_tab = kTabSettings, g_menu_list = false, g_menu_top = 0, g_menu_focus_reset = true;
        SetView(View::kMenu);
        break;
    case RowAction::kViewHostSettings:   // (Co-op settings at its host rows, the list holding the pad)
        g_menu_tab = kTabSettings, g_menu_list = true, g_menu_top = 0, g_menu_focus_reset = true;
        g_menu_host_rules = true;
        SetView(View::kMenu);
        break;
    case RowAction::kViewLocal:   // (Settings and look on its Local co-op page: kMenuTabNames' last)
        g_menu_tab = kMenuTabs - 1, g_menu_list = false, g_menu_top = 0, g_menu_focus_reset = true;
        SetView(View::kMenu);
        break;
    case RowAction::kMenuTab:   // (A on a page's row: its rows on the list, which has the pad)
        if (row >= 0 && row < kMenuTabs) {
            if (g_menu_tab.exchange(row) != row) g_menu_top = 0;
            g_menu_list = true;
            g_live_poke = true;
        }
        break;
    case RowAction::kAllow: CoopHook::SendChat("/allow"); break;   // (its answer, or "nobody asks", shows in the chat)
    case RowAction::kPasteAnswer: CoopPause::PasteAnswerNow(); break;
    case RowAction::kNone: break;
    }
}

// A click on a line of the details list (OnPad: pressed and let go on it): its action, with the menu's sound; a line
// with none (a value to read) does nothing. No lock of ours held.
void ClickLine(int line) {
    const View view = ViewShown();
    const SessionView v = ViewNow(view);
    const std::vector<ListLine> lines = view == View::kLan ? ListLines(v) : DetailLines(view, v);
    if (line < 0 || line >= static_cast<int>(lines.size()) || lines[static_cast<std::size_t>(line)].act == RowAction::kNone) return;
    {
        std::lock_guard lock(g_mutex);
        g_page.Sound(CoopMenuNav::kSoundDecide);
    }
    Act(-1, line, true);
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
        }
        // (back to the title: the question "Return to the title screen?" open, its first button, Title Screen, chosen
        // as the player's A on it would)
        if (f.kind == Kind::kBlocker && vtable - base == kSystemWindowVtable && f.state == 2 && g_to_title.load() == 2 &&
            ctx != nullptr && CanCall()) {
            const auto read = [](std::uint64_t a, void* out, std::size_t n) { return CoopRuntime::Read(a, out, n); };
            std::string names;
            std::uint64_t yes = 0;
            for (const std::uint64_t b : CoopModScreens::Buttons(read, screen)) {
                const std::string name = CoopModScreens::ButtonName(read, b);
                names += (names.empty() ? "" : ", ") + name;
                if (name == "Pa_Button_00") yes = b;
            }
            std::uint64_t took = 0;
            const bool called = yes != 0 && Call(ctx, CoopModScreens::kButtonDecide, yes, 0, 0, 0, 0, &took);
            LOG_INFO(Core, "coop: pause tab: back to the title: the question's buttons {}: Title Screen (Pa_Button_00) "
                           "chosen{}",
                     names, called && (took & 1) != 0 ? "" : " (it did not take it)");
            g_to_title = 3, g_to_title_phase_ms = CoopGameClock::NowMs();
        }
        std::vector<std::string> lines;
        Page::Do d;
        std::string why;
        bool was = false, now_shown = false;
        bool early_live = false;   // our page back at the strip's update: its rows' words set there too
        // (row 462: the pages' screen, layout and opening as read under g_mutex where early_live is set; the pages'
        // own update writes them under it on another thread, so the live rows below use these copies)
        std::uint64_t early_gen = 0, early_screen = 0, early_layout = 0;
        int focused = -1;
        int minus_words = -1, minus_tab = -1, minus_decide = -1;   // (the - menu's page: after the lock)
        int minus_shown_tab = -1, minus_row = -1;   // (the - menu's tab of ours and its rows' cursor: the second A's wait)
        bool minus_in_list = false;
        std::uint64_t gen = 0;
        const bool calls = ctx != nullptr && CanCall();
        const std::uint64_t update_t0 = NowMs();   // (trace: a slow update of ours is logged, below)
        std::uint64_t locked_ms = 0;
        {
            std::lock_guard lock(g_mutex);
            lines = g_probe.Seen(f, NowMs());
            was = g_page.Shown();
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
            // (a view of the - menu's page: kept while its tab shows; another tab, or the menu closed: its rows again)
            if (g_page.MinusTabChanged() || (!g_page.Shown() && g_page.MinusTab() < 0)) SetView(View::kMain);
            // (B is ours in a view of the Multiplayer page, and in the Settings page's list)
            g_page.SetSubView(g_page.Which() == 1 ? g_set_row.load() >= 0 : ViewShown() != View::kMain);
            if (f.kind == Kind::kPages) LookPages(ctx, calls, f, gen);
            if (f.kind != Kind::kBlocker) g_page.SetUsable(CanCall() && g_pages_ok && g_settings_button != 0);
            if (f.kind != Kind::kBlocker) {   // (Longshot Settings: its page, System's button and Longshot's settings)
                // (player report 261: the button opens Longshot's own menu; offered only where the module can open it)
                g_page.SetLongshotMenu(CanOpenLongshotMenu());
                g_page.SetSettingsUsable(g_page.Usable() && g_settings_button != 0 && g_page.LongshotMenu());
            }
            d = g_page.OnScreen(f, NowMs());
            now_shown = g_page.Shown();
            why = g_page.TakeWhy();
            g_mouse = g_page.MousePage();
            if (f.kind == Kind::kPages && now_shown) focused = FocusedRow();
            minus_shown_tab = g_page.MinusTab(), minus_row = g_page.MinusRow(), minus_in_list = g_page.MinusInList();
            if (d.any() && calls) {
                if (f.kind == Kind::kPages) ApplyPages(ctx, f, d);
                if (f.kind == Kind::kStrip && d.set_page && g_pages_screen != 0 && g_pages_ok &&
                    CoopNativeUi::ScreenLive(g_pages_screen) &&
                    Read<std::uint64_t>(g_pages_screen + kScreenLayout) == g_pages_layout) {
                    early_live = d.page_shown;
                    early_gen = g_pages_gen, early_screen = g_pages_screen, early_layout = g_pages_layout;
                    Facts pages;
                    pages.kind = Kind::kPages, pages.screen = g_pages_screen, pages.layout = g_pages_layout;
                    Page::Do page_only;
                    page_only.set_page = true, page_only.page_shown = d.page_shown, page_only.slide = d.slide;
                    page_only.page_from = d.page_from, page_only.page_to = d.page_to;
                    ApplyPages(ctx, pages, page_only);   // (the pages' own update comes a frame later)
                }
            }
            if (f.kind == Kind::kStrip && calls) {   // (the - menu's tabs of ours: set, kept after Map, their sound)
                if (d.set_minus) ApplyMinus(ctx, f, d);
                FollowMinus(ctx);
                // (its own page: shown, rows, cursor; native: from CoopMenu_00's own update)
                if (!g_minus_native) minus_words = ApplyMinusPage(ctx, gen);
                else MinusNativeWatch(NowMs());
                minus_tab = g_page.MinusTab(), minus_decide = g_page.TakeMinusDecide();
                if (const char* sound = g_page.TakeStripSound()) PlaySound(ctx, screen, sound);
            }
            if (f.kind == Kind::kPages && calls) StepSlide(ctx, NowMs());   // (each update while the pages slide)
            if (f.kind == Kind::kPages && calls && now_shown && g_slide.dir == 0) KeepPageShown(ctx, g_page.Which());
            if (f.kind == Kind::kPages && calls) SystemButtons(ctx);
            if (f.kind == Kind::kPages && calls) {
                MenuModel(ctx, f, now_shown && g_page.Which() == 0 && ViewShown() == View::kMenu &&
                                      g_menu_tab.load() == 0 && g_slide.dir == 0 && f.state == 2 && f.page == kSystemPage);
            }
            // (the menu sounds of the presses the module took: the game starts none for them)
            if (ctx != nullptr && CanCall() && f.kind == Kind::kPages) {
                if (const char* sound = g_page.TakePagesSound()) PlaySound(ctx, screen, sound);
            }
        }
        locked_ms = NowMs() - update_t0;
        for (const std::string& line : lines) LOG_INFO(Core, "{}", line);
        if (was && !now_shown) LOG_INFO(Core, "coop: pause tab: System back ({})", why);
        if (f.kind == Kind::kStrip && calls) {
            if (minus_words >= 0) MinusWords(ctx, f.layout, gen, minus_words);
            if (minus_decide >= 0) MinusDecide(minus_tab, minus_decide);
            // (the games on this network and the relay's rooms heard while the - page's Find a game shows)
            const bool finding = minus_tab >= 0 && minus_tab != static_cast<int>(MinusPage::kMods) && ViewShown() == View::kLan;
            CoopLanNet::Look(finding, NowMs());
            if (!(finding && g_online.load())) CoopRoomList::Look(CoopRoomList::Viewer::kFindAGame, false, NowMs(), {});
        }
        if (f.kind == Kind::kPages && now_shown && f.state <= 2 && calls) {
            if (!g_confirm_by_mouse.load() && !KeepConfirm(true, focused, g_confirm_row.load())) g_confirm_until = 0;   // (the cursor left that row)
            FollowSays();   // (a Host or Join refused: why, on the Session view)
            // (after our lock: the status and the Lobby take their own; read only when the rows are due)
            if (LiveDue(gen)) LiveRows(ctx, f.layout, gen, ViewNow(ViewShown()));
        }
        if (f.kind == Kind::kPages && calls) {   // (the page's frames from its one cursor, every update: row 276)
            PlusFrames(ctx, gen, now_shown && f.state <= 2);
        }
        // (the games on this network heard while their view shows; the listener closes a while after)
        if (f.kind == Kind::kPages) {
            CoopLanNet::Look(now_shown && ViewShown() == View::kLan, NowMs());
            // (the relay's list left, the page gone or the Local tab: its asks stop; ViewNow asks while it shows)
            if (!(now_shown && ViewShown() == View::kLan && g_online.load())) {
                CoopRoomList::Look(CoopRoomList::Viewer::kFindAGame, false, NowMs(), {});
            }
        }
        if (early_live && calls && LiveDue(early_gen) && CoopNativeUi::ScreenLive(early_screen)) {
            LiveRows(ctx, early_layout, early_gen, ViewNow(ViewShown()));   // (another screen's layout: live only)
        }
        // (the + page not shown: the wait stays only on the - menu's tab of ours, its cursor on that row; row 365)
        if (!now_shown && !KeepConfirmMinus(minus_shown_tab, minus_row, minus_in_list, g_confirm_row.load(),
                                            g_confirm_by_mouse.load())) {
            g_confirm_until = 0;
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

// One pad read of the way back to the title (ToTitle): the buttons the game gets (the player's wait), or kNoStep when
// it is over. g_mutex.
constexpr std::uint64_t kNoStep = ~0ull;
// (our page off: System's cursor comes back onto its Multiplayer button a few reads later. The focus read before that is
// the page's row, and an A then lands on our button, which leaves System dead to A and B: a guest's way back after a
// join in a session gave up so, a test run 2026-11-20. So a wait after the page goes, and Title Screen seen twice.)
constexpr std::uint64_t kToTitleSettleMs = 450;
constexpr std::uint64_t kToTitleSteadyMs = 150;
std::uint64_t g_to_title_left_ms = 0, g_to_title_on04_ms = 0;
// Every time here is the game's clock (CoopGameClock), so the waits count the game's frames, not the wall's.
std::uint64_t ToTitleStep(int phase) {
    const std::uint64_t now = CoopGameClock::NowMs();
    const std::uint64_t look = g_to_title_look_ms.exchange(now);
    // (a stamp the game's thread took after `now` was read is seen, not 2^64 ms old)
    const std::uint64_t pages_at = g_pages_seen_game_ms.load();
    const bool seen = pages_at >= now || now - pages_at < 400, open = seen && g_pages_seen_state.load() == 2;
    // An event in our game (a talk, a cutscene, the save's arrival) with the pause menu shut: the menu cannot open
    // until it ends, so the wait is held (a long event does not use it up) and the player's buttons reach the game (a
    // talk waits for them). With the menu up (seen) nothing is held: then it is not the event that keeps it.
    const bool hold = phase == 1 && !seen && EventNow();
    static int hold_logged = 0;
    if (hold != g_to_title_holding.exchange(hold) && hold_logged < 40) {
        ++hold_logged;
        LOG_INFO(Core, "coop: pause tab: back to the title: {}",
                 hold ? "held: an event runs (the pause menu opens after it)" : "on: the event ended");
    }
    if (hold) {
        if (now > look) g_to_title_held_ms += now - look;
        g_tap = 0, g_tap_until = 0, g_tap_next = 0;
        return kNoStep;   // (g_to_title kept: the player's pad this read)
    }
    if (CoopGameClock::Counted(g_to_title_ms.load(), g_to_title_held_ms.load(), now) > kToTitleMs ||
        (phase == 3 && now - g_to_title_phase_ms.load() > 3000)) {
        if (phase != 3) LOG_INFO(Core, "coop: pause tab: back to the title: given up (the menu did not get there)");
        g_to_title = 0, g_tap = 0;
        return kNoStep;
    }
    if (phase != 3 && CoopTitle::Up()) {   // (the title already: nothing to go back from, no + tapped over it)
        LOG_INFO(Core, "coop: pause tab: back to the title: the title is up already");
        g_to_title = 0, g_tap = 0;
        return kNoStep;
    }
    if (now < g_tap_until) return g_tap;   // (a tap held)
    g_tap = 0;
    if (phase == 3 || now < g_tap_next) return 0;   // (let go between taps; answered: the game's own way to the title)
    const auto tap = [&](std::uint64_t b, std::uint64_t hold_ms, std::uint64_t gap) {
        g_tap = b, g_tap_until = now + hold_ms, g_tap_next = now + hold_ms + gap;
        return b;
    };
    if (phase == 2) {   // (Title Screen pressed: the question comes; none after 3 s, again from the start)
        if (now - g_to_title_phase_ms.load() > 3000) g_to_title = 1, g_tap_downs = 0;
        return 0;
    }
    if (!seen) return tap(kPadPlus, 80, 1500);   // (the pause menu, shut: opened)
    if (!open) return 0;                          // (opening or closing: its own pace)
    if (g_pages_seen_page.load() != kSystemPage) return tap(kPadR, 80, 500);   // (on to System)
    if (g_page.Shown()) {
        g_page.Leave("back to the title");   // (our page off: System's own buttons)
        g_to_title_left_ms = now, g_to_title_on04_ms = 0;
        return 0;
    }
    if (now - g_to_title_left_ms < kToTitleSettleMs) return 0;   // (System's cursor back first)
    if (FocusedShownName() != "Pa_Button_04") g_to_title_on04_ms = 0;
    else if (g_to_title_on04_ms == 0) g_to_title_on04_ms = now;
    if (g_to_title_on04_ms != 0 && now - g_to_title_on04_ms < kToTitleSteadyMs) return 0;   // (seen again first)
    if (g_to_title_on04_ms != 0) {   // (System's Title Screen)
        g_to_title_on04_ms = 0;
        LOG_INFO(Core, "coop: pause tab: back to the title: A on System's Title Screen");
        g_to_title = 2, g_to_title_phase_ms = now;
        return tap(kPadA, 80, 300);
    }
    if (++g_tap_downs > 12) {
        LOG_INFO(Core, "coop: pause tab: back to the title: the cursor never reached Title Screen (on {})", FocusedShownName());
        g_to_title = 0;
        return kNoStep;
    }
    return tap(kPadDown, 80, 250);
}

std::uint64_t OnPad(std::uint64_t buttons, std::int32_t stick[4]) noexcept {
    try {
        std::uint64_t in = buttons;
        if (stick != nullptr) {   // (the left stick as up and down for our rows; nn::hid: y up)
            if (stick[1] > 20000) in |= kPadStickUp;
            if (stick[1] < -20000) in |= kPadStickDown;
            if (stick[0] > 20000) in |= kPadStickRight;
            if (stick[0] < -20000) in |= kPadStickLeft;
        }
        if (std::uint64_t snail = 0; SnailPad(in, &snail)) return snail;   // (Character Select's Customize screen)
        bool typing = false;
        std::uint64_t out = 0;
        bool was = false, shown = false;
        bool decide = false;
        int row = -1, pick_cell = -1, set_change = -1, set_dir = 0, list_line = -1, line_clicked = -1;
        bool settings_shown = false;
        std::string why, new_password, new_relay;
        bool row_clicked = false;
        int new_port = 0;
        bool relay_typed = false, room_name_typed = false;
        bool browse_refresh = false;   // (Y, or a click on the browser heading's Refresh box: after the lock, as Act)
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
        bool minus_back = false, minus_list_back = false;
        CoopPauseMenu::View mv;
        if (g_menu_open.load() >= 0) mv = CoopPause::NativeView();
        // (Customize Link: a shield's part picked, Link turns his back, where the shield is)
        g_model_back = g_menu_open.load() == 0 && mv.selected >= 0 &&
                       MenuHeadingOf(mv, mv.selected).find("Shield") != std::string::npos;
        if (const int phase = g_to_title.load(); phase != 0) {
            std::uint64_t steps = kNoStep;
            {
                std::lock_guard lock(g_mutex);
                steps = ToTitleStep(phase);
            }
            if (steps != kNoStep) {
                FollowMenu(false);   // (Settings and look shut on the way: co-op's menu's page with it)
                return steps;
            }
        }
        {   // (the mouse's left button: when it last went down, for a click's A just after a view came)
            float cx = 0, cy = 0;
            bool cl = false;
            const bool over = ReadCursor(&cx, &cy, &cl);
            const bool held = over && cl;
            if (held && !g_click_held) g_click_down_ms = NowMs();
            g_click_held = held;
            const std::uint64_t now = NowMs();
            // (the click that brought the view, or a double click's second press: down before the view came or
            // within 250 ms after (a test run clicked a row 290 ms after the page came: its own); a later click is its own)
            const std::uint64_t view = g_view_ms.load(), cd = g_click_down_ms.load();
            if (now - view < kClickThroughMs && now - cd < 350 && (cd < view || cd - view < 250) && (in & kPadA) != 0) {
                in &= ~kPadA;   // (the click that brought this view: not this view's)
                static int logged = 0;
                if (++logged <= 30) {
                    LOG_INFO(Core, "coop: pause tab: a click's A {} ms after the view came: not the view's",
                             now - g_view_ms.load());
                }
            }
        }
        {
            std::lock_guard lock(g_mutex);
            was = g_page.Shown();
            const int typing_was = g_page.Typing();
            const std::uint64_t field_was = TypingHash();
            // (A on System's Longshot Settings button opens its page: the button's name read only while A is held)
            {   // (which of System's buttons of ours the game's cursor is on: their names, read only while A is held)
                int on = -1;
                // (only while the pause menu's pages update: closed, System's layout keeps its last focus, and every A
                // in the game read as one on our button and was kept from it: nobody could roll or talk, four
                // testers 2026-11-20)
                if ((in & kPadA) != 0 && !g_page.Shown() &&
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
                    const int cell = CellAt(ReadCellBoxes(), x, y);   // (the list's row under the header: a key)
                    const int key = cell >= 0 && cell < kTypeKeys ? cell : -1;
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
            // (a click on a setting is ours, made at its release: Longshot's A for the same click, when its mouse took
            // the row for one of the game's buttons, would change it again. A test run: Auto to Off, then back to Auto)
            if (g_page.Which() == 1 && g_page.Shown()) {
                const std::uint64_t now = NowMs();
                float mx = 0, my = 0;
                bool mheld = false;
                if (ReadCursor(&mx, &my, &mheld) && mheld) {   // (held on the list now: the A Longshot taps at the press)
                    for (const RowBox& b : ReadSettingBoxes()) {
                        if (b.shown && mx >= b.x0 && mx <= b.x1 && my >= b.y0 && my <= b.y1) {
                            g_set_click_ms = now;
                            break;
                        }
                    }
                }
                if (now - g_set_click_ms < 400) in &= ~kPadA;
            }
            // B with the game's cursor on the list on the right (the details, or the browser's games list without a
            // picked cell): back to the rows on the left, not out of the page (a tester: "B doesn't kick you back over
            // to the left menu"). The press is ours: a Left for the game's cursor instead.
            bool b_to_rows = false;
            if ((in & kPadB) != 0 && g_page.Shown() && g_page.Which() == 0 && g_page.Typing() < 0 && g_cell.load() < 0 &&
                ViewShown() != View::kMenu && FocusedShownName().rfind("Pa_List_", 0) == 0) {
                b_to_rows = (g_b_list_last & kPadB) == 0;   // (its press; held, nothing more)
                g_b_swallow = true;
            }
            if (g_b_swallow) {   // (held on after the cursor went left: still not the page's B, until let go)
                if ((buttons & kPadB) == 0) g_b_swallow = false;
                in &= ~kPadB;
            }
            g_b_list_last = buttons;
            // Settings and look: co-op's menu types into its row (A on Your name, Port, Relay...): the on-screen
            // keyboard, as the page's own fields have it (the pad's arrows over its keys, A presses one, B is Cancel, Y
            // deletes, + is OK; the mouse presses a key it is let go on). The PC's keys go to co-op's menu itself
            // (CoopPause::Key, Char). Nothing reaches the page or the game meanwhile.
            {
                const bool menu_typing = CoopPauseTab::MenuKeysOn(g_page.Shown(), g_page.MinusTab(), g_page.Typing(),
                                                                  ViewShown() == View::kMenu, mv.typing);   // (row 297)
                const std::uint64_t now = NowMs();
                if (g_menu_typed_last && !menu_typing) {
                    // (the press that ended it, still held now (+, B, A on OK, Enter): not the page's or the game's.
                    // The masks above start at the next read; this one too, or + shut the pause menu, a test run)
                    g_key_end_ms = now, g_typing_end_ms = now;
                    in &= ~(kPadA | kPadB | kPadPlus);
                }
                if (!g_menu_typed_last && menu_typing) g_menu_key = 0, g_menu_letter = 0, g_menu_keys_repeat.Forget(in);
                g_menu_typed_last = menu_typing;
                const std::uint64_t mdown = in & ~g_menu_pad_last;
                g_menu_pad_last = in;
                if (menu_typing) {
                    const std::size_t nl = kMenuLetters.size();
                    const auto press = [&](int key) {
                        g_menu_key = key;
                        switch (static_cast<TypeKey>(key)) {
                        case TypeKey::kLetter: menu_chars.push_back(static_cast<unsigned char>(kMenuLetters[g_menu_letter % nl])); break;
                        case TypeKey::kDelete: menu_keys.push_back(0x08); break;
                        case TypeKey::kCancel: menu_keys.push_back(0x1B); break;
                        case TypeKey::kOk: menu_keys.push_back(0x0D); break;
                        }
                        g_page.Sound(CoopMenuNav::kSoundDecide);
                    };
                    float x = 0, y = 0;
                    bool left = false;
                    if (ReadCursor(&x, &y, &left)) {   // (a click on a key's row presses it, as on the page's fields)
                        const int cell = CellAt(ReadCellBoxes(), x, y);
                        const int key = cell >= 0 && cell < kTypeKeys ? cell : -1;
                        if (left && !g_kb_held) g_kb_press = key;
                        if (!left && g_kb_held && key >= 0 && g_kb_press == key) press(key), g_kb_click_ms = now;
                        g_kb_held = left;
                    }
                    std::uint64_t d = mdown;
                    if (g_kb_held || now - g_kb_click_ms < 400) d &= ~kPadA;
                    // (one cursor model, coop_menu_nav.h, as the - page's keys: up and down the key, round on a fresh press
                    // only; Left and Right Letter's letter round kMenuLetters, held too; a held direction repeats)
                    constexpr std::uint64_t kKeyDirs = kPadUp | kPadDown | kPadLeft | kPadRight | kPadStickUp |
                                                       kPadStickDown | kPadStickLeft | kPadStickRight;
                    std::uint64_t held_again = 0;
                    const std::uint64_t dirs = g_menu_keys_repeat.Presses(in, now, kKeyDirs, &held_again) & kKeyDirs;
                    const int dr = (dirs & (kPadDown | kPadStickDown)) != 0 ? 1 : (dirs & (kPadUp | kPadStickUp)) != 0 ? -1 : 0;
                    const int dc = (dirs & (kPadRight | kPadStickRight)) != 0 ? 1 : (dirs & (kPadLeft | kPadStickLeft)) != 0 ? -1 : 0;
                    if (CoopMenuNav::TypingKeysStep(dr, dc, (held_again & (kPadUp | kPadDown | kPadStickUp | kPadStickDown)) != 0,
                                                    kTypeKeys, static_cast<int>(TypeKey::kLetter), nl, &g_menu_key,
                                                    &g_menu_letter)) {
                        g_page.Sound(CoopMenuNav::kSoundMove);
                    }
                    if ((d & kPadA) != 0) press(g_menu_key);
                    if ((d & kPadB) != 0) menu_keys.push_back(0x1B);
                    if ((d & kPadY) != 0) menu_keys.push_back(0x08);
                    if ((d & kPadPlus) != 0) menu_keys.push_back(0x0D);
                    const bool sel_ok = mv.selected >= 0 && static_cast<std::size_t>(mv.selected) < mv.rows.size();
                    std::vector<ListLine> lines(kListRows);
                    lines[0] = {sel_ok ? mv.rows[static_cast<std::size_t>(mv.selected)].name : std::string("Type"),
                                sel_ok ? mv.rows[static_cast<std::size_t>(mv.selected)].value : std::string()};
                    // (the field's text is the player's own, a letter is not the table's word; a mod setting's caption is the mod's)
                    lines[0].own_value = true;
                    lines[0].own_name = sel_ok && mv.rows[static_cast<std::size_t>(mv.selected)].own_name;
                    lines[1] = {"Letter", std::string(1, kMenuLetters[g_menu_letter % nl] == ' ' ? '_' : kMenuLetters[g_menu_letter % nl])};
                    lines[1].own_value = true;
                    lines[1].arrows = true;
                    lines[2] = {"Delete", ""};
                    lines[3] = {"OK", ""};
                    lines[4] = {"Cancel", ""};
                    const auto same = [](const std::vector<ListLine>& a, const std::vector<ListLine>& b) {
                        if (a.size() != b.size()) return false;
                        for (std::size_t i = 0; i < a.size(); ++i) {
                            if (a[i].name != b[i].name || a[i].value != b[i].value || a[i].arrows != b[i].arrows) return false;
                        }
                        return true;
                    };
                    if (!same(lines, g_menu_typing_lines) || dr != 0) g_live_poke = true;
                    g_menu_typing_lines = std::move(lines);
                    in = 0;   // (the page sees no press: B is typing's Cancel, not the view's Back)
                    // (the list's own view of the mouse kept current meanwhile: the keys are its lines, and the last
                    // key clicked (OK) read as a move onto the line under it once typing ended, picking that part, so
                    // the next A opened its mixer: a test run, 2026-11-20)
                    g_cells_mouse_x = x, g_cells_mouse_y = y, g_cells_held = left;
                    g_cells_press = -1;
                } else if (!g_menu_typing_lines.empty()) {
                    g_menu_typing_lines.clear();
                    g_live_poke = true;
                }
            }
            {   // F6: the - menu on our Multiplayer tab, Players view (coop_players_open.h): the game's own Minus, R, L
                std::lock_guard players_lock(g_players_mutex);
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
                            SetView(View::kPlayers);
                            LOG_INFO(Core, "coop: pause tab: F6: the Players view, after {} Minus press(es) and {} tap(s)",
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
            if (CharactersHeld()) {   // (row 288: no L of the game's on Key Items, where it opens the Characters page)
                bool held = false;
                out = CoopPauseTab::CharactersHoldPad(g_characters_hold, g_page.MinusStripOpen(),
                                                      minus_ours || minus_tab >= 0, MinusCategoryNow(), out, NowMs(),
                                                      &held);
                if (held) SayCharactersHeld("L on the tab left of it");
            }
            if (minus_tab >= 0) {
                minus_back = g_page.TakeMinusBack(), minus_list_back = g_page.TakeMinusListBack();
                minus_line = g_page.TakeMinusLineDecide(), minus_moves = g_page.TakeMinusMoves();
                minus_page_step = g_page.TakeMinusPageStep();
            }
            if (g_page.TakeCustomizeOpen()) {   // (the Customize Link button: Settings and look's Customize page)
                g_customize_direct = true;
                g_menu_tab = 0, g_menu_list = false, g_menu_top = 0, g_menu_focus_reset = true;
                SetView(View::kMenu);
                LOG_INFO(Core, "coop: pause tab: Customize Link from System: Settings and look's Customize page");
            }
            if (g_page.TakeOpenLongshotMenu()) {
                const bool opened = OpenLongshotMenu();
                LOG_INFO(Core, "coop: pause tab: Longshot Settings: {}",
                         opened ? "Longshot's own menu asked for (hos_coop_menu_wanted, whichever window is in front)"
                                : "Longshot's own menu could not be asked for");
            }
            if (g_page.TakeRefusedA()) {
                LOG_INFO(Core, "coop: pause tab: an A on System's button of ours while the page cannot show (usable {}, "
                               "panes {}, Multiplayer button {:#x}, the menu seen {} ms ago in state {}): kept from the "
                               "game",
                         g_page.Usable(), g_pages_ok, g_mp_button, NowMs() - g_pages_seen_ms.load(),
                         g_pages_seen_state.load());
            }
            if (b_to_rows) out |= kPadLeft, g_page.Sound(CoopMenuNav::kSoundBack);
            typing = g_page.Typing() >= 0;
            if (const int typed = g_page.TakeTyped(); typed == 2) {
                new_password = g_page.Field(2).text();
                g_page.Field(2).Clear();
            } else if (typed == 3) {
                new_port = g_page.Field(3).PortValue();
                if (new_port == 0) new_port = -1;   // (typed, but no port: said so below)
            } else if (typed == 4) {
                new_relay = g_page.Field(4).text(), relay_typed = true;
            } else if (typed == 5) {   // (a search: the list from its first page)
                g_cell_page = 0, g_cell = -1, g_live_poke = true;
            } else if (typed == 6) {
                new_room_name = g_page.Field(6).text(), room_name_typed = true;
            }
            const std::uint64_t field_now = TypingHash();
            if (typing_was != g_page.Typing() || field_was != field_now) g_live_poke = true;
            shown = g_page.Shown();
            decide = g_page.TakeDecide();
            // The mouse over our rows (MouseRows): the game's cursor stepped to the row under it, and an A just after
            // a click (Longshot presses A for it) is the clicked row's, not the row the game's cursor is on.
            bool mouse_holds = false;   // (Longshot's mouse has the game's cursor this read: MouseHold)
            if (shown && !typing && !mv.typing) {   // (co-op's menu typing: the keyboard's)
                MouseRows::In mi;
                mi.now_ms = NowMs();
                mi.inside = ReadCursor(&mi.x, &mi.y, &mi.left);
                mi.pad = (in & (kPadUp | kPadDown | kPadStickUp | kPadStickDown)) != 0;
                mi.focused = FocusedRow();
                if (mi.inside) mi.boxes = ReadRowBoxes(mi.now_ms);
                std::uint64_t mouse = g_mouse_rows.Step(mi);
                // (the game's cursor on the list on the right, which Longshot's mouse put there: the mouse's steps to a
                // row on the left would walk the list instead, slowly to its top, a tester saw. A Left first, once
                // each 150 ms, takes the cursor back to the rows; the steps go on from there)
                if ((mouse & (kPadUp | kPadDown)) != 0 && FocusedShownName().rfind("Pa_List_", 0) == 0) {
                    mouse = mi.now_ms - g_list_left_ms >= 150 ? kPadLeft : 0;
                    if (mouse != 0) g_list_left_ms = mi.now_ms;
                }
                // (never past the first or last shown row: the game's cursor wraps from the top row to the bottom one,
                // so a step there went between Hosting and Stop hosting without end, a tester's run 2026-11-19)
                if ((mouse & (kPadUp | kPadDown)) != 0 && mi.focused >= 0) {
                    int first = -1, last = -1;
                    for (int r = 0; r < kRows; ++r) {
                        if (mi.boxes[static_cast<std::size_t>(r)].shown) last = r, first = first < 0 ? r : first;
                    }
                    const bool wraps = ((mouse & kPadUp) != 0 && mi.focused <= first) ||
                                       ((mouse & kPadDown) != 0 && last >= 0 && mi.focused >= last);
                    if (++g_mouse_steps_logged <= 40) {
                        LOG_INFO(Core, "coop: pause tab: the mouse steps {} from row {} (the cursor on {}; rows shown {}..{}){}",
                                 (mouse & kPadUp) != 0 ? "up" : "down", mi.focused, FocusedShownName(), first, last,
                                 wraps ? ": not past the end" : "");
                    }
                    if (wraps) mouse &= ~(kPadUp | kPadDown);
                }
                // The game's cursor off the Multiplayer page's shown rows (RowSkip): on its way past them, the mouse's
                // own steps wait (a moment's hiding and a slide leave it be: the cursor lands as they want).
                std::uint64_t skip = 0;
                if (!was) g_page_since_ms = mi.now_ms;
                // (the mouse over the rows' column but on no shown row, or just moved: Longshot's mouse puts the game's
                // cursor on the hidden button under it, and stepping it off there went on without end as the mouse
                // passed, a tester's "bounces between Hosting and Stop hosting", 2026-11-19. The cursor is left there
                // then; the next step of the pad or the mouse onto a row takes it on)
                // (the one guard of every page's steps: MouseHold, coop_pause_tab.h)
                mouse_holds = g_mouse_hold.Step(mi.inside, mi.x, mi.y, mi.now_ms, mi.boxes);
                // (not while the page opens: the cursor is still on System's button then, and an Up there went into
                // the opening's own landing, a run's log)
                if (g_page.Which() == 0 && !g_rows_moment.load() && g_slide.dir == 0 && g_rows_back_ms == 0 &&
                    mi.now_ms - g_page_since_ms > 500 && !mouse_holds) {
                    RowSkip::In si;
                    si.now_ms = mi.now_ms;
                    si.focused = FocusedButtonRow(&si.hidden);
                    si.up = (in & (kPadUp | kPadStickUp)) != 0, si.down = (in & (kPadDown | kPadStickDown)) != 0;
                    si.mouse_up = (mouse & kPadUp) != 0, si.mouse_down = (mouse & kPadDown) != 0;
                    skip = g_row_skip.Step(si);
                    if (skip != 0 && ++g_skip_logged <= 12) {
                        LOG_INFO(Core, "coop: pause tab: the game's cursor on button {} ({}): {} to the page's rows",
                                 si.focused, si.hidden ? "hidden" : "past our rows", (skip & kPadUp) != 0 ? "up" : "down");
                    }
                } else {
                    g_row_skip.Reset();
                }
                out |= g_row_skip.Skipping() ? skip : mouse | skip;
            } else {
                g_mouse_rows.Reset();
                g_row_skip.Reset();
                g_mouse_hold.Reset();
            }
            // The game browser's cells (View::kLan): Right goes into them, the arrows move among them (none reaches the
            // game's cursor), Left from the left column or B gives the pad back to the rows; the mouse picks one by
            // moving onto it, and a click on one is its A (Longshot presses nothing there: the cells are no buttons).
            const bool settings = shown && !typing && g_page.Which() == 1;
            const bool browse = shown && !typing && !settings && ViewShown() == View::kLan;
            // (while typing, the mouse's presses are the keyboard's: one begun on the list before it opened (Longshot's
            // A opens it at the press) is forgotten, or its release after typing was a click again, a test run's search)
            if (typing) g_cells_held = false, g_cells_press = -1, g_lines_held = false, g_lines_press = -1;
            // (presses, and a held Up or Down again and again as the game's own lists (coop_menu_nav.h); `brep` the
            // repeats alone: a list that goes round, or turns its page, does so on a fresh press only)
            std::uint64_t brep = 0;
            const std::uint64_t bdown = g_lists_repeat.Presses(in, NowMs(), kPadUp | kPadDown | kPadStickUp | kPadStickDown, &brep);
            g_browse_last = in;
            int cell = browse ? g_cell.load() : -1;
            const int games = g_cell_games.load();
            if (cell >= games) cell = games - 1;
            if (browse) {
                const bool right = (bdown & (kPadRight | kPadStickRight)) != 0, left = (bdown & (kPadLeft | kPadStickLeft)) != 0;
                const bool up = (bdown & (kPadUp | kPadStickUp)) != 0, down = (bdown & (kPadDown | kPadStickDown)) != 0;
                const int pages = CellPages(g_browse_listed.load());
                if ((bdown & kPadY) != 0) {
                    browse_refresh = true;   // (Y: the list asked again, as the heading's Refresh box)
                } else if (cell >= 0 && down && cell == games - 1 && pages > 1 && (brep & (kPadDown | kPadStickDown)) == 0) {
                    g_cell_page = (g_cell_page.load() + 1) % pages, cell = 0;   // (past the page's last: the next page)
                    g_page.Sound(CoopMenuNav::kSoundMove), g_live_poke = true;
                } else if (cell == 0 && up && g_cell_page.load() > 0 && (brep & (kPadUp | kPadStickUp)) == 0) {
                    g_cell_page = g_cell_page.load() - 1, cell = kCells - 1;   // (above its first: the page before)
                    g_page.Sound(CoopMenuNav::kSoundMove), g_live_poke = true;
                } else if (cell < 0 && right && games > 0) {
                    cell = 0;   // (the list's first game)
                    g_page.Sound(CoopMenuNav::kSoundMove);
                } else if (cell >= 0 && (right || left || up || down)) {
                    const int to = CellMove(cell, right ? 1 : left ? -1 : 0, down ? 1 : up ? -1 : 0, games);
                    if (to != cell) g_page.Sound(CoopMenuNav::kSoundMove);
                    cell = to;
                }
                float x = 0, y = 0;
                bool held = false;
                if (ReadCursor(&x, &y, &held)) {
                    const int hover = CellAt(ReadCellBoxes(), x, y);
                    const bool moved = std::abs(x - g_cells_mouse_x) > 2 || std::abs(y - g_cells_mouse_y) > 2;
                    g_cells_mouse_x = x, g_cells_mouse_y = y;
                    if (moved && hover >= 0 && hover < games && hover != cell) cell = hover, g_page.Sound(CoopMenuNav::kSoundMove);
                    const bool on_head = hover < 0 && LineAt(x, y) == 0;   // (the heading: its page and Refresh)
                    if (held && !g_cells_held) g_cells_press = on_head ? -2 : hover;
                    if (held && on_head) g_head_click_ms = NowMs();   // (Longshot's A for it is not the line's)
                    if (!held && g_cells_held && hover >= 0 && hover == g_cells_press && hover < games) {
                        pick_cell = hover;   // (a click on a cell: its A)
                        g_page.Sound(CoopMenuNav::kSoundDecide);
                    }
                    if (!held && g_cells_held && on_head && g_cells_press == -2) {
                        // (its box at the right: Refresh; its words: back a page on their left half, on on their right)
                        const RowBox head = HeadBox();
                        const float w = head.x1 - head.x0, box_x = head.x1 - w * 0.36f;
                        const int pages = CellPages(g_browse_listed.load());
                        if (x >= box_x) {
                            browse_refresh = true;
                        } else if (pages > 1) {
                            const int dir = x < (head.x0 + box_x) / 2 ? -1 : 1;
                            g_cell_page = CoopListPages::Step(g_cell_page.load(), pages, dir), cell = -1;
                            g_page.Sound(CoopMenuNav::kSoundDecide), g_live_poke = true;
                        }
                    }
                    g_cells_held = held;
                }
                if (cell >= 0) out &= ~(kPadUp | kPadDown | kPadStickUp | kPadStickDown);   // (the rows' cursor stays)
            }
            if (cell != g_cell.load()) g_cell = cell, g_live_poke = true;
            // The details list on the right (the main and Session views: DetailLines): Longshot's mouse does not reach
            // its lines there (a click on Port did nothing, a test run 2026-11-20), so a click on a line with an action
            // (the port, the join password, a code to copy) is its A here: pressed and let go on the same line.
            if (shown && !typing && !settings && !browse && ViewShown() != View::kMenu) {
                float x = 0, y = 0;
                bool held = false;
                if (ReadCursor(&x, &y, &held)) {
                    const int on = LineAt(x, y);
                    if (held && !g_lines_held) g_lines_press = on;
                    if (!held && g_lines_held && on >= 0 && on == g_lines_press) line_clicked = on;
                    g_lines_held = held;
                }
            } else {
                g_lines_held = false, g_lines_press = -1;
            }
            // The Settings page: the rows choose the category; Right or A goes into its list; up and down move in it,
            // Left and Right change the value, A the next one, B back to the rows. The mouse picks a row and a click
            // on an arrow changes it (elsewhere on the row: A).
            int set_row = settings ? g_set_row.load() : -1;
            if (settings) {
                const bool right = (bdown & (kPadRight | kPadStickRight)) != 0, left = (bdown & (kPadLeft | kPadStickLeft)) != 0;
                const bool up = (bdown & (kPadUp | kPadStickUp)) != 0, down = (bdown & (kPadDown | kPadStickDown)) != 0;
                const int count = g_set_count.load();
                const std::uint64_t now = NowMs();
                TraceFocus("settings");
                // The rows' cursor moved (the pad's up and down while the rows have it, or the mouse's steps): the
                // category is its row's, and the rows have the pad.
                if (g_set_seen_gen != g_pages_gen) g_set_seen_gen = g_pages_gen, g_set_seen_row = -1;
                std::uint64_t keep_step = 0;   // (a step back to the kept category, past the list's mask below)
                // (the game's cursor on the list: the category kept from now, before the rows' cursor reads as the row
                // beside it, as it does in the same frame)
                const bool on_list_now = FocusedShownName().rfind("Pa_List_", 0) == 0;
                // (and the mouse on the list, moving or held: Longshot's mouse takes the game's cursor there, on
                // another thread, so the frame it reads as the row beside it may come first)
                bool mouse_on_list = false;
                {
                    float mx = 0, my = 0;
                    bool mheld = false;
                    if (ReadCursor(&mx, &my, &mheld)) {
                        if (std::abs(mx - g_set_mouse_x) > 2 || std::abs(my - g_set_mouse_y) > 2) g_set_mouse_ms = now;
                        g_set_mouse_x = mx, g_set_mouse_y = my;
                        if (mheld || now - g_set_mouse_ms < 1000) {
                            for (const RowBox& b : ReadSettingBoxes()) {
                                if (b.shown && mx >= b.x0 && mx <= b.x1 && my >= b.y0 && my <= b.y1) mouse_on_list = true;
                            }
                        }
                        // (the mouse onto the categories: its hover picks one, as ever; nothing kept)
                        if (!mouse_on_list && RowAt(ReadRowBoxes(now), mx, my) >= 0) g_set_keep = -1;
                    }
                }
                if (on_list_now || mouse_on_list) {
                    if (g_set_keep < 0) g_set_keep = g_set_category.load();
                    g_set_keep_until = now + 1500;
                }
                // (Longshot's mouse has the game's cursor (MouseHold, report 296): on the list or a gap, or just moved.
                // A step of ours now was undone at the mouse's next move, the hover went between a category and the
                // list's row without end; the steps wait until the mouse rests off the list)
                const bool set_hold = mouse_holds || mouse_on_list;
                if (const int focused = FocusedRow(); focused >= 0 && g_set_keep >= 0 && now < g_set_keep_until) {
                    if (focused == g_set_keep && !on_list_now) {
                        g_set_keep = -1, g_set_seen_row = focused;   // (back: the category as it was)
                    } else if (!on_list_now && !set_hold && now - g_set_keep_step_ms >= 120) {
                        g_set_keep_step_ms = now;
                        keep_step = focused > g_set_keep ? kPadUp : kPadDown;
                    }
                } else if (const int focused = FocusedRow(); focused >= 0 && focused != g_set_seen_row) {
                    g_set_keep = -1;
                    g_set_seen_row = focused;
                    if (focused != g_set_category.load()) {
                        g_set_category = focused, g_set_page = 0, g_live_poke = true;
                        LOG_INFO(Core, "coop: pause tab: settings: the category is {} (the rows' cursor on it)",
                                 kSettingTabs[static_cast<std::size_t>(focused)]);
                    }
                    if (set_row >= 0 && now - g_set_enter_ms < 400) {
                        // (the cursor's step of a Down just before the Right that entered the list, read only now: the
                        // new category's list, entered as asked; a fast pad's Right was lost, a test run 2026-11-20)
                        set_row = 0, g_set_page = 0;
                    } else if (set_row >= 0) {
                        set_row = -1;
                        LOG_INFO(Core, "coop: pause tab: settings: the rows have the pad again (their cursor moved)");
                    }
                }
                // A click on a category (Longshot presses A for it) only picks it: it never enters the list, and never
                // reaches a setting there (it changed the one picked before: Volume from 100% to 0%). The click is
                // MouseRows' (pressed and let go on a row), or the left button down in the last kMouseAMs with the
                // mouse on a category (Longshot's A can come before the button is let go).
                {
                    float mx = 0, my = 0;
                    bool mheld = false;
                    const bool inside = ReadCursor(&mx, &my, &mheld);
                    if (inside && mheld) g_set_left_ms = now;
                    const int mouse_row = inside && now - g_set_left_ms < kMouseAMs ? RowAt(ReadRowBoxes(now), mx, my) : -1;
                    const int clicked = g_mouse_rows.Clicked(now);
                    if (decide && (clicked >= 0 || mouse_row >= 0)) {
                        g_mouse_rows.TakeClicked(now);
                        decide = false;
                        if (set_row >= 0) set_row = -1;
                        const int row = clicked >= 0 ? clicked : mouse_row;
                        LOG_INFO(Core, "coop: pause tab: settings: a click on the category {} ({}): it is picked, the list "
                                       "not entered",
                                 kSettingTabs[static_cast<std::size_t>(row)], clicked >= 0 ? "let go on it" : "held on it");
                    } else if (decide) {
                        LOG_INFO(Core, "coop: pause tab: settings: A (the pad's: the mouse {})",
                                 inside ? "not on a category just now" : "not over the game");
                    }
                }
                if (set_row < 0) {
                    if ((right || decide) && count > 0) {
                        set_row = 0, g_set_page = 0, decide = false, g_set_enter_ms = now;
                        g_page.Sound(CoopMenuNav::kSoundMove);
                    }
                } else {
                    if (up || down) {
                        int page = g_set_page.load(), r = set_row;
                        SettingMove(count, down ? 1 : -1, &page, &r, g_set_per_page.load());
                        if (page != g_set_page.load() || r != set_row) g_page.Sound(CoopMenuNav::kSoundMove);
                        g_set_page = page, set_row = r;
                    }
                    if (left || right) set_change = g_set_page.load() * g_set_per_page.load() + set_row, set_dir = left ? -1 : 1;
                    if (decide) set_change = g_set_page.load() * g_set_per_page.load() + set_row, set_dir = 0, decide = false;
                }
                float x = 0, y = 0;
                bool held = false;
                if (ReadCursor(&x, &y, &held)) {
                    const auto boxes = ReadSettingBoxes();
                    int hover = -1;   // (the setting under the mouse, as set_row counts: the header's row is none)
                    for (int i = 1; i < kSettingListRows; ++i) {
                        const RowBox& b = boxes[static_cast<std::size_t>(i)];
                        if (b.shown && x >= b.x0 && x <= b.x1 && y >= b.y0 && y <= b.y1) hover = i - 1;
                    }
                    const bool moved = std::abs(x - g_cells_mouse_x) > 2 || std::abs(y - g_cells_mouse_y) > 2;
                    g_cells_mouse_x = x, g_cells_mouse_y = y;
                    if (moved && hover >= 0 && hover != set_row) set_row = hover, g_page.Sound(CoopMenuNav::kSoundMove);
                    // The mouse onto the categories while the list has the pad: the rows have it again, so the mouse's
                    // steps move their cursor (and the category with it).
                    if (moved && hover < 0 && set_row >= 0 && RowAt(ReadRowBoxes(now), x, y) >= 0) {
                        set_row = -1;
                        LOG_INFO(Core, "coop: pause tab: settings: the mouse went onto the categories: the rows have the pad");
                    }
                    if (held && !g_cells_held) g_cells_press = hover;
                    if (held && (hover >= 0 || g_cells_press == -2)) g_set_click_ms = now;   // (held on the list: Longshot's A is not one)
                    // (the header, "Motion  < 1 of 4 >": a click on its left half turns back a page, on its right half
                    // on, as a tester asked for the mouse; the keyboard's and the pad's ways stay)
                    const RowBox& head = boxes[0];
                    const bool on_head = head.shown && x >= head.x0 && x <= head.x1 && y >= head.y0 && y <= head.y1;
                    if (held && !g_cells_held && on_head) g_cells_press = -2;
                    if (!held && g_cells_held && on_head && g_cells_press == -2) {
                        const int pages = SettingPages(g_set_count.load(), g_set_per_page.load());
                        if (pages > 1) {
                            const int dir = x < (head.x0 + head.x1) / 2 ? -1 : 1;
                            g_set_page = ((g_set_page.load() + dir) % pages + pages) % pages;
                            set_row = -1, g_live_poke = true;
                            g_page.Sound(CoopMenuNav::kSoundDecide);
                            LOG_INFO(Core, "coop: pause tab: settings: the header clicked: page {} of {}", g_set_page.load() + 1, pages);
                        }
                    }
                    if (!held && g_cells_held && hover >= 0 && hover == g_cells_press) {
                        const RowBox& b = boxes[static_cast<std::size_t>(hover) + 1];
                        const float cx = (b.x0 + b.x1) / 2, scale = (b.x1 - b.x0) / 1880.0f;
                        const float to_left = std::abs(x - (cx + kArrowLeftX * scale)), to_right = std::abs(x - (cx + kArrowRightX * scale));
                        set_row = hover;
                        g_set_click_ms = now;
                        set_change = g_set_page.load() * g_set_per_page.load() + hover;
                        set_dir = to_left < kArrowReach * scale ? -1 : to_right < kArrowReach * scale ? 1 : 0;
                    }
                    g_cells_held = held;
                }
                if (set_row >= 0) out &= ~(kPadUp | kPadDown | kPadStickUp | kPadStickDown);   // (the rows' cursor stays)
                // The game's cursor on a row of the list: the Options rows are buttons of the game's, and Longshot's
                // mouse puts its cursor on one it clicks. The categories' cursor then walked that column (a run: the
                // mouse's steps toward a category went down and up the list, the category never changed, B was needed
                // first). A Left sends it back to the categories, each 300 ms at most while it is there.
                out |= keep_step;
                if (const std::string on = FocusedShownName(); on.rfind("Pa_List_", 0) == 0 && !set_hold &&
                                                           now - g_list_focus_fix_ms > 300) {
                    g_list_focus_fix_ms = now;
                    out |= kPadLeft;
                    if (g_set_keep < 0) g_set_keep = g_set_category.load();
                    g_set_keep_until = now + 1500;
                    LOG_INFO(Core, "coop: pause tab: settings: the game's cursor on {} (the list): Left sends it back to "
                                   "the categories",
                             on);
                }
                g_page.SetSubView(set_row >= 0);   // (B: back to the rows)
            }
            if (set_row != g_set_row.load()) g_set_row = set_row, g_live_poke = true;
            // Settings and look (View::kMenu): the rows choose co-op's menu's page (the game's cursor on one shows it
            // on the list); Right or A goes into the list; there up and down move co-op's menu's selection, Left and
            // Right change a choice, A does the row; B gives the pad back to the rows (or closes a colour's mixer
            // first). The mouse picks a line by moving onto it; a click is its A (on a choice's arrow: that way); a
            // click on the header's left or right half shows the rows before or after.
            const bool menu = shown && !typing && !settings && ViewShown() == View::kMenu && !mv.typing;
            if (menu) {
                const bool right = (bdown & (kPadRight | kPadStickRight)) != 0, left = (bdown & (kPadLeft | kPadStickLeft)) != 0;
                const bool up = (bdown & (kPadUp | kPadStickUp)) != 0, down = (bdown & (kPadDown | kPadStickDown)) != 0;
                const std::uint64_t now = NowMs();
                bool list = g_menu_list.load();
                // (the page follows the game's cursor only once it moves to another row: where it was as the view
                // came (the view's own row: in a session row 4, Local co-op's) or as the list gave the pad back (the row
                // it was on all along) is no choice: a test run opened Co-op settings after a click on the header)
                // (menu-parity-0119, a lane shot: Multiplayer > Local co-op showed Customize Link: the game puts its
                // cursor back on row 0 a frame or two after the view comes, and that step was taken as a choice. Until
                // the pad steps or kFocusSettleMs pass, a move of the game's own is only noted, not followed.)
                static std::uint64_t focus_reset_ms = 0;
                constexpr std::uint64_t kFocusSettleMs = 500;
                const int focused = FocusedRow();
                if (g_menu_focus_reset.exchange(false)) g_menu_focus_seen = focused, focus_reset_ms = now;
                const bool settled = up || down || now - focus_reset_ms >= kFocusSettleMs;
                if (!list && focused != g_menu_focus_seen && !settled) g_menu_focus_seen = focused;
                if (!list && focused != g_menu_focus_seen) {
                    g_menu_focus_seen = focused;
                    if (focused >= 0 && focused < kMenuTabs && focused != g_menu_tab.load()) {
                        g_menu_tab = focused, g_menu_top = 0, g_live_poke = true;   // (FollowMenu opens its page)
                    }
                }
                if (!list) {
                    if (right) list = true, g_page.Sound(CoopMenuNav::kSoundMove);
                } else {
                    // (one cursor model, coop_menu_nav.h: a held Up or Down repeats but never goes round; the move
                    // sound only when something moves: a row, or a choice that can go that way)
                    const int n = static_cast<int>(mv.rows.size());
                    const bool at = mv.selected >= 0 && mv.selected < n;
                    const auto pick = [&](int i) {
                        const auto kind = mv.rows[static_cast<std::size_t>(i)].kind;
                        return kind != CoopPauseMenu::RowKind::kHeading && kind != CoopPauseMenu::RowKind::kNote;
                    };
                    const bool rep_up = (brep & (kPadUp | kPadStickUp)) != 0, rep_down = (brep & (kPadDown | kPadStickDown)) != 0;
                    const bool go_up = up && at && (!rep_up || CoopMenuNav::CanStep(mv.selected, -1, n, pick));
                    const bool go_down = down && at && (!rep_down || CoopMenuNav::CanStep(mv.selected, 1, n, pick));
                    const CoopPauseMenu::Row* sel = at ? &mv.rows[static_cast<std::size_t>(mv.selected)] : nullptr;
                    const bool sideways = sel != nullptr && !sel->fixed &&
                                          ((sel->kind == CoopPauseMenu::RowKind::kChoice && ((left && sel->left) || (right && sel->right))) ||
                                           (sel->kind == CoopPauseMenu::RowKind::kToggle && (left || right)));
                    if (go_up) menu_events.push_back({HOS_COOP_MENU_UP, 0, 0});
                    if (go_down) menu_events.push_back({HOS_COOP_MENU_DOWN, 0, 0});
                    if (left) menu_events.push_back({HOS_COOP_MENU_LEFT, 0, 0});
                    if (right) menu_events.push_back({HOS_COOP_MENU_RIGHT, 0, 0});
                    const bool row_moves = (go_up && CoopMenuNav::Step(mv.selected, -1, n, true, pick) != mv.selected) ||
                                           (go_down && CoopMenuNav::Step(mv.selected, 1, n, true, pick) != mv.selected);
                    if (row_moves || sideways) g_page.Sound(CoopMenuNav::kSoundMove);
                }
                // The mouse. Longshot's mouse does not press A on the list's lines (it presses A only as a click takes
                // its focus onto a button), so a click on a line is the module's: pressed and let go on the same line.
                // The A Longshot does send for a click (the focus coming onto a line, or onto Link's side) is not the
                // pad's: kept from co-op's menu while the button is down and a moment after (a review: the same click
                // stepped a choice twice; a part's mixer opened under the click, a test run 2026-11-20).
                float x = 0, y = 0;
                bool held = false;
                if (ReadCursor(&x, &y, &held)) {
                    const int line = LineAt(x, y);   // (0 the header, 1.. the rows)
                    const int mrow = line >= 1 ? g_menu_line_row[static_cast<std::size_t>(line)].load() : -1;
                    const bool pick = line >= 1 && g_menu_line_pick[static_cast<std::size_t>(line)].load() && mrow >= 0;
                    const bool moved = std::abs(x - g_cells_mouse_x) > 2 || std::abs(y - g_cells_mouse_y) > 2;
                    g_cells_mouse_x = x, g_cells_mouse_y = y;
                    if (moved && pick && (!list || mrow != mv.selected)) {
                        menu_events.push_back({HOS_COOP_MENU_SELECT, mrow, 0});
                        list = true;
                        g_page.Sound(CoopMenuNav::kSoundMove);
                    }
                    if (moved && line < 0 && list && RowAt(ReadRowBoxes(now), x, y) >= 0) list = false;   // (onto the rows)
                    if (held && !g_cells_held) {
                        g_cells_press = line;
                        // (Customize Link: a drag that starts right of the list, on Link, turns him)
                        const RowBox head = HeadBox();
                        g_model_dragging = g_menu_tab.load() == 0 && head.shown && line < 0 && x > head.x1 + 40.0f;
                        g_model_drag_x = x;
                    }
                    if (held && (line >= 0 || g_model_dragging)) g_menu_click_ms = now;
                    if (held && g_model_dragging) {
                        g_model_drag = g_model_drag.load() + (x - g_model_drag_x) * kModelDragTurn;
                        g_model_drag_x = x;
                    }
                    if (!held) g_model_dragging = false;
                    if (!held && g_cells_held && line >= 0 && line == g_cells_press) {
                        g_menu_click_ms = now;
                        if (line == 0) {   // (the header: the rows before or after, a page's worth)
                            const RowBox head = HeadBox();
                            const int dir = x < (head.x0 + head.x1) / 2 ? -1 : 1;
                            g_menu_top = std::max(0, g_menu_top.load() + dir * g_menu_per_page.load());
                            list = false;
                            g_page.Sound(CoopMenuNav::kSoundDecide), g_live_poke = true;
                        } else if (pick) {
                            const std::array<RowBox, kCells> boxes = ReadCellBoxes();
                            const RowBox b = line - 1 < kCells ? boxes[static_cast<std::size_t>(line - 1)] : LastLineBox();
                            const float cx = (b.x0 + b.x1) / 2, scale = (b.x1 - b.x0) / 1880.0f;
                            const float to_left = std::abs(x - (cx + kArrowLeftX * scale)), to_right = std::abs(x - (cx + kArrowRightX * scale));
                            const int side = to_left < kArrowReach * scale ? -1 : to_right < kArrowReach * scale ? 1 : 0;
                            if (side != 0) {
                                menu_events.push_back({HOS_COOP_MENU_CLICK, mrow, side});   // (an arrow: that way)
                            } else {   // (elsewhere on the row: as A on it: a part's mixer, a switch turned)
                                menu_events.push_back({HOS_COOP_MENU_SELECT, mrow, 0});
                                menu_events.push_back({HOS_COOP_MENU_CONFIRM, 0, 0});
                            }
                            list = true;
                            g_page.Sound(CoopMenuNav::kSoundDecide);
                        }
                    }
                    g_cells_held = held;
                }
                // (Longshot's A for a click on the list or on Link: not one. A click on the page's rows is Longshot's
                // own A, as ever)
                if ((held && (g_cells_press >= 0 || g_model_dragging)) || now - g_menu_click_ms < 400) decide = false;
                if (decide && list) {   // (the pad's A: the selected row's)
                    menu_events.push_back({HOS_COOP_MENU_CONFIRM, 0, 0});
                    g_page.Sound(CoopMenuNav::kSoundDecide);
                    decide = false;
                }
                if (list) {   // (the rows' cursor stays: left and right too, or they took it onto the list or back)
                    out &= ~(kPadUp | kPadDown | kPadStickUp | kPadStickDown | kPadLeft | kPadRight | kPadStickLeft | kPadStickRight);
                }
                // (the game's cursor on a line of the list, where Longshot's mouse put it: left there while the list
                // has the pad, its line the one picked. A Left each time sent it onto the page's row beside that line,
                // another page, so the mouse over the list bounced to the rows, a tester. Only the rows' own up and
                // down with the cursor still there take it back first)
                if (const std::string on = FocusedShownName(); !list && (up || down) && on.rfind("Pa_List_", 0) == 0 &&
                                                               now - g_list_focus_fix_ms > 300) {
                    g_list_focus_fix_ms = now;
                    out = (out & ~(kPadUp | kPadDown | kPadStickUp | kPadStickDown)) | kPadLeft;
                }
                if (list != g_menu_list.load()) {
                    if (!list) g_menu_focus_seen = FocusedRow();   // (the rows have the pad: their cursor where it is)
                    g_menu_list = list, g_live_poke = true;
                }
                if (!menu_events.empty()) g_live_poke = true;
            }
            // The Multiplayer page's details list (DetailLines, on the main and Session views) is the game's Options
            // rows, its buttons: Longshot's mouse puts the game's cursor on the one under it. Nothing there to pick: an
            // A there is no row's (the rows' last focused one would have been taken). The cursor is left there (a Left
            // to send it back bounced it each time the mouse passed over the list, a tester's run 2026-11-19); the
            // mouse onto the rows takes it back.
            bool on_list = false;
            if (shown && !typing && !settings) on_list = FocusedShownName().rfind("Pa_List_", 0) == 0;
            if (decide) {
                const int clicked = g_mouse_rows.TakeClicked(NowMs());
                if (clicked < 0 && cell >= 0) {
                    pick_cell = cell;   // (A on a cell)
                    decide = false;
                } else if (clicked < 0 && on_list) {
                    // (A on a line of the details: that line's own action, else nothing; Act reads which. The
                    // browser's heading clicked: ours (its page or Refresh), not Longshot's A for it)
                    const std::string name = FocusedShownName();
                    list_line = name.size() == 10 ? std::atoi(name.c_str() + 8) : -1;
                    decide = list_line >= 0 && !(list_line == 0 && NowMs() - g_head_click_ms.load() < 800);
                } else {
                    row = clicked >= 0 ? clicked : FocusedRow();   // (under the lock: the pages screen is the updates')
                    row_clicked = clicked >= 0;
                    if (clicked == MouseRows::kOffRows) decide = false;   // (a click off our rows: no row's A)
                    if (clicked >= 0 && cell >= 0) g_cell = -1, g_live_poke = true;   // (a row clicked: the rows' pad)
                }
            }
            if (settings && g_page.TakeBack()) {
                g_set_row = -1, g_live_poke = true;   // (B in the settings list: the rows have the pad again)
            } else if (g_page.TakeBack()) {
                if (cell >= 0) {
                    g_cell = -1, g_live_poke = true;   // (B in the cells: the rows have the pad again)
                } else if (ViewShown() == View::kMenu && g_menu_list.load()) {
                    menu_back = true;   // (co-op's menu's Back first: a colour's mixer shuts; else the rows have the pad)
                } else if (g_customize_direct.load() && ViewShown() == View::kMenu) {
                    g_page.LeaveToButton("B on Customize Link");   // (opened from its own button: System again)
                } else {
                    SetView(BackOf(ViewShown()));   // (B in a view: where its Back goes)
                }
            }
            if (!g_page.Shown()) g_customize_direct = false;
            if (!shown && minus_tab < 0) SetView(View::kMain);   // (a - page's view stays while its tab shows)
            if (!shown) g_set_row = -1;
            g_page.SetSubView(g_page.Which() == 1 ? g_set_row.load() >= 0 : ViewShown() != View::kMain);
            why = g_page.TakeWhy();
            g_mouse = g_page.MousePage();
            settings_shown = shown && g_page.Which() == 1;
        }
        if (stick != nullptr) g_model_spin = shown ? static_cast<float>(stick[2]) / 32767.0f : 0.0f;   // (Link's turn)
        if (!shown && stick != nullptr &&
            CoopPauseTab::MenuKeysOn(false, minus_tab, g_page.Typing(), ViewShown() == View::kMenu, mv.typing)) {
            stick[0] = 0, stick[1] = 0, stick[2] = 0, stick[3] = 0;   // (row 297: the - menu's keys have the pad, not the game)
        }
        if (shown && stick != nullptr) {
            stick[0] = 0, stick[2] = 0, stick[3] = 0;   // (only the left stick's up and down: the game's cursor over our rows)
            if (typing || g_cell.load() >= 0 || (g_page.Which() == 1 && g_set_row.load() >= 0) ||
                (ViewShown() == View::kMenu && (g_menu_list.load() || mv.typing))) {
                stick[1] = 0;
            }
        }
        if (!was && shown) {
            g_view_ms = NowMs();
            LOG_INFO(Core, "coop: pause tab: our page shown (A on its System button)");
        }
        if (was && !shown) {
            // (trace: what came with the press that left the page: a tester's page went back by itself as it opened)
            float mx = 0, my = 0;
            bool mleft = false;
            const bool over = ReadCursor(&mx, &my, &mleft);
#ifdef _WIN32
            const bool mright = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0, esc = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
#else
            const bool mright = false, esc = false;
#endif
            LOG_INFO(Core, "coop: pause tab: System back ({}); the pad {:#x}, the mouse {} (left {}, right {}), Esc {}, "
                           "{} ms after the page showed",
                     why, buttons, over ? fmt::format("at ({:.0f}, {:.0f})", mx, my) : std::string("off the game"),
                     mleft ? "down" : "up", mright ? "down" : "up", esc ? "down" : "up", NowMs() - g_page_since_ms);
        }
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
            const bool taken = CoopHookshot::HostMenu().SetPassword(new_password.c_str()) != 0;
            LOG_INFO(Core, "coop: pause tab: a new join password typed: {}", taken ? "handed to the host" : "not taken (see why)");
            if (taken) g_show_password = true;
            g_live_poke = true;
        }
        if (browse_refresh) {
            Act(-1, 0, true);   // (the heading's line: Refresh)
        }
        // (the - menu's page: B back a view, a line picked, co-op's menu's or the Mods tab's own moves)
        const bool minus_mods = minus_tab == static_cast<int>(MinusPage::kMods);
        if (minus_tab >= 0) {
            const View view = ViewShown();
            if (minus_back) SetView(BackOf(view));
            if (minus_page_step != 0 && view == View::kLan) {   // (ZL / ZR: the games list's page before / after)
                const SessionView lan = ViewNow(View::kLan);
                const int pages = CellPages(BrowseListed(lan.s));
                if (pages > 1) {
                    g_cell_page = CoopListPages::Step(lan.s.cell_page, pages, minus_page_step), g_cell = -1;   // (round)
                    g_live_poke = true;
                }
            }
            if (minus_page_step != 0 && (view == View::kPlayers || view == View::kChat)) {   // (ZL / ZR: the chat list's
                const SessionView players = ViewNow(view);                                     // older / newer page)
                if (const int pages = ChatPages(players); pages > 1) {
                    g_chat_page = CoopChatHistory::Step(players.s.chat_page, pages, minus_page_step);
                    g_live_poke = true;
                }
            }
            if (minus_page_step != 0 && (view == View::kMain || view == View::kSession) && ViewNow(view).tally_ok) {
                g_detail_page = CoopListPages::Step(g_detail_page.load(), 2, minus_page_step);   // (ZL / ZR, round)
                g_live_poke = true;
            }
            if (minus_line >= 0 && view == View::kLan && minus_line >= 1) {
                ActCell(minus_line - 1);
            } else if (minus_line >= 0) {
                Act(-1, minus_line);
            }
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
            } else if (view == View::kMenu) {
                moves([&](int event, int arg) { menu_events.push_back({event, arg, 0}); });
                if (minus_list_back) menu_back = true;
            }
            if (minus_moves != 0 || minus_list_back || minus_back || minus_line >= 0) g_live_poke = true;
        }
        if (!minus_mods) FollowMods(false);
        FollowMenu(shown || minus_tab >= 0);
        for (const MenuEvent& e : menu_events) CoopPause::NativeInput(e.event, e.arg, e.arg2);
        for (const std::uint32_t k : menu_keys) CoopPause::Key(k, false);
        for (const std::uint32_t c : menu_chars) CoopPause::Char(c);
        if (menu_back && g_menu_open.load() >= 0) {
            const CoopPauseMenu::Page page = MenuTabPage(g_menu_open.load());
            CoopPause::NativeInput(HOS_COOP_MENU_BACK);
            if (CoopPause::NativePage() != page) {   // (out of the page: open again, the rows have the pad)
                CoopPause::OpenNative(page);
                g_menu_list = false, g_menu_top = 0, g_menu_focus_reset = true;
            }
            g_live_poke = true;
        }
        if (!menu_events.empty() || !menu_keys.empty() || !menu_chars.empty()) g_live_poke = true;
        if (decide && !settings_shown) Act(row, list_line, row_clicked);
        else if (line_clicked >= 0 && !settings_shown) ClickLine(line_clicked);
        if (pick_cell >= 0) ActCell(pick_cell);
        if (set_change >= 0) ChangeSetting(set_change, set_dir);
        // (the stick's up and down bits we added are not the game's: only what it sent, filtered)
        const std::uint64_t to_game = out & (buttons | ~(kPadStickUp | kPadStickDown | kPadStickLeft | kPadStickRight));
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

bool GameMenuUp() noexcept {
    return MenuUpFrom(g_strip_state.load(), g_strip_seen_ms.load(), NowMs(), g_strip_seen_present.load(),
                      CoopFresh::Presents());
}

void SetFreePlay(bool free_play) noexcept {
    g_free_play = free_play;
    g_free_play_ms = NowMs();
    g_free_play_present = CoopFresh::Presents();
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

void ToTitle() noexcept {
    if (g_to_title.load() != 0) return;
    const std::uint64_t now = CoopGameClock::NowMs();
    g_to_title_ms = now, g_to_title_phase_ms = now, g_to_title_held_ms = 0, g_to_title_look_ms = now;
    g_to_title_holding = false;
    g_tap_downs = 0;
    g_to_title = 1;
    LOG_INFO(Core, "coop: pause tab: back to the title: a join with a file loaded (the host's save is loaded there)");
}

bool GoingToTitle() noexcept {
    return g_to_title.load() != 0;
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
                       g_page.Shown() ? 1 : 0, g_page.Which(), g_view.load(), g_page.Typing(), g_cell.load(),
                       g_set_row.load(), g_set_category.load(), menu ? FocusedShownName() : std::string("-"),
                       g_to_title.load(), !g_menu_typing_lines.empty() || g_page.Typing() >= 0 ? 1 : 0, g_online.load() ? 1 : 0,
                       g_test_pouch.load()) + pads + mpart;
}

}  // namespace CoopPauseTab
