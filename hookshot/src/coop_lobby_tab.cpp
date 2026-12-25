// SPDX-License-Identifier: GPL-3.0-or-later
// The Lobby tab's logic (coop_lobby_tab.h).
#include "coop_lobby_tab.h"

#include <algorithm>
#include <cstdio>
#include <utility>

#include "coop_i18n.h"
#include "coop_list_pages.h"
#include "coop_menu_tint.h"
#include "coop_text_fit.h"

namespace CoopLobbyTab {

namespace {

namespace proto = coop::protocol;
using CoopPauseMenu::Row;
using CoopPauseMenu::RowKind;

constexpr std::uint8_t kVoice = proto::lobby_mute::voice;
constexpr std::uint8_t kChat = proto::lobby_mute::chat;
namespace CH = CoopChatHistory;

std::string MutedWords(std::uint8_t bits) {
    if ((bits & kVoice) != 0 && (bits & kChat) != 0) {
        return "voice and chat";
    }
    return (bits & kVoice) != 0 ? "voice" : "chat";
}

void Utf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x110000) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

bool Selectable(RowKind kind) {
    return kind != RowKind::kHeading && kind != RowKind::kNote;
}

}  // namespace

std::string Summary(const Player& p) {
    std::vector<std::string> parts;
    if (p.ms) {
        // The unit is the table's ("40 ms" / "40 毫秒"): the number is data.
        parts.push_back(CoopI18n::Tr(std::to_string(*p.ms) + " ms"));
    }
    if (!p.place.empty()) {
        parts.push_back(p.place);
    }
    switch (p.life) {
    case Player::Life::up: break;
    case Player::Life::downed: parts.push_back(CoopI18n::Tr("downed")); break;
    case Player::Life::out: parts.push_back(CoopI18n::Tr("out")); break;
    case Player::Life::dead: parts.push_back(CoopI18n::Tr("fainted")); break;
    }
    if (p.talking) {
        parts.push_back(CoopI18n::Tr("talking"));
    }
    if (p.host_mutes != 0 || p.own_mutes != 0) {
        parts.push_back(CoopI18n::Tr("muted"));
    }
    std::string out;
    for (const auto& s : parts) {
        out += out.empty() ? "" : "  ";
        out += s;
    }
    return out;
}

const char* QuickMessage(int i) {
    static constexpr const char* kSaid[kQuickMessages] = {"Hi!", "Follow me!", "Wait for me!", "Thanks!"};
    return i >= 0 && i < kQuickMessages ? kSaid[i] : "";
}

std::string DayText(std::int32_t day) {
    if (day <= 0) return {};
    // (civil from days, H. Hinnant's algorithm, as the host's list writes its days: server/ban_list.cpp day_text)
    const std::int64_t z = static_cast<std::int64_t>(day) + 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const std::int64_t doe = z - era * 146097;
    const std::int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const std::int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const std::int64_t mp = (5 * doy + 2) / 153;
    const std::int64_t d = doy - (153 * mp + 2) / 5 + 1;
    const std::int64_t m = mp < 10 ? mp + 3 : mp - 9;
    const std::int64_t y = yoe + era * 400 + (m <= 2 ? 1 : 0);
    char out[72];   // (room for any long long: gcc 13 reads 24 as too small, -Wformat-truncation)
    std::snprintf(out, sizeof out, "%04lld-%02lld-%02lld", static_cast<long long>(y), static_cast<long long>(m),
                  static_cast<long long>(d));
    return out;
}

std::string WhyWords(const proto::LobbyBanRow& row) {
    // (what matched, never which id: design-perma-ban-0144 4.5; the banned player's name as it is)
    if (row.why == proto::BanWhy::pc_seen_with) {
        return row.other.empty() ? CoopI18n::Tr("a PC seen with a banned player") : CoopI18n::Tr("a PC seen with ") + row.other;
    }
    const char* why = "on the ban list";
    switch (row.why) {
    case proto::BanWhy::same_player: why = "same player"; break;
    case proto::BanWhy::same_pc: why = "same PC"; break;
    case proto::BanWhy::same_steam: why = "same Steam account"; break;
    case proto::BanWhy::same_key: why = "same key"; break;
    case proto::BanWhy::same_network: why = "same network"; break;
    case proto::BanWhy::same_old_key: why = "same old key"; break;
    default: return CoopI18n::Tr(why);
    }
    return CoopI18n::Tr(why) + (row.other.empty() ? std::string() : CoopI18n::Tr(" as ") + row.other);
}

struct Tab::Line {
    Row row;
    Act act = Act::kNone;
    std::uint8_t player = 0;
    std::string help;
    // Phase 3: a Banned players or Turned away row's own (kind, number, name), what its page and question are about.
    proto::BanRowKind ban_kind = proto::BanRowKind::ban;
    std::uint16_t ban_number = 0;
    std::string ban_name;
};

bool Tab::Rules() const {
    return lobby_.hosting || (lobby_.bans.rules && lobby_.bans.admin);
}

bool Tab::ShowBans() const {
    return lobby_.bans.rules;   // (the server says so: the host's game on the hosting PC, or an admin id; never a guest)
}

int Tab::BansPages() const {
    return CoopListPages::Pages(lobby_.bans.total, kBansPerPage);
}

int Tab::BansPage() const {
    return std::clamp(bans_page_, 0, BansPages() - 1);
}

std::vector<const proto::LobbyBanRow*> Tab::BanRows(bool& loaded) const {
    std::vector<const proto::LobbyBanRow*> entries, out;
    for (const auto& r : lobby_.bans.rows) {
        if (r.kind == proto::BanRowKind::ban || r.kind == proto::BanRowKind::let_in) entries.push_back(&r);
    }
    const int from = BansPage() * kBansPerPage;
    const int to = std::min(from + kBansPerPage, lobby_.bans.total);
    const int have = lobby_.bans.first;
    loaded = from >= have && to <= have + static_cast<int>(entries.size());
    if (!loaded) return out;   // (the server's window is another: the page asked for this one)
    for (int i = from; i < to; ++i) out.push_back(entries[static_cast<std::size_t>(i - have)]);
    return out;
}

std::vector<const proto::LobbyBanRow*> Tab::TurnedRows() const {
    std::vector<const proto::LobbyBanRow*> out;
    if (!lobby_.bans.rules) return out;
    for (const auto& r : lobby_.bans.rows) {
        if (r.kind == proto::BanRowKind::turned_away) out.push_back(&r);
    }
    std::reverse(out.begin(), out.end());   // (the newest first)
    return out;
}

const proto::LobbyBanRow* Tab::BanShown() const {
    for (const auto& r : lobby_.bans.rows) {
        if (r.kind == ban_kind_ && r.number == ban_number_ && r.name == ban_name_) return &r;
    }
    return nullptr;
}

void Tab::AskBansPage() {
    Request r;
    r.kind = Request::Kind::kBans;
    r.ban.op = proto::LobbyBanOp::show;
    r.ban.number = static_cast<std::uint16_t>(BansPage() * kBansPerPage);
    request_ = std::move(r);
}

const Player* Tab::Shown() const {
    if (player_ == 0) {
        return nullptr;
    }
    for (const auto& p : lobby_.players) {
        if (p.number == player_) {
            return &p;
        }
    }
    return nullptr;
}

namespace {

// Own row first, then by number (design-menu-ux 3.1 Players).
std::vector<const Player*> Ordered(const std::vector<Player>& players) {
    std::vector<const Player*> out;
    for (const auto& p : players) {
        if (p.self) out.push_back(&p);
    }
    for (const auto& p : players) {
        if (!p.self) out.push_back(&p);
    }
    return out;
}

}  // namespace

int Tab::PlayersPages() const {
    return CoopListPages::Pages(static_cast<int>(lobby_.players.size()), kPlayersPerPage);
}

int Tab::PlayersPage() const {
    return std::clamp(players_page_, 0, PlayersPages() - 1);
}

int Tab::ChatTotal() const {
    return static_cast<int>(CH::Build(lobby_.chat, kChatChars, CH::FirstNew(lobby_.chat, chat_mark_ms_)).size());
}

int Tab::NewCount() const {
    int n = 0;
    for (std::size_t i = CH::FirstNew(lobby_.chat, lobby_.chat_seen_ms); i < lobby_.chat.size(); ++i) {
        const CH::Msg& m = lobby_.chat[i];
        if (!m.notice && !m.self && m.came_ms > lobby_.chat_seen_ms && m.came_ms - lobby_.chat_seen_ms > CH::kSameMs) ++n;
    }
    return n;
}

void Tab::ChatLines(std::vector<Line>& out) const {
    // design-menu-ux 3.3: the history (a name row: HEADING with the time as its value; text: NOTE rows), bottom-anchored,
    // then the 2 entry rows. The window gets every row (it scrolls); the native list its window (SetChatRows).
    const auto history = [&](std::string text, RowKind kind, std::uint8_t tint, std::string value = {}) {
        Line l;
        l.row.name = std::move(text);
        l.row.value = std::move(value);
        l.row.kind = kind;
        l.row.tint = tint;
        l.row.own_name = l.row.own_value = true;   // (said as typed, notices already in the player's language)
        out.push_back(std::move(l));
    };
    int below = 0;
    if (lobby_.chat.empty()) {
        Line l;
        l.row.name = "No messages yet. Say hi!";
        l.row.kind = RowKind::kNote;
        out.push_back(std::move(l));
    } else {
        std::vector<CH::Row> rows =
            CH::Build(lobby_.chat, kChatChars, CH::FirstNew(lobby_.chat, chat_mark_ms_), CoopI18n::Tr("New"));
        // (native-tabs P3, B8: typed with a keyboard the Quick message row is not shown: the history has its row)
        const int window = ChatView();
        if (window > 0) {
            const int total = static_cast<int>(rows.size());
            below = CH::Back(place_, total, window);
            rows = CH::Window(rows, place_, window);
        }
        for (CH::Row& r : rows) {
            if (r.kind == CH::RowKind::kName) {
                history(std::move(r.text), RowKind::kHeading, r.tint, std::move(r.value));
            } else {
                history(std::move(r.text), RowKind::kNote, r.tint);
            }
        }
    }
    {
        Line l;
        l.row.name = "Say something";
        l.act = Act::kSay;
        if (typing_) {
            std::string typed;
            for (const std::uint32_t cp : typed_) Utf8(typed, cp);
            l.row.value = std::move(typed);
            l.row.own_value = true;
            // (L1: the words of the device it is typed with: the pad's letter rows', or the keyboard's)
            l.help = pad_typing_ ? "Up/Down a row, Left/Right a letter, A types it. Y deletes, X capitals, + OK, B cancels."
                                 : "Say something (Enter sends, Esc closes)";
        } else {
            l.help = "Press to type a message for everyone in the game.";
        }
        out.push_back(std::move(l));
    }
    if (typing_ && !pad_typing_) return;   // (B8: the keyboard's page ends on the typed text)
    if (!lobby_.whisper_targets.empty()) {   // (P3: under Say something, so the typing history above it stays the chat's)
        Line l;
        l.row.name = "To";
        l.row.value = "Everyone";
        for (const Player& p : lobby_.players) {
            if (to_ != 0 && p.number == to_) l.row.value = p.name, l.row.own_value = true;
        }
        l.row.kind = RowKind::kChoice;
        l.row.left = l.row.right = true;   // (round)
        l.act = Act::kTo;
        l.help = "Left and Right pick who reads what you say: everyone, or one player alone.";
        out.push_back(std::move(l));
    }
    {
        Line l;
        l.row.name = "Quick message";
        l.row.value = QuickMessage(quick_);
        l.row.kind = RowKind::kChoice;
        l.row.left = quick_ > 0;
        l.row.right = quick_ + 1 < kQuickMessages;
        l.act = Act::kQuick;
        l.help = "Left and Right pick a message; A says it.";
        if (below > 0) {   // (scrolled back: what is under the rows read)
            l.help = std::to_string(below) + " new below. " + CoopI18n::Tr(l.help);
        }
        out.push_back(std::move(l));
    }
}

std::vector<Tab::Line> Tab::Lines() const {
    std::vector<Line> out;
    // (`own`: the name is a player's own text, or already in the player's language: shown as it is, never looked up
    // in the table: a player called "Link" stays "Link")
    const auto heading = [&](std::string name, bool own = false) {
        Line l;
        l.row.name = std::move(name);
        l.row.own_name = own;
        l.row.kind = RowKind::kHeading;
        out.push_back(std::move(l));
    };
    const auto note = [&](std::string text, bool own = false) {
        Line l;
        l.row.name = std::move(text);
        l.row.own_name = own;
        l.row.kind = RowKind::kNote;
        out.push_back(std::move(l));
    };
    const auto action = [&](std::string name, Act act, std::string help, bool own = false, std::uint8_t player = 0) {
        Line l;
        l.row.name = std::move(name);
        l.row.own_name = own;
        l.act = act;
        l.player = player;
        l.help = std::move(help);
        out.push_back(std::move(l));
    };
    const auto toggle = [&](std::string name, bool on, Act act, std::string help, bool fixed) {
        Line l;
        l.row.name = std::move(name);
        l.row.kind = RowKind::kToggle;
        l.row.on = on;
        l.row.fixed = fixed;
        l.act = act;
        l.help = std::move(help);
        out.push_back(std::move(l));
    };

    if (!lobby_.connected) {
        if (!lobby_.waiting.empty()) {   // (co-op started, not in the session yet: what it is doing)
            note(lobby_.waiting);
            if (lobby_.waiting_next.empty()) {   // (two rows: a note row holds kListLineChars letters, FitTo)
                note("Once this game is in the session,");
                note("the players show here.");
            } else {
                note(lobby_.waiting_next);
            }
        } else {   // (native-tabs P3, L8: the note box and one row that takes the player to the Multiplayer tab)
            note("Not in a game yet");
            action("Host or join a game", Act::kToMultiplayer, "Not in a game yet. Host or Join on the Multiplayer tab.");
        }
        return out;
    }

    switch (page_) {
    case Page::kTop: {
        action(CoopI18n::Tr("Players") + " (" + std::to_string(lobby_.players.size()) + ")", Act::kOpenPlayers,
               CoopI18n::Tr("Who is in the game and where they are. Pick a player to mute them, go to them, or (host) kick them."),
               true);
        const int fresh = NewCount();
        action(fresh > 0 ? CoopI18n::TrAround("Chat (", std::to_string(fresh), " new)") : CoopI18n::Tr("Chat"),
               Act::kOpenChat, CoopI18n::Tr("The game's chat: read it, say something or send a quick message."), true);
        if (lobby_.hosting && !lobby_.asking.empty()) {
            action(CoopI18n::Tr("Let in") + " (" + std::to_string(lobby_.asking.size()) + ")", Act::kOpenLetIn,
                   CoopI18n::Tr("Somebody asks to join your game: let them in or refuse."), true);
        }
        // design-perma-ban-0144 Phase 3: the kept ban list (the host's game on the hosting PC, or an admin id), and
        // today's turned-away players while there are some.
        if (ShowBans()) {
            action(CoopI18n::Tr("Banned players") + " (" + std::to_string(lobby_.bans.total) + ")", Act::kOpenBans,
                   CoopI18n::Tr("Who you banned: they stay out of every game you host, under any name. Pick one to unban them."),
                   true);
            if (const std::size_t turned = TurnedRows().size(); turned > 0) {
                action(CoopI18n::Tr("Turned away") + " (" + std::to_string(turned) + ")", Act::kOpenTurned,
                       CoopI18n::Tr("Players the ban list kept out today. Let one in anyway if it took the wrong person."), true);
            }
        }
        return out;
    }
    case Page::kPlayers: {
        // (state is told by a NOTE at the top of the page: design-menu-ux 3.2)
        // Before a file is loaded (at the title or the file select) this game has no place yet.
        if (std::any_of(lobby_.players.begin(), lobby_.players.end(),
                        [](const Player& pl) { return pl.self && pl.place.empty(); })) {
            note("Load your file to play:");
            note("the others see you once you do.");
        }
        // Row 415: a race (the host's Race mode) shares nothing of the world, so everyone can see why (own seeds).
        if (lobby_.race) {
            note("Race mode: everyone plays their own world.");
            note("Nothing of it is shared.");
        }
        const std::vector<const Player*> all = Ordered(lobby_.players);
        const int pages = PlayersPages(), page = PlayersPage();
        const std::size_t first = static_cast<std::size_t>(page) * kPlayersPerPage;
        for (std::size_t i = first; i < all.size() && i < first + kPlayersPerPage; ++i) {
            const Player& pl = *all[i];
            std::string name = pl.name + pl.mark;
            if (pl.self) name += CoopI18n::Tr(" (you)");
            if (pl.host) name += CoopI18n::Tr(" (host)");
            Line l;
            l.row.name = std::move(name);
            l.row.value = pl.place;
            l.row.own_name = l.row.own_value = true;   // (a player's name; the place already in the table's words)
            l.row.tint = CoopMenuTint::Player(pl.number);
            l.act = Act::kPlayer;
            l.player = pl.number;
            const std::string summary = Summary(pl);
            l.help = CoopI18n::Tr("Player") + " " + std::to_string(pl.number) +
                     (pl.colour.empty() ? "" : CoopI18n::Tr(", ") + pl.colour) +
                     (pl.host ? CoopI18n::Tr(", the host") : std::string()) +
                     (summary.empty() ? "" : CoopI18n::Tr(", ") + summary) + CoopI18n::Tr(". Press to see ") +
                     CoopI18n::Tr(pl.self ? "yourself." : "what you can do.");
            out.push_back(std::move(l));
        }
        if (pages > 1) {   // (the list's count, "< 1 of 2 >": Left and Right or A turn it, round)
            Line l;
            l.row.name = "Page";
            l.row.value = std::to_string(page + 1) + CoopI18n::Tr(" of ") + std::to_string(pages);
            l.row.own_value = true;
            l.row.kind = RowKind::kChoice;
            l.row.left = l.row.right = true;
            l.act = Act::kPlayersPage;
            l.help = "Left and Right (or A) turn the page of players.";
            out.push_back(std::move(l));
        }
        return out;
    }
    case Page::kPlayer: {
        const Player* p = Shown();
        if (p == nullptr) return out;
        const bool self = p->self;
        // (a row that cannot be used now is dim and its help says why: design-menu-ux 3.2)
        const std::string why = "This is you: pick another player to mute them or go to them.";
        std::string muted;
        if (p->host_mutes != 0) {
            muted = " The host muted their " + MutedWords(p->host_mutes) + " for everyone.";
        }
        {
            Line l;
            l.row.name = CoopI18n::TrAround("Teleport to ", p->name);
            l.row.own_name = true;
            l.row.fixed = self;
            l.act = Act::kTeleport;
            l.help = CoopI18n::Tr(self ? why : "Your Link goes to where they stand, as /teleport does (they must not be busy or in a boss fight).");
            out.push_back(std::move(l));
        }
        toggle("Mute their voice", (p->own_mutes & kVoice) != 0, Act::kOwnVoice,
               self ? why : "You stop hearing them. Only in your game: nobody is told." + muted, self);
        toggle("Mute their chat", (p->own_mutes & kChat) != 0, Act::kOwnChat,
               self ? why : "Their chat lines stop showing in your game. Nobody is told." + muted, self);
        if (lobby_.public_game) {   // fix-public-automod-0144: the server's /votekick (public games only)
            Line vote;
            vote.row.name = "Vote to kick";
            vote.row.fixed = self;
            vote.act = Act::kVoteKick;
            vote.help = self ? why
                             : "Starts a vote to kick them, or adds yours: they leave when most other players agree "
                               "within 60 seconds. As /votekick in the chat.";
            out.push_back(std::move(vote));
        }
        if (Rules()) {   // (host-only rows are absent for a guest, never dim; Phase 3: an admin id's too, official game)
            toggle("Mute voice for all", (p->host_mutes & kVoice) != 0, Act::kHostVoice,
                   self ? why : "The server stops passing their voice on to anyone.", self);
            toggle("Mute chat for all", (p->host_mutes & kChat) != 0, Act::kHostChat,
                   self ? why : "The server drops their chat lines.", self);
            Line kick;
            kick.row.name = "Kick";
            kick.row.fixed = self;
            kick.act = Act::kKick;
            kick.help = self ? why : "Takes them out of the game. They can join again. Asks first.";
            out.push_back(std::move(kick));
            Line ban;
            ban.row.name = "Ban";
            ban.row.fixed = self;
            ban.act = Act::kBan;
            ban.help = self ? why : "Takes them out for good, under any name (Banned players lifts it). Asks first.";
            out.push_back(std::move(ban));
        }
        return out;
    }
    case Page::kQuestion: {
        const Player* p = Shown();
        if (p == nullptr) return out;
        const bool kick = asked_ == Act::kKick;
        heading(CoopI18n::TrAround(kick ? "Kick " : "Ban ", p->name, "?"), true);
        // (each note a row of at most kListLineChars letters (MenuLines' FitTo): the whole of it shows before Yes)
        note("They leave the game now.");
        if (kick) {
            note("They can join again.");
        } else {
            note("They cannot join again under any name");
            // (only a game that rules the kept list keeps the ban past this session: a next host after a hand-over, a
            // seat's ban and an older server's ban end with the session, protocol.md "Kept bans")
            note(lobby_.bans.rules ? "until you unban them." : "while this game lasts.");
        }
        action("No, stay", Act::kNo, "Keeps them in the game.");
        action("Yes", Act::kYes, kick ? "Kicks them now." : "Bans them now.");
        return out;
    }
    case Page::kChat: ChatLines(out); return out;
    case Page::kLetIn: {
        if (!lobby_.hosting || lobby_.asking.empty()) return out;
        const std::string& who = lobby_.asking.front();
        action(CoopI18n::TrAround("Let in ", who), Act::kAllow,
               CoopI18n::TrAround("", who, " asks to join your game. Lets them in, as /allow in the chat does."), true);
        action(CoopI18n::TrAround("Refuse ", who), Act::kDeny,
               CoopI18n::TrAround("Turns ", who, " away, as /deny in the chat does. They can ask again."), true);
        if (lobby_.asking.size() > 1) {
            note(CoopI18n::TrAround("+", std::to_string(lobby_.asking.size() - 1), " more asks"), true);
        }
        return out;
    }
    case Page::kBans: {
        // (names and days only: never an id, an address or a Steam account, so a stream may show the page)
        if (!lobby_.bans.rules) return out;
        if (lobby_.bans.total == 0) {
            note("Nobody is banned.");
            note("To ban a player, pick them on Players.");
            note("A ban keeps them out under any name.");
            return out;
        }
        bool loaded = false;
        const std::vector<const proto::LobbyBanRow*> rows = BanRows(loaded);
        if (!loaded) note("Getting this page of the list...");
        for (const proto::LobbyBanRow* r : rows) {
            const bool ok = r->kind == proto::BanRowKind::let_in;
            const std::string day = DayText(r->day);
            Line l;
            l.row.name = CoopTextFit::Fit(r->name, kBanNameLetters);   // (a long name: its start, the page has it whole)
            l.row.value = ok ? CoopI18n::Tr("let in") + (day.empty() ? std::string() : " " + day) : day;
            l.row.own_name = l.row.own_value = true;
            l.act = Act::kBanRow;
            l.ban_kind = r->kind;
            l.ban_number = r->number;
            l.ban_name = r->name;
            l.help = ok ? CoopI18n::Tr("Let in anyway") + (day.empty() ? "" : CoopI18n::Tr(" on ") + day) +
                              CoopI18n::Tr(", although the ban list matches them. Press to take it back.")
                        : CoopI18n::Tr("Banned") + (day.empty() ? "" : CoopI18n::Tr(" on ") + day) +
                              CoopI18n::Tr(". Press to unban them.");
            out.push_back(std::move(l));
        }
        if (BansPages() > 1) {   // (as Players: "1 of 9", Left and Right or A turn it, round; ZL / ZR too)
            Line l;
            l.row.name = "Page";
            l.row.value = std::to_string(BansPage() + 1) + CoopI18n::Tr(" of ") + std::to_string(BansPages());
            l.row.own_value = true;
            l.row.kind = RowKind::kChoice;
            l.row.left = l.row.right = true;
            l.act = Act::kBansPage;
            l.help = "Left and Right (or A) turn the page of banned players.";
            out.push_back(std::move(l));
        }
        return out;
    }
    case Page::kBan: {
        const proto::LobbyBanRow* r = BanShown();
        if (r == nullptr) return out;
        const bool ok = r->kind == proto::BanRowKind::let_in;
        const std::string day = DayText(r->day);
        heading(r->name, true);
        note(CoopI18n::Tr(ok ? "Let in anyway" : "Banned") + (day.empty() ? "" : CoopI18n::Tr(" on ") + day), true);
        if (!ok) {   // (how much of them it holds, never what: player, PC, Steam and network ids stay on the host's PC)
            note(CoopI18n::Tr("It knows them by ") + std::to_string(r->ids) +
                     CoopI18n::Tr(r->ids == 1 ? " id, never shown." : " ids, never shown."),
                 true);
        }
        action(ok ? "Take back Let in anyway" : "Unban", Act::kUnban,
               ok ? "The ban list matches them again: they are turned away or asked about. Asks first."
                  : "They can join again; what the ban knew of them is forgotten. Asks first.");
        return out;
    }
    case Page::kTurned: {
        const std::vector<const proto::LobbyBanRow*> rows = TurnedRows();
        if (rows.empty()) return out;
        note("Kept out by the ban list today.");
        note("Wrong person? Let them in anyway.");
        for (const proto::LobbyBanRow* r : rows) {
            const bool can = (r->flags & proto::ban_row::can_let_in) != 0;
            Line l;
            l.row.name = r->name;
            l.row.value = WhyWords(*r);
            l.row.own_name = l.row.own_value = true;
            l.row.fixed = !can;
            l.act = Act::kTurnedRow;
            l.ban_kind = r->kind;
            l.ban_number = r->number;
            l.ban_name = r->name;
            l.help = can ? CoopI18n::Tr("Turned away: ") + WhyWords(*r) + CoopI18n::Tr(". Press to let them in anyway.")
                         : CoopI18n::Tr("Their game is an older version that cannot prove who it is, so it cannot be let in past a ban.");
            out.push_back(std::move(l));
        }
        return out;
    }
    case Page::kBanQuestion: {
        const proto::LobbyBanRow* r = BanShown();
        if (r == nullptr) return out;
        if (r->kind == proto::BanRowKind::turned_away) {
            heading(CoopI18n::TrAround("Let ", r->name, " in?"), true);   // (a 32-letter name fits: 41)
            note("The ban list turned them away:");
            // (what matched, then a long name on its own row: "same Steam account as " and 32 letters is 55)
            const std::string why = WhyWords(*r) + ".";
            if (r->other.empty() || CoopTextFit::Fit(why, kNoteRowLetters) == why) {
                note(why, true);
            } else {
                std::string head = why.substr(0, why.size() - r->other.size() - 1);
                while (!head.empty() && head.back() == ' ') head.pop_back();
                note(head, true);
                note(r->other + ".", true);
            }
            note("They can join now; the ban itself stays.");
        } else if (r->kind == proto::BanRowKind::let_in) {
            heading(CoopI18n::TrAround("Ban ", r->name, " again?"), true);   // (a 32-letter name fits: 43)
            note("The ban list matches them again:");
            note("they are turned away or asked about.");
        } else {
            heading(CoopI18n::TrAround("Unban ", r->name, "?"), true);
            note("They can join again at once.");
            note("What the ban knew of them is forgotten.");
            note("Ban them again if they come back to grief.");
        }
        action("No, keep it", Act::kNo, "Changes nothing.");
        action("Yes", Act::kBanYes,
               r->kind == proto::BanRowKind::turned_away ? "Lets them in anyway."
               : r->kind == proto::BanRowKind::let_in   ? "Takes the let-in back."
                                                         : "Unbans them now.");
        return out;
    }
    }
    return out;
}

void Tab::Show() {
    page_ = Page::kTop;
    player_ = 0;
    asked_ = Act::kNone;
    selected_ = 0;
    players_page_ = 0;
    bans_page_ = 0;
    ban_number_ = 0;
    ban_name_.clear();
    quick_ = 0;
    to_ = 0;
    typing_ = false;
    typed_.clear();
    place_ = {};
    note_.clear();
    Clamp();
}

void Tab::Hide() {
    if (page_ == Page::kChat) {
        LeaveChat();   // (what the page showed is seen)
    }
    typing_ = false;
    typed_.clear();
}

void Tab::LeaveChat() {
    typing_ = false;
    typed_.clear();
    place_ = {};
    std::uint64_t newest = 0;
    for (const CH::Msg& m : lobby_.chat) newest = std::max(newest, m.came_ms);
    if (newest != 0) {
        Request r;
        r.kind = Request::Kind::kSeen;
        r.ms = newest;
        request_ = std::move(r);
    }
}

void Tab::Set(Lobby lobby) {
    const bool was_connected = lobby_.connected;
    if (page_ == Page::kChat && (!lobby.connected || lobby.connected != was_connected)) {
        LeaveChat();   // (out of the game with the Chat page up: what it showed is seen, from the lines it showed)
    }
    // (P3: the To row comes or goes with the first or last player to write to: the cursor stays on its row)
    std::optional<Act> kept;
    if (page_ == Page::kChat && lobby_.whisper_targets.empty() != lobby.whisper_targets.empty()) {
        const auto before = Lines();
        if (selected_ < before.size()) kept = before[selected_].act;
    }
    lobby_ = std::move(lobby);
    if (kept && *kept != Act::kNone) {
        const auto after = Lines();
        for (std::size_t i = 0; i < after.size(); ++i) {
            if (after[i].act == *kept) selected_ = i;
        }
    }
    if (to_ != 0 && std::find(lobby_.whisper_targets.begin(), lobby_.whisper_targets.end(), to_) ==
                        lobby_.whisper_targets.end()) {
        to_ = 0;   // (P3: the player written to left: to everyone again)
    }
    if (!lobby_.connected || lobby_.connected != was_connected) {
        // In or out of a game: the top page again, cursor on button 1 (design-menu-ux 4.4).
        if (page_ != Page::kTop || lobby_.connected != was_connected) {
            page_ = Page::kTop;
            player_ = 0;
            selected_ = 0;
            typing_ = false;
            typed_.clear();
            place_ = {};
        }
    } else if ((page_ == Page::kPlayer || page_ == Page::kQuestion) && Shown() == nullptr) {
        Open(Page::kPlayers);   // (an open question or player page whose player left closes to its parent)
    } else if (page_ == Page::kLetIn && (!lobby_.hosting || lobby_.asking.empty())) {
        Back();   // (nobody asks any more)
    } else if ((page_ == Page::kBans || page_ == Page::kBan || page_ == Page::kBanQuestion || page_ == Page::kTurned) &&
               !ShowBans()) {
        Open(Page::kTop);   // (Phase 3: no longer the host or an admin: the list is not ours to see)
    } else if ((page_ == Page::kBan || page_ == Page::kBanQuestion) && BanShown() == nullptr) {
        // (the row went or moved: the list changed, here or on the console; never a stale number)
        Open(ban_kind_ == proto::BanRowKind::turned_away ? Page::kTurned : Page::kBans);
        if (page_ == Page::kTurned && TurnedRows().empty()) Open(Page::kTop);
    } else if (page_ == Page::kTurned && TurnedRows().empty()) {
        Back();   // (nobody turned away any more: let in, or a new day)
    }
    Clamp();
}

void Tab::Open(Page page, std::uint8_t player) {
    page_ = page;
    player_ = page == Page::kPlayer || page == Page::kQuestion ? player : 0;
    selected_ = 0;
    if (page == Page::kChat) {
        chat_mark_ms_ = lobby_.chat_seen_ms;   // (the New row stays where it is while the page is up)
        place_ = {};
    }
    if (page == Page::kPlayers) {
        players_page_ = 0;
    }
    Clamp();
}

// One step back, the cursor on the row it came from.
void Tab::Back() {
    const Page was = page_;
    const std::uint8_t who = player_;
    const Act asked = asked_;
    const auto select = [&](Act act, std::uint8_t player = 0) {
        const auto lines = Lines();
        for (std::size_t i = 0; i < lines.size(); ++i) {
            if (lines[i].act == act && (player == 0 || lines[i].player == player)) {
                selected_ = i;
                return;
            }
        }
    };
    switch (was) {
    case Page::kTop: return;
    case Page::kQuestion:
        Open(Page::kPlayer, who);
        select(asked);
        break;
    case Page::kPlayer: {
        Open(Page::kPlayers);
        const std::vector<const Player*> all = Ordered(lobby_.players);
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (all[i]->number == who) players_page_ = static_cast<int>(i) / kPlayersPerPage;
        }
        select(Act::kPlayer, who);
        break;
    }
    case Page::kChat:
        LeaveChat();
        Open(Page::kTop);
        select(Act::kOpenChat);
        break;
    case Page::kPlayers:
        Open(Page::kTop);
        select(Act::kOpenPlayers);
        break;
    case Page::kLetIn:
        Open(Page::kTop);
        select(Act::kOpenLetIn);
        break;
    case Page::kBans:
        Open(Page::kTop);
        select(Act::kOpenBans);
        break;
    case Page::kTurned:
        Open(Page::kTop);
        select(Act::kOpenTurned);
        break;
    case Page::kBan:
    case Page::kBanQuestion: {
        const bool turned = was == Page::kBanQuestion && ban_kind_ == proto::BanRowKind::turned_away;
        Open(was == Page::kBan ? Page::kBans : turned ? Page::kTurned : Page::kBan);
        if (page_ == Page::kBan) {
            select(Act::kUnban);
        } else {   // (the cursor on the row it came from)
            const auto lines = Lines();
            for (std::size_t i = 0; i < lines.size(); ++i) {
                if ((lines[i].act == Act::kBanRow || lines[i].act == Act::kTurnedRow) && lines[i].ban_number == ban_number_ &&
                    lines[i].ban_kind == ban_kind_) {
                    selected_ = i;
                }
            }
        }
        break;
    }
    }
    asked_ = Act::kNone;
    Clamp();
}

void Tab::Clamp() {
    const auto lines = Lines();
    if (lines.empty()) {
        selected_ = 0;
        return;
    }
    if (selected_ >= lines.size()) {
        selected_ = lines.size() - 1;
    }
    if (Selectable(lines[selected_].row.kind)) {
        return;
    }
    for (std::size_t i = selected_; i < lines.size(); ++i) {
        if (Selectable(lines[i].row.kind)) {
            selected_ = i;
            return;
        }
    }
    for (std::size_t i = selected_; i-- > 0;) {
        if (Selectable(lines[i].row.kind)) {
            selected_ = i;
            return;
        }
    }
}

void Tab::Move(int step) {
    const auto lines = Lines();
    // The native chat (the tab windows it): Up from Say something reads one row older, Down one newer while read back
    // (design-menu-ux 3.3); it stops at both ends.
    if (page_ == Page::kChat && chat_rows_ > 0 && selected_ < lines.size() && lines[selected_].act == Act::kSay &&
        !lobby_.chat.empty()) {
        const int total = ChatTotal();
        if (step < 0) {
            place_ = CH::Scroll(place_, total, ChatView(), 1);
            return;
        }
        if (CH::MoreNewer(place_, total, ChatView())) {
            place_ = CH::Scroll(place_, total, ChatView(), -1);
            return;
        }
    }
    for (std::size_t i = selected_;;) {
        if (step < 0 ? i == 0 : i + 1 >= lines.size()) {
            return;  // no wrap
        }
        i = step < 0 ? i - 1 : i + 1;
        if (Selectable(lines[i].row.kind)) {
            selected_ = i;
            return;
        }
    }
}

void Tab::Turn(int dir) {
    if (typing_) return;
    if (page_ == Page::kPlayers && PlayersPages() > 1) {
        players_page_ = CoopListPages::Step(PlayersPage(), PlayersPages(), dir < 0 ? -1 : 1);
        selected_ = 0;
        Clamp();
    } else if (page_ == Page::kBans && BansPages() > 1) {
        bans_page_ = CoopListPages::Step(BansPage(), BansPages(), dir < 0 ? -1 : 1);
        AskBansPage();   // (the server's window: its next rows)
        selected_ = 0;
        Clamp();
    } else if (page_ == Page::kChat && chat_rows_ > 0 && !lobby_.chat.empty()) {
        place_ = CH::Page(place_, ChatTotal(), ChatView(), dir < 0 ? -1 : 1);
    }
}

void Tab::SetChatRows(int rows) {
    chat_rows_ = std::max(0, rows);
}

int Tab::ChatView() const {
    if (chat_rows_ <= 0) return 0;
    if (typing_ && !pad_typing_) return chat_rows_ + 1;   // (B8: the Quick message row is not shown)
    return std::max(1, chat_rows_ - (lobby_.whisper_targets.empty() ? 0 : 1));   // (P3: the To row's place)
}

void Tab::StepTo(int dir) {
    const auto& t = lobby_.whisper_targets;   // (by number)
    std::uint8_t next = 0;
    if (dir >= 0) {
        for (const std::uint8_t n : t) {
            if (n > to_ && (next == 0 || n < next)) next = n;
        }
    } else {
        for (const std::uint8_t n : t) {
            if ((to_ == 0 || n < to_) && n > next) next = n;
        }
    }
    to_ = next;
}

void Tab::Change(const Line& line, int side) {
    const Player* p = Shown();
    if (p == nullptr || line.row.fixed) {
        return;
    }
    const bool on = side > 0 ? true : side < 0 ? false : !line.row.on;
    if (on == line.row.on) {
        return;
    }
    Request r;
    switch (line.act) {
    case Act::kOwnVoice:
    case Act::kOwnChat:
        r.kind = Request::Kind::kOwnMute;
        r.player = p->number;
        r.what = line.act == Act::kOwnVoice ? kVoice : kChat;
        r.on = on;
        break;
    case Act::kHostVoice:
        r.action = {on ? proto::LobbyActionKind::mute_voice : proto::LobbyActionKind::unmute_voice, p->number};
        break;
    case Act::kHostChat:
        r.action = {on ? proto::LobbyActionKind::mute_chat : proto::LobbyActionKind::unmute_chat, p->number};
        break;
    default: return;
    }
    request_ = std::move(r);
}

void Tab::Decide(const Line& line) {
    if (line.row.fixed) {
        return;   // (dim: its help says why)
    }
    switch (line.act) {
    case Act::kOpenPlayers: Open(Page::kPlayers); return;
    case Act::kOpenChat: Open(Page::kChat); return;
    case Act::kTo: StepTo(1); return;   // (A steps through the players, as Right)
    case Act::kOpenLetIn: Open(Page::kLetIn); return;
    case Act::kOpenBans:
        bans_page_ = 0;
        Open(Page::kBans);
        AskBansPage();   // (the list as it is now, from its first row)
        return;
    case Act::kOpenTurned: Open(Page::kTurned); return;
    case Act::kBansPage: Turn(1); return;
    case Act::kBanRow:
    case Act::kTurnedRow:
        ban_kind_ = line.ban_kind;
        ban_number_ = line.ban_number;
        ban_name_ = line.ban_name;
        Open(line.act == Act::kBanRow ? Page::kBan : Page::kBanQuestion);   // (a turned-away row asks at once)
        return;
    case Act::kUnban:
        if (BanShown() != nullptr) Open(Page::kBanQuestion);   // (the cursor on No, keep it)
        return;
    case Act::kBanYes: {
        const proto::LobbyBanRow* r = BanShown();
        if (r == nullptr) return;
        const bool turned = r->kind == proto::BanRowKind::turned_away;
        Request req;
        req.kind = Request::Kind::kBans;
        req.ban.op = turned ? proto::LobbyBanOp::let_in : proto::LobbyBanOp::unban;
        req.ban.number = r->number;
        req.ban.name = r->name;
        request_ = std::move(req);
        note_ = turned ? "Letting " + r->name + " in anyway."
                : r->kind == proto::BanRowKind::let_in ? "Taking back the let-in of " + r->name + "."
                                                       : "Unbanning " + r->name + ".";
        Open(turned ? Page::kTurned : Page::kBans);   // (the server answers with the list as it is then)
        if (page_ == Page::kTurned && TurnedRows().size() <= 1) Open(Page::kTop);
        return;
    }
    case Act::kPlayer: Open(Page::kPlayer, line.player); return;
    case Act::kPlayersPage: Turn(1); return;
    case Act::kOwnVoice:
    case Act::kOwnChat:
    case Act::kHostVoice:
    case Act::kHostChat: Change(line, 0); return;
    case Act::kTeleport: {
        if (const Player* p = Shown()) {
            Request r;
            r.kind = Request::Kind::kTeleport;
            r.name = p->name;
            request_ = std::move(r);
            note_ = "Teleporting to " + p->name + ": the chat says how it goes.";
        }
        return;
    }
    case Act::kKick:
    case Act::kBan:
        if (Shown() != nullptr) {
            const std::uint8_t who = player_;
            asked_ = line.act;   // (before Open: the question's rows differ, and Open puts the cursor on No, stay)
            Open(Page::kQuestion, who);
        }
        return;
    case Act::kVoteKick:
        if (const Player* p = Shown(); p != nullptr && !p->self) {
            Request r;
            r.kind = Request::Kind::kSay;   // (the chat's /votekick: the server counts it and tells everyone)
            r.name = "/votekick " + std::to_string(p->number);
            request_ = std::move(r);
            note_ = "Voted to kick " + p->name + ": the chat says how it goes.";
        }
        return;
    case Act::kNo: Back(); return;
    case Act::kYes: {
        const Player* p = Shown();
        if (p == nullptr) return;
        Request r;
        r.action = {asked_ == Act::kKick ? proto::LobbyActionKind::kick : proto::LobbyActionKind::ban, p->number};
        request_ = std::move(r);
        note_ = (asked_ == Act::kKick ? "Kicking " : "Banning ") + p->name + ".";
        asked_ = Act::kNone;
        Open(Page::kPlayers);
        return;
    }
    case Act::kSay:
        typing_ = true;
        typed_.clear();
        return;
    case Act::kQuick: {
        Request r;
        r.kind = Request::Kind::kSay;
        r.name = CoopI18n::Tr(QuickMessage(quick_));   // (said in the player's language, as typed)
        r.player = to_;
        request_ = std::move(r);
        place_ = {};   // (sending returns to the newest)
        return;
    }
    case Act::kAllow:
    case Act::kDeny: {
        if (lobby_.asking.empty()) return;
        Request r;
        r.kind = line.act == Act::kAllow ? Request::Kind::kAllow : Request::Kind::kDeny;
        r.name = lobby_.asking.front();
        request_ = std::move(r);
        note_ = (line.act == Act::kAllow ? "Letting in " : "Refusing ") + r.name + ".";
        return;
    }
    case Act::kToMultiplayer: {
        Request r;
        r.kind = Request::Kind::kMultiplayer;
        request_ = std::move(r);
        note_ = "Not in a game yet. Host or Join on the Multiplayer tab.";   // (where the tab cannot jump: the window)
        return;
    }
    case Act::kNone: return;
    }
}

bool Tab::Press(Input input) {
    note_.clear();
    if (typing_) {   // (Say something's field: A says it, B stops, Erase deletes; the rest stays in the field)
        switch (input) {
        case Input::kDecide: {
            std::string text;
            for (const std::uint32_t cp : typed_) Utf8(text, cp);
            typing_ = false;
            typed_.clear();
            if (text.find_first_not_of(' ') != std::string::npos) {
                Request r;
                r.kind = Request::Kind::kSay;
                r.name = std::move(text);
                r.player = to_;
                request_ = std::move(r);
            }
            place_ = {};   // (sending returns to the newest)
            return true;
        }
        case Input::kBack:
            typing_ = false;
            typed_.clear();
            place_ = {};   // (B returns to the newest, as sending does: design-menu-ux 3.3)
            return true;
        case Input::kErase:
            if (!typed_.empty()) typed_.pop_back();
            return true;
        default: return true;
        }
    }
    const auto lines = Lines();
    const Line* line = selected_ < lines.size() && Selectable(lines[selected_].row.kind) ? &lines[selected_] : nullptr;
    const auto side = [&](int dir) {
        if (line == nullptr) return;
        if (line->act == Act::kPlayersPage || line->act == Act::kBansPage) {
            Turn(dir);
        } else if (line->act == Act::kQuick) {
            quick_ = std::clamp(quick_ + dir, 0, kQuickMessages - 1);
        } else if (line->act == Act::kTo) {
            StepTo(dir);
        } else if (line->row.kind == RowKind::kToggle) {
            Change(*line, dir);
        }
    };
    switch (input) {
    case Input::kUp: Move(-1); return true;
    case Input::kDown: Move(1); return true;
    case Input::kLeft: side(-1); return true;
    case Input::kRight: side(1); return true;
    case Input::kDecide:
        if (line != nullptr) {
            Decide(*line);
        }
        return true;
    case Input::kBack:
        if (page_ == Page::kTop) {
            return false;
        }
        Back();
        return true;
    case Input::kPaste:
    case Input::kErase: return false;
    }
    return false;
}

bool Tab::Char(std::uint32_t cp) {
    if (!typing_) {
        return false;
    }
    if (cp >= 0x20 && cp != 0x7F && cp < 0x110000 && typed_.size() < proto::kMaxChatChars) {
        typed_.push_back(cp);
    }
    return true;
}

bool Tab::SetTyped(const std::vector<std::uint32_t>& text) {
    if (!typing_) {
        return false;
    }
    typed_.clear();
    for (const std::uint32_t cp : text) {
        Char(cp);
    }
    return true;
}

void Tab::Select(std::size_t row) {
    if (typing_) return;
    const auto lines = Lines();
    if (row < lines.size() && Selectable(lines[row].row.kind) && row != selected_) {
        selected_ = row;
    }
}

void Tab::Click(std::size_t row, int side) {
    if (typing_) return;
    const auto lines = Lines();
    if (row >= lines.size() || !Selectable(lines[row].row.kind)) {
        return;
    }
    Select(row);
    note_.clear();
    const Line& line = lines[row];
    if (line.act == Act::kPlayersPage || line.act == Act::kBansPage) {
        Turn(side < 0 ? -1 : 1);   // (the value's left half: the page before; its right half or the name: after)
    } else if (line.act == Act::kQuick && side != 0) {
        quick_ = std::clamp(quick_ + side, 0, kQuickMessages - 1);
    } else if (line.act == Act::kTo && side != 0) {
        StepTo(side);
    } else if (line.row.kind == RowKind::kToggle && side != 0) {
        Change(line, side);
    } else {
        Decide(line);
    }
}

std::optional<Request> Tab::TakeRequest() {
    return std::exchange(request_, std::nullopt);
}

View Tab::view() const {
    View v;
    const auto lines = Lines();
    for (const auto& l : lines) {
        v.rows.push_back(l.row);
    }
    std::size_t at = selected_;
    if (typing_) {   // (Say something's row: the keyboard's window has one history row more above it)
        for (std::size_t i = 0; i < lines.size(); ++i) {
            if (lines[i].act == Act::kSay) at = i;
        }
    }
    if (at < lines.size() && Selectable(lines[at].row.kind)) {
        v.selected = static_cast<int>(at);
        // (a player's name as it is; the help of such a row is built from words already in the table's language and
        // the name)
        const Line& picked = lines[at];
        v.help_title = picked.row.own_name ? picked.row.name : CoopI18n::Tr(picked.row.name);
        v.help = picked.row.own_name ? picked.help : CoopI18n::Tr(picked.help);
        v.typing = typing_ && picked.act == Act::kSay;
        if (v.typing) v.field = picked.row.value;   // (whole, with no cursor: a "_" at its end was typed)
        if (picked.row.kind == RowKind::kToggle) {
            v.change = CoopI18n::Tr("Off / On");
        } else if (picked.act == Act::kPlayersPage || picked.act == Act::kBansPage) {
            v.change = CoopI18n::Tr("Turn the page");   // (the prompt strip's Left / Right words)
        } else if (picked.act == Act::kQuick) {
            v.change = CoopI18n::Tr("Pick a message");
        }
    } else {
        v.help_title = CoopI18n::Tr("Lobby");
    }
    // (the page's own title over the left column: the top page keeps the tab's name; a player's page is his name)
    switch (page_) {
    case Page::kTop: break;
    case Page::kPlayers: v.title = CoopI18n::Tr("Players"); break;
    case Page::kPlayer:
    case Page::kQuestion:
        if (const Player* p = Shown()) v.title = p->name;
        break;
    case Page::kChat: v.title = CoopI18n::Tr("Chat"); break;
    case Page::kLetIn: v.title = CoopI18n::Tr("Let in"); break;
    case Page::kBans:
    case Page::kBan:
    case Page::kBanQuestion: v.title = CoopI18n::Tr("Banned players"); break;
    case Page::kTurned: v.title = CoopI18n::Tr("Turned away"); break;
    }
    v.gold = note_;
    v.end = page_ == Page::kChat;   // (design-menu-ux 3.3: the window opens the chat at its newest rows)
    v.confirm = CoopI18n::Tr(v.typing ? "Send" : "Choose");
    v.back = BackTaken() ? CoopI18n::Tr("Back") : CoopI18n::Tr("Close");
    return v;
}

Tab Tab::OnTop(std::size_t row) const {
    Tab top = *this;
    top.page_ = Page::kTop;
    top.player_ = 0;
    top.asked_ = Act::kNone;
    top.typing_ = false;
    top.typed_.clear();
    top.note_.clear();
    top.request_.reset();
    top.selected_ = row;
    top.Clamp();
    return top;
}

View Tab::Top(std::size_t row) const {
    return OnTop(row).view();
}

View Tab::Preview(std::size_t row) const {
    return OnTop(0).Child(row);
}

View Tab::Child(std::size_t row) const {
    if (page_ != Page::kTop) {
        return {};
    }
    const auto lines = Lines();
    if (row >= lines.size()) {
        return {};
    }
    const Act act = lines[row].act;
    if (act == Act::kToMultiplayer) {   // (L8: what the sheet shows beside it: the note, in the game's message box)
        View v;
        CoopPauseMenu::Row note;
        note.name = "Not in a game yet";
        note.kind = RowKind::kNote;
        v.rows.push_back(std::move(note));
        v.help_title = CoopI18n::Tr("Lobby");
        return v;
    }
    if (act != Act::kOpenPlayers && act != Act::kOpenChat && act != Act::kOpenLetIn && act != Act::kOpenBans &&
        act != Act::kOpenTurned) {
        return {};
    }
    Tab preview = *this;
    preview.Decide(lines[row]);
    return preview.view();
}

std::vector<CoopPauseMenu::Row> TypingHistory(const View& page, int rows) {
    std::vector<CoopPauseMenu::Row> out;
    if (rows <= 0 || page.selected <= 0 || static_cast<std::size_t>(page.selected) > page.rows.size()) return out;
    const int first = std::max(0, page.selected - rows);
    for (int i = first; i < page.selected; ++i) {
        const CoopPauseMenu::Row& r = page.rows[static_cast<std::size_t>(i)];
        if (r.kind == RowKind::kHeading || r.kind == RowKind::kNote) out.push_back(r);   // (chat rows only)
    }
    return out;
}

std::string DiscordState(bool connected, std::size_t players) {
    if (!connected) {
        return "Solo";
    }
    return players == 1 ? "Co-op: 1 player" : "Co-op: " + std::to_string(players) + " players";
}

namespace {
std::string Clock(std::uint64_t ms) {   // m:ss
    const std::uint64_t s = ms / 1000;
    const std::string sec = std::to_string(s % 60);
    return std::to_string(s / 60) + ":" + (sec.size() < 2 ? "0" : "") + sec;
}
}  // namespace

Waiting WaitingText(int state, const std::string& answer, bool held, std::uint64_t waited_ms, const SeedWork& seed) {
    // (the numbers of hos_coop_host.h's HosCoopState: this file has no C header of the host menu)
    constexpr int kIdle = 0, kJoining = 3, kWaitHost = 4, kConnected = 5, kFailed = 6;   // (1 starting, 2 hosting)
    Waiting w;
    if (state == kIdle || state == kFailed) return w;
    if (held) {   // (design-host-approval-unanswered P2: a clock; the host may be in a cutscene, the wait is 10 min)
        w.line = "The host has not answered yet (" + Clock(waited_ms) + ").";
        w.next = "They may be in a cutscene. Message them, or keep this page open: you get in when they answer.";
        return w;
    }
    const bool joining = state == kJoining || state == kWaitHost || state == kConnected;
    if (!joining) {   // (our own hosting, starting or listening: as before)
        w.line = "Co-op is starting...";
        return w;
    }
    if (seed.hashing) {   // (fix-local-coop-join-wait-0144: the join waits for this game, not for the host)
        w.line = "Getting this game's randomizer seed ready for the join (" + Clock(waited_ms) + ").";
        w.next = seed.making.empty()
            ? "Its mods are checked first. Keep this page open: it joins by itself."
            : "Randomizer: " + seed.making + ". Keep this page open: it joins by itself.";
        return w;
    }
    if (state == kWaitHost || waited_ms >= kNoAnswerMs) {
        w.line = "The host's game has not answered yet.";
        // (each line whole on one line: the table finds it by its text, i18n_test)
        w.next = answer.empty()
            ? "Ask the host to choose Host (Multiplayer tab, or the title screen). Keep this page open: it joins by itself."
            : "Ask the host to choose Host (Multiplayer tab, or the title screen). If they host already, send them this answer code: " + answer;
        return w;
    }
    w.line = state == kConnected ? "Joining the host's game..." : "Looking for the host's game...";
    return w;
}

std::string KnockBanner(const std::vector<std::string>& asking, bool short_form) {
    if (asking.empty()) return {};
    // (in the menu's language, as the other banner lines: the name goes in as it is, never looked up)
    const std::string more =
        asking.size() == 1 ? std::string(" asks to join") : " and " + std::to_string(asking.size() - 1) + " more ask to join";
    return CoopI18n::TrAround("", asking.front(), more + (short_form ? "." : ". Open the menu (-) to answer."));
}

}  // namespace CoopLobbyTab

