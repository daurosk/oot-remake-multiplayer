// SPDX-License-Identifier: GPL-3.0-or-later
// The pause menu's pages of ours (issue 264, piece 4): System's Longshot Settings button (the pack's Pa_Button_05 of
// PaSystemMenu_00, tools/puppet_pack/pause_menu.py), whose A opens Longshot's own menu (player report 261), and the -
// menu's tabs of ours (Multiplayer, Lobby, Mods) with their page. Patch 0030 hands the module every menu screen's update
// (hos_coop_game_screen) and asks it which page the mouse's tab strip counts (hos_coop_game_pause_page). The old pages
// shown in System's place (Pa_Coop_00, Pa_Settings_00) are gone (native-tabs P5b, P5c). Works with co-op idle (solo).
//
// Logic only here (no game reads or calls, no log): Page and Probe, driven by
// tests/hookshot/pause_tab_test.cpp. coop_pause_tab_module.cpp reads the game,
// makes the game's calls and logs.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/host/key_item_tally.hpp"
#include "coop_tab_layout.h"
#include "coop_chat_history.h"
#include "coop_game_clock.h"
#include "coop_menu_state.h"
#include "coop_menu_nav.h"
#include "coop_pause_menu.h"
#include "coop_screen_panes.h"
#include "hos_coop_api.h"

namespace CoopPauseTab {

// What the Session view says when the host ended the session on purpose (RefuseReason::host_ended, defaults-0130):
// its row and header read "Session ended", not "Could not start" (nothing failed to start; lane 2 shot 01:0x 11-30).
inline constexpr const char* kHostEndedSays = "The host ended the session.";
inline constexpr const char* kHostEndedHeader = "Session ended";
// fix-reconnect-loop-breaker-0152: what it says (and the chat) when the tries to join again after a drop all failed;
// its header, and the Join row's text, then and when the link kept dropping (coop::net::kLinkLoopSays).
inline constexpr const char* kGaveUpSays =
    "The connection was lost and could not be made again. Co-op stopped: choose Join again to retry.";
inline constexpr const char* kLinkLostHeader = "Connection lost";
// fix-left-guest-save-words-0153: the last line of every "co-op stopped" note while the game plays on in the co-op
// folder (CoopSave::PlaysCoopSave), and once in the chat: the title does not offer that folder (the next join
// keeps a copy of it for that game's host, never for the own Load list: CoopSave's KeepGroupLocked).
inline constexpr const char* kStillInCoopSave =
    "You are still in your friend's save. For your own saves go to the title screen: what you play here is not in them.";
// guest-leave-to-title-0153: the note and the chat line of a guest's own Leave, which walks to the title by itself.
inline constexpr const char* kLeftToTitle = "Co-op stopped. Back to the title screen and your own saves.";


// The game's screens, by their class's vtable (offsets in main, build e0f3ccfaf50065ae; docs/game-ui.md).
inline constexpr std::uint64_t kPagesVtable = 0x4bebaa8;   // main+: UIPlusMenuScreen (PlusMenu_00, the four pages)
inline constexpr std::uint64_t kStripVtable = 0x4be8aa0;   // main+: UIMenuOverlayScreen (MenuOverlay_00, the tabs)
// Screens that open over the System page or end the game: while one opens, shows or closes, our page is not shown.
inline constexpr std::uint64_t kBlockerVtables[] = {
    0x4befbf8,   // UISystemWindowScreen (the System page's questions)
    0x4bef108,   // UISystemOptionScreen
    0x4bef840,   // UISystemSaveLoadScreen
    0x4beeba0,   // UISystemLoadListScreen
    0x4bef4a0,   // UISystemOverlayScreen (the System page's child windows)
    0x4be91f8,   // MessageDialogScreen
    0x4be3820,   // UIAmiiboWindowScreen
    0x4be7068,   // UIGameOverScreen
};
// Fields read (docs/game-ui.md, "The pause menu"; seen in a run, 2026-11-18):
inline constexpr std::uint64_t kScreenState = 0x1a6;   // u8, every screen: 0, 1 opening, 2 open, 3 closing
inline constexpr std::uint64_t kScreenLayout = 0x28;   // a screen's layout
inline constexpr std::uint64_t kStripTabs = 0x328;     // u32: its Pa_Category_%02d parts (4; 5 with an older pack's tab)
inline constexpr std::uint64_t kStripTabArray = 0x330; // -> its tab objects, one pointer each
inline constexpr std::uint64_t kStripMode = 0x350;     // s32: 1 the Plus menu's tabs, else the Minus menu's
inline constexpr std::uint64_t kStripLit = 0x358;      // s32: the category it lights (0, 3, 4, 5 the Plus pages)
inline constexpr std::uint64_t kMenuManager = 0x4e7cfa8;   // main+: the global holding the menu manager
inline constexpr std::uint64_t kManagerPage = 0x530;   // s32: the Plus menu's current page (a category)
inline constexpr std::uint64_t kManagerAsked = 0x538;  // s32: the page asked for (the step's)
inline constexpr int kSystemPage = 5;                  // the System page's category
inline constexpr int kPlusMode = 1;
inline constexpr int kMapCategory = 2;   // the - menu's Map page's category (its last tab: Key Items, Threads, Map)
// The - menu's tabs of ours (0.11.9, the owner: Multiplayer, Lobby and Mods are tabs right of Map), in order.
inline constexpr int kMinusTabs = 3;
// (the owner, 0.11.9: Character Select's Characters, then Multiplayer, Lobby (the online Find / Host / Join) and Mods)
inline constexpr const char* kMinusTabNames[kMinusTabs] = {"Multiplayer", "Lobby", "Mods"};
inline constexpr int kRows = 5;                        // the page's buttons (Pa_Button_00..04), System's too
// The buttons of the pages made of System's layout with the pack's Longshot Settings button (Pa_Button_05: System's
// last button, and Longshot Settings' sixth category row).
inline constexpr int kButtonRows = 6;
// The game's functions (main+), as its own code calls them:
inline constexpr std::uint64_t kFindPane = 0x76e2b0;   // (layout, "name") -> pane, or 0 (coop_map_page.h's)
inline constexpr std::uint64_t kPaneTable = 0x43c040;  // (layout + 0x40) -> its pane table (kFindPane's first call)
inline constexpr std::uint64_t kPaneByName = 0x43e300; // (table, "name") -> the pane, a part's own (kFindPane gives
                                                       //  a part's inner root instead)
inline constexpr std::uint64_t kSetVisible = 0x20aea0; // (pane, visible): pane +0xa8 bit 0 (as f_802edef0 hides a tab)
// A layout's animation by name or by a path through its parts ("Pa_A/Pa_B/Select": main+0x43c4a0 walks the parts by
// '/', read from main 2026-11-21), stopped at a frame: the title's BtnNum way (coop_title.cpp, run in the game).
inline constexpr std::uint64_t kAnimFind = 0x43d870;      // (layout, "name or path") -> the animation, 0 none
inline constexpr std::uint64_t kAnimPlayer = 0x20;        // an animation's player
inline constexpr std::uint64_t kAnimLastFrame = 0x2d1340; // (player) -> s32: its last frame
inline constexpr std::uint64_t kAnimStopAt = 0x2d2d90;    // (animation, s0 frame): stopped at that frame
inline constexpr std::uint64_t kTabFill = 0xa6ab50;    // (tab, category, enabled): its text and Plus/Minus look
inline constexpr std::uint64_t kTabLight = 0x2ccf60;   // (tab, lit, instant): its CurrentIn / CurrentOut
inline constexpr std::uint64_t kPaneAlpha = 0x2d8ac0;  // (pane, s0 alpha 0..1): a pane's own alpha (+0x74), marked dirty
// A pane's own place's height (+0x70, its x at +0x6c), its place on the screen (+0x4c, +0x50) and its alpha with its
// parents' (+0x78), as read in a run (2026-11-19: the strip's fourth tab and our fifth through the strip's opening).
inline constexpr std::uint64_t kPaneOwnY = 0x70, kPaneScreenX = 0x4c, kPaneScreenY = 0x50, kPaneScreenAlpha = 0x78;
// A null or text pane's second alpha block (+0xb0: its marks at +0, its own alpha at +0x74, so +0x124): the one the
// strip's "text in" animation fades, from 0 to 1 in about 250 ms as the strip opens (seen in a run, 2026-11-19, on the
// fourth tab's N_MenuChangeTextIn_00). kPaneAlpha takes it as its pane.
inline constexpr std::uint64_t kTextAlphaBlock = 0xb0, kTextAlpha = 0xb0 + 0x74;
// fix-ootrr-menu-3: how long after the strip is open (state 2) its names may still be fading in; a name of the game's
// below full alpha later than this was never faded in and is shown by us (NameStuck).
inline constexpr std::uint64_t kNameFadeMs = 600;
// Whether a game tab's name must be shown by us: the strip open for `open_ms` and one of its two alphas (its own, its
// "text in" fade's) still below 1. An alpha that cannot be read (not finite, below 0 or above 1) is left alone.
bool NameStuck(int strip_state, std::uint64_t open_ms, float own, float text);
inline constexpr float kFollowMost = 200.0f;   // the most our tab is moved from its own place to follow the fourth
// (pane): the pane's place marked changed (bit 0x40 of its first word) and its matrices made again, as the game's own
// place setter (main+0x20a3e0: (pane, x, y, z)) ends for a part after storing x and y at +0x6c; nothing for a pane whose
// +0xa8 lacks bit 20. Read from main, 2026-11-19: a place written without it stays where it was drawn.
inline constexpr std::uint64_t kPaneMoved = 0x152af50;
inline constexpr std::uint64_t kTabOpen = 0x208350;    // (tab, 0): the tab's part opened and shown, as the game's fill
                                                       //  ends for each of its tabs (else no text shows)
// (screen, const char* name), nothing back (row 424: it is void; CoopModScreens::PlaySound asks the user's search
// first). A screen's own menu sound by name, as the game's screens start theirs:
// xlink2's searchAndEmit (main+0x43e400, "searchAndEmit(%s)") on the screen's xlink user ([screen+0x198]+8). Seen in
// a run, 2026-11-19: the strip starts "mc_TabToRight" / "mc_TabToLeft" when L and R change its tab, the pages
// "button_on" at a cursor step and "button_decide" at a choice.
inline constexpr std::uint64_t kScreenSound = 0x43e400;
inline constexpr std::uint64_t kMsgRefInit = 0xa66f70; // (ref): {0, 0, -1}, 24 bytes (coop_title.cpp's)
inline constexpr std::uint64_t kMsgRefSet = 0xa6afe0;  // (ref, &"LayoutMsg/...", &"label", 1)
inline constexpr std::uint64_t kPaneText = 0xa67d30;   // (layout, "part/T_Text_00", ref, 1, 0)
// (path "Part/Part/Pane", layout, &layout out) -> the pane's name in the last part's layout (written to out): the game's
// path lookup, the one kPaneText starts with (main+0x43c4a0, read from main 2026-11-19).
inline constexpr std::uint64_t kPathFind = 0x43c4a0;
// (text pane, &{text, length, attributes}, 0): the pane's text, as kPaneText sets each pane it matches
// (main+0x439520): the text and length to its text box's set-string, which keeps them (a pointer and a length, not a
// copy: seen in a run, 2026-11-19); the attributes kept at +0x10.
inline constexpr std::uint64_t kPaneSetMsg = 0x439520;
inline constexpr std::uint32_t kTextPaneKind = 2;   // a pane's kind (+0xa8 bits 22..25): a text box

// Switch pad bits (nn::hid::NpadButton), as hos_coop_pad gets them.
inline constexpr std::uint64_t kPadA = 1ull << 0, kPadB = 1ull << 1, kPadL = 1ull << 6, kPadR = 1ull << 7,
                               kPadZL = 1ull << 8, kPadZR = 1ull << 9, kPadPlus = 1ull << 10, kPadMinus = 1ull << 11,
                               kPadUp = 1ull << 13, kPadDown = 1ull << 15, kPadStickUp = 1ull << 17,
                               kPadStickDown = 1ull << 19;
// A text field's own buttons (nn::hid's NpadButton bits: X, Y, the d-pad's left and right, the left stick's left and
// right), taken from the game while the field is typed into.
inline constexpr std::uint64_t kPadX = 1ull << 2, kPadY = 1ull << 3, kPadLeft = 1ull << 12, kPadRight = 1ull << 14,
                               kPadStickLeft = 1ull << 16, kPadStickRight = 1ull << 18;
// What the game still gets of a press the module takes on the - page: closing the menu, the Minus menu, and up and
// down. Left and right are not passed (past the page's edge they would step the menu).
inline constexpr std::uint64_t kPadPassed = kPadB | kPadPlus | kPadMinus | kPadUp | kPadDown | kPadStickUp | kPadStickDown;

enum class Kind { kOther, kPages, kStrip, kBlocker };
Kind KindOf(std::uint64_t vtable_offset);

// What one update of a screen shows (read by the module from the game).
struct Facts {
    Kind kind = Kind::kOther;
    std::uint64_t screen = 0;
    std::uint64_t layout = 0;          // the screen's layout (+0x28): a new one is a new screen, as a new address is
    int state = 0;
    int tabs = 0, mode = 0, lit = 0;   // the strip's
    int page = -1, asked = -1;         // the pages' (the menu manager's)
};

// A text field on the page's rows. The game has no text entry or keyboard of its own (docs/game-ui.md), so a pad types
// by cycling the letter under the cursor (Up, Down), moving along the text (Left, Right) and deleting (Y); a keyboard
// types into it (its characters, Backspace, Delete, the arrows). A room name: letters, digits, - and _ (the relay
// takes them in any case), 3 to 24. A join password: any printable character but a space, at most 128.
class TextField {
public:
    enum class Kind { kRoom, kPassword, kPort, kAddress };   // (kPort: digits; kAddress: a relay's host[:port])
    explicit TextField(Kind kind) : kind_(kind) {}
    Kind kind() const { return kind_; }
    const std::string& text() const { return text_; }
    std::size_t cursor() const { return cursor_; }
    std::size_t Max() const { return kind_ == Kind::kRoom ? 24 : kind_ == Kind::kPort ? 5 : kind_ == Kind::kAddress ? 64 : 128; }
    // A room name the relay takes (3 or more of its letters); a password: any, none included.
    bool Ready() const { return kind_ == Kind::kRoom ? text_.size() >= 3 : true; }
    // A port typed: 1 to 65535, else 0.
    int PortValue() const;
    bool Allowed(char c) const;
    // The letters a pad cycles through, in order.
    const std::string& Letters() const;
    void Cycle(int dir);      // +1 Up, -1 Down: the letter at the cursor (after the last: a new one, the first letter)
    void Move(int dir);       // -1 Left, +1 Right: within the text, and one past its end while it can still grow
    void Delete();            // the letter at the cursor (past the end: the last one)
    void Backspace();         // the letter before the cursor
    bool Type(std::uint32_t cp);   // a typed character at the cursor (a room name lower-cased): true when taken
    void Clear() { text_.clear(), cursor_ = 0; }
    void Set(std::string text) { text_ = std::move(text), cursor_ = text_.size(); }   // (Cancel: as it was)
    // What its row shows after its label: the text, the letter at the cursor in brackets while it is typed into; a
    // password as * but for that letter. At most `room` bytes, scrolled to keep the cursor in view.
    std::string Shown(bool typing, std::size_t room) const;

private:
    Kind kind_;
    std::string text_;
    std::size_t cursor_ = 0;
};

// The page: when it shows, and what the module does to the game on each screen's update.
// One caller at a time (the module's lock): screen updates on the game's threads, the pad on its input thread.
class Page {
public:
    // What to do to the game at this screen's update (on its thread, with its ctx).
    struct Do {
        // The - menu's tabs of ours (kMinusTabNames, after Map): shown while the - menu's strip is open, which one
        // lit (-1 none: the game's Map, or its other pages), filled once per opening; slide +1 / -1 as R / L moved.
        bool set_minus = false;
        bool minus_shown = false, fill_minus = false;
        int minus_lit = -1, minus_slide = 0;
        bool any() const { return set_minus; }
    };
    Do OnScreen(const Facts& f, std::uint64_t now_ms);
    // Player 1's pad before the game gets it: the buttons the game gets.
    std::uint64_t OnPad(std::uint64_t buttons, std::uint64_t now_ms);

    // Which opening of a pages or strip screen this update is (OnScreen calls it too): a new number (never 0) for a new
    // screen object, a new layout, or the screen opening again (its state 1 after another); the same while it stays.
    // What was looked up or set in the game for an earlier number is stale (a menu reopened at the same address).
    std::uint64_t Track(const Facts& f);
    // Whether System's button of ours can be used at all (the module: System's page found as a part, its button, and the
    // game's calls there). Not usable: A stays System's and MousePage says -2.
    void SetUsable(bool usable) { usable_ = usable; }
    bool Usable() const { return usable_; }
    // The Longshot Settings button can be used too (the module: the button found, and Longshot's menu can be opened).
    void SetSettingsUsable(bool usable) { settings_ok_ = usable; }
    bool SettingsUsable() const { return settings_ok_; }
    // Player report 261: the Longshot Settings button opens Longshot's OWN menu (its F1 / Insert menu: every row, its tabs
    // and helps). On (the module can open that menu on this platform): TakeOpenLongshotMenu says once that the module
    // opens Longshot's menu now. Off (no way to open it here): the button is not offered at all (SettingsUsable false).
    void SetLongshotMenu(bool can_open) { longshot_menu_ = can_open; }
    bool LongshotMenu() const { return longshot_menu_; }
    bool TakeOpenLongshotMenu() { return std::exchange(open_longshot_, false); }
    // Whether the game's cursor is on System's Longshot Settings button now (the module reads it while A is held): 1 it
    // is (Pa_Button_05), -1 not. Its A opens Longshot's menu.
    void SetSystemButton(int which) { system_button_ = which; }
    // hos_coop_game_pause_page: -1 while our pages can be used (they are in System's place: the mouse's tabs are the
    // game's four, System's page the one shown), -2 while they cannot.
    int MousePage() const { return !usable_ ? -2 : -1; }

    // An A on System's button of ours came while Longshot's menu could not open (kept from the game): once.
    bool TakeRefusedA() { const bool r = refused_a_; refused_a_ = false; return r; }

    // The menu sound the module starts at the pages' next update (A on System's button of ours):
    // the game does not start them, the module took the press. nullptr when none.
    const char* TakePagesSound();
    void Sound(const char* name) { pages_sound_ = name; }   // a menu sound for the module's own move (the cells)
    // The tab sound the module starts at the strip's next update (R onto a - tab of ours, L off it: the game's own
    // mc_TabToRight / mc_TabToLeft, which its graph plays on MenuOverlay_00 for its own tabs). nullptr when none.
    const char* TakeStripSound() { return std::exchange(strip_sound_, nullptr); }
    // A sound taken whose game call could not be made (nothing played): back in its queue for the next update that
    // can call, unless a newer press queued one since (that one plays; never both, never twice).
    void KeepPagesSound(const char* name) { if (pages_sound_ == nullptr) pages_sound_ = name; }
    void KeepStripSound(const char* name) { if (strip_sound_ == nullptr) strip_sound_ = name; }

    // The - menu's tabs (0.11.9): usable once the module found the pack's three tabs in the strip
    // (SetMinusTabsUsable). R on Map (the - menu's last page, open and still) goes to the first of ours, R and L step
    // among them, L on the first goes back to Map; each with the game's own tab sound. While one shows, the pad is its
    // page's but B, + and - (the game's: the menu closes or changes, which also leaves ours). Which screen draws these
    // tabs' pages is what the R1 probe answers (reports/ui-tabs-0119.md); until then the module keeps them off unless
    // COOP_TEST_MINUS_TABS=1.
    void SetMinusTabsUsable(bool usable) { minus_ok_ = usable; }
    // Native mode (tabs-overhaul-01110 step 2): ours have their own screen, CoopMenu_00, which the game's Map sequence
    // (the pack's Map.module) opens on the Map's R or ZR and closes on L from our first tab. Those presses are then the
    // game's as well as ours (no swallow, no strip sound: the sequence plays mc_TabToRight / mc_TabToLeft); R and ZR
    // inside ours and L on Lobby or Mods stay ours (kept from the game). Off: the strip's own page (Character Select's
    // Map.module, or an older pack), every press of ours kept from the game as before.
    void SetMinusNative(bool native) { minus_native_ = native; }
    bool MinusNative() const { return minus_native_; }
    // Back on the Map at once, no slide (the module: CoopMenu_00 never opened after R, e.g. another mod's Map.module).
    void MinusToMap() {
        if (minus_tab_ < 0) return;
        minus_tab_ = -1, minus_slide_ = 0;
        MinusTabMoved();
    }
    // Ours shown now: 0 Multiplayer, 1 Lobby, 2 Mods; -1 none.
    int MinusTab() const { return minus_tab_; }
    int StripLit() const { return strip_.lit; }
    bool StripUp() const { return strip_.state == 1 || strip_.state == 2; }
    bool MinusStripOpen() const { return StripUp() && strip_.mode != kPlusMode; }   // (the - menu is the open screen)
    // Our tab's own page (the pack's Pa_CoopMinus_00, the System page's buttons): which of its rows show (bit r: row r,
    // has words: the tree's or the Lobby's buttons), set by the module for the tab lit. Up and down move the cursor among the rows shown
    // (the game's button_on), A picks the row under it (button_decide): TakeMinusDecide says which, once.
    void SetMinusRows(std::uint32_t shown);
    int MinusRow() const { return minus_row_; }
    int TakeMinusDecide() { return std::exchange(minus_decide_, -1); }
    // The page (0.11.9, the owner: one home, everything on the - menu; G3b: the tab's rows are its own pages, no
    // views). The page has two places for the pad: its rows on the left, and the list on the right (SetMinusLines: which of its lines can be picked, bit k:
    // line k). Right on the rows goes into the list when it has a line to pick; up and down move there, A picks the
    // line (TakeMinusLineDecide), Left or B back to the rows. A list of co-op's menu's own page (Co-op settings, Mods:
    // SetMinusLines' raw) takes the pad's moves as that menu's own events instead (TakeMinusMoves: up, down, left, right,
    // A as kMinusMove*), B back to the rows with that menu's Back (TakeMinusListBack). B on the tab's own rows is the
    // game's (the menu closes). L and R change the tab from anywhere (MinusTabChanged).
    void SetMinusLines(std::uint32_t pickable, bool raw);
    // A tab with no rows of its own (Mods: its list is the page) has the list always; B there is the list's Back while
    // it has somewhere to go back to (SetMinusRawBack: a mod's page), else the game's (the menu closes).
    void SetMinusRawBack(bool can) { minus_raw_back_ = can; }
    // Co-op's menu's own page on the - page (raw): whether its selection can go up or down without going round. A held
    // Up or Down repeats only while it can (coop_menu_nav.h: a list goes round on a fresh press only); unknown (the
    // Mods tab's page): false, no repeat.
    void SetMinusRawEnds(bool can_up, bool can_down) { minus_raw_up_ = can_up, minus_raw_down_ = can_down; }
    // design-menu-ux G3a (the Multiplayer tab's tree, 3.2): B in co-op's menu's own page keeps the list (the module
    // sends the menu its Back and gives the pad to the rows only once the menu is on its first page again:
    // MinusLeaveList), so B goes exactly one page back. Off: B gives the pad to the rows at once, as before.
    void SetMinusRawBackKeeps(bool keeps) { minus_raw_back_keeps_ = keeps; }
    // The rows have the pad again (the module: the tree's menu is back on its first page, or Left left the list).
    void MinusLeaveList() { minus_list_ = false, minus_moves_ = 0; }
    // Another tab of ours shown as R / L would (the module: Your game's Players row opens the Lobby tab, G3a), with
    // the tab sound; nothing when no tab of ours shows or it is that one.
    void MinusShowTab(int tab);
    bool MinusInList() const { return minus_list_; }
    // Another view shows (the module saw it change): the rows' cursor on `row` (a view's own: Co-op settings' page
    // chosen), the list without the pad. MinusEnterList: the list has the pad (A on a Co-op settings row), when it
    // has a line.
    void MinusViewChanged(int row);
    void MinusEnterList();
    int MinusLine() const { return minus_line_; }
    int TakeMinusLineDecide() { return std::exchange(minus_line_decide_, -1); }
    bool TakeMinusListBack() { return std::exchange(minus_list_back_, false); }
    static constexpr std::uint32_t kMinusMoveUp = 1, kMinusMoveDown = 2, kMinusMoveLeft = 4, kMinusMoveRight = 8,
                                   kMinusMoveA = 16;
    std::uint32_t TakeMinusMoves() { return std::exchange(minus_moves_, 0u); }
    // The tab lit changed (or the - menu closed) since the last call: the module's view back to the tab's rows.
    bool MinusTabChanged() { return std::exchange(minus_tab_changed_, false); }
    // ZL / ZR on our page (not typing, not co-op's menu's own page): the list's page before / after (-1 / +1), once:
    // the games list pages by its 6 games so nothing is ever below a scroll (tabs-overhaul-01110). 0 none.
    int TakeMinusPageStep() { return std::exchange(minus_page_step_, 0); }
    // The list shown now has more than one page (the module: Lobby > Find with more games than fit). Only then does
    // ZL / ZR click (button_on); elsewhere they are still kept from the game (Map.module's ZL is Threads of Time).
    void SetMinusPageable(bool can) { minus_pageable_ = can; }

    // The Join view's two fields (the room name, the join password) and which one is typed into (-1: none). While one
    // is, the pad's buttons are all the page's (none reach System) and the keyboard's keys are the field's (Key, Char).
    // The fields: 0 the room name, 1 the join password (Join view, a game's view), 2 the host's new join password,
    // 3 the port when hosting (the details' Router line), 4 the relay's address (the browser's online list), 5 the
    // browser's search, 6 this game's room name when it hosts (the main view's details).
    static constexpr int kFields = 7;
    TextField& Field(int which) {
        return which == 6 ? room_name_ : which == 5 ? search_ : which == 4 ? relay_ : which == 3 ? port_ : which == 2 ? new_password_ : which == 1 ? password_ : room_;
    }
    const TextField& Field(int which) const {
        return which == 6 ? room_name_ : which == 5 ? search_ : which == 4 ? relay_ : which == 3 ? port_ : which == 2 ? new_password_ : which == 1 ? password_ : room_;
    }
    // Typing into a field turns the list on the right into its letter rows (TypingLines: the game's own Options rows,
    // the game has no keyboard of its own; CoopMenuNav::KeyRows): Up and Down pick a row, Left and Right the letter in
    // it, A types it, Y deletes, X switches capitals (a password), + is OK, B is Cancel, L and R move in the text.
    void StartTyping(int which);
    int Typing() const { return typing_; }
    // A letter row pressed some other way (the mouse's click on it): that row picked, A on it (its letter typed).
    void PressKey(int row);
    // native-tabs P5 (A10): the mouse over a letter row picks it (no letter typed; a click is PressKey). Out of range or
    // not typing: nothing.
    void HoverKey(int row);
    int TypingKey() const { return key_; }        // the letter row picked (TypingRows().rows)
    std::size_t TypingColumn() const { return letter_; }   // the letter picked in it
    bool TypingCaps() const { return caps_; }     // X: capitals on
    char TypingLetter() const;                    // the letter A types
    const CoopMenuNav::KeyRows& TypingRows() const { return rows_; }   // the field's letter rows (empty: not typing)
    // A field typed into ended with OK (or Enter, or +) since the last call: which (-1 none). Cancel (Esc) puts the
    // field back as it was and says none.
    int TakeTyped() { return std::exchange(typed_, -1); }
    bool Key(std::uint32_t vk, bool repeat);   // a Windows virtual-key code while typing: true when the field took it
    bool Char(std::uint32_t cp);               // a typed character while typing

private:
    void TypingPad(std::uint64_t down, std::uint64_t held, std::uint64_t now_ms);
    TextField room_{TextField::Kind::kRoom}, password_{TextField::Kind::kPassword},
        new_password_{TextField::Kind::kPassword}, port_{TextField::Kind::kPort}, relay_{TextField::Kind::kAddress},
        search_{TextField::Kind::kRoom}, room_name_{TextField::Kind::kRoom};
    int typing_ = -1, typed_ = -1;
    int key_ = 0;                // the letter row picked while typing
    std::size_t letter_ = 0;     // the letter picked in that row
    bool caps_ = false;          // X: capitals (a password starts with them: a host's codes are capitals)
    CoopMenuNav::KeyRows rows_;  // the field's letter rows (CoopMenuNav::MakeKeyRows of its Letters())
    std::string typing_was_;   // (the field before typing: Cancel puts it back)
    void EndTyping(bool ok);
    CoopMenuNav::Repeat typing_repeat_;   // the typing keys' held directions (TypingPad, coop_menu_nav.h)
    CoopMenuNav::Repeat minus_repeat_;   // the - page's rows and list: a held Up or Down moves again (coop_menu_nav.h)
    std::uint64_t pad_ms_ = 0, typing_from_ms_ = 0;   // (the last pad read; when typing began: its first A is not a key's)   // a held direction: when it went down, its last step

    bool CanShow(std::uint64_t now_ms) const;
    bool CanStay(std::uint64_t now_ms) const;
    void AfterStall(std::uint64_t now_ms);   // the screens' times moved on by a whole-game stall's gap

    Facts pages_, strip_;
    std::uint64_t pages_ms_ = 0, strip_ms_ = 0, blocked_until_ms_ = 0;
    std::uint64_t pad_last_ = 0;
    std::uint64_t call_ms_ = 0;  // the last call of any kind (pad or screen): one later than kStaleMs is the whole
                                 // game stalled (AfterStall)
    std::uint64_t swallow_ = 0;   // buttons the module took, kept from the game until let go
    // rca-mp-tab-after-host-left-0144: the R / ZR that opened ours in native mode stays the game's while held (the Map
    // sequence's step that opens CoopMenu_00 may look at a later pad read of the frame); dropped when let go (OnPad)
    std::uint64_t minus_pass_ = 0;
    bool refused_a_ = false;
    bool minus_ok_ = false;    // SetMinusTabsUsable
    bool minus_native_ = false;   // SetMinusNative
    int minus_tab_ = -1;       // MinusTab
    int minus_set_ = -2;       // the - tabs' state last set (Do::set_minus): -2 none, -1 shown none lit, else lit
    int minus_slide_ = 0;
    std::uint64_t minus_gen_ = 0;   // the strip opening whose - tabs were filled
    int minus_row_ = 0;             // MinusRow
    std::array<int, kMinusTabs> minus_row_kept_{};   // each of our tabs' row when it was left (MinusTabMoved)
    int minus_row_tab_ = -1;                         // the tab minus_row_ is for
    int minus_decide_ = -1;         // TakeMinusDecide
    std::uint32_t minus_rows_ = 0;  // SetMinusRows
    bool minus_list_ = false;           // MinusInList
    bool minus_raw_ = false;            // SetMinusLines' raw
    bool minus_raw_back_ = false;       // SetMinusRawBack
    bool minus_raw_up_ = false, minus_raw_down_ = false;   // SetMinusRawEnds
    bool minus_raw_back_keeps_ = false;                    // SetMinusRawBackKeeps
    std::uint64_t minus_repeated_ = 0;   // this read's held Up / Down repeats (not presses): OnPad
    int minus_line_ = -1;               // MinusLine
    std::uint32_t minus_lines_ = 0;     // SetMinusLines' pickable
    int minus_line_decide_ = -1;        // TakeMinusLineDecide
    bool minus_list_back_ = false;
    std::uint32_t minus_moves_ = 0;     // TakeMinusMoves
    bool minus_tab_changed_ = false;    // MinusTabChanged
    int minus_page_step_ = 0;           // TakeMinusPageStep
    bool minus_pageable_ = false;       // SetMinusPageable
    void MinusLineStep(int dir);
    void MinusTabMoved();
    void MinusStep(int dir);
    bool CanMinus(std::uint64_t now_ms) const;
    std::uint64_t MinusPad(std::uint64_t buttons, std::uint64_t down);
    const char* strip_sound_ = nullptr;
    bool settings_ok_ = false;
    bool longshot_menu_ = false, open_longshot_ = false;   // SetLongshotMenu, TakeOpenLongshotMenu
    int system_button_ = -1;
    const char* pages_sound_ = nullptr;
    bool usable_ = false;
    // What is set in the game, per opening of a screen object (Track; -1: not yet).
    struct Seen {
        std::uint64_t screen = 0, layout = 0, gen = 0;
        int state = -1;
    };
    Seen pages_seen_, strip_seen_;
    std::uint64_t next_gen_ = 0;
};

// The + page's rows (Pa_Button_00..04): its main entries; G3b: the - menu's Multiplayer tab (co-op's menu's tree)
// and Lobby tab are co-op's home, the old views (Session, Players, Let in, Join, Find a game, ...) are gone.
// The game has no text entry or keyboard of its own (docs/game-ui.md, "Frames for a text field"), so a code is pasted.
// The main view's five entries (0.11.9, the owner: "clean, user friendly"): each always says what it opens and always
// opens it (no row that does nothing); what co-op does now is on the list on the right (DetailLines).
enum Row { kRowFind = 0, kRowHost = 1, kRowJoin = 2, kRowPlayers = 3, kRowSettings = 4 };
enum class RowAction {
    kNone,
    kOpenMain,    // co-op's menu, its main page: what co-op does now, Host and Join, Stop and Leave
    kCopyCode,    // the room name (or join code, or invite code) to the clipboard; the row says what was copied
    kAllow,       // the Lobby's /allow: the oldest player who asks to join is let in (its line says who, or nobody)
    kHost,        // host at once, with the kit's settings (its room name, relay, port, approval); refused or failed:
                  // co-op's main page, which says why
    kPasteAnswer,    // the host: a friend's answer code from the clipboard (co-op's menu's Paste answer), its main page
    kCopyAnswer,     // a guest the host could not reach: its answer code to the clipboard (Copy answer), on the row
    kBack,           // back to the five rows (B does the same)
    kDeny,           // the Lobby's /deny: the oldest player who asks is refused
    kJoinPaste,      // join with the code (or address line) on the clipboard, as co-op's menu's Join page
    kRejoin,         // join the last game again (its code kept in coop.ini), as the Join page's "Join <host> again"
    kCopyLan,        // the host's same-network join line to the clipboard (the menu's Same network row)
    kCopyVpn,        // the host's VPN join line to the clipboard (the menu's VPN row)
    kMorePlayers,    // the Players view's next page of players
    kHostControls,   // the host's controls for that player: mutes for everyone, Kick, Ban
    kTeleport,       // /teleport to that player, as the Lobby tab's
    kOwnVoice,       // our own mute of their voice, on or off (only in this game)
    kOwnChat,        // our own mute of their chat
    kHostVoice,      // the host: their voice muted for everyone, on or off (the Lobby's server action)
    kHostChat,       // the host: their chat muted for everyone
    kTypeRoom,       // the Join view: type the room name on the row (A or B ends it)
    kTypePassword,   // the Join view: type the join password on the row
    kJoinRoom,       // the Join view: join that room on the kit's relay, with that password
    kJoinLan,        // that game on this network: its join password typed on a row, then Join this game
    kJoinLanGame,    // the game's view: join it at its address and port, with the password typed
    kMoreLan,        // the next page of games on this network
    kAutoRejoin,     // auto-rejoin on or off (coop_auto_rejoin.h; saved at once)
    kShowPassword,   // the host's Join password view: its join password shown on the details list, or hidden again
                     // (only on A: friends who found the game on this network type it)
    kChangePassword, // the Join password view: a new one typed with the typing keys, then the session's from then on
    kChangePort,     // the details' Router line: the port when hosting typed with the typing keys, hosting again on it
    kTypeRelay,      // the browser's online list with no relay: the relay's address typed with the typing keys, saved
                     // (players who join after need it; players in stay in)
    kTypeSearch,     // the browser's online list's heading: words typed with the typing keys, the rooms that hold them listed
    // The game browser: the games in the cells on the right, the list chosen on the rows (now the tree's Join a game page).
    kBrowseLan,      // the cells list the games on this network
    kBrowseOnline,   // the cells list the relay's public rooms (coop_room_list.h)
    kBrowsePage,     // the cells' next page
    kBrowseRefresh,  // the list asked again (this network's games forgotten; the relay asked at once)
    kListRoom,       // this game's room on the relay's public list when it hosts, on or off (coop-options.ini
                     // list_room; saved at once)
    kBrowseList,     // the browser's list: the relay's public rooms or this network's games, the other one
    kBrowseFilter,   // the browser's filter, the next one (CoopBrowse: all, open, this version)
    kBrowseSort,     // the browser's order, the next one (CoopBrowse: most players, fewest, name)
    kTypeRoomName,   // this game's room name when it hosts (coop-options.ini relay_room), typed with the typing keys, saved
    kMenuTab,        // that view's row: its page on the list, and the list has the pad
    kChatPage,       // the Players view's chat list (row 282): its heading's A or click, the page of older lines (round;
                     // ZL and ZR turn it either way, coop_chat_history.h)
};
// The Players page's Chat row (row 340, a session): three players a page then (PlayerSlots).
inline constexpr int kPlayersRowChat = 3;
// Settings and look's pages by their row (kMenuTabNames): the Co-op settings row and Host settings open kTabSettings
// (Customize Link is System's own button, kTabCustomize); Local co-op's row shows only when its page is open (its home
// is the Multiplayer tab's row: one home).
inline constexpr int kTabCustomize = 0, kTabSettings = 1, kTabLocal = 3;
// proto::lobby_mute's bits (CoopLobby's kVoice, kChat; the module checks they match).
inline constexpr std::uint8_t kMuteVoice = 1u << 0, kMuteChat = 1u << 1;
// What co-op is doing, as the rows need it.
struct Session {
    bool hosting = false;   // this game hosts (its server listens)
    bool in_one = false;    // in a session, hosted or joined (or starting one)
    bool code = false;      // hosting, and a room name or a join code is there to give
    bool invite = false;    // hosting with an invite code (no relay room): a friend may send back an answer code
    bool asking = false;    // hosting, and somebody asks to join
    bool wait_host = false; // joining, and the host must take this game's answer code first
    bool by_launcher = false;   // co-op came with the game's start (Host.bat, Join.bat, coop.ini): not started or
                                // stopped here; Session and Leave open co-op's main page, whose help says why
    bool failed = false;    // the last Host or Join did not work (co-op's main page says why)
    bool rejoin = false;    // a last game's code is kept (coop.ini last_invite): the Join view's "Join <host> again"
    bool room_ready = false;    // the Join view's room name is long enough to join (TextField::Ready)
    bool auto_rejoin = false;   // auto-rejoin is on
    bool rejoining = false;     // a dropped connection is tried again now (auto-rejoin, or reconnect alone)
    bool list_room = false;     // hosting lists this game's room on the relay's public list
    bool lan_password = false;  // a game's view: a join password is typed (none: the same network's way in)
    bool has_password = false;  // hosting, and the session's join password is known (the status)
    bool password_shown = false;   // the host's Session view shows it now (its rows' A hides it again)
    bool can_resync = false;    // a guest whose game can take the host's save again (CoopSave::CanResync)
    bool menu_list = false;     // Settings and look: its list (co-op's menu's rows) has the pad
    int listed = 0;         // the Players view: how many players it lists
    int self = -1;          // the Players view: our own place in its list (-1 not listed): no view of our own
    int page = 0;           // the Players view: its page (PlayerIndex)
    // the Players / Chat view's chat list: the place read (rows back from the newest, CoopChatHistory::Place), the
    // rows it shows (7, 6 on a pack with 7 list panes) and the seen mark its "New" row follows (CoopChatHistory::NewMark)
    CoopChatHistory::Place chat_place{};
    int chat_rows = 7;
    std::uint64_t chat_seen_ms = ~std::uint64_t{0};
    int player = 0;         // a player's view: 0 that player left, 1 it is us, 2 another player
};
// The Players view: which player (an index of the list) a row shows on a page, or -1. Up to `slots` fit (rows
// 0..slots-1); more: slots-1 a page and row slots-1 turns the page ("More players"). The game browser keeps four slots;
// the Players view in a session three (PlayerSlots: its row 3 is Chat, row 340).
int PlayerIndex(int listed, int page, int row, int slots = kRows - 1);
int PlayerPages(int listed, int slots = kRows - 1);
int PlayerSlots(const Session& s);
// The row of ours a focused button of the pages screen lies under: System's Pa_Button_00..04 (by the name the focus
// manager's walk gives, CoopModScreens::ButtonName), and the Longshot Settings button (Pa_Button_05: 5); -1 for any
// other.
int RowOfButton(const std::string& name);

// --- The mouse ---
// A client pixel in the layout's units: the game's 3840 x 2160 picture fit in a w x h client area about its centre,
// y up (as Longshot's mouse takes it).
std::pair<float, float> LayoutPoint(int px, int py, int w, int h);
// --- The pages' slide ---
// The game slides its pages a page's width apart (N_MenuChange_01's 4280) when L or R changes the page: measured in a
// run (2026-11-19, the strip's own x each update from Items to System), 4280 in about 430 ms, a fast ease-out with no
// fade: 18% at the first update, half by 65 ms, 92% by 250 ms. The module moves the - menu's page the same way.
inline constexpr float kPageWidth = 4280.0f;
inline constexpr std::uint64_t kSlideMs = 433;
// How far a slide is (0 to 1) `ms` after it began: the game's measured curve, between its samples a straight line.
float SlideProgress(std::uint64_t ms);
// The - menu's slide (tabs-overhaul-01110 (b)): from the Map (-1) to our tab `to` (0..kMinusTabs-1), back, or between
// two of ours, at progress p (SlideProgress): the x offsets of our page (Pa_CoopMinus_00) and of the Map's content,
// added to their own places, a page's width apart as the game's + pages slide. Between ours the Map stays hidden (its
// offset a page off to the left); from == to: none.
struct MinusSlideOffsets {
    float page = 0.0f, map = 0.0f;
};
MinusSlideOffsets MinusSlideAt(int from, int to, float p);

// What the rows say, in the game's own text panes (the module writes them through the pack's placeholder messages,
// Coop_Live_NN, in LayoutMsg/PlusMenu_00): the session's state on the rows themselves.
// A row of a list (ListLines): its left text and its right one; both "" for a row not shown.
struct ListLine {
    std::string name, value;   // the row's left text and its right one; both "" for a row not shown
    RowAction act = RowAction::kNone;   // an A on this line of the details (their Auto-rejoin), else nothing
    bool arrows = false;       // its value between the Options row's own arrows (N_Content_00): Left and Right change it
    // The name / the value is shown as it is: a player's, a room's or a mod's own text, or words already in the player's
    // language (never looked up in the translation table again: a player called "Link" stays "Link").
    bool own_name = false, own_value = false;
    // A list's heading with more than one page ("Public games  Page 1/2"): the page shows the game's own ZL and ZR
    // button icons beside it (its controller picture's keys, coop_list_pages.h), as the words have no button letters.
    bool paged = false;
    // The end of `name` the player must read whole (a setting's " (restart)", a heading's page line): the module's width
    // fit (FitPut) cuts the words before it, never it; "" or not the name's end: the plain cut. `name_brief`, when not
    // "", a shorter tag that says the same and takes its place when name and tag are wider than the pane (" *").
    std::string name_tail = {}, name_brief = {};   // (initialized: the partial ListLine{...} lists stay clean under -Wmissing-field-initializers)
    // Row 339b: an empty list's note ("Looking for games...", the game browser's): on co-op's own screen the module shows it
    // in the game's own empty-page message box (CoopMenu_00's Pa_Message_00, PaMenuMessage_00, as Key Items' page not
    // open yet) over the list in place of this line; where there is no box (an older pack, the strip's page) the line.
    bool note = false;
    // A heading whose list scrolls through more rows than it holds (co-op's menu's "Motion  < 2 of 5 >", MenuLines):
    // it says a page without ZL / ZR keys (the cursor scrolls that list); a row "Motion" | "< 2 of 5 >" (row 370).
    bool counted = false;
    // Co-op's state as the details' heading ("Connecting...", "Hosting  Online", "Turned away", "Not in a session",
    // DetailLines): the player's only view of it, so BottomHeading keeps it as a row, its value too (row 365 review).
    // `state_word`: the state's words whole, in the player's language (the name may hold a page and be cut), row 370.
    bool state = false;
    std::string state_word = {};
    // design-menu-ux 3.4.1 (G1): the name's and the value's colour (CoopMenuTint: a player's, dim, gold; 0 the game's).
    std::uint8_t tint = 0, value_tint = 0;
    // design-menu-ux 3.3 (G1): a list with no heading words whose ZL / ZR keys still show, each only while there is
    // more that way (the chat: bit 0 ZL older, bit 1 ZR newer). Read on line 0 with `paged`.
    std::uint8_t keys = 0;
    // A note of co-op's menu (RowKind::kNote): words only, drawn as CoopTabLayout's kNote (no strip, no arrow). Before,
    // it took the button's look, its right arrow too, on a line no pad or mouse could pick (0.14.1, a player's shot).
    bool plain = false;
    // A row of co-op's menu that cannot be used now (CoopPauseMenu::Row::fixed): drawn dim, the only dim rows.
    bool unusable = false;
};

// Row 339b: the line of `lines` that is an empty list's note (ListLine::note) when it is the only line shown besides
// the heading (line 0), else -1: the module shows it in the game's message box (a list with lines never does).
int NoteLine(const std::vector<ListLine>& lines);

// Row 365 (owner, rc13 shots: "Remove that banner thing. It blocks the top row"): the list's heading (line 0) is no
// longer drawn above the list. The module moves the list's lines up one place (line 1 on the top row) and puts line 0's
// pane in the bottom place the move freed (LookMinusPage).
// Row 370 (owner, rc15: "the banner was not gone from the native tabs"): 365 still drew a heading there, a line of words
// with no value box ("In a session  Page 1/2" between the ZL / ZR keys): the same banner, at the foot. Now line 0 shows
// only as a normal row of the list, a name and its value box, and only for what the player needs from it:
// - the game browser's Refresh ("This network" / "Public games" | "Refresh", its page in the name): a line that is
//   picked (A or a click asks the list again, as Y does), last in the pad's order (FootOrder) (B #196: no loss);
// - co-op's state (`state`, DetailLines, on both of the details' pages): "Hosting" | "Online" (the reach), else
//   "Co-op" | the state ("In a session", "Not in a session", "Connecting...", "Turned away", "Could not start", ...),
//   the details' page kept after the name ("Co-op  Page 1/2");
// - a typing field's line (`field`): its name and what is typed so far, the only place that shows them (its box shown
//   while nothing is typed yet);
// - another list's pages (`paged` or `counted`, its page line in `name_tail`): "Chat" | "Page 3/3", co-op's menu's
//   "Motion" | "< 2 of 5 >" (B #197: no count lost).
// Anything else (a plain title the page's title already says: "Mods" with one page) is not shown: an empty line, its
// pane hidden. The ZL / ZR keys show while the list pages, whatever this keeps (the module
// reads `paged` before this). Other lines kept are never picked (their act cleared).
// (pause_menu.py's heading ornament, Pa_CoopDeco_00, sat between the heading and line 1: never shown since.)
ListLine BottomHeading(const ListLine& head, bool field);
// Row 370 (review-c123-31): a heading's page or count as the line was translated ("  < 2 of 5 >", zh "  < 2/5 >"): what
// follows `word` (the heading's own word, translated) in `name` (the whole line, translated); "" when it does not start
// with it. MenuLines puts it in name_tail, so the foot's row shows the count in the player's language.
inline std::string WordTail(const std::string& name, const std::string& word) {
    if (name.size() <= word.size() || name.compare(0, word.size(), word) != 0) return std::string();
    return name.substr(word.size());
}
// Row 370: a state's words as a value ("Started with the game", 21 letters): the row's value box is 682 units to the
// name's 908 for 30 letters (kListNameChars), about 22; the module's width fit (FitPut) cuts what still does not fit.
inline constexpr std::size_t kStateValueChars = 22;

// Row 365: the - page's list in the order its lines stand on screen, line 0 (the foot) after all the others: the pad's
// Up and Down and the first line picked on entering the list follow it. FootOrder: a line's place in that order,
// FootLine: back; FootOrderMask: a mask of lines (bit k line k) as places.
inline int FootOrder(int line) { return line == 0 ? 31 : line - 1; }
inline int FootLine(int place) { return place == 31 ? 0 : place + 1; }
inline std::uint32_t FootOrderMask(std::uint32_t lines) { return (lines >> 1) | ((lines & 1u) << 31); }

// owner6 (2026-12-09, "the ui doesn't even fit in the background"): the buttons' column panel (P_CoopColumn_00, the
// System page's own P_SystemBg_00) stands behind everything in that column: its rows, the page's title over them
// (Pa_CoopTitle_00) and the help under them (Pa_CoopHelp_00). It showed with the rows alone, so on the Mods tab (no rows:
// its list is the page) the title and the help stood on the bare backdrop, outside any panel.
inline bool ColumnPanelShown(std::uint32_t rows, bool title, bool help) { return rows != 0 || title || help; }

// owner6 ("highlights empty space"): the line the - page's focus frame goes on. In a list of co-op's own menus (raw:
// Multiplayer's tree, the Lobby, Mods) only a line that can be picked is framed: a heading, a note or an empty pane
// never is, whatever line the menu says is picked (a page whose rows are all notes picks none). -1: no frame.
inline int FramedLine(int line, std::uint32_t pickable, bool raw) {
    if (line < 0 || line >= 32) return -1;
    if (raw && ((pickable >> line) & 1u) == 0) return -1;
    return line;
}

// Row 339b: the footer's "A Select" key (the pack's Pa_CoopGuide_00) shows while one of our - tabs is lit on the open
// - menu (its page has the pad: A is ours there, B the game's own "Back" beside it); never on the Map or the game's
// other pages, nor while the strip is the + menu's.
inline bool MinusGuideKeyShown(bool minus_shown, int minus_lit) { return minus_shown && minus_lit >= 0; }

// Row 339b safety (review-c123-24 03:24): that the footer's alignment pane lays our out-of-order key out beside the
// game's "Back" is not proven, so once it has been shown a few strip updates (kGuideCheckFrames: the game lays the
// footer out on its own steps, as map-icons CheckDrawn judges the copies placed on the steps before) the module reads
// both keys' global matrices (pane+0x28: scales at [0] / [4], place at [9] / [10]) and our key's own size (pane+0x58 /
// +0x5c, docs/game-ui.md) and hides ours for this strip when a shown key of the game's sits within our key's width
// (and height) of it. A matrix or size it cannot trust (not finite, no scale, no size) counts as a clash: hidden is
// 0.12.0's footer, never one on top of "Back".
inline constexpr int kGuideCheckFrames = 3;
inline bool FooterKeysClash(const float ours[12], float ours_w, float ours_h, const float game[12]) {
    for (const int i : {0, 4, 9, 10}) {
        if (!std::isfinite(ours[i]) || !std::isfinite(game[i])) return true;
    }
    const float w = ours_w * std::fabs(ours[0]), h = ours_h * std::fabs(ours[4]);
    if (!std::isfinite(w) || !std::isfinite(h) || !(w > 1.0f) || !(h > 1.0f) || !(std::fabs(game[0]) > 1e-3f) ||
        !(std::fabs(game[4]) > 1e-3f))
        return true;
    return std::fabs(ours[9] - game[9]) < w && std::fabs(ours[10] - game[10]) < h;
}

// --- Typing with a pad: the list's rows are the keys ---
// The game has no text entry and no keyboard of its own (docs/game-ui.md, "Frames for a text field"; a grid of its
// buttons would take some 70 copies of PaCommonBtnThin_00), so while a field is typed into the list on the right, the
// game's own Options rows (Pa_List_00..06), shows: the header (drawn at the list's foot, BottomHeading's field rule),
// the field's name and its text (the letter at the cursor in brackets, a password as stars), then the letter rows
// (design-menu-ux 3.2, G4; CoopMenuNav::KeyRows, QWERTY): 1..0 / "q w [e] r t y u i o p" / a..l / z..m and signs /
// the signs left over. The row picked bright with its letter in brackets, the others dimmed, as the browser's games. A types the
// letter, Y deletes, X capitals, + is OK, B is Cancel (no Delete / OK / Cancel rows any more). The PC keyboard types
// into the field as before.
// Every letter co-op's menu's own typing offers on its letter rows (its rows take only those they allow, Menu::Char).
inline constexpr std::string_view kMenuTypingLetters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.: ";
// The field's name on the header: 0 the room name, 1 the join password, 2 the host's new join password.
const char* TypingTitle(int which);
// The list's rows (kListRows) while `f` is typed into: the header, then `keys`' rows (`row` picked, its letter `col`
// in brackets; capitals with `caps`), the rest not shown.
// KeyLines: the same rows with an empty header (co-op's menu's typing puts its row's name and text there).
std::vector<ListLine> TypingLines(int which, const TextField& f, const CoopMenuNav::KeyRows& keys, int row,
                                  std::size_t col, bool caps);
std::vector<ListLine> KeyLines(const CoopMenuNav::KeyRows& keys, int row, std::size_t col, bool caps);

struct SessionView {
    Session s;
    // Row 223 (key items), page 2 of the Main and Session views' details list (ZL / ZR, like the games list's pages):
    // the page shown (0 the session's lines, 1 the key items) and what the game holds now (`tally_ok` false: no game
    // loaded yet, so the list has the one page).
    int detail_page = 0;
    bool tally_ok = false;
    coop::host::KeyItemTally tally;
    bool connecting = false;     // starting a server, or joining (not in yet)
    std::string room;            // hosting: the room name (else a join code) friends type, "" none yet
    int players = 0;             // in the session, us included (0: not in one)
    std::vector<std::string> asking;   // hosting: who asks to join, oldest first
    std::vector<std::string> names;   // the Players view: who is in the session, by number ("(you)", "(host)" added)
    // the Players / Chat view: the session's chat and notices, oldest first (a notice in the player's language, chat as
    // typed; row 282), each with its speaker, colour and time (design-menu-ux 3.3)
    std::vector<CoopChatHistory::Msg> chat;
    std::string rejoin_host;          // the Join view: the last game's host ("" its name is not known)
    std::string note;                 // what the last copy on the page did, a few seconds (CoopPause::PageNote)
    std::string host_name;            // a guest: the host's name ("" not known)
    std::string why;                  // co-op's last problem or hint (its status message), "" none
    int problem = 0;                  // ... as its number (HOS_COOP_PROBLEM_*), 0 none: the known ones in words of ours
    bool port_open = false;           // hosting: the router forwards the port (UPnP, PCP or NAT-PMP)
    int port = 0;                     // hosting: the port the game listens on (0 not known)
    std::string player_name;          // a player's view: who
    // 0.11.6 (owner OK, 2026-11-19): this kit's release, "Squadala! v0.11.6" (CoopWindowBrand::TitleOf), "" none
    // (a developer's build). The details list's last line (DetailLines), "Release".
    std::string version;
    std::uint8_t own_mutes = 0, host_mutes = 0;   // a player's view: kMuteVoice / kMuteChat bits
    // The Join view's fields: their rows' words (TextField::Shown) and whether a relay is set to join a room through.
    std::string room_field, password_field;
    bool room_ready = false, relay_set = false;
    bool join_address = false;   // the Join view's first field holds an address (a . or a :), not a room name
    int join_port = 0;           // ... the port it joins on: typed after a colon, else the default (27510)
    std::vector<std::string> lan_rows;    // the games on this network, as their rows say them (CoopLan::RowText)
    std::vector<std::string> online_rows; // the relay's public rooms, as their cells say them (CoopRoomList::CellText)
    std::vector<ListLine> lan_list, online_list;   // the same, as the browser's list shows them (name, players)
    std::string online_state;             // the browser's online list when it has no rooms: why ("" asking)
    std::string search;                   // the browser's search, as typed ("" every game)
    bool browse_all_out = false;          // games were heard, but the search or the filter keeps none
    std::string room_name;                // this game's room name when it hosts ("" none: a join code)
    int cell = -1;                        // the browser's cell picked with the pad or the mouse (-1: the rows')
    std::string lan_game;                 // a game's view: the game picked, as its row said it
    std::string turned_away;              // a guest the host's game turned away (kicked, banned, full: the Lobby's
                                          // refusal, its short reason), "" not; Leave, then join again
    std::string turned_next;              // what helps instead of joining again, for co-op the launcher started
                                          // (coop::net::refuse_next_step: another release, a wrong password); "" none
    bool banned = false;                  // (by the host's ban: joining again cannot work)
    bool link_loop = false;               // (not by the host: the link kept dropping, CoopLobby::Seen::link_loop)
    std::string host_password;            // the host's Session view: the join password, once A asked for it
    std::string says;                     // the Session view: why the page's last Host or Join did not start
                                          // (CoopPause::PageSays), while that view shows after it; "" none.
                                          // kHostEndedSays: the host ended the session (no start failed)
    int typing = -1;                  // the field typed into (0 the room, 1 the password), -1 none
    // While any field is typed into (the Join view's, a game's view's, the host's new password): the list's rows as its
    // keys (TypingLines) and the key picked; empty and -1 otherwise.
    std::vector<ListLine> typing_lines;
    int typing_key = -1;
    // Settings and look (the tree's Settings pages): co-op's menu's page as it shows it (CoopPause::NativeView), the row of the view
    // that chose it (kMenuTabNames), the first of its rows on the list
    CoopPauseMenu::View menu;
    int menu_tab = 0, menu_top = 0;
};
// The most a row's text holds: the System page's button fits about 24 of the game's letters (seen in a run,
// 2026-11-19: "Leave (not in a session)" fills it, 31 letters ran past both edges).
inline constexpr std::size_t kRowChars = 24;
std::vector<std::string> RowTexts(const SessionView& v);

// The - menu's tabs' own pages (0.11.9; the owner: Lobby = the online Find / Host / Join, Local co-op folded into
// Multiplayer). Each row always opens something; a row with nothing to open is not shown (""). Which screen draws them
// is the R1 probe's answer (the module's part); these are their rows.
// - Multiplayer: 0 Players, 1 Co-op settings, 2 Local co-op, 3 your game or session (its details, Stop or Leave there)
//   in one; not in one, 3 Host a game and 4 Join a game, the Lobby's own (row 338: F1 lands here, so mid-game hosting
//   and joining are one press away, as 0.11.12's F1 menu had them).
// - Lobby: 0 Find a game, 1 Host a game (or Your game), 2 Join a game (or Your game, Copy answer code).
// - Mods: the Mods tab's own page (coop_mods_tab.h), not rows of these.
enum class MinusPage { kMultiplayer = 0, kLobby = 1, kMods = 2 };
// Row 339b: the page's title (pause_menu.py's Pa_CoopTitle_00, the game's item-name heading top-left of our - pages):
// the tab's name (kMinusTabNames) on its main view and on the Mods tab (which has no views), the tab's name and the
// view's in a view. English words the module translates one by one (CoopI18n::Tr): each a key its table has, but
// "Session" (English in every language). `tab` out of range: nothing (tab nullptr).
struct PageTitleWords {
    const char* tab = nullptr;
};
inline PageTitleWords PageTitle(int tab) {
    PageTitleWords t;
    if (tab >= 0 && tab < kMinusTabs) t.tab = kMinusTabNames[tab];
    return t;
}
// Row 297 (0.12.0): co-op's menu (its Host, Join and Settings pages: Room name, Your name, Port, Relay...) is typed
// into with the on-screen keys wherever it shows on our page: the - menu's Multiplayer or Lobby tab (`minus_tab`, MinusPage; the Mods tab types through CoopModsTab), while no field of the page
// itself is typed into (`page_typing` < 0) and the view is co-op's menu. It took System's page alone, so on the - menu
// (co-op's home in free play since 0.12.0) an A on Room name began typing with no keys, and the row was not drawn again.
inline bool MenuKeysOn(int minus_tab, int page_typing, bool view_menu, bool menu_typing) {
    const bool on_minus = minus_tab >= 0 && minus_tab != static_cast<int>(MinusPage::kMods);
    return on_minus && page_typing < 0 && view_menu && menu_typing;
}

// --- The game browser (now the tree's Join a game page): a list of the games on the right of the page, as a server browser ---
// The page's right half held System's controller picture (hidden on ours): the pack puts kListRows of the game's own
// Options rows there (PaOptionBtnLevel_00: a name on the left, a value on the right), Pa_List_00..06
// (tools/puppet_pack/pause_menu.py), stored hidden. The first is the list's header (its columns' names), the others a
// page of kCells games: the game and its host on the left, its players on the right. The rows on the left choose the
// list (this network's games, or the relay's public rooms) and its page. Right (or the mouse, or A on the list shown)
// goes into the list, up and down move in it, Left or B back to the rows; A on a game opens its page (a game on this
// network: its password, then Join; a room: the Join view with its name). ("Cells" below are the list's game rows.)
inline constexpr int kCells = 6, kListRows = kCells + 1;
inline constexpr std::size_t kListNameChars = 30, kListValueChars = 16;   // (the row's left box is 908 units, its right 682)
// A line with no value (a header, a note, a hint's wrapped words): the module hides its value box (only a line with a
// value shows one), so its words, left-aligned in the left box, may run on over the right box's room as well (row 139,
// ui-fit-139-2: the Mods tab's 'Co-op: Player 2 (B): 1 mod ...' was cut at 30 beside an empty right half).
inline constexpr std::size_t kListLineChars = kListNameChars + kListValueChars;
// The bytes a list line's live text holds (the module's placeholder, strings/en.txt: 64 with its 0, a text of 64 or more
// is not shown at all): a name built longer than kListNameChars (a tag on top) stays under it.
inline constexpr std::size_t kListTextBytes = 64;
// The + page's list: the session's details (a header, what it is, then name and value lines), co-op's problem or
// hint as lines of text (no value: their value box not shown), and the release last. The rows keep what can be done.
std::vector<ListLine> DetailLines(const SessionView& v);
std::vector<ListLine> DetailLines(const SessionView& v);
// Row 223: the details list's pages (DetailLines' own rule, also the play-test state's): 2 while the game's key
// items can be read (v.tally_ok), else 1; the page shown (0 the session's lines, 1 the key items).
struct DetailPaging {
    int page = 0, pages = 0;
};
DetailPaging DetailPages(const SessionView& v);
// What a game's right column says: "2/4", "Full", or the version it runs when it is not ours ("Runs 0.13.7", "Newer
// version": CoopVersionNames::Value), so the row says why it cannot be joined from here.
std::string ListValue(int players, int max, int protocol, int my_protocol);
// Why a game cannot be joined from here, for its row's help (CoopVersionNames::Why, or full); "" when it can.
std::string ListWhy(int players, int max, int protocol, int my_protocol);
// What a room's left column says: the name its host listed it under (the room name unless they picked one), with the
// room name after it when that is another: "Saria's forest (forest-gang)".
std::string ListName(const std::string& shown, const std::string& room);

// --- Settings and look (the tree's Settings pages): co-op's own menu on the page ---
// Hookshot's menu (the overlay) has co-op's look and settings: Customize Link's part colours, Co-op Settings' name,
// Link's look, voice, controller... A tester asked for all of them in the game's own menu. The view's rows are four of
// that menu's pages (and Back); the list on the right shows the page's rows, as the overlay does (the same model,
// coop_pause_menu.h, so the two never differ): Right or A on a row goes into the list, up and down move in it, Left and
// Right change a choice, A does a row (a name typed with the typing keys on the list, a colour's mixer), B back out.
inline constexpr int kMenuTabs = 4;
inline constexpr std::array<const char*, kMenuTabs> kMenuTabNames{"Customize Link", "Co-op settings", "Commands",
                                                                   "Local co-op"};
CoopPauseMenu::Page MenuTabPage(int tab);
// Its list: seven rows under the header with a pack whose page has the eighth list row (Pa_List_07, as Longshot
// Settings' seven a page), else six.
inline constexpr int kMenuMost = kCells + 1;

// design-native-tabs-redesign P1 (the frame): the list's lines in the frame's slots, one pane each, from
// CoopTabLayout::Look. The pack lays Pa_List_00..06 at SLOT 1..7 (coop_tab_layout_table.h); nothing is moved at run
// time. Line 0 is the list's foot (BottomHeading: a row, or only the paging keys): when it shows it goes to FOOT
// (Pa_List_06, slot 7's place). Lines 1.. go in order, empty ones skipped, to the slots Look gives (from slot 3 under a
// note, slot 7 left to FOOT while the list pages or the foot shows). pane_line[p]: the line Pa_List_p shows (-1 none);
// line_pane[l]: the pane line l shows in (-1: not shown, or cut: look.rows_cut says how many). kind[p]: its look
// (CoopTabLayout::LookOf). `typing`: the foot is a typed field's line.
struct FrameMap {
    std::array<int, kMenuMost + 1> pane_line{};
    std::array<int, kMenuMost + 1> line_pane{};
    std::array<CoopTabLayout::Kind, kMenuMost + 1> kind{};
    CoopTabLayout::PageOut look{};
};
inline CoopTabLayout::Kind LineKind(const ListLine& l, bool field) {
    return CoopTabLayout::KindOf(l.plain && !field, field, false, l.arrows, !l.value.empty());
}
inline FrameMap MapLines(const std::vector<ListLine>& lines, bool note, bool paged, bool typing) {
    FrameMap m;
    m.pane_line.fill(-1), m.line_pane.fill(-1);
    const auto shown = [&](std::size_t i) { return i < lines.size() && !lines[i].name.empty(); };
    CoopTabLayout::PageIn in;
    in.note = note, in.paged = paged, in.typed = shown(0);
    std::vector<int> order;
    for (std::size_t i = 1; i < lines.size() && i < m.line_pane.size(); ++i) {
        if (!shown(i)) continue;
        order.push_back(static_cast<int>(i));
        in.rows.push_back({LineKind(lines[i], false), false});
    }
    m.look = CoopTabLayout::Look(in);
    for (std::size_t s = 0; s < m.look.slots.size(); ++s) {
        const CoopTabLayout::SlotOut& slot = m.look.slots[s];
        if (!slot.shown || slot.row < 0 || slot.row >= static_cast<int>(order.size())) continue;
        const int line = order[static_cast<std::size_t>(slot.row)];
        m.pane_line[s] = line, m.line_pane[static_cast<std::size_t>(line)] = static_cast<int>(s), m.kind[s] = slot.kind;
    }
    if (in.typed) {
        constexpr std::size_t foot = CoopTabLayout::kSlots - 1;
        m.pane_line[foot] = 0, m.line_pane[0] = static_cast<int>(foot), m.kind[foot] = LineKind(lines[0], typing);
    }
    return m;
}
// native-tabs P5 (A10, A11): the line shown under (x, y) (layout units, LayoutPoint) on the frame MapLines laid out:
// the slot whose rect (CoopTabLayout::kSlotRects, the table the pack placed the panes by) holds the point and shows a
// line that is no note; -1 none. The mouse reads the same table as the drawing, never the panes' matrices (the typing
// keys' clicks read the old + page's cells, which the - page never shows: a click on a key did nothing).
template <std::size_t N>
inline int FrameLineAt(const std::array<int, N>& pane_line, const std::array<CoopTabLayout::Kind, N>& kind, float x, float y) {
    for (std::size_t s = 0; s < static_cast<std::size_t>(CoopTabLayout::kSlots) && s < N; ++s) {
        if (pane_line[s] < 0 || kind[s] == CoopTabLayout::Kind::kNote) continue;
        if (CoopTabLayout::kSlotRects[s].Contains(x, y)) return pane_line[s];
    }
    return -1;
}
// The list for co-op's menu's page: its header (the page, "< 2 of 5 >" with more rows than the list holds), then
// `per_page` of its rows from `top` (kept so the selected row shows while the list has the pad). `lines` always
// kMenuMost + 1 (those past per_page empty). `rows`: the menu's row on each line (-1 none, the header's too);
// `selectable`: a line the pad and the mouse can pick (not a heading or a note); `picked`: the line of the menu's
// selected row while the list has the pad (-1 none), counted from the first under the header.
struct MenuList {
    std::vector<ListLine> lines;
    std::array<int, kMenuMost + 1> rows{};
    std::array<bool, kMenuMost + 1> selectable{};
    int top = 0;
    int picked = -1;
};
MenuList MenuLines(const CoopPauseMenu::View& menu, int tab, int top, bool list, int per_page = kCells);
// native-tabs P1: MenuLines for the frame. A page that scrolls shows its count's heading on FOOT (BottomHeading, then
// MapLines), so it holds one row less than the 7 slots: asked for more, its 7th row had no slot, never drawn while the
// menu's cursor could stand on it (Commands, Customize Link, Game rules).
inline MenuList FrameMenuLines(const CoopPauseMenu::View& menu, int tab, int top, bool list, int per_page) {
    MenuList ml = MenuLines(menu, tab, top, list, per_page);
    constexpr int room = CoopTabLayout::SlotRoom(false, true);
    if (per_page > room && ml.lines[0].counted) ml = MenuLines(menu, tab, top, list, room);
    return ml;
}

// --- design-menu-ux G3a: the Multiplayer tab draws co-op's menu's tree (3.1, 3.2) ---
// The tab's five buttons are the first page's rows (Host a game / Join a game, or Your game / Invite a friend; Local
// co-op; Customize Link; Settings), the list on the right the page of the button under the cursor (Menu::Child: a
// preview, nothing asked), A or Right goes into that page (the list has the pad, the menu's own moves), B one page
// back (from the page a button opened: the buttons), Left on a row that Left does not change: the buttons. No Back
// row. The menu is co-op's one (CoopPause::OpenNative on its first page): kTabTree is that page's place among
// Settings and look's (MenuTabPage(kTabTree) is the first page).
inline constexpr int kTabTree = kMenuTabs;
// The buttons for the first page's rows: its rows that can be picked, in order, at most kRows (their words in the
// player's language, a name of a player's as it is, cut to kRowChars); `menu_row` the menu's row of each button (-1
// none); `note` the page's notes (a failed Host's why, a copy's "Copied"), one line as the menu says them (English;
// the help line is looked up whole), for the help ("" none).
struct TreeButtons {
    std::vector<std::string> rows;
    std::array<int, kRows> menu_row{};
    std::string note;
};
TreeButtons TreeRows(const CoopPauseMenu::View& first);
// Left in the tree's list: true when it goes back to the buttons (the selected row takes no Left: an action, a
// heading, a note, or none selected; nothing typed), false when the menu takes it (a choice, a switch, typing).
bool TreeLeftLeaves(const CoopPauseMenu::View& page);
// L6: whether the - menu's Multiplayer tab (the tree) is up now, for a "Players" / "asks to join" press from co-op's
// menu (CoopPauseTab::ShowLobby). Every pad read stamps it: its time while the tree shows, 0 at the first read
// without it (the menu shut, another tab, another screen), so a press from the Squadala window just after the - menu
// closed is told where the Lobby is instead of being taken as the tree's and answered by nothing on screen. A stamp
// older than kTreeSeenMs (the pad not read: a load) is not up either.
inline constexpr std::uint64_t kTreeSeenMs = 500;
inline std::uint64_t TreeSeenStamp(bool tree_now, std::uint64_t now_ms) {
    return tree_now ? (now_ms != 0 ? now_ms : 1) : 0;
}
inline bool TreeSeenUp(std::uint64_t stamp, std::uint64_t now_ms) {
    return stamp != 0 && now_ms >= stamp && now_ms - stamp <= kTreeSeenMs;
}
// Row 339b (plan 2e): a choice row's value is shown between the Options row's own arrows (ListLine::arrows) instead of
// typed "< >" when it can go both ways, is not being typed, and its words (bytes, in the player's language) fit the
// space between the arrows: kArrowValueChars (PaOptionBtnLevel_00: the arrows at 140 and 860, 102 wide, leave 618 of
// the value's 682 units). Else MenuValue's typed form, as before.
// Row 357 (rc11 hand shots 09: "< Full shuffl...", "Open areas,..."): 13 here and 16 for a menu value were about half of
// what the game's font draws in those widths (the shot: about 7 px a letter at 1280, the box 268 px, the space between
// the arrows 237 px). A menu list's value (co-op's menu, the Mods tab) now takes kMenuValueChars, the arrows'
// space kArrowValueChars; the module's width fit (FitPut: the width the game drew, cut with "..." at the next pass)
// still holds anything wider than its pane.
inline constexpr std::size_t kArrowValueChars = 26;
inline constexpr std::size_t kMenuValueChars = 30;
bool ArrowsFit(const CoopPauseMenu::Row& r, bool typing);
// The line's arrows typed back into its value ("< Red >", as before 339b) when the row has no arrows to show
// (N_Content_00 not found: an older or changed pack), so no choice loses its arrows; a line without arrows as it is.
void TypedArrows(ListLine* line);
// --- The selected row's help (0.11.10, help-lines; the owner: co-op's rows show their help as the game's own pages do) ---
// The - page shows the help of what is selected in the game's own description text (the Items page's caption, the
// pack's Pa_CoopHelp_00 under the rows): a row's, a line's of the list on the right, co-op's menu's or the Mods tab's.
// What A on a row or a line with this action does, for the player (English; the module translates it with
// CoopI18n::Tr, and every one is a line of both Chinese tables). "" for kNone. One source: every row and line of the
// tab gets its help from its action here.
const char* RowHelp(RowAction a);
// Co-op's menu's pages, as Settings and look's rows name them (kMenuTabNames): the help of the row that opens one,
// the same words as co-op's menu's own row for it (coop_pause_menu.h's page helps).
const char* MenuTabHelp(int tab);
// The typing keys, as lines of the list (they have no action of their own).
inline constexpr const char* kTypingHelp =
    "Up/Down a row, Left/Right a letter, A types it. Y deletes, X capitals, + OK, B cancels.";
// Where the - page's cursor is, for its help.
struct HelpAt {
    MinusPage tab = MinusPage::kMultiplayer;
    bool list = false;                     // the list on the right has the pad
    bool typing = false;                   // the typing keys are on the list
    std::string menu;                      // the help of the tab's own row or page row picked (G3b: every tab's rows are
                                           // its own pages: the tree's, the Lobby's (CoopLobbyTab), the Mods tab's)
};
// The English help the - page shows there, "" none (the help hidden).
std::string MinusHelp(const HelpAt& at);
// A page's note (View::gold: "Applied: ...", a refusal, "Kicking Saria.") over the help of what is selected, in the help
// box. The - page has no line of its own for it, so a note was drawn in the window only and never seen here. Not added
// when the help starts with it already (the Mods list's restart line, Tab::ListNotice). A long one pages (HelpPager).
std::string HelpWithNote(const std::string& note, const std::string& help);
// The Lobby's player hearts (pause_menu.py's Pa_CoopHeart_00..03), beside the rows a player can be on.
inline constexpr int kHeartRows = 4;   // (kRows - 1: the rows a player can be on)
// The help as the game's own captions are (a few short lines): broken at spaces (Chinese anywhere) into lines of at most
// `width_max` (CoopNativeUi::Width, hundredths of an em in the game's font), at most `lines` of them, the last cut with
// "..." when the help is longer. The caption's pane (PaActorCaption_00's T_Caption_00) is 1120 wide and its words are 60
// an em (proof shots of native-ui-help-bb852f626: 5 lines at 19.8 to 20.4 px an em of a 1280 wide shot of the 3840 layout), so
// a line held 18.6 em. It was 40 letters whatever their width: "When you host with a room name, the room" is 19.7 em
// and ran off the screen's left edge.
// Row 373 (owner: "text and a line going over the banner"): 18.6 em (1116) was wider than the left banner panel the
// caption stands on (P_CoopColumn_00, the game's P_SystemBg_00, kHelpPanel wide; drawn about 954 of it), so the lines ran
// past both its edges. Now a line is no wider than the page title's words box over it (pause_menu.py TITLE_SCALE: the
// title scaled kHelpPanel / kHelpInfoBox, the game's Items page heading's share of its info box, P_InfoDeco_00), its
// words' box PaActorName_00's T_Name_00 (kHelpNameBox wide at its scale kHelpNameScale): 824.6 of the panel's 1080,
// so title and help are one text column inside the banner. A mod's longer About pages (HelpPager); ours all fit.
inline constexpr double kHelpPanel = 1080.0, kHelpInfoBox = 1600.0, kHelpNameBox = 2036.0, kHelpNameScale = 0.6,
                        kHelpEm = 60.0;   // (the caption's words: layout units an em)
inline constexpr std::size_t kHelpWidth =
    static_cast<std::size_t>(kHelpPanel / kHelpInfoBox * kHelpNameBox * kHelpNameScale / kHelpEm * 100.0);   // 1374
inline constexpr std::size_t kHelpLines = 4;
static_assert(kHelpWidth == 1374, "row 373: the help's lines as wide as the title's words box");
std::string HelpText(const std::string& utf8, std::size_t width_max = kHelpWidth, std::size_t lines = kHelpLines);
// A help longer than the caption, shown whole a page at a time instead of cut with "...": the pages the Mods tab's
// About text uses (CoopModsTab::HelpPages: each fits kHelpWidth x kHelpLines, ending at a stop or a space), the next
// one every kHelpPageMs, round again after the last; a new help starts at its first page. Any language: the words
// stay as they are. The helps of co-op's first pages fit one page (fix-menu-help-fit-0141, i18n_test "help pages"); a
// longer one, and a mod's About (its author's words), turns its pages at a sentence's or a clause's end.
inline constexpr std::uint64_t kHelpPageMs = 6000;
// A help as one-line pages (the title's hint line): each at most `letters` letters of width and `bytes` bytes
// (CoopTextFit's measure), ending at a space where one is in its second half; line ends read as spaces.
std::vector<std::string> LinePages(const std::string& utf8, std::size_t letters, std::size_t bytes);
class HelpPager {
public:
    // The text shown now, "" for an empty help: with `line_letters` 0 the caption's (HelpText's lines), else one line
    // of LinePages(utf8, line_letters, line_bytes).
    std::string Shown(const std::string& utf8, std::uint64_t now_ms, std::size_t line_letters = 0,
                      std::size_t line_bytes = 0);
    std::size_t Pages() const { return pages_.size(); }

private:
    std::string text_;
    std::size_t letters_ = 0, bytes_ = 0;
    std::vector<std::string> pages_;
    std::uint64_t since_ms_ = 0;
};

// The heading a row is under (a part's group on Customize Link: "Tunic", "Hylian Shield"; in a colour's mixer its
// own heading, "Hylian Shield: Face"), "" none.
std::string MenuHeadingOf(const CoopPauseMenu::View& menu, int row);
// What a row's value box says: a choice between its arrows ("< Red >"), a switch's On or Off, an action's value.
std::string MenuValue(const CoopPauseMenu::Row& r, bool typing);

// The games the browser lists now (the chosen list's), and its pages.
// Row 199: the strip's last update says the menu is up: open or opening (state 1, 2) and seen within kMenuUpMs.
inline constexpr std::uint64_t kMenuUpMs = 200;
bool MenuUpFrom(int strip_state, std::uint64_t seen_ms, std::uint64_t now_ms);
// The same for readers on other threads (GameMenuUp: F1's rule, the bridge's `menu open`, markers under the menu), with
// the present counts (lichii/hook/coop_fresh.h) when the strip was seen and now: stale only when kMenuUpMs old by the
// wall clock AND presents went on without a strip update (gate-ui-epona-0121). By the wall clock alone a game stepped by
// the play-test bridge, or one in a hitch over kMenuUpMs, read its open menu as shut between two frames.
bool MenuUpFrom(int strip_state, std::uint64_t seen_ms, std::uint64_t now_ms, std::uint64_t seen_present,
                std::uint64_t now_present);
// Whether the pause menu's pages still update (their last update `seen_ms`, at present `seen_present`): under
// kPagesUpMs old by the wall clock, OR no presents went by without one (CoopFresh::Stale). A on System's Longshot
// Settings button is read only then (pages closed, System's layout keeps its last focus: four testers 2026-11-20).
// chartab-0121-5 (B #178): by the wall clock alone a game held still (a hitch, a play-test bridge step) read its open
// menu's pages as gone at its first frame after, and the A on the button was not taken as one on it.
inline constexpr std::uint64_t kPagesUpMs = 500;
bool PagesUpFrom(std::uint64_t seen_ms, std::uint64_t now_ms, std::uint64_t seen_present, std::uint64_t now_present);
// Free play as SetFreePlay last stamped it (each present, coop_hookshot.cpp DrawScene) still counts when it is under
// kFreePlayFreshMs old by the wall clock OR no two presents went by since (coop_fresh.h): a load or the title stamps
// "no" at once, a stepped or hitching game keeps its last "yes". gate-ui-epona-0121 (S 309d7180c gate-ui, B's
// game-out 6068 'free play: yes' then 6207/6866 'opened on a page'): by the wall clock alone the bridge's `menu open`,
// run on the first frame after the bridge held the game, found the stamp stale, took Longshot's tab (0 co-op tabs in
// free play) and no page came; Longshot's tab count flipped 3/0 in hitches while free play stayed yes.
inline constexpr std::uint64_t kFreePlayFreshMs = 500;
bool FreePlayFresh(bool free_play, std::uint64_t made_ms, std::uint64_t now_ms, std::uint64_t made_present,
                   std::uint64_t now_present);
// The Map page's content under our - page hidden (FollowMapUnder): while ours shows (`hide`) and the menu is up, not
// while the Map and ours slide. Native (CoopMenu_00): only once that screen has been open kMapUnderAfterMs (the Map
// sequence's own out animation plays first) and its updates still come (seen within kMenuUpMs).
inline constexpr std::uint64_t kMapUnderAfterMs = 450;
bool MapUnderHidden(bool hide, bool up, bool sliding, bool native, std::uint64_t open_ms, std::uint64_t seen_ms,
                    std::uint64_t now_ms);
// The same with the present counts when CoopMenu_00 was seen and now (menu-tab-0121): its updates still come unless
// kMenuUpMs old by the wall clock AND presents went on without one (CoopFresh::Stale), so a held or hitching game keeps
// the Map's content hidden under ours.
bool MapUnderHidden(bool hide, bool up, bool sliding, bool native, std::uint64_t open_ms, std::uint64_t seen_ms,
                    std::uint64_t now_ms, std::uint64_t seen_present, std::uint64_t now_present);
// CoopMenu_00 (co-op's own - menu screen, native tabs): menu-tab-0121 (rc3 tour, lane 2 A's game-out 9297-12506). Its
// page was looked up again at every update more than kCoopMenuGapMs after the one before, and the strip gave our tab up
// for the Map (MinusToMap) when that screen's update had not come for kCoopMenuWaitMs after R, both by the wall clock
// alone. A game the play-test bridge holds between steps, or one in a long hitch (a slow PC, the first opening's
// texture loads), runs no update in that time although the screen is open: the page was forgotten and looked up again
// 210 times, and the strip went back to the Map with CoopMenu_00 still drawn, a blank page with no tab lit. Now each
// counts only when that much wall time AND game presents went by:
//  - a new opening: none known, another screen/layout/strip opening, or its last update stale (CoopFresh::Stale);
//  - given up (the Map again): ours lit for kCoopMenuWaitMs and kCoopMenuWaitPresents presents, and CoopMenu_00's
//    last update (0: none) stale by kCoopMenuWaitMs.
inline constexpr std::uint64_t kCoopMenuGapMs = 200, kCoopMenuWaitMs = 1000, kCoopMenuWaitPresents = 30;
bool CoopMenuNewOpening(bool known, bool same, std::uint64_t seen_ms, std::uint64_t now_ms, std::uint64_t seen_present,
                        std::uint64_t now_present);
bool CoopMenuGivenUp(std::uint64_t ours_ms, std::uint64_t ours_present, std::uint64_t seen_ms, std::uint64_t seen_present,
                     std::uint64_t now_ms, std::uint64_t now_present);
// Row 295: what the Map page's content pane i gets back when its panes are looked up again (FollowMapUnder: the Map
// screen opening again at the same addresses). L from co-op's page with the tabs native closes CoopMenu_00 and the
// Map sequence opens the SAME Map screen again (state 1): its panes, hidden or moved by us, are the same ones. Found at
// the address it had (`was_pane` == `pane`): shown again if we hid it and it was shown before (`hidden`, `was_shown`),
// put back at its own x if a slide had moved it (`sliding`). Another address: a new pane, never ours to touch.
struct MapPaneBack {
    bool show = false;
    bool place = false;
};
MapPaneBack MapPaneOnLookAgain(std::uint64_t was_pane, std::uint64_t pane, bool hidden, bool was_shown, bool sliding);
// Row 355 (b): MapMenu_00 is also the HUD's minimap in play: its MapType animation shows N_LocalMap_00, BG_00 and the
// other panes it keys for the pause Map and hides them for the minimap. A content pane we hid under ours is shown again
// only if it was shown (`was_shown`), and one MapType keys (`map_type_keyed`) only while the Map is still the menu's
// (`menu_mode`: its BG_00 shown). Closing the - menu from our tab with B switched the Map to the minimap before our
// give-back; showing N_LocalMap_00 then left a blank parchment over play (rc8 hand shot 12) until MINUS.
bool MapPaneGiveBack(bool was_shown, bool map_type_keyed, bool menu_mode);
// Row 364: the Map screen's update found another layout than the one its panes were looked up in (`known_layout`; 0
// none yet): the HUD screen was made again (a scene load: Join, Resync, Teleport from our tab while ours hid the Map
// page). The old layout's panes are gone with their screen (one HUD screen at a time), so nothing of ours is given
// back to them: a write there lands in freed memory or in another object's. The same layout at the same screen opening
// again (`reopened`, row 295) is not a layout change: its panes are looked at one by one (MapPaneOnLookAgain).
bool MapOldPanesTouched(std::uint64_t known_layout, std::uint64_t layout, bool reopened);
// Row 355 (a)/(c): a pane's own shown bit "as the layout has it", read once per (list, line, pane) slot: the first
// reading is kept (`*seen` -1: none yet), as our page's panes live on across openings with the shown bits we set
// (a value box we hid on the Mods tab read as "the layout hides it" at the next opening: no value on Join's lines).
bool LayoutOwnShown(int* seen, bool shown_now);
template <std::size_t N>
std::array<std::array<int, 2>, N> NoneSeen() {   // (LayoutOwnShown's slots, none read yet)
    std::array<std::array<int, 2>, N> a{};
    for (auto& r : a) r.fill(-1);
    return a;
}

// The - strip's game tabs shown (3, or 4 with slot 3). The game's own code fills three - tabs; a fourth (Character
// Select's Characters, in slot 0, his others after it) is filled only by his code patch, built into the game
// (patches 0034/0035; the game folder's exefs_patches.txt lists it). His header alone (his layout, as in a game built
// without his code: the 0.11.9 test kit) leaves slot 3 visible and empty, and counting it put an empty slot between Map
// and our tabs. The width its word drew (tab-gap-0119) did not tell it: the owner's 0.11.9 kit still had the gap.
// So slot 3 counts when it is visible and the game holds his code (SnailCodeBuiltIn: another mod's code fills no tab;
// review-0119-b) (charsel-tab-0119).
// A text pane's kept box of its words (docs/game-ui.md, checked on the strip's words; CoopTextFit::CentredBoxReads
// checks each read): four f32 from +0x134, the left (-width/2 for centred words), +0x138, the drawn width, the height.
// The game keeps them only for centred words (row 429).
inline constexpr std::uint64_t kPaneTextBox = 0x134;
inline constexpr std::uint64_t kPaneTextLeft = kPaneTextBox;            // f32
inline constexpr std::uint64_t kPaneTextWidth = kPaneTextBox + 2 * 4;   // f32: the drawn width (0x13c)
inline constexpr std::uint64_t kPaneTextHeight = kPaneTextBox + 3 * 4;  // f32
static_assert(kPaneTextWidth == 0x13c && kPaneTextHeight == 0x140);
// Row 429: the - menu lists' rows (PaOptionBtnLevel_00): the name (left-aligned, no width kept) is measured by the
// font's scale learned on the value of the same rows (centred, its width kept; the same font and size: test_coop_menu).
inline constexpr std::string_view kRowNamePane = "/T_Option_00", kRowValuePane = "/T_Text_00", kRowPart = "/Pa_List_";
inline bool PathEndsWith(std::string_view s, std::string_view end) {
    return s.size() >= end.size() && s.substr(s.size() - end.size()) == end;
}
inline bool RowNamePane(std::string_view path) {   // measured (FitPut)
    return path.find(kRowPart) != std::string_view::npos && PathEndsWith(path, kRowNamePane);
}
inline bool RowValuePane(std::string_view path) {  // the scale learned on it (FitPut)
    return path.find(kRowPart) != std::string_view::npos && PathEndsWith(path, kRowValuePane);
}
inline constexpr std::uint64_t kPaneBoxWidth = 0x58;     // f32: a pane's own size, its width (f_8154b220 sets it; docs/game-ui.md)
inline int GameTabsShown(bool slot3_visible, bool snail_code_built_in) {
    return slot3_visible && snail_code_built_in ? 4 : 3;
}
// Whether exefs_patches.txt (nx2/exefs_patches.py write_list: '#' comment, then "mod<TAB>file<TAB>hash<TAB>kind<TAB>
// note" a patch file) lists a code patch the game was built with.
bool ModCodeBuiltIn(std::string_view exefs_list);
// Whether it lists a code patch of Character Select's (the kit installs him as "OoT Character Select"; a mod whose name
// has "character select" in any case): his Characters tab and Customize screen are in the game, and his Customize
// screen is the one home of Link's look (co-op's rows on it: coop_snail_custom.h; the owner, 0.11.9).
bool SnailCodeBuiltIn(std::string_view exefs_list);
// Whether a Characters tab's code is in the game: his (SnailCodeBuiltIn), or co-op's own (charsel-native-0119: the
// puppet pack's exefs code patch, Snail's header, page and Customize hooks for Link, built from his MIT code; the
// owner: "our mod itself should natively include the character tab even without downloading any of Snails mod"),
// listed under the pack's folder (".../coop-puppet"). Either fills slot 3 and makes his Customize screen (the same
// layout CharacterCustomize_00 in both) the one home of Link's look. The kit puts in one or the other, never both.
bool CharselCodeBuiltIn(std::string_view exefs_list);
// The - strip's tabs as one row: every tab one game step from the next, centred where the game's shown tabs were. The lit
// tab's box is one step wide and the game sizes its step for its words, so no word runs under a neighbour's lit box.
// (Until 2026-12-23 the row was packed by the words' drawn widths, +0x13c. The game does not write those for the - menu's
// words: they read 0, or still the + menu's words' widths, so Map sat 114 px from Threads of Time, whose word needs 153,
// and its lit box covered the word's end.) `first`: the game's first tab's x; `step`: its tabs' step; `game`: how many
// of the `n` tabs are the game's. Each tab's x, left to right.
std::vector<float> TabRowX(float first, float step, int game, int n);
// Character Select's Customize screen while its own state reads open (1, 2): whether co-op takes it as open. Lane 062917
// (0.11.9): his layout reads open again for about a second while the - menu closes (the strip at 3, closing), and an
// opening taken there kept his rows' keys from the field. So an opening is taken only with the menu up, and only once the
// strip has updated since the edge (`edge_ms`, when his state was first seen open; a frame's strip update may come after
// his screen's, with the strip's state of the frame before); an open screen closes when the strip reads closing or
// closed (not 1, 2). A strip only not seen for a while is a stall, not a close (cs-customize-0119, lane gc198-l5b: the
// game's threads waited 645 ms for a core, the open screen was taken as closed and opened again on its first page, so
// Y presses were lost): kWait, the screen kept as it is.
// Screens known by their panes, looked at again at each opening (row 262): coop_screen_panes.h.
using CoopScreen::kScreenGapMs;
using CoopScreen::kScreenLookMs;
using CoopScreen::ScreenInstance;
using CoopScreen::ScreenPanes;
enum class SnailEdge { kWait, kOpen, kClose };
// The Map screen's content panes (FollowMapUnder) are kept by its layout's address. The game frees a closed screen and
// may make the next one at the very same screen and layout addresses (charsel-native-0119-5, run 4620f3e7: CoopMenu_00
// came at the addresses his Customize screen had just freed). So they are looked up again: with none kept yet, with
// another screen object, and at every opening (the state turns 1, opening, or turns open, 1 or 2, from anything else: a
// new screen at the same place starts there). `known_state`: the state at its last update (-1 none). (Whose screen a
// layout is, his Customize screen's or CoopMenu_00's: ScreenPanes, row 262.)
bool LayoutLookAgain(bool known, std::uint64_t known_screen, int known_state, std::uint64_t screen, int state);
SnailEdge SnailEdgeFrom(bool open, std::uint64_t edge_ms, int strip_state, std::uint64_t strip_seen_ms, std::uint64_t now_ms);
// The pad while Character Select's Customize screen is taken as open, from when its screen last updated (`seen_ms`):
// kDrive, co-op's keys; kPause, not updated for kSnailPauseMs (a stall, or gone without a close seen): the game gets
// every key, co-op's page, focus and changes kept, and the next update drives it again; kGone, not updated for
// kSnailGoneMs: closed (the look chosen worn and sent). Lane gc198-l5b: a 300 ms close here reopened the screen on page
// 1 after each stall.
// `reads`: the pad reads since that update, this one counted. Not updated means the game ran on without it: more than
// kSnailStaleReads reads too, not the time alone. chartab-0121-5 (lane chartab-fix-1346ef34, 'Y left the page at 1'):
// a game held still (a hitch, a play-test bridge's step) reads its pad first when it runs again, before his screen's
// update, so the time alone made that read a pause: the driver never saw it and its fresh press (Y's page turn) was
// lost, and a B pressed in the mixer then went to his screen and closed it.
inline constexpr std::uint64_t kSnailPauseMs = 300, kSnailGoneMs = 5000, kSnailStaleReads = 3;
enum class SnailPadState { kDrive, kPause, kGone };
SnailPadState SnailPadFrom(std::uint64_t seen_ms, std::uint64_t now_ms, std::uint64_t reads);
// The hop to Character Select's Characters tab (#322): with his code in the game the colours are on his Customize
// screen, so A on co-op's Customize Link row, in the - menu, taps L for the player. The game's graph (Sequence/
// MinusMenu) reads the pad, and its category setters (f_8342b7a0, f_8342b720, SeqOneShotSetCurrentMinusMenuCategory)
// run inside its transition sequence, which co-op does not drive, so the taps are the game's own L: our tab to Map
// (Page::MinusPad), then the game's, Map to Threads of Time to Key Items to Characters. The - menu's current category
// (menu manager +0x52c) is read: the game's own - tabs are [6, 1, 2] = Key Items 6, Threads of Time 1, Map 2
// (docs/game-ui.md), so the hop taps on while it is one of those, and is done when it is something else (Characters,
// whose number is not known) or a tap moved nothing (the left edge). Given up after kHopMaxTaps taps or kHopMaxMs.
struct CharactersHop {
    int taps = 0;                 // L taps sent
    int off_taps = 0;             // of those, sent with our page already gone (the game's own tabs)
    int prev_lit = -1;            // the strip's lit category when the last of those was sent
    std::uint64_t started_ms = 0, next_ms = 0;
    std::uint64_t tap_until_ms = 0;   // the last L held until then (kHopTapMs)
};
enum class HopStep { kWait, kTapL, kDone, kGiveUp };
inline constexpr int kHopMaxTaps = 7;
inline bool GameMinusCategory(int category) { return category == 6 || category == 1 || category == 2; }
inline constexpr std::uint64_t kHopMaxMs = 8000, kHopGapMs = 500;
// Each L is held this long (as F6's taps, CoopPlayersOpen::kTapMs): the game may read its pad later than our page did,
// and an L at one read only could be lost and read as "the left edge" while still on the Map.
inline constexpr std::uint64_t kHopTapMs = 100;
// `ours`: our page still shows (Page::MinusTab() >= 0); `minus_open`: the - menu is the open screen (its strip up, in
// its - mode) and nothing is typed into (a field of ours, the chat box): anything else (closed, the Plus menu, another
// screen, a load, typing) ends the hop at once with no more taps (kGiveUp); `lit`: the - menu's current category
// (-1 not readable: waits).
HopStep CharactersHopNext(CharactersHop& h, bool ours, bool minus_open, int lit, std::uint64_t now_ms);
// fix-emerald-menu-stuck-0141: the Key Items "open performance" an event opens the - menu for (the Kokiri Emerald's
// Dm_Kokiri_0130, GameData UI_IsImportantMenuOpenPerformance). Read from main 1.1.1: the strip (UIMenuOverlayScreen)
// keeps that flag at +0x35d from its opening (f_80a88a40) and +0x35f once its reveal began (slot 96, f_83406560); the
// menu manager's pouch object (+0x4e8) keeps the performance's step at +0x314: the stone flies onto the page (1 -> 2),
// the strip plays its reveal and names tab 0 Key Items (3 -> 4), Key Items' screen waits its own animation and shows
// its A key (5 -> 6, f_833fdaa0). SeqQueryIsClosableMinusMenuByBbutton (f_8331b980) lets B or A close the menu only at
// 6, so a step that never moves keeps the menu up for good (the report: neither player could shut it).
inline constexpr std::uint64_t kStripPerformance = 0x35d;   // strip +: u8 1 while opened for the performance
inline constexpr std::uint64_t kStripRevealBegun = 0x35f;   // strip +: u8 1 once its reveal began
inline constexpr std::uint64_t kPouchStep = 0x314;          // pouch object +: s32 the performance's step
inline constexpr std::uint64_t kPouchReady = 0x311;         // pouch object +: u8 1 while Key Items' screen runs it
inline constexpr int kPerformanceDone = 6;                  // the step at which B or A closes the menu
// The backstop: a step below 6 that has not moved for this long, with B or A pressed, is set to 6 (the game's own
// end of the performance) so the game's own close takes the next press and the event goes on. The whole performance
// takes a few seconds in the original game.
inline constexpr std::uint64_t kPerformanceStuckMs = 10000;
struct PerformanceWatch {
    bool on = false;
    int step = -2;                 // the step last read (-1 not readable)
    std::uint64_t step_ms = 0;     // when it was first read at that value (or last unstuck)
};
enum class PerformanceAct { kNone, kSay, kUnstick };
// One strip update. `on`: the - menu's strip is open (state 1 or 2) with kStripPerformance set; `step`: the pouch
// object's kPouchStep (-1 not readable); `pressed`: B or A was pressed since the last update. kSay: on or the step
// changed (one log line each); kUnstick: on, the step readable, below kPerformanceDone, unchanged for
// kPerformanceStuckMs, and pressed (the module writes kPerformanceDone and logs it; at most once per stuck spell).
PerformanceAct PerformanceNext(PerformanceWatch& w, bool on, int step, bool pressed, std::uint64_t now_ms);
// Row 288: the Characters page held while its layouts are not in the game (coop_rando.h OutsideLayouts: opening it
// would crash). The page is the - menu's tab left of Key Items and the game's graph steps to it on its own L (ZL as
// well: its tab keys come in pairs, MinusPad's R / ZR); the mouse's clicks on the strip are L and R taps through this
// same pad filter (patch 0030), so the pad is the one way in. Whether the strip goes round (R on Map, the last of the
// game's tabs, to the page) is not known, so that way is kept too. While the - menu shows a game tab, a tab key
// reaches the game only as a TAP (the read it was pressed at, as the hop's own taps; never while held: whether the
// game's step repeats on a held key is not known), and only where the step is known not to land on the page: L or ZL
// when the category read is Threads of Time (1) or Map (2), R or ZR when it is Key Items (6) or Threads of Time (1),
// and the last tap let through is kHoldSettleMs old (the game writes the category when the pages' slide ends,
// docs/game-ui.md "The page step", so right after a step the reading is still the tab left). Anything else (the edge
// tab, not readable, not known) is kept. A key held from before (our own tab's L back to Map, a key down when the
// menu came) is kept as well until let go. Nothing is touched outside the - menu or on our own tabs.
inline constexpr std::uint64_t kHoldSettleMs = 1000;
struct CharactersHold {
    std::uint64_t last = 0;        // the tab keys (L, ZL, R, ZR) at the last read
    std::uint64_t kept = 0;        // of those, the ones kept from the game until let go
    std::uint64_t passed_ms = 0;   // when a tap last went through to the game (0 none)
};
// The buttons the game gets. `minus_open`: the - menu is the open screen (Page::MinusStripOpen); `ours`: one of our
// tabs shows or took this read's press (Page::MinusTab() >= 0 before or after its pad); `category`: the - menu's
// current category (-1 not readable). `*held`: an L or ZL was kept on Key Items at this read, the step onto the
// page (the module says why in the chat, once).
std::uint64_t CharactersHoldPad(CharactersHold& h, bool minus_open, bool ours, int category, std::uint64_t buttons,
                                std::uint64_t now_ms, bool* held = nullptr);
// One update ahead of `now`, from its step since `prev`, and not past `limit` when it heads for it. The module reads
// the fourth tab's place and fades before the strip's own update, so they are one update old: the Character tab takes
// them one update ahead to move with the fourth, not a frame after it.
float Ahead(float prev, float now, float limit);

const char* ActionWords(RowAction a);   // for the log

// The log lines a run needs (the first step's probe, kept): a screen object's first update, its updates over its
// first second, and every change of what it shows. Pages and strip only.
// The - menu research (ui-tabs-0119, COOP_TEST_SCREEN_PROBE=1): every screen that updates, by its vtable's offset in main,
// and the menu manager's Plus and Minus categories, logged when a screen is first seen, when its state changes, and
// when the categories change; a screen not seen for kCensusGoneMs is said gone. Log only: nothing in the game is set.
class Census {
public:
    static constexpr std::uint64_t kCensusGoneMs = 1500;
    struct Menu {
        int plus = -1, minus = -1, minus_on = -1;   // manager +0x530, +0x52c, +0x53c
        bool operator==(const Menu& o) const { return plus == o.plus && minus == o.minus && minus_on == o.minus_on; }
    };
    // One screen update: the lines to log (none for most).
    std::vector<std::string> Seen(std::uint64_t vtable_offset, int state, const Menu& menu, std::uint64_t now_ms);

private:
    struct Screen {
        std::uint64_t vtable = 0;
        int state = -1;
        std::uint64_t last_ms = 0;
    };
    std::vector<Screen> screens_;
    std::optional<Menu> menu_;
};

class Probe {
public:
    std::vector<std::string> Seen(const Facts& f, std::uint64_t now_ms);

private:
    struct Last {
        std::uint64_t screen = 0;
        Facts facts;
        std::uint64_t first_ms = 0;
        unsigned updates = 0;
        bool counted = false;
    };
    Last pages_, strip_;
};

// One screen update of ours on this thread (OnScreen): the game calls it makes (under the module's locks) may run a
// screen update again on the same thread, which is skipped (Nested), never a second lock of a mutex this thread holds.
class ScreenGuard {
public:
    ScreenGuard();
    ~ScreenGuard();
    ScreenGuard(const ScreenGuard&) = delete;
    ScreenGuard& operator=(const ScreenGuard&) = delete;
    bool Nested() const { return nested_; }

private:
    bool nested_;
};

// The module's part (coop_pause_tab_module.cpp).
void Init(const HosCoopApi* api);
// hos_coop_game_screen: every menu screen's update, on the game's threads; ctx may call() (patch 0030).
void OnScreen(void* ctx, std::uint64_t screen) noexcept;
// hos_coop_pad, first (coop_pad_order.h): what the game and the mods get (sticks zeroed while our page shows).
std::uint64_t OnPad(std::uint64_t buttons, std::int32_t stick[4]) noexcept;
// A join made with a file loaded connected: the game goes back to its title screen by itself, as the System page's
// Title Screen and its question's Title Screen would (the pause menu opened on System if it is not, the cursor stepped
// to Title Screen, A, then the question answered), so the host's save is loaded from there. The player's buttons wait
// meanwhile; it gives up after kToTitleMs of the game's clock (coop_game_clock.h: a held or stalled game's wall time
// does not count), not counting the time an event in our game held it with the pause menu shut (the menu cannot open
// then; the player's buttons reach the game meanwhile, so a talk can end). Any thread.
inline constexpr std::uint64_t kToTitleMs = 25000;
// `why`: the log line's words.
void ToTitle(const char* why = "a join with a file loaded (the host's save is loaded there)") noexcept;
bool GoingToTitle() noexcept;
// The drive's phase: 0 none, 1 to System's Title Screen, 2 Title Screen pressed (the question comes), 3 answered. While
// a map change is underway (CoopSceneFlow::Underway) the drive holds, as for an event (rows 860 890). Any thread.
int ToTitlePhase() noexcept;
// How the last drive to the title ended (LastToTitleEnd): none asked yet, running, the title came (arrived), it gave
// up on the way to the question (gave_up: the menu did not get there or the cursor never reached Title Screen; the game
// is still in play, a new ask can walk the menu again), the game took the answer and is leaving but the title never
// came in kAnsweredMaxMs (left_no_title, fix-trial-title-answered-stuck-0144: the game shut its menu, put up its own load
// screen and never changed the scene; no menu opens there, so nothing is asked again), or it was dropped by its asker
// (CancelToTitle).
enum class ToTitleEnd { none, running, arrived, gave_up, left_no_title, dropped };
ToTitleEnd LastToTitleEnd() noexcept;
// The asker drops its drive (its trip is over): on the way to the question (phases 1, 2) it ends at once, its taps
// cleared, with the line 'back to the title: dropped (<why>)'; answered (3) or none: nothing (the game is leaving).
void CancelToTitle(const char* why) noexcept;
// (Title Screen seen twice before its A: the focus read while the cursor steps is not yet where it lands.)
inline constexpr std::uint64_t kToTitleSteadyMs = 150;
// Answered, the most the game's own way to the title may take (the game's clock, map-change frames not counted).
inline constexpr std::uint64_t kAnsweredMaxMs = 20000;

// fix-trial-title-answered-stuck-0144 phase 0: the game's state when an answered title never came (ToTitleStep's
// answered_no_title), read by the module, worded here (pure; tests/hookshot/pause_tab_test.cpp).
struct AnsweredNoTitleState {
    bool loading = false;            // Sequence_IsLoadingBanc (CoopSceneFlow::FlowNow)
    bool event_load_waits = false;   // Sequence_ControlInEvent == ChangeBancOnEvent (CoopSceneFlow::FlowNow)
    bool event = false;              // an event runs in our game (EventNow)
    std::int64_t pages_ago_ms = -1;  // the pause menu's pages last seen (-1: never)
    int pages_state = -1, page = -1; // their state and page as last seen
    const char* menu = "none";       // the menu kind in front (CoopPauseWorld::RunsKind)
    bool world_runs = false;         // CoopPauseWorld::WorldRuns
    int fade_state = -1;             // LoadingFade_00's screen state (-1: not read: the module has no read of it)
    bool link = false;               // our Link's place read (CoopHook::CurrentMapView with a Link)
    std::string scene;
    float x = 0, y = 0, z = 0;
    // fix-title-stuck-session-world-0144: actors made in the last 5 s (the walk's 'coop: objects: +'; -1 not read), and
    // the hold at System's question (CoopPauseWorld::TitleHoldOn / TitleHoldTaken)
    int made_5s = -1;
    bool title_hold = false, title_taken = false;
};
inline std::string AnsweredNoTitleLine(const AnsweredNoTitleState& s) {
    char place[96] = "not read";
    if (s.link) std::snprintf(place, sizeof place, "%.1f %.1f %.1f", s.x, s.y, s.z);
    return std::string("coop: pause tab: back to the title: answered, no title: the game's state: Sequence_IsLoadingBanc ") +
           (s.loading ? "on" : "off") + ", an event's map change waits " + (s.event_load_waits ? "yes" : "no") +
           ", an event runs " + (s.event ? "yes" : "no") + ", pause pages " +
           (s.pages_ago_ms < 0 ? std::string("never seen")
                               : "seen " + std::to_string(s.pages_ago_ms) + " ms ago (state " +
                                     std::to_string(s.pages_state) + ", page " + std::to_string(s.page) + ")") +
           ", menu in front " + (s.menu != nullptr ? s.menu : "?") + ", world runs " + (s.world_runs ? "yes" : "no") +
           ", LoadingFade_00 " + (s.fade_state < 0 ? std::string("not read") : "state " + std::to_string(s.fade_state)) +
           ", our Link " + (s.link ? s.scene + " " + place : std::string("not read")) +
           ", actors made in the last 5 s: " + (s.made_5s < 0 ? std::string("not read") : std::to_string(s.made_5s)) +
           ", title hold: " + (s.title_hold ? "on" : "off") + ", taken " + (s.title_taken ? "yes" : "no");
}

// The drive's rules (ToTitle's way back to the title), pure: the module (coop_pause_tab_module.cpp ToTitleStep) reads
// the game into In, taps the buttons Out names and logs its line; tests/hookshot/pause_tab_test.cpp drives it. Its
// times are the game's clock (CoopGameClock). Any thread: its state is atomic, as the module's was.
class ToTitleDrive {
public:
    // What the game gets this pad read: over (the drive ended: the player's pad), hold (held by an event or a map
    // change: the player's pad, taps cleared), keep (the tap held), none (no buttons), or a tap to start.
    enum class Tap { over, hold, keep, none, plus, right, a, down };
    enum class Line { none, given_up, title_up, a_on_title, cursor_never, answered_no_title };
    struct In {
        std::uint64_t now = 0;
        bool title = false;            // the title is up
        bool event = false;            // an event runs in our game (the module reads it only in phase 1, menu unseen)
        bool map_change = false;       // a map change holds the drive (CoopSceneFlow::ToTitleWaits; never in phase 3)
        bool hold_pending = false;     // System's question waits for the world's hold (CoopPauseWorld::TitleHoldPending)
        bool underway = false;         // a map change is underway (CoopSceneFlow::Underway)
        bool seen = false, open = false;   // the pause menu's pages seen lately / open
        bool on_system = false;        // its page is System
        bool on_title_button = false;  // the cursor on System's Title Screen (Pa_Button_04)
        bool tap_held = false;         // a tap still held
        bool tap_wait = false;         // the gap after a tap
    };
    struct Out {
        Tap tap = Tap::none;
        bool hold = false, hold_changed = false;
        Line line = Line::none;
    };
    // A drive asked: taken only when none is alive (one at a time).
    bool Ask(std::uint64_t now) {
        if (phase_.load() != 0) return false;
        t0_ = now, phase_ms_ = now, held_ms_ = 0, look_ms_ = now, answered_ms_ = 0;
        holding_ = false;
        downs_ = 0;
        on04_ms_ = 0;
        end_ = ToTitleEnd::running;
        phase_ = 1;
        return true;
    }
    // The question's Title Screen chosen (took: the game took the press). Not taken: on System again at once, the same
    // wait (kToTitleMs from the ask).
    void Answered(std::uint64_t now, bool took) {
        if (!took) {
            downs_ = 0, on04_ms_ = 0;
            phase_ = 1;
            return;
        }
        answered_ms_ = 0;
        phase_ = 3, phase_ms_ = now;
    }
    // Dropped by its asker: only on the way to the question (1, 2); answered (3), the game is leaving: kept.
    bool Cancel() {
        int p = phase_.load();
        if ((p != 1 && p != 2) || !phase_.compare_exchange_strong(p, 0)) return false;
        holding_ = false;
        downs_ = 0;
        end_ = ToTitleEnd::dropped;
        return true;
    }
    int Phase() const { return phase_.load(); }
    ToTitleEnd End() const { return end_.load(); }
    bool Holding() const { return holding_.load(); }

    Out Step(const In& in) {
        Out o;
        const int phase = phase_.load();
        const std::uint64_t now = in.now;
        const std::uint64_t look = look_ms_.exchange(now);
        // The title first, in every phase, held or not (build-trial-again-reask-0144: an ask held by the title's own
        // event outlived the title and pressed Title Screen in the next run): the way there is over.
        if (in.title) {
            o.line = Line::title_up;
            return Stop(o, ToTitleEnd::arrived);
        }
        // An event in our game with the pause menu shut, or a map change underway (rows 860 890): held (no tap, the
        // wait not counted) until it has run.
        // (fix-title-stuck-session-world-0144: and while System's question waits for the world's hold, held the same way:
        // no answer, the question's wait not used up)
        const bool hold = (phase == 1 && !in.seen && in.event) || (phase != 3 && (in.map_change || in.hold_pending));
        o.hold = hold;
        o.hold_changed = hold != holding_.exchange(hold);
        if (hold) {
            if (now > look) held_ms_ += now - look;
            // (Title Screen pressed and held: the question's 3 s is not used up by the hold either)
            if (phase == 2 && now > look) phase_ms_ += now - look;
            o.tap = Tap::hold;
            return o;   // (the phase kept: the player's pad this read)
        }
        // Answered: the game's own way to the title, alive until the title comes (no timer of ours ends it while the
        // game leaves); kAnsweredMaxMs of the game's clock with no title, map-change frames not counted: ended as
        // left_no_title (the game took the answer: never asked again; fix-trial-title-answered-stuck-0144).
        if (phase == 3) {
            if (!in.underway && now > look) answered_ms_ += now - look;
            if (answered_ms_.load() > kAnsweredMaxMs) {
                o.line = Line::answered_no_title;
                return Stop(o, ToTitleEnd::left_no_title);
            }
        } else if (CoopGameClock::Counted(t0_.load(), held_ms_.load(), now) > kToTitleMs) {
            o.line = Line::given_up;
            return Stop(o, ToTitleEnd::gave_up);
        }
        if (in.tap_held) return o.tap = Tap::keep, o;
        if (phase == 3 || in.tap_wait) return o;   // (let go between taps; answered: the game's own way to the title)
        if (phase == 2) {   // (Title Screen pressed: the question comes; none after 3 s, again from the start)
            if (now - phase_ms_.load() > 3000) phase_ = 1, downs_ = 0;
            return o;
        }
        if (!in.seen) return o.tap = Tap::plus, o;    // (the pause menu, shut: opened)
        if (!in.open) return o;                       // (opening or closing: its own pace)
        if (!in.on_system) return o.tap = Tap::right, o;   // (on to System)
        if (!in.on_title_button) on04_ms_ = 0;
        else if (on04_ms_.load() == 0) on04_ms_ = now;
        if (on04_ms_.load() != 0 && now - on04_ms_.load() < kToTitleSteadyMs) return o;   // (seen again first)
        if (on04_ms_.load() != 0) {   // (System's Title Screen)
            on04_ms_ = 0;
            o.line = Line::a_on_title;
            phase_ = 2, phase_ms_ = now;
            return o.tap = Tap::a, o;
        }
        if (++downs_ > 12) {
            o.line = Line::cursor_never;
            return Stop(o, ToTitleEnd::gave_up);
        }
        return o.tap = Tap::down, o;
    }

private:
    Out& Stop(Out& o, ToTitleEnd end) {
        phase_ = 0;
        end_ = end;
        o.tap = Tap::over;
        return o;
    }
    std::atomic<int> phase_{0};
    std::atomic<ToTitleEnd> end_{ToTitleEnd::none};
    std::atomic<std::uint64_t> t0_{0}, phase_ms_{0}, held_ms_{0}, look_ms_{0}, answered_ms_{0}, on04_ms_{0};
    std::atomic<bool> holding_{false};
    std::atomic<int> downs_{0};
};
// A test's view of the page (LICHII_COOP_TEST_STATE=1, CoopPause::Tick writes it): "key=value" words, one line.
std::string TestState();
// The System page's question's screen (UISystemWindowScreen: "Return to the title screen?").
inline constexpr std::uint64_t kSystemWindowVtable = 0x4befbf8;
// hos_coop_game_pause_page: Page::MousePage (-1 usable, -2 cannot be used).
// Row 199: the game's pause menu is up (the + or the - menu, any page, a mod's page such as Character Select's
// included: the tab strip shows on every one of them), as of the strip's last update. Any thread. Co-op's minimap
// marks and player blocks wait while it is (the Map page draws its own).
// The - menu research with COOP_TEST_SCREEN_PROBE=1 on a game without patch 0030: the screens patch 0018 says ran in
// the last 100 ms, through the same census (any thread; nothing without the variable).
void CensusFromMenuState() noexcept;
bool GameMenuUp() noexcept;
// Row 434: the tab strip's state at its last update (0 shut, 1 opening, 2 open, 3 closing), for the party HUD's watch.
int StripState() noexcept;
// fix-title-stuck-root-0144: how long ago the strip was last seen (-1: never), for the pause world's "no menu" line.
std::int64_t StripAgoMs() noexcept;
// npc-customize: Character Select's Customize screen is open and co-op drives it (any thread).
bool CharacterCustomizeOpen() noexcept;
// One of our - menu tabs (Multiplayer, Lobby, Mods) has the screen, its page shown or sliding in, as of the strip's
// last update (tabs-overhaul-01110 (c): the - menu still counts the Map as its page then, so patch 0018 says "Map page
// shown" and co-op's map-page marks drew every player's icon over our tab). Any thread. The Map page's marks wait while
// it is.
bool OwnMinusPageShown() noexcept;
// design-menu-ux G3a: co-op's menu's Your game > Players row (CoopPauseMenu Request kOpenLobby) while the - menu's
// Multiplayer tab shows its tree: the Lobby tab shown instead, as R would (`let_in`: on its Let in view, the
// "NAME asks to join" row's). Any thread (done at the pad's next read). False when the tree has not shown just now
// (the Squadala window, Longshot's menu): the caller says where the Lobby is.
bool ShowLobby(bool let_in) noexcept;
// F6 (coop_players_open.h, ui-audit-01112 B5): opens the game's - menu on co-op's Multiplayer tab, Players view, with
// the game's own Minus and L / R (a run already going: nothing more). Any thread. False when the pack has no - tabs of
// ours (seen once a - menu opened without them), or when the - menu cannot open now (an event, a load: f1-event-c31):
// F6's drawn list is used then.
bool OpenPlayers() noexcept;
// F1 in play (menu-polish-01113, A #100: our tabs leave Longshot's F1 menu, F1 opens co-op's home): the same run as
// F6's to the - menu's Multiplayer tab, its main view. False (F1 left to Longshot's own menu) when the pack has no - tabs
// of ours, or when nothing can open now (not in free play and no menu up: an event, a load, the title).
bool OpenMultiplayer() noexcept;
// The play-test bridge's `menu open PAGE` in free play (C #145; coop_pause.cpp TestMenu): F1's own run, ending on that
// page's view of the Multiplayer tab instead of its main view, as a player's row there opens it: main, Join, Host,
// Find a game (the tree's Join a game page), and Settings and look on Customize, Co-op settings, Commands or Local
// co-op. Its home in free play is the - menu (coop_menu_tabs_rule.h); Longshot's menu carries no co-op tab then and
// dropped the old path's want. False as OpenMultiplayer's (the caller then opens Longshot's menu on co-op's tab).
bool OpenMultiplayerOn(CoopPauseMenu::Page page) noexcept;
// Whether a - menu opened without tabs of ours this session (an old pack): Longshot's F1 menu keeps co-op's tabs then.
bool NoMinusTabs() noexcept;
// Whether our - menu can open now (OpenMultiplayer's own test): tabs of ours, and free play or a game menu up. Not in an
// event, a load, on the title or a file screen: Longshot's F1 menu carries co-op's tabs then (coop_menu_tabs_rule.h).
// Any thread (reads only).
bool MinusMenuNow() noexcept;
// Free play for F6's Minus (coop_players_open.h Seen::free_play): our Link in a scene, no event, no load, as the
// module read it this frame (coop_hookshot.cpp DrawScene, each frame). Any thread.
void SetFreePlay(bool free_play) noexcept;
// The pause menu's model actors (the menu manager's object, its four slots: Link on Equipment, and the picture Character
// Select's Customize screen shows), 0 for an empty slot or with no menu. Any thread (reads only). The eyes' and hair's
// colours are each actor's own material values, so the picture shows them only when they are dressed on these too.
struct MenuActor {
    std::uint64_t actor = 0;
    std::uint32_t id = 0;   // its slot's id: another actor made at the same address has another
};
std::array<MenuActor, 4> MenuActors() noexcept;
int MousePage() noexcept;
// Character Select's Customize screen as co-op drives it, for the play-test bridge's `menu` state (coop_menu_state.h).
// Any thread (takes the screen's lock).
CoopMenuState::Screen CustomizeScreen();
// Only whether that screen shows (found from its layout, not from the mod's CharacterMenu_IsPageOpen flag): the
// Character by age frame's sign that a change of the pick is the player's (coop_char_ages.h, row 519). Any thread.
bool CustomizeScreenOpen();
// Co-op's - menu tabs as MinusWords last drew them (row 223: the details list's page and its key items), for the same
// state; closed while none of ours shows. Any thread.
CoopMenuState::Minus MinusNow();
// The game's Map page's content as FollowMapUnder last saw it (row 295), for the same state. Any thread.
CoopMenuState::MapPage MapPageNow();
// The mouse in the game's window (its client area, 0..1 each way) and the left button, when the window is in front:
// the title's mouse reads it too (coop_title.cpp).
bool ClientCursor(float* fx, float* fy, bool* left) noexcept;
// The same in the game's layout units (as the buttons' hit boxes: the centre 0,0, y up).
bool LayoutCursor(float* x, float* y, bool* left) noexcept;
// The keyboard while one of the page's fields is typed into (hos_coop_key, hos_coop_char; KeysTaken: the game gets
// none of its keys then): true when the field took it.
bool Key(std::uint32_t vk, bool repeat) noexcept;
bool Char(std::uint32_t cp) noexcept;
bool KeysTaken() noexcept;

// --- Which of System's buttons an A is for (player report 261) ---
// A button's focus state byte (button+0x38, CoopModScreens::FocusState) as the owner's run of 2026-11-23 traced it while
// the game's cursor moved: 1 the focus coming to it, 3 the focus on it, 2 the focus leaving it (a moment: the button the
// cursor just left), 4 and 5 decided, 0 none. The cursor is on a button at 1 or 3; never at 2.
inline constexpr bool CursorOnState(std::uint8_t state) { return state == 1 || state == 3; }
// One shown button of System's page as the module read it: `ours` 0 Multiplayer (Pa_Button_06), 1 Longshot Settings
// (Pa_Button_05), 2 Customize Link (Pa_Button_07), -1 one of the game's own (Options, Special Actions, Title Screen, ...);
// its focus state and its hit box (the layout's units).
struct SystemButtonSeen {
    int ours = -1;
    std::uint8_t state = 0;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};
// The button of ours the game's cursor is on (0, 1, 2 as `ours`), -1 when it is on one of the game's own or on none:
// only a button at CursorOnState counts. The A on Title Screen just after the cursor left Longshot Settings (Title
// Screen 3, Longshot Settings 2) is the game's: it opened our Longshot Settings page instead of the game's Title
// Screen question (player report 261). Two at it (the mouse moved the focus just before its click): the one under the
// mouse (`mouse`: x, y in the layout's units), else the one the focus is coming to (1), else none.
int SystemButtonOf(const std::vector<SystemButtonSeen>& seen, std::optional<std::pair<float, float>> mouse);

// --- System's button of ours beside another mod's (fix-seed-system-button-0153) ---
// The names it can have (tools/puppet_pack/pause_menu.py SETTINGS_BUTTONS): Pa_Button_05, or the next one where a
// randomizer seed's layout has a button of its own there (its Save Warp).
inline constexpr int kOwnButtonFirst = 5, kOwnButtonNames = 3;   // (Pa_Button_05..07)
// Which one is ours: the last the layout has; -1 none. `framed`: the layout has the pack's part (Pa_CoopHelp_00, made
// with the button, all or nothing); without it every button there is another mod's.
int OurSystemButton(bool framed, const std::array<bool, kOwnButtonNames>& have);
// The step between System's lower rows (Options and down) when `rows` of them show from `top` (y up): the game's own
// `step`, or less where the last would sit lower than kLowestRowY (five rows: 160 apart, as 0.11.8's five were).
inline constexpr float kLowestRowY = -780.0f;
float SystemRowStep(float top, float step, int rows);

// --- One cursor a page (player report 276: the outline on another row or line than the one lit) ---
// A page's focus frame (the game's own W_Select_00 and the button's Select animation, on a row or on a line of the
// list) and which row or line shows bright came from two places at two times: on the - menu's page the frame from the
// Page's row at every update but the brightness from the words' pass (every 250 ms or a poke), and on the + page the
// game's own frame stayed on the rows' button while a line of the list was the one lit. Both now come from one
// PageCursor, worked out from where the pad is, and the module sets the frames and the alphas from it in one pass.
inline constexpr int kCursorLines = kMenuMost + 1;   // the list's panes (Pa_List_00..07; 0 the heading)
struct PageCursor {
    int frame_row = -1;    // the row (0..kRows-1) whose focus frame shows; -1 none
    int frame_line = -1;   // the list's pane (0..kCursorLines-1) whose focus frame shows; -1 none
    bool list = false;     // the list (or a field's keys) has the pad: the rows dimmed, no frame on them
    int open_row = -1;     // the rows' cursor, the section open in the list: bright also while the list has the pad
    bool operator==(const PageCursor&) const = default;
};
// `row` the rows' cursor, `rows_shown` the rows with words (bit r), `list` whether the list has the pad, `line` the
// list's pane lit there (-1 none). The frame is on exactly the one thing shown lit, or on nothing.
PageCursor CursorAt(int row, std::uint32_t rows_shown, bool list, int line);
// A row's alpha on the - menu's page: the framed one and the open section's bright, the others a little dim (dimmer
// while the list has the pad).
float MinusRowAlpha(const PageCursor& c, int r);
// Whether the - page's words are read again at the next update (MinusWords): the Lobby tab's presses run on the game's
// main thread a frame site later (CoopLobbyTab::NativeTick), so words read from a snapshot that does not hold every
// queued press yet (fresh false) are stale; read again until it does. Every other tab's presses run at once.
bool MinusWordsAgain(bool lobby, bool fresh);
// A list pane's alpha on the - menu's page: `pickable` the panes that can be picked (bit i), `picked` the pane lit (co-op's
// menu's own selection even while the rows have the pad): the heading (0) a little dim when it cannot be picked, the
// others readable, the picked one bright. `unusable` the rows that cannot be used now (bit i): the only really dim ones
// (the one picked less so: it is there to be read).
float MinusLineAlpha(int i, std::uint32_t pickable, int picked, bool list, std::uint32_t unusable = 0);

// The frame the game's cursor is on (its focused button's name: Pa_Button_NN a row, Pa_List_NN a line of the list;
// "" or any other none), for the frames a page gives back to the game.
struct GameFrame {
    int row = -1, line = -1;
    bool operator==(const GameFrame&) const = default;
};
GameFrame GameFrameOf(std::string_view focused);
// Whether a row's (or line's) W_Select_00 shows when the page gives its frames back to the game (review-01112-h: given
// back as each was at the opening, the row the cursor was on then kept its frame beside the one it is on now, two
// outlines after B from the list). `all_own` the layout showed every one at the opening (the panes are not what the
// game's focus moves, its Select animation is): all shown again; else only the one the game's cursor is on now.
bool GivenBackShown(bool all_own, int index, int game_focus);

}  // namespace CoopPauseTab
