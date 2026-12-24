// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_pause_menu.h"
#include "coop_player_report.h"   // design-ingame-bug-report-0153: its kinds and limits

#include "coop_text_fit.h"

#include "coop_browse.h"
#include "coop_difficulty.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <iterator>
#include <utility>

#include "coop/protocol/join_password.hpp"
#include "coop/protocol/difficulty.hpp"
#include "coop_i18n.h"
#include "coop_list_pages.h"
#include "coop_menu_tint.h"
#include "coop_mods_tab.h"   // (NoteLines)
#include "coop_rogue_feats.h"
#include "coop_rogue_kits.h"
#include "coop_rogue_run.h"
#include "coop_steam_link.h"
#include "options.hpp"   // (coop::server::kMinHostPasswordChars)

namespace CoopPauseMenu {

namespace {

// "2,3" (row R2: Place's confirming press names the games the launcher asked to restart)
std::string Commas(const std::vector<int>& players) {
    std::string out;
    for (const int p : players) out += (out.empty() ? "" : ",") + std::to_string(p);
    return out;
}

using CoopTitleMenu::CodePoints;
using CoopTitleMenu::Trim;
using State = Session::State;

constexpr std::size_t kMaxJoinBytes = 300;
// A pasted invite code on the Room or address row: its start, its end and its length (codes start alike).
constexpr std::size_t kShownCodeEnds = 8;
std::size_t Utf8Start(const std::string& s, std::size_t at) {   // back to the start of the character at `at`
    while (at > 0 && at < s.size() && (static_cast<unsigned char>(s[at]) & 0xC0) == 0x80) {
        --at;
    }
    return at;
}

std::string ShownCode(const std::string& code) {
    if (code.size() <= 2 * kShownCodeEnds + 3) {
        return code;
    }
    return code.substr(0, Utf8Start(code, kShownCodeEnds)) + "..." +
           code.substr(Utf8Start(code, code.size() - kShownCodeEnds)) + " (" + std::to_string(code.size()) + ")";
}

// An invite (or answer) code's shape: at least 30 letters and digits, in groups with '-' (server/nat_codes.cpp
// looks_like_code reads it for real when Join is pressed).
bool CodeShaped(std::string_view line) {
    std::size_t letters = 0;
    for (const char c : line) {
        if (std::isalnum(static_cast<unsigned char>(c)) != 0) {
            ++letters;
        } else if (c != '-') {
            return false;
        }
    }
    return letters >= 30;
}

// What an A on Room or address takes from the clipboard: an invite code, an address line ("host[:port][ password]",
// "room@relay[ password]") or a bare room or PC name; not any other text that happens to be there.
bool JoinLineShaped(std::string_view line) {
    if (CodeShaped(line)) {
        return true;
    }
    const auto target = CoopTitleMenu::ReadJoin(line, {});
    const auto* addr = std::get_if<CoopTitleMenu::JoinAddress>(&target);
    if (addr == nullptr) {
        return false;
    }
    // (a Steam code, alone or with its password: no bare name any more, CoopTitleMenu::BareJoinName; still a join line)
    return addr->server.find_first_of(".:@") != std::string::npos || CoopSteamLink::IsSteamCode(addr->server) ||
           (addr->password.empty() && CoopTitleMenu::BareJoinName(line).has_value());
}

constexpr std::size_t kMaxIpBytes = 259;   // host (up to 253) + ':' + port (up to 5)
constexpr std::size_t kMaxPortBytes = 5;

const char* const kHostPortHelp =
    "The UDP port other players reach you on (default 27510). Type a number from 1 to 65535; changing it while "
    "hosting restarts hosting: friends join again with the new code.";
// The Host page's Game row, its two choices' notes (docs/play-online.md "Public games").
const char* const kPrivateHelp =
    "Friends join with your code or room name and the password. Nobody else can.";
// (each one literal: coop_i18n's table finds it whole)
const char* const kPublicHelp =
    "Anyone joins, no password; your address stays hidden. Players can change your save.";
// design-lobby-sections-0144 phase 2: Who can join's third value, only with the Steam link.
const char* const kSteamFriendsHelp = "Only your Steam friends see this game and can join. Steam must be open.";
const char* const kNextHostNote = "Applies at your next Host: stop hosting, then start again.";

// A join password is never drawn: one star per character.
std::string Masked(const std::string& password) {
    return std::string(CodePoints(password), '*');
}

// The host's own join password as its row shows it on A: ten characters a line in two groups of five, at most three
// lines (a longer one cut with "..." on its third), so each line fits a row's value.
std::vector<std::string> PasswordLines(const std::string& password) {
    std::vector<std::string> chars;
    for (std::size_t i = 0; i < password.size();) {
        std::size_t n = 1;
        while (i + n < password.size() && (static_cast<unsigned char>(password[i + n]) & 0xC0) == 0x80) ++n;
        chars.push_back(password.substr(i, n));
        i += n;
    }
    std::vector<std::string> out;
    for (std::size_t c = 0; c < chars.size() && out.size() < 3; c += 10) {
        std::string line;
        for (std::size_t k = c; k < chars.size() && k < c + 10; ++k) {
            if (k > c && (k - c) % 5 == 0) line += ' ';
            line += chars[k];
        }
        if (out.size() == 2 && chars.size() > 30) line += "...";
        out.push_back(std::move(line));
    }
    return out;
}

// (the new password's texts below say 6: they are the translations' keys, so written out)
static_assert(coop::server::kMinHostPasswordChars == 6);
const char* const kJoinPasswordHelp =
    "Your join password: friends type it with your room name or address. A shows it in groups of five, A again "
    "hides it. Share it in DMs only.";

std::string Joined(const std::vector<std::string>& lines) {
    std::string out;
    for (const std::string& line : lines) {
        if (line.empty()) {
            continue;
        }
        out += out.empty() ? "" : " ";
        out += line;
    }
    return out;
}

// The same, each line in the player's language (coop_i18n.h): the lines are
// looked up one by one, since only a whole line is in the table.
std::string JoinedTr(const std::vector<std::string>& lines) {
    std::vector<std::string> translated;
    translated.reserve(lines.size());
    for (const std::string& line : lines) {
        translated.push_back(CoopI18n::Tr(line));
    }
    return Joined(translated);
}

Row Action(std::string name, std::string value = {}, bool fixed = false) {
    Row r;
    r.name = std::move(name);
    r.value = std::move(value);
    r.fixed = fixed;
    return r;
}

// A row that opens a page: its value cell says where it stands and the arrow after it (right) says it goes deeper.
Row PageRow(std::string name, std::string value, bool fixed = false) {
    Row r = Action(std::move(name), std::move(value), fixed);
    r.right = true;
    return r;
}

Row Choice(std::string name, std::string value) {
    Row r;
    r.name = std::move(name);
    r.value = std::move(value);
    r.kind = RowKind::kChoice;
    r.left = r.right = true;
    return r;
}

// design-custom-models-0145: model ids are compared without case (the kit drops a second folder of the same id so).
bool SameModel(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
               return std::tolower(x) == std::tolower(y);
           });
}

Row Toggle(std::string name, bool on) {
    Row r;
    r.name = std::move(name);
    r.kind = RowKind::kToggle;
    r.on = on;
    return r;
}

// `units` of 1/`per` as a number with halves, as /dbno takes and the rows show it: (25, 10) "2.5", (12, 4) "3".
std::string Halves(int units, int per) {
    const int twice = units * 2 / per;
    return std::to_string(twice / 2) + (twice % 2 ? ".5" : "");
}

// The Local co-op page's Layout row: coop-options.ini local_layout's words (local-coop.ps1), the row's short value
// (it holds about 26 letters) and the whole words for its help. `shares`: parts of one monitor, which split screen
// (local_split = on) leaves to the game's own views.
struct LocalWord {
    const char* word;
    const char* value;
    const char* words;
    bool shares;
};
constexpr LocalWord kLocalLayouts[] = {
    {"auto", "Auto", "Auto: own monitor each if there are enough, else shared", false},
    {"monitors", "One monitor each", "One monitor each (full screen or window per player)", false},
    {"side", "Side by side (one monitor)", "Side by side (one monitor)", true},
    {"stacked", "Top and bottom", "Top and bottom (one monitor)", true},
    {"quarters", "Quarters (one monitor)", "Quarters (one monitor)", true},
    {"tile", "Shared monitor (as before)", "Shared monitor (as before)", false},
    {"free", "Free", "Free: windows as the game opens them", false},
};

const LocalWord& LocalLayoutRow(const std::string& word, bool split) {
    for (const LocalWord& w : kLocalLayouts) {
        if (word == w.word && !(split && w.shares)) return w;
    }
    return kLocalLayouts[5];   // (no line: tile, as the launcher takes it; split screen: a one-monitor word too)
}

// design-n64-aim-stick-0152: the Aim with the left stick row's value.
const char* AimStickWords(CoopAimStick::Mode m) {
    return m == CoopAimStick::Mode::kOn ? "On" : m == CoopAimStick::Mode::kInverted ? "Inverted" : "Off";
}

// A CoopInput label ("Controller: 2 - Xbox Wireless Controller") as a choice row: the words after ": " are the value.
Row InputChoice(const char* name, const std::string& label) {
    const auto colon = label.find(": ");
    return Choice(name, colon == std::string::npos ? label : label.substr(colon + 2));
}

// A placeholder in a text field (empty: "Type", "None", "Hidden") in the player's language at once: the field's value is
// then marked as the player's own (Row::own_value) and never looked up, so a room typed "None" stays "None".
std::string Ph(const std::string& word) {
    return CoopI18n::Tr(word);
}

Row Note(std::string text) {
    Row r;
    r.name = std::move(text);
    r.kind = RowKind::kNote;
    return r;
}

// A note whose words come from elsewhere (the session's state, the launcher, Steam): one row when it fits, as the
// player reads it, else broken into the rows it needs, never cut. A title button is narrower than the pause list's line.
std::vector<Row> NoteRows(const std::string& text, bool title) {
    const std::size_t letters = title ? kTitleRowBytes : CoopModsTab::kNoteLetters;
    const std::string shown = CoopI18n::Tr(text);
    if (CoopTextFit::Fit(shown, letters) == shown) return {Note(text)};
    std::vector<Row> out;
    for (std::string& line : CoopModsTab::NoteLines(shown, letters)) {
        out.push_back(Note(std::move(line)));
        out.back().own_name = true;   // (in the player's language already)
    }
    return out;
}

// The last join's refusal as one row over the Join rows (the page has room for one). A reason too long for it is read
// in the help, which shows the whole note, a page at a time.
bool TurnedAway(const std::vector<std::string>& note) {
    return !note.empty() && note[0].rfind("Turned away", 0) == 0;
}
Row TurnedAwayRow(const std::string& text, bool title) {
    return Note(NoteRows(text, title).size() == 1 ? text : std::string("Turned away: the help says why."));
}

// design-native-tabs-redesign P2: a setting shown as a value to read (INFO, Menu::Line::read): its words, no arrows,
// not dim (a toggle's On / Off as its value; `on` kept for the pages that read it).
Row Info(Row r) {
    if (r.kind == RowKind::kToggle) r.value = r.on ? "On" : "Off";
    r.kind = RowKind::kAction;
    r.left = r.right = false;
    r.fixed = false;
    return r;
}

// design-native-tabs-redesign appendix D: the host's rules as a guest sees them, and Game rules outside a game.
const char* const kHostSetsThis = "The host sets this";
// design-official-game-host-rows-0145: the same, in a game whose server has no hosting game (Session::no_host).
const char* const kServerSetsThis = "The server sets this";
// A local seat's Voice page (SetLocalSeat), built like kHostSetsThis's lock: voice is off in this game for the run.
const char* const kGame1HasVoice = "Game 1 has voice";
const char* const kNextHostRules = "Sets the rules for the next game you host";
// Local co-op's Start (this game restarts) and Place helps: the row's, and the question page's No / Yes (P2)
const char* const kLocalRestartHelp =
    "Save first: this game restarts to fill its part of the screen, then the other games "
    "start beside it (each its own window, controller, colour and name). Every player then "
    "loads a save or presses Continue. About 10 GB of RAM a game.";
const char* const kLocalPlaceHelp =
    "Every game of this PC runs: puts each window where the Layout row says. When games must "
    "restart to fit their part, it asks first: everyone saves, then Yes.";

// A row whose name is built around a player's or a room's own text ("Let in Saria"): the template in the player's
// language, the text put in as it is (never looked up, never seen by the table's shapes).
Row NamedAction(const std::string& before, const std::string& text, const std::string& after, std::string value,
                bool fixed = false) {
    Row r = Action(CoopI18n::TrAround(before, text, after), std::move(value), fixed);
    r.own_name = true;
    return r;
}
Row NamedNote(const std::string& before, const std::string& text, const std::string& after) {
    Row r = Note(CoopI18n::TrAround(before, text, after));
    r.own_name = true;
    return r;
}

// The first words when a dim row is pressed, before why (its help).
const char* const kNotNow = "Not now.";

// A page to join from while this game hosts (player report 12-10: the rows dim and "Not now." with the row's own
// help, so they read as broken): each dim row says why and the way out. The title's Host page has Stop hosting; the
// pause menu's is under Your game.
const char* const kHostingNoJoinTitle =
    "You are hosting a game. To join a friend's game instead, stop hosting first: Host, then Stop hosting.";
const char* const kHostingNoJoin =
    "You are hosting. To join a friend, stop hosting first: Your game, then Stop hosting.";

const char* const kByLauncher =
    "Co-op started with the game (Host.bat, Join.bat or coop.ini). To host or join another game, quit and start the "
    "game again.";

}  // namespace

// design-unstuck-row-0143: the Unstuck row's help when it can be pressed (English only: no new zh lines)
constexpr const char* kUnstuckHelp =
    "To the nearest entrance here (in a boss fight: your boss room spot). Close the menu to go.";

const std::vector<Command>& Commands() {
    static const std::vector<Command> list = {
        {"/teleport", "Lists the other players, with their numbers."},
        {"/teleport <player>",
         "Elsewhere: talk or read a sign within a minute to go. Not in cutscenes or boss fights."},
        {"/tp <player>", "The same as /teleport."},
        // Private lines (design-chat-global-private-0143; lichii/hook/coop_chat.h ParseWhisper: whole words only).
        {"/w <player> <text>", "Only that player reads it. A number, or the start of a name."},
        {"/r <text>", "Answers the last player who wrote to you alone."},
        // design-unstuck-row-0143 (lichii/hook/coop_teleport.cpp Parse): the Your game page's Unstuck row
        {"/unstuck", "Puts your Link at the nearest entrance of this place. No loading."},
        // Emotes and pings (lichii/hook/coop_emote.cpp Parse): everyone sees your Link play a gesture.
        {"/emote", "Lists the emotes."},
        {"/wave, /yes, /no, /look, /here, /wow",
         "Your Link plays a gesture everyone sees. /here: Navi calls out too. Moving stops it."},
        {"/pvp", "Says whether players can hurt each other (PvP) in this game."},
        {"/pvp on, /pvp off", "The host only: lets players hurt each other, or stops it, for everyone."},
        // Heroes vs Villains (docs/heroes-villains.md; lichii/hook/coop_hv_side.cpp Parse).
        {"/side", "Says your side in Heroes vs Villains: Hero or Villain."},
        {"/side hero, /side villain, /side switch",
         "Picks your side when Heroes vs Villains is on. A Villain takes over enemies."},
        {"/side <name> hero or villain",
         "Host only, with Sides: Host assigns. /side #2 villain picks by number."},
        {"/round", "Says the Heroes vs Villains round: the time left, or who won."},
        {"/round start, /round stop", "The host only: starts a round for everyone, or ends it with no winner."},
        {"/malice", "Says your Malice as a Villain: how many raises you hold."},   // (coop_hv_malice.h)
        {"/raise", "As a Villain's spirit: raises one more of the enemy beside you, as Y does."},
        {"/hv start, /hv start alone, /hv stop",
         "The host only: starts Heroes vs Villains for everyone, or stops it."},
        {"/wait", "Says whether players are told to wait for the party in this game."},
        {"/wait on, /wait off", "The host only: tells players to wait for the party before a boss door, or stops it."},
        // Down but not out (docs/play-online.md "Down but not out"; lichii/hook/coop_dbno.cpp Parse).
        {"/dbno", "Says the down-but-not-out rules: on or off, bleed-out, revive hold, hearts."},
        {"/dbno on, /dbno off",
         "The host only: on, a player out of hearts goes down and can be revived; off, they die."},
        {"/dbno time 60", "The host only: how long a downed player waits for a revive, 10 to 240 seconds."},
        {"/dbno hold 5", "The host only: how long A is held to revive, 0.5 to 10 seconds (halves allowed)."},
        {"/dbno hearts 3", "The host only: the hearts a revived player gets (halves allowed)."},
        {"/dbno boss on, /dbno boss off",
         "The host only: in boss fights, each earlier down makes a revive take longer."},
        // Difficulty (docs/play-online.md "Difficulty"; lichii/hook/coop_difficulty.cpp ParseCommand).
        {"/difficulty", "Says the difficulty: enemies' life, their damage and how many there are."},
        {"/difficulty hard",
         "The host only: easy, normal or hard for everyone. Scale on: it grows with the players."},
        {"/difficulty custom 150 125 200",
         "The host only: life 25 to 500, damage 25 to 400, enemies 100 to 300 percent, in steps of 25."},
        // The Lobby (docs/play-online.md "Lobby"): the same as the Lobby tab's buttons.
        {"/kick <player>", "The host only: takes that player out of the game. They can join again."},
        {"/ban <player>",
         "The host only: takes that player out for good; Banned players (Lobby) lifts it."},
        {"/mute <player>",
         "The host: nobody hears or reads them. Others: only you, and nobody is told. Add voice or chat."},
        {"/unmute <player>", "Undoes /mute (add voice or chat for only that)."},
        // Host approval (docs/play-online.md "Lobby"): with approve_joins = on, each new player waits for these.
        {"/allow, /allow <player>",
         "The host only: lets in the player asking to join (first, or by name). Add always: no more asking."},
        {"/deny, /deny <player>",
         "The host only: turns away the player asking to join. Add always: bans them."},
    };
    return list;
}

std::vector<std::string> MicChoices(const std::vector<std::string>& listed, const std::string& chosen) {
    std::vector<std::string> out{std::string()};
    for (const std::string& n : listed) {
        if (!n.empty() && std::find(out.begin(), out.end(), n) == out.end()) {
            out.push_back(n);
        }
    }
    if (std::find(out.begin(), out.end(), chosen) == out.end()) {
        out.push_back(chosen);
    }
    return out;
}

int DifficultyIndex(const CoopDifficulty::Choice& choice) {
    return std::clamp(static_cast<int>(choice.preset), 0, kDifficultyRows - 1);   // (easy 0 ... custom 3)
}

CoopDifficulty::Choice DifficultyAt(const CoopDifficulty::Choice& now, int index) {
    index = ((index % kDifficultyRows) + kDifficultyRows) % kDifficultyRows;
    const auto preset = static_cast<CoopDifficulty::Preset>(index);
    if (preset == CoopDifficulty::Preset::custom && DifficultyIndex(now) != index) {
        return CoopDifficulty::WithSlider(now, CoopDifficulty::Slider::hp, 0);   // (custom: from the level before)
    }
    return CoopDifficulty::WithPreset(now, preset);
}

std::string TitleGameName(const std::string& name, const std::string& host, std::size_t rest) {
    const std::size_t room = rest < kTitleRowBytes ? kTitleRowBytes - rest : 0;
    if (name.size() <= room) return name;
    const std::string with = host.empty() ? std::string() : " (" + host + ")";
    std::string t = name;
    if (!with.empty() && t.size() > with.size() && t.compare(t.size() - with.size(), with.size(), with) == 0) {
        t.resize(t.size() - with.size());   // (the host's name goes first: the room says which game)
        if (t.size() <= room) return t;
    }
    if (room <= 3) return std::string();
    std::size_t k = room - 3;
    while (k > 0 && (static_cast<unsigned char>(t[k]) & 0xC0) == 0x80) --k;   // (never inside a letter)
    return t.substr(0, k) + "...";
}

std::string MicWords(const std::string& chosen, const std::vector<std::string>& listed) {
    if (chosen.empty()) {
        return "Default";
    }
    std::string words = chosen;
    if (CodePoints(words) > kMicChars || CoopTextFit::Halves(words) > 2 * kMicChars) {   // (by width, coop_text_fit.h)
        words = words.substr(0, CoopTextFit::PrefixEnd(words, words.size(), 2 * kMicChars - 6)) + "...";
    }
    const bool there = std::find(listed.begin(), listed.end(), chosen) != listed.end();
    return there ? words : words + " (not connected)";
}

std::string MicWords(const std::string& chosen, const std::vector<std::string>& listed, const std::string& status) {
    std::string words = MicWords(chosen, listed);
    const std::string gone = " (not connected)";
    const bool says_gone = words.size() >= gone.size() && words.compare(words.size() - gone.size(), gone.size(), gone) == 0;
    return status.empty() || says_gone || status == "(not connected)" ? words : words + " " + status;
}

const char* PageWord(Page page) {
    switch (page) {
    case Page::kMain: return "main";
    case Page::kHost: return "host";
    case Page::kJoin: return "join";
    case Page::kLocal: return "local";
    case Page::kSettings: return "settings";
    case Page::kCommands: return "commands";
    case Page::kCustomize: return "customize";
    case Page::kFind: return "find";
    case Page::kYourGame: return "your-game";
    case Page::kInvite: return "invite";
    case Page::kConnection: return "connection";
    case Page::kRules: return "rules";
    case Page::kQuestion: return "question";
    case Page::kSetYou: return "set-you";
    case Page::kSetVoice: return "set-voice";
    case Page::kSetControls: return "set-controls";
    case Page::kSetMap: return "set-map";
    case Page::kSetHosting: return "set-hosting";
    case Page::kSetGame: return "set-game";
    case Page::kWhoCanJoin: return "who-can-join";
    case Page::kDownButNotOut: return "down-but-not-out";
    case Page::kSharedItems: return "shared-items";
    case Page::kDifficulty: return "difficulty";
    case Page::kGameModes: return "game-modes";
    case Page::kHvSetup: return "hv-setup";
    case Page::kHvRules: return "hv-rules";
    case Page::kAddress: return "address";
    case Page::kFindOptions: return "find-options";
    case Page::kTrial: return "trial";
    case Page::kTrialFeats: return "trial-feats";
    case Page::kCustomDifficulty: return "custom-difficulty";
    case Page::kReport: return "report";
    }
    return "unknown";
}

std::string ChatKeyWords(const std::string& chat_key) {
    std::string k = chat_key.empty() ? std::string("T") : chat_key;
    std::string low = k;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return low == "off" ? std::string("Off") : k;
}

// ---------------------------------------------------------------------------
// The pages' rows.

Role RoleOf(const Session& s) {
    using State = Session::State;
    bool in = s.by_launcher;
    switch (s.state) {
    case State::kStarting:
    case State::kHosting:
    case State::kJoining:
    case State::kWaitHost:
    case State::kJoined:
        in = true;
        break;
    case State::kOff:
    case State::kFailed:
        break;
    }
    if (!in) return Role::kNone;
    if (s.hosting) return Role::kHost;
    // (only once joined: a reconnect is kJoining, and its host number 0 for a moment is host_now false: no host page flash)
    if (s.state == State::kJoined && s.host_now) return Role::kHostNow;
    return Role::kGuest;
}

bool Menu::InSession() const { return RoleOf(session_) != Role::kNone; }

// In a friend's game: the host's rules are to read. Co-op that came with the game's start counts too: the module
// makes such a game Joined once the session took it in (CoopTitleMenu::LauncherState); if the server names it host it
// is Role::kHostNow (fix-handover-host-page-0145). A launcher guest's Heroes vs Villains rows were the player's own (lane 2, 2026-12-11).
// (fix-host-migration-page-0141: by the role, so a migrated host, Role::kHostNow, is no guest)
bool Menu::Guest() const {
    return RoleOf(session_) == Role::kGuest && (!session_.by_launcher || session_.state == State::kJoined);
}

struct Menu::Line {
    Row row;
    Act act = Act::kNone;
    std::string help;
    bool help_done = false;   // the help is already in the player's language (built around a name: CoopI18n::TrAround)
    // design-native-tabs-redesign P2: a value to read (INFO): not dim, A changes nothing and no prompt offers it; its
    // help says where it is changed or who sets it (a guest's host rules, Connection's Relay).
    bool read = false;
};

// Co-op settings' host rows (row 226's audit, menu-parity-0119): the game's kind, join approval and the session's
// rules, after the other rows a host sets (players, port, room name, the same-network password). The kind and the
// approval are always this player's own next Host's (saved in coop-options.ini; a guest's menu never hears the
// host's), so they stay usable in a friend's game too. PvP and down but not out: not in a session, what the next
// Host uses (PvP saved; down but not out is the server's own until a host changes it, so its rows wait for a
// session); in one, the rules in force, the host's to change, a guest's dimmed (fixed): a press says why.
Menu::GameKind Menu::NextKind() const {
    if (options_.friends_only && session_.steam_link) return kKindSteam;
    return options_.public_game ? kKindPublic : kKindPrivate;
}

Menu::GameKind Menu::HostedKind() const {
    return session_.friends_only ? kKindSteam : session_.public_game ? kKindPublic : kKindPrivate;
}

const char* Menu::KindHelp(GameKind kind) const {
    return kind == kKindSteam ? kSteamFriendsHelp : kind == kKindPublic ? kPublicHelp : kPrivateHelp;
}

void Menu::HostRuleLines(std::vector<Line>& out, bool guest) const {
    const bool live = session_.rules;
    const char* const kYourNextHost = "Your own setting for the next game you host; the game you are in keeps its host's.";
    const GameKind kind = NextKind();
    out.push_back({Choice("Game", kind == kKindSteam ? "Steam friends only" : kind == kKindPublic ? "Public game" : "Private game"),
                   Act::kGameKind,
                   guest ? std::string(kYourNextHost)
                   : session_.hosting && kind != HostedKind() ? std::string(kNextHostNote)
                                                              : std::string(KindHelp(kind))});
    out.push_back({Toggle("Approve joins", ApproveJoinsChoice()), Act::kApproveJoins,
                   guest ? std::string(kYourNextHost)
                         : std::string("On: each player who asks to join waits until you let them in or refuse them "
                                       "(Let in on Your game, or /allow and /deny in the chat). Applies at your next "
                                       "Host.")});
    // design-perma-ban-0144 Phase 2: under Approve joins (coop-options.ini ask_new_players; on unless turned off).
    out.push_back({Toggle("Ask about new players", options_.ask_new_players), Act::kAskNewPlayers,
                   guest ? std::string(kYourNextHost)
                         : std::string("On: once you have banned someone, a player you have not played with for 10 minutes waits until you let "
                       "them in (Let in on Your game, or /allow and /deny in the chat). Applies at your next Host.")});
    // Rows race mode overrides (coop/protocol/race.hpp: a race keeps every Gold Skulltula and floor switch in each
    // game whatever those rows say). One rule for both: their help follows the race mode of the next Host (the one
    // chosen here, or the session's while it is a race: a restart there would not share them either, so no "stop
    // hosting" advice), and the "This game:" part the session's mode. The race note stands alone (not before the
    // On/Off text): a help longer than the caption's 160 characters is cut.
    const bool race_rules = options_.race || (live && session_.race);
    auto ruled_help = [&](bool differs, const char* race_note, const std::string& now, const char* usual) {
        if (guest) return std::string(kYourNextHost) + " " + now;
        if (race_rules) return std::string(race_note) + (live ? " " + now : std::string());
        if (live && differs) return "Applies at your next Host: stop hosting, then start again. " + now;
        return std::string(usual);
    };
    // Row 63 (coop_gold_mode.h): this player's choice for the next Host, as Approve joins; the session's mode
    // holds until it ends.
    const std::string gold_now =
        !live           ? std::string()
        : session_.race ? std::string("This game: Not shared (race mode).")
                        : std::string(session_.gold_own ? "This game: Not shared." : "This game: Shared.");
    out.push_back({Choice("Gold Skulltulas", options_.gold_own ? "Not shared" : "Shared"), Act::kGoldSkulltulas,
                   ruled_help(options_.gold_own != session_.gold_own,
                              "Race mode is on, so Gold Skulltulas are not shared whatever is set here.", gold_now,
                              options_.gold_own ? "Not shared: a race. Each player's Gold Skulltulas, tokens and "
                                                  "count are their own. Applies at your next Host."
                                                : "Shared: a kill drops the token in every game, and one pickup "
                                                  "counts once for everyone. Applies at your next Host.")});
    // Race mode (coop_race_mode.h), as Gold Skulltulas: the choice for the next Host; a session keeps its mode.
    const std::string race_now = live ? std::string(session_.race ? "This game: On." : "This game: Off.") : std::string();
    // (Race mode and Heroes vs Villains are never both on: the one that is on is turned off first)
    const bool hv_blocks_race = options_.hv.on && !options_.race;
    Row race_row = Toggle("Race mode", options_.race);
    const bool trial_blocks_race = TrialOn() && !options_.race;   // (design-rogue-core 4.6: one game mode at a time)
    race_row.fixed = hv_blocks_race || trial_blocks_race;
    out.push_back({race_row, Act::kRace,
                   trial_blocks_race ? std::string("Not during a Trial of Courage run.")
                   : hv_blocks_race ? std::string("Heroes vs Villains is on: turn it off first. The two cannot both be "
                                                "on.")
                   : guest ? std::string(kYourNextHost) + " " + race_now
                   : live && options_.race != session_.race
                       ? "Applies at your next Host: stop hosting, then start again. " + race_now
                       : std::string(options_.race
                                         ? "On: everyone sees each other, chats and talks, and plays the world alone: "
                                           "no items, enemies, doors, switches or saves are shared. PvP works as "
                                           "set below. Applies at your next Host."
                                         : "Off: the world is shared (the usual co-op). On suits players who each play their "
                                           "own randomizer seed. Applies at your next Host.")});
    // Shared floor switches (coop_switch_stand_mode.h), the same way: on by default (the stander in coop_objects.cpp
    // shares none in a race).
    const std::string switches_now =
        !live           ? std::string()
        : session_.race ? std::string("This game: Off (race mode).")
                        : std::string(session_.floor_switches ? "This game: On." : "This game: Off.");
    out.push_back({Toggle("Shared floor switches", options_.floor_switches), Act::kFloorSwitches,
                   ruled_help(options_.floor_switches != session_.floor_switches,
                              "Race mode is on, so floor switches are not shared whatever is set here.", switches_now,
                              options_.floor_switches
                                  ? "On: another player standing on a floor switch holds it down in every game. "
                                    "Applies at your next Host."
                                  : "Off: a floor switch is held only by your own Link or a block. Applies at your "
                                    "next Host.")});
    // Item pickups (design-shared-pickups-0143, coop_pickup_share.h), as Gold Skulltulas: Not shared by default; race
    // mode and Heroes vs Villains share none whatever it says.
    {
        const bool hv_rules = options_.hv.on || (live && session_.hv.on);
        const std::string pickups_now =
            !live            ? std::string()
            : session_.race  ? std::string("This game: Not shared (race mode).")
            : session_.hv.on ? std::string("This game: Not shared (Heroes vs Villains).")
                             : std::string(session_.pickups_shared ? "This game: Shared." : "This game: Not shared.");
        std::string help = ruled_help(options_.pickups_shared != session_.pickups_shared,
                                      "Race mode is on, so item pickups are not shared whatever is set here.",
                                      pickups_now,
                                      options_.pickups_shared
                                          ? "Shared: rupees, hearts, magic and ammo one player picks up are added for "
                                            "everyone, up to their own bags. Applies at your next Host."
                                          : "Not shared: each player's pickups are their own. Applies at your next "
                                            "Host.");
        if (!guest && !race_rules && hv_rules) {
            help = std::string("Heroes vs Villains is on, so item pickups are not shared whatever is set here.") +
                   (live ? " " + pickups_now : std::string());
        }
        out.push_back({Choice("Item pickups", options_.pickups_shared ? "Shared" : "Not shared"), Act::kPickups,
                       std::move(help)});
    }
    // World never pauses (row 299 + design-pause-run-v2, coop_pause_world_mode.h; was "World runs in menus", renamed by owner
    // question 4 of that design), the same way: on by default (owner 2026-11-29); race mode does not change it (each world
    // goes on alone either way).
    const std::string pause_world_now =
        !live ? std::string() : std::string(session_.pause_world ? "This game: On." : "This game: Off.");
    out.push_back({Toggle("World never pauses", options_.pause_world), Act::kPauseWorld,
                   guest ? std::string(kYourNextHost) + " " + pause_world_now
                   : live && options_.pause_world != session_.pause_world
                       ? "Applies at your next Host: stop hosting, then start again. " + pause_world_now
                       : std::string(options_.pause_world
                                         ? "On: in a game you host, the world keeps going in menus, talks and "
                                           "cutscenes (enemies can hit you in menus, not while you read). Applies at "
                                           "your next Host."
                                         : "Off: menus, talks and cutscenes stop your world, as in the original game. "
                                           "Applies at your next Host.")});
    // (a guest: the host's rules as values to read, never dim rows that do nothing: design 4.4)
    const Row pvp = Toggle("PvP", live ? session_.pvp : options_.pvp);
    out.push_back({guest ? Info(pvp) : pvp, Act::kPvp,
                   guest ? std::string(session_.no_host ? kServerSetsThis : kHostSetsThis)
                         : std::string("On: sword hits, arrows and other attacks hurt the other players too, both "
                                       "ways. In a game you host it changes at once for everyone (as /pvp on and "
                                       "/pvp off); else it is used at your next Host."),
                   false, guest});
    const Row party_wait = Toggle("Wait for the party", live ? session_.party_wait : options_.party_wait);
    out.push_back({guest ? Info(party_wait) : party_wait, Act::kPartyWait,
                   guest ? std::string(session_.no_host ? kServerSetsThis : kHostSetsThis)
                         : std::string("On: before a boss door, a player whose party is "
                                       "not all there is told on the banner to wait for the others (never stopped). "
                                       "In a game you host it changes at once (as /wait on and /wait off); else it "
                                       "is used at your next Host."),
                   false, guest});
    // (outside a game: there is no setting for the next Host's (each game starts with it on), so no row to change and
    // no On on it, which would read as a rule in force alone: the row says where it is set, the help why
    // (fix-menu-nits-pages-0141, M9; design-native-tabs-redesign P2))
    const bool dbno_read = guest || !live;
    Row dbno = Toggle("Down but not out", live ? session_.dbno : true);
    const std::string dbno_help =
        !live   ? std::string("Not in a game: nothing to switch. Every game you host starts with it on; change it there (as /dbno on and /dbno off).")
        : guest ? std::string(session_.no_host ? kServerSetsThis : kHostSetsThis)
                : std::string("On: a player who loses their last heart goes down and crawls instead of a Game Over, "
                              "and another player holds A beside them to revive them (as /dbno on and /dbno off).");
    if (dbno_read) dbno = Info(dbno);
    if (!live) dbno.value.clear();
    out.push_back({dbno, Act::kDbno, dbno_help, false, dbno_read});
    if (!live || !session_.dbno) {
        return;   // (its three values: only while they are in force, so a dimmed list never runs on)
    }
    Row time = Choice("Bleed-out time", std::to_string(session_.dbno_bleed_s) + " s");
    Row hold = Choice("Revive hold", Halves(session_.dbno_revive_tenths, 10) + " s");
    Row hearts = Choice("Revive hearts", Halves(session_.dbno_revive_life, 4));
    if (dbno_read) time = Info(time), hold = Info(hold), hearts = Info(hearts);
    const bool mine = live && !guest;
    out.push_back({time, Act::kDbnoTime,
                   mine ? std::string("How long a downed player has before the Game Over if nobody revives them (10 "
                                      "to 240 seconds, as /dbno time).")
                        : dbno_help,
                   false, dbno_read});
    out.push_back({hold, Act::kDbnoHold,
                   mine ? std::string("How long A is held beside a downed player to revive them (0.5 to 10 seconds, "
                                      "as /dbno hold).")
                        : dbno_help,
                   false, dbno_read});
    out.push_back({hearts, Act::kDbnoHearts,
                   mine ? std::string("The hearts a revived player gets back (0.5 to 20, as /dbno hearts).")
                        : dbno_help,
                   false, dbno_read});
    // design-dbno-boss-revive-grow-0142: the native On/Off box, as the Down but not out row.
    const Row boss = Toggle("Longer revives in boss fights", session_.dbno_boss);
    out.push_back({dbno_read ? Info(boss) : boss, Act::kDbnoBoss,
                   mine ? std::string("On: each time the same player goes down again in a boss fight, their revive "
                                      "is held a quarter longer (at most three times as long); back to normal after "
                                      "the fight (as /dbno boss on and /dbno boss off).")
                        : dbno_help,
                   false, dbno_read});
}

constexpr int kHvPages = 7;   // More rules' pages (design-hv-setup-menu-0144: the mode, sides and preset are the setup page's)

namespace {
// The Preset row (coop/protocol/heroes_villains.hpp hv_preset: the setup line names it the same way).
constexpr const auto& kHvPresets = coop::protocol::kHvPresetNames;
coop::protocol::HvSettings HvPreset(int which, const coop::protocol::HvSettings& keep) {
    return coop::protocol::hv_preset(which, keep);
}
int HvPresetOf(const coop::protocol::HvSettings& s) { return coop::protocol::hv_preset_of(s); }
}  // namespace

bool Menu::RaceBlocksHv() const { return options_.race || (InSession() && session_.race); }

namespace {
constexpr int kHvPlayerRows = 5;   // player rows on a setup page's Players page, under Page
// A check as a row's short value (the title's rows are the game's buttons: kTitleRowBytes); the help says it whole.
const char* HvCheckShort(std::uint16_t bit) {
    namespace proto = coop::protocol;
    switch (bit) {
    case proto::kHvCheckNoReady: return "Checking...";
    case proto::kHvCheckNoSpirit: case proto::kHvCheckKinds: return "Pack older";
    case proto::kHvCheckModsPending: return "Reading mods";
    case proto::kHvCheckModsDiffer: return "Mods differ";
    case proto::kHvCheckSeed: return "Other seed";
    case proto::kHvCheckRelease: return "Other release";
    default: return "Not ready";
    }
}

// A player's name on a setup row, cut so name and value fit a title row (the game's button, kTitleRowBytes).
std::string HvRowName(const std::string& name, const std::string& value) {
    return TitleGameName(name, "", 2 + value.size());
}

// The arena's words on the Trial of Courage page (design-rogue-core 3; design-rogue-core-p2-rows-0145 B: the second
// sealed room, GanondorfStage, is "Ganon's Tower").
std::string TrialArenaWords(const std::string& scene) {
    if (scene.empty() || scene == "BarinadeStage" || scene == "StalfosWeakStage") return "Sealed room";
    if (scene == "GanondorfStage") return "Ganon's Tower";
    if (scene == "HyruleField") return "Hyrule Field";
    return scene;
}

std::string TrialClock(std::uint32_t ms) {
    const std::uint32_t s = ms / 1000;
    const std::uint32_t sec = s % 60;
    return std::to_string(s / 60) + (sec < 10 ? ":0" : ":") + std::to_string(sec);
}
}  // namespace

Menu::Line Menu::TrialRow() const {
    const Session::Trial& t = session_.trial;
    if (!t.offered) {   // (an emulator kit: no save-folder switch at run time, design-rogue-core 3)
        Line l{PageRow("Trial of Courage", "Not on this version."), Act::kNone,
               "Trial of Courage needs the game's save folder switch, which this version does not have."};
        l.read = true;
        return l;
    }
    Row r = PageRow("Trial of Courage", t.state == 3   ? "Wave " + std::to_string(t.wave)
                                        : t.state != 0 ? std::string("On")
                                                       : std::string("Off"));
    r.own_value = t.state == 3;   // ("Wave 3": a number, never looked up)
    return {r, Act::kOpenTrial,
            "Waves of enemies in a sealed arena, with a kit you pick. Your story save is not changed."};
}

// Each player's own kit, a guest's too: turned while no run is on, and not while the run we left may take us back (we
// come back with the kit we left with).
bool Menu::TrialKitPick() const {
    const Session::Trial& t = session_.trial;
    return t.shown && t.offered && !TrialOn() && (t.host_state == 0 || t.never_in);
}

void Menu::TrialLines(std::vector<Line>& out) const {
    const Session::Trial& t = session_.trial;
    if (!t.offered) {
        out.push_back({Note("Not on this version."), Act::kNone, {}});
        return;
    }
    {   // design-rogue-field-arena F1: the host (or solo) picks it while no run is on; else the run's, read only
        const bool pick = !TrialOn() && !Guest();
        const std::string scene = !pick                         ? t.arena
                                  : options_.trial_arena.empty() ? std::string("BarinadeStage")
                                                                 : options_.trial_arena;
        Row r = Choice("Arena", TrialArenaWords(scene));
        r.fixed = !pick;
        r.left = r.right = pick;
        Line arena{r, Act::kTrialArena,
                   "Where the run is fought: a sealed room the game itself uses for fights, or a circle in Hyrule "
                   "Field at dusk (a story file that has reached the field)."};
        arena.read = !pick;
        out.push_back(arena);
    }
    if (t.state != 5) {   // design-trial-hero-kits-0153 (not at the result: its lines fill the page, Again keeps the kit)
        const bool pick = TrialKitPick();
        const auto& kit = CoopRogueKits::Of(pick ? CoopRogueKits::ByKey(options_.trial_kit) : t.kit);
        Row r = Choice("Kit", std::string(kit.name));
        r.fixed = !pick;
        r.left = r.right = pick;
        Line line{r, Act::kTrialKit, "Every player picks their own. " + std::string(kit.help)};
        line.read = !pick;
        out.push_back(line);
    }
    if (!TrialOn() && !Guest()) {   // design-trial-arena-shrines-0153: only where it can be turned (a run keeps what it began with)
        out.push_back({Toggle("Shrines", options_.trial_shrines), Act::kTrialShrines,
                       "On: every third wave a lit torch stands far off in the arena. Stand by it to fill it: everyone in the "
                       "run gets a small blessing until the run ends."});
    }
    if (TrialOn()) {
        static constexpr const char* kStates[] = {"Off", "Travelling", "Get ready", "Wave", "Over", "Result", "Going back"};
        const int s = std::clamp(session_.trial.state, 0, 6);
        Row info = s == 3 ? Note("Wave " + std::to_string(t.wave) + "   " + TrialClock(t.elapsed_ms)) : Note(kStates[s]);
        info.own_name = s == 3;
        out.push_back({info, Act::kTrialInfo, {}});
    }
    if (session_.trial.state == 5 && !t.result.empty()) {   // (P1c: the result, design 4.5)
        for (Row& r : NoteRows(t.result, title_)) {
            r.own_name = true;
            out.push_back({std::move(r), Act::kTrialInfo, {}});
        }
        if (t.record) out.push_back({Note("A new record!"), Act::kTrialInfo, {}});
    }
    // design-trial-midrun-players-0152 P3: the run's owner is gone: our own result, then home; with or without a session
    if (session_.trial.state == 5 && !t.orphan.empty()) {
        for (Row& r : NoteRows(t.orphan, title_)) out.push_back({std::move(r), Act::kNone, {}});
        out.push_back({Action("Back", ""), Act::kTrialLeave, "Back to the story file you were playing, as it was saved."});
        return;
    }
    // rca-trial-stale-run-rejoin-0144: whoever is in a run has a row home. A guest that owns its run (back in the
    // session after a lost server or link, another player hosting) keeps End run (Back at the result), never Again or
    // Start run; the guest's page is for the host's run only.
    if (Guest() && !(TrialOn() && t.own)) {
        // (design-official-game-host-rows-0145: a server with no hosting game counts no run: nobody starts one there)
        // design-trial-guest-page-0145 4.2: the guest's lines name the run's state (was one line for every state), and
        // one row takes him back to his story (Leave run, Back at the result) or into the run he left (Rejoin run)
        const int s = std::clamp(t.state, 0, 6);
        if (s == 0 && t.host_state != 0) {
            static constexpr const char* kHostStates[] = {"", "Travelling", "Get ready", "Wave", "Over", "Result",
                                                          "Going back"};
            const int h = std::clamp(t.host_state, 1, 6);
            out.push_back({Note(t.never_in ? "A run is on." : "You left the run."), Act::kNone, {}});
            Row host = Note(std::string("The host's run: ") +
                            (h == 3 ? "Wave " + std::to_string(t.host_wave) : std::string(kHostStates[h])));
            host.own_name = h == 3;
            out.push_back({host, Act::kNone, {}});
            const bool ending = h >= 4;
            out.push_back({Action(t.never_in ? "Join run" : "Rejoin run", "", ending), Act::kTrialRejoin,
                           ending ? std::string("The run is ending: wait for the host's next one.")
                           : t.never_in
                               ? std::string("Saves, then the title screen and your kit. You join at the next "
                                             "wave and get the picks the party has earned.")
                               : std::string("Saves, then the title screen and your kit, fresh. You keep your "
                                             "picks.")});
            return;
        }
        if (s == 0) {
            out.push_back({Note(session_.no_host ? "Not in a game without a host." : "The host starts the run."),
                           Act::kNone, {}});
            return;
        }
        if (s == 6) {
            out.push_back({Note("Back to your story file."), Act::kNone, {}});
            return;
        }
        if (s == 5) {
            out.push_back({Note("The host chooses Again or Back."), Act::kNone, {}});
            out.push_back({Action("Back", ""), Act::kTrialLeave, "Back to the story file you were playing, as it was saved."});
            return;
        }
        out.push_back({Action("Leave run", "", t.trip_busy), Act::kTrialLeave,
                       t.trip_busy ? std::string("Wait: the trip to the arena is under way.")
                                   : std::string("You go back to the story file you were playing, as it was saved. "
                                                 "The run goes on for the others.")});
        return;
    }
    if (session_.trial.state == 5) {
        if (!Guest()) {
            out.push_back({Action("Again", ""), Act::kTrialAgain, "A fresh run from wave 1, with your kit again."});
        }
        out.push_back({Action("Back", ""), Act::kTrialBack, "Back to your story file as it was saved."});
        return;
    }
    if (!TrialOn()) {
        out.push_back({Action("Start run", "", !t.problem.empty()), Act::kTrialStart,
                       t.problem.empty() ? std::string("Saves, goes to the title and loads a run file with "
                                                       "your kit, then the arena. Your story save stays as it was.")
                                         : t.problem});
        return;
    }
    out.push_back({Action("End run", "", session_.trial.state == 6), Act::kTrialEnd,
                   "Ends the run: back to your story file as it was saved."});
}

// design-trial-feats-0153: every feat, its number or Done, and what it gives; the switch over what they give. The same
// for everyone, a guest too (each game its own).
constexpr std::size_t kFeatRows = 5;   // (under Page and Feat rewards: 7 rows)

int Menu::TrialFeatsPages() const {
    return std::max(1, static_cast<int>((session_.trial.feats.size() + kFeatRows - 1) / kFeatRows));
}

void Menu::TrialFeatsLines(std::vector<Line>& out) const {
    const auto& feats = session_.trial.feats;
    const int page = std::clamp(trial_feats_page_, 0, TrialFeatsPages() - 1);
    out.push_back({Choice("Page", std::to_string(page + 1) + "/" + std::to_string(TrialFeatsPages())),
                   Act::kTrialFeatsPage, "Left and Right (or A) turn the page of feats."});
    out.push_back({Choice("Feat rewards", options_.trial_feats_all ? "All open" : "Earned"), Act::kTrialFeatRewards,
                   "Yours alone. Earned: a feat gives its reward once it is done. All open: you have every reward now, "
                   "and the feats still count."});
    const std::size_t from = static_cast<std::size_t>(page) * kFeatRows;
    for (std::size_t i = from; i < feats.size() && i < from + kFeatRows; ++i) {
        const auto at = CoopRogueFeats::IndexOf(feats[i].id);
        if (!at) continue;
        const CoopRogueFeats::Row& feat = CoopRogueFeats::kFeats[*at];
        Row r = Info(Choice(feat.goal, feats[i].done ? std::string("Done")
                                                     : std::to_string(feats[i].have) + " / " + std::to_string(feat.need)));
        r.own_value = !feats[i].done;   // (a number, never looked up)
        if (feats[i].done) r.tint = CoopMenuTint::kGold;
        const std::string gives(CoopRogueFeats::GivesText(feat));
        Line line{r, Act::kNone, std::string(feat.help) + " Gives: " + (gives.empty() ? "a mark on this list." : gives)};
        line.read = true;
        out.push_back(line);
    }
}

int Menu::HvPages() const { return kHvPages; }

int Menu::HvSetupPages() const {
    const int players = std::max<int>(1, static_cast<int>(session_.sides.size()));
    return 1 + (players + kHvPlayerRows - 1) / kHvPlayerRows + 1;   // (the setup, the players, the checklist)
}

std::string Menu::HvNameOf(std::uint8_t number) const {
    for (const auto& p : session_.sides) {
        if (p.number == number) return p.name;
    }
    return "Player " + std::to_string(number);
}

std::string Menu::HvPlaceName(const std::string& scene) const {
    const auto row = coop::protocol::hv_place_row(scene);
    if (!row) return scene;
    const std::string& game = session_.hv_place_names[*row];
    return game.empty() ? std::string(coop::protocol::kHvPlaces[*row].name) : game;
}

// Phase 2: the host's Start waits while its kept place is a dungeon this save has not entered, or no save is in play to
// tell (the server checks only that the place is one it knows: kHvSessionPlace).
std::string Menu::HvPlaceHeld(const std::string& scene) const {
    const auto row = coop::protocol::hv_place_row(scene);
    if (!row) return {};
    if (!session_.hv_entered) return "Load your save first: the Place is checked against it.";
    if ((*session_.hv_entered & (1u << *row)) == 0) {
        return HvPlaceName(scene) + " is not yet entered on this save: pick another Place.";
    }
    return {};
}

// The first failing line of the server's check, as Start's help says it (empty: none). The player's own lines first.
std::string Menu::HvFirstFail(bool test_alone) const {
    namespace proto = coop::protocol;
    if (!session_.hv_preflight) return "Checking every player...";
    const proto::HvPreflight& p = *session_.hv_preflight;
    for (const auto& c : p.players) {
        if (c.player == session_.self_number && c.bits != 0) {
            return proto::hv_check_line(proto::hv_first_bit(c.bits), "", true);
        }
    }
    std::uint8_t session = p.session;
    if (test_alone) session &= static_cast<std::uint8_t>(~proto::kHvSessionAlone);
    if (session != 0) return proto::hv_session_line(static_cast<std::uint8_t>(proto::hv_first_bit(session)));
    for (const auto& c : p.players) {
        if (c.bits != 0) return proto::hv_check_line(proto::hv_first_bit(c.bits), HvNameOf(c.player), false);
    }
    return {};
}

// design-hv-setup-menu-0144: the Heroes vs Villains setup page, from the title's Host a game and from Game modes. The
// mode staged (on), the sides, the rules preset and Start; then the players and the server's checklist. Start is grey
// with the first failing line as its help until every check passes.
void Menu::HvSetupLines(std::vector<Line>& out, bool guest) const {
    namespace proto = coop::protocol;
    const proto::HvSettings& s = guest ? session_.hv : options_.hv;
    const proto::HvStage stage = InSession() ? session_.hv_stage : proto::HvStage::off;
    const bool running = stage == proto::HvStage::started;
    const char* const kHostOnly = "Only the host changes this; it shows what the host chose.";
    const auto help = [&](const char* mine) { return std::string(guest ? kHostOnly : mine); };
    const bool race_blocks = !s.on && RaceBlocksHv();
    const bool trial_blocks = !s.on && TrialOn();   // (design-rogue-core 4.6: one game mode at a time)
    Row on = Choice("Heroes vs Villains", !s.on ? "Off" : running ? "Running" : "Ready to start");
    on.fixed = guest || race_blocks || trial_blocks || running;
    on.left = on.right = !on.fixed;
    const Line mode{on, Act::kHv,
                    help(trial_blocks  ? "Not during a Trial of Courage run."
                         : race_blocks ? "Race mode is on: turn it off first (in a race you host, stop hosting too). The "
                                       "two cannot both be on."
                         : running   ? "Running: Stop it first to turn it off."
                                     : "On: get it ready here, then Start puts it in force for everyone. A Villain is a "
                                       "spirit no enemy sees, who takes over an enemy by touching it and fights the "
                                       "Heroes.")};
    if (!s.on) {
        out.push_back(mode);
        return;
    }
    const int pages = HvSetupPages();
    const int page = std::clamp(hv_setup_page_, 0, pages - 1);
    out.push_back({Choice("Page", std::to_string(page + 1) + "/" + std::to_string(pages)), Act::kHvSetupPage,
                   "Left and Right (or A) turn the page: the setup, the players, the checklist."});
    if (page == 0) {
        out.push_back(mode);
        // Phase 2: where Start sends everyone (Sides is the Players page's first row, so this page stays 7 rows).
        Row place = Choice("Place", s.place.empty() ? std::string("Whole world") : HvPlaceName(s.place));
        place.fixed = guest || running;
        place.left = place.right = !place.fixed;
        out.push_back({place, Act::kHvPlace,
                       guest     ? std::string(kHostOnly)
                       : running ? std::string("Running: a new place counts at the next Start.")
                                 : std::string("Whole world: everyone plays where they are. A dungeon: on Start "
                                               "everyone goes to its entrance, any age. Only dungeons this save has "
                                               "entered.")});
        if (!InSession()) {   // (the lobby's difficulty, picked as it is made: as the Host page's row)
            std::vector<Line> difficulty;
            DifficultyLines(difficulty);
            if (!difficulty.empty()) out.push_back(difficulty.front());
        }
        const int preset = HvPresetOf(s);
        Row rules = Choice("Rules", preset < 0 ? "Custom" : kHvPresets[preset]);
        rules.fixed = guest;
        rules.left = rules.right = !guest;
        out.push_back({rules, Act::kHvPreset,
                       help("Sets the values at once. Casual: the usual. Hunt: tougher Villains. Match: rounds.")});
        out.push_back({PageRow("More rules", ""), Act::kOpenHvRules,
                       "Every value: lives, respawns, rounds, ambush protection, Malice, names."});
        if (guest) {
            const std::string why = HvFirstFail(false);
            out.push_back({Action(running ? "Running" : "Start", "", true), Act::kHvStart,
                           running ? std::string("The host started it; only the host stops it.")
                                   : "Only the host starts it." + (why.empty() ? std::string() : " " + why)});
            return;
        }
        if (!InSession()) {
            out.push_back({Action("Start", "", true), Act::kHvStart,
                           "Start hosting first: then the players join and Start puts it in force."});
            return;
        }
        if (running) {
            out.push_back({Action("Stop", ""), Act::kHvStop,
                           "Stops Heroes vs Villains for everyone: back to Ready to start, the sides kept."});
            return;
        }
        std::string why = HvFirstFail(false);
        if (why.empty()) why = HvPlaceHeld(s.place);
        const bool starting = session_.hv_starting;
        out.push_back({Action(starting ? "Starting..." : "Start", "", starting || !why.empty()), Act::kHvStart,
                       !why.empty() ? why : std::string("Starts Heroes vs Villains for everyone.")});
        const bool alone = session_.hv_preflight &&
                           (session_.hv_preflight->session & proto::kHvSessionAlone) != 0 && HvFirstFail(true).empty() &&
                           HvPlaceHeld(s.place).empty();
        if (alone && !starting) {
            out.push_back({Action("Test alone", ""), Act::kHvTestAlone,
                           "Starts it with nobody else, to try it (the chat says \"hv setup: test alone\")."});
        }
        return;
    }
    if (page < pages - 1) {   // the players: who picks the sides, then each one's side
        const std::size_t from = static_cast<std::size_t>(page - 1) * kHvPlayerRows;
        Row sides = Choice("Sides", s.host_sides ? "Host assigns" : "Players pick");
        sides.fixed = guest;
        sides.left = sides.right = !guest;
        out.push_back({sides, Act::kHvSides,
                       help("Players pick: each player picks Hero or Villain. Host assigns: the host sets every side "
                            "on the rows below, past the Villains number too.")});
        if (session_.sides.empty()) {   // (the title, before hosting: only you)
            out.push_back({Info(Choice("You", "Hero")), Act::kNone, "Players join once you host; each starts a Hero."});
            return;
        }
        for (std::size_t i = 0; i < kHvPlayerRows && from + i < session_.sides.size(); ++i) {
            const auto& p = session_.sides[from + i];
            const char* side = p.side == proto::HvSide::villain ? "Villain" : "Hero";
            if (!guest && s.host_sides && !running) {
                const auto act = static_cast<Act>(static_cast<int>(Act::kHvAssign1) + static_cast<int>(i));
                out.push_back({Choice(HvRowName(p.name, side), side), act, "This player's side: Left, Right or A switches it."});
            } else if (p.number == session_.self_number && !s.host_sides) {
                Row r = Choice(HvRowName(p.name, side), side);
                r.left = r.right = true;
                out.push_back({r, Act::kHvSide,
                               "Your side. Hero: you play Link. Villain: a spirit no enemy sees, who takes over an "
                               "enemy by running into it (as /side villain). The host sets how many may be Villains."});
            } else {
                out.push_back({Info(Choice(HvRowName(p.name, side), side)), Act::kNone,
                               s.host_sides ? "Sides: Host assigns. The host picks the sides."
                                            : "Each player picks their own side."});
            }
        }
        return;
    }
    // The checklist: the server's check, the failing lines first (yours first, each the fix itself as the row: a title
    // row's 40 bytes, hv_check_line), else every player ready; last, Copy setup (Phase 3).
    if (!InSession()) {
        out.push_back({Info(Choice("Checklist", "Not hosting")), Act::kNone,
                       "Once you host, every player's pack, mods and co-op release are checked here."});
        return;
    }
    const Line copy{Action("Copy setup", ""), Act::kHvCopy,
                    running ? std::string("Copies the \"hv setup:\" line every log got on Start: paste it with a report.")
                            : std::string("Copies the setup as one \"hv setup:\" line (ready to start): paste it with a "
                                          "report.")};
    if (!session_.hv_preflight) {
        out.push_back({Info(Choice("Checklist", "Checking...")), Act::kNone, "The server checks every player."});
        out.push_back(copy);
        return;
    }
    const proto::HvPreflight& p = *session_.hv_preflight;
    constexpr std::size_t kRows = 5;   // (under Page, over Copy setup: 7 rows)
    std::vector<Line> rows;
    for (std::uint8_t bit = 1; bit != 0 && bit <= proto::kHvSessionPlace; bit = static_cast<std::uint8_t>(bit << 1)) {
        if ((p.session & bit) == 0) continue;
        rows.push_back({Info(Choice("Game", bit == proto::kHvSessionAlone ? "Alone" : "Not ready")), Act::kNone,
                        proto::hv_session_line(bit)});
    }
    const auto player_rows = [&](bool own) {
        for (const auto& c : p.players) {
            if ((c.player == session_.self_number) != own || c.bits == 0) continue;
            for (std::uint16_t bit = 1; bit <= proto::kHvCheckAll; bit = static_cast<std::uint16_t>(bit << 1)) {
                if ((c.bits & bit) == 0) continue;
                const std::string line = proto::hv_check_line(bit, HvNameOf(c.player), own);
                if (own) {   // (what to change, as the row: "Your mods differ: open the Mods tab"; once each)
                    const bool told = std::any_of(rows.begin(), rows.end(), [&](const Line& l) { return l.row.name == line; });
                    if (!told) rows.push_back({Info(Choice(line, "")), Act::kNone, line + "."});
                    continue;
                }
                const char* value = HvCheckShort(bit);
                rows.push_back({Info(Choice(HvRowName(HvNameOf(c.player), value), value)), Act::kNone, line});
            }
        }
    };
    player_rows(true);
    player_rows(false);
    if (rows.empty()) {
        out.push_back({Info(Choice("All players ready", "")), Act::kNone, "Every check passed: Start is open."});
        for (const auto& c : p.players) {
            if (out.size() >= 2 + kRows) break;
            out.push_back({Info(Choice(HvRowName(HvNameOf(c.player), "Ready"), "Ready")), Act::kNone, "Ready."});
        }
        out.push_back(copy);
        return;
    }
    const std::size_t more = rows.size() > kRows ? rows.size() - (kRows - 1) : 0;
    if (more != 0) rows.resize(kRows - 1);
    out.insert(out.end(), rows.begin(), rows.end());
    if (more != 0) {
        out.push_back({Info(Choice("And more", std::to_string(more))), Act::kNone, "Fix the lines above first."});
    }
    out.push_back(copy);
}

void Menu::HvLines(std::vector<Line>& out, bool guest) const {
    // Heroes vs Villains' More rules (docs/heroes-villains.md "Host options"): the host's own values count at once
    // (the server takes them; a change in a round at the next round); a guest sees the host's, fixed.
    namespace proto = coop::protocol;
    const proto::HvSettings& s = guest ? session_.hv : options_.hv;
    const char* const kHostOnly = "Only the host changes this; it shows what the host chose.";
    const auto help = [&](const char* mine) { return std::string(guest ? kHostOnly : mine); };
    const auto count = [](int v) { return v == proto::kHvUnlimited ? std::string("Unlimited") : std::to_string(v); };
    const auto choice = [&](const char* name, std::string value, Act act, const char* what) {
        Row r = Choice(name, std::move(value));
        r.fixed = guest;
        r.left = r.right = !guest;
        out.push_back({r, act, help(what)});
    };
    const auto toggle = [&](const char* name, bool v, Act act, const char* what) {
        Row r = Toggle(name, v);
        r.fixed = guest;
        out.push_back({r, act, help(what)});
    };
    // Pages of at most 7 rows, the Page row first (Find a game's): the page turns with Left, Right or A.
    const int page = std::clamp(hv_page_, 0, HvPages() - 1);
    out.push_back({Choice("Page", std::to_string(page + 1) + "/" + std::to_string(HvPages())), Act::kHvPage,
                   "Left and Right (or A) turn the page of Heroes vs Villains values."});
    if (page == 0) {
        choice("Villains", s.villains == 0 ? std::string("Automatic") : std::to_string(s.villains), Act::kHvVillains,
               "How many may be Villains at once (1 to 15). Automatic: one for every two Heroes. Lowered: the newest "
               "Villains become Heroes.");
        choice("Villain lives", count(s.villain_lives), Act::kHvLives,
               "How many taken enemies a Villain may lose (1 to 20, or Unlimited).");
        return;
    }
    if (page == 1) {
        choice("Hero respawns",
               s.hero_respawns == proto::kHvByMode ? std::string("Automatic") : count(s.hero_respawns),
               Act::kHvRespawns,
               "How often a Hero may come back after being taken out (0 to 20, or Unlimited). Automatic: unlimited "
               "in free play, 3 in rounds.");
        toggle("Friendly fire", s.friendly_fire, Act::kHvFriendlyFire,
               "On: Heroes can hurt each other. Villains never hurt each other.");
        choice("Bonus life", std::to_string(s.bonus_pct) + "%", Act::kHvBonus,
               "Extra life a taken enemy gets, as a part of its own (0 to 400%).");
        const auto seconds = [](int n) { return std::to_string(n) + (n == 1 ? " second" : " seconds"); };
        choice("Respawn time", seconds(s.eject_s), Act::kHvEject,
               "How long a Villain waits to take another enemy after theirs was beaten (0 to 60 seconds).");
        choice("Wait after leaving", seconds(s.leave_s), Act::kHvLeave,
               "How long a Villain waits to take another enemy after leaving one (0 to 30 seconds).");
        choice("Wait between hops", seconds(s.hop_s), Act::kHvHop,
               "How long a Villain's spirit waits to hop to the next Hero again (0 to 30 seconds).");
        return;
    }
    if (page == 5) {   // Ambush protection: how fair a take is to the Heroes
        toggle("Ambush protection", s.ambush, Act::kHvAmbush,
               "On: no take of an enemy that is fighting or watching a Hero. Off: such an enemy may be taken.");
        if (s.ambush) {
            choice("Fight lock time", std::to_string(s.lock_s) + " s", Act::kHvLock,
                   "How long after its fight an enemy still cannot be taken (0 to 30 seconds).");
            choice("Counts as engaged",
                   s.engaged == proto::HvEngaged::chasing ? "Chasing a Hero" : "Noticed any player",
                   Act::kHvEngaged,
                   "Noticed any player: any fight, or a Hero it watches. Chasing a Hero: only one going after a Hero.");
        }
        choice("No takes near a Hero", s.near_m == 0 ? std::string("Off") : std::to_string(s.near_m) + " m",
               Act::kHvNear, "No takes this near a Hero (0 to 30 m).");
        toggle("Protect weak Heroes", s.protect, Act::kHvProtect,
               "On: no takes within 6 m or more of a Hero who is downed, talking, away or just back.");
        choice("Respawn grace", std::to_string(s.grace_s) + " s", Act::kHvGrace,
               "How long a Hero just back up is safe from Villain hits and counts as weak (0 to 10 seconds).");
        return;
    }
    if (page == 6) {   // Malice: what a Villain spends to raise an enemy
        toggle("Malice spawns", s.malice, Act::kHvMalice,
               "On: a Villain earns Malice and spends it (Y) to raise one more enemy beside the one they fly at.");
        if (!s.malice) return;
        choice("Starting raises", std::to_string(s.malice_start), Act::kHvMaliceStart,
               "How many raises a new Villain has (0 to 3; a Villain holds at most 3).");
        choice("A raise by time", s.malice_s == 0 ? std::string("Off") : std::to_string(s.malice_s) + " s",
               Act::kHvMaliceTime, "How many seconds earn a Villain one raise on their own.");
        choice("Malice for a loss", std::to_string(s.malice_loss_pct) + "%", Act::kHvMaliceLoss,
               "How much of a raise a Villain gets when their enemy is beaten.");
        choice("Malice for a hit", std::to_string(s.malice_hit_pct) + "%", Act::kHvMaliceHit,
               "How much of a raise a Villain gets for a hit on a Hero.");
        return;
    }
    if (page == 3) {   // more of how a round goes
        if (s.rounds) {
            toggle("Infection", s.infection, Act::kHvInfection,
                   "Rounds: a Hero taken out joins the Villains until the round ends. With none left, the Villains win.");
            toggle("Bound to one area", s.round_area, Act::kHvArea,
                   "Rounds: bound to the area or dungeon the host starts in. A Hero away for 30 seconds is out.");
            toggle("Swap sides", s.swap_sides, Act::kHvSwap,
                   "Rounds: after a round with a winner, others get to be the Villains (not with Host assigns).");
        }
        toggle("Hearts for a banish", s.banish_hearts, Act::kHvHearts,
               "Heroes near a beaten Villain's enemy get some hearts back.");
        toggle("Round score", s.score, Act::kHvScore,
               "At a round's end, who banished Villains and who was taken out.");
        toggle("Banners and fanfares", s.fanfare, Act::kHvFanfare,
               "The game's own banner and sound for a banish and a round's end.");
        return;
    }
    if (page == 4) {   // what the sides can do to, and see of, each other
        choice("Spirit look", s.navi_look ? "Navi" : "Fairy", Act::kHvLook,
               "What a Villain with no enemy looks like: a healing fairy, or their Navi in a Villain colour.");
        toggle("Villains see Hero names", s.see_heroes, Act::kHvSeeHeroes,
               "On: Villains see the Heroes' name tags, through walls too. Off: Villains see no Hero name tags.");
        choice("Show Villain names",
               s.show_names == proto::HvNames::always  ? "Always"
               : s.show_names == proto::HvNames::never ? "Never"
                                                       : "After first hit",
               Act::kHvShowNames,
               "When Heroes see who is in an enemy. After first hit: once a hit lands either way. The Lens always "
               "shows it.");
        choice("Takeover warning",
               s.warn == proto::HvWarn::off    ? "Off"
               : s.warn == proto::HvWarn::glow ? "Sound + glow"
                                               : "Sound",
               Act::kHvWarn, "What Heroes get when an enemy is taken: nothing, a sound, or a sound and a glow.");
        choice("Takeover wind-up", std::to_string(s.windup_s) + " s", Act::kHvWindup,
               "How long a taken enemy holds still before the Villain can move it (0 to 3 seconds).");
        return;
    }
    toggle("Rounds", s.rounds, Act::kHvRounds,
           "Off: free play, no score. On: the host starts a round (/round start); the Heroes or the Villains win it.");
    if (!s.rounds) return;
    choice("Round goal", s.goal == proto::RoundGoal::banish ? "Banish" : "Survive", Act::kHvGoal,
           "Survive: the Heroes win if one is up when the time runs out. Banish: the Heroes win when every Villain "
           "has lost every life.");
    choice("Round length", std::to_string(s.round_min) + " min", Act::kHvRoundMin,
           "How long a round lasts (2 to 60 minutes).");
    if (InSession() && session_.hosting) {   // (the host only: as /round start and /round stop)
        out.push_back({Action(session_.round_running ? "Stop round" : "Start round", ""), Act::kHvRoundGo,
                       session_.round_running ? "Ends the round now, with no winner (as /round stop)."
                                              : "Starts a round for everyone, with the values above (as /round "
                                                "start)."});
    }
}

std::size_t Menu::HostRulesRow() const {
    if (page_ != Page::kSettings) return 0;
    const auto lines = Lines();
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].act == Act::kGameKind) return i;
    }
    return 0;
}

std::vector<Menu::Line> Menu::Lines() const {
    // (fix-host-migration-page-0141: the role, RoleOf. A migrated host is a host here, with the rights the server gives it;
    // `own`: this game's own server, whose rows (code, password, port, Stop hosting) a migrated host does not have)
    const Role role = RoleOf(session_);
    const bool mine = InSession() && !session_.by_launcher;
    const bool host_now = role == Role::kHostNow;
    const bool own = mine && role == Role::kHost;
    const bool host = own || (mine && host_now), guest = Guest();
    std::vector<Line> out;
    switch (page_) {
    case Page::kMain:
        // Co-op that came with the game's start: both rows still open their page, which says so (a press must never
        // do nothing; the owner, 2026-11-19).
        // (every row says where it stands in its value cell, and the arrow after it says it opens a page: the cell is
        // never left empty, owner photo 2026-11-19)
        // (design-menu-ux 3.1: five rows that keep their place; only rows 1 and 2 change with a game)
        // design-host-approval-unanswered P2: on the title (no - menu there) a player asking to join this host comes
        // first, the answer itself as the title's Host page's row (the five rows below keep their order)
        if (title_ && session_.state == State::kHosting && !session_.asking.empty()) {
            const std::string& who = session_.asking.front();
            out.push_back({NamedAction("Let in ", who, "", ""), Act::kLetIn, CoopI18n::TrAround("", who, " asks to join your game."), true});
        }
        if (InSession()) {
            out.push_back({PageRow("Your game", session_.hosting ? (session_.state == State::kHosting ? "Hosting" : "Starting...")
                                                : host_now                         ? "Hosting"
                                                : session_.state == State::kJoined ? "Joined" : "Joining..."),
                           Act::kOpenYourGame,
                           session_.hosting ? "The invite code, who is in, the join password, the rules, and Stop hosting."
                           : host_now       ? "You host this game: who is in, the rules, Auto-rejoin, and Leave the game."
                                            : "Your friend's game: resync, Auto-rejoin, and Leave the game."});
            if (session_.hosting) {   // (M11: only the host has a code to give; a guest's next button is Local co-op)
                out.push_back({PageRow("Invite a friend", "Code"), Act::kOpenInvite,
                               "Copies the invite code your friends paste in Join a game."});
            }
        } else {
            out.push_back({PageRow("Host a game", "Off"), Act::kOpenHost,
                           "Starts a game on this PC and makes a code. Friends paste it in Join a game."});
            out.push_back({PageRow("Join a game", "Off"), Act::kOpenJoin,
                           "Joins a friend's game with their code. You play on their save; yours are not touched."});
            if (session_.title_row && !title_) out.push_back({Action("Title screen", ""), Act::kToTitle, kTitleRowHelp});
        }
        if (InSession() && local_.asked == 0 && local_.player < kLocalFewest) {   // (a friend's game or an online one:
                                                                                  // local co-op hosts its own)
            out.push_back({PageRow("Local co-op", "Leave game first"), Act::kOpenLocal, kLocalLeaveHelp});
        } else {
            out.push_back({PageRow("Local co-op", "2 players"), Act::kOpenLocal, kLocalHelp});
        }
        if (snail_home_) {   // (one home: Character Select's Customize screen; the page keeps Your name)
            out.push_back({PageRow("Customize Link", "Characters tab"), Act::kOpenCustomize, kSnailHomeNote});
        } else {
            out.push_back({PageRow("Customize Link", "Colours"), Act::kOpenCustomize, kCustomizeHelp});
        }
        if (!models_.empty()) {   // design-custom-models-0145 phase 2: your custom model (the kit's coop-models)
            out.push_back({Choice("Model", model_.empty() ? std::string("Link") : model_), Act::kModel,
                           "Your Link as a custom model from your coop-models folder, from the next start. Players with "
                           "the same model installed see it; the others see Link."});
            // (not beside the Title screen row: the page is <= 7 rows)
            if (!SameModel(model_, model_worn_) && !(session_.title_row && !title_ && !InSession())) {
                out.push_back({Action("Restart to wear it", model_restart_armed_ ? std::string("Press again") : std::string()),
                               Act::kModelRestart,
                               "The model applies at the next start. Press twice to restart the game now (save first)."});
            }
        }
        // design-ingame-bug-report-0153: over Settings, where the page's 7 rows have the room (a custom model's Restart
        // row or the title's extra rows take it for a while; the key opens the page all the same)
        if (report_.here && out.size() + 2 + (title_ && !InSession() && session_.trial.shown ? 1 : 0) <= 7) {
            // (another player's report went out: the row's own name says so, the - menu's buttons show names only)
            if (report_.with.empty()) {
                out.push_back({PageRow("Report a problem", ""), Act::kOpenReport, kReportHelp});
            } else {
                out.push_back({PageRow("Add your report", ""), Act::kOpenReport,
                               CoopI18n::TrAround("", report_.with, " sent a problem report. Add yours, so the team sees both sides."),
                               true});
            }
        }
        out.push_back({PageRow("Settings", ""), Act::kOpenSettings, kSettingsHelp});   // (M17: a button, no value)
        // design-rogue-core P1b: on the title (no file played, no Game rules page there) Trial of Courage starts from
        // here too, with no Host or Join; the pause tab reaches it by Game rules > Game modes.
        // (not with LICHII_COOP_TRIAL=0)
        if (title_ && !InSession() && session_.trial.shown) out.push_back(TrialRow());
        break;
    case Page::kHost: {
        const bool typing_port = typing_ && typing_act_ == Act::kHostPort;
        const std::string port_value = typing_port ? port_text_ + "_" : std::to_string(options_.host_port);
        if (title_ && !session_.by_launcher) {
            TitleHostLines(out, own, guest || (mine && host_now));   // (the title's Host page: a server of this game's own)
            break;
        }
        if (session_.by_launcher) {
            LauncherLines(out);
        } else if (host) {
            YourGameLines(out, true);
        } else {
            const GameKind kind = NextKind();
            // (design-trial-midrun-players-0152 P3: not in a run, solo or a session's result: the run's saves are its own)
            out.push_back({Action("Start hosting", "Start", session_.by_launcher || guest || TrialOn()), Act::kStartHost,
                           TrialOn() ? CoopRogue::kNotInRunLine
                           : kind == kKindPublic ? "Starts a public game on this PC: it shows in Public games, and anyone can join without a password."
                           : kind == kKindSteam ? "Starts a game on this PC that only your Steam friends see and join."
                                                : "Starts a game on this PC and makes a code for your friends."});
            out.push_back({Choice("Who can join", kind == kKindSteam    ? "Steam friends only"
                                                  : kind == kKindPublic ? "Anyone (public list)"
                                                                        : "Friends with the code"),
                           Act::kGameKind, KindHelp(kind)});
            if (kind == kKindPublic) {
                out.push_back({Action("Room name", typing_ && typing_act_ == Act::kRoom ? options_.relay_room + "_"
                                                   : options_.relay_room.empty()        ? Ph("None")
                                                                                        : options_.relay_room),
                               Act::kRoom,
                               "Your public game's name in Public games: 3 to 24 letters, digits, - or _. A ready one is offered; change it if you like."});
            }
            out.push_back({Choice("Players", std::to_string(options_.max_players)), Act::kPlayers,
                           "The most players in your game, you included."});
            out.push_back({Toggle("Approve joins", ApproveJoinsChoice()), Act::kApproveJoins,
                           "On: you let in each player who asks to join (Let in or Refuse on Your game)."});
            out.push_back({PageRow("Game rules", ""), Act::kOpenRules, kNextHostRules});
            if (rando_shortcut_ && !title_) {   // (design-rando-settings-menu-0143 phase 5, Q4: the seed's home is the Mods tab)
                out.push_back({PageRow("Randomizer settings", "Mods tab"), Act::kOpenRando,
                               "The randomizer's seed and settings for your game: the Mods tab, OoT Remake Randomizer."});
            }
        }
        break;
    }
    case Page::kJoin:
        if (seed_offer_) {   // (seed gate: the refused join's offer, until it is answered)
            SeedOfferLines(out);
            break;
        }
        if (title_ && !session_.by_launcher && !guest && !host_now) {
            TitleCodeLines(out, host);
            break;
        }
        if (session_.by_launcher) {
            LauncherLines(out);
        } else if (guest || host_now) {
            YourGameLines(out, host_now);
        } else {
            // design-native-tabs-redesign P2 (M12, N8): five rows at most, the same shape whatever was typed: Paste
            // code and join (the cursor), Join NAME again, the two lists and Type an address, each a page of its own
            const bool off = host;
            // (the last join's answer, a refusal, as a line of the page; gone with the next press)
            if (TurnedAway(note_)) out.push_back({TurnedAwayRow(note_[0], title_), Act::kNone, {}});
            if (session_.saving) {
                out.push_back({Action("Cancel join", ""), Act::kLeave, "Stays in your game: nothing is joined."});
            } else if (session_.unsaved) {
                out.push_back({Action("Join without saving", "Join", off), Act::kJoinUnsaved,
                               "Joins now. What you did since your last save is lost."});
            }
            out.push_back({Action("Paste code and join", "Paste", off), Act::kPasteJoin,
                           session_.save_first ? kPasteSavesHelp
                                               : "Pastes the invite code or address your friend sent you and joins their game."});
            if (!rejoin_code_.empty()) {
                out.push_back({NamedAction("Join ", rejoin_host_, " again", "Join", off), Act::kRejoin,
                               session_.save_first && !session_.rejoin_keeps
                                   ? kRejoinSavesHelp
                                   : "Joins the last game you were in, with the same code. It works while your friend is still "
                                     "hosting that game."});
            }
            // (a list's count once it was heard: the kind listed last; the other says nothing until it is opened)
            const auto count = [this](bool online) {
                return section_ == (online ? Section::kPublic : Section::kNear) && !found_.empty() ? std::to_string(FoundShown().size())
                                                                                 : std::string();
            };
            // (design-lobby-sections-0144: the sections, Friends first; each opens the one Find page, whose Section
            // row flips between them. Without the Steam link: today's two rows)
            if (session_.steam_link) {   // (design-steam-relay-0144 phase 2: only with the Steam link program here)
                out.push_back({PageRow("Friends", section_ == Section::kFriends && !found_.empty()
                                                      ? std::to_string(FoundShown().size())
                                                      : std::string(), off),
                               Act::kOpenSteam,
                               "Your Steam friends who host a co-op game, joined through Steam (Steam must be open). "
                               "No address is shared."});
            }
            out.push_back({PageRow("Games near you", count(false), off), Act::kOpenNear,
                           "The games hosted on your home network."});
            out.push_back({PageRow("Public games", count(true), off), Act::kOpenPublic,
                           "The public games on your relay: anyone can join them."});
            const bool code_in = join_ip_.empty() && !Trim(join_).empty();   // (an invite code pasted: shown here)
            out.push_back({PageRow("Type an address", code_in ? ShownCode(std::string(Trim(join_))) : join_ip_, off),
                           Act::kOpenAddress,
                           "A room name, or the host's IP address or PC name, with its port and the join password."});
        }
        break;
    case Page::kAddress:   // (P2: Join a game > Type an address: the address, its port, the password, Join)
        if (session_.by_launcher) {
            LauncherLines(out);
            break;
        }
        if (TurnedAway(note_)) out.push_back({TurnedAwayRow(note_[0], title_), Act::kNone, {}});
        JoinFormLines(out, host);
        break;
    case Page::kFind: {
        if (title_) {   // (the title's Browse games: its own shape, its Section row first with the Steam link)
            TitleListLines(out, host || session_.by_launcher);
            break;
        }
        // (P2: Games near you or Public games: List options first, then the games, a page of them.
        // design-lobby-sections-0144: the Section row on top, Left/Right the next list)
        if (SectionRow()) {
            out.push_back({Choice("Section", SectionName()), Act::kFindList,
                           "Left and Right: Friends, Games near you or Public games."});
        }
        out.push_back({PageRow("List options", find_search_.empty() ? std::string() : find_search_), Act::kOpenFindOptions,
                       "A search, what to show and the order, and Refresh."});
        FoundLines(out);
        break;
    }
    case Page::kFindOptions: {   // (P2: a list's options; which list is the Join page's row that opened it)
        out.push_back(SearchLine());
        out.push_back({Choice("Show", CoopBrowse::FilterWords(find_filter_)), Act::kFindFilter,
                       "All games; only the ones you can join (your version, room for one more); or every game of "
                       "your version."});
        out.push_back({Choice("Sort", CoopBrowse::SortWords(find_sort_)), Act::kFindSort,
                       "The most players first, the fewest first, or by name."});
        out.push_back({Action("Refresh", "Ask again"), Act::kFindRefresh,
                       section_ == Section::kFriends  ? "Asks Steam again which friends host a game."
                       : section_ == Section::kPublic ? "Asks the relay for its public rooms again."
                                    : "Forgets the games heard and listens again: the ones still hosting come back "
                                      "within 2 seconds."});
        break;
    }
    case Page::kLocal:
        if (local_.offered || local_.player >= kLocalFewest) {
            LocalLines(out);
            break;
        }
        // (no launcher to start the others from here: a Linux game, a game with no kit, a Nucleus Co-op instance:
        // the steps by hand)
        out.push_back({Note("Split screen (experimental): two games."), Act::kNone, {}});
        out.push_back({Note("1. Two kits (or Nucleus), started once."), Act::kNone, {}});
        out.push_back({Note("2. A controller each: Settings, Controls"), Act::kNone, {}});
        out.push_back({Note("3. Host in one game, Join in the other."), Act::kNone, {}});
        // (the kit ships no copy of play-lan.md: SETUP.md (SETUP-LINUX.md) links it; fix-menu-nits-pages-0141 M7)
        out.push_back({Note("Steps: docs/play-lan.md on our GitHub."), Act::kNone, {}});
        break;
    case Page::kCommands: {
        const std::string key = ChatKeyWords(options_.chat_key);
        out.push_back({Action("Open the chat", key), Act::kCommand,
                       key == "Off" ? "The chat key is off. To chat, choose a key in Settings, You, Chat key."
                                    : "Press " + key + " to chat; Enter sends, Esc closes. Another key: Settings, You, "
                                      "Chat key."});
        for (const Command& c : Commands()) {
            out.push_back({Action(c.typed), Act::kCommand, c.help});
        }
        out.push_back({Action("Villain: left stick", "Leave, hop"), Act::kCommand,
                       "Press the left stick in to leave an enemy or hop to the next Hero. Hold it: the nearest Hero."});
        break;
    }
    case Page::kSetYou: case Page::kSetVoice: case Page::kSetControls: case Page::kSetMap: case Page::kSetHosting:
    case Page::kSetGame:   // (the old Settings list, one group of it: SettingsGroup)
        out.push_back({Action("Your name", typing_ && typing_act_ == Act::kName ? options_.name + "_" : options_.name),
                       Act::kName,
                       "The name the other players see: 1 to 16 characters."});
        if (!snail_home_) {   // (with Character Select's code in the game his Customize screen is the tunic's one home)
            out.push_back({Choice("Link's look", options_.colour.empty() ? std::string("By player number") : options_.colour),
                           Act::kLook,
                           "The colour of your Link's tunic and cap, as you and the other players see it. By player "
                           "number: each player's own colour."});
        }
        out.push_back({Choice("Players when you host", std::to_string(options_.max_players)), Act::kPlayers,
                       "The most players in a game you host, you included."});
        out.push_back({Action("Port when you host",
                              typing_ && typing_act_ == Act::kHostPort ? port_text_ + "_"
                                                                       : std::to_string(options_.host_port)),
                       Act::kHostPort,
                       "The UDP port your game listens on when you host (default 27510). Type a number from 1 to "
                       "65535."});
        out.push_back({Action("Relay", typing_ && typing_act_ == Act::kRelay ? options_.relay + "_"
                                       : options_.relay.empty() || options_.relay == CoopTitleMenu::kDefaultRelay
                                           ? Ph(CoopTitleMenu::kDefaultRelayName)
                                           : options_.relay),
                       Act::kRelay,
                       "The relay that finds rooms by name and lists public rooms. Squadala's own is built in; type "
                       "another (host or host:port) to use it instead. Cleared: Squadala's again. A change while you "
                       "host applies at your next Host."});
        out.push_back({Action("Room name", typing_ && typing_act_ == Act::kRoom ? options_.relay_room + "_"
                                           : options_.relay_room.empty()        ? Ph("None")
                                                                                : options_.relay_room),
                       Act::kRoom,
                       "Your room's name on the relay when you host: 3 to 24 letters, digits, - or _. Friends type "
                       "it to join. Empty: a join code instead. A change while you host applies at your next Host."});
        out.push_back({Toggle("List my room", options_.list_room), Act::kListRoom,
                       "When you host with a room name, the room shows on your relay's public list (Browse games), so "
                       "players can pick it. Never your join password. Off: only players who know the name find it."});
        out.push_back({Toggle("Auto-rejoin", options_.auto_rejoin), Act::kAutoRejoin,
                       "Joins your last friend's game again by itself: a few seconds after the game starts, and when "
                       "the connection drops without you leaving. Off: you join again yourself."});
        out.push_back({Toggle("Match the host's mods", options_.match_host_mods), Act::kMatchMods,
                       "On: mods that change the game are switched to the host's when you join, and come back when you "
                       "host or play alone. Looks and sound mods always stay yours. Public games need this on."});
        out.push_back({Toggle("Come back where I left", options_.come_back), Act::kComeBack,
                       "When you join a friend's game again, you go back to where you were in it (within a day), "
                       "not where the host's save starts. Off: where the host's save starts."});
        out.push_back({Choice("Damage taken", std::to_string(options_.damage_taken) + "%"), Act::kDamageTaken,
                       "How much of an enemy's hit your own Link takes. Only yours: nobody else changes."});
        out.push_back({Choice("Password on this network", options_.same_network_open ? "Not needed" : "Needed"),
                       Act::kSameNetwork,
                       "Not needed: when you host, players from a private address join without the join password. "
                       "Only on a network you trust: a tunnel, a VPN or a port forward can bring others in that way."});
        // design-perma-ban-0144 Phase 2 (Settings > Hosting; also under Approve joins on Your game > Who can join).
        out.push_back({Toggle("Ask about new players", options_.ask_new_players), Act::kAskNewPlayers,
                       "On: once you have banned someone, a player you have not played with for 10 minutes waits until you let "
                       "them in (Let in on Your game, or /allow and /deny in the chat). Applies at your next Host."});
        {
            const char* voice_help = "Talk with players near your Link through your microphone; they sound quieter the "
                                     "farther away they are. Off: you neither send nor hear voices.";
            if (local_seat_) {   // (off for the run whatever the row says: a value to read, as a guest's host rules)
                out.push_back({Info(Toggle("Proximity voice chat", false)), Act::kVoice, kGame1HasVoice, false, true});
            } else if (options_.voice && !voice_note_.empty()) {   // (row 229: a microphone that reaches nobody says so)
                out.push_back({Toggle("Proximity voice chat", options_.voice), Act::kVoice,
                               CoopI18n::Tr(voice_help) + " " + CoopI18n::Tr(voice_note_), true});
            } else {
                out.push_back({Toggle("Proximity voice chat", options_.voice), Act::kVoice, voice_help});
            }
        }
        if (options_.voice && !local_seat_ && microphones_) {
            out.push_back({Choice("Microphone", MicWords(options_.voice_mic, *microphones_, voice_words_)), Act::kMic,
                           "The microphone your voice is recorded from. Default: the one Longshot's Insert menu "
                           "chooses (Gameplay: Microphone), the Ocarina's too. Left and Right go through the "
                           "microphones plugged in now. One unplugged: the others hear nothing until it is back."});
        }
        if (options_.voice && !local_seat_) {
            // The table's words around the key (data), put together here: "Push to
            // talk (T)" as one line of a table would need the key inside it.
            const std::string mode =
                options_.voice_ptt ? CoopI18n::Tr("Push to talk") + " (" + options_.voice_key + ")"
                                   : CoopI18n::Tr("Open mic");
            // The help has the key in it twice, so its two halves are put
            // together around the key: neither is a line of the table alone.
            const std::string voice_help =
                CoopI18n::Tr("Open mic: you are heard whenever you speak (silence and quiet noise are not sent).") +
                " " + CoopI18n::Tr("Push to talk: only while you hold") + " " + options_.voice_key + ". " +
                CoopI18n::Tr("On speakers, not headphones? Push to talk keeps the others' voices from coming back to "
                             "them through your microphone.");
            out.push_back({Choice("Voice mode", mode), Act::kVoiceMode, voice_help});
        }
        out.push_back({Choice("Chat key", ChatKeyWords(options_.chat_key)), Act::kChatKey,
                       "The key that opens the chat box in the game. Off: no chat box."});
        if (!controller_row_.empty()) {
            out.push_back({InputChoice("Controller", controller_row_), Act::kController,
                           "Which controller this game reads: all of them (only while its window is in front), one "
                           "of them (also behind another window: two games on one PC, each with its own), or none."});
        }
        if (!keyboard_row_.empty()) {
            out.push_back({InputChoice("Keyboard and mouse", keyboard_row_), Act::kKeyboard,
                           "Window in front: the keyboard and mouse count while this game's window is in front. Also "
                           "in background: the keys count behind other windows too. Off: neither (a controller "
                           "only)."});
        }
        out.push_back({Toggle("Show players on map", options_.map_players), Act::kMapPlayers,
                       "The other players as arrows in their colours on the minimap and on the Map page's area and "
                       "dungeon maps (not the world map). Off: neither shows them."});
        out.push_back({Toggle("Names on map", options_.map_names), Act::kMapNames,
                       "Each player's name beside their arrow on the maps. Off: the arrows only."});
        // player-markers-toggle-0144: this screen only, never sent; a Heroes vs Villains rule that hides a tag stays
        // (the switch only takes markers away: CoopHook::KeepShownTags).
        out.push_back({Toggle("Name tags", options_.name_tags), Act::kNameTags,
                       "The other players' names over their heads. Off: you see no name tags; nothing changes for "
                       "the others."});
        out.push_back({Choice("Party health", options_.party_bar ? "Bar" : "Hearts"), Act::kPartyHealth,
                       "The other players' health at the left of the screen: rows of hearts, or one small bar each. "
                       "Your own hearts stay as they are."});
        // (on the Map page with Party health since the Game page is full: design-mods-in-multiplayer-0152)
        out.push_back({Toggle("Enemy hearts", options_.enemy_hearts), Act::kEnemyHearts,
                       "While you Z-target an enemy, its life as hearts at the top of the screen, counted in hits at "
                       "this difficulty. Only on your screen."});
        if (!models_.empty()) {   // (design-custom-models-0145 phase 2)
            out.push_back({Toggle("Show others' custom models", options_.others_models), Act::kOthersModels,
                           "Other players in a custom model you have installed too show as that model. Off: they "
                           "show as Link. From the next start."});
        }
        if (char_ages_.shown) {   // a Character Select pick per age (coop_char_ages.h)
            out.push_back({Toggle("Character by age", char_ages_.on), Act::kCharAges,
                           "On: a character for child Link and one for adult Link. The one you pick on the "
                           "Characters page is for the age you are now; when Link grows up or goes back in time, "
                           "you become the one picked for that age. The age you are in takes the character shown now on the "
                           "next frame."});
            if (char_ages_.on) {
                const auto name = [this](int n) {
                    for (const auto& [number, text] : char_ages_.characters) {
                        if (number == n) return text;
                    }
                    return n <= 0 ? std::string("Link") : "Character " + std::to_string(n);
                };
                out.push_back({Choice("As a child", char_ages_.child < 0 ? std::string("Not set") : name(char_ages_.child)),
                               Act::kCharChild, "Who you are as child Link. Left and Right choose."});
                out.push_back({Choice("As an adult", char_ages_.adult < 0 ? std::string("Not set") : name(char_ages_.adult)),
                               Act::kCharAdult, "Who you are as adult Link. Left and Right choose."});
            }
        }
        {   // (Navi) New Game+ (coop_ngplus.h)
            const std::string hearts = std::to_string(ngplus_hearts_ / 4) + (ngplus_hearts_ % 4 ? "+" : "");
            // whose level counts in the game we are in (coop_ngplus.h Where)
            const bool joined = session_.state == Session::State::kJoined && !session_.host_now;
            const std::string counts = !joined            ? "In a game you host your level counts for everyone."
                                       : session_.no_host ? "This server has no host: your level does not count here."
                                                          : "Here the host's level counts, not yours.";
            out.push_back({Choice("New Game+", ngplus_unlocked_ == 0 ? std::string("Locked: beat Ganon")
                                               : ngplus_level_ == 0  ? std::string("Off")
                                                                     : "NG+ " + std::to_string(ngplus_level_)),
                           Act::kNgPlus,
                           ngplus_unlocked_ == 0
                               ? "Beat Ganon to unlock it: then play again with the hearts you had and tougher enemies."
                               : "Start a new file with this on: you keep your " + hearts +
                                     " hearts, and enemies and bosses get 50% more life and 25% more damage for each "
                                     "level (up to NG+ " + std::to_string(ngplus_unlocked_) +
                                     " now). " + counts + " Off: the game as it is."});
        }
        out.push_back({Choice("Saves", mp_saves_ ? "Multiplayer" : "Solo"), Act::kSaveSet,   // (Navi)
                       "Solo: your own saves. Multiplayer: a separate set of saves for playing together (made from "
                       "your solo saves the first time), so co-op progress never mixes with your own. When you join "
                       "a friend from the title screen you play the host's save, copied beside your multiplayer saves; "
                       "your saves are not touched. Switched on the title screen with no file loaded."});
        out.push_back({Toggle("Original game", options_.original_game), Act::kOriginal,
                       "From the next start, the game as it came: co-op, the pause menu's extra pages and buttons, "
                       "Link's look, the co-op pack and code mods (Save Profiles) all off. Your saves are not touched. "
                       "This switch stays in the F1 menu to turn it back."});
        std::erase_if(out, [this](const Line& l) { return SettingsGroup(l.act) != page_; });
        if (page_ == Page::kSetControls) {
            out.push_back({PageRow("Commands", ChatKeyWords(options_.chat_key)), Act::kOpenCommands, kCommandsHelp});
            // design-n64-aim-stick-0152: this player's own setting (never sent); counts at once. Last, so the presses to
            // the rows before it stay as they were.
            out.push_back({Choice("Aim with the left stick", AimStickWords(options_.aim_stick[0])), Act::kAimStick,
                           "For a controller with one stick: while the slingshot, bow, boomerang, hookshot or longshot "
                           "is out, the left stick aims instead of moving Link. Inverted: up and down swapped while "
                           "aiming. Off: the left stick always moves Link."});
            // One more for each extra player in this game (split screen); the row names keep within the page's width.
            static constexpr std::array<const char*, CoopAimStick::kSeats> kNames{
                "", "Player 2: left stick aim", "Player 3: left stick aim", "Player 4: left stick aim"};
            for (int seat = 1; seat < CoopAimStick::kSeats; ++seat) {
                const auto i = static_cast<std::size_t>(seat);
                if (!aim_seats_[i]) continue;
                out.push_back({Choice(kNames[i], AimStickWords(options_.aim_stick[i])),
                               static_cast<Act>(static_cast<int>(Act::kAimStick) + seat),
                               "Aim with the left stick, for this player's controller: On or Inverted (up and down "
                               "swapped) while the slingshot, bow, boomerang, hookshot or longshot is out."});
            }
        }
        break;
    case Page::kSettings:   // (6 groups, each a page: design-menu-ux 3.1)
        // (0028: the title is passed by, so its Host and Join are not seen: say where they are; P2: <= 7 rows, so not
        // beside Use Steam, steam-opt-in-0151)
        if (skip_title_ && !session_.steam_here) {
            out.push_back({Note(kSkipTitleNotes[1]), Act::kNone, {}});   // (P2: one note, so the page is <= 7 rows)
        }
        out.push_back({PageRow("You", options_.name.size() > 12 ? options_.name.substr(0, Utf8Start(options_.name, 9)) + "..." : options_.name),
                       Act::kOpenSetYou, "Your name, Link's look, a character by age and the chat key."});
        out.push_back({PageRow("Voice", options_.voice && !local_seat_ ? "On" : "Off"), Act::kOpenSetVoice,
                       "Proximity voice chat, the microphone and the voice mode."});
        out.push_back({PageRow("Controls", ""), Act::kOpenSetControls,
                       "The controller, keyboard and mouse, and the chat's commands."});
        out.push_back({PageRow("Map", options_.map_players || options_.name_tags ? "On" : "Off"), Act::kOpenSetMap,
                       "Name tags, and players and their names on the map."});
        out.push_back({PageRow("Hosting", std::to_string(options_.max_players) + " players"), Act::kOpenSetHosting,
                       "What your next hosted game uses: players, room name, port, relay, password."});
        out.push_back({PageRow("Game", ""), Act::kOpenSetGame, "Saves, New Game+, the original game, Auto-rejoin and Damage taken."});
        if (session_.steam_here) {   // (steam-opt-in-0151: the answer's one home; only where the Steam link is)
            out.push_back({Toggle("Use Steam", options_.steam == 1), Act::kSteam,
                           "On: Steam friends' games, Steam codes and Steam's relays. Off: nothing of Steam starts."});
        }
        break;
    case Page::kReport:
        ReportLines(out);
        break;
    case Page::kYourGame:
        YourGameLines(out, host || (session_.by_launcher && (session_.hosting || host_now)));
        break;
    case Page::kWhoCanJoin:
        WhoCanJoinLines(out);
        break;
    case Page::kInvite: {
        const bool hosting = session_.hosting && session_.state == State::kHosting;
        if (session_.hosting && session_.friends_only) {   // (Steam friends only: the Steam code is the one way in)
            SteamCodeLine(out);
        } else if (hosting || session_.hosting) {   // (P2: a host not hosting yet sees the row, dim, until the code comes)
            SteamCodeLine(out);
            out.push_back({Action("Copy invite code", CodeValue(), !hosting || session_.code.empty()), Act::kCopyInvite,
                           "Puts the invite code on the clipboard. Send it in DMs only (it holds your internet address)."});
        } else {   // (host-only rows are absent for a guest, never dim: design-menu-ux 4.4)
            out.push_back({Note("Only the host has the code: ask for it."), Act::kNone, {}});
        }
        out.push_back({Note("Friends: Join a game, Paste code"), Act::kNone, {}});
        if (hosting && !session_.public_game && !session_.friends_only) {
            out.push_back({Action("Copy network address", "Copy"), Act::kCopyLan,
                           "For friends on your home network: copies one line with this PC's address."});
        }
        break;
    }
    case Page::kConnection:
        if (!session_.lines.empty()) {
            for (Row& r : NoteRows(session_.lines.front(), title_)) out.push_back({std::move(r), Act::kNone, {}});
        }
        out.push_back({Action("Port", typing_ && typing_act_ == Act::kHostPort ? port_text_ + "_" : std::to_string(options_.host_port)),
                       Act::kHostPort, kHostPortHelp});
        if (!session_.public_game && !session_.friends_only) {   // (Steam friends only: Steam is the one door)
            out.push_back({Action("Copy address: network", "Copy"), Act::kCopyLan,
                           "For friends in the same house: copies one line with this PC's address. They paste it in Join a game."});
            out.push_back({Action("Copy address: VPN", "Copy"), Act::kCopyVpn,
                           "For friends on a VPN with you (Radmin VPN, Hamachi, ZeroTier, Tailscale, WireGuard): copies one "
                           "line with this PC's VPN address."});
            out.push_back({Action("Paste answer code", "Paste"), Act::kPasteAnswer,
                           "Only when a friend's game shows an answer code (their way in was blocked): copy the code they "
                           "send you, then press this."});
        }
    {
        Line relay{Action("Relay", options_.relay.empty() ? Ph("None") : options_.relay), Act::kRelay,
                   "The relay your next game uses: Settings > Hosting changes it."};
        relay.read = true;   // (M13: read, not dim: Settings > Hosting changes it)
        out.push_back(relay);
        break;
    }
    case Page::kCustomDifficulty:
        CustomDifficultyLines(out);
        break;
    case Page::kTrial:
        TrialLines(out);
        // design-trial-feats-0153: last on the page whoever reads it and whatever the run does (at most 7 rows)
        if (session_.trial.offered && !session_.trial.feats.empty()) {
            const auto& feats = session_.trial.feats;
            const auto done = std::count_if(feats.begin(), feats.end(), [](const auto& f) { return f.done; });
            Row r = PageRow("Feats", std::to_string(done) + " / " + std::to_string(feats.size()));
            r.own_value = true;
            out.push_back({r, Act::kOpenTrialFeats, "Goals of your own over all your runs: how far you are, and which are done."});
        }
        break;
    case Page::kTrialFeats:
        TrialFeatsLines(out);
        break;
    case Page::kRules: case Page::kDownButNotOut: case Page::kSharedItems: case Page::kDifficulty:
    case Page::kGameModes: case Page::kHvSetup: case Page::kHvRules: {
        // design-menu-ux 3.1 (DESIGN QUESTION 12-07): today's rule rows and Acts, regrouped: Game rules is 7 rows in
        // the design's order; Down but not out, Shared items and Difficulty are its child pages
        std::vector<Line> all;
        HostRuleLines(all, guest);
        const auto take = [&](std::initializer_list<Act> acts) {   // (in the order given)
            for (const Act act : acts) {
                for (const Line& l : all) {
                    if (l.act == act) out.push_back(l);
                }
            }
        };
        if (page_ == Page::kDownButNotOut) {
            take({Act::kDbno, Act::kDbnoTime, Act::kDbnoHold, Act::kDbnoHearts, Act::kDbnoBoss});
            break;
        }
        if (page_ == Page::kSharedItems) {
            take({Act::kGoldSkulltulas, Act::kFloorSwitches, Act::kPickups});
            if ((session_.hosting || host_now) && !guest && session_.newer_save_down) {   // (design-rehost-newer-save-0153)
                out.push_back({Action("Newer save turned down", "Ask again"), Act::kNewerSaveAsk,
                               "You kept your older save. Brings the question back: Your game, Take or Keep."});
            }
            break;
        }
        // (Heroes vs Villains: the first host's values, set as it hosted; a migrated host sees them as a guest does)
        const bool hv_guest = guest || host_now;
        const bool hv_on = hv_guest ? session_.hv.on : options_.hv.on;
        if (page_ == Page::kGameModes) {   // Race mode, and the one way to Heroes vs Villains: its setup page
            take({Act::kRace});
            const coop::protocol::HvStage stage = InSession() ? session_.hv_stage : coop::protocol::HvStage::off;
            out.push_back({PageRow("Heroes vs Villains", !hv_on                                      ? "Off"
                                                         : stage == coop::protocol::HvStage::started ? "Running"
                                                                                                     : "Ready"),
                           Act::kOpenHvSetup, "Choose who is who, check every player, then Start it for everyone."});
            // design-rogue-core P1b: after Heroes vs Villains (not with LICHII_COOP_TRIAL=0)
            if (session_.trial.shown) out.push_back(TrialRow());
            break;
        }
        if (page_ == Page::kHvSetup) {
            HvSetupLines(out, hv_guest);
            break;
        }
        if (page_ == Page::kHvRules) {
            HvLines(out, hv_guest);
            break;
        }
        std::vector<Line> difficulty;
        DifficultyLines(difficulty);
        if (page_ == Page::kDifficulty) {
            out = std::move(difficulty);
            break;
        }
        take({Act::kPvp});
        const auto dbno = std::find_if(all.begin(), all.end(), [](const Line& l) { return l.act == Act::kDbno; });
        // (not in a game: no On / Off, the rule is not in force alone; its page says where it is set: M9)
        const std::string dbno_value = !session_.rules                          ? std::string()
                                       : dbno != all.end() && dbno->row.on ? std::string("On")
                                                                             : std::string("Off");
        out.push_back({PageRow("Down but not out", dbno_value),
                       Act::kOpenDownButNotOut,
                       "A downed player waits for a revive instead of falling: on or off, the bleed-out time, the "
                       "revive hold and the hearts a revive gives."});
        out.push_back({PageRow("Difficulty", difficulty.empty() ? std::string() : difficulty.front().row.value),
                       Act::kOpenDifficulty, "How tough the enemies are: Easy, Normal, Hard or Custom, scaled with the players or not."});
        {
            const auto race = std::find_if(all.begin(), all.end(), [](const Line& l) { return l.act == Act::kRace; });
            const bool race_on = race != all.end() && race->row.on;
            out.push_back({PageRow("Game modes", race_on    ? "Race"
                                                 : hv_on    ? "Heroes vs Villains"
                                                 : TrialOn() ? "Trial of Courage"
                                                             : "Off"),
                           Act::kOpenGameModes,
                           session_.trial.shown ? "Race mode, Heroes vs Villains and Trial of Courage."
                                                : "Race mode and Heroes vs Villains."});
        }
        take({Act::kPartyWait, Act::kPauseWorld});
        out.push_back({PageRow("Shared items", ""), Act::kOpenSharedItems,
                       "What the players share: Gold Skulltulas and floor switches."});
        break;
    }
    case Page::kQuestion: {
        Row title = Note(QuestionTitle());
        title.kind = RowKind::kHeading;
        out.push_back({title, Act::kNone, {}});
        if (question_act_ == Act::kSteam) {   // (steam-opt-in-0151)
            out.push_back({Note("Links players and finds friends' games."), Act::kNone, {}});
            out.push_back({Note("Your Steam friends can see you play."), Act::kNone, {}});
            out.push_back({Action("No"), Act::kNo, "Nothing of Steam starts. Settings > Use Steam changes it later."});
            out.push_back({Action("Yes"), Act::kYes, "Uses your Steam account when Steam is open."});
            break;
        }
        if (question_act_ == Act::kJoinUnsaved) {   // (fix-rejoin-from-boss-room-0152)
            for (const std::string& line : {unsaved_why_, unsaved_last_}) {
                if (!line.empty()) out.push_back({Note(line), Act::kNone, {}});
            }
            out.push_back({Action("No, stay"), Act::kNo, "Nothing is joined. Your next Join tries to save again."});
            out.push_back({Action("Yes"), Act::kYes, "Joins now. What you did since your last save is lost."});
            break;
        }
        if (question_act_ == Act::kLocalStart) {   // (P2: Local co-op's Start / Place asks here; no note row)
            const char* help = LocalAllRun() ? kLocalPlaceHelp : kLocalRestartHelp;
            out.push_back({Action("No, stay"), Act::kNo, help});
            out.push_back({Action("Yes"), Act::kYes, help});
            break;
        }
        out.push_back({Note(session_.hosting ? "Everyone goes back to their own game."
                            : host_now       ? "The player in it longest hosts it next."
                            // (guest-leave-to-title-0153: said here, as Your game's own help gives way to the session's lines)
                            : session_.leave_to_title ? "Back to the title and your own saves."
                                                      : "Your friend's game goes on without you."),
                       Act::kNone, {}});
        out.push_back({Action("No, stay"), Act::kNo, "Keeps the game going."});
        out.push_back({Action("Yes"), Act::kYes, session_.hosting ? "Ends your game for everyone in it."
                                                 : host_now ? (session_.leave_to_title ? kLeaveHostNowToTitleHelp : "Leaves the game.")
                                                 : session_.leave_to_title ? kLeaveToTitleHelp
                                                                           : "Leaves your friend's game."});
        break;
    }
    case Page::kCustomize:   // (its own rows: coop_look_menu.h)
        break;
    }
    // The rows that hold a player's, a room's or a host's own text: shown as they are, never looked up in the translation
    // table (a player called "Link" or a room named "On" must not read 林克 or 开启). The words beside them are ours: the
    // row's name, a field's empty placeholder (translated above, where it is made).
    for (Line& line : out) {
        switch (line.act) {
        case Act::kName: case Act::kHostPort: case Act::kRelay: case Act::kRoom: case Act::kJoinIp: case Act::kJoinPort:
        case Act::kJoinPassword: case Act::kNewPassword: case Act::kShowPassword: case Act::kCode: case Act::kFindSearch:
        case Act::kOpenSettings:   // (Settings: the player's name in its value cell)
            line.row.own_value = true;
            break;
        case Act::kFindGame:   // (a game's or a room's name; its players' count and kind are ours)
            line.row.own_name = true;
            break;
        default: break;
        }
    }
    // (hosting: every page that joins has its rows dim; each says so, not its own help, which reads as a fault)
    if (host && !seed_offer_ && (page_ == Page::kJoin || page_ == Page::kAddress || page_ == Page::kFind)) {
        for (Line& line : out) {
            if (line.row.fixed && line.act != Act::kNone) line.help = title_ ? kHostingNoJoinTitle : kHostingNoJoin;
        }
    }
    return out;
}

// The Host and Join pages of co-op that came with the game's start (Host.bat, Join.bat, coop.ini): nothing to
// start or stop here, so they say what is on and where the players are (the page's help: kByLauncher).
// The title's Join list: the last game again, the games (this network's first), then Enter a code or address.
// The Local co-op page when this game can start this PC's other games (LocalGames::offered), or is one of them: how
// many games, one press to start them (this game hosts them; each other game is its own player with its own controller,
// colour and name, and joins), and how they stand. A start with fewer games than asked, a game closed, a game started
// again: the same Start row starts the missing ones into the same session.
void Menu::LocalLines(std::vector<Line>& out) const {
    if (local_.player >= kLocalFewest) {   // (an extra game: game 1 has the rows)
        out.push_back({Note("This game is player " + std::to_string(local_.player) + " on this PC."), Act::kNone, {}});
        out.push_back({Note("Closing game 1 ends the session."), Act::kNone, {}});
        out.push_back({Note("Your controller: Settings, Controls."), Act::kNone, {}});
        return;
    }
    const bool local = local_.asked > 0;   // (this game hosts a local session)
    if (InSession() && !local) {   // (a friend's game or an online one of this game's: local co-op starts its own)
        out.push_back({Note("Leave this game first (Your game page)."), Act::kNone, {}});
        out.push_back({Note("Local co-op hosts a game of its own."), Act::kNone, {}});
        return;
    }
    // (the games this PC sees, or the players in: Longshot 4's games are not told apart by their program, so only the
    // session counts them there)
    const int running = LocalRunning();
    const bool missing = !LocalAllRun();
    if (local_.starting) {
        // (the words of what was pressed: games joining while it starts make every game run, and change nothing)
        const bool placing = local_placing_;
        out.push_back({Action(placing ? "Place the windows" : "Start the games", placing ? "Placing..." : "Starting...", true),
                       Act::kLocalStart,
                       placing ? "The windows of this PC's games are being placed."
                             : "The other games are starting. Each opens in its own window and joins this one."});
    } else if (missing) {
        // (row 446: a game started alone keeps the picture shape it started with, bars in its half; Start restarts it
        // with its part's shape, after a second press: its progress since the last save is not kept)
        const bool restart = !local && local_.restart;
        out.push_back({Action(local ? "Start missing games" : "Start the games",
                              local ? std::to_string(running) + " of " + std::to_string(local_count_)
                                    : std::string()),
                       Act::kLocalStart,
                       (local_.problem.empty() ? std::string() : local_.problem + " ") +
                       (local ? "Starts the games of this PC that are not running (one closed, or did not start), "
                               "into this session. Their players keep their saves, controller, colour and name."
                        : restart
                            ? kLocalRestartHelp
                            : "This game hosts a private game for this PC only, and the other games start beside it: "
                              "each its own window, controller, colour and name. Each player then loads a save or "
                              "presses Continue. About 10 GB of RAM a game.")});
    } else {
        // (row R2: a game whose picture no longer fits its part restarts, after a second press naming it)
        out.push_back({Action("Place the windows"),
                       Act::kLocalStart,
                       (local_.problem.empty() ? std::string() : local_.problem + " ") +
                       kLocalPlaceHelp});
    }
    // (design-menu-ux 3.1 / appendix G3c: the Start row first, so the page opens with the cursor on it, A starts;
    // the count is one Down away. While starting, the Start row is fixed (dim, "Starting...", A asks nothing).)
    out.push_back({Choice("Games on this PC", std::to_string(local_count_)), Act::kLocalGames,
                   "How many games run on this PC, this one included: a player and a controller each (2 to " +
                       std::to_string(kLocalMost) + "). This game is player 1 with controller 1 and the keyboard."});
    const LocalWord& layout = LocalLayoutRow(options_.local_layout, options_.local_split);
    out.push_back({Choice("Layout", layout.value), Act::kLocalLayout,
                   std::string(layout.words) + ". Used when you press Start or Place the windows."});
    if (!options_.local_split) {
        const bool wide = options_.local_fit == "16:9";
        out.push_back({Choice("Picture", wide ? "Keep 16:9 (black bars)" : "Fill my part"), Act::kLocalFit,
                       "The picture's shape in each part of the screen. A game takes it when it starts."});
    }
    if (local) {
        out.push_back({Note("Players in: " + std::to_string(std::max(local_.joined, 1)) + " of " +
                            std::to_string(std::max(local_.asked, local_count_))),
                       Act::kNone, {}});
        // (the list holds six rows: the launcher's note takes this line's place)
        if (local_.note.empty()) out.push_back({Note("Closing this game ends the session."), Act::kNone, {}});
    }
    if (!local_.note.empty()) {
        for (Row& r : NoteRows(local_.note, title_)) out.push_back({std::move(r), Act::kNone, {}});
    }
}

void Menu::SetLocalKnown(int player, bool offered) {
    offered = player == 0 && offered;   // (as LocalStep counts it: an extra game's rows are its own)
    if (local_.offered == offered && local_.player == player) return;
    LocalGames l = local_;
    l.player = player;
    l.offered = offered;
    SetLocal(std::move(l));
}

int Menu::LocalRunning() const {
    return std::max(local_.running <= 1 ? std::max(local_.running, local_.joined) : local_.running, local_.asked > 0 ? 1 : 0);
}

bool Menu::LocalAllRun() const {
    return local_.asked > 0 && LocalRunning() >= local_count_;
}

void Menu::SetLocal(LocalGames local) {
    if (local == local_) return;
    const auto before = Lines();
    const Act act = selected_ < before.size() ? before[selected_].act : Act::kNone;
    if (local.asked > local_.asked) local_count_ = std::clamp(local.asked, kLocalFewest, kLocalMost);   // (the launcher's count)
    // (row R2: a new ask arms Place's next press; an answer without one disarms it)
    bool armed = false;
    if (local.confirm.empty()) {
        local_reshape_ = false;
    } else if (local.confirm != local_.confirm) {
        local_reshape_ = true;
        armed = true;
    }
    local_ = std::move(local);
    if (page_ == Page::kQuestion && question_act_ == Act::kLocalStart && !LocalAsks()) {   // (nothing left to ask)
        question_act_ = Act::kNone;
        Go(Page::kLocal, Act::kLocalStart);
        return;
    }
    if (page_ != Page::kLocal) return;
    if (armed) {   // (P2: the kit says games must restart to fit: the question page asks, No first)
        Ask(Act::kLocalStart);
        return;
    }
    const auto after = Lines();
    const auto same = std::find_if(after.begin(), after.end(), [act](const Line& l) { return l.act == act; });
    if (same != after.end()) selected_ = static_cast<std::size_t>(same - after.begin());
    Clamp();
}

std::string Menu::SectionName() const {
    switch (section_) {
    case Section::kAll: return "All";
    case Section::kFriends: return "Friends";
    case Section::kNear: return "Games near you";
    case Section::kPublic: return "Public games";
    }
    return {};
}

bool Menu::SectionRow() const {
    return session_.steam_link;
}

int Menu::FindPerPage() const {
    return !title_ && SectionRow() ? kFindPerPage - 1 : kFindPerPage;
}

Menu::Line Menu::SearchLine() const {
    const bool typing_search = typing_ && typing_act_ == Act::kFindSearch;
    return {Action("Search", typing_search ? find_search_ + "_" : find_search_.empty() ? Ph("Type") : find_search_),
            Act::kFindSearch, "Only the games whose name, or whose host's name, holds these letters."};
}

void Menu::TitleListLines(std::vector<Line>& out, bool off) const {
    if (SectionRow()) {   // (design-lobby-sections-0144: above the row the page opens on)
        out.push_back({Choice("Section", SectionName()), Act::kFindList,
                       "Left and Right: All, Friends, Games near you or Public games.   B: Back   Y: Refresh"});
    }
    if (!rejoin_code_.empty()) {
        out.push_back({NamedAction("Join ", rejoin_host_, " again", "", off), Act::kRejoin,
                       "Joins the last game you were in, with the same code, while your friend still hosts it."});
    }
    // (as handed: this network's first, no sort; native-tabs M18: the Search row after them keeps the ones it
    // matches, the pause Join's search: TitleFound)
    const std::vector<Found> games = TitleFound();
    for (const Found& g : games) {
        const std::string kind = g.steam ? "Steam friend" : !g.online ? "This network" : g.is_public ? "Public" : "Public, password";
        const std::string value = !g.joinable ? g.players : g.players + "  " + kind;
        out.push_back({Action(TitleGameName(g.name, g.host, 2 + value.size()), value, off || !g.joinable), Act::kFindGame,
                       !g.joinable ? (g.why.empty() ? "This game is full, or runs another version of co-op." : g.why)
                                   : "Joins your friend's game."});   // (native-tabs P6: the keys are the footer's)
    }
    if (games.empty()) {
        const std::string none = !found_.empty() ? std::string("None match the search")
                                 : section_ == Section::kFriends && !found_state_.empty() ? found_state_   // (Steam's why: Friends only)
                                 : section_ == Section::kFriends ? std::string("Asking Steam...")
                                                                 : std::string("Looking for games...");
        for (Row& r : NoteRows(none, title_)) out.push_back({std::move(r), Act::kNone, {}});
    }
    if (!found_.empty() || !find_search_.empty()) out.push_back(SearchLine());   // (no games heard: nothing to search)
    out.push_back({PageRow("Enter a code or address", "", off), Act::kOpenJoin,
                   "A friend's code, or a room name, IP or PC name.   B: Back   Y: Refresh"});
}

// The title's Join page: a code from the clipboard, or an address typed; a picked game's password.
void Menu::TitleCodeLines(std::vector<Line>& out, bool off) const {
    const bool typing_ip = typing_ && typing_act_ == Act::kJoinIp;
    const bool typing_password = typing_ && typing_act_ == Act::kJoinPassword;
    const std::string password = typing_password ? Masked(join_password_) + "_"
                                 : join_password_.empty() ? Ph("None") : Masked(join_password_);
    if (TurnedAway(note_)) out.push_back({TurnedAwayRow(note_[0], title_), Act::kNone, {}});
    if (!picked_.empty()) {
        const std::string asks = " asks for a password";
        out.push_back({NamedNote("", TitleGameName(picked_, picked_host_, asks.size()), asks), Act::kNone, {}});
        out.push_back({Action("Password", password, off), Act::kJoinPassword,
                       "The host sees it on their Hosting screen. Type it with the on-screen keys, or on the keyboard."});
        out.push_back({Action("Join", "", off), Act::kJoinNow, "Joins the game with this password."});
        return;
    }
    const bool code_in = join_ip_.empty() && !Trim(join_).empty();
    out.push_back({Action("Paste a code", code_in ? ShownCode(std::string(Trim(join_))) : std::string(), off),
                   Act::kCode, "Your friend sees the code on their Host screen. Copy it, then press A here."});
    out.push_back({Action("Type an address", typing_ip ? join_ip_ + "_" : join_ip_, off), Act::kJoinIp,
                   "A room name, an IP address or a PC name, typed with the on-screen keys or on the keyboard."});
    if (!join_ip_.empty()) {
        out.push_back({Action("Password", password, off), Act::kJoinPassword,
                       "The host's join password, if their game has one."});
    }
    out.push_back({Action("Join", "", off || Trim(join_).empty()), Act::kJoinNow,
                   Trim(join_).empty() ? "Paste a code or type an address first." : "Joins your friend's game."});
}

// The title's Host page: the choices, then Start hosting; while hosting, the code and password to send, who asks.
void Menu::TitleHostLines(std::vector<Line>& out, bool host, bool guest) const {
    if (!host) {
        const GameKind kind = NextKind();
        if (session_.steam_link) {   // (design-lobby-sections-0144 phase 2: three values, a plain Choice with arrows)
            out.push_back({Choice("Who can join", kind == kKindSteam    ? "Steam friends only"
                                                  : kind == kKindPublic ? "Public"
                                                                        : "Private"),
                           Act::kGameKind, KindHelp(kind)});
        } else {
            Row who = Choice("Who can join", options_.public_game ? "Public" : "Private");
            who.cells = {"Private", "Public"};   // (the title shows it as the game's Options toggle: left, right)
            who.cell = options_.public_game ? 1 : 0;
            out.push_back({std::move(who), Act::kGameKind,
                           "Private: friends join with the code you send. Public: listed in Join a game."});
        }
        out.push_back({Choice("Players", std::to_string(options_.max_players)), Act::kPlayers,
                       "The most players in your game, you included."});
        if (kind == kKindPublic) {
            out.push_back({Action("Room name", typing_ && typing_act_ == Act::kRoom ? options_.relay_room + "_"
                                               : options_.relay_room.empty()        ? Ph("None")
                                                                                    : options_.relay_room),
                           Act::kRoom, "Your game's name in Join a game: 3 to 24 letters, digits, - or _."});
        }
        // (fix-public-join-guard-0144: the title's Host page has it too; a public game's is on unless turned off)
        out.push_back({Toggle("Approve joins", ApproveJoinsChoice()), Act::kApproveJoins,
                       "On: you let in each player who asks to join (Let in or Refuse on Your game)."});
        DifficultyLines(out);   // (the lobby's, picked as it is made: in force from the start, shown in the lists)
        // design-hv-setup-menu-0144: the Heroes vs Villains setup, ready before hosting.
        out.push_back({Action("Heroes vs Villains", options_.hv.on ? "Ready" : "Off"), Act::kOpenHvSetup,
                       "Get Heroes vs Villains ready: sides, rules, then Start once everyone is in."});
        // fix-host-page-trial-row-0144: the other game mode beside it (owner 12-20); Back comes here (trial_from_)
        if (session_.trial.shown) out.push_back(TrialRow());
        out.push_back({Action("Start hosting", "", guest || TrialOn()), Act::kStartHost,
                       guest ? "You are in a friend's game: leave it first (Join a game)."
                       : TrialOn() ? CoopRogue::kNotInRunLine
                             : "Starts your game on this PC. They play on your save."});
        return;
    }
    if (session_.state == State::kHosting && !session_.asking.empty()) {
        const std::string& who = session_.asking.front();
        out.push_back({NamedAction("Let in ", who, "", ""), Act::kLetIn, CoopI18n::TrAround("", who, " asks to join your game."), true});
        out.push_back({NamedAction("Refuse ", who, "", ""), Act::kRefuse, CoopI18n::TrAround("Turns ", who, " away. They can ask again."), true});
    }
    NewerSaveLine(out);
    const std::string players =
        std::to_string(std::max(1, session_.players)) + "/" + std::to_string(options_.max_players);
    if (session_.public_game) {
        out.push_back({NamedNote("Room  ", options_.relay_room, ""), Act::kNone, {}});
        out.push_back({Note("Players  " + players), Act::kNone, {}});
    } else {
        SteamCodeLine(out);
        if (!session_.friends_only) {   // (Steam friends only: the Steam code, the password, players, Stop)
            out.push_back({Action("Code", CodeValue(), session_.code.empty()),
                           Act::kCopyInvite,
                           "Puts the invite code on the clipboard. Send it in DMs only (it holds your internet address)."});
        }
        if (session_.state == State::kHosting && !session_.password.empty()) {
            const std::string shown = show_password_ ? PasswordLines(session_.password).front() : Ph("Hidden");
            out.push_back({Action("Password", shown), Act::kShowPassword,
                           "Your friend types it after picking your game. A shows it."});
        }
        out.push_back({Note("Players  " + players), Act::kNone, {}});
        if (!session_.friends_only) {
            out.push_back({Action("Same network", "Copy address"), Act::kCopyLan,
                           "For friends on your home network: copies one line they paste in Enter a code."});
            out.push_back({Action("Paste answer code", ""), Act::kPasteAnswer,
                           "Only when your friend's game shows an answer code: copy it, then press A here."});
        }
    }
    {   // design-hv-setup-menu-0144: the Heroes vs Villains setup, once hosting too (its Start is there)
        const bool running = session_.hv_stage == coop::protocol::HvStage::started;
        out.push_back({Action("Heroes vs Villains", !options_.hv.on ? "Off" : running ? "Running" : "Ready"),
                       Act::kOpenHvSetup, "Sides, rules, every player's check, and Start for everyone."});
    }
    if (session_.trial.shown) out.push_back(TrialRow());   // (fix-host-page-trial-row-0144: once hosting too)
    out.push_back({Action("Stop hosting", ""), Act::kLeave,
                   "Ends your game for everyone in it. Back keeps it going."});
}

// The host's Steam code (design-steam-relay-0144 phase 2), first: friends with Steam paste it in Join a game and
// nobody's address is shared. Shown while the Steam link runs or said why it could not; A copies it (with the join
// password, as the Code row's copy).
void Menu::SteamCodeLine(std::vector<Line>& out) const {
    if (!session_.hosting || session_.steam_state == 0) return;
    const bool ready = session_.steam_state == 2 && !session_.steam_code.empty();
    const std::string value = ready                       ? ShownCode(session_.steam_code)
                              : session_.steam_state == 1 ? std::string("Starting...")
                                                          : Ph("Off");
    out.push_back({Action("Steam code", value, !ready), Act::kCopySteam,
                   ready ? "Puts the Steam code on the clipboard: friends with Steam open paste it in Join a game. No "
                           "address is shared."
                         : "Steam is not open, or did not answer: friends join with the Code below."});
}

std::string Menu::CodeValue() const {
    if (!session_.code.empty()) return ShownCode(session_.code);
    return session_.state == State::kHosting && session_.code_done ? Ph("None") : std::string("Starting...");
}

void Menu::SetTitle(bool on) {
    if (title_ == on) return;
    title_ = on;
    picked_.clear();
    section_ = on ? Section::kAll : Section::kPublic;   // (design-lobby-sections-0144: the title's list opens on All)
    Clamp();
}

bool Menu::BackLeaves() const {
    if (typing_) return false;
    switch (page_) {
    case Page::kMain: return true;
    case Page::kJoin: return !seed_offer_ && (!title_ || InSession());   // (the title's Join page: back to the list; a seed offer: No)
    case Page::kFind: return title_;
    case Page::kAddress: case Page::kFindOptions: case Page::kTrial: case Page::kTrialFeats: case Page::kReport: return true;
    case Page::kCustomize: return false;
    case Page::kHost:
    case Page::kLocal:
    case Page::kSettings:
    case Page::kCommands:
    case Page::kYourGame: case Page::kInvite: case Page::kConnection: case Page::kRules: case Page::kQuestion:
    case Page::kSetYou: case Page::kSetVoice: case Page::kSetControls: case Page::kSetMap: case Page::kSetHosting:
    case Page::kSetGame:
    case Page::kWhoCanJoin: case Page::kDownButNotOut: case Page::kSharedItems: case Page::kDifficulty:
    case Page::kCustomDifficulty: case Page::kGameModes: case Page::kHvSetup: case Page::kHvRules: return true;
    }
    return true;
}

void Menu::RefreshFound() {
    found_.clear();
    found_state_.clear();
    request_ = Request{Request::Kind::kRefreshFound, {}};
    Clamp();
}

void Menu::LauncherLines(std::vector<Line>& out) const {
    // design-menu-ux 4.4: one NOTE; Your game works as a host's / guest's (the help: kByLauncher)
    out.push_back({Note("Started in co-op: restart to change it."), Act::kNone, {}});
}

bool Menu::Selectable(const Line& line) const {
    return line.row.kind != RowKind::kHeading && line.row.kind != RowKind::kNote;
}

void Menu::Go(Page page, Act select) {
    // steam-opt-in-0151: before the first page that could touch Steam, Use Steam is asked once (No first; no answer:
    // nothing of Steam starts)
    if (page != page_ && SteamAsks() && (page == Page::kHost || page == Page::kJoin || page == Page::kFind)) {
        steam_to_ = page;
        steam_select_ = select;
        steam_join_.clear();
        Ask(Act::kSteam);
        return;
    }
    if (page != page_) {
        show_password_ = false;   // (another page: the join password hidden again)
    }
    page_ = page;
    typing_ = false;
    typing_act_ = Act::kNone;
    typing_fresh_ = false;
    selected_ = 0;
    const auto lines = Lines();
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].act == select && Selectable(lines[i])) {
            selected_ = i;
            return;
        }
    }
    // (the title's Browse games opens on the row it did before its Section row: Join again, else the first game)
    if (page_ == Page::kFind && title_ && !lines.empty() && lines[0].act == Act::kFindList) selected_ = 1;
    Clamp();
}

// The selection on a row that can have it, when the rows changed under it.
void Menu::Clamp() {
    const auto lines = Lines();
    if (lines.empty()) {
        selected_ = 0;
        return;
    }
    selected_ = std::min(selected_, lines.size() - 1);
    for (std::size_t n = 0; n < lines.size() && !Selectable(lines[selected_]); ++n) {
        selected_ = (selected_ + 1) % lines.size();
    }
}

void Menu::Move(int step) {
    const auto lines = Lines();
    const std::size_t n = lines.size();
    if (n == 0) {
        return;
    }
    std::size_t at = selected_;
    for (std::size_t tries = 0; tries < n; ++tries) {
        at = (at + n + static_cast<std::size_t>(step < 0 ? n - 1 : 1)) % n;
        if (Selectable(lines[at])) {
            selected_ = at;
            return;
        }
    }
}

// ---------------------------------------------------------------------------
// From the module.

void Menu::Show(const CoopTitleMenu::Options& options) {
    options_ = options;
    shown_ = options;
    if (!in_force_read_) {
        in_force_ = options;
        in_force_read_ = true;
    }
    typing_ = false;
    typing_act_ = Act::kNone;
    typing_fresh_ = false;
    port_text_.clear();
    note_.clear();
    Clamp();
}

void Menu::Hide() {
    EndTyping(false);
    show_password_ = false;
    note_.clear();
}

void Menu::Open(Page page) {
    if (title_ && (page == Page::kJoin || page == Page::kFind)) {   // (M18: the title's Join opens with no search)
        find_search_.clear();
        search_before_.clear();
    }
    Act act = Act::kNone;
    switch (page) {
    case Page::kMain: break;
    case Page::kHost: act = Act::kOpenHost; break;
    case Page::kJoin: act = Act::kOpenJoin; break;
    case Page::kLocal: act = Act::kOpenLocal; break;
    case Page::kSettings: act = Act::kOpenSettings; break;
    case Page::kCommands: act = Act::kOpenCommands; break;
    case Page::kCustomize: act = Act::kOpenCustomize; break;
    case Page::kFind: act = Act::kOpenFind; break;
    case Page::kYourGame: act = Act::kOpenYourGame; break;
    case Page::kInvite: act = Act::kOpenInvite; break;
    case Page::kReport: act = Act::kOpenReport; break;
    // (the deeper pages open through the page above them, so B goes back the way the rows would have come)
    case Page::kConnection: Open(Page::kYourGame); Decide(Act::kOpenConnection); return;
    case Page::kAddress: Open(Page::kJoin); Decide(Act::kOpenAddress); return;   // (P2: the pause Join's Type an address)
    case Page::kFindOptions: Open(Page::kFind); Decide(Act::kOpenFindOptions); return;
    case Page::kRules: Open(InSession() ? Page::kYourGame : Page::kHost); Decide(Act::kOpenRules); return;
    case Page::kSetYou: Open(Page::kSettings); Decide(Act::kOpenSetYou); return;
    case Page::kSetVoice: Open(Page::kSettings); Decide(Act::kOpenSetVoice); return;
    case Page::kSetControls: Open(Page::kSettings); Decide(Act::kOpenSetControls); return;
    case Page::kSetMap: Open(Page::kSettings); Decide(Act::kOpenSetMap); return;
    case Page::kSetHosting: Open(Page::kSettings); Decide(Act::kOpenSetHosting); return;
    case Page::kSetGame: Open(Page::kSettings); Decide(Act::kOpenSetGame); return;
    case Page::kWhoCanJoin: Open(Page::kYourGame); Decide(Act::kOpenWhoCanJoin); return;
    case Page::kDownButNotOut: Open(Page::kRules); Decide(Act::kOpenDownButNotOut); return;
    case Page::kSharedItems: Open(Page::kRules); Decide(Act::kOpenSharedItems); return;
    case Page::kDifficulty: Open(Page::kRules); Decide(Act::kOpenDifficulty); return;
    case Page::kGameModes: Open(Page::kRules); Decide(Act::kOpenGameModes); return;
    case Page::kTrial: Open(trial_from_ == Page::kHost ? Page::kHost : Page::kGameModes); Decide(Act::kOpenTrial); return;
    case Page::kTrialFeats: Open(Page::kTrial); Decide(Act::kOpenTrialFeats); return;
    case Page::kHvSetup: Open(hv_setup_from_); Decide(Act::kOpenHvSetup); return;
    case Page::kHvRules: Open(Page::kHvSetup); Decide(Act::kOpenHvRules); return;
    case Page::kCustomDifficulty: Open(Page::kDifficulty); Decide(Act::kOpenCustomDifficulty); return;
    case Page::kQuestion: break;   // (only a row asks a question: Ask)
    }
    Go(Page::kMain, act);
    note_.clear();
    if (act != Act::kNone) {
        Decide(act);
    }
}

void Menu::SetSession(Session session) {
    if (session == session_) {
        return;
    }
    const auto before = Lines();
    Act act = selected_ < before.size() ? before[selected_].act : Act::kNone;
    // (Cancel join goes with its wait, and Join without saving may come in its place: an A meant for the one never
    // presses the other)
    if (act == Act::kLeave && session_.saving && !session.saving && session.unsaved) act = Act::kPasteJoin;
    const auto game = GameChosen();   // (the game rows share one Act)
    session_ = std::move(session);
    const auto after = Lines();
    if (typing_ &&
        std::none_of(after.begin(), after.end(), [this](const Line& l) { return l.act == typing_act_ && !l.row.fixed; })) {
        typing_ = false;   // (the typed field went away under the typing)
        typing_act_ = Act::kNone;
        typing_fresh_ = false;
        port_text_.clear();
        new_password_.clear();
    }
    if (session_.password.empty()) {
        show_password_ = false;   // (hosting stopped: a password shown later is shown on A again)
    }
    // The same row selected when it is still there (the rows of Host and Join change with the session).
    const auto same = std::find_if(after.begin(), after.end(), [act](const Line& l) { return l.act == act; });
    if (same != after.end()) {
        selected_ = static_cast<std::size_t>(same - after.begin());
    } else {
        selected_ = 0;
    }
    Clamp();
    KeepGame(game);
    const bool in_game_page = page_ == Page::kYourGame || page_ == Page::kInvite || page_ == Page::kConnection ||
                              (page_ == Page::kQuestion && question_act_ != Act::kLocalStart &&
                               question_act_ != Act::kSteam && question_act_ != Act::kJoinUnsaved) ||
                              (page_ == Page::kWhoCanJoin && !session_.hosting);
    if (in_game_page && !InSession()) {   // (the game ended under it: back to the top page, button 1; design 4.4)
        question_act_ = Act::kNone;
        Go(Page::kMain);
    } else if (page_ == Page::kQuestion && question_act_ == Act::kJoinUnsaved && !session_.unsaved) {
        question_act_ = Act::kNone;   // (that join is gone: the title came, or another took its place)
        Go(Page::kJoin, Act::kPasteJoin);
    } else if (page_ == Page::kAddress && InSession()) {   // (P2: joined from Type an address: the Join page shows it)
        Go(Page::kJoin);
    }
}

void Menu::PrefillJoin(const std::string& room) {
    // (a room from the relay's list: joined as room@relay, the bare-name rule (a PC first) never catches it)
    const std::string_view relay = Trim(options_.relay);
    join_ip_ = CoopTitleMenu::RoomNameOk(room)
                   ? room + "@" + std::string(relay.empty() ? std::string_view(CoopTitleMenu::kDefaultRelay) : relay)
                   : room;
    join_port_.clear();
    join_password_.clear();
    UpdateJoinFromIpPort();
    Go(JoinForm(), Act::kJoinPassword);
    note_ = {"This game needs the host's password. Type it, then Join."};
}

void Menu::SetNote(std::vector<std::string> lines) {
    // (a note can add or drop a row on the page, the Join page's "Turned away" one: the same row stays selected, and
    // never a note)
    const auto before = Lines();
    const Act act = selected_ < before.size() ? before[selected_].act : Act::kNone;
    const auto game = GameChosen();
    note_ = std::move(lines);
    if (act != Act::kNone) {
        const auto after = Lines();
        for (std::size_t i = 0; i < after.size(); ++i) {
            if (after[i].act == act && Selectable(after[i])) {
                selected_ = i;
                break;
            }
        }
    }
    Clamp();
    KeepGame(game);
}

// Seed gate (docs/seed-gate.md): the offer's rows. Its words are the module's own (names, seed words): shown as they are.
void Menu::SeedOfferLines(std::vector<Line>& out) const {
    const SeedOffer& o = *seed_offer_;
    if (seed_view_ && !title_ && o.state == SeedOffer::State::kAsk && !o.settings_lines.empty()) {
        // (design-rando-settings-menu-0143 phase 3: View settings: what the host changed, OOTRR's words; B goes back)
        for (const std::string& text : o.settings_lines) {
            Row r = Note(text);
            r.own_name = true;
            out.push_back({r, Act::kNone, {}, true});
        }
        return;
    }
    for (const std::string& text : o.lines) {
        Row r = Note(text);
        r.own_name = true;
        out.push_back({r, Act::kNone, {}, true});
    }
    const std::string help = !title_ && !o.menu_help.empty() ? o.menu_help : o.help;
    const auto action = [&](const std::string& name, Act act) {
        Row r = Action(name, title_ ? std::string() : o.value);   // (the value off the title only)
        r.own_name = true;
        r.own_value = true;
        out.push_back({r, act, help, true});
    };
    if (o.state == SeedOffer::State::kAsk && !o.yes.empty()) action(o.yes, Act::kSeedYes);
    if (o.state == SeedOffer::State::kDone) action("Okay", Act::kSeedOk);
    if (!title_ && o.state == SeedOffer::State::kAsk && !o.settings_lines.empty()) {   // (off the title only)
        Row r = Action("View settings", o.settings);
        r.own_value = true;
        out.push_back({r, Act::kSeedView, "Every setting the host changed from OOTRR's default.", false});
    }
}

void Menu::SetSeedOffer(std::optional<SeedOffer> offer) {
    const bool moved = offer && (!seed_offer_ || seed_offer_->state != offer->state);
    seed_offer_ = std::move(offer);
    if (moved || !seed_offer_) seed_view_ = false;
    if (moved) {   // (a new offer or a new step: the page opens on its one row to press, if any)
        note_.clear();
        Go(Page::kJoin, seed_offer_->state == SeedOffer::State::kDone ? Act::kSeedOk : Act::kSeedYes);
    } else if (page_ == Page::kJoin) {
        Clamp();
    }
}

void Menu::SetRejoin(std::string host, std::string code) {
    const auto before = Lines();
    // A row that comes now is chosen (one press joins again); else the row chosen stays.
    const bool came = title_ && rejoin_code_.empty() && !Trim(code).empty() && !typing_;   // (P2: the pause Join keeps its cursor)
    const Act act = came ? Act::kRejoin : selected_ < before.size() ? before[selected_].act : Act::kNone;
    const auto game = came ? std::nullopt : GameChosen();
    rejoin_host_ = Trim(host).empty() ? std::string("your friend") : std::string(Trim(host));
    rejoin_code_ = std::string(Trim(code));
    const auto after = Lines();
    const auto same = std::find_if(after.begin(), after.end(), [act](const Line& l) { return l.act == act; });
    selected_ = same != after.end() ? static_cast<std::size_t>(same - after.begin()) : 0;
    Clamp();
    KeepGame(game);
}

void Menu::SetVoiceStatus(std::string words, std::string note) {
    voice_words_ = std::move(words), voice_note_ = std::move(note);   // (the same rows: the cursor stays)
}

void Menu::SetSkipTitle(bool on) {
    if (on == skip_title_) return;
    const auto before = Lines();
    const Act act = selected_ < before.size() ? before[selected_].act : Act::kNone;
    skip_title_ = on;
    const auto after = Lines();   // (the same row stays selected: the notes are above it)
    const auto same = std::find_if(after.begin(), after.end(), [act](const Line& l) { return l.act == act; });
    if (same != after.end()) selected_ = static_cast<std::size_t>(same - after.begin());
}

// design-ingame-bug-report-0153: the Report a problem page.
void Menu::SetReport(ReportState state) {
    const auto before = Lines();
    const Act act = selected_ < before.size() ? before[selected_].act : Act::kNone;
    const bool answer = !state.said.empty() && !state.sending && state.said != report_.said;
    report_ = std::move(state);
    if (page_ != Page::kMain && page_ != Page::kReport) return;
    // (how a Send ended shows on any row until the next press; the Send row keeps it: ReportLines)
    if (answer && page_ == Page::kReport && !typing_) note_ = {report_.said};
    const auto after = Lines();   // (a row came or went, here or on the page itself: the cursor stays on its row)
    const auto same = std::find_if(after.begin(), after.end(), [act](const Line& l) { return l.act == act; });
    if (same != after.end()) selected_ = static_cast<std::size_t>(same - after.begin());
    Clamp();
}

void Menu::ClearReport() {
    if (typing_act_ == Act::kReportText) EndTyping(true);
    report_draft_ = {};
}

void Menu::ReportLines(std::vector<Line>& out) const {
    const int kinds = static_cast<int>(CoopPlayerReport::kKinds.size());
    const int kind = report_draft_.kind;
    out.push_back({Choice("About", kind >= 0 && kind < kinds ? CoopPlayerReport::kKinds[static_cast<std::size_t>(kind)].label
                                                             : "Choose"),
                   Act::kReportAbout, "What went wrong: Left and Right pick the nearest one. That alone is enough to send."});
    if (!report_.with.empty()) {   // phase 2A: another player's report went out; ours goes beside it unless they say no
        Row with = Choice("Together with", report_draft_.with ? report_.with : "Nobody");
        with.own_value = report_draft_.with;   // (their name)
        out.push_back({std::move(with), Act::kReportWith,
                       "This player just sent a report. Yours goes beside it, so the team sees both sides. Nobody: a report "
                       "of its own."});
    }
    // (the row shows the text's end while it is typed, its start else; the window's field has it whole: Field)
    constexpr std::size_t kShown = 24;
    const std::string& text = report_draft_.text;
    std::string value;
    if (typing_ && typing_act_ == Act::kReportText) {
        if (text.size() > kShown) {
            std::size_t from = text.size() - kShown;
            while (from < text.size() && (static_cast<unsigned char>(text[from]) & 0xC0) == 0x80) ++from;
            value = "..." + text.substr(from);
        } else {
            value = text;
        }
        value += "_";
    } else {
        value = text.empty() ? Ph("Type") : text.size() > kShown ? text.substr(0, Utf8Start(text, kShown)) + "..." : text;
    }
    Row words = Action("What happened?", std::move(value));
    words.own_value = true;
    out.push_back({std::move(words), Act::kReportText,
                   "Where were you? What were you doing? What should have happened? What happened instead? Please leave "
                   "out names."});
    using P = ReportState::Picture;
    if (report_.picture == P::kNone) {
        Row none = Choice("Picture", "None");
        none.left = none.right = false;
        none.fixed = true;
        out.push_back({std::move(none), Act::kReportPicture,
                       report_.menu_open ? "A menu was open, so no picture was taken: press the report key (F7) in play."
                                         : "Press the report key (F7 unless you changed it) in play to take one."});
    } else {
        const int s = report_.taken_s;
        const std::string when = report_.picture == P::kMaking ? "On"
                                 : s < 10                       ? "On, just now"
                                 : s < 60 ? "On, " + std::to_string(s / 10 * 10) + " s ago"
                                          : "On, " + std::to_string(s / 60) + " min ago";
        out.push_back({Choice("Picture", report_draft_.picture ? when : "Off"), Act::kReportPicture,
                       "The game as it was when you pressed the key. It can show names on the screen: Off leaves it out."});
    }
    out.push_back({Action("What is sent", ""), Act::kReportWhat,
                   "Your words, the picture, where you were, the version and the last co-op lines of the log. Names, "
                   "addresses and codes are masked. Only the Squadala team gets it.",
                   false, true});
    const bool ready = CoopPlayerReport::CanSend(kind, text);
    // How the last Send stands: in the row's cell and its help, which both the - menu's page and the window draw (the gold
    // line only the window does). A new report picked or typed since: the row is that one's again.
    const bool told = !report_.said.empty() && (report_.sending || report_.refused || !ready);
    out.push_back({Action("Send", told ? report_.brief : "", !ready || report_.sending), Act::kReportSend,
                   told     ? report_.said
                   : !ready ? std::string(kReportNotReady)
                   : InSession() && (report_.with.empty() || !report_draft_.with)
                       ? "Sends this report to the Squadala team. The others in your game are told you sent one, so they can "
                         "add theirs."
                       : "Sends this report to the Squadala team. The game goes on."});
    out.push_back({Action("Cancel", ""), Act::kReportCancel, "Drops this report. Nothing is sent."});
}

void Menu::SetMicrophones(std::optional<std::vector<std::string>> listed) {
    const auto before = Lines();
    const Act act = selected_ < before.size() ? before[selected_].act : Act::kNone;
    microphones_ = std::move(listed);
    const auto after = Lines();
    const auto same = std::find_if(after.begin(), after.end(), [act](const Line& l) { return l.act == act; });
    if (same != after.end()) {
        selected_ = static_cast<std::size_t>(same - after.begin());
    }
    Clamp();
}

void Menu::SetInputRows(std::string controller, std::string keyboard) {
    const auto before = Lines();
    const Act act = selected_ < before.size() ? before[selected_].act : Act::kNone;
    controller_row_ = std::move(controller);
    keyboard_row_ = std::move(keyboard);
    const auto after = Lines();
    const auto same = std::find_if(after.begin(), after.end(), [act](const Line& l) { return l.act == act; });
    if (same != after.end()) {
        selected_ = static_cast<std::size_t>(same - after.begin());
    }
    Clamp();
}

std::optional<Request> Menu::TakeRequest() {
    auto r = std::move(request_);
    request_.reset();
    return r;
}

// ---------------------------------------------------------------------------
// The player's presses.

std::string* Menu::Typed() {
    if (!typing_) {
        return nullptr;
    }
    switch (typing_act_) {
    case Act::kName: return &options_.name;
    case Act::kRelay: return &options_.relay;
    case Act::kRoom: return &options_.relay_room;
    case Act::kCode: return &join_;
    case Act::kJoinIp: return &join_ip_;
    case Act::kJoinPassword: return &join_password_;
    case Act::kFindSearch: return &find_search_;
    case Act::kNewPassword: return &new_password_;
    case Act::kReportText: return &report_draft_.text;
    case Act::kHostPort:
    case Act::kJoinPort: return &port_text_;
    default: break;
    }
    return nullptr;
}

void Menu::SyncManualJoinFromText() {
    join_ip_.clear();
    join_port_.clear();
    join_password_.clear();
    const std::string_view t = Trim(join_);
    if (t.empty()) {
        return;
    }
    const std::size_t space = t.find_first_of(" \t");
    const std::string_view address = t.substr(0, space);
    if (!CoopTitleMenu::AddressOk(address)) {
        return;
    }
    // Invite codes (groups of 5 letters/digits separated by '-') also match AddressOk's
    // character set, so only mirror strings that look like host addresses or host:port lines.
    const bool has_dot_or_colon = address.find('.') != std::string_view::npos ||
                                  address.find(':') != std::string_view::npos;
    if (!has_dot_or_colon && space == std::string_view::npos && address.find('-') != std::string_view::npos) {
        return;
    }
    const std::size_t colon = address.find(':');
    join_ip_ = std::string(address.substr(0, colon));
    if (colon != std::string_view::npos) {
        const std::string_view port = address.substr(colon + 1);
        const auto parsed = CoopTitleMenu::ParsePort(port);
        if (!parsed || *parsed != CoopTitleMenu::kDefaultPort) {
            join_port_ = std::string(port);
        }
    }
    if (space != std::string_view::npos) {
        const std::string_view pw = Trim(t.substr(space));
        if (CoopTitleMenu::PasswordOk(pw)) {
            join_password_ = std::string(pw);
        }
    }
}

void Menu::UpdateJoinFromIpPort() {
    const std::string_view ip = Trim(join_ip_);
    if (ip.empty()) {
        join_.clear();
        return;
    }
    std::string server(ip);
    // (a bare name, no dot and no colon, stays as typed: Join tries it as a PC on the home network first, then as a
    // room on the relay, CoopTitleMenu::BareJoinName)
    const std::string_view port = Trim(join_port_);
    if (!port.empty()) {
        server += ':';
        server += port;
    }
    if (!join_password_.empty()) {
        server += ' ';
        server += join_password_;
    }
    join_ = std::move(server);
}

// Typing ends. keep: with what was typed (an invalid name, IP or port is
// not kept); else the edited field goes back to what it was.
void Menu::EndTyping(bool keep) {
    if (!typing_) {
        return;
    }
    const Act act = typing_act_;
    typing_ = false;
    replace_typed_ = false;
    // (a clipboard asked on open and still to come, Linux's late one: dropped when it comes, not a page paste)
    drop_open_paste_ = std::exchange(paste_on_open_, false);
    typing_act_ = Act::kNone;
    typing_fresh_ = false;
    if (act == Act::kReportText) return;   // (the report's words stay however the typing ends: Esc never loses them)
    if (act == Act::kRelay || act == Act::kRoom) {   // (the relay and the room name: saved when changed)
        std::string& field = act == Act::kRelay ? options_.relay : options_.relay_room;
        field = std::string(Trim(field));
        const bool ok = act == Act::kRelay ? CoopTitleMenu::RelayOk(field) : CoopTitleMenu::RoomNameOk(field);
        if (keep && ok) {
            if (act == Act::kRelay && field.empty()) field = CoopTitleMenu::kDefaultRelay;
            if (field != name_before_) request_ = Request{Request::Kind::kSave, {}};
            return;
        }
        if (keep) {
            note_ = {act == Act::kRelay ? "Relay: host or host:port (letters, digits, . and -; a port from 1 to 65535). "
                                                          "It was not changed."
                                        : "Room name: 3 to 24 letters, digits, - or _. It was not changed."};
        }
        field = name_before_;
        return;
    }
    if (act == Act::kNewPassword) {   // (never kept here: handed to the host on Enter, else dropped)
        const std::string typed(Trim(new_password_));
        new_password_.clear();
        if (!keep) {
            return;
        }
        if (!typed.empty() && !CoopTitleMenu::PasswordOk(typed)) {
            note_ = {"Join password: 6 to 128 characters, no spaces. It was not changed."};
            return;
        }
        request_ = Request{Request::Kind::kSetPassword, typed};   // ("": a new random one, as the row says)
        show_password_ = true;   // (the new one shown, once the host takes it; the selection stays on this row)
        const auto lines = Lines();
        const auto same = std::find_if(lines.begin(), lines.end(), [](const Line& l) { return l.act == Act::kNewPassword; });
        if (same != lines.end()) {
            selected_ = static_cast<std::size_t>(same - lines.begin());
        }
        return;
    }
    if (act == Act::kFindSearch) {   // (the list follows it; Esc: the search as it was)
        find_search_ = keep ? std::string(Trim(find_search_)) : search_before_;
        // (the selection stays on Search: the title's games above it came and went with the search)
        const auto lines = Lines();
        const auto at = std::find_if(lines.begin(), lines.end(), [](const Line& l) { return l.act == Act::kFindSearch; });
        if (at != lines.end()) selected_ = static_cast<std::size_t>(at - lines.begin());
        Clamp();
        return;
    }
    if (act == Act::kName) {
        if (keep && CoopTitleMenu::NameOk(options_.name)) {
            options_.name = std::string(Trim(options_.name));
            if (options_.name != name_before_) {
                request_ = Request{Request::Kind::kSave, {}};
            }
            return;
        }
        if (keep) {
            note_ = {"Your name: 1 to 16 characters. It was not changed."};
        }
        options_.name = name_before_;
    } else if (act == Act::kCode) {
        if (keep) {
            SyncManualJoinFromText();
        }
    } else if (act == Act::kJoinIp) {
        if (!keep) {
            join_ip_ = ip_before_;
            return;
        }
        const std::string trimmed(Trim(join_ip_));
        if (trimmed.empty()) {
            join_ip_.clear();
            if (!ip_before_.empty()) {
                join_password_.clear();
                UpdateJoinFromIpPort();
            }
            return;
        }
        if (!CoopTitleMenu::AddressOk(trimmed)) {
            note_ = {"IP address: enter a valid IP address or host name (with optional :port). It was not changed."};
            join_ip_ = ip_before_;
            return;
        }
        const std::size_t colon = trimmed.find(':');
        if (colon != std::string::npos) {
            join_ip_ = trimmed.substr(0, colon);
            const std::string port = trimmed.substr(colon + 1);
            const auto parsed = CoopTitleMenu::ParsePort(port);
            join_port_ = parsed && *parsed == CoopTitleMenu::kDefaultPort ? std::string() : port;
        } else {
            join_ip_ = trimmed;
        }
        if (join_ip_ != ip_before_) {   // another host: its password is typed after it
            join_password_.clear();
        }
        UpdateJoinFromIpPort();
    } else if (act == Act::kJoinPassword) {
        const std::string trimmed(Trim(join_password_));
        const bool ok = trimmed.empty() || CoopTitleMenu::PasswordOk(trimmed);   // empty: no password
        if (keep && !ok) {
            note_ = {"Password: no spaces, at most 128 characters. It was not changed."};
        }
        if (!keep || !ok) {
            join_password_ = password_before_;
            return;
        }
        join_password_ = trimmed;
        if (!Trim(join_ip_).empty()) {
            UpdateJoinFromIpPort();
        }
    } else if (act == Act::kJoinPort) {
        if (!keep) {
            port_text_.clear();
            return;
        }
        const std::string trimmed(Trim(port_text_));
        port_text_.clear();
        if (trimmed.empty()) {
            join_port_.clear();
        } else if (const auto p = CoopTitleMenu::ParsePort(trimmed)) {
            join_port_ = *p == CoopTitleMenu::kDefaultPort ? std::string() : std::to_string(*p);
        } else {
            note_ = {"Port: enter a number from 1 to 65535. It was not changed."};
            return;
        }
        if (!Trim(join_ip_).empty()) {
            UpdateJoinFromIpPort();
        }
    } else if (act == Act::kHostPort) {
        if (!keep) {
            port_text_.clear();
            return;
        }
        const std::uint16_t before = options_.host_port;
        const std::string trimmed(Trim(port_text_));
        port_text_.clear();
        if (trimmed.empty()) {
            options_.host_port = CoopTitleMenu::kDefaultPort;
        } else if (const auto p = CoopTitleMenu::ParsePort(trimmed)) {
            options_.host_port = *p;
        } else {
            note_ = {"Port: enter a number from 1 to 65535. It was not changed."};
            return;
        }
        if (options_.host_port != before) {
            // (the port's rows while hosting: Connection, as the Host page had it)
            const bool hosting = (page_ == Page::kHost || page_ == Page::kConnection) && InSession() &&
                                 !session_.by_launcher && session_.hosting;
            request_ = Request{hosting ? Request::Kind::kHost : Request::Kind::kSave, {}};
        }
    }
}

void Menu::SetCharacter(bool picked) {
    if (picked == character_) return;   // (asked each frame: coop_pause.cpp)
    character_ = picked;
    // (#308: Link's colours wait for Link; said on the page, under how the rows work, fix-menu-help-fit-0141-2)
    customize_.SetNotes(picked ? std::vector<std::string>{kCharacterNote, kCharacterOwnNote} : std::vector<std::string>{});
}

std::size_t Menu::CustomizeFirst() const {
    const CoopLookMenu::View c = customize_.view();
    for (std::size_t i = 0; i < c.rows.size(); ++i) {
        const auto kind = static_cast<RowKind>(c.rows[i].kind);
        if (kind != RowKind::kHeading && kind != RowKind::kNote) return i;
    }
    return 0;
}

bool Menu::Press(Input input) {
    note_.clear();
    if (page_ == Page::kCustomize) {   // (its own rows: coop_look_menu.h; Your name above them, ours)
        using L = CoopLookMenu::Input;
        if (snail_home_) customize_name_ = true;   // (Your name only: the colours are Character Select's screen's)
        const bool name_row = !customize_.editing();
        if (typing_) {   // (Your name typed on its row: as on the Settings page)
            switch (input) {
            case Input::kDecide: EndTyping(true); break;
            case Input::kBack: EndTyping(false); break;
            case Input::kErase:
                typing_fresh_ = false;
                if (std::string* t = Typed(); t != nullptr && !t->empty()) CoopTitleMenu::PopCodePoint(*t);
                break;
            case Input::kUp:
            case Input::kDown:
                EndTyping(true);
                if (input == Input::kDown) customize_name_ = false, customize_.Select(CustomizeFirst());
                break;
            case Input::kPaste:   // (the caller pastes into the field: Paste)
            case Input::kLeft:
            case Input::kRight: break;
            }
            return true;
        }
        if (snail_home_) {   // (Your name only, above)
            if (input == Input::kDecide) Decide(Act::kName);
            if (input == Input::kBack) Go(Page::kMain, Act::kOpenCustomize);
            return true;
        }
        if (name_row && customize_name_) {
            switch (input) {
            case Input::kDown: customize_name_ = false, customize_.Select(CustomizeFirst()); break;
            case Input::kUp:   // (round to the list's last row, as its own Up from its first)
                customize_name_ = false;
                customize_.Select(CustomizeFirst());
                customize_.Press(L::kUp);
                break;
            case Input::kDecide: Decide(Act::kName); break;
            case Input::kBack: Go(Page::kMain, Act::kOpenCustomize); break;
            case Input::kLeft:
            case Input::kRight:
            case Input::kPaste:
            case Input::kErase: break;
            }
            return true;
        }
        if (name_row && input == Input::kUp && customize_.view().selected == static_cast<int>(CustomizeFirst())) {
            customize_name_ = true;   // (Up from the first part: Your name)
            return true;
        }
        std::optional<L> in;
        switch (input) {
        case Input::kUp: in = L::kUp; break;
        case Input::kDown: in = L::kDown; break;
        case Input::kLeft: in = L::kLeft; break;
        case Input::kRight: in = L::kRight; break;
        case Input::kDecide: in = L::kDecide; break;
        case Input::kBack: in = L::kBack; break;
        case Input::kPaste:
        case Input::kErase: break;
        }
        if (in && !customize_.Press(*in)) {
            Go(Page::kMain, Act::kOpenCustomize);
        }
        TakeCustomize();
        return true;
    }
    const auto lines = Lines();
    const Line* line = selected_ < lines.size() && Selectable(lines[selected_]) ? &lines[selected_] : nullptr;
    if (typing_) {
        const Act act = typing_act_;
        switch (input) {
        case Input::kUp:
        case Input::kDown:
        {
            const bool to_join = act == Act::kCode && !Trim(join_).empty();
            EndTyping(act != Act::kNewPassword);   // (a new join password goes to the host on Enter only)
            if (to_join) {
                Go(JoinForm(), Act::kJoinNow);
            } else {
                Go(page_, act);   // rows may have come or gone (Clear the code): step from the typed one
                Move(input == Input::kUp ? -1 : 1);
            }
            return true;
        }
        case Input::kDecide:
            EndTyping(true);
            if (note_.empty() && (act == Act::kCode || act == Act::kJoinIp || act == Act::kJoinPort || act == Act::kJoinPassword) &&
                !Trim(join_).empty()) {
                Go(JoinForm(), Act::kJoinNow);
            }
            return true;
        case Input::kBack:
            EndTyping(false);
            return true;
        case Input::kPaste:   // (Ctrl+V: the player's own paste, always used)
            paste_on_open_ = false;
            drop_open_paste_ = false;
            request_ = Request{Request::Kind::kPaste, {}};
            return true;
        case Input::kErase:
            typing_fresh_ = false;
            if (std::string* t = Typed(); t != nullptr && !t->empty()) {
                CoopTitleMenu::PopCodePoint(*t);
            }
            replace_typed_ = false;   // the old code is being edited
            return true;
        case Input::kLeft:
        case Input::kRight:
            return true;
        }
        return true;
    }
    switch (input) {
    case Input::kUp:
        Move(-1);
        return true;
    case Input::kDown:
        Move(1);
        return true;
    case Input::kLeft:
    case Input::kRight:
        if (line != nullptr && line->row.fixed && line->row.kind != RowKind::kAction) {
            note_ = {kNotNow, line->help};
        } else if (line != nullptr && line->row.kind != RowKind::kAction) {
            Change(line->act, input == Input::kLeft ? -1 : 1);
        }
        return true;
    case Input::kDecide:
        if (line == nullptr || line->read) {   // (P2: an INFO row is read: A does nothing, no prompt)
            return true;
        }
        if (line->row.fixed) {
            // (the help alone is what selecting it showed: the press would look dead)
            note_ = {kNotNow, line->act == Act::kReportSend && !report_.sending ? std::string(kReportNotReady) : line->help};
            return true;
        }
        Decide(line->act);
        return true;
    case Input::kBack:
        switch (page_) {
        case Page::kMain:
            return false;
        case Page::kHost:
            Go(Page::kMain, Act::kOpenHost);
            break;
        case Page::kJoin:
            if (seed_offer_ && seed_view_) {   // (View settings: back to the question)
                seed_view_ = false;
                Go(Page::kJoin, Act::kSeedView);
                break;
            }
            if (seed_offer_) {   // (seed gate: Back is No; nothing while the seed is built; on the done page, as Okay)
                Decide(seed_offer_->state == SeedOffer::State::kDone ? Act::kSeedOk : Act::kSeedNo);
                break;
            }
            if (title_ && !InSession()) {   // (the title's code page or a game's password: the list again)
                picked_.clear();
                Go(Page::kFind, Act::kOpenJoin);
                break;
            }
            Go(Page::kMain, Act::kOpenJoin);
            break;
        case Page::kLocal:
            local_reshape_ = false;   // (row R2: the page left, the ask forgotten)
            Go(Page::kMain, Act::kOpenLocal);
            break;
        case Page::kSettings: Go(Page::kMain, Act::kOpenSettings); break;
        case Page::kReport:
            Go(Page::kMain, Act::kOpenReport);
            if (std::exchange(report_by_key_, false)) return false;   // (opened over the game by its key: the menu closes)
            break;
        case Page::kCommands: Go(Page::kSetControls, Act::kOpenCommands); break;
        case Page::kYourGame: Go(Page::kMain, Act::kOpenYourGame); break;
        case Page::kInvite: Go(Page::kMain, Act::kOpenInvite); break;
        case Page::kConnection: Go(Page::kYourGame, Act::kOpenConnection); break;
        case Page::kRules: Go(rules_from_, Act::kOpenRules); break;
        case Page::kQuestion: Decide(Act::kNo); break;   // (B = No, stay)
        case Page::kSetYou: Go(Page::kSettings, Act::kOpenSetYou); break;
        case Page::kSetVoice: Go(Page::kSettings, Act::kOpenSetVoice); break;
        case Page::kSetControls: Go(Page::kSettings, Act::kOpenSetControls); break;
        case Page::kSetMap: Go(Page::kSettings, Act::kOpenSetMap); break;
        case Page::kSetHosting: Go(Page::kSettings, Act::kOpenSetHosting); break;
        case Page::kSetGame: Go(Page::kSettings, Act::kOpenSetGame); break;
        case Page::kWhoCanJoin: Go(Page::kYourGame, Act::kOpenWhoCanJoin); break;
        case Page::kDownButNotOut: Go(Page::kRules, Act::kOpenDownButNotOut); break;
        case Page::kSharedItems: Go(Page::kRules, Act::kOpenSharedItems); break;
        case Page::kDifficulty: Go(Page::kRules, Act::kOpenDifficulty); break;
        case Page::kGameModes: Go(Page::kRules, Act::kOpenGameModes); break;
        case Page::kTrial: Go(trial_from_, Act::kOpenTrial); break;
        case Page::kTrialFeats: Go(Page::kTrial, Act::kOpenTrialFeats); break;
        case Page::kHvSetup: Go(hv_setup_from_, Act::kOpenHvSetup); break;
        case Page::kHvRules: Go(Page::kHvSetup, Act::kOpenHvRules); break;
        case Page::kCustomDifficulty: Go(custom_from_, Act::kOpenCustomDifficulty); break;
        case Page::kCustomize:   // (Press gave it to the page)
            break;
        case Page::kFind:
            if (title_) {
                Go(Page::kMain, Act::kOpenJoin);
                break;
            }
            // (P2: the Join page's row of the section shown; design-lobby-sections-0144)
            Go(Page::kJoin, section_ == Section::kFriends  ? Act::kOpenSteam
                            : section_ == Section::kPublic ? Act::kOpenPublic
                                                           : Act::kOpenNear);
            break;
        case Page::kAddress: Go(Page::kJoin, Act::kOpenAddress); break;
        case Page::kFindOptions: Go(Page::kFind, Act::kOpenFindOptions); break;
        }
        return true;
    case Input::kPaste:
        drop_open_paste_ = false;   // (Ctrl+V: the player's own paste, always used)
        if ((page_ == Page::kJoin || page_ == Page::kAddress) && std::any_of(lines.begin(), lines.end(), [](const Line& l) {
                return (l.act == Act::kCode || l.act == Act::kJoinIp || l.act == Act::kJoinPort || l.act == Act::kPasteJoin) &&
                       !l.row.fixed;
            })) {
            request_ = Request{Request::Kind::kPaste, {}};
            return true;
        }
        if ((page_ == Page::kHost || page_ == Page::kYourGame || page_ == Page::kConnection) && session_.hosting &&
            session_.state == State::kHosting && !session_.by_launcher) {
            // Ctrl+V on Your game / Connection while hosting: the same as Connection's Paste answer code
            request_ = Request{Request::Kind::kPasteAnswer, {}};
            return true;
        }
        return false;
    case Input::kErase:
        return true;
    }
    return true;
}

void Menu::Decide(Act act) {
    switch (act) {
    case Act::kOpenReport:   // design-ingame-bug-report-0153
        report_by_key_ = false;
        Go(Page::kReport);
        request_ = Request{Request::Kind::kReportOpen, {}};
        break;
    case Act::kReportText:
        typing_ = true;
        typing_act_ = Act::kReportText;
        typing_fresh_ = false;
        break;
    case Act::kReportAbout:
    case Act::kReportWith:
    case Act::kReportPicture:
        Change(act, 1);
        break;
    case Act::kReportWhat: break;   // (read only)
    case Act::kReportSend:
        request_ = Request{Request::Kind::kReportSend, {}};
        break;
    case Act::kReportCancel: {
        ClearReport();
        const bool by_key = std::exchange(report_by_key_, false);
        Go(Page::kMain, Act::kOpenReport);
        request_ = Request{Request::Kind::kReportCancel, by_key ? "close" : ""};
        break;
    }
    case Act::kSeedYes:
        if (seed_offer_ && seed_offer_->state == SeedOffer::State::kAsk && !seed_offer_->yes.empty()) {
            request_ = Request{Request::Kind::kSeedYes, {}};
        }
        break;
    case Act::kSeedNo:
        if (seed_offer_ && (seed_offer_->state == SeedOffer::State::kAsk || seed_offer_->state == SeedOffer::State::kFailed)) {
            seed_offer_.reset();
            request_ = Request{Request::Kind::kSeedNo, {}};
            Go(Page::kJoin);
        }
        break;
    case Act::kSeedOk:
        if (seed_offer_ && seed_offer_->state == SeedOffer::State::kDone) {
            request_ = Request{Request::Kind::kSeedOk, {}};
        }
        break;
    case Act::kSeedView:
        if (seed_offer_ && !seed_offer_->settings_lines.empty()) {
            seed_view_ = true;
            Clamp();
        }
        break;
    case Act::kOpenHost:
        // (the title's Host page opens on Start hosting: one A hosts with the choices as they are (Private, the
        // players from Co-op Settings), the most a host needs; the choices are one Up away. It opened on Who can join,
        // two Downs from hosting: the audit's item 16, as few steps as possible)
        // design-menu-ux 3.1: Host a game opens its page with Start hosting under the cursor; nothing starts until it
        // is pressed (pause menu and title alike)
        Go(Page::kHost, !InSession() && !session_.by_launcher ? Act::kStartHost : Act::kNone);
        break;
    case Act::kStartHost:
        if (TrialOn()) break;   // (design-trial-midrun-players-0152 P3: the row says why)
        if (NextKind() == kKindPublic && options_.relay_room.empty()) {   // (as kGameKind: a ready name)
            options_.relay_room = CoopTitleMenu::Options::RandomRoomName(static_cast<std::uint64_t>(
                std::chrono::steady_clock::now().time_since_epoch().count()));
        }
        request_ = Request{Request::Kind::kHost, {}};
        break;
    case Act::kOpenJoin:
        // (fix-seed-builds-old-one-0144: a refused join's offer not answered yet: Join opens on it, never on the list.
        // On the title the page had closed for the join, so the offer came while no page showed, and Join went on to
        // the list: the player joined again, was refused again, and the old seed was built again at each start)
        if (seed_offer_) {
            Go(Page::kJoin, seed_offer_->state == SeedOffer::State::kDone ? Act::kSeedOk : Act::kSeedYes);
            break;
        }
        // (the title: Join opens on the list; from the list, Enter a code or address opens the Join page)
        if (title_ && page_ == Page::kMain && !InSession()) {
            Go(Page::kFind);
            request_ = Request{Request::Kind::kRefreshFound, {}};
            break;
        }
        if (title_ && page_ == Page::kFind) {   // (the title's Enter a code or address: a page of its own, empty)
            join_.clear();
            SyncManualJoinFromText();
        }
        picked_.clear();
        Go(Page::kJoin);
        break;
    case Act::kOpenLocal:
        Go(Page::kLocal);
        break;
    case Act::kLocalStart:
        if (local_.starting) break;
        if (LocalAsks()) {   // (row 446 / R2: this game restarts, or games must: a question page, No first)
            Ask(Act::kLocalStart);
            break;
        }
        LocalStartNow();
        break;
    case Act::kOpenSettings:
        Go(Page::kSettings);
        break;
    case Act::kOpenCommands:
        Go(Page::kCommands);
        break;
    case Act::kOpenCustomize:
        Go(Page::kCustomize);
        customize_.Open(look_);
        customize_name_ = false;
        break;
    case Act::kCommand:   // (a line to read: its help says it)
        break;
    case Act::kCopyInvite:
        request_ = Request{Request::Kind::kCopyInvite, {}};
        break;
    case Act::kCopySteam:
        request_ = Request{Request::Kind::kCopySteam, {}};
        break;
    case Act::kPasteAnswer:
        request_ = Request{Request::Kind::kPasteAnswer, {}};
        break;
    case Act::kCopyAnswer:
        request_ = Request{Request::Kind::kCopyAnswer, {}};
        break;
    case Act::kCopyLan:
        request_ = Request{Request::Kind::kCopyLan, {}};
        break;
    case Act::kCopyVpn:
        request_ = Request{Request::Kind::kCopyVpn, {}};
        break;
    case Act::kLeave:
        if (session_.saving) {   // (Cancel join: nothing has started, nothing to ask)
            request_ = Request{Request::Kind::kLeave, {}};
            break;
        }
        Ask(Act::kLeave);   // (a question page, No first: design-menu-ux 3.1; no "press again" timer)
        break;
    case Act::kYes: {
        const Act asked = std::exchange(question_act_, Act::kNone);
        if (asked == Act::kSteam) {
            SteamAnswer(true);
            break;
        }
        if (asked == Act::kLocalStart) {
            Go(Page::kLocal, Act::kLocalStart);
            LocalStartNow();
            break;
        }
        if (asked == Act::kJoinUnsaved) {
            Go(Page::kJoin, Act::kPasteJoin);
            request_ = Request{Request::Kind::kJoinUnsaved, {}};
            break;
        }
        Go(Page::kMain);
        if (asked == Act::kLeave) request_ = Request{Request::Kind::kLeave, {}};
        break;
    }
    case Act::kNo: {
        const Act asked = std::exchange(question_act_, Act::kNone);
        if (asked == Act::kSteam) {
            SteamAnswer(false);
            break;
        }
        if (asked == Act::kJoinUnsaved) {
            Go(question_from_, Act::kPasteJoin);   // (never on Join without saving)
            request_ = Request{Request::Kind::kStaySaving, {}};
            break;
        }
        if (asked == Act::kLocalStart) local_reshape_ = false;   // (row R2: No forgets the ask; the kit asks again)
        Go(question_from_, asked);
        break;
    }
    case Act::kOpenYourGame: Go(Page::kYourGame); break;
    case Act::kOpenInvite: Go(Page::kInvite); break;
    case Act::kOpenConnection: Go(Page::kConnection); break;
    case Act::kOpenRules:
        rules_from_ = page_;
        Go(Page::kRules);
        break;
    case Act::kOpenSetYou: Go(Page::kSetYou); break;
    case Act::kOpenSetVoice: Go(Page::kSetVoice); break;
    case Act::kOpenSetControls: Go(Page::kSetControls); break;
    case Act::kOpenSetMap: Go(Page::kSetMap); break;
    case Act::kOpenSetHosting: Go(Page::kSetHosting); break;
    case Act::kOpenSetGame: Go(Page::kSetGame); break;
    case Act::kOpenLobby: request_ = Request{Request::Kind::kOpenLobby, {}}; break;
    case Act::kOpenRando: request_ = Request{Request::Kind::kOpenRando, {}}; break;
    case Act::kOpenLetIn: request_ = Request{Request::Kind::kOpenLobby, "let-in"}; break;   // (the Lobby's Let in page)
    case Act::kOpenWhoCanJoin: Go(Page::kWhoCanJoin); break;
    case Act::kOpenDownButNotOut: Go(Page::kDownButNotOut); break;
    case Act::kOpenSharedItems: Go(Page::kSharedItems); break;
    case Act::kOpenDifficulty: Go(Page::kDifficulty); break;
    case Act::kOpenGameModes:
        Go(Page::kGameModes);
        break;
    case Act::kOpenHvSetup:   // (from Game modes, or the title's Host a game)
        hv_setup_page_ = 0;
        if (page_ != Page::kHvRules && page_ != Page::kHvSetup) hv_setup_from_ = page_;
        Go(Page::kHvSetup);
        break;
    case Act::kOpenHvRules:
        hv_page_ = 0;
        Go(Page::kHvRules);
        break;
    case Act::kHvStart:   // (the module's /hv: one path with the chat box; the server checks it again)
        request_ = Request{Request::Kind::kChat, "/hv start"};
        break;
    case Act::kHvTestAlone:
        request_ = Request{Request::Kind::kChat, "/hv start alone"};
        break;
    case Act::kHvStop:
        request_ = Request{Request::Kind::kChat, "/hv stop"};
        break;
    case Act::kHvCopy:
        request_ = Request{Request::Kind::kCopyHvSetup, {}};
        break;
    case Act::kDifficultyNow: break;   // (read only: the values in force)
    case Act::kOpenCustomDifficulty:   // (from Game rules > Difficulty, or the Host page)
        custom_from_ = page_;
        Go(Page::kCustomDifficulty);
        break;
    case Act::kResync: request_ = Request{Request::Kind::kResync, {}}; break;
    case Act::kNewerSave:
        if (session_.newer_save.empty()) break;
        request_ = Request{Request::Kind::kNewerSave, (newer_keep_ ? "keep " : "take ") + session_.newer_save};
        newer_keep_ = false;   // (the next one starts on Take again)
        break;
    case Act::kNewerSaveAsk: request_ = Request{Request::Kind::kNewerSave, "ask"}; break;
    case Act::kUnstuck: request_ = Request{Request::Kind::kUnstuck, {}}; break;
    case Act::kOpenTrial:
        if (!session_.trial.shown) break;   // (LICHII_COOP_TRIAL=0: an old page word lands on Game modes)
        trial_from_ = page_ == Page::kMain || page_ == Page::kHost ? page_ : Page::kGameModes;   // (Host: fix-host-page-trial-row-0144)
        Go(Page::kTrial);
        break;
    case Act::kTrialStart:   // (design-rogue-core P1b: solo or host; the row is fixed with its reason otherwise)
        if (session_.trial.shown && !TrialOn() && !Guest() && session_.trial.offered && session_.trial.problem.empty()) {
            request_ = Request{Request::Kind::kTrialStart, {}};
        }
        break;
    case Act::kTrialEnd:
        // (rca-trial-stale-run-rejoin-0144: a guest that owns its run too)
        if (TrialOn() && (!Guest() || session_.trial.own)) request_ = Request{Request::Kind::kTrialEnd, {}};
        break;
    case Act::kOpenTrialFeats:
        if (!session_.trial.shown || page_ != Page::kTrial) break;   // (an old page word with the Trial off)
        trial_feats_page_ = 0;
        Go(Page::kTrialFeats);
        break;
    case Act::kTrialFeatsPage: Change(act, 1); break;
    case Act::kTrialKit: Change(act, 1); break;
    case Act::kTrialArena: Change(act, 1); break;   // (design-rogue-field-arena F1: A turns it as Right does)
    case Act::kTrialShrines: Change(act, 0); break;
    case Act::kTrialInfo: break;   // (read only)
    case Act::kTrialFeatRewards: Change(act, 0); break;
    case Act::kTrialAgain:   // (design-rogue-core P1c: at the result, host/solo)
        if (session_.trial.state == 5 && !Guest()) request_ = Request{Request::Kind::kTrialAgain, {}};
        break;
    case Act::kTrialBack:
        if (session_.trial.state == 5 && (!Guest() || session_.trial.own)) {
            request_ = Request{Request::Kind::kTrialEnd, {}};
        }
        break;
    case Act::kTrialLeave:   // (design-trial-guest-page-0145 P2: a guest, a run on and not on its way back already)
        if ((Guest() || !session_.trial.orphan.empty()) && TrialOn() && session_.trial.state != 6 && !session_.trial.trip_busy) {
            request_ = Request{Request::Kind::kTrialLeave, {}};
        }
        break;
    case Act::kTrialRejoin:   // (a guest out of the host's run while it takes players)
        if (Guest() && !TrialOn() && session_.trial.host_state >= 1 && session_.trial.host_state <= 3) {
            request_ = Request{Request::Kind::kTrialRejoin, {}};
        }
        break;
    case Act::kPasteJoin:   // (the clipboard; Paste joins at once when it held a code or an address)
        paste_join_ = true;
        request_ = Request{Request::Kind::kPaste, {}};
        break;
    case Act::kRejoin:
        request_ = Request{Request::Kind::kJoin, rejoin_code_};
        break;
    case Act::kCode:
        if (title_) {   // (the title's Paste a code: the clipboard, no typing; Paste fills the page)
            picked_.clear();
            request_ = Request{Request::Kind::kPaste, {}};
            break;
        }
        // The code is on the clipboard as a rule: pasted at once, in place of the code there. With nothing to
        // paste the old code stays to be edited, but the first character typed (or pasted as keystrokes, as
        // Win+V's clipboard history and on-screen keyboards do) starts a new code instead of going beside it.
        typing_ = true;
        typing_act_ = Act::kCode;
        typing_fresh_ = false;
        replace_typed_ = !join_.empty();
        request_ = Request{Request::Kind::kPaste, {}};
        break;
    case Act::kClearCode:
        join_.clear();
        SyncManualJoinFromText();
        replace_typed_ = false;
        Go(Page::kJoin, Act::kCode);
        break;
    case Act::kJoinIp:
        ip_before_ = join_ip_;
        typing_ = true;
        typing_act_ = Act::kJoinIp;
        typing_fresh_ = false;
        // A controller has no Ctrl+V: an invite code or address line on the clipboard is pasted at once, as the
        // friend's code row did (anything else there is left alone, and the field is typed as before).
        paste_on_open_ = true;
        drop_open_paste_ = false;
        request_ = Request{Request::Kind::kPaste, {}};
        break;
    case Act::kJoinPassword:
        password_before_ = join_password_;
        typing_ = true;
        typing_act_ = Act::kJoinPassword;
        typing_fresh_ = false;
        break;
    case Act::kJoinPort:
        port_text_ = join_port_.empty() ? std::to_string(CoopTitleMenu::kDefaultPort) : join_port_;
        typing_ = true;
        typing_act_ = Act::kJoinPort;
        typing_fresh_ = true;
        break;
    case Act::kHostPort:
        port_text_ = std::to_string(options_.host_port);
        typing_ = true;
        typing_act_ = Act::kHostPort;
        typing_fresh_ = true;
        break;
    case Act::kJoinUnsaved:
        request_ = Request{Request::Kind::kJoinUnsaved, {}};
        break;
    case Act::kToTitle:
        request_ = Request{Request::Kind::kToTitle, {}};
        break;
    case Act::kJoinNow:
        request_ = Request{Request::Kind::kJoin, join_};
        break;
    case Act::kOpenFind:
        find_page_ = 0;
        Go(Page::kFind);
        break;
    case Act::kOpenNear:     // (P2: the pause Join's lists, each a row of its own; the module hears the one shown;
    case Act::kOpenPublic:   // design-steam-relay-0144 phase 2: Friends asks the Steam link while it shows)
    case Act::kOpenSteam: {
        const Section want = act == Act::kOpenSteam    ? Section::kFriends
                             : act == Act::kOpenPublic ? Section::kPublic
                                                       : Section::kNear;
        if (section_ != want) {
            section_ = want;
            found_.clear(), found_state_.clear();
        }
        find_page_ = 0;
        Go(Page::kFind);
        break;
    }
    case Act::kOpenAddress: Go(Page::kAddress, Act::kJoinIp); break;
    case Act::kOpenFindOptions: Go(Page::kFindOptions); break;
    case Act::kFindList:
    case Act::kFindFilter:
    case Act::kFindSort:
    case Act::kFindPage:
    case Act::kHvPage:
    case Act::kHvSetupPage:
    case Act::kHvSide:
    case Act::kHvRoundGo:
    case Act::kHvAssign1: case Act::kHvAssign2: case Act::kHvAssign3: case Act::kHvAssign4: case Act::kHvAssign5:
        Change(act, 1);
        break;
    case Act::kFindRefresh:   // (the list empties; the module asks again and hands the new one, SetFound)
        find_page_ = 0;
        RefreshFound();
        break;
    case Act::kShowPassword: {
        show_password_ = !show_password_;
        const auto lines = Lines();   // (on the row's first line, however many it has now)
        const auto first =
            std::find_if(lines.begin(), lines.end(), [](const Line& l) { return l.act == Act::kShowPassword; });
        if (first != lines.end()) {
            selected_ = static_cast<std::size_t>(first - lines.begin());
        }
        Clamp();
        break;
    }
    case Act::kNewPassword:
        new_password_.clear();
        typing_ = true;
        typing_act_ = Act::kNewPassword;
        typing_fresh_ = false;
        break;
    case Act::kLetIn:
    case Act::kRefuse:
        if (!session_.asking.empty()) {
            request_ = Request{act == Act::kLetIn ? Request::Kind::kAllow : Request::Kind::kDeny, session_.asking.front()};
        }
        break;
    case Act::kFindSearch:
        search_before_ = find_search_;
        typing_ = true;
        typing_act_ = Act::kFindSearch;
        typing_fresh_ = false;
        break;
    case Act::kFindGame: {
        const auto chosen = GameChosen();
        if (!chosen) break;
        const Found& g = *chosen;
        if (g.steam && g.is_public && CoopTitleMenu::RoomNameOk(g.steam_room)) {
            // A friend's public game (design-lobby-sections-0144): its Steam code with its room's public password,
            // joined at once as a public game on the list is. Nothing of the password is shown or kept.
            join_ip_ = g.join;
            join_port_.clear();
            join_password_ = coop::protocol::public_join_password(g.steam_room);
            UpdateJoinFromIpPort();
            join_password_.clear();
            if (title_) picked_.clear(), picked_host_.clear(), note_.clear();
            Go(JoinForm(), Act::kJoinNow);
            request_ = Request{Request::Kind::kJoin, join_};
            break;
        }
        if (g.steam) {
            // A Steam friend's game: its Steam code on the Join page, then the host's password and Join (the lobby
            // never holds the password). Never a room on the relay: the code goes as it is.
            join_ip_ = g.join;
            join_port_.clear();
            join_password_.clear();
            UpdateJoinFromIpPort();
            if (title_) {
                picked_ = !g.name.empty() ? g.name : g.join;
                picked_host_ = g.host;
                note_.clear();
            }
            Go(JoinForm(), Act::kJoinPassword);
            if (!title_) note_ = {"This game needs the host's password. Type it, then Join."};   // (as PrefillJoin)
            break;
        }
        const bool online = title_ ? g.online : section_ == Section::kPublic;
        join_password_.clear();
        if (online) {
            // (the relay's list names rooms, never PCs: joined as room@relay straight away, so the bare-name rule of a
            // typed line, a PC first, never catches it; a name the relay sent that is not a room name is not joined)
            if (!CoopTitleMenu::RoomNameOk(g.join)) break;
            const std::string_view relay = Trim(options_.relay);
            join_ip_ = g.join + "@" + std::string(relay.empty() ? std::string_view(CoopTitleMenu::kDefaultRelay) : relay);
            join_port_.clear();   // (the relay's port is in the relay line)
        } else {
            join_ip_ = g.join;
            join_port_ = g.port > 0 && g.port != CoopTitleMenu::kDefaultPort ? std::to_string(g.port) : std::string();
        }
        if (online && g.is_public) {
            // A public game: joined at once with no password to type (its password is the room's, as its host made
            // it). The field stays empty: nothing of it is shown or kept.
            join_password_ = coop::protocol::public_join_password(g.join);
            UpdateJoinFromIpPort();
            join_password_.clear();
            Go(JoinForm(), Act::kJoinNow);
            request_ = Request{Request::Kind::kJoin, join_};
            break;
        }
        // (a room on the relay asks its password as a rule (a private game, or an older kit's: never tried with the
        // public password, so an older host's wrong-password count is never touched); a game on this network lets
        // its own network in)
        if (online) {
            PrefillJoin(g.join);
            if (title_) {   // (the title: a page of the password and Join, the game's name over them)
                // (the name the list showed: the room's join name can differ, "test-kokiri" for "kokiri (Mido)")
                picked_ = !g.name.empty() ? g.name : g.host.empty() ? g.join : g.join + " (" + g.host + ")";
                picked_host_ = g.host;
                note_.clear();
                Go(JoinForm(), Act::kJoinPassword);
            }
            break;
        }
        join_password_.clear();
        UpdateJoinFromIpPort();
        Go(JoinForm(), Act::kJoinNow);
        break;
    }
    case Act::kName:
        name_before_ = options_.name;
        typing_ = true;
        typing_act_ = Act::kName;
        typing_fresh_ = false;
        break;
    case Act::kRelay:
    case Act::kRoom:
        name_before_ = act == Act::kRelay ? options_.relay : options_.relay_room;
        // (the built-in relay is not typed over: the field starts empty for one of the player's own, and left empty
        // it is the built-in one again; Esc keeps it)
        if (act == Act::kRelay && options_.relay == CoopTitleMenu::kDefaultRelay) options_.relay.clear();
        typing_ = true;
        typing_act_ = act;
        typing_fresh_ = false;
        break;
    case Act::kModelRestart:   // (design-custom-models-0145 phase 2: twice, as the Mods tab's Restart)
        if (!model_restart_armed_) {
            model_restart_armed_ = true;
        } else {
            model_restart_armed_ = false;
            request_ = Request{Request::Kind::kRestart, {}};
        }
        break;
    case Act::kLook:
    case Act::kPlayers:
    case Act::kVoiceMode:
    case Act::kMic:
    case Act::kChatKey:
    case Act::kController:
    case Act::kKeyboard:
    case Act::kAimStick: case Act::kAimStick2: case Act::kAimStick3: case Act::kAimStick4:
    case Act::kNgPlus:
    case Act::kSaveSet:
    case Act::kDifficulty:
    case Act::kDifficultyLife:
    case Act::kDifficultyDamage:
    case Act::kDifficultyCount:
    case Act::kDifficultyBossLife:
    case Act::kDifficultyBossDamage:
    case Act::kCharChild:
    case Act::kCharAdult:
    case Act::kLocalLayout:
    case Act::kLocalFit:
    case Act::kLocalGames:
    case Act::kDamageTaken:
        Change(act, 1);
        break;
    case Act::kVoice:
    case Act::kMapPlayers:
    case Act::kMapNames:
    case Act::kNameTags:
    case Act::kPartyHealth:
    case Act::kOthersModels:
    case Act::kModel:
    case Act::kEnemyHearts:
    case Act::kCharAges:
    case Act::kSameNetwork:
    case Act::kListRoom:
    case Act::kAutoRejoin:
    case Act::kMatchMods:
    case Act::kComeBack:
    case Act::kOriginal:
    case Act::kSteam:
    case Act::kGameKind:
    case Act::kApproveJoins:
    case Act::kAskNewPlayers:
    case Act::kGoldSkulltulas:
    case Act::kRace:
    case Act::kFloorSwitches:
    case Act::kPickups:
    case Act::kPauseWorld:
    case Act::kPvp:
    case Act::kPartyWait:
    case Act::kDbno:
    case Act::kDbnoBoss:
    case Act::kHv:
    case Act::kHvFriendlyFire:
    case Act::kHvRounds:
    case Act::kHvGoal:
    case Act::kHvInfection:
    case Act::kHvAmbush:
    case Act::kHvProtect:
    case Act::kHvMalice:
    case Act::kHvLook:
    case Act::kHvArea:
    case Act::kHvSwap:
    case Act::kHvHearts:
    case Act::kHvScore:
    case Act::kHvFanfare:
    case Act::kHvSeeHeroes:
    case Act::kDifficultyScale:
        Change(act, 0);   // (a two-value row: A flips it; Change(act, 1) would only set it On)
        break;
    case Act::kHvPreset:
    case Act::kHvVillains:
    case Act::kHvLives:
    case Act::kHvRespawns:
    case Act::kHvBonus:
    case Act::kHvRoundMin:
    case Act::kHvEject:
    case Act::kHvLeave:
    case Act::kHvHop:
    case Act::kHvNear:
    case Act::kHvShowNames:
    case Act::kHvSides:
    case Act::kHvPlace:
    case Act::kHvLock:
    case Act::kHvEngaged:
    case Act::kHvGrace:
    case Act::kHvWarn:
    case Act::kHvWindup:
    case Act::kHvMaliceStart:
    case Act::kHvMaliceTime:
    case Act::kHvMaliceLoss:
    case Act::kHvMaliceHit:
        Change(act, 1);
        break;
    case Act::kDbnoTime:
    case Act::kDbnoHold:
    case Act::kDbnoHearts:
        Change(act, 1);
        break;
    case Act::kNone:
        break;
    }
}

void Menu::Change(Act act, int step) {
    switch (act) {
    case Act::kReportAbout: {   // design-ingame-bug-report-0153
        const int n = static_cast<int>(CoopPlayerReport::kKinds.size());
        int& kind = report_draft_.kind;
        kind = kind < 0 ? (step < 0 ? n - 1 : 0) : (kind + (step < 0 ? n - 1 : 1)) % n;
        break;
    }
    case Act::kReportWith: report_draft_.with = !report_draft_.with; break;
    case Act::kReportPicture:
        if (report_.picture != ReportState::Picture::kNone) report_draft_.picture = !report_draft_.picture;
        break;
    case Act::kLook: {
        const auto& list = CoopTitleMenu::Colours();
        const auto at = std::find(list.begin(), list.end(), options_.colour);
        const std::size_t n = list.size(), i = at == list.end() ? 0 : static_cast<std::size_t>(at - list.begin());
        options_.colour = list[(i + n + static_cast<std::size_t>(step < 0 ? n - 1 : 1)) % n];
        request_ = Request{Request::Kind::kLook, options_.colour};
        break;
    }
    case Act::kPlayers: {
        const int span = CoopTitleMenu::kMaxPlayers - CoopTitleMenu::kMinPlayers + 1;
        const int at = std::clamp(options_.max_players, CoopTitleMenu::kMinPlayers, CoopTitleMenu::kMaxPlayers) -
                       CoopTitleMenu::kMinPlayers;
        options_.max_players = CoopTitleMenu::kMinPlayers + (at + (step < 0 ? span - 1 : 1)) % span;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    }
    case Act::kLocalLayout: {
        local_reshape_ = false;   // (row R2: another plan, the kit asks again)
        std::vector<std::string> offered;
        for (const LocalWord& w : kLocalLayouts) {
            if (!options_.local_split || !w.shares) offered.push_back(w.word);
        }
        const std::string now = LocalLayoutRow(options_.local_layout, options_.local_split).word;   // (the one shown)
        const auto at = std::find(offered.begin(), offered.end(), now);
        const int n = static_cast<int>(offered.size());
        const int i = at == offered.end() ? 0 : static_cast<int>(at - offered.begin()) + (step < 0 ? -1 : 1);
        options_.local_layout = offered[static_cast<std::size_t>((i + n) % n)];
        request_ = Request{Request::Kind::kSave, {}};
        break;
    }
    case Act::kLocalFit:
        local_reshape_ = false;   // (row R2: another plan, the kit asks again)
        options_.local_fit = options_.local_fit == "16:9" ? "fill" : "16:9";
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kLocalGames: {   // (2, 3, 4, 2...: this page only, not saved; Start uses it)
        local_reshape_ = false;   // (row R2: another plan, the kit asks again)
        const int span = kLocalMost - kLocalFewest + 1;
        const int at = std::clamp(local_count_, kLocalFewest, kLocalMost) - kLocalFewest;
        local_count_ = kLocalFewest + (at + (step < 0 ? span - 1 : 1)) % span;
        // (a count above the running games brings the Start row back ABOVE this row (G3c order): the cursor stays
        // on the count, as SetLocal keeps its row, instead of landing on the new row at the same place)
        const auto lines = Lines();
        const auto same = std::find_if(lines.begin(), lines.end(), [](const Line& l) { return l.act == Act::kLocalGames; });
        if (same != lines.end()) selected_ = static_cast<std::size_t>(same - lines.begin());
        break;
    }
    case Act::kVoice:
        options_.voice = step > 0 ? true : step < 0 ? false : !options_.voice;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kSameNetwork:
        options_.same_network_open = !options_.same_network_open;   // (two choices: either way flips it)
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kFindList: {   // (the Section row, design-lobby-sections-0144: round both ways; the module hears the
                             // new one from now; the cursor stays on the row, search, Show and Sort kept)
        std::vector<Section> order;
        if (title_) order.push_back(Section::kAll);
        if (session_.steam_link) order.push_back(Section::kFriends);
        order.push_back(Section::kNear);
        order.push_back(Section::kPublic);
        const auto at = std::find(order.begin(), order.end(), section_);
        const std::size_t n = order.size(), i = at == order.end() ? 0 : static_cast<std::size_t>(at - order.begin());
        section_ = order[(i + (step < 0 ? n - 1 : 1)) % n];
        found_.clear(), found_state_.clear();
        find_page_ = 0;
        Clamp();
        break;
    }
    case Act::kFindFilter:
        find_filter_ = (find_filter_ + (step < 0 ? CoopBrowse::kFilters - 1 : 1)) % CoopBrowse::kFilters;
        find_page_ = 0;
        Clamp();
        break;
    case Act::kFindSort:
        find_sort_ = (find_sort_ + (step < 0 ? CoopBrowse::kSorts - 1 : 1)) % CoopBrowse::kSorts;
        find_page_ = 0;
        Clamp();
        break;
    case Act::kHvSetupPage:   // (round at both ends)
        hv_setup_page_ = (std::clamp(hv_setup_page_, 0, HvSetupPages() - 1) + (step < 0 ? HvSetupPages() - 1 : 1)) %
                         HvSetupPages();
        Clamp();
        break;
    case Act::kTrialFeatRewards: {
        const bool want = step > 0 ? true : step < 0 ? false : !options_.trial_feats_all;
        if (want == options_.trial_feats_all) break;
        options_.trial_feats_all = want;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    }
    case Act::kTrialFeatsPage:   // (round at both ends)
        trial_feats_page_ = (std::clamp(trial_feats_page_, 0, TrialFeatsPages() - 1) +
                             (step < 0 ? TrialFeatsPages() - 1 : 1)) % TrialFeatsPages();
        Clamp();
        break;
    case Act::kHvPage:   // (round at both ends, as Find a game's)
        hv_page_ = (std::clamp(hv_page_, 0, HvPages() - 1) + (step < 0 ? HvPages() - 1 : 1)) % HvPages();
        Clamp();
        break;
    case Act::kHvSide:   // (two sides: either way switches; the server's SIDE_STATE shows it)
        request_ = Request{Request::Kind::kChat, "/side switch"};
        break;
    case Act::kHvAssign1: case Act::kHvAssign2: case Act::kHvAssign3: case Act::kHvAssign4: case Act::kHvAssign5: {
        const std::size_t i = static_cast<std::size_t>(std::max(0, std::clamp(hv_setup_page_, 0, HvSetupPages() - 1) - 1)) * kHvPlayerRows +
                              static_cast<std::size_t>(static_cast<int>(act) - static_cast<int>(Act::kHvAssign1));
        if (i >= session_.sides.size()) break;
        const auto& p = session_.sides[i];
        request_ = Request{Request::Kind::kChat,
                           "/side #" + std::to_string(p.number) +
                               (p.side == coop::protocol::HvSide::villain ? " hero" : " villain")};
        break;
    }
    case Act::kHvRoundGo:
        request_ = Request{Request::Kind::kChat, session_.round_running ? "/round stop" : "/round start"};
        break;
    case Act::kFindPage: {   // (round at both ends: ZR's rule, coop_list_pages.h)
        const std::size_t games = FoundShown().size();
        find_page_ = CoopListPages::Step(FindPage(games), CoopListPages::Pages(static_cast<int>(games), FindPerPage()),
                                         step < 0 ? -1 : 1);
        Clamp();
        break;
    }
    case Act::kGameKind: {
        // (Friends with the code, Steam friends only (only with the Steam link), Anyone: round both ways; two choices
        // without the link, so either way flips it)
        const int n = session_.steam_link ? 3 : 2;
        const int at = session_.steam_link ? static_cast<int>(NextKind()) : options_.public_game ? 1 : 0;
        const int next = (at + (step < 0 ? n - 1 : 1)) % n;
        const GameKind kind = !session_.steam_link ? (next == 1 ? kKindPublic : kKindPrivate) : static_cast<GameKind>(next);
        options_.public_game = kind == kKindPublic;
        options_.friends_only = kind == kKindSteam;
        if (options_.public_game && options_.relay_room.empty()) {   // (a public game needs a name: a ready one)
            options_.relay_room = CoopTitleMenu::Options::RandomRoomName(static_cast<std::uint64_t>(
                std::chrono::steady_clock::now().time_since_epoch().count()));
        }
        // (while hosting, the page shows the session's lines in place of a row's help: the note says it plainly)
        if (session_.hosting) {
            note_.clear();
            if (NextKind() != HostedKind()) {
                note_ = {kNextHostNote};
            }
        }
        request_ = Request{Request::Kind::kSave, {}};
        break;
    }
    case Act::kMic: {
        if (!microphones_) {
            break;
        }
        const auto list = MicChoices(*microphones_, options_.voice_mic);
        const auto at = std::find(list.begin(), list.end(), options_.voice_mic);
        const std::size_t n = list.size(), i = static_cast<std::size_t>(at - list.begin());
        options_.voice_mic = list[(i + (step < 0 ? n - 1 : 1)) % n];
        request_ = Request{Request::Kind::kSave, {}};
        break;
    }
    case Act::kVoiceMode:   // (two choices: either arrow flips it)
        options_.voice_ptt = !options_.voice_ptt;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kChatKey: {
        const auto& list = CoopTitleMenu::ChatKeys();
        const auto at = std::find(list.begin(), list.end(), options_.chat_key);
        const std::size_t n = list.size(), i = at == list.end() ? 0 : static_cast<std::size_t>(at - list.begin());
        options_.chat_key = list[(i + (step < 0 ? n - 1 : 1)) % n];
        request_ = Request{Request::Kind::kSave, {}};
        break;
    }
    case Act::kController:   // (one way round, either arrow: the list depends on the controllers connected now)
        request_ = Request{Request::Kind::kController, {}};
        break;
    case Act::kKeyboard:
        request_ = Request{Request::Kind::kKeyboard, {}};
        break;
    case Act::kAimStick: case Act::kAimStick2: case Act::kAimStick3: case Act::kAimStick4: {
        // (design-n64-aim-stick-0152: Off, On, Inverted; Right and A go on, Left back; the seat is the Act's place)
        auto& m = options_.aim_stick[static_cast<std::size_t>(static_cast<int>(act) - static_cast<int>(Act::kAimStick))];
        const int n = 3, i = static_cast<int>(m);
        m = static_cast<CoopAimStick::Mode>((i + (step < 0 ? n - 1 : 1)) % n);
        request_ = Request{Request::Kind::kSave, {}};
        break;
    }
    case Act::kMapPlayers:
        options_.map_players = step > 0 ? true : step < 0 ? false : !options_.map_players;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kMapNames:
        options_.map_names = step > 0 ? true : step < 0 ? false : !options_.map_names;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kNameTags:
        options_.name_tags = step > 0 ? true : step < 0 ? false : !options_.name_tags;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kOthersModels:
        options_.others_models = step > 0 ? true : step < 0 ? false : !options_.others_models;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kModel: {   // (Link, then each model; round)
        if (models_.empty()) break;
        const std::size_t n = models_.size() + 1;
        std::size_t i = 0;
        for (std::size_t k = 0; k < models_.size(); ++k) {
            if (SameModel(models_[k], model_)) i = k + 1;
        }
        i = (i + (step < 0 ? n - 1 : 1)) % n;
        model_ = i == 0 ? std::string() : models_[i - 1];
        model_restart_armed_ = false;
        request_ = Request{Request::Kind::kModel, model_};
        break;
    }
    case Act::kListRoom:
        options_.list_room = step > 0 ? true : step < 0 ? false : !options_.list_room;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kAutoRejoin:
        options_.auto_rejoin = step > 0 ? true : step < 0 ? false : !options_.auto_rejoin;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kMatchMods:   // (coop_mods_runtime.cpp reads the file again within 2 s)
        options_.match_host_mods = step > 0 ? true : step < 0 ? false : !options_.match_host_mods;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kPartyHealth:   // (Hearts, Bar)
        options_.party_bar = step > 0 ? true : step < 0 ? false : !options_.party_bar;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kEnemyHearts:
        options_.enemy_hearts = step > 0 ? true : step < 0 ? false : !options_.enemy_hearts;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kComeBack:
        options_.come_back = step > 0 ? true : step < 0 ? false : !options_.come_back;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kDamageTaken:
        options_.damage_taken = CoopDifficulty::DamageTakenStep(options_.damage_taken, step < 0 ? -1 : 1);
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kOriginal:
        options_.original_game = step > 0 ? true : step < 0 ? false : !options_.original_game;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kSteam: {   // (steam-opt-in-0151: Settings' Use Steam)
        const bool on = step > 0 ? true : step < 0 ? false : options_.steam != 1;
        options_.steam = on ? 1 : 2;
        request_ = Request{Request::Kind::kSteam, on ? "on" : "off"};
        break;
    }
    case Act::kApproveJoins:
    {   // (a public game's own choice, public_approve_joins: on unless turned off; a private game's approve_joins)
        bool& approve = options_.public_game ? options_.public_approve_joins : options_.approve_joins;
        approve = step > 0 ? true : step < 0 ? false : !approve;
    }
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kAskNewPlayers:   // (design-perma-ban-0144 Phase 2)
        options_.ask_new_players = step > 0 ? true : step < 0 ? false : !options_.ask_new_players;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kGoldSkulltulas:
        options_.gold_own = !options_.gold_own;   // (two choices: either way flips it)
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kPickups:
        options_.pickups_shared = !options_.pickups_shared;   // (two choices, as Gold Skulltulas)
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kTrialArena: {   // design-rogue-core-p2-rows-0145 B: Sealed room -> Ganon's Tower -> Hyrule Field, both ways
        if (Guest() || TrialOn()) break;
        static constexpr std::string_view kCycle[] = {"", "GanondorfStage", "HyruleField"};   // ("": BarinadeStage)
        constexpr std::size_t n = std::size(kCycle);
        const auto at = std::find(std::begin(kCycle), std::end(kCycle), options_.trial_arena);
        const std::size_t i = at == std::end(kCycle) ? 0 : static_cast<std::size_t>(at - std::begin(kCycle));
        options_.trial_arena = std::string(kCycle[(i + (step < 0 ? n - 1 : 1)) % n]);
        request_ = Request{Request::Kind::kSave, {}};
        break;
    }
    case Act::kTrialKit:
        if (!TrialKitPick()) break;
        options_.trial_kit =
            std::string(CoopRogueKits::Of(CoopRogueKits::Next(CoopRogueKits::ByKey(options_.trial_kit), step)).key);
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kTrialShrines: {
        if (Guest() || TrialOn()) break;
        const bool want = step > 0 ? true : step < 0 ? false : !options_.trial_shrines;
        if (want == options_.trial_shrines) break;
        options_.trial_shrines = want;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    }
    case Act::kRace: {
        const bool want = step > 0 ? true : step < 0 ? false : !options_.race;
        if (want && !options_.race && options_.hv.on) break;   // (its row says why)
        if (want && !options_.race && TrialOn()) break;        // (design-rogue-core 4.6: its row says why)
        options_.race = want;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    }
    case Act::kFloorSwitches:
        options_.floor_switches = step > 0 ? true : step < 0 ? false : !options_.floor_switches;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kPauseWorld:
        options_.pause_world = step > 0 ? true : step < 0 ? false : !options_.pause_world;
        request_ = Request{Request::Kind::kSave, {}};
        break;
    case Act::kHv: case Act::kHvHearts: case Act::kHvScore: case Act::kHvFanfare: case Act::kHvArea: case Act::kHvSwap: case Act::kHvLook: case Act::kHvPreset: case Act::kHvVillains: case Act::kHvLives: case Act::kHvRespawns: case Act::kHvBonus:
    case Act::kHvFriendlyFire: case Act::kHvRounds: case Act::kHvGoal: case Act::kHvRoundMin: case Act::kHvEject:
    case Act::kHvLeave:
    case Act::kHvHop: case Act::kHvNear: case Act::kHvSeeHeroes: case Act::kHvShowNames:
    case Act::kHvSides: case Act::kHvPlace: case Act::kHvInfection: case Act::kHvAmbush: case Act::kHvLock: case Act::kHvEngaged:
    case Act::kHvProtect: case Act::kHvGrace: case Act::kHvWarn: case Act::kHvWindup:
    case Act::kHvMalice: case Act::kHvMaliceStart: case Act::kHvMaliceTime: case Act::kHvMaliceLoss:
    case Act::kHvMaliceHit: {
        if (Guest() || RoleOf(session_) == Role::kHostNow) break;   // (a guest, and a migrated host, see the session's)
        if (act == Act::kHv && !options_.hv.on && step >= 0 && RaceBlocksHv()) break;   // (its row says why)
        if (act == Act::kHv && !options_.hv.on && step >= 0 && TrialOn()) break;   // (design-rogue-core 4.6)
        if (act == Act::kHv && InSession() && session_.hv_stage == coop::protocol::HvStage::started) break;   // (Stop first)
        coop::protocol::HvSettings& s = options_.hv;
        const auto flip = [&](bool& b) { b = step > 0 ? true : step < 0 ? false : !b; };
        // The next value in `list` from `at` (wrapping; a value not in the list starts from the first).
        const auto next = [&](std::initializer_list<int> list, int at) {
            const std::vector<int> v(list);
            auto i = std::find(v.begin(), v.end(), at);
            const std::size_t n = v.size();
            std::size_t k = i == v.end() ? 0 : std::size_t(i - v.begin());
            k = step < 0 ? (k + n - 1) % n : (k + 1) % n;
            return v[k];
        };
        constexpr int kU = coop::protocol::kHvUnlimited, kAuto = coop::protocol::kHvByMode;
        switch (act) {
        case Act::kHv: flip(s.on); break;
        case Act::kHvFriendlyFire: flip(s.friendly_fire); break;
        case Act::kHvRounds: flip(s.rounds); break;
        case Act::kHvInfection: flip(s.infection); break;
        case Act::kHvGoal:
            s.goal = s.goal == coop::protocol::RoundGoal::survive ? coop::protocol::RoundGoal::banish
                                                                  : coop::protocol::RoundGoal::survive;
            break;
        case Act::kHvLook: flip(s.navi_look); break;
        case Act::kHvArea: flip(s.round_area); break;
        case Act::kHvSwap: flip(s.swap_sides); break;
        case Act::kHvHearts: flip(s.banish_hearts); break;
        case Act::kHvScore: flip(s.score); break;
        case Act::kHvFanfare: flip(s.fanfare); break;
        case Act::kHvPreset: {
            const int at = HvPresetOf(s);   // (Custom: Right and A to Casual, Left to Match)
            s = HvPreset(at < 0 ? (step < 0 ? 2 : 0) : (at + (step < 0 ? 2 : 1)) % 3, s);
            break;
        }
        case Act::kHvVillains:
            s.villains = std::uint8_t(next({0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}, s.villains));
            break;
        case Act::kHvLives:
            s.villain_lives = std::uint8_t(next({kU, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 15, 20}, s.villain_lives));
            break;
        case Act::kHvRespawns:
            s.hero_respawns = std::uint8_t(next({kAuto, kU, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 15, 20}, s.hero_respawns));
            break;
        case Act::kHvBonus:
            s.bonus_pct = std::uint16_t(next({0, 25, 50, 75, 100, 150, 200, 300, 400}, s.bonus_pct));
            break;
        case Act::kHvRoundMin:
            s.round_min = std::uint8_t(next({2, 3, 5, 10, 15, 20, 30, 45, 60}, s.round_min));
            break;
        case Act::kHvEject: s.eject_s = std::uint8_t(next({0, 3, 5, 10, 15, 20, 30, 45, 60}, s.eject_s)); break;
        case Act::kHvLeave: s.leave_s = std::uint8_t(next({0, 1, 2, 3, 5, 10, 15, 20, 30}, s.leave_s)); break;
        case Act::kHvHop: s.hop_s = std::uint8_t(next({0, 1, 2, 3, 5, 10, 15, 20, 30}, s.hop_s)); break;
        case Act::kHvSides: s.host_sides = !s.host_sides; break;
        case Act::kHvPlace: {   // (the whole world, then each place this save entered; all of them while not known)
            if (InSession() && session_.hv_stage == coop::protocol::HvStage::started) break;   // (Stop first)
            std::vector<std::string> list{std::string()};
            for (std::size_t i = 0; i < coop::protocol::kHvPlaces.size(); ++i) {
                if (session_.hv_entered && (*session_.hv_entered & (1u << i)) == 0) continue;
                list.emplace_back(coop::protocol::kHvPlaces[i].scene);
            }
            auto at = std::find(list.begin(), list.end(), s.place);
            const std::size_t n = list.size();
            std::size_t k = at == list.end() ? 0 : static_cast<std::size_t>(at - list.begin());
            k = at == list.end() ? (step < 0 ? n - 1 : 0) : step < 0 ? (k + n - 1) % n : (k + 1) % n;
            s.place = list[k];
            break;
        }
        case Act::kHvShowNames:
            s.show_names = coop::protocol::HvNames(next({0, 1, 2}, int(s.show_names)));
            break;
        case Act::kHvSeeHeroes: flip(s.see_heroes); break;
        case Act::kHvAmbush: flip(s.ambush); break;
        case Act::kHvProtect: flip(s.protect); break;
        case Act::kHvEngaged:
            s.engaged = s.engaged == coop::protocol::HvEngaged::noticed ? coop::protocol::HvEngaged::chasing
                                                                        : coop::protocol::HvEngaged::noticed;
            break;
        case Act::kHvLock: s.lock_s = std::uint8_t(next({0, 3, 5, 8, 10, 12, 15, 20, 25, 30}, s.lock_s)); break;
        case Act::kHvGrace: s.grace_s = std::uint8_t(next({0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10}, s.grace_s)); break;
        case Act::kHvWarn: s.warn = coop::protocol::HvWarn(next({0, 1, 2}, int(s.warn))); break;
        case Act::kHvWindup: s.windup_s = std::uint8_t(next({0, 1, 2, 3}, s.windup_s)); break;
        case Act::kHvMalice: flip(s.malice); break;
        case Act::kHvMaliceStart: s.malice_start = std::uint8_t(next({0, 1, 2, 3}, s.malice_start)); break;
        case Act::kHvMaliceTime:
            s.malice_s = std::uint16_t(next({0, 30, 60, 90, 120, 180, 300, 600}, s.malice_s));
            break;
        case Act::kHvMaliceLoss:
            s.malice_loss_pct = std::uint8_t(next({0, 25, 50, 75, 100, 150, 200}, s.malice_loss_pct));
            break;
        case Act::kHvMaliceHit:
            s.malice_hit_pct = std::uint8_t(next({0, 10, 25, 50, 100}, s.malice_hit_pct));
            break;
        case Act::kHvNear: s.near_m = std::uint8_t(next({0, 3, 4, 5, 6, 8, 10, 15, 20, 30}, s.near_m)); break;
        default: break;
        }
        request_ = Request{Request::Kind::kSave, {}};
        break;
    }
    case Act::kPvp: {
        const bool now = session_.rules ? session_.pvp : options_.pvp;
        const bool want = step > 0 ? true : step < 0 ? false : !now;
        options_.pvp = want;   // (the next Host's too: the module saves the options with the chat line)
        request_ = session_.rules ? Request{Request::Kind::kChat, want ? "/pvp on" : "/pvp off"}
                                  : Request{Request::Kind::kSave, {}};
        break;
    }
    case Act::kNewerSave:
        newer_keep_ = step > 0 ? true : step < 0 ? false : !newer_keep_;
        break;
    case Act::kPartyWait: {
        const bool now = session_.rules ? session_.party_wait : options_.party_wait;
        const bool want = step > 0 ? true : step < 0 ? false : !now;
        options_.party_wait = want;   // (the next Host's too, as PvP's)
        request_ = session_.rules ? Request{Request::Kind::kChat, want ? "/wait on" : "/wait off"}
                                  : Request{Request::Kind::kSave, {}};
        break;
    }
    case Act::kDbno:
        if (session_.rules) {
            const bool want = step > 0 ? true : step < 0 ? false : !session_.dbno;
            request_ = Request{Request::Kind::kChat, want ? "/dbno on" : "/dbno off"};
        }
        break;
    case Act::kDbnoBoss:
        if (session_.rules) {
            const bool want = step > 0 ? true : step < 0 ? false : !session_.dbno_boss;
            request_ = Request{Request::Kind::kChat, want ? "/dbno boss on" : "/dbno boss off"};
        }
        break;
    case Act::kDbnoTime:      // (steps of 5 seconds, 10 to 240, round)
    case Act::kDbnoHold:      // (steps of half a second, 0.5 to 10)
    case Act::kDbnoHearts: {  // (steps of half a heart, 0.5 to 20)
        if (!session_.rules) break;
        const bool time = act == Act::kDbnoTime, hold = act == Act::kDbnoHold;
        const int lo = time ? 10 : hold ? 5 : 2, hi = time ? 240 : hold ? 100 : 80, by = time ? 5 : hold ? 5 : 2;
        const int at = time ? session_.dbno_bleed_s : hold ? session_.dbno_revive_tenths : session_.dbno_revive_life;
        int next = (std::clamp(at, lo, hi) / by) * by + (step < 0 ? -by : by);
        if (next > hi) next = lo;
        if (next < lo) next = hi;
        request_ = Request{Request::Kind::kChat, std::string(time ? "/dbno time " : hold ? "/dbno hold " : "/dbno hearts ") +
                                                     Halves(next, time ? 1 : hold ? 10 : 4)};
        break;
    }
    case Act::kSaveSet:   // (Navi) two choices: either arrow flips it
        mp_saves_ = !mp_saves_;
        request_ = Request{Request::Kind::kSaveSet, mp_saves_ ? "multiplayer" : "solo"};
        break;
    case Act::kDifficulty:
    case Act::kDifficultyScale:
    case Act::kDifficultyLife:
    case Act::kDifficultyDamage:
    case Act::kDifficultyCount:
    case Act::kDifficultyBossLife:
    case Act::kDifficultyBossDamage: {   // (the host's: the server says it to everyone, the chat says it then; with no
                                    // session the next lobby's, kept at once)
        if (!DifficultyEditable()) {
            break;
        }
        const CoopDifficulty::Choice now = DifficultyShown();
        const int way = step < 0 ? -1 : 1;
        const CoopDifficulty::Choice next =
            act == Act::kDifficulty ? DifficultyAt(now, DifficultyIndex(now) + way)
            : act == Act::kDifficultyScale   // (two values: A and either arrow flip it, as Save set's; RIGHT or A on
                                             // On asked for On and did nothing, lane 1 2026-12-11)
                ? CoopDifficulty::WithAuto(now, !now.auto_scale)
            : CoopDifficulty::WithSlider(
                  now,
                  act == Act::kDifficultyLife         ? CoopDifficulty::Slider::hp
                  : act == Act::kDifficultyDamage     ? CoopDifficulty::Slider::damage
                  : act == Act::kDifficultyBossLife   ? CoopDifficulty::Slider::boss_hp
                  : act == Act::kDifficultyBossDamage ? CoopDifficulty::Slider::boss_damage
                                                      : CoopDifficulty::Slider::count,
                  way);
        if (!(next == now)) {
            difficulty_wish_ = next;
            request_ = Request{Request::Kind::kDifficulty, CoopDifficulty::FormatChoice(next)};
        }
        break;
    }
    case Act::kCharAges:
        char_ages_.on = step > 0 ? true : step < 0 ? false : !char_ages_.on;
        request_ = Request{Request::Kind::kCharAges, char_ages_.on ? "on" : "off"};
        break;
    case Act::kCharChild:
    case Act::kCharAdult: {   // round the pickable characters (Link first)
        const auto& list = char_ages_.characters;
        if (list.empty()) break;
        int& pick = act == Act::kCharChild ? char_ages_.child : char_ages_.adult;
        std::size_t at = 0;
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (list[i].first == pick) at = i;
        }
        at = (at + (step < 0 ? list.size() - 1 : 1)) % list.size();
        pick = list[at].first;
        request_ = Request{Request::Kind::kCharAges,
                           std::string(act == Act::kCharChild ? "child=" : "adult=") + std::to_string(pick)};
        break;
    }
    case Act::kNgPlus:   // (Navi) Off, NG+ 1 ... the highest unlocked, round
        if (ngplus_unlocked_ > 0) {
            const int span = ngplus_unlocked_ + 1;
            ngplus_level_ = (std::clamp(ngplus_level_, 0, ngplus_unlocked_) + (step < 0 ? span - 1 : 1)) % span;
            request_ = Request{Request::Kind::kNgPlus, std::to_string(ngplus_level_)};
        }
        break;
    default:
        break;
    }
}

void Menu::Select(std::size_t row) {
    if (page_ == Page::kCustomize) {
        if (typing_) return;
        if (snail_home_) {   // (Your name only)
            customize_name_ = true;
            return;
        }
        if (!customize_.editing()) {   // (row 0: Your name; the parts one row down)
            customize_name_ = row == 0;
            if (row > 0) customize_.Select(row - 1);
            return;
        }
        customize_.Select(row);
        return;
    }
    const auto lines = Lines();
    if (typing_ || row >= lines.size() || !Selectable(lines[row]) || row == selected_) {
        return;
    }
    selected_ = row;
}

void Menu::Click(std::size_t row, int side) {
    if (page_ == Page::kCustomize) {
        note_.clear();
        if (typing_) {   // (a click elsewhere ends the name's typing, kept)
            if (row != 0 || customize_.editing()) EndTyping(true);
            return;
        }
        if (!customize_.editing()) {
            customize_name_ = row == 0 || snail_home_;
            if (row == 0) {
                Decide(Act::kName);   // (a click on Your name: its typing)
                return;
            }
            if (snail_home_) return;   // (the note under it: words only)
            customize_.Click(row - 1, side);
            TakeCustomize();
            return;
        }
        customize_.Click(row, side);
        TakeCustomize();
        return;
    }
    const auto lines = Lines();
    if (row >= lines.size() || !Selectable(lines[row])) {
        return;
    }
    if (typing_ && row != selected_) {
        EndTyping(typing_act_ != Act::kNewPassword);   // (a new join password goes to the host on Enter only)
        return;   // (the click ended the typing; the next one chooses)
    }
    selected_ = row;
    const Line& line = lines[row];
    if (line.row.kind == RowKind::kAction || line.row.fixed) {
        Press(Input::kDecide);   // (a dim row: Press says why)
    } else if (side != 0) {
        note_.clear();
        Change(line.act, side);
    }
}

bool Menu::SetTyped(const std::vector<std::uint32_t>& text) {
    std::string* t = Typed();
    if (t == nullptr) {
        return false;
    }
    paste_on_open_ = false;
    drop_open_paste_ = true;   // (the window's text is the field's now: a clipboard asked on open is not used)
    t->clear();
    typing_fresh_ = false;
    replace_typed_ = false;
    for (const std::uint32_t cp : text) {
        Char(cp);
    }
    return true;
}

bool Menu::Char(std::uint32_t cp) {
    if (std::exchange(paste_on_open_, false)) {
        drop_open_paste_ = true;   // (a key typed first: the clipboard asked on open is not used when it comes)
    }
    std::string* t = Typed();
    if (t == nullptr) {
        return false;
    }
    if (cp < 0x20 || cp == 0x7F) {
        return true;
    }
    if (typing_act_ == Act::kHostPort || typing_act_ == Act::kJoinPort) {
        if (cp < '0' || cp > '9') {
            return true;
        }
        if (typing_fresh_) {
            t->clear();
            typing_fresh_ = false;
        }
        if (t->size() >= kMaxPortBytes) {
            return true;
        }
        t->push_back(static_cast<char>(cp));
        return true;
    }
    const std::string add = CoopTitleMenu::Utf8(cp);
    if (add.empty()) {
        return true;
    }
    if (replace_typed_ && t == &join_) {   // a new code, not more of the old one
        join_.clear();
    }
    replace_typed_ = false;
    if (typing_act_ == Act::kRoom && !(std::isalnum(static_cast<unsigned char>(add[0])) != 0 || add == "-" || add == "_")) {
        return true;   // (a room name: letters, digits, - and _ only)
    }
    if (typing_act_ == Act::kRelay &&
        !(add.size() == 1 && (std::isalnum(static_cast<unsigned char>(add[0])) != 0 || add == "." || add == "-" || add == ":"))) {
        return true;   // (a relay line: host[:port], letters, digits, '.', '-' and ':')
    }
    if (typing_act_ == Act::kNewPassword && add == " ") {
        return true;   // (a join password has no spaces)
    }
    if (typing_act_ == Act::kReportText) {   // (counted in characters, as the name is)
        if (CodePoints(*t) < CoopPlayerReport::kMaxChars) *t += add;
        return true;
    }
    const std::size_t max_bytes = typing_act_ == Act::kRoom || typing_act_ == Act::kFindSearch ? 24
                                  : typing_act_ == Act::kRelay         ? 128
                                  : typing_act_ == Act::kJoinIp        ? kMaxIpBytes
                                  : typing_act_ == Act::kJoinPassword || typing_act_ == Act::kNewPassword
                                      ? CoopTitleMenu::kMaxPasswordBytes
                                                                      : kMaxJoinBytes;
    if (typing_act_ == Act::kName ? CodePoints(*t) >= CoopTitleMenu::kMaxNameChars : t->size() + add.size() > max_bytes) {
        return true;
    }
    *t += add;
    return true;
}

bool Menu::PasteText(std::string_view text) {
    const std::string line = std::string(Trim(CoopTitleMenu::OneLine(text)));
    if (std::exchange(drop_open_paste_, false)) {
        return true;
    }
    const bool on_open = std::exchange(paste_on_open_, false);
    if (on_open && typing_ && typing_act_ == Act::kJoinIp) {
        if (!JoinLineShaped(line)) {
            return true;   // (not a code or an address: the field stays open to be typed)
        }
        if (CodeShaped(line)) {   // (an invite code: the page holds it, as a Ctrl+V on the page does)
            EndTyping(false);
            join_ = line.substr(0, Utf8Start(line, std::min(line.size(), kMaxJoinBytes)));
            SyncManualJoinFromText();
            replace_typed_ = false;
            Go(JoinForm(), Act::kJoinNow);
            return true;
        }
    }
    if (typing_ && typing_act_ == Act::kJoinIp) {
        if (line.empty()) {
            return true;
        }
        const auto target = CoopTitleMenu::ReadJoin(line, {});
        if (const auto* addr = std::get_if<CoopTitleMenu::JoinAddress>(&target)) {
            join_ip_ = addr->server;
            EndTyping(true);
            if (!addr->password.empty()) {
                join_password_ = addr->password;
                UpdateJoinFromIpPort();
            }
        } else {
            join_ip_ = line.substr(0, Utf8Start(line, std::min(line.size(), kMaxIpBytes)));
            EndTyping(true);
        }
        if (note_.empty() && !Trim(join_).empty()) {
            Go(JoinForm(), Act::kJoinNow);
        }
        return true;
    }
    if (!typing_ && (page_ == Page::kJoin || page_ == Page::kAddress)) {
        // (Ctrl+V on the Password row, not opened yet: into the password, as a paste into that field; the room,
        // address or Steam code above it stays. A Steam friend's game lands here: it took the code's place)
        const auto lines = Lines();
        if (selected_ < lines.size() && lines[selected_].act == Act::kJoinPassword && !lines[selected_].row.fixed &&
            !CodeShaped(line)) {   // (an invite code holds its password: it fills the page, below)
            password_before_ = join_password_;
            typing_ = true;
            typing_act_ = Act::kJoinPassword;
            typing_fresh_ = false;
        }
    }
    if (typing_ && typing_act_ == Act::kJoinPassword) {
        if (line.empty()) {
            return true;
        }
        // The host's copied line, "<Steam code, room or address> <password>" (HostShareCode, RelayShareLine), read as
        // Join reads it (ReadJoin): its password goes in the field. Taken whole, its space had the password refused,
        // so it could only be typed. A line for another game than the one above fills its address too, as a paste
        // into Type a room or address does. A bare password stays as it is.
        std::string password = line;
        const auto target = CoopTitleMenu::ReadJoin(line, {});
        // (only a line naming a game as Join reads one: a Steam code, an address or room@relay, or the game above;
        // other words with a space are no join line: refused as a password, the game above stays)
        const auto* addr = std::get_if<CoopTitleMenu::JoinAddress>(&target);
        const std::string shown = join_ip_ + (join_port_.empty() ? std::string() : ":" + join_port_);
        if (addr != nullptr && !addr->password.empty() &&
            (addr->server == shown || addr->server.find_first_of(".:@") != std::string::npos ||
             CoopSteamLink::IsSteamCode(addr->server))) {
            password = addr->password;
            if (addr->server != shown) {
                EndTyping(false);
                ip_before_ = join_ip_;
                join_ip_ = addr->server;
                typing_ = true;
                typing_act_ = Act::kJoinIp;
                EndTyping(true);   // (its port split off, the old password dropped: as typed there)
                password_before_ = join_password_;
                typing_ = true;
                typing_act_ = Act::kJoinPassword;
            }
        }
        join_password_ = password.substr(0, Utf8Start(password, std::min(password.size(), CoopTitleMenu::kMaxPasswordBytes)));
        EndTyping(true);
        if (note_.empty() && !Trim(join_).empty()) {
            Go(JoinForm(), Act::kJoinNow);
        }
        return true;
    }
    if (typing_ && typing_act_ == Act::kNewPassword) {   // (in place of what was typed; Enter gives it to the host)
        if (!line.empty()) {
            new_password_ = line.substr(0, Utf8Start(line, std::min(line.size(), CoopTitleMenu::kMaxPasswordBytes)));
        }
        return true;
    }
    if (typing_ && (typing_act_ == Act::kJoinPort || typing_act_ == Act::kHostPort)) {
        if (line.empty()) {
            return true;
        }
        const Act was = typing_act_;
        typing_fresh_ = false;
        port_text_ = line.substr(0, Utf8Start(line, std::min(line.size(), kMaxPortBytes)));
        EndTyping(true);
        if (note_.empty() && was == Act::kJoinPort && !Trim(join_).empty()) {
            Go(JoinForm(), Act::kJoinNow);
        }
        return true;
    }
    if (page_ == Page::kJoin || page_ == Page::kAddress) {
        const auto lines = Lines();
        // (a code or an address line pasted on the page fills it, as the code's row did: the room or address row
        // open to it; P2: the pause Join's Paste code and join row too)
        if (std::none_of(lines.begin(), lines.end(), [](const Line& l) {
                return (l.act == Act::kJoinIp || l.act == Act::kPasteJoin) && !l.row.fixed;
            })) {
            return false;
        }
        if (line.empty()) {
            if (join_.empty()) {   // (with a code in the field: it stays, to be edited or typed over)
                note_ = {"Nothing to paste: copy the room name or address first. You can also type it."};
            }
            return true;
        }
        join_ = line.substr(0, Utf8Start(line, std::min(line.size(), kMaxJoinBytes)));   // in place of the old one
        SyncManualJoinFromText();
        typing_ = false;
        typing_act_ = Act::kNone;
        typing_fresh_ = false;
        replace_typed_ = false;
        Go(JoinForm(), Act::kJoinNow);
        // (the title's Paste a code with a whole invite code: it joins at once. The code holds the address and the
        // password, so nothing is left to fill, and Join was the next press every time: one press, not two. An address
        // or a room name waits on Join, as it may still need its password)
        if (title_ && CodeShaped(join_)) request_ = Request{Request::Kind::kJoin, join_};
        return true;
    }
    std::string* t = Typed();
    if (t == nullptr) {
        return false;
    }
    for (std::size_t i = 0; i < line.size();) {   // character by character, so the name's limit holds
        const unsigned char c = static_cast<unsigned char>(line[i]);
        std::size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        n = std::min(n, line.size() - i);
        if (CodePoints(*t) >= (typing_act_ == Act::kReportText ? CoopPlayerReport::kMaxChars : CoopTitleMenu::kMaxNameChars)) {
            break;
        }
        *t += line.substr(i, n);
        i += n;
    }
    return true;
}

// ---------------------------------------------------------------------------

std::optional<std::string> Menu::Field() const {
    const std::string* t = const_cast<Menu*>(this)->Typed();   // (read only)
    if (t == nullptr) return std::nullopt;
    // A join password is never drawn, and its stars must never come back as the password: the field starts empty (the
    // row's stars are its hint), what is typed replaces the password, Enter alone keeps it.
    if (typing_act_ == Act::kJoinPassword || typing_act_ == Act::kNewPassword) return std::string();
    return *t;
}

View Menu::view() const {
    View v;
    if (page_ == Page::kCustomize && snail_home_) {   // (one home: Your name, and where Link's colours are)
        Row name;
        name.name = "Your name";
        name.value = options_.name;
        name.own_value = true;   // (the player's own name: never looked up, "Link" stays "Link")
        name.kind = RowKind::kAction;
        v.rows.push_back(std::move(name));
        for (Row& r : NoteRows(kSnailHomeNote, title_)) v.rows.push_back(std::move(r));
        v.selected = 0;
        v.typing = typing_;
        v.field = Field();
        v.help_title = CoopI18n::Tr("Your name");
        v.help = !note_.empty() ? JoinedTr(note_)
                                : CoopI18n::Tr("The name the other players see over your Link and in the chat: 1 to 16 "
                                               "characters.");
        return v;
    }
    if (page_ == Page::kCustomize) {   // (its own rows: coop_look_menu.h; Your name above them)
        const CoopLookMenu::View c = customize_.view();
        const bool name_row = !customize_.editing();
        if (name_row) {
            Row name;
            name.name = "Your name";
            name.value = options_.name;
            name.own_value = true;
            name.kind = RowKind::kAction;
            v.rows.push_back(std::move(name));
        }
        for (const CoopLookMenu::Row& r : c.rows) {
            Row row;
            row.name = r.name;
            row.value = r.value;
            row.kind = static_cast<RowKind>(r.kind);
            row.left = r.left;
            row.right = r.right;
            v.rows.push_back(std::move(row));
        }
        v.selected = !name_row ? c.selected : customize_name_ || typing_ ? 0 : c.selected + 1;
        v.typing = typing_;
        v.field = Field();
        v.help_title = name_row && (customize_name_ || typing_) ? CoopI18n::Tr("Your name") : CoopI18n::Tr(c.help_title);
        v.help = !note_.empty() ? JoinedTr(note_)
                 : name_row && (customize_name_ || typing_)
                     ? CoopI18n::Tr("The name the other players see over your Link and in the chat: 1 to 16 characters.")
                 : CoopI18n::Tr(c.help);
        v.change = c.change;
        v.confirm = c.confirm;
        v.back = c.back;
        return v;
    }
    const auto lines = Lines();
    for (const Line& l : lines) {
        v.rows.push_back(l.row);
    }
    const Line* line = selected_ < lines.size() && Selectable(lines[selected_]) ? &lines[selected_] : nullptr;
    v.selected = line != nullptr ? static_cast<int>(selected_) : -1;
    v.typing = typing_;
    v.field = Field();
    const bool mine = InSession() && !session_.by_launcher;
    // What Host or Join is doing, or why it failed, on its own page: there the row's help gives way to it.
    const bool your_game = page_ == Page::kYourGame;
    const bool host_page = (page_ == Page::kHost || your_game) && session_.hosting,
               join_page = (page_ == Page::kJoin || page_ == Page::kAddress || your_game) && !session_.hosting;
    const bool said = !session_.by_launcher && (host_page || join_page) && !session_.lines.empty() &&
                      (mine || session_.state == State::kFailed);
    switch (page_) {
    case Page::kMain:
        v.help_title = CoopI18n::Tr("Multiplayer");
        break;
    case Page::kHost:
        v.help_title = CoopI18n::Tr("Host a game");
        break;
    case Page::kJoin:
        v.help_title = CoopI18n::Tr("Join a game");
        break;
    case Page::kLocal:
        v.help_title = CoopI18n::Tr("Local co-op");
        if (local_.player >= kLocalFewest) {
            v.help = CoopI18n::Tr("One of this PC's games: game 1 hosts the session and this game joined it. Your "
                                  "controller, colour and name are this game's own (Settings).");
            break;
        }
        if (local_.offered) {
            v.help = CoopI18n::Tr("Two to four games on this PC, one per controller. Pick how many, then Start.");
            break;
        }
        v.help = CoopI18n::Tr("Two full games on this PC (experimental), 10 GB of RAM each.");
        break;
    case Page::kSettings: v.help_title = CoopI18n::Tr("Settings"); break;
    case Page::kCommands: v.help_title = CoopI18n::Tr("Commands"); break;
    case Page::kYourGame: v.help_title = CoopI18n::Tr("Your game"); break;
    case Page::kInvite: v.help_title = CoopI18n::Tr("Invite a friend"); break;
    case Page::kConnection: v.help_title = CoopI18n::Tr("Connection"); break;
    case Page::kRules: v.help_title = CoopI18n::Tr("Game rules"); break;
    case Page::kQuestion: v.help_title = CoopI18n::Tr(QuestionTitle()); break;
    case Page::kSetYou: v.help_title = CoopI18n::Tr("You"); break;
    case Page::kSetVoice: v.help_title = CoopI18n::Tr("Voice"); break;
    case Page::kSetControls: v.help_title = CoopI18n::Tr("Controls"); break;
    case Page::kSetMap: v.help_title = CoopI18n::Tr("Map"); break;
    case Page::kSetHosting: v.help_title = CoopI18n::Tr("Hosting"); break;
    case Page::kSetGame: v.help_title = CoopI18n::Tr("Game"); break;
    case Page::kWhoCanJoin: v.help_title = CoopI18n::Tr("Who can join"); break;
    case Page::kDownButNotOut: v.help_title = CoopI18n::Tr("Down but not out"); break;
    case Page::kSharedItems: v.help_title = CoopI18n::Tr("Shared items"); break;
    case Page::kDifficulty: v.help_title = CoopI18n::Tr("Difficulty"); break;
    case Page::kGameModes: v.help_title = CoopI18n::Tr("Game modes"); break;
    case Page::kHvSetup: v.help_title = CoopI18n::Tr("Heroes vs Villains"); break;
    case Page::kHvRules: v.help_title = CoopI18n::Tr("More rules"); break;
    case Page::kCustomDifficulty: v.help_title = CoopI18n::Tr("Custom values"); break;
    case Page::kCustomize:   // (above)
        break;
    case Page::kFind:   // (P2: the pause Join's two lists say which; the title's page stays Browse games)
        v.help_title = CoopI18n::Tr(title_ ? "Browse games" : SectionName());
        break;
    case Page::kAddress: v.help_title = CoopI18n::Tr("Type an address"); break;
    case Page::kFindOptions: v.help_title = CoopI18n::Tr("List options"); break;
    case Page::kTrial: v.help_title = CoopI18n::Tr("Trial of Courage"); break;
    case Page::kTrialFeats: v.help_title = CoopI18n::Tr("Feats"); break;
    case Page::kReport: v.help_title = CoopI18n::Tr("Report a problem"); break;
    }
    if (page_ == Page::kJoin && seed_offer_) {   // (seed gate: its lines are the rows; the help line only says why)
        v.help = !title_ && !seed_offer_->menu_help.empty() ? seed_offer_->menu_help
                                                             : seed_offer_->help;   // (the title stays the Join page's)
    } else if (!note_.empty()) {
        v.help = JoinedTr(note_);
    } else if (said) {
        v.help = JoinedTr(session_.lines);
    } else if (line != nullptr) {
        v.help = line->help_done ? line->help : CoopI18n::Tr(line->help);
    } else if (session_.by_launcher && (page_ == Page::kHost || page_ == Page::kJoin)) {
        v.help = CoopI18n::Tr(kByLauncher);   // (LauncherLines' page has no row to select)
    }
    if (mine && (host_page || join_page)) {
        v.hint = session_.code;
    }
    // (the gold line in the player's language: the composed ones are the table's shapes)
    if (session_.by_launcher) {
        v.gold = session_.players > 1
                     ? CoopI18n::Tr("Co-op is on: " + std::to_string(session_.players) + " players")
                     : CoopI18n::Tr("Co-op is on");
    } else if (mine && session_.hosting) {
        v.gold = session_.state != State::kHosting ? CoopI18n::Tr("Starting your game...")
                 : session_.players > 1
                     ? CoopI18n::Tr("Hosting: " + std::to_string(session_.players) + " players")
                     : CoopI18n::Tr("Hosting: waiting for friends");
    } else if (mine && RoleOf(session_) == Role::kHostNow) {   // (a migrated host: the host's line, its server's count)
        v.gold = session_.players > 1 ? CoopI18n::Tr("Hosting: " + std::to_string(session_.players) + " players")
                                      : CoopI18n::Tr("Hosting: waiting for friends");
    } else if (mine) {
        v.gold = session_.state == State::kJoined ? CoopI18n::Tr("In a friend's game") : CoopI18n::Tr("Joining...");
    }
    if (typing_) {
        v.confirm = "Done";
        v.back = "Cancel";
        return v;
    }
    if (line != nullptr) {
        if (line->act == Act::kCommand || line->read) {
            // (nothing to press: the row is read)
        } else if (line->row.kind == RowKind::kAction) {
            const bool typed_row = line->act == Act::kName || line->act == Act::kHostPort ||
                                   line->act == Act::kRelay || line->act == Act::kRoom ||
                                   line->act == Act::kJoinIp || line->act == Act::kJoinPort ||
                                   line->act == Act::kJoinPassword || line->act == Act::kNewPassword;
            const bool report_row = line->act == Act::kReportSend || line->act == Act::kReportCancel;
            v.confirm = report_row                                     ? "Choose"
                        : line->act == Act::kReportText                ? "Type"
                        : line->row.value.empty() || line->row.right ? "Open"
                        : typed_row                                    ? "Type"
                                                                       : "Choose";
        } else {
            v.change = "Change";
        }
    }
    v.back = page_ == Page::kMain ? "Close" : "Back";
    // The prompt strip's words in the player's language, translated here: Hookshot
    // draws the strip with its own table (its "Choose", "Back" are the graphics
    // page's words), and a word the tab wants said its own way -- "执行" on a row
    // that acts, beside the "选择" its arrows carry -- would be overwritten there.
    v.confirm = v.confirm.empty() ? std::string() : CoopI18n::Tr(v.confirm);
    v.change = v.change.empty() ? std::string() : CoopI18n::Tr(v.change);
    v.back = CoopI18n::Tr(v.back);
    return v;
}

void Menu::SetLook(const CoopLook::Look& look) {
    look_ = look;
}

void Menu::SetFound(std::vector<Found> games, std::string state) {
    if (games == found_ && state == found_state_) return;
    // (the cursor stays on its game, not on its row's number: another game sliding under it would be the one A joins)
    const auto game = GameChosen();
    const auto lines = Lines();
    // (the title's rows under the games, Search and Enter a code: they come and go above them. The first games heard keep
    // the row's number: the page opened on such a row only because there was no game yet)
    const Act chosen = page_ == Page::kFind && title_ && !found_.empty() && selected_ < lines.size() ? lines[selected_].act
                                                                                                   : Act::kNone;
    found_ = std::move(games);
    found_state_ = std::move(state);
    if (page_ != Page::kFind || typing_) return;
    if (chosen == Act::kFindSearch || chosen == Act::kOpenJoin) {
        const auto after = Lines();
        const auto same = std::find_if(after.begin(), after.end(), [chosen](const Line& l) { return l.act == chosen; });
        if (same != after.end()) selected_ = static_cast<std::size_t>(same - after.begin());
    }
    Clamp();
    KeepGame(game);
}

std::optional<Menu::Found> Menu::GameChosen() const {
    if (page_ != Page::kFind) return std::nullopt;
    const auto lines = Lines();
    if (selected_ >= lines.size() || lines[selected_].act != Act::kFindGame) return std::nullopt;
    // (the game rows before the chosen one, in the order Lines put them, after the pages before this one)
    std::size_t k = 0;
    for (std::size_t i = 0; i < selected_; ++i) k += lines[i].act == Act::kFindGame ? 1 : 0;
    const std::vector<Found> games = title_ ? TitleFound() : FoundShown();
    if (!title_) k += static_cast<std::size_t>(FindPage(games.size()) * FindPerPage());
    if (k >= games.size()) return std::nullopt;
    return games[k];
}

void Menu::KeepGame(const std::optional<Found>& game) {
    if (!game || page_ != Page::kFind || typing_) return;
    const std::vector<Found> games = title_ ? TitleFound() : FoundShown();
    // (what the join uses, never the name or the count shown: they change while it is the same game)
    auto at = std::find_if(games.begin(), games.end(), [&](const Found& g) {
        return g.join == game->join && g.port == game->port && g.steam == game->steam && g.online == game->online;
    });
    if (at == games.end()) {   // (the title's All: a public room now listed as the Steam friend's who hosts it, or back)
        const auto room = [](const Found& g) { return g.steam ? g.steam_room : g.online ? g.join : std::string(); };
        const std::string was = room(*game);
        if (!was.empty()) {
            at = std::find_if(games.begin(), games.end(), [&](const Found& g) { return SameModel(room(g), was); });
        }
    }
    if (at == games.end()) return;
    std::size_t k = static_cast<std::size_t>(at - games.begin());
    if (!title_) {
        const std::size_t per = static_cast<std::size_t>(FindPerPage());
        find_page_ = static_cast<int>(k / per);
        k %= per;
    }
    const auto lines = Lines();
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].act == Act::kFindGame && k-- == 0) {
            selected_ = i;
            return;
        }
    }
}

int Menu::FindPage(std::size_t games) const {
    return std::clamp(find_page_, 0, CoopListPages::Pages(static_cast<int>(games), FindPerPage()) - 1);
}

std::vector<Menu::Found> Menu::TitleFound() const {
    // (the pause Join's search, CoopBrowse::Order, all games; kept in the order handed. While Search is typed, the
    // search as it was: the rows above the field stay put under the cursor; the title shows the typing keys then)
    const std::string& search = typing_ && typing_act_ == Act::kFindSearch ? search_before_ : find_search_;
    std::vector<CoopBrowse::Entry> entries;
    for (const Found& g : found_) entries.push_back({g.name, g.host, g.count, g.max, g.same_version});
    std::vector<int> kept = CoopBrowse::Order(entries, search, CoopBrowse::kAll, 0);
    std::sort(kept.begin(), kept.end());
    std::vector<Found> games;
    for (const int i : kept) games.push_back(found_[static_cast<std::size_t>(i)]);
    return games;
}

std::vector<Menu::Found> Menu::FoundShown() const {
    std::vector<CoopBrowse::Entry> entries;
    for (const Found& g : found_) entries.push_back({g.name, g.host, g.count, g.max, g.same_version});
    std::vector<Found> kept;
    for (const int i : CoopBrowse::Order(entries, find_search_, find_filter_, find_sort_)) {
        kept.push_back(found_[static_cast<std::size_t>(i)]);
    }
    return kept;
}

void Menu::SetSaveSet(bool multiplayer) {
    mp_saves_ = multiplayer;
}

void Menu::SetDifficulty(const DifficultyState& state, int players) {
    // (the host's change stays shown until the server says it, or the session is no longer the host's)
    if (difficulty_wish_) {
        const CoopDifficulty::Choice& w = *difficulty_wish_;
        const bool said = state.choice.auto_scale == w.auto_scale && state.choice.preset == w.preset &&
                          (w.preset != CoopDifficulty::Preset::custom ||
                           state.choice.custom == coop::protocol::clamp_difficulty(w.custom));
        // (not in a session: the next lobby's, kept by the module at once; a host's wish is kept the same way, so
        // one that the session's end overtook is said there too)
        const bool lobby_said = !state.connected && state.next == w;
        if ((state.connected && (said || !state.can_edit)) || lobby_said) {
            difficulty_wish_.reset();
        }
    }
    difficulty_ = state;
    difficulty_players_ = players;
}

CoopDifficulty::Choice Menu::DifficultyShown() const {
    return difficulty_wish_ ? *difficulty_wish_ : difficulty_.connected ? difficulty_.choice : difficulty_.next;
}

CoopDifficulty::Values Menu::DifficultyValuesShown() const {
    if (difficulty_.connected && !difficulty_wish_) return difficulty_.values;
    return coop::protocol::difficulty_in_force(DifficultyShown(),
                                               static_cast<std::size_t>(std::max(difficulty_players_, 1)));
}

bool Menu::DifficultyEditable() const {
    return difficulty_.connected ? difficulty_.can_edit : !InSession();
}

// The Difficulty rows: the host's choice with its arrows (and Custom's own page), or the guest's, read only.
void Menu::DifficultyLines(std::vector<Line>& out) const {
    static const char* const kNames[kDifficultyRows] = {"Easy", "Normal", "Hard", "Custom"};
    if (!difficulty_.connected && InSession()) {   // (joining, or a server that says none: the game as it is)
        Row r = Choice("Level", "Normal");
        r.left = r.right = false;
        r.fixed = true;
        out.push_back({r, Act::kDifficulty, "This game's server does not say a difficulty: enemies as in the game."});
        return;
    }
    const CoopDifficulty::Choice shown = DifficultyShown();
    const CoopDifficulty::Values values = DifficultyValuesShown();
    // (the values in force, then the row's own words: each a line of the table, put together here, as Voice mode's)
    const std::string now =
        "Difficulty: " +
        CoopDifficulty::Describe(shown, values, static_cast<std::size_t>(std::max(difficulty_players_, 1)));
    const auto help = [&now](const char* rest) {
        const std::string first = CoopI18n::Tr(now);
        return first + (first == now ? ". " : "。") + CoopI18n::Tr(rest);
    };
    Row r = Choice("Level", kNames[DifficultyIndex(shown)]);
    Row scale = Choice("Scale with players", shown.auto_scale ? "On" : "Off");
    scale.on = shown.auto_scale;
    const char* scale_help =
        "On: the level grows as more players join. Off: the level's own values, whoever joins or leaves.";
    const bool guest = difficulty_.connected && !difficulty_.can_edit;
    if (!difficulty_.connected) {   // (no session: the lobby this player makes next starts with it)
        out.push_back({r, Act::kDifficulty,
                       help("For the game you host: everyone plays with it from the start, and the game lists show "
                            "it. Easy, Normal, Hard or Custom (your own values). Playing alone, enemies are as in "
                            "the game.")});
    } else if (guest) {
        r.left = r.right = false;
        r.fixed = true;
        scale.left = scale.right = false;
        scale.fixed = true;
        // (design-official-game-host-rows-0145: a server with no hosting game sets it itself)
        const char* const why = session_.no_host ? "The server sets this." : "Only the host can change it.";
        scale_help = why;
        out.push_back({r, Act::kDifficulty, help(why)});
    } else {
        out.push_back({r, Act::kDifficulty,
                       help("For everyone in your game: enemies' life, the damage they deal and how many there are. "
                            "Easy, Normal, Hard or Custom (your own values). Also /difficulty in the chat.")});
    }
    out.push_back({scale, Act::kDifficultyScale, scale_help});
    const auto pair = [](std::uint16_t life, std::uint16_t damage) {
        return std::to_string(life) + "% / " + std::to_string(damage) + "%";
    };
    if (difficulty_.connected) {   // (read only: what the game plays with now)
        out.push_back({Action("In force: enemies", pair(values.hp_pct, values.damage_pct), true), Act::kDifficultyNow,
                       help("Enemy life / damage now.")});
        out.push_back({Action("In force: bosses", pair(values.boss_hp_pct, values.boss_damage_pct), true),
                       Act::kDifficultyNow,
                       "Boss life / damage now. A boss fight keeps the values it had at the boss's first hit."});
    }
    if (shown.preset == CoopDifficulty::Preset::custom && !guest) {
        out.push_back({PageRow("Custom values", ""), Act::kOpenCustomDifficulty,
                       "Your own values: enemy life, damage and number, and boss life and damage."});
    }
}

// The Custom values page: the level's own values (before the scaling).
void Menu::CustomDifficultyLines(std::vector<Line>& out) const {
    const CoopDifficulty::Values level = coop::protocol::level_difficulty(DifficultyShown());
    const auto row = [this, &out](const char* name, std::uint16_t v, Act act, const char* help) {
        Row r = Choice(name, std::to_string(v) + "%");
        if (!DifficultyEditable()) {
            r.left = r.right = false;
            r.fixed = true;
        }
        out.push_back({r, act, help});
    };
    row("Enemy life", level.hp_pct, Act::kDifficultyLife,
        "How much life enemies have: 25% to 500% of the game's, in steps of 25.");
    row("Enemy damage", level.damage_pct, Act::kDifficultyDamage,
        "How much damage enemies deal to players: 25% to 400% of the game's, in steps of 25.");
    row("Enemies", level.count_pct, Act::kDifficultyCount,
        "How many enemies: 100% is the game's, 200% one more beside each, up to 300%, in steps of 25.");
    row("Boss life", level.boss_hp_pct, Act::kDifficultyBossLife,
        "How much life bosses have: 25% to 500%. It follows Enemy life while the two are the same.");
    row("Boss damage", level.boss_damage_pct, Act::kDifficultyBossDamage,
        "How much damage bosses deal: 25% to 400%. It follows Enemy damage while the two are the same.");
}

void Menu::SetCharacterAges(bool shown, bool on, int child, int adult,
                            std::vector<std::pair<int, std::string>> characters) {
    char_ages_.shown = shown;
    char_ages_.on = on;
    char_ages_.child = child;
    char_ages_.adult = adult;
    char_ages_.characters = std::move(characters);
}

void Menu::SetNgPlus(int level, int unlocked, int hearts) {
    ngplus_level_ = level;
    ngplus_unlocked_ = unlocked;
    ngplus_hearts_ = hearts;
}

std::vector<CoopLookMenu::Shape> Menu::Picture() const {
    return page_ == Page::kCustomize ? customize_.view().picture : std::vector<CoopLookMenu::Shape>{};
}

void Menu::SetModels(std::vector<std::string> ids, std::string worn) {
    std::string known;   // (the pack's own spelling of it; a model no longer in the pack: worn as Link)
    for (const auto& id : ids) {
        if (known.empty() && SameModel(id, worn)) known = id;
    }
    models_ = std::move(ids);
    model_worn_ = known;
    model_ = model_worn_;
    model_restart_armed_ = false;
}

void Menu::TakeCustomize() {
    if (auto look = customize_.TakeChange()) {
        look_ = *look;
        options_.colour = CoopLook::ColourText(look_[CoopLook::Part::tunic]);   // the Settings page's row agrees
        request_ = Request{Request::Kind::kLookParts, {}};
    }
}

// ---------------------------------------------------------------------------
// design-menu-ux 3.1: the pages of the tree.

void Menu::FoundLines(std::vector<Line>& out) const {
        const std::vector<Found> games = FoundShown();
        const int pages = CoopListPages::Pages(static_cast<int>(games.size()), FindPerPage());
        const int page = FindPage(games.size());
        if (pages > 1) {   // (row 264: the page, with its own row to turn it)
            out.push_back({Choice("Page", std::to_string(page + 1) + "/" + std::to_string(pages)), Act::kFindPage,
                           "Left and Right (or A) turn the page of games."});
        }
        const std::size_t per = static_cast<std::size_t>(FindPerPage()), first = static_cast<std::size_t>(page) * per;
        for (std::size_t i = first; i < games.size() && i < first + per; ++i) {
            const Found& g = games[i];
            // (the press joins at once, as kFindGame's Decide does: a public game of the relay's list or a Steam friend's)
            const bool at_once = g.is_public && (g.steam ? CoopTitleMenu::RoomNameOk(g.steam_room) : section_ == Section::kPublic);
            out.push_back({Action(g.name, g.players, !g.joinable), Act::kFindGame,
                           g.joinable && at_once && session_.save_first ? kJoinSavesHelp
                           : g.joinable ? "Fills in the Join page with this game: then Join (with its password, if "
                                        "it asks one)."
                                      : g.why.empty() ? "This game is full, or runs another version of co-op." : g.why});
        }
        if (games.empty()) {
            const std::string none = !found_.empty() ? std::string("None match the search or Show")
                                     : !found_state_.empty()                   ? found_state_
                                     : section_ == Section::kFriends           ? std::string("Asking Steam...")
                                     : section_ == Section::kPublic            ? std::string("Asking the relay...")
                                                                               : std::string("Looking for games...");
            for (Row& r : NoteRows(none, title_)) out.push_back({std::move(r), Act::kNone, {}});
        }
}

// Join a game > Type an address (P2): a room name or an address, its port, the host's join password, then Join (Port,
// Password and Join once a room or address is in). `off`: shown, not usable (hosting).
void Menu::JoinFormLines(std::vector<Line>& out, bool off) const {
        const bool typing_ip = typing_ && typing_act_ == Act::kJoinIp;
        const bool typing_port = typing_ && typing_act_ == Act::kJoinPort;
        const bool typing_password = typing_ && typing_act_ == Act::kJoinPassword;
        // (a room name or an address, its port, the host's join password, then Join: the friend's code rows are
        // gone, a tester asked; a code pasted with Ctrl+V still fills the address and password)
        // (an invite code pasted on the page: shown here, as the code's row did)
        const bool code_in = join_ip_.empty() && !Trim(join_).empty();
        out.push_back({Action("Type a room or address",
                              typing_ip   ? join_ip_ + "_"
                              : code_in   ? ShownCode(std::string(Trim(join_)))
                              : join_ip_.empty() ? Ph("Type")
                                                 : join_ip_,
                              off),
                       Act::kJoinIp,
                       "The host's room name (found through your relay, Settings > Hosting > Relay) or their IP address or "
                       "PC name. A name without a dot is tried as a PC on your network first, then as a room. "
                       "Copied an invite code or address? Press this: it is pasted."});
        if (!Trim(join_).empty() || typing_port || typing_password) {
            out.push_back({Action("Port",
                              typing_port ? port_text_ + "_"
                                          : join_port_.empty() ? std::to_string(CoopTitleMenu::kDefaultPort)
                                                               : join_port_,
                              off),
                       Act::kJoinPort,
                       "The host's UDP port (default 27510). Type a number from 1 to 65535."});
        out.push_back({Action("Password",
                              typing_password ? Masked(join_password_) + "_"
                                              : join_password_.empty() ? Ph("Type") : Masked(join_password_),
                              off),
                       Act::kJoinPassword,
                       "The host's join password: they see it on their Your game page (Who can join)."});
        out.push_back({Action("Join", "Join", off || Trim(join_).empty()), Act::kJoinNow,
                       Trim(join_).empty() ? "Type the room name or address first."
                       : session_.save_first ? kJoinSavesHelp
                                             : "Joins your friend's game."});
        }   // (Port, Password and Join: once a room or address is in)
}

// design-menu-ux 3.1 (DESIGN QUESTION 12-07): Your game > Who can join (hosting): Who can join, Approve joins, the
// join password (A shows or hides it) and Change join password.
void Menu::WhoCanJoinLines(std::vector<Line>& out) const {
        const GameKind kind = NextKind();
        out.push_back({Choice("Who can join", kind == kKindSteam    ? "Steam friends only"
                                              : kind == kKindPublic ? "Anyone (public list)"
                                                                    : "Friends with the code"),
                       Act::kGameKind,
                       kind == HostedKind() ? std::string(KindHelp(kind)) : std::string(kNextHostNote)});
    std::vector<Line> rules;
    HostRuleLines(rules, false);
    for (const Line& l : rules) {
        if (l.act == Act::kApproveJoins || l.act == Act::kAskNewPlayers) out.push_back(l);
    }
        if (!session_.public_game && session_.state == State::kHosting && !session_.password.empty()) {
            const bool typing_password = typing_ && typing_act_ == Act::kNewPassword;
            if (!show_password_ && !typing_password) {
                out.push_back({Action("Join password", Ph("Hidden")), Act::kShowPassword, kJoinPasswordHelp});
            } else {
                const std::vector<std::string> shown = PasswordLines(session_.password);
                out.push_back({Action("Join password", shown.front()), Act::kShowPassword, kJoinPasswordHelp});
                for (std::size_t i = 1; i < shown.size(); ++i) {   // (the rest of it, a row each: all of it readable)
                    out.push_back({Action("", shown[i]), Act::kShowPassword, kJoinPasswordHelp});
                }
                out.push_back({Action("Change join password", typing_password ? Masked(new_password_) + "_" : Ph("Type")),
                               Act::kNewPassword,
                               typing_password && new_password_.empty()
                                   ? "Type a new join password (at least 6 characters), or leave it empty and press Enter: your game makes a new random one."
                                   : "A new join password; Enter gives it to your game. Players who "
                                     "join from now on need it; players already in stay. 6 to 128 characters, no spaces."});
            }
        }
}

// design-rehost-newer-save-0153: left and right choose, A answers; the row goes with the answer.
void Menu::NewerSaveLine(std::vector<Line>& out) const {
    if (session_.newer_save.empty()) return;
    Row row = Choice("Newer save on this PC", newer_keep_ ? "Keep" : "Take");
    if (!session_.newer_save_from.empty()) {
        row.name = CoopI18n::TrAround("Newer save: ", session_.newer_save_from, "");   // (30 characters at most)
        row.own_name = true;   // (it holds a player's name: never looked up)
    }
    out.push_back({std::move(row), Act::kNewerSave, session_.newer_save_help});
}

void Menu::YourGameLines(std::vector<Line>& out, bool host) const {
    // design-unstuck-row-0143: the Unstuck row, only while the session is live (a guest joined, an own host hosting, a
    // migrated host) and not on the title (no Link there)
    const auto unstuck = [&] {
        out.push_back({Action("Unstuck", "Go", !session_.unstuck_held.empty()), Act::kUnstuck,
                           session_.unstuck_held.empty() ? std::string(kUnstuckHelp) : session_.unstuck_held});
    };
    if (host) {
            // (fix-host-migration-page-0141: a migrated host's server is not its own: no code, password, port, player cap
            // or Stop hosting, which would not end the game; the rows the server's hosts_rules gives it stay)
            const bool own = RoleOf(session_) != Role::kHostNow;
            if ((!own || session_.state == State::kHosting) && !session_.asking.empty()) {
                // design-menu-ux 3.1 (DESIGN QUESTION 12-07): one row, first, to the Lobby's Let in page
                const std::size_t n = session_.asking.size();
                out.push_back({n == 1 ? NamedAction("", session_.asking.front(), " asks to join", "Let in")
                                      : Action(std::to_string(n) + " ask to join", "Let in"),
                               Act::kOpenLetIn, "Let them in or refuse them: the Lobby's Let in page.", true});
            }
        if (!own) out.push_back({Note("You host now; the server runs elsewhere."), Act::kNone, {}});
        if (own && session_.state != State::kHosting) out.push_back({Note("Starting..."), Act::kNone, {}});
        // (owner8: no invite code in a session that makes none, local co-op's: no row that only says "Starting...")
        // (design-unstuck-row-0143: while the ask row shows, Copy invite code yields its place (7 rows); its other home,
        // the first page's Invite a friend, is always there for a host)
        // (the newer save's row takes that place too, and waits while someone asks to join)
        const bool asked = (!own || session_.state == State::kHosting) && !session_.asking.empty();
        if (!asked) NewerSaveLine(out);
        const bool ask_row = asked || !session_.newer_save.empty();
        if (own && (session_.public_game || session_.friends_only || !session_.no_code) && !(ask_row && !title_)) {
            SteamCodeLine(out);
            if (!session_.friends_only) {   // (Steam friends only: the Steam code is the one way in)
                out.push_back({Action("Copy invite code", session_.public_game ? options_.relay_room : CodeValue(),
                                      !session_.public_game && session_.code.empty()),
                               Act::kCopyInvite,
                               session_.public_game ? "Your public game's room name: friends find it in Join a game."
                                                    : "Puts the invite code on the clipboard. Send it in DMs only (it holds your internet address)."});
            }
        }
        const std::string players = std::to_string(session_.players > 0 ? session_.players : 1);
        out.push_back({PageRow("Players", own ? players + " of " + std::to_string(options_.max_players) : players),
                       Act::kOpenLobby, "Who is in your game: the Lobby tab."});
        if (own) {
            out.push_back({PageRow("Who can join", NextKind() == kKindSteam    ? "Steam friends"
                                                   : NextKind() == kKindPublic ? "Anyone"
                                                                               : "Friends"),
                           Act::kOpenWhoCanJoin,
                           "Who can join, approving joins, and the join password."});
        }
        out.push_back({PageRow("Game rules", ""), Act::kOpenRules, "The rules of this game, yours to change."});
        if (!title_ && (!own || session_.state == State::kHosting)) unstuck();
        if (own) {
            out.push_back({PageRow("Connection", ""), Act::kOpenConnection,
                           "Port, addresses for your network or a VPN, an answer code, the relay."});
            out.push_back({PageRow("Stop hosting", ""), Act::kLeave, "Ends your game for everyone in it (asks first)."});
            return;
        }
        out.push_back({Toggle("Auto-rejoin", options_.auto_rejoin), Act::kAutoRejoin,
                       "On: when the connection drops, this game joins the same game again by itself."});
        out.push_back({PageRow("Leave the game", ""), Act::kLeave,
                       "Leaves the game; the player in it longest hosts it then (asks first)."});
        return;
    }
    if (session_.state == State::kWaitHost) {
        out.push_back({Note("Waiting for the host to let you in"), Act::kNone, {}});
        out.push_back({Action("Copy your answer code", "Copy", session_.code.empty()), Act::kCopyAnswer,
                       "Your friend's router blocks the way in: send them this answer code (it is copied "
                       "already); they paste it on their Your game page (Connection)."});
    } else if (session_.state != State::kJoined) {
        out.push_back({Note("Connecting..."), Act::kNone, {}});
    } else {
        if (session_.no_host) {   // (design-official-game-host-rows-0145: the official game: nobody hosts it)
            out.push_back({Note("This public game has no host."), Act::kNone, {}});
        } else if (rejoin_host_.empty()) {
            out.push_back({Note("In your friend's game"), Act::kNone, {}});
        } else {
            out.push_back({NamedNote("Host  ", rejoin_host_, ""), Act::kNone, {}});
        }
        // (row 620: held off, the game's own dim row, with the line the press would say, when the save cannot ask)
        out.push_back({Action("Resync from host", "Resync", !session_.resync_held.empty()), Act::kResync,
                       session_.resync_held.empty()
                           ? std::string("Asks the host's game for its state again, when yours looks out of step.")
                           : session_.resync_held});
        if (!title_) unstuck();
        out.push_back({Toggle("Auto-rejoin", options_.auto_rejoin), Act::kAutoRejoin,
                       "On: when the connection drops, this game joins the same game again by itself."});
        // (the host's rules to read: Difficulty with its In force rows, PvP, Down but not out; the Rules page shows a
        // guest the host's values, read only. Without this row a guest had no way to them, kit2 lanes 2026-12-11)
        out.push_back({PageRow("Game rules", ""), Act::kOpenRules,
                       session_.no_host ? "This game's rules, set by its server." : "The host's rules for this game, to read."});
    }
    out.push_back({PageRow("Leave the game", ""), Act::kLeave,
                   session_.leave_to_title ? kLeaveToTitleHelp : "Leaves your friend's game (asks first)."});
}

const char* Menu::QuestionTitle() const {
    if (question_act_ == Act::kLocalStart) return "Start the games?";
    if (question_act_ == Act::kSteam) return "Use Steam?";
    if (question_act_ == Act::kJoinUnsaved) return "Join without saving?";
    return session_.hosting ? "Stop hosting?" : "Leave the game?";
}

bool Menu::LocalAsks() const {
    return (local_.restart && local_.asked == 0 && !LocalAllRun()) || local_reshape_;
}

void Menu::LocalStartNow() {
    local_placing_ = LocalAllRun();   // (the row's words while it works: what this press does)
    request_ = Request{Request::Kind::kLocalStart,
                       std::to_string(local_count_) + (std::exchange(local_reshape_, false) ? " " + Commas(local_.confirm)
                                                                                                : std::string())};
}

bool Menu::AskSteam(std::string code) {
    if (!session_.steam_here) return false;
    steam_to_ = page_;
    steam_select_ = selected_ < Lines().size() ? Lines()[selected_].act : Act::kNone;
    Ask(Act::kSteam);
    steam_join_ = std::move(code);
    return true;
}

void Menu::AskUnsaved(std::string why, std::string last_save) {
    unsaved_why_ = std::move(why);
    unsaved_last_ = std::move(last_save);
    Ask(Act::kJoinUnsaved);
}

void Menu::SteamAnswer(bool yes) {
    options_.steam = yes ? 1 : 2;
    std::string text = yes ? "on" : "off";
    const std::string join = std::exchange(steam_join_, {});
    if (yes && !join.empty()) text += "\n" + join;
    request_ = Request{Request::Kind::kSteam, text};
    Go(steam_to_, steam_select_);
}

void Menu::Ask(Act act) {
    question_act_ = act;
    question_from_ = page_;
    Go(Page::kQuestion, Act::kNo);   // (No, stay under the cursor)
}

Page Menu::SettingsGroup(Act act) {
    switch (act) {
    case Act::kName: case Act::kLook: case Act::kCharAges: case Act::kCharChild: case Act::kCharAdult: case Act::kChatKey:
        return Page::kSetYou;
    case Act::kController: case Act::kKeyboard: case Act::kOpenCommands:
    case Act::kAimStick: case Act::kAimStick2: case Act::kAimStick3: case Act::kAimStick4:
        return Page::kSetControls;
    case Act::kMapPlayers: case Act::kMapNames: case Act::kNameTags: case Act::kPartyHealth:
    case Act::kEnemyHearts:
        return Page::kSetMap;
    case Act::kOthersModels:
        return Page::kSetYou;
    case Act::kPlayers: case Act::kRoom: case Act::kListRoom: case Act::kSameNetwork: case Act::kHostPort: case Act::kRelay:
    case Act::kAskNewPlayers:
        return Page::kSetHosting;
    case Act::kSaveSet: case Act::kNgPlus: case Act::kOriginal: case Act::kAutoRejoin: case Act::kMatchMods:
    case Act::kComeBack:
    case Act::kDamageTaken:
        return Page::kSetGame;
    default:   // (Proximity voice chat, Microphone, Voice mode and the voice note)
        return Page::kSetVoice;
    }
}

std::optional<Page> Menu::Opens(Act act) {
    switch (act) {
    case Act::kOpenHost: return Page::kHost;
    case Act::kOpenJoin: return Page::kJoin;
    case Act::kOpenLocal: return Page::kLocal;
    case Act::kOpenSettings: return Page::kSettings;
    case Act::kOpenCommands: return Page::kCommands;
    case Act::kOpenCustomize: return Page::kCustomize;
    case Act::kOpenFind: return Page::kFind;
    case Act::kOpenNear: case Act::kOpenPublic: case Act::kOpenSteam: return Page::kFind;
    case Act::kOpenAddress: return Page::kAddress;
    case Act::kOpenFindOptions: return Page::kFindOptions;
    case Act::kOpenTrial: return Page::kTrial;
    case Act::kOpenTrialFeats: return Page::kTrialFeats;
    case Act::kOpenReport: return Page::kReport;
    case Act::kOpenYourGame: return Page::kYourGame;
    case Act::kOpenInvite: return Page::kInvite;
    case Act::kOpenConnection: return Page::kConnection;
    case Act::kOpenRules: return Page::kRules;
    case Act::kOpenSetYou: return Page::kSetYou;
    case Act::kOpenSetVoice: return Page::kSetVoice;
    case Act::kOpenSetControls: return Page::kSetControls;
    case Act::kOpenSetMap: return Page::kSetMap;
    case Act::kOpenSetHosting: return Page::kSetHosting;
    case Act::kOpenSetGame: return Page::kSetGame;
    case Act::kOpenWhoCanJoin: return Page::kWhoCanJoin;
    case Act::kOpenDownButNotOut: return Page::kDownButNotOut;
    case Act::kOpenSharedItems: return Page::kSharedItems;
    case Act::kOpenDifficulty: return Page::kDifficulty;
    case Act::kOpenGameModes: return Page::kGameModes;
    case Act::kOpenHvSetup: return Page::kHvSetup;
    case Act::kOpenHvRules: return Page::kHvRules;
    case Act::kOpenCustomDifficulty: return Page::kCustomDifficulty;
    default: return std::nullopt;
    }
}

View Menu::Child(std::size_t row) const {
    const auto lines = Lines();
    if (row >= lines.size()) return {};
    const std::optional<Page> page = Opens(lines[row].act);
    if (!page) return {};
    Menu child = *this;   // (read only: a copy goes there; nothing is asked of the module)
    if (*page == Page::kRules) child.rules_from_ = page_;
    if (lines[row].act == Act::kOpenNear || lines[row].act == Act::kOpenPublic || lines[row].act == Act::kOpenSteam) {
        child.Decide(lines[row].act);   // (its list: section_ as the row sets it)
    } else {
        child.Go(*page);
    }
    child.request_.reset();
    return child.view();
}

bool Menu::Paste(std::string_view text) {
    const bool join_after = std::exchange(paste_join_, false);
    const bool used = PasteText(text);
    if (join_after && page_ == JoinForm() && !typing_ && note_.empty()) {   // (Paste code and join: one press)
        const auto lines = Lines();
        if (selected_ < lines.size() && lines[selected_].act == Act::kJoinNow && !lines[selected_].row.fixed) {
            Decide(Act::kJoinNow);
        }
    }
    return used;
}

}  // namespace CoopPauseMenu
