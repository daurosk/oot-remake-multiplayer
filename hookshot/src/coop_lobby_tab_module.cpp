// SPDX-License-Identifier: GPL-3.0-or-later
// coop_lobby_tab.h, the module's part: the one Tab, the session it shows
// (CoopLobby::Now, CoopHook::PlayerList, the voices, the hearts) and what its
// requests do. Only in hookshot_coop.dll (the tests drive Tab itself).
#include "coop_lobby_tab.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <utility>

#include "common/logging.h"
#include "coop_colors.h"
#include "coop_chat_history.h"
#include "coop_chat_log.h"
#include "coop_hook.h"
#include "coop_hookshot.h"
#include "coop_talk_marks.h"
#include "coop_hud.h"
#include "coop_i18n.h"
#include "coop_lobby_game.h"
#include "coop/protocol/messages/session.hpp"
#include "coop/protocol/messages/player.hpp"
#include "coop/protocol/messages/modes.hpp"
#include "coop_menu_tint.h"
#include "coop_mod_share.h"
#include "coop_mods_runtime.h"
#include "coop_native_ui.h"
#include "coop_pause_files.h"
#include "coop_race_mode.h"
#include "coop_title_menu.h"
#include "hos_coop_host.h"

namespace CoopLobbyTab {

namespace {

namespace proto = coop::protocol;

std::mutex g_mutex;   // everything below
Tab g_tab;
int g_max_players = 0;            // the host's coop-options.ini max_players, read when the tab shows
std::uint64_t g_refreshed_ms = 0;
// native-tabs P3: MenuInput called by NativeTick (the - menu's Lobby tab: the pad, the mouse) rather than Hookshot's
// window; the game's main thread only (both run there).
bool g_native_call = false;
std::atomic<bool> g_to_multiplayer{false};   // TakeToMultiplayer

std::uint64_t NowMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

std::string ColourWords(std::uint32_t rgb) {
    const std::string_view tunic = CoopColors::TunicOf(rgb);
    if (tunic.empty()) {
        return CoopI18n::Tr("green");
    }
    std::string s(tunic);
    for (char& ch : s) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    // The colour is a word of its own in the tab's sentences ("Player 2, red, the host"):
    // the table has it (coop_i18n.h), so the sentence around it can be the table's too.
    return CoopI18n::Tr(s);
}

// The session's chat and notices as the Chat page's messages (design-menu-ux 3.3, as the - menu's chat list reads
// them): "Saria: hi" split into the speaker (in their colour: their number) and the words, our own "you: hi" as "You",
// the time it came (chat-box-340's clock) and when (steady ms: the seen mark's clock, CoopChatHistory::Saw).
std::vector<CoopChatHistory::Msg> ChatMsgs(const CoopLobby::Seen& seen) {
    std::vector<CoopChatHistory::Msg> out;
    const std::uint64_t now = NowMs();
    const auto number_of = [&](std::string_view who) -> int {
        for (const CoopLobby::PlayerSeen& p : seen.players) {
            if (p.name == who || (who == "you" && p.self) || who == "P" + std::to_string(p.number)) return p.number;
        }
        return 0;
    };
    for (const CoopHook::ChatLine& l : CoopHook::ChatHistory()) {
        CoopChatHistory::Msg m;
        m.time = CoopChatHistory::Stamp(l.age_ms);
        m.came_ms = now >= l.age_ms ? now - l.age_ms : 0;
        m.notice = l.notice;
        if (l.notice) {
            m.text = CoopI18n::Tr(l.text);
        } else {
            const CoopNativeUi::Said said = CoopNativeUi::SplitSpeaker(l.text);
            // (P3: a private line keeps its mark on the name row: "Saria -> you", "You -> Saria")
            constexpr std::string_view kOwnWhisper = "you -> ";
            m.self = said.speaker == "you" || said.speaker.rfind(kOwnWhisper, 0) == 0;
            m.speaker = said.speaker == "you" ? CoopI18n::Tr("You")
                        : m.self             ? CoopI18n::Tr("You") + " -> " + said.speaker.substr(kOwnWhisper.size())
                                             : said.speaker;
            m.text = said.text;
            // (the speaker's colour by the line's sender number, review-design 9; else by the name)
            m.tint = CoopMenuTint::Player(l.sender != 0 ? l.sender : number_of(said.speaker));
        }
        out.push_back(std::move(m));
    }
    return out;
}

// The session as the tab shows it. Takes the network lock (PlayerList), so never under g_mutex.
Lobby Read(int max_players) {
    const CoopLobby::Seen seen = CoopLobby::Now();
    Lobby l;
    l.connected = seen.connected;
    if (!seen.connected) {
        // The Multiplayer tab's words for the same state (coop_pause.cpp, CoopTitleMenu::ShownState).
        HosCoopStatus st{};
        st.size = sizeof st;
        CoopHookshot::HostMenu().Status(&st);
        // Row 208: how long co-op has been starting (from the first look at a state other than idle or failed).
        static std::atomic<std::uint64_t> since_ms{0};
        const bool starting = st.state != HOS_COOP_IDLE && st.state != HOS_COOP_FAILED;
        const std::uint64_t now = NowMs();
        std::uint64_t since = since_ms.load();
        if (!starting) {
            since_ms.store(0);
        } else if (since == 0) {
            since_ms.store(since = now);
        }
        // (design-host-approval-unanswered P2: the held join's clock, from the first look at it held)
        static std::atomic<std::uint64_t> held_ms{0};
        std::uint64_t held_since = held_ms.load();
        if (!seen.held) {
            held_ms.store(0);
        } else if (held_since == 0) {
            held_ms.store(held_since = now);
        }
        if (!seen.refused.empty()) {
            l.waiting = CoopTitleMenu::RefusedLine(seen.refused);   // the full reason: the chat and the log
        } else if (starting) {
            st.answer[sizeof st.answer - 1] = '\0';
            // (fix-local-coop-join-wait-0144: this game's own seed work holds the join: HELLO waits for its hashes)
            SeedWork work;
            work.hashing = !CoopModShare::HelloSeeds().has_value();
            if (work.hashing) {
                if (const CoopRando::Rando* r = CoopModsRuntime::Rando(); r != nullptr && r->Generating()) work.making = r->Status();
            }
            const Waiting w =
                WaitingText(st.state, st.answer, seen.held, now - (seen.held ? held_since : since), work);
            l.waiting = w.line;
            l.waiting_next = w.next;
        }
        return l;
    }
    // (design-official-game-host-rows-0145: a server with no hosting game: nobody hosts, the guest's page; an admin
    // keeps its rows by the Banned players page's rules + admin)
    l.hosting = seen.host != 0 && seen.host == seen.self && !seen.no_host;
    l.public_game = CoopHook::InPublicGame();   // (fix-public-automod-0144: the Vote to kick row)
    l.race = CoopRaceMode::InForce();   // row 415: the session's mode, as the welcome or our Host set it
    l.max_players = l.hosting ? max_players : 0;
    if (l.hosting) {
        l.asking = CoopLobby::Asking();   // (the Let in page: the oldest first, as the chat's /allow takes them)
    }
    // design-perma-ban-0144 Phase 3: the Banned players page, as the server sent it (only ever to the host's game on
    // the hosting PC, or an admin id's: a guest's stays empty).
    {
        const CoopLobby::BansSeen b = CoopLobby::Bans();
        l.bans.received = b.received;
        l.bans.rules = (b.flags & proto::lobby_bans::rules) != 0;
        l.bans.admin = (b.flags & proto::lobby_bans::admin) != 0;
        l.bans.total = b.total;
        l.bans.first = b.first;
        l.bans.rows = b.rows;
        l.bans.serial = b.serial;
    }
    l.chat = ChatMsgs(seen);
    // (P3: the Chat page's To row; the FLAG RULE: LICHII_COOP_CHAT_LOG off = 0.14.2's page, no To row)
    static const bool chat_log_flag = CoopChatLog::FlagOn(CoopFiles::Env("LICHII_COOP_CHAT_LOG"));
    if (chat_log_flag) l.whisper_targets = CoopHook::WhisperTargets();
    l.chat_seen_ms = CoopChatHistory::SeenMs();
    const auto rows = CoopHook::PlayerList();
    for (const auto& s : seen.players) {
        Player p;
        p.number = s.number;
        p.name = s.name;
        p.self = s.self;
        p.host = s.host;
        p.colour = ColourWords(s.color);
        p.host_mutes = s.host_mutes;
        p.own_mutes = s.own_mutes;
        // Row 341: the same held marks as the name tag and the HUD (CoopHookshot::TalkMarks); the summary keeps its words.
        const std::uint8_t marks = CoopHookshot::TalkMarks(s.number, s.self, s.status, s.host_mutes, s.own_mutes);
        p.talking = (marks & CoopTalkMarks::kTalking) != 0;
        p.mark = CoopHookshot::TalkSuffix(marks);   // (letters only: the summary has the words)
        if (s.dbno == proto::DbnoState::downed || s.dbno == proto::DbnoState::spectating) {  // spectating: still down
            p.life = Player::Life::downed;
        } else if (s.dbno == proto::DbnoState::out) {
            p.life = Player::Life::out;
        } else if ((s.status & proto::status::dead) != 0) {
            p.life = Player::Life::dead;
        }
        for (const auto& r : rows) {
            if (r.number == s.number) {
                p.ms = r.ms;
                if (r.scene && !r.scene->empty()) {
                    // The game's own place name (places.json) through the table, as the HUD's
                    // line is: a name the table does not know stays as it is.
                    p.place = CoopI18n::Place(CoopHud::PlaceName(*r.scene));
                }
            }
        }
        l.players.push_back(std::move(p));
    }
    return l;
}

void Refresh(bool now) {
    int max_players = 0;
    {
        std::lock_guard lock(g_mutex);
        const std::uint64_t ms = NowMs();
        if (!now && ms - g_refreshed_ms < 250) {
            return;
        }
        g_refreshed_ms = ms;
        max_players = g_max_players;
    }
    // (not in a game the tab is one note: Join a game on the Multiplayer tab has the public list, design-menu-ux 3.1)
    Lobby lobby = Read(max_players);
    std::lock_guard lock(g_mutex);
    g_tab.Set(std::move(lobby));
}

// Carries out the tab's request (never under g_mutex: the teleport takes the network lock).
void Carry(std::optional<Request> r) {
    if (!r) {
        return;
    }
    switch (r->kind) {
    case Request::Kind::kServer:
        LOG_INFO(Core, "coop: lobby tab: host action {} on player {}", static_cast<int>(r->action.action),
                 r->action.target);
        CoopLobby::Ask(r->action);
        break;
    case Request::Kind::kOwnMute: CoopLobby::SetOwnMute(r->player, r->what, r->on); break;
    case Request::Kind::kTeleport: CoopHook::SendChat("/teleport " + r->name); break;
    case Request::Kind::kSay: {
        // (P3: the To row's player gets it as a private line; a command typed there is still a command)
        const bool whisper = r->player != 0 && !r->name.empty() && r->name[0] != '/';
        const bool sent = whisper ? CoopHook::SendWhisper(r->player, r->name) : CoopHook::SendChat(r->name);
        LOG_INFO(Core, "coop: lobby tab: said in the chat{}{}", whisper ? " (a private line)" : "", sent ? "" : " (not sent)");
        break;
    }
    case Request::Kind::kAllow:
    case Request::Kind::kDeny: {   // (as the chat's /allow and /deny: the oldest asking; the chat says what came of it)
        const bool allow = r->kind == Request::Kind::kAllow;
        const bool sent = CoopHook::SendChat(allow ? "/allow" : "/deny");
        LOG_INFO(Core, "coop: lobby tab: host: {} the player asking to join{}", allow ? "let in" : "turned away",
                 sent ? "" : " (not sent)");
        break;
    }
    case Request::Kind::kSeen: CoopChatHistory::Saw(r->ms); break;
    case Request::Kind::kBans:   // (Phase 3: a window of the list, Unban or Let in anyway; the server checks it is ours)
        LOG_INFO(Core, "coop: lobby tab: banned players: {} {}", static_cast<int>(r->ban.op), r->ban.number);
        CoopLobby::AskBans(r->ban);
        break;
    case Request::Kind::kMultiplayer:   // (L8: the - menu's tab jumps; the window shows the tab's note instead)
        if (g_native_call) g_to_multiplayer = true;
        LOG_INFO(Core, "coop: lobby tab: Host or join a game{}", g_native_call ? ": the Multiplayer tab" : "");
        break;
    }
    Refresh(true);
}

}  // namespace

const char* TabName() {
    return "Lobby";
}

namespace {

constexpr int kNativeTurn = -1;   // (a queued ZL / ZR: not one of hos_coop_menu.h's events)
std::mutex g_native_mutex;        // the queue and the snapshot below; nothing is called while it is held
std::vector<std::pair<int, int>> g_native_queued;
std::uint64_t g_native_sent = 0, g_native_done = 0;
Native g_native;
bool g_native_shown = false;      // (NativeTick only) SHOW came and no HIDE since

}  // namespace

void NativeInput(int event, int arg) {
    std::lock_guard lock(g_native_mutex);
    if (g_native_queued.size() < 64) g_native_queued.emplace_back(event, arg);   // (one frame's presses)
    ++g_native_sent;
}

void NativeTurn(int dir) {
    NativeInput(kNativeTurn, dir);
}

Native NativeNow() {
    std::lock_guard lock(g_native_mutex);
    Native n = g_native;
    n.fresh = g_native_done == g_native_sent;
    return n;
}

void NativeTick() {
    std::vector<std::pair<int, int>> queued;
    std::uint64_t sent = 0;
    {
        std::lock_guard lock(g_native_mutex);
        queued.swap(g_native_queued);
        sent = g_native_sent;
    }
    for (const auto& [event, arg] : queued) {
        if (event == kNativeTurn) {
            MenuTurn(arg);
            continue;
        }
        g_native_call = true;
        MenuInput(event, arg, 0);
        g_native_call = false;
        if (event == HOS_COOP_MENU_SHOW || event == HOS_COOP_MENU_HIDE) {
            g_native_shown = event == HOS_COOP_MENU_SHOW;
            std::lock_guard lock(g_mutex);
            g_tab.SetChatRows(g_native_shown ? arg : 0);   // (the native list windows the chat; the window scrolls)
        }
    }
    Native n;
    if (g_native_shown) {
        if (queued.empty()) Refresh(false);   // (a press refreshed already)
        std::lock_guard lock(g_mutex);
        n.top = g_tab.Top();
        n.page = g_tab.view();
        n.at_top = g_tab.page() == Page::kTop;
        for (std::size_t r = 0; r < n.top.rows.size(); ++r) {
            n.preview.push_back(g_tab.Preview(r));
            n.help.push_back(g_tab.Top(r).help);
        }
    }
    std::lock_guard lock(g_native_mutex);
    g_native = std::move(n);
    g_native_done = sent;
}

// The tab's page, refreshed (the session's reads: the network lock, then this tab's), and whether Back on it goes
// somewhere (a player's page: the list). The game's main thread only (CoopPause::Tick): never the present's (row 279).
bool MenuView(CoopPauseMenu::View* out, bool* back_taken) {
    if (out == nullptr || back_taken == nullptr) {
        return false;
    }
    Refresh(false);
    std::lock_guard lock(g_mutex);
    *out = g_tab.view();
    *back_taken = g_tab.BackTaken();
    return true;
}

bool MenuChar(std::uint32_t cp) {
    std::lock_guard lock(g_mutex);
    return g_tab.Char(cp);
}

bool MenuSetTyped(const std::vector<std::uint32_t>& text) {
    std::lock_guard lock(g_mutex);
    if (g_tab.typing()) g_tab.SetPadTyping(false);   // (the window's text field: a keyboard)
    return g_tab.SetTyped(text);
}

bool MenuKey(std::uint32_t vk) {
    std::optional<Request> request;
    {
        std::lock_guard lock(g_mutex);
        if (!g_tab.typing()) return false;
        if (vk == 0x70 || vk == 0x2D) return false;   // F1, Insert: Hookshot's (the menu closes)
        g_tab.SetPadTyping(false);   // (L1, L2: typed with a keyboard: no letter rows, its words in the help)
        switch (vk) {
        case 0x0D: g_tab.Press(Input::kDecide); break;
        case 0x1B: g_tab.Press(Input::kBack); break;
        case 0x08: g_tab.Press(Input::kErase); break;
        default: break;
        }
        request = g_tab.TakeRequest();
    }
    if (request) Carry(std::move(request));   // (Enter: the line said)
    return true;
}

bool KeysTaken() {
    std::lock_guard lock(g_mutex);
    return g_tab.typing();
}

bool PadKeysTaken() {
    std::lock_guard lock(g_mutex);
    return g_tab.typing() && g_tab.pad_typing();
}

bool TakeToMultiplayer() {
    return g_to_multiplayer.exchange(false);
}

void MenuTurn(int dir) {
    {
        std::lock_guard lock(g_mutex);
        g_tab.Turn(dir);
    }
    Refresh(true);
}

bool MenuInput(int event, int arg, int arg2) {
    if (event == HOS_COOP_MENU_SHOW) {
        const int max_players = CoopFiles::ReadOptions().max_players;   // (the game's main thread: files are fine)
        {
            std::lock_guard lock(g_mutex);
            g_max_players = max_players;
            g_tab.Show();
        }
        Refresh(true);
        return true;
    }
    Refresh(false);
    bool taken = true;
    std::optional<Request> request;
    {
        std::lock_guard lock(g_mutex);
        // (native-tabs P3, L1 / L2: the device Say something is typed with. Hookshot's window and a click: a keyboard;
        // the - menu's pad: the pad, and while a keyboard typed, its first press only brings the letter rows back)
        if (!g_native_call || event == HOS_COOP_MENU_CLICK) {
            if (event != HOS_COOP_MENU_SELECT) g_tab.SetPadTyping(false);
        } else if (g_tab.typing() && !g_tab.pad_typing() &&
                   (event == HOS_COOP_MENU_UP || event == HOS_COOP_MENU_DOWN || event == HOS_COOP_MENU_LEFT ||
                    event == HOS_COOP_MENU_RIGHT || event == HOS_COOP_MENU_CONFIRM || event == HOS_COOP_MENU_BACK)) {
            g_tab.SetPadTyping(true);
            return true;
        } else if (!g_tab.typing() && event == HOS_COOP_MENU_CONFIRM) {
            g_tab.SetPadTyping(true);   // (A on Say something: the letter rows)
        }
        switch (event) {
        case HOS_COOP_MENU_UP: g_tab.Press(Input::kUp); break;
        case HOS_COOP_MENU_DOWN: g_tab.Press(Input::kDown); break;
        case HOS_COOP_MENU_LEFT: g_tab.Press(Input::kLeft); break;
        case HOS_COOP_MENU_RIGHT: g_tab.Press(Input::kRight); break;
        case HOS_COOP_MENU_CONFIRM: g_tab.Press(Input::kDecide); break;
        case HOS_COOP_MENU_BACK: taken = g_tab.Press(Input::kBack); break;
        case HOS_COOP_MENU_HIDE: g_tab.Hide(); break;
        case HOS_COOP_MENU_SELECT:
            if (arg >= 0) {
                g_tab.Select(static_cast<std::size_t>(arg));
            }
            break;
        case HOS_COOP_MENU_CLICK:
            if (arg >= 0) {
                g_tab.Click(static_cast<std::size_t>(arg), arg2 < 0 ? -1 : arg2 > 0 ? 1 : 0);
            }
            break;
        default: return false;
        }
        request = g_tab.TakeRequest();
    }
    Carry(std::move(request));
    return taken;
}

}  // namespace CoopLobbyTab
