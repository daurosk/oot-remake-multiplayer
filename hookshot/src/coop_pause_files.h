// SPDX-License-Identifier: GPL-3.0-or-later
// What the Multiplayer tab (coop_pause.h) and the title screen (coop_title.h)
// both need of this PC, in hookshot_coop.dll: the process's variables, the
// settings files (coop.ini beside longshot.exe, the kit's coop-options.ini),
// the clipboard and this PC's addresses. Moved here from coop_title.cpp when
// the menu moved into Hookshot's pause menu.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "coop_title_menu.h"

namespace CoopFiles {

// A variable of this process ("" when not set), and set (for this process
// and the children it starts; "" unsets it).
std::string Env(const char* name);
void SetEnv(const std::string& name, const std::string& value);

// A UTF-8 path (a file's text, a variable) as a path, and back.
std::filesystem::path PathOf(const std::string& s);
std::string Utf8Path(const std::filesystem::path& p);
// A file's bytes ("" when it cannot be read), and the file written whole (a
// new file beside it, then moved over the old one).
std::string ReadText(const std::filesystem::path& p);
bool WriteText(const std::filesystem::path& p, const std::string& text);

// The kit this game belongs to: OOT_COOP_KIT, the first line of coop-kit.txt
// beside longshot.exe, or the nearest folder above the game that has
// server\coop_server.exe and start-server.cmd (the kit's hookshot\game\). On Linux:
// server/coop_server and coop-options.ini (the Linux kit's data/, its game in data/game/).
std::optional<std::filesystem::path> FindKit();
// The coop.ini this game reads and writes: on v4 the bridge's choice (patches-v4 0028: the profile's
// <profile>/squadala/coop.ini when it has one, else <version>/squadala/coop.ini), on v3 beside longshot.exe.
std::filesystem::path CoopIni();
// The folder of CoopIni(): this game's own co-op files (coop.ini, coop-player.ini, player-key.txt; local co-op player
// 2-4 on Longshot 4: <profile>/squadala). hookshot/compat's ConfigDir.
std::filesystem::path PlayerDir();
// Longshot's bug-reports folder for this game (CoopProblemAsk::ReportsFolder: v4 <game folder>/diagnostics/bug-reports,
// v3 beside longshot.exe).
std::filesystem::path BugReports();

// The co-op name never names the player (coop_name_privacy.h): once a run, a
// coop.ini with no name gets a random one ("Goron-4821"), and a saved name that
// is this PC's user name or PC name (the old default) is replaced by one, with
// a line in the co-op chat. Names the player chose stay. coop-name-checked.txt
// beside coop.ini marks the check done: a name typed in later (even the user
// name) is the player's and is never replaced. ReadOptions calls it.
void CheckName();
// The settings as the two files have them (CheckName first).
CoopTitleMenu::Options ReadOptions();
// The settings' LICHII_COOP_* variables for this run (co-op not started yet).
void SetCoopEnvironment(const CoopTitleMenu::Options& o);

// The most a clipboard read gives (characters on Windows, bytes on Linux: CoopClipboard::kMaxPasteBytes), above
// the longest setting a paste goes into (CoopMods::kMaxSettingValue, an OOTRR settings string, row 447), so a text
// too long for it is seen as too long and refused, never cut quietly to a shorter one (4096 before: a 5000-character
// settings string was taken cut, and OOTRR refused it as damaged).
inline constexpr std::size_t kMaxClipboardChars = 32 * 1024;

// The clipboard's text (at most kMaxClipboardChars): nothing when it could not be read (another program held it on
// Windows; no wl-paste, xclip or xsel on Linux: CoopClipboard, coop_clipboard_posix.h). ClipboardText: "" then.
// And text put on it. Both may wait (another program's hold on Windows, the tool on Linux): never call them on the
// game's thread or under the menu's lock; coop_pause.cpp CopyThen / PasteThen run them on the clipboard's thread.
std::optional<std::string> ReadClipboard();
std::string ClipboardText();
bool SetClipboardText(const std::string& text);

// This PC's IPv4 addresses, as text (CoopTitleMenu::LanAddresses picks the
// ones a friend can use).
std::vector<std::string> LocalIpv4s();
// This PC's network cards that are up (no loopback), each IPv4 address with the card's name and description
// (Windows: GetAdaptersAddresses; Linux: the interface name) and whether it has a router: what
// CoopTitleMenu::SplitLan sorts into the Host dialog's Same network and VPN rows.
std::vector<CoopTitleMenu::LocalCard> LocalCards();
// fps-spike-0121: LocalCards as the Host page's Copy LAN / Copy VPN rows need it, never read in the frame: reading the
// cards (GetAdaptersAddresses) took ~850 ms on a player's PC (row 292), and those rows run in the game's frame. Gives
// the cards last read (none before the first read is in) and starts a new read on a thread of its own when the last
// one is kLocalCardsEveryMs old; `prime` reads only when none was ever asked (the host page asks once at hosting).
inline constexpr std::uint64_t kLocalCardsEveryMs = 30000;
std::optional<std::vector<CoopTitleMenu::LocalCard>> KeptLocalCards(std::uint64_t now_ms, bool prime = false);

}  // namespace CoopFiles
