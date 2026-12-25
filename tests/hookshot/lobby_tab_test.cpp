// SPDX-License-Identifier: GPL-3.0-or-later
// The Lobby tab (hookshot/src/coop_lobby_tab.*, design-menu-ux 3.1-3.3 G2): the top page's buttons, Players, a
// player's page, what every player may do and what only the host may, the Kick / Ban question, Chat and Let in.
#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "coop_i18n.h"
#include "coop_lobby_tab.h"
#include "coop_menu_nav.h"
#include "coop_pause_tab.h"
#include "coop_tab_layout.h"
#include "coop/protocol/messages.hpp"
#include "coop/protocol/difficulty.hpp"
#include "coop_room_list.h"
#include "coop_text_fit.h"
#include "row_fit.h"

using namespace CoopLobbyTab;
using coop::protocol::LobbyActionKind;
using CoopPauseMenu::RowKind;

namespace {

constexpr std::uint8_t kVoice = coop::protocol::lobby_mute::voice;
constexpr std::uint8_t kChat = coop::protocol::lobby_mute::chat;

Player P(std::uint8_t n, std::string name, bool self = false, bool host = false) {
    Player p;
    p.number = n;
    p.name = std::move(name);
    p.self = self;
    p.host = host;
    p.colour = "blue";
    return p;
}

Lobby Game(bool we_host) {
    Lobby l;
    l.connected = true;
    l.hosting = we_host;
    l.max_players = we_host ? 4 : 0;
    l.players.push_back(P(1, "Link", we_host, true));
    l.players.push_back(P(2, "Saria", !we_host));
    l.players.push_back(P(3, "Mido"));
    return l;
}

int RowOf(const View& v, const std::string& name) {
    for (std::size_t i = 0; i < v.rows.size(); ++i) {
        if (v.rows[i].name == name) return static_cast<int>(i);
    }
    return -1;
}

bool Has(const View& v, const std::string& name) {
    return RowOf(v, name) >= 0;
}

// Selects the row by name (the mouse) and presses Choose.
void Choose(Tab& t, const std::string& name) {
    const int row = RowOf(t.view(), name);
    REQUIRE(row >= 0);
    t.Select(static_cast<std::size_t>(row));
    t.Press(Input::kDecide);
}

}  // namespace


namespace {

// The row's name: the selected one, "" none.
std::string Picked(const View& v) {
    return v.selected >= 0 && static_cast<std::size_t>(v.selected) < v.rows.size() ? v.rows[static_cast<std::size_t>(v.selected)].name : "";
}

std::vector<std::string> Names(const View& v) {
    std::vector<std::string> out;
    for (const auto& r : v.rows) out.push_back(r.name);
    return out;
}

int Actions(const View& v) {
    return static_cast<int>(std::count_if(v.rows.begin(), v.rows.end(), [](const CoopPauseMenu::Row& r) {
        return r.kind == RowKind::kAction || r.kind == RowKind::kChoice || r.kind == RowKind::kToggle;
    }));
}

// Letters, not bytes (the rows are English here).
bool Fits(const CoopPauseMenu::Row& r) {
    return r.own_name || r.kind == RowKind::kNote || r.name.size() <= 24;
}

CoopChatHistory::Msg Said(std::string who, std::string text, std::uint64_t at, std::uint8_t number, bool self = false) {
    CoopChatHistory::Msg m;
    m.speaker = std::move(who);
    m.text = std::move(text);
    m.time = "12:03";
    m.came_ms = at;
    m.self = self;
    m.tint = number;
    return m;
}

void Open(Tab& t, const std::string& button) {
    Choose(t, button);
}

// The top page's Chat button, whatever its count says ("Chat (2 new)").
void OpenChat(Tab& t) {
    t.Select(1);
    t.Press(Input::kDecide);
    REQUIRE(t.page() == Page::kChat);
}

}  // namespace

TEST_CASE("lobby tab P3 (L8): not in a game: the note and one row, Host or join a game, to the Multiplayer tab") {
    Tab t;
    t.Show();
    t.Set(Lobby{});
    View v = t.view();
    REQUIRE(v.rows.size() == 2);
    CHECK(v.rows[0].kind == RowKind::kNote);
    CHECK(v.rows[0].name == "Not in a game yet");
    CHECK(v.rows[1].kind == RowKind::kAction);
    CHECK(v.rows[1].name == "Host or join a game");
    CHECK(v.selected == 1);   // (the cursor on the row: A at once)
    CHECK(v.help == "Not in a game yet. Host or Join on the Multiplayer tab.");
    CHECK_FALSE(t.BackTaken());
    CHECK_FALSE(t.Press(Input::kBack));   // (the game closes the menu)
    CHECK(t.Child(0).rows.empty());
    // (the sheet beside the button: the note alone, which the module puts in the game's message box, NoteLine)
    const View sheet = t.Preview(1);
    REQUIRE(sheet.rows.size() == 1);
    CHECK(sheet.rows[0].kind == RowKind::kNote);
    CHECK(sheet.rows[0].name == "Not in a game yet");
    CHECK(sheet.selected == -1);
    CHECK(t.Top(1).rows[1].name == "Host or join a game");
    // A: the Multiplayer tab is asked for; the page stays the top one (the module jumps the tab)
    CHECK(t.Press(Input::kDecide));
    const auto r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kMultiplayer);
    CHECK(t.page() == Page::kTop);
    CHECK(t.view().gold == "Not in a game yet. Host or Join on the Multiplayer tab.");   // (the window: where to go)
    // a click on the row does the same
    t.Show();
    t.Click(1, 0);
    REQUIRE(t.TakeRequest());
    t.Click(0, 0);   // (the note: nothing)
    CHECK_FALSE(t.TakeRequest());
}

TEST_CASE("lobby tab P3 (L1, L2): Say something with the pad: its letter rows' help, with a keyboard: Enter / Esc, no Quick message") {
    Tab t;
    t.Show();
    t.SetChatRows(5);
    Lobby l = Game(false);
    for (int i = 0; i < 8; ++i) l.chat.push_back(Said("Saria", "line " + std::to_string(i), 1000 + 300000u * i, 2));
    l.chat_seen_ms = 100000000;
    t.Set(l);
    OpenChat(t);
    REQUIRE(t.view().rows.size() == 7);   // (5 history rows + Say something + Quick message)
    t.Press(Input::kDecide);   // (A on Say something: typed with the pad)
    REQUIRE(t.typing());
    CHECK(t.pad_typing());
    View v = t.view();
    CHECK(v.typing);
    CHECK(v.help == "Up/Down a row, Left/Right a letter, A types it. Y deletes, X capitals, + OK, B cancels.");
    REQUIRE(v.rows.size() == 7);
    // the pad's keys keep the last lines above them: the newest last, history rows only
    const std::vector<CoopPauseMenu::Row> two = TypingHistory(v, HistoryAboveKeys(4));
    REQUIRE(two.size() == 2);
    CHECK(two[0].name == "Saria");
    CHECK(two[1].name == "line 7");
    const std::vector<CoopPauseMenu::Row> one = TypingHistory(v, HistoryAboveKeys(5));
    REQUIRE(one.size() == 1);
    CHECK(one[0].name == "line 7");
    CHECK(HistoryAboveKeys(6) == 0);
    CHECK(TypingHistory(v, 0).empty());
    // a keyboard: its words; the history has the Quick message row's place, Say something last with the typed text
    t.SetPadTyping(false);
    CHECK(t.Char('h'));
    CHECK(t.Char('i'));
    v = t.view();
    CHECK(v.typing);
    CHECK(v.help == "Say something (Enter sends, Esc closes)");
    REQUIRE(v.rows.size() == 7);   // (6 history rows + Say something)
    CHECK(v.selected == 6);
    CHECK(v.rows[6].name == "Say something");
    CHECK(v.rows[6].value == "hi");
    CHECK_FALSE(Has(v, "Quick message"));
    CHECK(v.rows[5].name == "line 7");
    t.Press(Input::kDecide);   // (Enter: said)
    const auto r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kSay);
    CHECK(r->name == "hi");
    v = t.view();   // (typing over: the page as it was, the cursor on Say something)
    REQUIRE(v.rows.size() == 7);
    CHECK(Picked(v) == "Say something");
    CHECK(Has(v, "Quick message"));
}

TEST_CASE("lobby tab P3 (L2, B8): the frame: history in slots 1-2 (1 over 5 key rows), the keys under it, the typed text on FOOT") {
    using CoopPauseTab::ListLine;
    for (const int keys : {4, 5}) {
        CAPTURE(keys);
        const int history = HistoryAboveKeys(keys);
        std::vector<ListLine> lines(CoopPauseTab::kMenuMost + 1);
        lines[0] = {"Say something", "on my w"};   // (the module's foot: the field and what is typed)
        for (int h = 0; h < history; ++h) {
            lines[static_cast<std::size_t>(h) + 1] = {"Saria", ""};
            lines[static_cast<std::size_t>(h) + 1].note = true;
        }
        for (int k = 0; k < keys; ++k) lines[static_cast<std::size_t>(history + k) + 1] = {"q w e r t y", ""};
        const CoopPauseTab::FrameMap m = CoopPauseTab::MapLines(lines, false, false, true);
        CHECK(m.look.rows_cut == 0);
        for (int h = 0; h < history; ++h) CHECK(m.pane_line[static_cast<std::size_t>(h)] == h + 1);
        for (int k = 0; k < keys; ++k) CHECK(m.pane_line[static_cast<std::size_t>(history + k)] == history + k + 1);
        CHECK(m.pane_line[CoopTabLayout::kSlots - 1] == 0);   // (FOOT: the typed text)
    }
    // the chat's own letter rows (co-op's menu's letters: digits, three letter rows, a space): 5, so one history line
    CHECK(CoopMenuNav::MakeKeyRows(CoopPauseTab::kMenuTypingLetters).rows.size() == 5);
    CHECK(HistoryAboveKeys(5) == 1);
}

TEST_CASE("lobby tab P3 (L6): a Players press waits for our tabs, never dropped by the menu closing in between") {
    Want w;
    CHECK(w.Take(true, 0) == 0);
    w.Put(1, 1000);
    CHECK(w.Take(false, 1200) == 0);   // (the - menu closed: kept)
    CHECK(w.pending() == 1);
    CHECK(w.Take(true, 5000) == 1);    // (our tab shows again: the Lobby's Players)
    CHECK(w.Take(true, 5001) == 0);    // (once)
    w.Put(2, 10000);
    w.Put(1, 10001);                   // (a newer press replaces it)
    CHECK(w.Take(true, 10002) == 1);
    w.Put(2, 20000);
    CHECK(w.Take(false, 20000 + kWantMs + 1) == 0);   // (too old: gone)
    CHECK(w.Take(true, 20000 + kWantMs + 2) == 0);
}

TEST_CASE("lobby tab G2: the top page: Players (n) and Chat, Let in (n) for the host only while somebody asks") {
    for (const bool host : {false, true}) {
        CAPTURE(host);
        Tab t;
        t.Show();
        Lobby l = Game(host);
        t.Set(l);
        View v = t.view();
        CHECK(Names(v) == std::vector<std::string>{"Players (3)", "Chat"});
        CHECK(Picked(v) == "Players (3)");   // (cursor on button 1)
        CHECK(v.back == "Close");
        l.asking = {"Malon", "Talon"};
        t.Set(l);
        v = t.view();
        if (host) {
            CHECK(Names(v) == std::vector<std::string>{"Players (3)", "Chat", "Let in (2)"});
        } else {
            CHECK(Names(v) == std::vector<std::string>{"Players (3)", "Chat"});   // (a guest is never asked)
        }
        CHECK(Actions(v) <= 5);
        for (const auto& r : v.rows) CHECK(r.kind == RowKind::kAction);
    }
}

TEST_CASE("lobby tab G2: Players: own row first, the player's colour, (you) / (host), the place as the value") {
    Tab t;
    t.Show();
    Lobby l = Game(false);   // (we are Saria, number 2)
    l.players[0].place = "Kokiri Forest";
    l.players[1].place = "Hyrule Field";
    t.Set(l);
    Open(t, "Players (3)");
    CHECK(t.page() == Page::kPlayers);
    View v = t.view();
    CHECK(v.title == "Players");
    REQUIRE(v.rows.size() >= 3);
    CHECK(v.rows[0].name == "Saria (you)");
    CHECK(v.rows[0].value == "Hyrule Field");
    CHECK(v.rows[0].tint == 2);
    CHECK(v.rows[1].name == "Link (host)");
    CHECK(v.rows[1].tint == 1);
    CHECK(v.rows[2].name == "Mido");
    CHECK(Picked(v) == "Saria (you)");
    CHECK(v.back == "Back");
    for (const auto& r : v.rows) CHECK(r.own_name == (r.kind != RowKind::kNote));   // (names as they are)
}

TEST_CASE("lobby tab G2: more than 7 players page by 7 with a Page row, round") {
    Tab t;
    t.Show();
    Lobby l = Game(true);
    for (std::uint8_t n = 4; n <= 9; ++n) l.players.push_back(P(n, "P" + std::to_string(n)));
    l.players.back().place = "Lake Hylia";
    for (auto& p : l.players) p.place = p.place.empty() ? "Kokiri Forest" : p.place;
    t.Set(l);
    Open(t, "Players (9)");
    View v = t.view();
    CHECK(v.rows.size() == 8);
    REQUIRE(Has(v, "Page"));
    CHECK(v.rows[static_cast<std::size_t>(RowOf(v, "Page"))].value == "1 of 2");
    CHECK(v.rows[static_cast<std::size_t>(RowOf(v, "Page"))].kind == RowKind::kChoice);
    t.Turn(1);
    v = t.view();
    CHECK(v.rows[static_cast<std::size_t>(RowOf(v, "Page"))].value == "2 of 2");
    CHECK(Has(v, "P8"));
    CHECK(Has(v, "P9"));
    CHECK_FALSE(Has(v, "Link (you) (host)"));
    t.Turn(1);   // (round)
    CHECK(Has(t.view(), "Link (you) (host)"));
    // Back from the player on page 2 lands on their row on page 2.
    t.Turn(1);
    Choose(t, "P9");
    CHECK(t.page() == Page::kPlayer);
    REQUIRE(t.Press(Input::kBack));
    CHECK(Picked(t.view()) == "P9");
}

TEST_CASE("lobby tab G2: a player's page: Teleport and own mutes for all, the host's rows only for the host") {
    for (const bool host : {false, true}) {
        CAPTURE(host);
        Tab t;
        t.Show();
        t.Set(Game(host));
        Open(t, "Players (3)");
        Choose(t, "Mido");
        CHECK(t.page() == Page::kPlayer);
        CHECK(t.shown_player() == 3);
        View v = t.view();
        CHECK(v.title == "Mido");
        if (host) {
            CHECK(Names(v) == std::vector<std::string>{"Teleport to Mido", "Mute their voice", "Mute their chat",
                                                       "Mute voice for all", "Mute chat for all", "Kick", "Ban"});
        } else {
            CHECK(Names(v) == std::vector<std::string>{"Teleport to Mido", "Mute their voice", "Mute their chat"});
        }
        CHECK(v.rows.size() <= 7);
        CHECK(Picked(v) == "Teleport to Mido");
        for (const auto& r : v.rows) CHECK_FALSE(r.fixed);
        Choose(t, "Teleport to Mido");
        auto r = t.TakeRequest();
        REQUIRE(r);
        CHECK(r->kind == Request::Kind::kTeleport);
        CHECK(r->name == "Mido");
        Choose(t, "Mute their voice");
        r = t.TakeRequest();
        REQUIRE(r);
        CHECK(r->kind == Request::Kind::kOwnMute);
        CHECK(r->player == 3);
        CHECK(r->what == kVoice);
        CHECK(r->on);
        t.Press(Input::kDown);   // (Mute their chat)
        t.Press(Input::kRight);
        r = t.TakeRequest();
        REQUIRE(r);
        CHECK(r->what == kChat);
        if (host) {
            Choose(t, "Mute chat for all");
            r = t.TakeRequest();
            REQUIRE(r);
            CHECK(r->kind == Request::Kind::kServer);
            CHECK(r->action.action == LobbyActionKind::mute_chat);
            CHECK(r->action.target == 3);
        }
    }
}

TEST_CASE("lobby tab G2: our own page: every row dim and its help says why, nothing is asked") {
    Tab t;
    t.Show();
    t.Set(Game(true));
    Open(t, "Players (3)");
    Choose(t, "Link (you) (host)");
    View v = t.view();
    CHECK(v.rows.size() == 7);
    for (const auto& r : v.rows) CHECK(r.fixed);
    CHECK(v.help == "This is you: pick another player to mute them or go to them.");
    for (int i = 0; i < 7; ++i) {
        t.Press(Input::kDecide);
        t.Press(Input::kRight);
        CHECK_FALSE(t.TakeRequest());
        t.Press(Input::kDown);
    }
    CHECK(t.page() == Page::kPlayer);
}

TEST_CASE("lobby tab G2: Kick and Ban ask first: No, stay has the cursor, Yes does it, no timer") {
    for (const bool ban : {false, true}) {
        CAPTURE(ban);
        Tab t;
        t.Show();
        t.Set(Game(true));
        Open(t, "Players (3)");
        Choose(t, "Saria");
        Choose(t, ban ? "Ban" : "Kick");
        CHECK(t.page() == Page::kQuestion);
        CHECK_FALSE(t.TakeRequest());
        View v = t.view();
        const std::size_t notes = ban ? 3 : 2;   // (the notes between the heading and the answers)
        REQUIRE(v.rows.size() == notes + 3);
        CHECK(v.rows[0].kind == RowKind::kHeading);
        CHECK(v.rows[0].name == (ban ? "Ban Saria?" : "Kick Saria?"));
        for (std::size_t i = 1; i <= notes; ++i) CHECK(v.rows[i].kind == RowKind::kNote);
        CHECK(v.rows[notes + 1].name == "No, stay");
        CHECK(v.rows[notes + 2].name == "Yes");
        CHECK(Picked(v) == "No, stay");
        // No, stay: back on the player's page, on the row asked from; nothing asked of the server.
        t.Press(Input::kDecide);
        CHECK(t.page() == Page::kPlayer);
        CHECK(Picked(t.view()) == (ban ? "Ban" : "Kick"));
        CHECK_FALSE(t.TakeRequest());
        // B from the question: the same.
        t.Press(Input::kDecide);
        REQUIRE(t.page() == Page::kQuestion);
        t.Press(Input::kBack);
        CHECK(t.page() == Page::kPlayer);
        // Yes: the server's kick / ban, back on Players.
        t.Press(Input::kDecide);
        Choose(t, "Yes");
        const auto r = t.TakeRequest();
        REQUIRE(r);
        CHECK(r->kind == Request::Kind::kServer);
        CHECK(r->action.action == (ban ? LobbyActionKind::ban : LobbyActionKind::kick));
        CHECK(r->action.target == 2);
        CHECK(t.page() == Page::kPlayers);
        CHECK(t.view().gold == (ban ? "Banning Saria." : "Kicking Saria."));
    }
}

TEST_CASE("lobby tab G2: B is one step back from every depth, then the menu closes") {
    Tab t;
    t.Show();
    Lobby l = Game(true);
    l.asking = {"Malon"};
    t.Set(l);
    // question -> player -> Players -> top -> (closes)
    Open(t, "Players (3)");
    Choose(t, "Mido");
    Choose(t, "Kick");
    REQUIRE(t.page() == Page::kQuestion);
    CHECK(t.BackTaken());
    CHECK(t.Press(Input::kBack));
    CHECK(t.page() == Page::kPlayer);
    CHECK(t.Press(Input::kBack));
    CHECK(t.page() == Page::kPlayers);
    CHECK(Picked(t.view()) == "Mido");
    CHECK(t.Press(Input::kBack));
    CHECK(t.page() == Page::kTop);
    CHECK(Picked(t.view()) == "Players (3)");
    CHECK_FALSE(t.BackTaken());
    CHECK_FALSE(t.Press(Input::kBack));
    // Chat (typing: B stops typing first) and Let in.
    Open(t, "Chat");
    t.Press(Input::kDecide);   // (Say something: typing)
    REQUIRE(t.typing());
    CHECK(t.BackTaken());
    CHECK(t.Press(Input::kBack));
    CHECK_FALSE(t.typing());
    CHECK(t.page() == Page::kChat);
    CHECK(t.Press(Input::kBack));
    CHECK(t.page() == Page::kTop);
    CHECK(Picked(t.view()) == "Chat");
    Open(t, "Let in (1)");
    CHECK(t.page() == Page::kLetIn);
    CHECK(t.Press(Input::kBack));
    CHECK(Picked(t.view()) == "Let in (1)");
}

TEST_CASE("lobby tab G2: Let in: the oldest let in or refused, +N more asks, the page closes when nobody asks") {
    Tab t;
    t.Show();
    Lobby l = Game(true);
    l.asking = {"Malon", "Talon"};
    t.Set(l);
    Open(t, "Let in (2)");
    View v = t.view();
    CHECK(Names(v) == std::vector<std::string>{"Let in Malon", "Refuse Malon", "+1 more asks"});
    CHECK(Picked(v) == "Let in Malon");
    t.Press(Input::kDecide);
    auto r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kAllow);
    CHECK(r->name == "Malon");
    l.asking = {"Talon"};
    t.Set(l);
    Choose(t, "Refuse Talon");
    r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kDeny);
    CHECK(r->name == "Talon");
    l.asking.clear();
    t.Set(l);
    CHECK(t.page() == Page::kTop);
    CHECK(Names(t.view()) == std::vector<std::string>{"Players (3)", "Chat"});
}

TEST_CASE("lobby tab G2: a page whose player left closes to its parent, leaving the game goes to the top") {
    Tab t;
    t.Show();
    Lobby l = Game(true);
    t.Set(l);
    Open(t, "Players (3)");
    Choose(t, "Mido");
    Choose(t, "Ban");
    REQUIRE(t.page() == Page::kQuestion);
    l.players.pop_back();   // (Mido left)
    t.Set(l);
    CHECK(t.page() == Page::kPlayers);
    CHECK(t.shown_player() == 0);
    Choose(t, "Saria");
    t.Set(Lobby{});   // (out of the game)
    CHECK(t.page() == Page::kTop);
    CHECK(t.view().rows.size() == 2);   // (P3, L8: the note and Host or join a game)
    t.Set(l);   // (back in: the top page, button 1)
    CHECK(t.page() == Page::kTop);
    CHECK(Picked(t.view()) == "Players (2)");
}

TEST_CASE("lobby tab G2: Chat: empty note, Say something and Quick message, cursor on Say something") {
    Tab t;
    t.Show();
    t.Set(Game(false));
    CHECK_FALSE(t.view().end);   // (design-menu-ux 3.4.3: only the chat opens at its end)
    Open(t, "Chat");
    View v = t.view();
    CHECK(v.end);                // (the v4 window's `end`: open at the newest rows)
    CHECK(Names(v) == std::vector<std::string>{"No messages yet. Say hi!", "Say something", "Quick message"});
    CHECK(v.rows[0].kind == RowKind::kNote);
    CHECK(Picked(v) == "Say something");
    CHECK(v.rows[2].kind == RowKind::kChoice);
    CHECK(v.rows[2].value == "Hi!");
    CHECK_FALSE(v.rows[2].left);
    CHECK(v.rows[2].right);
    // Quick message: Right picks Follow me!, A says it.
    t.Press(Input::kDown);
    t.Press(Input::kRight);
    CHECK(t.view().rows[2].value == "Follow me!");
    t.Press(Input::kDecide);
    auto r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kSay);
    CHECK(r->name == "Follow me!");
    for (int i = 0; i < 5; ++i) t.Press(Input::kRight);   // (stops at the end)
    CHECK(t.view().rows[2].value == "Thanks!");
    CHECK_FALSE(t.view().rows[2].right);
    // Say something: A types, the text shows as the value, A says it; an empty line says nothing.
    t.Press(Input::kUp);
    t.Press(Input::kDecide);
    REQUIRE(t.typing());
    CHECK(t.view().typing);
    CHECK(t.view().confirm == "Send");
    for (const char c : std::string("hey")) CHECK(t.Char(static_cast<unsigned char>(c)));
    t.Press(Input::kErase);
    CHECK(t.Char('y'));
    CHECK(t.view().rows[1].value == "hey");
    t.Press(Input::kDecide);
    r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kSay);
    CHECK(r->name == "hey");
    CHECK_FALSE(t.typing());
    t.Press(Input::kDecide);
    CHECK(t.SetTyped({'h', 0x00E9}));   // (the window's text field: whole; UTF-8 out)
    t.Press(Input::kDecide);
    r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->name == "h\xC3\xA9");
    t.Press(Input::kDecide);
    t.Press(Input::kDecide);   // (nothing typed: nothing said)
    CHECK_FALSE(t.TakeRequest());
    CHECK_FALSE(t.Char('x'));   // (not typing)
}

TEST_CASE("lobby tab G2: Chat rows: a name row (HEADING, time value, colour), text NOTEs, the New row, (n new)") {
    Tab t;
    t.Show();
    Lobby l = Game(false);
    l.chat = {Said("Link", "hi", 1000, 1), Said("You", "hello", 2000, 2, true), Said("Mido", "yo", 9000, 3)};
    l.chat_seen_ms = 5000;   // (Mido's line came since the chat was last seen)
    t.Set(l);
    CHECK(Names(t.view())[1] == "Chat (1 new)");
    OpenChat(t);
    View v = t.view();
    const std::vector<std::string> want{"Link", "hi", "You", "hello", "New", "Mido", "yo", "Say something", "Quick message"};
    CHECK(Names(v) == want);
    CHECK(v.rows[0].kind == RowKind::kHeading);
    CHECK(v.rows[0].value == "12:03");
    CHECK(v.rows[0].tint == 1);
    CHECK(v.rows[1].kind == RowKind::kNote);
    CHECK(v.rows[4].tint == CoopMenuTint::kGold);
    CHECK(Picked(v) == "Say something");
    // The New row stays while the page is up, even when the seen mark moves on.
    l.chat_seen_ms = 9000;
    t.Set(l);
    CHECK(Has(t.view(), "New"));
    // Leaving the page: what it showed is seen.
    t.Press(Input::kBack);
    const auto r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kSeen);
    CHECK(r->ms == 9000);
    CHECK(Names(t.view())[1] == "Chat");
}

TEST_CASE("lobby tab G2: the native chat window: bottom-anchored rows, Up reads older, ZL / ZR a view, stops at both ends") {
    Tab t;
    t.Show();
    t.SetChatRows(3);
    Lobby l = Game(false);
    for (int i = 0; i < 6; ++i) l.chat.push_back(Said("Link", "line " + std::to_string(i), 1000 + 300000u * i, 1));
    l.chat_seen_ms = 10000000;   // (all seen: no New row)
    t.Set(l);
    OpenChat(t);
    View v = t.view();
    REQUIRE(v.rows.size() == 5);   // (3 history rows + the 2 entry rows)
    CHECK(v.rows[1].name == "Link");
    CHECK(v.rows[2].name == "line 5");
    t.Press(Input::kUp);   // (one row older; the cursor stays on Say something)
    v = t.view();
    CHECK(v.rows[2].name == "Link");
    CHECK(Picked(v) == "Say something");
    t.Turn(-1);   // (ZL: a view older)
    CHECK(t.view().rows[2].name == "line 3");
    for (int i = 0; i < 20; ++i) t.Turn(-1);   // (stops at the oldest)
    CHECK(t.view().rows[0].name == "Link");
    CHECK(t.view().rows[1].name == "line 0");
    CHECK(t.view().help.empty() == false);
    t.Press(Input::kDown);   // (one row newer while read back)
    CHECK(Picked(t.view()) == "Say something");
    for (int i = 0; i < 20; ++i) t.Turn(1);   // (stops at the newest)
    CHECK(t.view().rows[2].name == "line 5");
    t.Press(Input::kDown);   // (at the newest Down goes to Quick message)
    CHECK(Picked(t.view()) == "Quick message");
}

TEST_CASE("lobby tab G2: B while typing returns the chat to the newest, leaving the game from Chat marks it seen") {
    Tab t;
    t.Show();
    t.SetChatRows(3);
    Lobby l = Game(false);
    for (int i = 0; i < 6; ++i) l.chat.push_back(Said("Link", "line " + std::to_string(i), 1000 + 300000u * i, 1));
    l.chat_seen_ms = 10000000;
    t.Set(l);
    OpenChat(t);
    t.Turn(-1);
    REQUIRE(t.view().rows[2].name != "line 5");   // (read back)
    t.Press(Input::kDecide);   // (Say something: typing)
    REQUIRE(t.typing());
    CHECK(t.Char('x'));
    t.Press(Input::kErase);
    CHECK(t.view().rows[3].value.empty());
    t.Press(Input::kBack);   // (stops typing, nothing said, back to the newest)
    CHECK_FALSE(t.typing());
    CHECK_FALSE(t.TakeRequest());
    CHECK(t.view().rows[2].name == "line 5");
    t.Set(Lobby{});   // (out of the game with the Chat page up)
    CHECK(t.page() == Page::kTop);
    const auto r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kSeen);
    CHECK(r->ms == l.chat.back().came_ms);
}

TEST_CASE("lobby tab G2: Players tells its state by notes at the top, the cursor on the own row") {
    Tab t;
    t.Show();
    Lobby l = Game(false);
    l.race = true;
    t.Set(l);
    Open(t, "Players (3)");
    const View v = t.view();
    REQUIRE(v.rows.size() == 7);
    CHECK(v.rows[0].name == "Load your file to play:");
    CHECK(v.rows[1].name == "the others see you once you do.");
    CHECK(v.rows[2].name == "Race mode: everyone plays their own world.");
    CHECK(v.rows[3].name == "Nothing of it is shared.");
    CHECK(Picked(v) == "Saria (you)");
}

TEST_CASE("lobby tab G2: Child(row) equals the page entered from that top row") {
    Tab t;
    t.Show();
    Lobby l = Game(true);
    l.asking = {"Malon"};
    l.chat = {Said("Link", "hi", 1000, 1)};
    t.Set(l);
    const View top = t.view();
    for (std::size_t row = 0; row < top.rows.size(); ++row) {
        CAPTURE(row);
        const View child = t.Child(row);
        Tab entered = t;
        entered.Select(row);
        entered.Press(Input::kDecide);
        CHECK(Names(child) == Names(entered.view()));
        CHECK(child.selected == entered.view().selected);
        CHECK_FALSE(child.rows.empty());
    }
    CHECK(t.page() == Page::kTop);   // (the preview opens nothing)
    CHECK_FALSE(t.TakeRequest());
    CHECK(t.Child(99).rows.empty());
    Open(t, "Players (3)");
    CHECK(t.Child(0).rows.empty());   // (only the top page has children)
}

TEST_CASE("lobby tab G3b: Top(row) and Preview(row) show the top page and its child from any page, changing nothing") {
    Tab t;
    t.Show();
    Lobby l = Game(true);
    l.asking = {"Malon"};
    l.chat = {Said("Link", "hi", 1000, 1)};
    t.Set(l);
    const View top = t.view();
    REQUIRE(top.rows.size() == 3);   // Players (3), Chat, Let in (1)
    std::vector<View> children;
    for (std::size_t row = 0; row < top.rows.size(); ++row) children.push_back(t.Child(row));
    for (std::size_t row = 0; row < top.rows.size(); ++row) {
        CAPTURE(row);
        Tab picked = t;
        picked.Select(row);
        const View want = picked.view();
        CHECK(Names(t.Top(row)) == Names(want));
        CHECK(t.Top(row).selected == want.selected);
        CHECK(t.Top(row).help == want.help);
        CHECK(Names(t.Preview(row)) == Names(children[row]));
    }
    // From a player's page (Players > Saria): the top page and its children are the same, nothing is entered or asked.
    Open(t, "Players (3)");
    t.Select(1);
    t.Press(Input::kDecide);
    REQUIRE(t.page() == Page::kPlayer);
    const View deep = t.view();
    for (std::size_t row = 0; row < top.rows.size(); ++row) {
        CAPTURE(row);
        CHECK(Names(t.Top(row)) == Names(top));
        CHECK(t.Top(row).back == "Close");   // (the top page's own Back)
        CHECK(Names(t.Preview(row)) == Names(children[row]));
        CHECK_FALSE(t.Preview(row).rows.empty());
    }
    CHECK(t.page() == Page::kPlayer);
    CHECK(Names(t.view()) == Names(deep));
    CHECK_FALSE(t.TakeRequest());
    CHECK(t.Preview(99).rows.empty());
}

TEST_CASE("lobby tab G2: every English row fits 24 letters, no page over 7 rows except the lists") {
    Tab t;
    t.Show();
    Lobby l = Game(true);
    l.asking = {"Malon", "Talon"};
    t.Set(l);
    const auto check = [&](const char* where, bool list) {
        CAPTURE(where);
        const View v = t.view();
        for (const auto& r : v.rows) {
            CAPTURE(r.name);
            CHECK(Fits(r));
        }
        if (!list) CHECK(v.rows.size() <= 7);
    };
    check("top", false);
    Open(t, "Players (3)");
    check("players", true);
    Choose(t, "Saria");
    check("player", false);
    Choose(t, "Kick");
    check("question", false);
    t.Press(Input::kBack);
    t.Press(Input::kBack);
    t.Press(Input::kBack);
    Open(t, "Chat");
    check("chat", true);
    t.Press(Input::kBack);
    Open(t, "Let in (2)");
    check("let in", false);
}

TEST_CASE("lobby tab: row 415: a race session says so on Players, the usual session does not") {
    Tab t;
    t.Show();
    Lobby l = Game(false);
    l.race = true;
    t.Set(l);
    Open(t, "Players (3)");
    CHECK(Has(t.view(), "Race mode: everyone plays their own world."));
    l.race = false;
    t.Set(l);
    CHECK_FALSE(Has(t.view(), "Race mode: everyone plays their own world."));
}

TEST_CASE("lobby tab: in the session before a file is loaded, Players has a line to load one") {
    for (const bool host : {false, true}) {
        Tab t;
        t.Show();
        Lobby l = Game(host);
        t.Set(l);
        Open(t, "Players (3)");
        CHECK(Has(t.view(), "Load your file to play:"));
        for (auto& p : l.players) {
            if (p.self) p.place = "Kokiri Forest";
        }
        t.Set(l);
        CHECK_FALSE(Has(t.view(), "Load your file to play:"));
    }
}

TEST_CASE("lobby tab: co-op started but not in the session yet says so, not 'not in a game'") {
    Tab t;
    t.Show();
    Lobby l;
    l.waiting = "Co-op is starting...";
    t.Set(l);
    View v = t.view();
    REQUIRE(v.rows.size() == 3);
    CHECK(v.rows[0].name == "Co-op is starting...");
    CHECK_FALSE(Has(v, "Not in a game yet"));
    CHECK_FALSE(Has(v, "Host or join a game"));
    l.waiting = "Your friend's game turned this one away: the session is full.";
    t.Set(l);
    CHECK(t.view().rows[0].name == l.waiting);
    CHECK(t.view().rows[1].name == "Once this game is in the session,");
    CHECK(t.view().rows[2].name == "the players show here.");
    l.waiting_next = "Ask the host to choose Host (Multiplayer tab, or the title screen). Keep this page open: it joins "
                     "by itself.";
    t.Set(l);
    CHECK(t.view().rows[1].name == l.waiting_next);
}

TEST_CASE("lobby tab: a join with no host to answer says so, not 'Co-op is starting...' forever (row 208)") {
    // (hos_coop_host.h: 0 idle, 1 starting, 2 hosting, 3 joining, 4 waiting for the host, 5 connected, 6 failed)
    CHECK(WaitingText(0, "", false, 0) == Waiting{});
    CHECK(WaitingText(6, "", false, 99999) == Waiting{});
    // Our own hosting: as before.
    CHECK(WaitingText(1, "", false, 0).line == "Co-op is starting...");
    CHECK(WaitingText(2, "", false, kNoAnswerMs * 3).line == "Co-op is starting...");
    CHECK(WaitingText(2, "", false, 0).next.empty());
    // Joining: first looking, then (no session after kNoAnswerMs) the host has not answered: Host first.
    CHECK(WaitingText(3, "", false, 0).line == "Looking for the host's game...");
    CHECK(WaitingText(5, "", false, kNoAnswerMs - 1).line == "Joining the host's game...");
    for (const int state : {3, 5}) {
        const Waiting w = WaitingText(state, "", false, kNoAnswerMs);
        CHECK(w.line == "The host's game has not answered yet.");
        CHECK(w.next ==
              "Ask the host to choose Host (Multiplayer tab, or the title screen). Keep this page open: it joins by itself.");
    }
    // The host's PC did not answer directly: at once, with the ANSWER CODE.
    const Waiting answer = WaitingText(4, "ANSWER-1234", false, 0);
    CHECK(answer.line == "The host's game has not answered yet.");
    CHECK(answer.next == "Ask the host to choose Host (Multiplayer tab, or the title screen). If they host already, "
                         "send them this answer code: ANSWER-1234");
    // Held by the host's approval (approve_joins): the host has to let us in, whatever the state and time.
    for (const int state : {3, 4, 5}) {
        const Waiting held = WaitingText(state, "ANSWER-1234", true, kNoAnswerMs * 2);
        CHECK(held.line == "The host has not answered yet (0:20).");
        CHECK(held.next == "They may be in a cutscene. Message them, or keep this page open: you get in when they answer.");
    }
    // design-host-approval-unanswered P2: the clock runs in m:ss for the whole 10 min wait.
    CHECK(WaitingText(3, "", true, 0).line == "The host has not answered yet (0:00).");
    CHECK(WaitingText(3, "", true, 65999).line == "The host has not answered yet (1:05).");
    CHECK(WaitingText(3, "", true, 600000).line == "The host has not answered yet (10:00).");
    CHECK(WaitingText(0, "", true, 5000) == Waiting{});   // (co-op off: nothing, held or not)
}

TEST_CASE("lobby tab: a join that waits for this game's own seed says so, never 'the host has not answered' (fix-local-coop-join-wait-0144)") {
    // Wolf: local co-op's game 2 sat on "Joining the host's game..." while HELLO waited for its mods' hashes and its
    // randomizer made a seed (about a minute).
    SeedWork hashing;
    hashing.hashing = true;
    for (const int state : {3, 4, 5}) {
        const Waiting w = WaitingText(state, "ANSWER-1234", false, kNoAnswerMs * 7, hashing);
        CHECK(w.line == "Getting this game's randomizer seed ready for the join (1:10).");
        CHECK(w.next == "Its mods are checked first. Keep this page open: it joins by itself.");
    }
    SeedWork making = hashing;
    making.making = "seed JUJUL3RS (settings OOTRR1-AMAQABABA...) is made again for the other mods' size tables (the co-op "
                    "puppets') (about a minute)";
    const Waiting m = WaitingText(3, "", false, 5000, making);
    CHECK(m.line == "Getting this game's randomizer seed ready for the join (0:05).");
    CHECK(m.next == "Randomizer: " + making.making + ". Keep this page open: it joins by itself.");
    // A seed made while the join is out already (hashed): the usual lines; our hosting and the host's approval as before.
    SeedWork made_only;
    made_only.making = making.making;
    CHECK(WaitingText(5, "", false, 0, made_only).line == "Joining the host's game...");
    CHECK(WaitingText(2, "", false, 0, hashing).line == "Co-op is starting...");
    CHECK(WaitingText(3, "", true, 0, hashing).line == "The host has not answered yet (0:00).");
    CHECK(WaitingText(0, "", false, 0, hashing) == Waiting{});
}

TEST_CASE("Lobby tab: the host's held knock line names the oldest asker, then how many more") {
    CHECK(KnockBanner({}).empty());   // (Solo, a guest, nobody asking: no held line)
    CHECK(KnockBanner({}, true).empty());
    CHECK(KnockBanner({"Saria"}) == "Saria asks to join. Open the menu (-) to answer.");
    CHECK(KnockBanner({"Saria", "Mido"}) == "Saria and 1 more ask to join. Open the menu (-) to answer.");
    CHECK(KnockBanner({"Saria", "Mido", "Fado"}) == "Saria and 2 more ask to join. Open the menu (-) to answer.");
    CHECK(KnockBanner({"Saria"}, true) == "Saria asks to join.");
    CHECK(KnockBanner({"Saria", "Mido"}, true) == "Saria and 1 more ask to join.");
}

TEST_CASE("Lobby tab: the knock line and the held join's clock read in a Chinese game, the names as they are") {
    CoopI18n::ForceLanguage("zh-Hans");
    CHECK(KnockBanner({"Saria"}) == "Saria 申请加入。打开菜单（-）来回应。");
    CHECK(KnockBanner({"Saria"}, true) == "Saria 申请加入。");
    CHECK(KnockBanner({"Link and 5 more", "Mido", "Fado"}) == "Link and 5 more 和另外 2 人申请加入。打开菜单（-）来回应。");
    CHECK(KnockBanner({"Saria", "Mido"}, true) == "Saria 和另外 1 人申请加入。");
    const Waiting held = WaitingText(3, "", true, 65999);   // (the tab's note rows go through Tr when drawn)
    CHECK(CoopI18n::Tr(held.line) == "房主还没有回应（1:05）。");
    CHECK(CoopI18n::Tr(held.next) == "房主可能正在过场中。给房主发消息，或保持此页打开：房主回应后你就会进入。");
    CoopI18n::ForceLanguage("zh-Hant");
    CHECK(KnockBanner({"Saria"}) == "Saria 申請加入。打開選單（-）來回應。");
    CHECK(CoopI18n::Tr(held.line) == "房主還沒有回應（1:05）。");
    CoopI18n::ForceLanguage(nullptr);
    CHECK(KnockBanner({"Saria"}) == "Saria asks to join. Open the menu (-) to answer.");
}

TEST_CASE("Lobby tab: the Discord status line is Solo with co-op idle and the count in a session") {
    CHECK(DiscordState(false, 0) == "Solo");
    CHECK(DiscordState(false, 3) == "Solo");   // still starting: not in the session yet
    CHECK(DiscordState(true, 1) == "Co-op: 1 player");
    CHECK(DiscordState(true, 3) == "Co-op: 3 players");
    // The patch's checks (host/discord_rpc.c valid_text): 2 to 127 bytes, no control character.
    for (const std::string& s : {DiscordState(false, 0), DiscordState(true, 1), DiscordState(true, 255)}) {
        CHECK(s.size() >= 2);
        CHECK(s.size() <= 127);
    }
}

TEST_CASE("public games: only a room with a proof that checks is the official game, first and marked") {
    using CoopRoomList::Proof;
    using CoopRoomList::Room;
    namespace proto = coop::protocol;
    // A test key (RFC 8032's), given to Order in place of the kits' built-in one.
    const proto::OfficialSeed seed =
        *proto::official_seed_from_text("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60");
    const proto::OfficialPublicKey key = proto::official_public_key(seed);
    const std::uint64_t now = 1'795'000'000;
    const auto room = [](const char* name, bool pub) {
        Room r;
        r.room = name;
        r.is_public = pub;
        r.protocol = proto::kProtocolVersion;
        return r;
    };
    const std::string kits = proto::official_relay_name("159.54.182.85", 27530);
    const std::string other_relay = proto::official_relay_name("203.0.113.9", 27530);
    const proto::OfficialProof good =
        proto::official_sign(seed, kits, "squadala", proto::public_listing_version(), now - 5);
    std::vector<Room> rooms{room("kokiri", false), room("forest-4821", true), room("squadala", true), room("zora", true)};
    CoopRoomList::Order(rooms, {Proof{"squadala", good}}, now, kits, kits, key);
    REQUIRE(rooms.size() == 4);
    CHECK(rooms[0].room == "squadala");
    CHECK(rooms[0].official);
    CHECK(rooms[1].room == "forest-4821");   // (then public games, in the relay's order)
    CHECK(rooms[2].room == "zora");
    CHECK(rooms[3].room == "kokiri");
    CHECK_FALSE(rooms[1].official);
    // No proof (an old relay, or someone who took the name): an ordinary public game, in the relay's order.
    std::vector<Room> plain{room("forest-4821", true), room("squadala", true)};
    CoopRoomList::Order(plain, {}, now, kits, kits, key);
    CHECK(plain[0].room == "forest-4821");
    CHECK_FALSE(plain[1].official);
    // The proof given for another room, a stale (replayed) one, one of another key, or a private room: not official.
    CHECK_FALSE(CoopRoomList::Proven(room("forest-4821", true), {Proof{"forest-4821", good}}, now, kits, kits, key));
    CHECK_FALSE(CoopRoomList::Proven(room("squadala", true), {Proof{"squadala", good}},
                                     now + proto::kOfficialProofMaxAgeS + 60, kits, kits, key));
    CHECK_FALSE(CoopRoomList::Proven(room("squadala", true), {Proof{"squadala", good}}, now, kits, kits));   // (built-in key)
    // The same fresh proof passed on through another relay (listed there with our proofs): never official, whether
    // that relay is the player's own setting or not.
    CHECK_FALSE(CoopRoomList::Proven(room("squadala", true), {Proof{"squadala", good}}, now, other_relay, kits, key));
    CHECK_FALSE(CoopRoomList::Proven(room("squadala", true), {Proof{"squadala", good}}, now, other_relay,
                                     other_relay, key));
    CHECK_FALSE(CoopRoomList::Proven(room("squadala", true), {Proof{"squadala", good}}, now, "", "", key));
    CHECK_FALSE(CoopRoomList::Proven(room("squadala", false), {Proof{"squadala", good}}, now, kits, kits, key));
    // A room of another version: its listing's version is in the proof.
    Room older = room("squadala", true);
    older.protocol = proto::kProtocolVersion - 1;
    CHECK_FALSE(CoopRoomList::Proven(older, {Proof{"squadala", good}}, now, kits, kits, key));
    // The lobby's difficulty is in the listed version too: the proof the host signed with it checks, read back
    // through FromListing; another difficulty than the one signed does not.
    proto::DifficultyChoice hard;
    hard.auto_scale = false;
    hard.preset = proto::DifficultyPreset::hard;
    const std::uint16_t listed = proto::with_listed_difficulty(proto::public_listing_version(), hard);
    const proto::OfficialProof signed_hard = proto::official_sign(seed, kits, "squadala", listed, now - 5);
    Room heard = CoopRoomList::FromListing("squadala", "Squadala", 3, 16, listed);
    CHECK(heard.protocol == proto::kProtocolVersion);
    CHECK(heard.is_public);
    CHECK(heard.difficulty == static_cast<int>(proto::ListedDifficulty::hard));
    CHECK(CoopRoomList::Proven(heard, {Proof{"squadala", signed_hard}}, now, kits, kits, key));
    heard.difficulty = static_cast<int>(proto::ListedDifficulty::easy);
    CHECK_FALSE(CoopRoomList::Proven(heard, {Proof{"squadala", signed_hard}}, now, kits, kits, key));
}

// The owner (2026-11-25): the lobby's difficulty, picked as it was made, shows in the game lists (the Lobby, Find a
// game and co-op's menu all use DetailText) before anyone joins; an older host's listing says none.
TEST_CASE("room list: a listing's difficulty is read from its version and shown on the room's line") {
    namespace proto = coop::protocol;
    proto::DifficultyChoice custom;
    custom.auto_scale = false;
    custom.preset = proto::DifficultyPreset::custom;
    const auto hard_room = CoopRoomList::FromListing(
        "kokiri", "Saria", 2, 4,
        proto::with_listed_difficulty(proto::kProtocolVersion, {false, proto::DifficultyPreset::hard, {}}));
    CHECK_FALSE(hard_room.is_public);
    CHECK(hard_room.protocol == proto::kProtocolVersion);
    CHECK(hard_room.not_scaled);
    CHECK(CoopRoomList::DetailText(hard_room, proto::kProtocolVersion) ==
          "Needs the host's password, Players 2/4, Hard (not scaled)");
    // A Hard that scales with players says only its name.
    const auto scaled_hard = CoopRoomList::FromListing(
        "kokiri", "Saria", 2, 4,
        proto::with_listed_difficulty(proto::kProtocolVersion, {true, proto::DifficultyPreset::hard, {}}));
    CHECK_FALSE(scaled_hard.not_scaled);
    CHECK(CoopRoomList::DetailText(scaled_hard, proto::kProtocolVersion) == "Needs the host's password, Players 2/4, Hard");
    CHECK(CoopRoomList::Joinable(hard_room, proto::kProtocolVersion));
    const auto auto_room = CoopRoomList::FromListing("zora", "Ruto", 1, 4,
                                                     proto::with_listed_difficulty(proto::public_listing_version(), {}));
    CHECK(CoopRoomList::DetailText(auto_room, proto::kProtocolVersion) == "Public game, Players 1/4, Automatic");
    const auto custom_room =
        CoopRoomList::FromListing("lake", "Ruto", 1, 4, proto::with_listed_difficulty(proto::kProtocolVersion, custom));
    CHECK(CoopRoomList::DetailText(custom_room, proto::kProtocolVersion).find(", Custom") != std::string::npos);
    // A randomizer room (row 281): the difficulty, then the seed; another tag as it came.
    auto seeded = hard_room;
    seeded.tag = "Randomizer KOKIRI (keysanity)";
    CHECK(CoopRoomList::DetailText(seeded, proto::kProtocolVersion) ==
          "Needs the host's password, Players 2/4, Hard (not scaled), Randomizer KOKIRI (keysanity)");
    seeded.tag = "Other world";
    CHECK(CoopRoomList::DetailText(seeded, proto::kProtocolVersion) ==
          "Needs the host's password, Players 2/4, Hard (not scaled), Other world");
    // An older host (0.11.12: no bits) says none; a code past custom (a later kit's) is none too.
    const auto older = CoopRoomList::FromListing("goron", "Darunia", 1, 4, proto::kProtocolVersion);
    CHECK(older.difficulty == 0);
    CHECK(CoopRoomList::DetailText(older, proto::kProtocolVersion) == "Needs the host's password, Players 1/4");
    // (A304: another version's row says who has to update, short enough for the row's value)
    CHECK(CoopRoomList::DetailText(older, proto::kProtocolVersion + 1) == "The host needs to update");
    CHECK(CoopRoomList::DetailText(older, proto::kProtocolVersion - 1) == "You need to update");
    const auto later = CoopRoomList::FromListing("gerudo", "Nabooru", 1, 4, proto::kProtocolVersion | 0x0700);
    CHECK(later.difficulty == 0);
    CHECK(later.protocol == proto::kProtocolVersion);
}

TEST_CASE("public games: each room's tag (row 281, its randomizer seed) by its name in any case, none for the rest") {
    using CoopRoomList::Room;
    using CoopRoomList::Tag;
    std::vector<Room> rooms(3);
    rooms[0].room = "Forest-Gang";
    rooms[1].room = "kokiri";
    rooms[2].room = "zora";
    rooms[2].tag = "Randomizer OLD";   // (a tag from an earlier ask: replaced or dropped each time)
    CoopRoomList::ApplyTags(rooms, {Tag{"forest-gang", "Randomizer N2BTEYKM (keysanity)"}, Tag{"nobody", "Randomizer X"}});
    CHECK(rooms[0].tag == "Randomizer N2BTEYKM (keysanity)");
    CHECK(rooms[1].tag.empty());
    CHECK(rooms[2].tag.empty());
    CoopRoomList::ApplyTags(rooms, {});   // (a relay before 0.12.0: no tags)
    CHECK(rooms[0].tag.empty());
}


// design-chat-global-private-0143 P3 -------------------------------------------------------------------------------

TEST_CASE("lobby tab P3: Chat's To row: Everyone, then each player a private line can go to, round, sends to them") {
    Tab t;
    t.Show();
    Lobby l = Game(false);
    t.Set(l);
    Open(t, "Chat");
    CHECK_FALSE(Has(t.view(), "To"));   // (nobody to write to: no row, the page as before)
    l.whisper_targets = {2, 3};
    t.Set(l);
    View v = t.view();
    REQUIRE(Has(v, "To"));
    CHECK(RowOf(v, "To") == RowOf(v, "Say something") + 1);   // (under Say something: the typing history stays above)
    CHECK(v.rows[RowOf(v, "To")].value == "Everyone");
    CHECK(v.rows[RowOf(v, "To")].kind == RowKind::kChoice);
    t.Select(static_cast<std::size_t>(RowOf(v, "To")));
    t.Press(Input::kRight);
    CHECK(t.view().rows[RowOf(t.view(), "To")].value == "Saria");
    CHECK(t.view().rows[RowOf(t.view(), "To")].own_value);
    t.Press(Input::kDecide);   // (A steps on, as Right)
    CHECK(t.view().rows[RowOf(t.view(), "To")].value == "Mido");
    t.Press(Input::kRight);
    CHECK(t.view().rows[RowOf(t.view(), "To")].value == "Everyone");   // (round)
    t.Press(Input::kLeft);
    CHECK(t.view().rows[RowOf(t.view(), "To")].value == "Mido");
    // A quick message goes to Mido.
    t.Select(static_cast<std::size_t>(RowOf(t.view(), "Quick message")));
    t.Press(Input::kDecide);
    auto r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kSay);
    CHECK(r->player == 3);
    // Typed: the same.
    t.Select(static_cast<std::size_t>(RowOf(t.view(), "Say something")));
    t.Press(Input::kDecide);
    REQUIRE(t.typing());
    for (const char c : std::string("yo")) t.Char(static_cast<unsigned char>(c));
    t.Press(Input::kDecide);
    r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->name == "yo");
    CHECK(r->player == 3);
    // Mido leaves: to everyone again.
    l.whisper_targets = {2};
    t.Set(l);
    CHECK(t.to() == 0);
    CHECK(t.view().rows[RowOf(t.view(), "To")].value == "Everyone");
}

TEST_CASE("lobby tab P3: the To row takes one history row of the native list, so the page still fits") {
    Tab t;
    t.Show();
    t.SetChatRows(3);
    Lobby l = Game(false);
    for (int i = 0; i < 6; ++i) l.chat.push_back(Said("Link", "line " + std::to_string(i), 1000 + 300000u * i, 1));
    l.chat_seen_ms = 10000000;   // (all seen: no New row)
    t.Set(l);
    OpenChat(t);
    REQUIRE(t.view().rows.size() == 5);   // (3 history rows + the 2 entry rows)
    l.whisper_targets = {2};
    t.Set(l);
    View v = t.view();
    CHECK(v.rows.size() == 5);   // (2 history rows + Say something, To, Quick message)
    CHECK(v.rows[1].name == "line 5");
    CHECK(Picked(v) == "Say something");
    t.Press(Input::kUp);   // (one row older, in the smaller window)
    CHECK(t.view().rows[1].name == "Link");
}

// ---------------------------------------------------------------------------------------------------------------
// design-perma-ban-0144 Phase 3: Banned players (Unban), Turned away (Let in anyway), the official game's admin id.
namespace {

using coop::protocol::BanRowKind;
using coop::protocol::BanWhy;
using coop::protocol::LobbyBanOp;
using coop::protocol::LobbyBanRow;
namespace ban_row = coop::protocol::ban_row;

constexpr std::int32_t kDec17 = 20804;   // 2026-12-17

LobbyBanRow BanRowOf(BanRowKind kind, std::uint16_t number, std::string name, std::string other = {},
                     BanWhy why = BanWhy::none, std::uint8_t flags = 0) {
    LobbyBanRow r;
    r.kind = kind;
    r.number = number;
    r.day = kDec17;
    r.why = why;
    r.ids = kind == BanRowKind::ban ? 3 : 1;
    r.flags = flags;
    r.name = std::move(name);
    r.other = std::move(other);
    return r;
}

// The host's game with a list of `total` bans ("Pest1" ...), the server's window from `first` (16 rows, as it sends).
Lobby Banned(int total, int first = 0, bool host = true) {
    Lobby l = Game(host);
    l.bans.received = l.bans.rules = true;
    l.bans.admin = !host;
    l.bans.total = total;
    l.bans.first = first;
    for (int i = first; i < total && i < first + 16; ++i) {
        l.bans.rows.push_back(BanRowOf(BanRowKind::ban, static_cast<std::uint16_t>(i + 1), "Pest" + std::to_string(i + 1)));
    }
    return l;
}

}  // namespace

TEST_CASE("lobby tab P3: Banned players shows only when the server says the list is ours, never to a guest") {
    for (const bool host : {false, true}) {
        CAPTURE(host);
        Tab t;
        t.Show();
        Lobby l = Game(host);
        t.Set(l);
        CHECK(Names(t.view()) == std::vector<std::string>{"Players (3)", "Chat"});   // (nothing sent: no page)
        l.bans.received = true;   // (the server said: not ours, a hand-over host's or a guest's)
        t.Set(l);
        CHECK(Names(t.view()) == std::vector<std::string>{"Players (3)", "Chat"});
    }
    Tab t;
    t.Show();
    Lobby l = Banned(2);
    t.Set(l);
    CHECK(Names(t.view()) == std::vector<std::string>{"Players (3)", "Chat", "Banned players (2)"});
    l.bans.rows.push_back(BanRowOf(BanRowKind::turned_away, 4, "Mido", "Pest1", BanWhy::same_pc, ban_row::can_let_in));
    t.Set(l);
    CHECK(Names(t.view()) == std::vector<std::string>{"Players (3)", "Chat", "Banned players (2)", "Turned away (1)"});
    CHECK(Actions(t.view()) <= 5);
}

TEST_CASE("lobby tab P3: the list: names and days, a long name cut, 0 bans, Back to its button") {
    Tab t;
    t.Show();
    t.Set(Banned(0));
    Open(t, "Banned players (0)");
    CHECK(t.page() == Page::kBans);
    auto r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kBans);
    CHECK(r->ban.op == LobbyBanOp::show);
    CHECK(r->ban.number == 0);
    View v = t.view();
    REQUIRE(v.rows.size() == 3);
    for (const auto& row : v.rows) CHECK(row.kind == RowKind::kNote);
    CHECK(t.Press(Input::kBack));
    CHECK(t.page() == Page::kTop);
    CHECK(Picked(t.view()) == "Banned players (0)");

    Lobby l = Banned(2);
    l.bans.rows[1].name = "A name of thirty-two characters!";
    l.bans.rows.push_back(BanRowOf(BanRowKind::let_in, 3, "Malon"));
    l.bans.total = 3;
    t.Set(l);
    Open(t, "Banned players (3)");
    v = t.view();
    REQUIRE(v.rows.size() == 3);
    CHECK(v.rows[0].name == "Pest1");
    CHECK(v.rows[0].value == "2026-12-17");
    CHECK(v.rows[1].name == CoopTextFit::Fit("A name of thirty-two characters!", kBanNameLetters));   // (its page: whole)
    CHECK(v.rows[1].name.rfind("A name of", 0) == 0);
    CHECK(v.rows[1].name.size() <= kBanNameLetters);
    CHECK(v.rows[2].name == "Malon");
    CHECK(v.rows[2].value == "let in 2026-12-17");
    for (const auto& row : v.rows) CHECK(row.own_name);   // (a player's name is never looked up in the table)
    CHECK(Picked(v) == "Pest1");
    CHECK(v.help.find("Banned on 2026-12-17") == 0);
}

TEST_CASE("lobby tab P3: 60 and more bans page by seven, each turn asks the server for its window") {
    Tab t;
    t.Show();
    t.Set(Banned(65));
    Open(t, "Banned players (65)");
    t.TakeRequest();
    View v = t.view();
    REQUIRE(v.rows.size() == 8);   // (7 names + the page row)
    CHECK(v.rows[7].name == "Page");
    CHECK(v.rows[7].value == "1 of 10");
    t.Turn(1);   // (ZR)
    auto r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->ban.op == LobbyBanOp::show);
    CHECK(r->ban.number == 7);
    v = t.view();
    CHECK(v.rows[0].name == "Pest8");   // (the window from 0 holds rows 1 to 16: shown at once)
    t.Turn(-1);
    t.Turn(-1);   // (round: the last page)
    r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->ban.number == 63);
    v = t.view();
    REQUIRE_FALSE(v.rows.empty());
    CHECK(v.rows[0].kind == RowKind::kNote);   // (not in the window yet: it says so)
    t.Set(Banned(65, 63));
    v = t.view();
    CHECK(Names(v) == std::vector<std::string>{"Pest64", "Pest65", "Page"});
    CHECK(v.rows[2].value == "10 of 10");
    // The page row: Right turns, a click on its left half turns back.
    t.Select(2);
    t.Press(Input::kRight);
    r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->ban.number == 0);
    t.Set(Banned(65, 0));
    v = t.view();
    const int page_row = RowOf(v, "Page");
    REQUIRE(page_row >= 0);
    t.Click(static_cast<std::size_t>(page_row), -1);
    r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->ban.number == 63);
}

TEST_CASE("lobby tab P3: Unban asks first: No keeps it, Yes sends it by number and name, a gone row closes its page") {
    Tab t;
    t.Show();
    Lobby l = Banned(2);
    l.bans.rows[0].name = "A name of thirty-two characters!";
    t.Set(l);
    Open(t, "Banned players (2)");
    t.TakeRequest();
    t.Click(0, 0);   // (the mouse)
    REQUIRE(t.page() == Page::kBan);
    View v = t.view();
    CHECK(v.rows[0].kind == RowKind::kHeading);
    CHECK(v.rows[0].name == "A name of thirty-two characters!");   // (whole here)
    CHECK(Picked(v) == "Unban");
    t.Press(Input::kDecide);
    REQUIRE(t.page() == Page::kBanQuestion);
    CHECK(Picked(t.view()) == "No, keep it");
    t.Press(Input::kDecide);
    CHECK(t.page() == Page::kBan);
    CHECK(Picked(t.view()) == "Unban");
    CHECK_FALSE(t.TakeRequest());
    t.Press(Input::kDecide);
    Choose(t, "Yes");
    auto r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kBans);
    CHECK(r->ban.op == LobbyBanOp::unban);
    CHECK(r->ban.number == 1);
    CHECK(r->ban.name == "A name of thirty-two characters!");
    CHECK(t.page() == Page::kBans);
    // The list changed meanwhile (the console lifted it): its page closes to the list.
    Open(t, "Pest2");
    REQUIRE(t.page() == Page::kBan);
    t.Set(Banned(1));   // (Pest1 only now)
    CHECK(t.page() == Page::kBans);
    // No longer ours: the page goes.
    Lobby gone = Game(true);
    t.Set(gone);
    CHECK(t.page() == Page::kTop);
}

TEST_CASE("lobby tab P3: Turned away: why by names, Let in anyway asks first, an old game's row is dim") {
    Tab t;
    t.Show();
    Lobby l = Banned(1);
    l.bans.rows.push_back(BanRowOf(BanRowKind::turned_away, 7, "Mido", "Pest1", BanWhy::same_pc, ban_row::can_let_in));
    l.bans.rows.push_back(BanRowOf(BanRowKind::turned_away, 8, "Old", "Pest1", BanWhy::same_network, 0));
    t.Set(l);
    Open(t, "Turned away (2)");
    REQUIRE(t.page() == Page::kTurned);
    View v = t.view();
    REQUIRE(v.rows.size() == 4);
    CHECK(v.rows[0].kind == RowKind::kNote);
    CHECK(v.rows[1].kind == RowKind::kNote);
    CHECK(v.rows[2].name == "Old");   // (the newest first)
    CHECK(v.rows[2].value == "same network as Pest1");
    CHECK(v.rows[2].fixed);
    CHECK(v.rows[3].name == "Mido");
    CHECK(v.rows[3].value == "same PC as Pest1");
    t.Select(2);
    t.Press(Input::kDecide);
    CHECK(t.page() == Page::kTurned);   // (dim: nothing)
    CHECK_FALSE(t.TakeRequest());
    Choose(t, "Mido");
    REQUIRE(t.page() == Page::kBanQuestion);
    CHECK(t.view().rows[0].name == "Let Mido in?");
    Choose(t, "Yes");
    auto r = t.TakeRequest();
    REQUIRE(r);
    CHECK(r->ban.op == LobbyBanOp::let_in);
    CHECK(r->ban.number == 7);
    CHECK(r->ban.name == "Mido");
}

TEST_CASE("lobby tab: every Lobby question opens on its safe answer: after another question, a refresh, a double press") {
    // Kick, Ban and Kick again right after each other: the one asked before never shapes the next one's rows.
    {
        Tab t;
        t.Show();
        t.Set(Game(true));
        Open(t, "Players (3)");
        Choose(t, "Saria");
        for (const char* q : {"Kick", "Ban", "Kick"}) {
            CAPTURE(q);
            Choose(t, q);
            REQUIRE(t.page() == Page::kQuestion);
            CHECK(Picked(t.view()) == "No, stay");
            t.Set(Game(true));   // (the list refreshed while it is open)
            REQUIRE(t.page() == Page::kQuestion);
            CHECK(Picked(t.view()) == "No, stay");
            t.Press(Input::kDecide);   // (the second press of a double press)
            CHECK(t.page() == Page::kPlayer);
            CHECK(Picked(t.view()) == q);
            CHECK_FALSE(t.TakeRequest());
        }
    }
    // Unban and Take back Let in anyway: No, keep it, also after a refresh; a double press changes nothing.
    for (const BanRowKind kind : {BanRowKind::ban, BanRowKind::let_in}) {
        CAPTURE(static_cast<int>(kind));
        Tab t;
        t.Show();
        Lobby l = Banned(1);
        l.bans.rows[0].kind = kind;
        t.Set(l);
        Open(t, "Banned players (1)");
        t.TakeRequest();
        Choose(t, "Pest1");
        REQUIRE(t.page() == Page::kBan);
        const std::string act = kind == BanRowKind::ban ? "Unban" : "Take back Let in anyway";
        CHECK(Picked(t.view()) == act);
        t.Press(Input::kDecide);
        REQUIRE(t.page() == Page::kBanQuestion);
        CHECK(Picked(t.view()) == "No, keep it");
        t.Set(l);
        REQUIRE(t.page() == Page::kBanQuestion);
        CHECK(Picked(t.view()) == "No, keep it");
        t.Press(Input::kDecide);
        CHECK(t.page() == Page::kBan);
        CHECK(Picked(t.view()) == act);
        const auto r = t.TakeRequest();
        CHECK((!r || r->kind != Request::Kind::kBans || r->ban.op == LobbyBanOp::show));
    }
    // Let in anyway (a turned-away row asks at once): No, keep it, also after a refresh; a double press lets nobody in.
    {
        Tab t;
        t.Show();
        Lobby l = Banned(1);
        l.bans.rows.push_back(BanRowOf(BanRowKind::turned_away, 7, "Mido", "Pest1", BanWhy::same_pc, ban_row::can_let_in));
        t.Set(l);
        Open(t, "Turned away (1)");
        REQUIRE(t.page() == Page::kTurned);
        Choose(t, "Mido");
        REQUIRE(t.page() == Page::kBanQuestion);
        CHECK(Picked(t.view()) == "No, keep it");
        t.Set(l);
        REQUIRE(t.page() == Page::kBanQuestion);
        CHECK(Picked(t.view()) == "No, keep it");
        t.Press(Input::kDecide);
        CHECK(t.page() == Page::kTurned);
        CHECK(Picked(t.view()) == "Mido");
        const auto r = t.TakeRequest();
        CHECK((!r || r->kind != Request::Kind::kBans || r->ban.op == LobbyBanOp::show));
    }
}

TEST_CASE("lobby tab P3: an admin id (the official game) has Kick and Ban on a player's page and the list") {
    Tab t;
    t.Show();
    t.Set(Banned(1, 0, false));   // (not hosting: an admin)
    CHECK(Has(t.view(), "Banned players (1)"));
    Open(t, "Players (3)");
    Choose(t, "Mido");
    CHECK(Has(t.view(), "Kick"));
    CHECK(Has(t.view(), "Ban"));
    Tab guest;
    guest.Show();
    guest.Set(Game(false));
    Open(guest, "Players (3)");
    Choose(guest, "Mido");
    CHECK_FALSE(Has(guest.view(), "Kick"));
    CHECK_FALSE(Has(guest.view(), "Ban"));
}

TEST_CASE("lobby tab P3: the day a row shows") {
    CHECK(DayText(kDec17) == "2026-12-17");
    CHECK(DayText(0).empty());
    CHECK(DayText(20454) == "2026-01-01");
    CHECK(DayText(11016) == "2000-02-29");
}

// fix-ban-page-text-cut-0144: a note or heading row is cut at kNoteRowLetters (MenuLines' FitTo(kListLineChars)), after
// it is put in the player's language: every row of these pages, in every language we ship, shows whole.
namespace {
void RowsFit(const View& v, const char* where) {
    CAPTURE(where);
    for (const CoopI18n::Lang* lang : {static_cast<const CoopI18n::Lang*>(nullptr), CoopI18n::ForCode("zh-Hans"),
                                       CoopI18n::ForCode("zh-Hant")}) {
        for (const auto& r : v.rows) {
            if (r.kind != RowKind::kNote && r.kind != RowKind::kHeading) continue;
            const std::string shown = r.own_name || lang == nullptr ? r.name : CoopI18n::Tr(lang, r.name);
            CAPTURE(shown);
            CHECK(CoopTextFit::Fit(shown, kNoteRowLetters) == shown);
        }
    }
    CHECK(v.rows.size() <= 8);   // (7 rows, a list's page row)
}
}  // namespace

TEST_CASE("lobby tab: no row of any page is cut, with the longest names") {
    for (const bool host : {true, false}) {
        Lobby l = Game(host);
        for (auto& p : l.players) p.name = "Sixteen-letters" + std::to_string(p.number);
        Tab t;
        t.Show();
        t.Set(l);
        const View first = t.view();
        RowFit::NothingCut(first, "Lobby");
        for (const auto& r : first.rows) {
            if (r.kind == RowKind::kNote || r.kind == RowKind::kHeading) continue;
            if (r.name.rfind("Players", 0) != 0 && r.name.rfind("Chat", 0) != 0) continue;
            Tab in;
            in.Show();
            in.Set(l);
            Open(in, r.name.c_str());
            RowFit::NothingCut(in.view(), r.name);
            if (r.name.rfind("Players", 0) == 0) {
                Choose(in, l.players.back().name.c_str());
                RowFit::NothingCut(in.view(), "a player");
            }
        }
    }
}

TEST_CASE("lobby tab: every note and heading of the ban, unban and turned-away pages fits its row, in every language") {
    CHECK(kNoteRowLetters == CoopPauseTab::kListLineChars);
    REQUIRE(CoopI18n::ForCode("zh-Hans") != nullptr);
    REQUIRE(CoopI18n::ForCode("zh-Hant") != nullptr);
    const std::string long_name = "A name of thirty-two characters!";
    {   // Nobody banned.
        Tab t;
        t.Show();
        t.Set(Banned(0));
        Open(t, "Banned players (0)");
        RowsFit(t.view(), "no bans");
        CHECK(Names(t.view()) == std::vector<std::string>{"Nobody is banned.", "To ban a player, pick them on Players.",
                                                          "A ban keeps them out under any name."});
    }
    {   // Kick and Ban ask: the whole question shows before Yes.
        Tab t;
        t.Show();
        t.Set(Game(true));
        Open(t, "Players (3)");
        Choose(t, "Mido");
        Choose(t, "Kick");
        RowsFit(t.view(), "kick question");
        t.Press(Input::kBack);
        Choose(t, "Ban");
        const View v = t.view();
        RowsFit(v, "ban question");
        // (no kept list here, bans.rules off: a next host's or an older server's ban lasts this session only)
        CHECK(Names(v) == std::vector<std::string>{"Ban Mido?", "They leave the game now.",
                                                   "They cannot join again under any name", "while this game lasts.",
                                                   "No, stay", "Yes"});
        CHECK(v.selected == 4);   // (the cursor on No, stay)
    }
    {   // The host's game that rules the kept list: the ban lasts until it is unbanned.
        Tab t;
        t.Show();
        Lobby l = Game(true);
        l.bans.received = l.bans.rules = true;
        t.Set(l);
        Open(t, "Players (3)");
        Choose(t, "Mido");
        Choose(t, "Ban");
        const View v = t.view();
        RowsFit(v, "ban question, kept list");
        CHECK(Names(v) == std::vector<std::string>{"Ban Mido?", "They leave the game now.",
                                                   "They cannot join again under any name", "until you unban them.",
                                                   "No, stay", "Yes"});
    }
    {   // A ban's page, its Unban question; a let-in's page and its question; the list's own rows.
        Tab t;
        t.Show();
        Lobby l = Banned(1);
        l.bans.rows[0].name = long_name;
        l.bans.rows.push_back(BanRowOf(BanRowKind::let_in, 2, long_name));
        l.bans.total = 2;
        t.Set(l);
        Open(t, "Banned players (2)");
        t.TakeRequest();
        RowsFit(t.view(), "list");
        t.Click(0, 0);
        REQUIRE(t.page() == Page::kBan);
        RowsFit(t.view(), "ban page");
        Choose(t, "Unban");
        REQUIRE(t.page() == Page::kBanQuestion);
        RowsFit(t.view(), "unban question");
        t.Press(Input::kBack);
        t.Press(Input::kBack);
        t.Click(1, 0);
        REQUIRE(t.page() == Page::kBan);
        RowsFit(t.view(), "let-in page");
        Choose(t, "Take back Let in anyway");
        REQUIRE(t.page() == Page::kBanQuestion);
        RowsFit(t.view(), "take back question");
        CHECK(t.view().rows[0].name == "Ban " + long_name + " again?");
    }
    {   // Turned away: the page and Let in anyway, every why with a long banned name.
        for (const BanWhy why : {BanWhy::same_player, BanWhy::same_pc, BanWhy::same_steam, BanWhy::same_key,
                                 BanWhy::same_network, BanWhy::same_old_key, BanWhy::pc_seen_with}) {
            CAPTURE(static_cast<int>(why));
            Tab t;
            t.Show();
            Lobby l = Banned(1);
            l.bans.rows.push_back(BanRowOf(BanRowKind::turned_away, 7, long_name, long_name, why, ban_row::can_let_in));
            t.Set(l);
            Open(t, "Turned away (1)");
            REQUIRE(t.page() == Page::kTurned);
            RowsFit(t.view(), "turned away");
            Choose(t, long_name);
            REQUIRE(t.page() == Page::kBanQuestion);
            const View v = t.view();
            RowsFit(v, "let in question");
            CHECK(v.rows.size() <= 7);
            // (the banned player's name whole: on the why's row, or on its own row when both do not fit)
            CHECK(std::any_of(v.rows.begin(), v.rows.end(), [&](const CoopPauseMenu::Row& r) {
                return r.name.size() >= long_name.size() + 1 &&
                       r.name.compare(r.name.size() - long_name.size() - 1, std::string::npos, long_name + ".") == 0;
            }));
        }
    }
    {   // The older notes of the tab: Players before a file is loaded and in a race, the wait for the session.
        Tab t;
        t.Show();
        Lobby l = Game(false);
        l.race = true;
        t.Set(l);
        Open(t, "Players (3)");
        RowsFit(t.view(), "players");
        Tab w;
        w.Show();
        Lobby wl;
        wl.waiting = "Co-op is starting...";
        w.Set(wl);
        RowsFit(w.view(), "waiting");
    }
}
