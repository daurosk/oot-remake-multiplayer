// SPDX-License-Identifier: GPL-3.0-or-later
// The Multiplayer tab of Hookshot's pause menu, in hookshot_coop.dll
// (docs/hookshot.md, "The Multiplayer tab"). Patch 0012 makes Hookshot's menu
// (F1, Insert, the pad's Home or Select + Start) ask the module for its tabs
// (hos_coop_menu.h) and show them first in its strip: Multiplayer, with the
// pages Host, Join, Local co-op and Settings (coop_pause_menu.h, the logic).
// This file carries out what the tab asks for: Host and Join through the
// module's own host (hos_coop_host.h: the server or the invite code's join
// helper inside the game, no windows), Stop hosting and Leave, the settings
// written to coop.ini and the kit's coop-options.ini, the clipboard, and
// what co-op is doing, shown on the tab while a session runs.
// The title screen's Host, Join and Co-op Settings rows (coop_title.h) open
// the menu on the tab's page. Thread-safe: Hookshot's menu tick, its present
// thread and the window's key thread all call in.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "coop_menu_state.h"
#include "coop_pause_menu.h"
#include "coop_player_report.h"
#include "hos_coop_menu.h"
#include "hos_coop_menu_picture.h"

namespace CoopMenuHandoff {
struct Page;
}

namespace CoopPause {

// At the module's start: whether co-op runs already (coop.ini named a server,
// or the kit's Host.bat / Join.bat started it): the tab then shows that and
// leaves Host and Join alone.
void Init(bool coop_on);

// The game folder's exefs_patches.txt: the mods' code patches the game was built with (read once: another build needs
// the game started again). The - strip's slot 3 and the home of Link's look follow it (charsel-tab-0119).
const std::string& ExefsList();

// Each game frame (HOS_COOP_SITE_FRAME), shown or not: what follows from
// co-op's state (the invite code copied, a connected join remembered and the
// host's save loaded at the title). At most every 250 ms. Also each frame: the
// presses Hookshot's menu queued on its tabs, carried out, and their pages
// published (coop_menu_handoff.h).
void Tick();

// hos_coop_menu.h's exports, on Hookshot's present thread under its menu lock: they take no co-op lock (row 279). Page
// and Picture read the page Tick last published; Input queues the press for Tick and answers from that page.
int Tabs();
const char* TabName(int tab);
bool Page(int tab, HosCoopMenuPage* out);
// The page this thread's last Page(tab) filled (null: none yet), for what the v4 window's `page` carries beyond
// hos_coop_menu.h (design-menu-ux G6: rows' tints, `end`). The same thread, right after Page.
std::shared_ptr<const CoopMenuHandoff::Page> HeldPage(int tab);
// hos_coop_menu_picture.h's export (patch 0019): the Customize page's live window onto your own Link (the camera:
// coop_look_view.h), else its flat picture of him.
bool Picture(int tab, HosCoopMenuPicture* out);
bool Input(int tab, int event, int arg, int arg2);
int Wanted();
// What hos_coop_menu_wanted says for Longshot's own menu (patch 0037's HOS_COOP_MENU_WANT_LONGSHOT, gpu/vk/hos_coop_menu.h).
inline constexpr int kWantLongshotMenu = -3;
// The pause menu's Longshot Settings button: Longshot's own menu opens at the next menu tick, in front or not.
void WantLongshotMenu();
// What hos_coop_menu_wanted says for Longshot's own Restart (patch 0072's HOS_COOP_MENU_WANT_RESTART, gpu/vk/hos_coop_menu.h):
// the menu saves and closes, the window closes, and the game starts again through the kit's start file (rows 472 + 473).
inline constexpr int kWantRestart = -4;
// The Mods tab's Reset game row: Longshot's Restart at the next menu tick (as its Gameplay tab's Restart row).
void WantRestart();
// Longshot's own menu closed at its next tick, if it is open (F1 taken for co-op's - menu: nothing of Longshot's left over it).
void WantClose();
// Longshot's own menu opened (or brought) on the Multiplayer tab at its next tick (F1 where our - menu cannot open now:
// coop_menu_tabs_rule.h). Any thread.
void WantMultiplayerTab();
// One of co-op's tabs shows in Longshot's menu now (HOS_COOP_MENU_SHOW .. _HIDE). Any thread, no co-op lock.
bool TabShown();
// One of co-op's tabs shows in the Squadala window now, whichever: the party list, which lies where the window is, waits
// (fix-bugreport-page-look-0152). Any thread, no co-op lock.
bool WindowShown();

// The window's keys and characters (Unicode) while the tab types into a
// field: true when taken. Hookshot's own keys (F1, Insert) are never taken.
bool Key(std::uint32_t vk, bool repeat);
bool Char(std::uint32_t cp);
bool KeysTaken();
// The Squadala window's text field (design-longshot4-ui row 0022, coop_ui_ipc_codec.h `text`): the field typed into on
// `tab`'s row `row` set to this text whole. false: that row is not the one being typed into now. Any thread.
bool SetText(int tab, int row, const std::vector<std::uint32_t>& text);
// design-ingame-bug-report-0153: the window's Report a problem key was pressed in play; `picture`: the PNG Longshot saved
// (UTF-8), nothing when none could be. The next Tick opens the page (or closes it, when it shows). Any thread.
void ReportKey(std::optional<std::string> picture);
// The report's small picture for the window, while its page shows on `tab`; nullptr none. Any thread, no co-op lock.
std::shared_ptr<const CoopPlayerReport::Preview> ReportPreview(int tab);
// The end of co-op: the report's own thread joined (a request half written is finished first).
void StopReports();

// The menu opened on the tab at this page (the title's rows, Minus at the
// title): Host hosts at once, Join pastes a code already copied.
void Open(CoopPauseMenu::Page page);
// The same pages on the title's own rows (coop_title.cpp, its Host, Join and Co-op Settings): the menu opened on the
// page without the overlay; the title shows NativeView's rows on its buttons and sends its presses through
// NativeInput (HOS_COOP_MENU_* events: they act as the overlay's, Settle included); Key and Char type into a field as
// the overlay's. CloseNative when the title leaves the page (its Back).
// `title`: the title's own pages (Menu::SetTitle). false: the - menu's Multiplayer tab, which shows the pause pages.
void OpenNative(CoopPauseMenu::Page page, bool title);
bool NativeInput(int event, int arg = 0, int arg2 = 0);
CoopPauseMenu::View NativeView();
bool NativeOpen();
bool SnailHome();   // (Character Select's Customize screen is Link's colours' home: the Customize Link page has none)
CoopPauseMenu::Page NativePage();   // (the page the menu shows now)
void CloseNative();
// B on the title's page leaves it (the Multiplayer rows again) rather than going back a page (Menu::BackLeaves).
bool NativeBackLeaves();
// Y on the title's list of games: asked again (Menu::RefreshFound; nothing on another page).
void NativeRefresh();
// Another page of co-op's menu while it shows natively (the pause page's Settings and look): the page only, no files
// read again (OpenNative read them as it opened).
void NativeGo(CoopPauseMenu::Page page);
// Co-op settings shown natively: its first host row selected (Menu::HostRulesRow; the Host view's Host settings).
void NativeSelectHostRules();
// design-menu-ux G3a, the - menu's Multiplayer tab draws the menu's tree: its first page (with row `row` selected,
// for that row's help; -1 as it is) and the page its row `row` opens (Menu::Child), as they would show wherever the
// menu is now. Read only (copies; nothing asked, nothing changed). Empty while the menu is not open natively.
CoopPauseMenu::View NativeFirst(int row = -1);
CoopPauseMenu::View NativeChild(int row);

// The pause menu's Multiplayer page (coop_pause_tab.h): its copies, done on the page itself (co-op's menu stays shut): the host's room name (else its relay join code,
// else its invite code), a waiting guest's answer code, the host's same-network or VPN join line (as the menu's rows).
// PageNote: what became of the last one ("Copied the room name", or why not) for 4 s after it, else "".
enum class PageCopy { kCode, kAnswer, kLan, kVpn };
void PageCopyNow(PageCopy what);
std::string PageNote();
// What the page's last Host, Join, Leave or Paste answer came to when co-op's menu would have said it (refused: the
// menu's note, else co-op's status line; a Paste answer: its result), for the page's Session view; `gen` (may be null)
// goes up with each one, so the page shows the newest once. "" none yet.
std::string PageSays(std::uint64_t* gen);
// The page's own actions, through the menu's requests and its rules: hosting at once with the kit's settings (its
// room name, relay, port, approval), as the menu's Host does; and leaving (or stopping hosting), as its Leave does.
// Leave ends co-op that came with the game's start (ByLauncher) too, for this run; Host is refused while that is in a
// game. A Host refused or failed: PageSays why.
void HostNow();
void LeaveNow();
// Co-op came with the game's start (Host.bat, Join.bat, coop.ini): the page's rows open the menu instead.
bool ByLauncher();
// The tab's own Host started co-op (hosting, or still starting to).
bool HostStarted();
// The Multiplayer page's Join view: joining with the code (or address line) on the clipboard, as the Join page's
// paste then Join; and the last game again ("Join <host> again", its code kept in coop.ini). Refused (co-op on, the
// code not readable) or failed: PageSays why.
void JoinPasteNow();
// The page's Join view: join `room` (a room name) on the kit's relay (coop-options.ini's relay), with `password` (the
// host's join password, "" none). No relay set, refused or failed: PageSays why.
void JoinRoomNow(const std::string& room, const std::string& password);
// A private game picked on the Lobby tab's Public games: the Multiplayer tab on its Join page with the room typed,
// the Password row chosen (CoopPauseMenu::Menu::PrefillJoin).
void OpenJoinRoom(const std::string& room);
// A relay is set in coop-options.ini (relay = ...): a room name can be joined through it.
bool RelaySet();
// This start is the launcher's for Trial of Courage (coop_session_request.h Start::Trial). Any thread.
bool TrialAsked();
// Auto-rejoin (coop_auto_rejoin.h; coop-options.ini auto_rejoin): on or off, saved at once; and whether a dropped
// connection is being tried again now.
bool AutoRejoin();
void SetAutoRejoin(bool on);
bool AutoRejoining();
// Row 281: a restart to play the host's seed is due or not (a guest held out of the host's world): the next start joins
// the last game again once (coop.ini rejoin_once), Auto-rejoin on or off. Any thread; written at the next update, only
// while this game is in a friend's game it joined itself (never with co-op from the game's start), and taken back when
// it is due no more or the player leaves, hosts or joins (CoopAutoRejoin::RestartMark).
void RejoinAfterRestart(bool due);
// Match host (design-mods-match-host-0144): the same mark for the restart that puts the host's mods on; its own flag, so
// the randomizer's checks (RejoinAfterRestart false) never take it back. Kept until the player's own Leave, Host or Join.
void RejoinForMods(bool due);
// Hosting with a relay room puts it on the relay's public room list (coop-options.ini list_room), or not; saved at once.
bool ListRoom();
// The kit's relay ("host" or "host:port", coop-options.ini relay), "" none: the files' setting.
std::string Relay();
void SetListRoom(bool on);
// The page's own typing (the details' Router line, the browser's online list): the port when hosting, saved at once
// (coop-options.ini server_port) and, while hosting, hosting again on it; the relay's address (relay), saved at once.
// False when refused (not a port, not a relay address): the page's note says why.
bool SetHostPort(int port);
bool SetRelay(const std::string& relay);
// This game's room name when it hosts (coop-options.ini relay_room; "" none: a join code), and set from the pause
// menu's Multiplayer page (saved; the next Host uses it). False: not a room name (3 to 24 letters, digits, - or _).
std::string RoomName();
bool SetRoomName(const std::string& name);
// The host's new join password while hosting (CoopHostMenu::Menu::SetPassword; "" makes a random one): kept with the
// room name when Host made the last one. False: not taken (the status' message says why, `why` too). Never logged; `why` may be.
bool SetJoinPassword(const std::string& typed, std::string* why = nullptr);
// The page's "Games on this network": join the game at that address and port, with `password` (the Join view's,
// "" none). Refused or failed: PageSays why.
void JoinLanNow(const std::string& address, std::uint16_t port, const std::string& password);
void RejoinNow();
// A last game's code is kept (coop.ini last_invite); its host's name into `host` (may be null; "" when not known).
bool Rejoin(std::string* host);
// The host's Paste answer (a friend's answer code from the clipboard), as the menu's row does it; PageSays what became
// of it.
void PasteAnswerNow();

// The autotest's `menu customize|close|host|paste|leave|main` step (LICHII_COOP_TEST_COMMANDS only, coop_testinput.h): the menu
// opened on the Customize page, or closed, or the game hosts through the Multiplayer page's Host
// (LICHII_COOP_TEST_HOST, CoopHostMenu::ParseTestHost; a relay room with kTestRelayEnv/kTestRelayRoomEnv), or joins
// with the clipboard's code as the page's "Paste code and join" (JoinPasteNow), or leaves (LeaveNow), or opens the
// Multiplayer page and presses nothing (main). Never asked in a player's game (no commands file there).
bool TestMenu(const std::string& page);
// Where co-op's own menu is, for the play-test bridge's `coop_menu` state member: "closed" while it is shut, else the
// page word (CoopPauseMenu::PageWord). It does not see the game's own pause screen, so "closed" is not "the game's
// pause menu is shut".
std::string MenuState();
// The same menu for the bridge's `menu` member: open, its page word and its rows (coop_menu_state.h).
CoopMenuState::Tab MenuTab();

}  // namespace CoopPause
