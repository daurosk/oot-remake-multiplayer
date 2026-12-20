// SPDX-License-Identifier: GPL-3.0-or-later
// The Lobby tab of Hookshot's menu (docs/hookshot.md "The Lobby tab",
// docs/play-online.md "Lobby"), right after Multiplayer (design-menu-ux 3.1-3.3): its top page's buttons Players (n),
// Chat and, for the host while somebody asks, Let in (n). Players: who is in the game (name in their colour, "(you)",
// "(host)", where); on a player, every player's own mutes and Teleport to them, and the host's Mute for all, Kick and
// Ban (each asks first). Chat: the session's chat as a chat reads, Say something and a Quick message. Let in: the
// oldest asking let in or refused. This file is the tab's logic only
// (no game, no network, no files), so the tests drive it: the module
// (coop_lobby_tab_module.cpp) gives it the session each refresh and carries
// out its requests; the server checks every host action itself.
// Not thread-safe: the module guards it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <string>
#include <vector>

#include "coop/protocol/messages/session.hpp"
#include "coop_chat_history.h"
#include "coop_pause_menu.h"
#include "hos_coop_menu.h"

namespace CoopLobbyTab {

using Input = CoopPauseMenu::Input;
using View = CoopPauseMenu::View;

struct Player {
    std::uint8_t number = 0;
    std::string name;
    bool self = false;
    bool host = false;
    std::string colour;                 // in words ("blue")
    std::optional<std::uint32_t> ms;    // ours: the round trip; theirs: how late their samples are
    std::string place;                  // where they are ("" not known)
    enum class Life : std::uint8_t { up, downed, out, dead };
    Life life = Life::up;
    bool talking = false;               // their voice plays here now (ours: we talk), held (coop_talk_marks.h)
    std::string mark;                   // row 341: after the name, the game font's letters (" …", " ♪"); "" none
    std::uint8_t host_mutes = 0;        // proto::lobby_mute bits the host set
    std::uint8_t own_mutes = 0;         // ours of them
    bool operator==(const Player&) const = default;
};

struct Lobby {
    bool connected = false;             // the session took this game in (WELCOME came)
    // Not connected yet, but co-op was started (Host or Join on the Multiplayer tab): what it is doing, as that tab
    // says it ("" co-op is off).
    std::string waiting;
    // Row 208: the line under it ("" the usual one: the players show here once this game is in the session), and the
    // ANSWER CODE line when there is one.
    std::string waiting_next;
    bool hosting = false;               // we are the session's host
    // fix-public-automod-0144: a public game (CoopHook::InPublicGame): a player's page has "Vote to kick".
    bool public_game = false;
    int max_players = 0;                // 0: not known
    std::vector<Player> players;        // by number
    // Row 415: the session is in race mode (CoopRaceMode::InForce): each player plays their own world (a ghost mode).
    bool race = false;
    // design-menu-ux 3.1: who asks to join this host now, oldest first (CoopLobby::Asking; the host's Let in page).
    std::vector<std::string> asking;
    // design-menu-ux 3.3: the session's chat and notices, oldest first (ChatMsgs), and the seen mark now
    // (CoopChatHistory::SeenMs: the Chat button's "(2 new)"; the Chat page keeps the mark it opened with).
    std::vector<CoopChatHistory::Msg> chat;
    std::uint64_t chat_seen_ms = 0;
    // design-chat-global-private-0143 P3: who may get a private line (CoopHook::WhisperTargets: by number, our own
    // game's seats left out). The Chat page's "To" row shows while there is one.
    std::vector<std::uint8_t> whisper_targets;
    // design-perma-ban-0144 Phase 3: the Banned players page (CoopLobby::Bans, the server's LOBBY_BANS): names, days
    // and why, never an id. The server sends it only to the host's game on the hosting PC and, on the official game, to
    // an admin id's game: a guest never has the page.
    struct Bans {
        bool received = false;              // the server sent the list on this connection
        bool rules = false;                 // ... and it is ours to change
        bool admin = false;                 // ... by an admin id (the official game), not as the host
        int total = 0;                      // entries (bans and let-ins)
        int first = 0;                      // the first entry row's index
        std::vector<coop::protocol::LobbyBanRow> rows;   // entries from first, then today's turned-away players
        std::uint32_t serial = 0;           // a fresh answer
        bool operator==(const Bans&) const = default;
    };
    Bans bans;
};

struct Request {
    enum class Kind : std::uint8_t {
        kServer,      // `action` to the server (the host's)
        kOwnMute,     // our own mute of `player`: `what` (proto::lobby_mute bits) on or off
        kTeleport,    // /teleport to `name`
        kSay,         // `name` said in the chat (typed, or a quick message already in the player's language); `player`
                      // not 0: a private line to that player (the "To" row, P3)
        kAllow,       // the oldest asking (`name`) let in, as the chat's /allow
        kDeny,        // ... turned away, as /deny
        kSeen,        // the Chat page was left: its lines up to `ms` (steady clock) were seen (CoopChatHistory::Saw)
        kMultiplayer, // native-tabs P3 (L8): not in a game, "Host or join a game": the Multiplayer tab
        kBans,        // design-perma-ban-0144 Phase 3: `ban` to the server (a window of the list, Unban, Let in anyway)
    };
    Kind kind = Kind::kServer;
    coop::protocol::LobbyAction action{};
    coop::protocol::LobbyBanEdit ban{};
    std::uint8_t player = 0;
    std::uint8_t what = 0;
    bool on = false;
    std::string name;
    std::uint64_t ms = 0;
};

// design-menu-ux 3.1 / 3.3: the Lobby tab's pages. The top page's buttons (Players (n) / Chat / Let in (n), the host's,
// only while somebody asks), each opening its page; a player's page from Players; a question (Kick / Ban) from a
// player's page. B (kBack) is one step back from every depth; on the top page nothing takes it (the menu closes).
// design-perma-ban-0144 Phase 3: Banned players (the list, paged), one entry's page (Unban), Turned away (today's, Let in
// anyway) and their question (asks first).
enum class Page : std::uint8_t { kTop, kPlayers, kPlayer, kQuestion, kChat, kLetIn, kBans, kBan, kTurned, kBanQuestion };

class Tab {
public:
    // The tab came to show: the top page, cursor on its first button.
    void Show();
    void Hide();
    // The session now; a page whose subject went (a player left, nobody asks, out of the game) closes to its parent.
    void Set(Lobby lobby);

    // false when nothing took it (Back on the top page: the menu closes).
    bool Press(Input input);
    void Select(std::size_t row);
    void Click(std::size_t row, int side);
    // A typed character (Unicode) into Say something while it is typed into; false when it is not.
    bool Char(std::uint32_t cp);
    // Say something's text set whole (the Squadala window's text field); false when it is not typed into.
    bool SetTyped(const std::vector<std::uint32_t>& text);
    // ZL (-1) / ZR (+1): Players a page before / after; Chat a view older / newer (native, SetChatRows > 0).
    void Turn(int dir);
    // The native list's history rows (6, 5 on a 7-pane pack): the tab windows the chat itself (scroll owner, 3.3);
    // 0 (the default, the v4 window): every row, the window scrolls.
    void SetChatRows(int rows);
    std::optional<Request> TakeRequest();

    View view() const;
    // The page the top page's row `row` opens, as it would show (G3a's preview on cursor move); an empty View (no rows,
    // selected -1) for a row that opens none or another page than the top.
    View Child(std::size_t row) const;
    // design-menu-ux G3b: the top page as it is under whatever page is open (the - menu's Lobby buttons), with its row
    // `row` under the cursor (that row's help); and the page that top row opens, from any page (Child on the top).
    View Top(std::size_t row = 0) const;
    View Preview(std::size_t row) const;
    Page page() const { return page_; }
    bool typing() const { return typing_; }
    std::uint8_t to() const { return to_; }   // the Chat page's To row: 0 everyone, else that player (P3)
    std::uint8_t shown_player() const { return player_; }   // the player page's (or question's) player; 0 none
    bool BackTaken() const { return typing_ || page_ != Page::kTop; }   // Press(kBack) would be taken
    // native-tabs P3 (L1, L2): what Say something is typed with now: the pad (the - menu's letter rows: their help, the
    // last history lines above them) or a keyboard (no letter rows: the history keeps its rows, Say something under it
    // with the typed text, "Enter sends, Esc closes"). Set by the module per input; true until a keyboard is used.
    void SetPadTyping(bool pad) { pad_typing_ = pad; }
    bool pad_typing() const { return pad_typing_; }

private:
    enum class Act : std::uint8_t {
        kNone, kOpenPlayers, kOpenChat, kOpenLetIn, kPlayer, kPlayersPage, kTeleport, kOwnVoice, kOwnChat, kHostVoice,
        kHostChat, kKick, kBan, kNo, kYes, kSay, kQuick, kAllow, kDeny, kToMultiplayer, kTo, kVoteKick,
        kOpenBans, kOpenTurned, kBanRow, kBansPage, kTurnedRow, kUnban, kBanYes
    };
    struct Line;
    std::vector<Line> Lines() const;
    Tab OnTop(std::size_t row) const;
    void ChatLines(std::vector<Line>& out) const;
    const Player* Shown() const;
    void Move(int step);
    void Clamp();
    void Decide(const Line& line);
    void Change(const Line& line, int side);
    void Open(Page page, std::uint8_t player = 0);
    void Back();
    void LeaveChat();
    int PlayersPages() const;
    int PlayersPage() const;
    int ChatTotal() const;
    // The native list's history rows now: SetChatRows' count with the entry rows shown (Say something, Quick message;
    // + To while there is somebody to write to; keyboard typing: Say something only). 0: the window scrolls.
    int ChatView() const;
    // The "To" row a step on (dir +1 / -1): Everyone, then each of whisper_targets, round.
    void StepTo(int dir);
    int NewCount() const;
    // Phase 3: whether the top page has Banned players (ours, or the host's before the server said: it asks on open);
    // whether this game rules the room (the host, or an admin id: the player page's Kick and Ban); the list's pages; the
    // entry rows of the page shown (nullptr: not in the window the server sent yet); today's turned-away rows; the row
    // the entry page or the question is about (nullptr: gone); the ask for the page shown.
    bool ShowBans() const;
    bool Rules() const;
    int BansPages() const;
    int BansPage() const;
    std::vector<const coop::protocol::LobbyBanRow*> BanRows(bool& loaded) const;
    std::vector<const coop::protocol::LobbyBanRow*> TurnedRows() const;
    const coop::protocol::LobbyBanRow* BanShown() const;
    void AskBansPage();

    Lobby lobby_;
    Page page_ = Page::kTop;
    std::uint8_t player_ = 0;       // the player page's or the question's player
    Act asked_ = Act::kNone;        // the question's: kKick or kBan
    std::size_t selected_ = 0;
    int players_page_ = 0;          // Players: the page shown (kPlayersPerPage a page)
    int bans_page_ = 0;             // Banned players: the page shown (kBansPerPage a page)
    // The entry page's or the question's row: its kind (ban, let_in, turned_away), number and name (a list changed
    // meanwhile closes the page: never a stale number).
    coop::protocol::BanRowKind ban_kind_ = coop::protocol::BanRowKind::ban;
    std::uint16_t ban_number_ = 0;
    std::string ban_name_;
    int quick_ = 0;                 // Quick message: the one picked (kQuickMessages)
    std::uint8_t to_ = 0;           // To: 0 everyone, else the player a private line goes to (P3)
    bool typing_ = false;           // Say something is typed into
    bool pad_typing_ = true;        // SetPadTyping
    std::vector<std::uint32_t> typed_;
    int chat_rows_ = 0;             // SetChatRows
    CoopChatHistory::Place place_;  // the native chat's reading place
    std::uint64_t chat_mark_ms_ = 0;   // the seen mark the Chat page opened with (its New row stays while it is up)
    std::string note_;              // the answer to the last press, until the next one
    std::optional<Request> request_;
};

// Players a page (design-menu-ux 3.1: more than 7 the list pages, "< 1 of 2 >", as co-op's menu does).
inline constexpr int kPlayersPerPage = 7;
// Phase 3: Banned players a page (as Players), and the day a row shows ("2026-12-17"; "" not known).
inline constexpr int kBansPerPage = 7;
inline constexpr std::size_t kBanNameLetters = 20;   // a list row's name (a list's name holds up to 32: the page has it whole)
std::string DayText(std::int32_t day);
// A turned-away row's why, in words: "same PC as Max" ("same PC" without the name).
std::string WhyWords(const coop::protocol::LobbyBanRow& row);

// The chat's text rows: full width (design-menu-ux 3.3, CoopTextFit letters), as the native list's (kListLineChars).
inline constexpr std::size_t kChatChars = 46;
// A note or heading row of the tab: MenuLines (coop_pause_tab.cpp) cuts it with FitTo(kListLineChars) letters (width and
// bytes, CoopTextFit::Fit; "Nobody is banned. Ban a player from their p..." in 0.15.0's rc). A longer sentence is
// more note rows, each a whole part (lobby_tab_test checks every page's rows in every language against it).
inline constexpr std::size_t kNoteRowLetters = 46;
// The Quick message row's choices, in English (the request says them through the table).
inline constexpr int kQuickMessages = 4;
const char* QuickMessage(int i);

// native-tabs P3 (L2, design 4.2 B8): Say something typed with the pad: the history lines that stay above the letter
// rows. The frame has 6 slots above FOOT (CoopTabLayout::SlotRoom(false, true)), FOOT holds the typed text; the
// letters take `key_rows` slots, the history what is left (2 above 4 letter rows; the chat's 5 rows, digits and a space
// row: 1, the design's fallback). `page`: the Chat page while typing; its rows above the selected one (Say something)
// are the history, the newest last; returned the newest `HistoryAboveKeys` of them, oldest first.
inline constexpr int kSlotsAboveFoot = 6;
constexpr int HistoryAboveKeys(int key_rows) { return key_rows >= kSlotsAboveFoot ? 0 : kSlotsAboveFoot - key_rows; }
std::vector<CoopPauseMenu::Row> TypingHistory(const View& page, int rows);

// native-tabs P3 (L6): a "Players" / "asks to join" press from co-op's menu (the Squadala window, Your game's row) while
// the - menu's Multiplayer tab showed: kept until one of our - tabs shows (the Lobby tab then opens that page), not
// dropped when the menu closed in between or another of our tabs was up. Kept kWantMs; a newer press replaces it.
inline constexpr std::uint64_t kWantMs = 60000;
class Want {
public:
    void Put(int want, std::uint64_t now_ms) { want_ = want, at_ms_ = now_ms; }
    // `ours`: one of our - tabs shows now. The want (1 Players, 2 Let in) when it is due, else 0; an old one is gone.
    int Take(bool ours, std::uint64_t now_ms) {
        if (want_ != 0 && now_ms - at_ms_ > kWantMs) want_ = 0;
        if (!ours) return 0;
        return std::exchange(want_, 0);
    }
    int pending() const { return want_; }

private:
    int want_ = 0;
    std::uint64_t at_ms_ = 0;
};

// The value cell of a player's row on the list: "42 ms  Kokiri Forest  downed  talking  muted".
std::string Summary(const Player& p);

// The second line of the player's Discord status (Longshot patch 0026, host/discord_rpc.c, through the module's
// hos_coop_discord_state): "Co-op: 3 players" while this game is in a session, "Solo" otherwise (co-op idle,
// or still starting). No names: friends on Discord see only the count. English, as Discord shows it to others.
std::string DiscordState(bool connected, std::size_t players);

// Row 208 (a joiner stuck on "Co-op is starting..." while the friend had never hosted): what a game that started
// co-op but is not in the session yet says, from the Multiplayer tab's state (hos_coop_host.h HOS_COOP_*), its ANSWER
// CODE, whether the session holds our join for the host's answer (approve_joins), and how long co-op has been
// starting. `line` "" : co-op is off (idle or failed: that tab says why). English: the tab puts it through the table.
struct Waiting {
    std::string line, next;
    bool operator==(const Waiting&) const = default;
};
inline constexpr std::uint64_t kNoAnswerMs = 10000;   // joining this long with no session: the host has not answered
// fix-local-coop-join-wait-0144 (Wolf: local co-op's player 2 "just sits there on joining host's game"): this game's own
// part of the join. Seed gate (docs/seed-gate.md): HELLO names this game's randomizer seed, so the join is not sent
// until its mods are hashed (`hashing`: CoopModShare::HelloSeeds() still nullopt), and the randomizer may make a seed
// meanwhile (`making`: Rando::Status() while it Generating(), e.g. "seed X ... is made again ... (about a minute)").
// While `hashing`, the wait is ours, not the host's: the page says so with a clock (never "the host's game has not
// answered" after kNoAnswerMs), and names the seed being made.
struct SeedWork {
    bool hashing = false;
    std::string making;
};
// `held`: our join waits for the host's answer (approve_joins); `waited_ms` is then how long it has waited (the clock).
Waiting WaitingText(int state, const std::string& answer, bool held, std::uint64_t waited_ms, const SeedWork& seed = {});

// design-host-approval-unanswered P2: the host's held banner line while players ask to join (`asking` oldest first,
// CoopLobby::Asking): "NAME asks to join. Open the menu (-) to answer.", "NAME and 2 more ask to join. ..."; `short_form`
// leaves the hint out (a long name: the line must fit the banner). "" when nobody asks.
std::string KnockBanner(const std::vector<std::string>& asking, bool short_form = false);

// The module's part (coop_lobby_tab_module.cpp, only in hookshot_coop.dll): the one Tab, handed to Hookshot
// right after Multiplayer through coop_pause.cpp's exports (hos_coop_menu.h). Thread-safe, but MenuView and MenuInput
// take the network lock: the game's main thread only (coop_menu_handoff.h), never Hookshot's present thread.
const char* TabName();
bool MenuView(CoopPauseMenu::View* out, bool* back_taken);
bool MenuInput(int event, int arg, int arg2);
// Say something's typing (coop_pause.cpp's Char / SetText for this tab; false when it is not typed into).
bool MenuChar(std::uint32_t cp);
bool MenuSetTyped(const std::vector<std::uint32_t>& text);
// ZL / ZR on this tab's list (Tab::Turn).
void MenuTurn(int dir);
// The keyboard while Say something is typed into (as CoopModsTab::Key): Enter says it, Esc stops, Backspace erases;
// every other key is taken (its character comes as MenuChar). false when the tab is not typing (or F1 / Insert).
bool MenuKey(std::uint32_t vk);
// Say something is typed into: the game gets no keys (coop_pause.cpp KeysTaken).
bool KeysTaken();
// native-tabs P3 (L1, L2): Say something is typed into with the pad: the - menu draws its letter rows (with a keyboard
// it does not: the tab's own page, the typed text under the history).
bool PadKeysTaken();
// native-tabs P3 (L8): "Host or join a game" was pressed on the - menu's Lobby tab (the Multiplayer tab shows next).
// true once per press.
bool TakeToMultiplayer();

// design-menu-ux G3b: the - menu's Lobby tab (coop_pause_tab_module.cpp, on the game's pad and screen threads). Its
// presses are queued here and run by NativeTick (CoopPause::Tick, the game's main thread: MenuInput takes the network
// lock), which also takes the snapshot the tab draws. Hookshot's own Lobby tab (the handoff) is not touched.
struct Native {
    View top;                         // the top page (the buttons), as it is under whatever page is open
    std::vector<View> preview;        // per top row: the page it opens (Tab::Preview), empty for none
    std::vector<std::string> help;    // per top row: its help (in the player's language)
    View page;                        // the page open now (the list, while it has the pad)
    bool at_top = true;               // no page open: the buttons have the pad
    bool fresh = true;                // every press queued so far is in this snapshot
};
// HOS_COOP_MENU_*; SHOW's `arg`: the chat's history rows on the native list (Tab::SetChatRows; HIDE sets 0 back).
void NativeInput(int event, int arg = 0);
void NativeTurn(int dir);   // ZL / ZR on the list (Tab::Turn)
Native NativeNow();
void NativeTick();

}  // namespace CoopLobbyTab
