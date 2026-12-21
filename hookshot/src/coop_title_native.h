// SPDX-License-Identifier: GPL-3.0-or-later
// The title's Host, Join and Co-op Settings on the title's own buttons (docs/hookshot.md "The title menu"): co-op's
// menu (coop_pause_menu.h, the overlay's model) opened on that page without its overlay (CoopPause::OpenNative), its
// rows shown three at a time on the title's first three buttons and Back on the fourth, in the pack's live texts
// (tools/puppet_pack/title_menu.py, Coop_Live_T0..T3). The pad's up and down move the menu's selection (the rows
// scroll with it), left and right change a value, A does the row the title's cursor is on, B goes back. A field the
// menu types into (a name, a port, a code) turns the four buttons into its keys (TypingLook): the game has no keyboard
// of its own (docs/game-ui.md, "Frames for a text field"), so nothing is drawn over the title.
//
// Logic only (tests/hookshot/title_native_test.cpp): what each button says and which row it is.
#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "coop_pause_menu.h"

namespace CoopPauseTab {
class HelpPager;
}

namespace CoopTitleNative {

inline constexpr int kButtons = 4, kRowButtons = 3;   // the game's own four (the fourth: Back)
// A pack with the list's buttons (tools/puppet_pack/title_menu.py: Pa_Button_04..13, stored hidden) has fourteen: a
// page shows as many rows as the module allows (CoopTitle), never scrolled: pages of them, "ZL Page 2/3 ZR" in the hint (the game's button letters, coop_list_pages.h).
inline constexpr int kMaxButtons = 14;
inline constexpr std::size_t kTextBytes = CoopPauseMenu::kTitleRowBytes;   // (a button's width; its placeholder holds 63)
inline constexpr std::size_t kHintBytes = 159;         // (the hint line's placeholder, Coop_Live_Hint, holds 159)
// The hint line's width: one centred line under the buttons, with nothing to wrap it. 159 letters ran past both edges
// of the screen (some 87 letters take 730 of 1280 pixels); 100 keep it well inside, the rest on the next page.
inline constexpr std::size_t kHintLetters = 100;

// A row's words on a title button: "Your name: Link", "Players when you host: < 4 >", "Voice: On", a note's line.
std::string RowText(const CoopPauseMenu::Row& r);
// `name` then `tail` (": value") within `n` letters of width and bytes (coop_text_fit.h): too long, the name is cut
// ("Kakariko-cr...: 3/16  Public"), never the value; a tail with no room left for a name: the whole cut at its end.
std::string FitRow(const std::string& name, const std::string& tail, std::size_t n);

struct Look {
    std::array<std::string, kMaxButtons> texts{};
    std::array<int, kMaxButtons> rows = [] {           // the menu's row each button shows (-1: none, or Back)
        std::array<int, kMaxButtons> r{};
        r.fill(-1);
        return r;
    }();
    int focus = 0;                                     // the button the menu's selected row is on
    int top = 0;                                       // the first row shown, among the rows shown (a page's first)
    int back = kButtons - 1;                           // Back's button: right under the last row
    int buttons = kButtons;                            // the title's buttons shown (the rows and Back); the rest hidden
    int page = 0, pages = 1;                           // the page shown, of how many
    int per_page = kRowButtons;                        // rows a page (the buttons less Back)
    std::string hint;                                  // the line under the rows: the page, or what the row does
    std::array<bool, kMaxButtons> dim{};               // a row that cannot be used now (a full game): shown dimmed
    // The page's first row with two cells (Row::cells: the Host page's Who can join), shown as the game's Options
    // toggle over its button (the pack's Pa_CoopToggle_00) where the module can: that button (-1: none on this page),
    // the row's name, its two cells and the chosen one. The button keeps the row's text for when it cannot.
    int toggle = -1;
    std::string toggle_name;
    std::array<std::string, 2> toggle_cells{};
    int toggle_cell = 0;
};
// The buttons for the menu's view: `buttons` of the title's (kButtons, or up to kMaxButtons with the pack's list),
// the rows a page at a time (`buttons` - 1 of them) with Back right under the page's last, on the page that holds the
// selected row (`top`: the last look's, kept while nothing is selected). Headings are left out; notes show (the menu
// never selects them). The hint: "ZL Page 2/3 ZR" (the game's button letters) with more than one page, else the selected row's help.
// A help longer than the line (kHintLetters, kHintBytes with the page in front) shows a part at a time, turned by
// `pager` at `now_ms` (CoopPauseTab::HelpPager); no pager: its first part.
// icons: the title shows the pack's footer keys (ZL and ZR among them): the page is "Page 2/3", the keys not in words.
Look LookFor(const CoopPauseMenu::View& v, int top, int buttons = kButtons, CoopPauseTab::HelpPager* pager = nullptr,
             std::uint64_t now_ms = 0, bool icons = false);
// native-tabs P6: the pages' footer keys, the game's own guide-key parts the pack puts in the title (title_menu.py KEYS,
// in this order, stored hidden): a mask of the ones a page shows. A and B on every page, Y (Refresh) on Join's list of
// games, ZL and ZR when the page has more than one page; typing a field: A and B only.
inline constexpr int kKeyCount = 5;
inline constexpr std::array<const char*, kKeyCount> kKeyParts{"Pa_CoopKeyB_00", "Pa_CoopKeyA_00", "Pa_CoopKeyY_00",
                                                              "Pa_CoopKeyZR_00", "Pa_CoopKeyZL_00"};
inline constexpr unsigned kKeyB = 1u << 0, kKeyA = 1u << 1, kKeyY = 1u << 2, kKeyZR = 1u << 3, kKeyZL = 1u << 4;
unsigned KeysFor(const Look& l, bool list, bool typing);
// The shown keys closed up (ntr-p6b): 'own' is each key's place as the pack put it (kKeyParts order, right to left);
// the shown keys take the first places in that order, so a hidden key (Y off the list, ZL/ZR on one page) leaves no
// gap. A hidden key keeps its own place.
std::array<float, kKeyCount> KeyXs(unsigned keys, const std::array<float, kKeyCount>& own);
// A row's help in the player's language for the hint (LookFor). icons: the footer shows the keys, so the key words a
// help ends in ("   B: Back   Y: Refresh") are left off; the same parts off the translated line, which keeps the en
// line's "   " parts (English when it does not).
std::string HintHelp(const std::string& help, bool icons);
// The most buttons a page uses by default (the rows and Back): a rejoin row, eight games, Enter a code or address and
// Back. With the hint line under them the column still fits the title's screen once raised (ColumnRaise).
inline constexpr int kListButtons = 11;
// How far (in the alignment pane's own units) to raise the title's column of buttons so the lowest shown (Back, or the
// hint line under it) ends above the screen's foot: `lowest` its box's lower edge on the screen (the layout's units:
// centre 0, y up, the foot at -1080), `raised` the raise now, `scale` screen units per pane unit. Never below 0 (the
// game's own place) nor so high that `highest` (the first button's upper edge) leaves the screen's top.
float ColumnRaise(float lowest, float highest, float raised, float scale);
inline constexpr float kScreenFoot = -1030.0f, kScreenTop = 1030.0f;   // (a margin inside the 3840x2160 layout's +-1080)
// The raise that puts the column's middle on the screen's (y 0), for a co-op page, which shows no logo: every page
// opened from Multiplayer looks the same (the audit's item 16: the logo was on the pages of four buttons and gone on
// the longer ones, so it came and went between Host a game, Join a game and the code page). The same arguments as
// ColumnRaise; never below the game's place, the foot and the top kept on the screen.
float ColumnCentre(float lowest, float highest, float raised, float scale);
// ZL (-1) or ZR (+1) on a look: the view's row to select, the first of the page before or after, round at both ends
// (ZR on the last page: the first; CoopListPages::Step); -1 with one page.
int PageJump(const CoopPauseMenu::View& v, const Look& l, int dir);

// While a field is typed into: the first button shows the field ("Your name: Link_"), the others are its keys: Letter
// (its letter between arrows; left and right pick it, A puts it in), Delete (the letter before the cursor) and OK. Up
// and down move between the keys, B is Cancel (the field as it was), + is OK; the PC keyboard types as before.
enum class Key { kField, kLetter, kDelete, kOk };
inline constexpr int kFirstKey = static_cast<int>(Key::kLetter), kLastKey = static_cast<int>(Key::kOk);
// The letters Letter picks from, in order (the menu's field takes only its own: a port its digits, a name no control
// character): small letters, capitals, digits, the marks addresses and passwords use, then a space.
const std::string& Letters();
// The key `key` moved by `dy` (-1 up, +1 down), round the three keys.
int MoveKey(int key, int dy);
// The title pages' cursor, on the shared cursor model (coop_menu_nav.h, CoopMenuNav::Step): `repeat` a held
// direction's repeat (CoopMenuNav::Repeat), which never goes round an end; a fresh press does where the list goes round.
// - RowStep: Up (-1) or Down (+1) from the view's row `from`, over the rows the menu can select (not headings or notes,
//   as Menu::Move steps): the row it lands on, `from` when it stays (a repeat at an end, nothing else to pick).
// - KeyStep: the typing keys (Letter, Delete, OK), round as MoveKey on a fresh press.
// - LetterStep: Letter's letter `at` moved by `dx` among Letters(), round on a fresh press.
int RowStep(const CoopPauseMenu::View& v, int from, int dir, bool repeat);
int KeyStep(int key, int dy, bool repeat);
std::size_t LetterStep(std::size_t at, int dx, bool repeat);
// The buttons while the menu's selected row is typed into, `key` focused.
Look TypingLook(const CoopPauseMenu::View& v, char letter, int key);

// fix-title-gone-warning-race-0151: OnPadRun, while CoopSave::TitleScreen is on: true when the screen object (its
// first word: `vtable`) is no UITitleScreen any more, i.e. its destructor ran (the game's slot-0 complete destructor,
// which no hook sees, writes its bases' vtables). Not for `screen` 0: OnTitle's GONE is between its two steps.
inline bool TitleScreenEnded(std::uint64_t screen, std::uint64_t vtable, std::uint64_t title_vtable) {
    return screen != 0 && vtable != title_vtable;
}

}  // namespace CoopTitleNative
