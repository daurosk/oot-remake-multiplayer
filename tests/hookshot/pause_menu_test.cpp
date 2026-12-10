// SPDX-License-Identifier: GPL-3.0-or-later
// The Multiplayer tab of Hookshot's pause menu (hookshot/src/coop_pause_menu.h): its pages, what a press asks the
// module to do, and what Hookshot is given to draw.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

#include "coop/protocol/join_password.hpp"
#include "coop_colors.h"
#include "coop_difficulty.h"
#include "coop_pause_menu.h"
#include "hos_coop_menu.h"

using namespace CoopPauseMenu;
using State = Session::State;

namespace {

std::vector<std::string> Names(const Menu& m) {
    std::vector<std::string> out;
    for (const auto& r : m.view().rows) {
        out.push_back(r.name);
    }
    return out;
}

std::string Selected(const Menu& m) {
    const View v = m.view();
    return v.selected >= 0 ? v.rows[static_cast<std::size_t>(v.selected)].name : std::string();
}

std::string SelectedValue(const Menu& m) {
    const View v = m.view();
    return v.selected >= 0 ? v.rows[static_cast<std::size_t>(v.selected)].value : std::string();
}

bool IsSettingsPage(Page p) {
    switch (p) {
    case Page::kSettings: case Page::kSetYou: case Page::kSetVoice: case Page::kSetControls: case Page::kSetMap:
    case Page::kSetHosting: case Page::kSetGame: case Page::kRules: case Page::kDownButNotOut: case Page::kSharedItems:
    case Page::kDifficulty: case Page::kCustomDifficulty: case Page::kGameModes:
        return true;
    default:
        return false;
    }
}

bool Has(const Menu& m, const std::string& name);

// design-menu-ux 3.1: Settings is six group pages and the game's rules are their own page (Host / Your game > Game
// rules): a row asked for on Settings is found on the group page that holds it.
void SelectRow(Menu& m, const std::string& name) {
    if (!Has(m, name) && IsSettingsPage(m.page())) {
        for (const Page p : {Page::kSetYou, Page::kSetVoice, Page::kSetControls, Page::kSetMap, Page::kSetHosting,
                             Page::kSetGame, Page::kRules, Page::kDownButNotOut, Page::kSharedItems, Page::kDifficulty,
                             Page::kGameModes}) {
            m.Open(p);
            if (Has(m, name)) break;
        }
    }
    for (int i = 0; i < 40 && Selected(m) != name; ++i) {
        m.Press(Input::kDown);
    }
    REQUIRE(Selected(m) == name);
}

bool Has(const Menu& m, const std::string& name) {
    const auto names = Names(m);
    return std::find(names.begin(), names.end(), name) != names.end();
}

int Index(const Menu& m, const std::string& name) {
    const auto names = Names(m);
    const auto it = std::find(names.begin(), names.end(), name);
    return it == names.end() ? -1 : static_cast<int>(it - names.begin());
}

Session Hosting(int players, std::string code = "ABCDE-FGHJK") {
    Session s;
    s.state = State::kHosting;
    s.hosting = true;
    s.players = players;
    s.code = std::move(code);
    s.code_done = true;
    return s;
}

Session Joined() {
    Session s;
    s.state = State::kJoined;
    s.hosting = false;
    s.players = 2;
    s.lines = {"Connected! Choose your file and play."};
    return s;
}

}  // namespace

TEST_CASE("pause tab: the row kinds are hos_coop_menu.h's numbers") {
    CHECK(static_cast<int>(RowKind::kAction) == HOS_COOP_MENU_ACTION);
    CHECK(static_cast<int>(RowKind::kChoice) == HOS_COOP_MENU_CHOICE);
    CHECK(static_cast<int>(RowKind::kToggle) == HOS_COOP_MENU_TOGGLE);
    CHECK(static_cast<int>(RowKind::kHeading) == HOS_COOP_MENU_HEADING);
    CHECK(static_cast<int>(RowKind::kNote) == HOS_COOP_MENU_NOTE);
}

TEST_CASE("pause tab: the first page is Host, Join, Local co-op, Customize Link and Settings, Back there closes the menu") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    CHECK(m.page() == Page::kMain);
    CHECK(Names(m) == std::vector<std::string>{"Host a game", "Join a game", "Local co-op", "Customize Link", "Settings"});
    CHECK(Selected(m) == "Host a game");
    m.Press(Input::kUp);   // round the ends
    CHECK(Selected(m) == "Settings");
    m.Press(Input::kDown);
    CHECK(Selected(m) == "Host a game");
    const View v = m.view();
    CHECK(v.help_title == "Multiplayer");
    CHECK(v.confirm == "Open");
    CHECK(v.back == "Close");
    CHECK_FALSE(m.BackTaken());   // (Hookshot's menu is answered from it at once: coop_menu_handoff.h)
    CHECK_FALSE(m.Press(Input::kBack));   // nothing to go back to: Hookshot closes the menu
    CHECK_FALSE(m.TakeRequest().has_value());
}

TEST_CASE("pause tab: owner8: a local co-op host makes no invite code: no Copy invite code row stuck at Starting...") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Press(Input::kDecide);   // Host a game
    m.Press(Input::kDecide);   // Start hosting
    REQUIRE(m.TakeRequest().has_value());
    Session online = Hosting(2, "");   // (an invite round still running: its row waits)
    online.code_done = false;
    m.SetSession(online);
    CHECK(Names(m).front() == "Copy invite code");
    CHECK(m.view().rows[0].value == "Starting...");
    Session local = Hosting(2, "");    // (local co-op: 127.0.0.1 only, no invite round: coop_pause.cpp no_code)
    local.no_code = true;
    m.SetSession(local);
    CHECK(Names(m) == std::vector<std::string>{"Players", "Who can join", "Game rules", "Connection", "Stop hosting"});
    for (const auto& row : m.view().rows) CHECK(row.value != "Starting...");
}

TEST_CASE("pause tab: Host a game opens its page, Start hosting hosts, then Your game has Copy invite code first") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Press(Input::kDecide);   // Host a game: its page (design-menu-ux 3.1), nothing started yet
    CHECK(m.page() == Page::kHost);
    CHECK_FALSE(m.TakeRequest().has_value());
    CHECK(Names(m) == std::vector<std::string>{"Start hosting", "Who can join", "Players", "Approve joins", "Game rules"});
    CHECK(Selected(m) == "Start hosting");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kHost);
    Session starting;
    starting.state = State::kStarting;
    starting.hosting = true;
    m.SetSession(starting);
    CHECK(m.view().rows[0].kind == RowKind::kNote);   // "Starting..." first, the rows under it
    m.SetSession(Hosting(1));
    CHECK(Names(m) == std::vector<std::string>{"Copy invite code", "Players", "Who can join", "Game rules", "Connection",
                                               "Stop hosting"});
    CHECK(Selected(m) == "Copy invite code");
    CHECK(m.view().rows[0].value == "ABCDE-FGHJK");
    CHECK(m.view().rows[1].value == "1 of 4");
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kCopyInvite);
    // Players opens the Lobby tab (the module shows it)
    SelectRow(m, "Players");
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kOpenLobby);
    // Connection: the advanced rows, B back to Your game on the Connection row
    SelectRow(m, "Connection");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kConnection);
    CHECK(Has(m, "Port"));
    CHECK(Has(m, "Paste answer code"));
    SelectRow(m, "Copy address: network");
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kCopyLan);
    SelectRow(m, "Copy address: VPN");
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kCopyVpn);
    SelectRow(m, "Paste answer code");
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kPasteAnswer);
    CHECK(m.Press(Input::kBack));
    CHECK(Selected(m) == "Connection");
    // Stop hosting asks first, No under the cursor; B is No
    SelectRow(m, "Stop hosting");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kQuestion);
    CHECK(Names(m) == std::vector<std::string>{"Stop hosting?", "Everyone in your game is sent back to their own game.",
                                               "No, stay", "Yes"});
    CHECK(m.view().rows[0].kind == RowKind::kHeading);
    CHECK(m.view().rows[1].kind == RowKind::kNote);
    CHECK(Selected(m) == "No, stay");
    CHECK_FALSE(m.TakeRequest().has_value());
    m.Press(Input::kBack);
    CHECK(m.page() != Page::kQuestion);
    CHECK(Selected(m) == "Stop hosting");
    CHECK_FALSE(m.TakeRequest().has_value());
    m.Press(Input::kDecide);
    m.Press(Input::kDecide);   // No, stay
    CHECK(Selected(m) == "Stop hosting");
    CHECK_FALSE(m.TakeRequest().has_value());
    m.Press(Input::kDecide);
    m.Press(Input::kDown);
    CHECK(Selected(m) == "Yes");
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kLeave);
    CHECK(m.page() == Page::kMain);
    // while hosting the first page shows Your game and Invite a friend in rows 1 and 2
    m.SetSession(Hosting(3));
    CHECK(Names(m) == std::vector<std::string>{"Your game", "Invite a friend", "Local co-op", "Customize Link", "Settings"});
    CHECK(m.view().rows[0].value == "Hosting");
}

TEST_CASE("pause tab: the host's player count goes round 2 to 16 and is saved") {
    Menu m;
    CoopTitleMenu::Options o;
    o.max_players = 4;
    m.Show(o);
    m.Open(Page::kHost);   // (its page: Start hosting hosts)
    CHECK_FALSE(m.TakeRequest().has_value());
    m.SetSession(Session{});   // (it did not start: the Start row and the count)
    SelectRow(m, "Players");
    m.Press(Input::kLeft);
    m.Press(Input::kLeft);
    CHECK(m.options().max_players == 2);
    m.Press(Input::kLeft);
    CHECK(m.options().max_players == 16);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kRight);
    CHECK(m.options().max_players == 2);
}

TEST_CASE("pause tab: Host page: Friends with the code is the default, Anyone (public list) offers a ready room name, "
          "is remembered, and while hosting public no row holds an address") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kHost);
    CHECK_FALSE(m.TakeRequest().has_value());
    SelectRow(m, "Who can join");
    CHECK(SelectedValue(m) == "Friends with the code");
    m.Press(Input::kRight);
    CHECK(m.options().public_game);
    CHECK(SelectedValue(m) == "Anyone (public list)");
    CHECK_FALSE(m.options().relay_room.empty());   // a ready name, as forest-4821
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    CHECK(Names(m) == std::vector<std::string>{"Start hosting", "Who can join", "Room name", "Players", "Approve joins",
                                               "Game rules"});
    Session s = Hosting(1, "");
    s.public_game = true;
    m.SetSession(s);
    // Invite a friend while hosting public: the code only, no address row
    m.Open(Page::kInvite);
    CHECK_FALSE(Has(m, "Copy network address"));
    // Switched back while hosting public: it says plainly it applies at the next Host.
    m.Open(Page::kWhoCanJoin);   // (Your game > Who can join)
    SelectRow(m, "Who can join");
    m.Press(Input::kLeft);
    CHECK_FALSE(m.options().public_game);
    CHECK(m.view().help.find("next Host") != std::string::npos);
}

TEST_CASE("pause tab: Join: a room name or an address, its port and the password, then Join (no friend's code)") {
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    SelectRow(m, "Join a game");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kJoin);
    // design-menu-ux 3.1: Paste code and join first, Type a room or address, the games found, List options
    CHECK(Names(m) == std::vector<std::string>{"Paste code and join", "Type a room or address", "Asking the relay...", "List options"});
    CHECK(Selected(m) == "Paste code and join");
    CHECK(m.view().rows[1].value == "Type");
    CHECK(m.view().rows[2].kind == RowKind::kNote);
    CHECK_FALSE(Has(m, "Join"));   // (Port, Password and Join once a room or address is in)
    const auto type = [&](const std::string& row, const std::string& text) {
        SelectRow(m, row);
        m.Press(Input::kDecide);
        REQUIRE(m.typing());
        CHECK(m.BackTaken());   // (Back ends the typing)
        for (const char c : text) m.Char(static_cast<unsigned char>(c));
        m.Press(Input::kDecide);
    };
    // A bare name (a room, or a PC on the home network): as typed; Join tries it as a PC first, then as a room
    // (CoopPause, CoopTitleMenu::BareJoinName)
    type("Type a room or address", "forest-gang");
    type("Password", "kokiri");
    CHECK(m.join_text() == "forest-gang kokiri");
    CHECK(m.view().rows[2].value == "27510");
    CHECK(m.view().rows[3].value == "******");
    SelectRow(m, "Join");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kJoin);
    CHECK(r->text == "forest-gang kokiri");
    // An address: directly, with the password
    Menu d;
    d.Show(CoopTitleMenu::Options{});
    d.Open(Page::kJoin);
    SelectRow(d, "Type a room or address");
    d.Press(Input::kDecide);
    for (const char c : std::string("192.168.1.20")) d.Char(static_cast<unsigned char>(c));
    d.Press(Input::kDecide);
    SelectRow(d, "Password");
    d.Press(Input::kDecide);
    for (const char c : std::string("kokiri")) d.Char(static_cast<unsigned char>(c));
    d.Press(Input::kDecide);
    CHECK(d.join_text().rfind("192.168.1.20", 0) == 0);
    CHECK(d.join_text().find("kokiri") != std::string::npos);
    CHECK(d.join_text().find('@') == std::string::npos);
}

TEST_CASE("pause tab: Join: A on Room or address pastes an invite code or an address line (a pad has no Ctrl+V)") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kJoin);
    SelectRow(m, "Type a room or address");
    m.Press(Input::kDecide);
    CHECK(m.typing());
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kPaste);   // (the module reads the clipboard and hands it to Paste)
    m.Paste("ABCDE-FGHJK-LMNPQ-RSTUV-WXYZ2-34567\n");
    CHECK_FALSE(m.typing());
    CHECK(m.join_text() == "ABCDE-FGHJK-LMNPQ-RSTUV-WXYZ2-34567");
    CHECK(Selected(m) == "Join");
    CHECK(m.view().rows[1].value == "ABCDE-FG...Z2-34567 (35)");   // (the code shown on its row)
    CHECK_FALSE(m.view().rows[4].fixed);
    // An address line: its address, port and password
    SelectRow(m, "Type a room or address");
    m.Press(Input::kDecide);
    m.Paste("25.1.2.3:27512 ABCDEF");
    CHECK_FALSE(m.typing());
    CHECK(m.join_text() == "25.1.2.3:27512 ABCDEF");
    // Any other text on the clipboard is left alone: the field stays open to be typed, nothing changes
    Menu t;
    t.Show(CoopTitleMenu::Options{});
    t.Open(Page::kJoin);
    SelectRow(t, "Type a room or address");
    t.Press(Input::kDecide);
    t.Paste("see you at eight, bring snacks");
    CHECK(t.typing());
    CHECK(t.join_ip().empty());
    t.Paste("");   // (an empty clipboard: the same)
    CHECK(t.typing());
    for (const char c : std::string("mypc")) t.Char(static_cast<unsigned char>(c));
    t.Press(Input::kDecide);
    CHECK(t.join_text() == "mypc");
    // A key typed before the clipboard came: the late paste is not used
    Menu k;
    k.Show(CoopTitleMenu::Options{});
    k.Open(Page::kJoin);
    SelectRow(k, "Type a room or address");
    k.Press(Input::kDecide);
    k.Char('1');
    k.Paste("ABCDE-FGHJK-LMNPQ-RSTUV-WXYZ2-34567");   // (the clipboard asked on open, come late)
    CHECK(k.typing());
    k.Press(Input::kDecide);
    CHECK(k.join_text() == "1");
    SelectRow(k, "Type a room or address");   // (a Ctrl+V while typing: the player's own paste, used)
    k.Press(Input::kDecide);
    k.Char('2');
    k.Press(Input::kPaste);
    REQUIRE(k.TakeRequest()->kind == Request::Kind::kPaste);
    k.Paste("25.1.2.3");
    CHECK(k.join_ip() == "25.1.2.3");
    // B before the clipboard came (Linux's late one): it is dropped, not a page paste; the next Ctrl+V is used.
    Menu b;
    b.Show(CoopTitleMenu::Options{});
    b.Open(Page::kJoin);
    SelectRow(b, "Type a room or address");
    b.Press(Input::kDecide);
    b.Press(Input::kBack);
    CHECK_FALSE(b.typing());
    b.Paste("ABCDE-FGHJK-LMNPQ-RSTUV-WXYZ2-34567");
    CHECK(b.join_text().empty());
    b.Press(Input::kPaste);
    b.Paste("ABCDE-FGHJK-LMNPQ-RSTUV-WXYZ2-34567");
    CHECK(b.join_text() == "ABCDE-FGHJK-LMNPQ-RSTUV-WXYZ2-34567");
}

TEST_CASE("pause tab: Join offers the last game again first, one press") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kJoin);
    m.SetRejoin("Saria", "ABCDE-FGHJK");
    CHECK(Names(m) == std::vector<std::string>{"Join Saria again", "Paste code and join", "Type a room or address",
                                               "Asking the relay...", "List options"});
    CHECK(Selected(m) == "Join Saria again");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kJoin);
    CHECK(r->text == "ABCDE-FGHJK");
    m.SetRejoin("", "ABCDE-FGHJK");
    CHECK(m.view().rows[0].name == "Join your friend again");
    m.SetRejoin("Saria", "");
    CHECK(m.view().rows[0].name == "Paste code and join");
}

TEST_CASE("pause tab: Join a game: the games found are its rows, a public game joins in one press with no password, a "
          "private one asks for it") {
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    m.Open(Page::kJoin);
    CoopPauseMenu::Menu::Found pub{"forest-4821", "Public game, Players 1/8", "forest-4821", 0, true, "forest-4821",
                                   1, 8, true, true};
    CoopPauseMenu::Menu::Found priv{"kokiri (Saria)", "Needs the host's password, Players 1/4", "kokiri", 0, true,
                                    "Saria", 1, 4, true, false};
    m.SetFound({pub, priv}, "");
    // design-menu-ux 3.1: Paste code and join / Type a room or address / the games / List options
    CHECK(Names(m) == std::vector<std::string>{"Paste code and join", "Type a room or address", "forest-4821",
                                               "kokiri (Saria)", "List options"});
    SelectRow(m, "forest-4821");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kJoin);
    CHECK(r->text == "forest-4821@relay.example.net:27530 " + coop::protocol::public_join_password("forest-4821"));
    // A private game: the Join page with the room typed and the password row chosen; nothing is tried.
    m.Open(Page::kJoin);
    m.SetFound({pub, priv}, "");
    SelectRow(m, "kokiri (Saria)");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kJoin);
    CHECK(Selected(m) == "Password");
    CHECK(m.join_text() == "kokiri@relay.example.net:27530");
    CHECK_FALSE(m.TakeRequest().has_value());
    REQUIRE_FALSE(m.NoteLines().empty());
    CHECK(m.NoteLines()[0].find("needs the host's password") != std::string::npos);
}

TEST_CASE("pause tab: Join a game pages its games by kFindPerPage under a Page row, round both ways (row 264)") {
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    m.Open(Page::kJoin);
    const auto nm = [](int i) { return std::string("room-") + (i < 10 ? "0" : "") + std::to_string(i); };
    const auto rooms = [&](int n) {
        std::vector<Menu::Found> out;
        for (int i = 0; i < n; ++i) {
            out.push_back({nm(i), "1/32", nm(i), 0, true, "Host", 31 - i, 32, true, false});   // (most players first)
        }
        return out;
    };
    m.SetFound(rooms(kFindPerPage), "");   // (one page: no Page row)
    CHECK(Index(m, "Page") == -1);
    CHECK(Names(m).size() == 3u + kFindPerPage);
    m.SetFound(rooms(2 * kFindPerPage + 3), "");   // (three pages)
    REQUIRE(Names(m).size() == 4u + kFindPerPage);
    const int page = Index(m, "Page");
    REQUIRE(page == 2);   // (right under Type a room or address, before the games)
    const auto at = [&]() { return m.view().rows[static_cast<std::size_t>(page)].value; };
    CHECK(at() == "1/3");
    CHECK(m.view().rows[2].kind == CoopPauseMenu::RowKind::kChoice);
    CHECK(Names(m)[3] == "room-00");
    SelectRow(m, "Page");
    m.Press(Input::kRight);
    CHECK(at() == "2/3");
    CHECK(Selected(m) == "Page");   // (the cursor stays on it)
    CHECK(Names(m)[3] == nm(kFindPerPage));
    m.Press(Input::kDecide);   // (A: the page after)
    CHECK(at() == "3/3");
    CHECK(Names(m).size() == 4u + 3u);   // (the last page's three)
    m.Press(Input::kRight);   // (round: the first)
    CHECK(at() == "1/3");
    m.Press(Input::kLeft);    // (round: the last)
    CHECK(at() == "3/3");
    // A game on the last page fills the Join page with its own room.
    SelectRow(m, nm(2 * kFindPerPage + 2));
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kJoin);
    CHECK(m.join_text() == nm(2 * kFindPerPage + 2) + "@relay.example.net:27530");
}

TEST_CASE("pause tab: List options: which list, a search, what to show and the order, the Join page shows the games") {
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    m.Open(Page::kJoin);
    SelectRow(m, "List options");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kFind);
    CHECK(m.find_online());
    CHECK(Names(m) == std::vector<std::string>{"List", "Search", "Show", "Sort", "Refresh"});
    CHECK(Selected(m) == "List");
    m.SetFound({{"kokiri (Saria)", "1/4", "kokiri", 0, true, "Saria", 1, 4, true, false},
                {"forest (Mido)", "Full", "forest", 0, false, "Mido", 4, 4, true, false}}, "");
    const auto games = [&]() {
        Menu j = m;
        j.Press(Input::kBack);   // (B: the Join page, on its List options row)
        CHECK(j.page() == Page::kJoin);
        CHECK(Selected(j) == "List options");
        std::vector<std::string> out = Names(j);
        out.erase(out.begin(), out.begin() + 2);   // (Paste code and join, Type a room or address)
        out.pop_back();   // (List options)
        return out;
    };
    CHECK(games() == std::vector<std::string>{"forest (Mido)", "kokiri (Saria)"});   // (the most players first)
    SelectRow(m, "Show");   // (only the ones this game can join)
    m.Press(Input::kRight);
    CHECK(games() == std::vector<std::string>{"kokiri (Saria)"});
    m.Press(Input::kLeft);
    SelectRow(m, "Sort");   // (by name)
    m.Press(Input::kLeft);
    CHECK(games().at(0) == "forest (Mido)");
    m.Press(Input::kRight);
    // The search: only the rooms that hold it, any case
    SelectRow(m, "Search");
    m.Press(Input::kDecide);
    REQUIRE(m.typing());
    for (const char c : std::string("MID")) m.Char(static_cast<unsigned char>(c));
    m.Press(Input::kDecide);
    CHECK(games() == std::vector<std::string>{"forest (Mido)"});
    SelectRow(m, "Search");
    m.Press(Input::kDecide);
    for (const char c : std::string("xyz")) m.Char(static_cast<unsigned char>(c));
    m.Press(Input::kDecide);
    CHECK(games() == std::vector<std::string>{"None match the search or Show"});
    SelectRow(m, "Search");   // (Esc: as it was)
    m.Press(Input::kDecide);
    m.Press(Input::kErase);
    m.Press(Input::kBack);
    CHECK(m.find_search() == "MIDxyz");
    SelectRow(m, "Search");
    m.Press(Input::kDecide);
    for (int i = 0; i < 6; ++i) m.Press(Input::kErase);
    m.Press(Input::kDecide);
    CHECK(m.find_search().empty());
    // This network's games: an address and its port, Join next
    SelectRow(m, "List");
    m.Press(Input::kRight);
    CHECK_FALSE(m.find_online());
    CHECK(games() == std::vector<std::string>{"Looking for games..."});
    m.SetFound({{"Saria's game", "1/4", "192.168.1.20", 27511, true, "Saria", 1, 4, true, false}}, "");
    m.Press(Input::kBack);
    CHECK(SelectedValue(m) == "This network");
    SelectRow(m, "Saria's game");
    m.Press(Input::kDecide);
    CHECK(Selected(m) == "Join");
    CHECK(m.join_text() == "192.168.1.20:27511");
}

TEST_CASE("pause tab: a guest sees the friend's game and Leave, a blocked way in offers the answer code") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kJoin);
    m.Paste("ABCDE-FGHJK");
    m.Press(Input::kDecide);
    REQUIRE(m.TakeRequest()->kind == Request::Kind::kJoin);
    Session joining;
    joining.state = State::kJoining;
    m.SetSession(joining);
    CHECK(Names(m) == std::vector<std::string>{"Connecting...", "Leave the game"});   // (design 4.4: the note, Leave under it)
    CHECK(Selected(m) == "Leave the game");
    Session wait;
    wait.state = State::kWaitHost;
    wait.code = "ANSWR-CODE1";
    wait.lines = {"Your friend's router blocks the way in."};
    m.SetSession(wait);
    CHECK(Names(m) == std::vector<std::string>{"Waiting for the host to let you in", "Copy your answer code", "Leave the game"});
    CHECK(m.view().rows[0].kind == RowKind::kNote);
    SelectRow(m, "Copy your answer code");
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kCopyAnswer);
    m.SetSession(Joined());
    CHECK(Names(m) == std::vector<std::string>{"In your friend's game", "Resync from host", "Auto-rejoin", "Leave the game"});
    CHECK(Selected(m) == "Resync from host");
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kResync);
    SelectRow(m, "Leave the game");
    m.Press(Input::kDecide);   // a question first, No under the cursor
    CHECK(m.page() == Page::kQuestion);
    CHECK(m.view().rows[0].name == "Leave the game?");
    CHECK(Selected(m) == "No, stay");
    CHECK_FALSE(m.TakeRequest().has_value());
    m.Press(Input::kDown);
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kLeave);
    // the first page: Your game and Invite a friend; a guest's Invite has no host-only row (design 4.4)
    CHECK(m.page() == Page::kMain);
    CHECK(m.view().rows[0].name == "Your game");
    CHECK(m.view().rows[0].value == "Joined");
    m.Open(Page::kInvite);
    CHECK_FALSE(Has(m, "Copy invite code"));
}

TEST_CASE("pause tab: co-op that came with the game's start: Your game works as a guest's, Host and Join say why not") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    Session s;
    s.by_launcher = true;
    s.state = State::kJoined;   // (the harness's and Join.bat's: connected from the start)
    s.players = 3;
    m.SetSession(s);
    CHECK(Names(m) == std::vector<std::string>{"Your game", "Invite a friend", "Local co-op", "Customize Link", "Settings"});
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kYourGame);
    CHECK(Has(m, "Leave the game"));   // (design 4.4: Your game works as a guest's)
    CHECK_FALSE(m.TakeRequest().has_value());
    // Host and Join (only by Open: F-keys, the title): one NOTE, nothing to press, nothing started
    const std::vector<std::string> launcher{"This game was started in co-op. Restart the game to change it."};
    m.Open(Page::kHost);
    CHECK(Names(m) == launcher);
    CHECK(m.view().selected == -1);
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest().has_value());
    m.Open(Page::kJoin);
    CHECK(Names(m) == launcher);
    CHECK_FALSE(m.TakeRequest().has_value());
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kMain);
}

TEST_CASE("pause tab: Local co-op from the game: pick how many games, Start hosts them and starts the others") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    LocalGames l;
    l.offered = true;
    l.running = 1;
    m.SetLocal(l);
    m.Open(Page::kLocal);
    // (design-menu-ux appendix G3c: Start first and under the cursor, so A starts; the count one Down away)
    CHECK(Names(m) == std::vector<std::string>{"Start the games", "Games on this PC", "Layout", "Picture"});
    CHECK(Selected(m) == "Start the games");
    m.Press(Input::kDown);
    CHECK(Selected(m) == "Games on this PC");
    CHECK(SelectedValue(m) == "2");
    CHECK(m.view().help.find("How many games run on this PC") != std::string::npos);   // (the row's help, not the by-hand steps)
    // 2, 3, 4, then 2 again (Right, and A as on every choice); Left back
    m.Press(Input::kRight);
    CHECK(SelectedValue(m) == "3");
    m.Press(Input::kRight);
    CHECK(SelectedValue(m) == "4");
    m.Press(Input::kRight);
    CHECK(SelectedValue(m) == "2");
    m.Press(Input::kLeft);
    CHECK(SelectedValue(m) == "4");
    m.Press(Input::kLeft);
    CHECK(SelectedValue(m) == "3");
    CHECK_FALSE(m.TakeRequest());   // (a count is not saved, nothing asked)
    m.Press(Input::kUp);   // (Up to Start: it starts the count just picked)
    CHECK(Selected(m) == "Start the games");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kLocalStart);
    CHECK(r->text == "3");
    // starting: the row says so and a second press asks nothing
    l.asked = 3;
    l.starting = true;
    m.SetLocal(l);
    // (a fixed row stays under the cursor, dim, its help saying why: Selectable skips only notes and headings)
    CHECK(Names(m)[0] == "Start the games");
    CHECK(Selected(m) == "Start the games");
    CHECK(SelectedValue(m) == "Starting...");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest());
    m.Open(Page::kLocal);   // (opened again while starting: the same first row)
    CHECK(Selected(m) == "Start the games");
    CHECK(SelectedValue(m) == "Starting...");
    // fewer than asked started (or one closed later): Start missing games, into the same session
    l.starting = false;
    l.running = 2;
    l.joined = 2;
    l.note = "Did not start: player 3.";
    m.SetLocal(l);
    CHECK(Names(m) == std::vector<std::string>{"Start missing games", "Games on this PC", "Layout", "Picture",
                                               "Players in: 2 of 3", "Did not start: player 3."});
    CHECK(Selected(m) == "Start missing games");   // (the same row kept under the cursor)
    m.Open(Page::kLocal);   // (opened again: Start missing games first and under the cursor)
    CHECK(Selected(m) == "Start missing games");
    CHECK(SelectedValue(m) == "2 of 3");
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->text == "3");
    // every game runs: Place the windows (the same Start) until the count is raised
    l.running = 3;
    l.joined = 3;
    l.note.clear();
    m.SetLocal(l);
    CHECK(Names(m) == std::vector<std::string>{"Place the windows", "Games on this PC", "Layout", "Picture",
                                               "Players in: 3 of 3", "Closing this game ends the session."});
    SelectRow(m, "Place the windows");
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kLocalStart);
    CHECK(r->text == "3");
    // Longshot 4: only this game is seen as a program, the players in count the games
    l.running = 1;
    m.SetLocal(l);
    CHECK(Names(m)[0] == "Place the windows");
    l.running = 3;
    m.SetLocal(l);
    SelectRow(m, "Games on this PC");
    m.Press(Input::kRight);
    CHECK(Selected(m) == "Games on this PC");   // (the Start row came back above it: the cursor stays on the count)
    CHECK(SelectedValue(m) == "4");
    CHECK(Names(m)[0] == "Start missing games");
    m.Press(Input::kLeft);   // (and back: the Start row goes, the cursor still on the count)
    CHECK(Selected(m) == "Games on this PC");
    CHECK(SelectedValue(m) == "3");
    m.Press(Input::kRight);
    // every row of the page fits a native list line
    for (const auto& row : m.view().rows) CHECK(row.name.size() + row.value.size() <= 46);
}

TEST_CASE("pause tab: Local co-op: the Layout and Picture rows cycle and are saved in coop-options.ini") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    LocalGames l;
    l.offered = true;
    l.running = 1;
    m.SetLocal(l);
    m.Open(Page::kLocal);
    const auto saved = [&m](const std::string& before) {
        const auto r = m.TakeRequest();
        REQUIRE(r);
        CHECK(r->kind == Request::Kind::kSave);
        std::string coop, options = before;
        m.options().Write(coop, options);
        return options;
    };
    SelectRow(m, "Layout");
    CHECK(SelectedValue(m) == "Shared monitor (as before)");   // (no line yet: what the launcher does)
    std::string ini;
    const std::pair<const char*, const char*> layouts[] = {
        {"free", "Free"},          {"auto", "Auto"},
        {"monitors", "One monitor each"}, {"side", "Side by side (one monitor)"},
        {"stacked", "Top and bottom"},    {"quarters", "Quarters (one monitor)"},
        {"tile", "Shared monitor (as before)"}};
    for (const auto& [word, value] : layouts) {
        m.Press(Input::kRight);
        CHECK(SelectedValue(m) == value);
        ini = saved(ini);
        CHECK(CoopTitleMenu::IniGet(ini, "local_layout") == word);
        CHECK(CoopTitleMenu::Options::Read("", ini).local_layout == word);
        for (const auto& row : m.view().rows) CHECK(row.name.size() + row.value.size() <= 46);
    }
    m.Press(Input::kLeft);   // (and back)
    CHECK(SelectedValue(m) == "Quarters (one monitor)");
    CHECK(m.view().help.find("Quarters (one monitor)") != std::string::npos);
    m.TakeRequest();
    SelectRow(m, "Picture");
    CHECK(SelectedValue(m) == "Fill my part");
    m.Press(Input::kDecide);
    CHECK(SelectedValue(m) == "Keep 16:9 (black bars)");
    ini = saved(ini);
    CHECK(CoopTitleMenu::IniGet(ini, "local_fit") == "16:9");
    m.Press(Input::kRight);
    CHECK(SelectedValue(m) == "Fill my part");
    ini = saved(ini);
    CHECK(CoopTitleMenu::IniGet(ini, "local_fit") == "fill");
    // split screen (local_split = on): the parts of one monitor and the picture's shape are the game's own views'
    // (a saved one-monitor layout is not offered there, so not shown either)
    m.Show(CoopTitleMenu::Options::Read("", "local_split = on\nlocal_layout = side\n"));
    m.Open(Page::kLocal);
    SelectRow(m, "Layout");
    CHECK(SelectedValue(m) == "Shared monitor (as before)");
    m.Show(CoopTitleMenu::Options::Read("", "local_split = on\nlocal_layout = tile\n"));
    m.Open(Page::kLocal);
    CHECK(Names(m) == std::vector<std::string>{"Start the games", "Games on this PC", "Layout"});
    SelectRow(m, "Layout");
    for (const char* value : {"Free", "Auto", "One monitor each", "Shared monitor (as before)"}) {
        m.Press(Input::kRight);
        CHECK(SelectedValue(m) == value);
    }
}

TEST_CASE("pause tab: Local co-op: row 446: a game started alone asks a second press, as it restarts to fill its part") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    LocalGames l;
    l.offered = true;
    l.running = 1;
    l.restart = true;
    m.SetLocal(l);
    m.Open(Page::kLocal);
    SelectRow(m, "Start the games");
    CHECK(SelectedValue(m).empty());
    CHECK(m.view().help.find("Save first") != std::string::npos);
    m.Press(Input::kDecide);   // (the first press only asks)
    CHECK_FALSE(m.TakeRequest());
    CHECK(SelectedValue(m) == "Press again");
    m.Press(Input::kDown);     // (moving away forgets it)
    m.Press(Input::kUp);
    SelectRow(m, "Start the games");
    CHECK(SelectedValue(m).empty());
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest());
    m.Press(Input::kDecide);   // (the second press starts)
    auto r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kLocalStart);
    CHECK(r->text == "2");
    for (const auto& row : m.view().rows) CHECK(row.name.size() + row.value.size() <= 46);
    // a game the kit started (no restart): one press, as before; and a local session's Start missing games: one press
    Menu k;
    k.Show(CoopTitleMenu::Options{});
    LocalGames n;
    n.offered = true;
    n.running = 1;
    k.SetLocal(n);
    k.Open(Page::kLocal);
    SelectRow(k, "Start the games");
    CHECK(k.view().help.find("Save first") == std::string::npos);
    k.Press(Input::kDecide);
    CHECK(k.TakeRequest());
    l.asked = 3;
    l.running = 2;
    l.joined = 2;
    m.SetLocal(l);
    SelectRow(m, "Start missing games");
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest());
}

TEST_CASE("pause tab: Local co-op: row R2: a restart ask arms Place's next press, which confirms it") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    LocalGames l;
    l.offered = true;
    l.asked = 3;
    l.running = 3;
    l.joined = 3;
    m.SetLocal(l);
    m.Open(Page::kLocal);
    SelectRow(m, "Place the windows");
    CHECK(SelectedValue(m).empty());
    CHECK(m.view().help.find("the first press says which: everyone saves, then press again") != std::string::npos);
    m.Press(Input::kDecide);   // (the first press: a plain Place)
    auto r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->text == "3");
    // the kit answers: games 2 and 3 no longer fit
    l.note = "Everyone save, press again: restarts 2, 3.";
    l.confirm = {2, 3};
    m.SetLocal(l);
    SelectRow(m, "Place the windows");
    CHECK(SelectedValue(m) == "Press again");
    CHECK(m.local_reshape());
    // kept while the menu closes and opens again (the players save in the game)
    m.Hide();
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kLocal);
    CHECK(m.local_reshape());
    SelectRow(m, "Place the windows");
    m.Press(Input::kDecide);   // (the second press: confirms the list)
    r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kLocalStart);
    CHECK(r->text == "3 2,3");
    CHECK_FALSE(m.local_reshape());
    m.Press(Input::kDecide);   // (once: another press is a plain Place again)
    r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->text == "3");
    // cleared by: an answer without an ask; Back off the page; a Layout, Picture or count change
    const auto armed = [&](LocalGames g) {
        g.confirm.clear();
        m.SetLocal(g);   // (the module's next answer)
        g.confirm = {1, 2, 3};
        m.SetLocal(g);
        return m.local_reshape();
    };
    REQUIRE(armed(l));
    l.confirm.clear();
    m.SetLocal(l);
    CHECK_FALSE(m.local_reshape());
    REQUIRE(armed(l));
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kMain);
    CHECK_FALSE(m.local_reshape());
    m.Open(Page::kLocal);
    for (const char* row : {"Layout", "Picture", "Games on this PC"}) {
        CAPTURE(row);
        REQUIRE(armed(l));
        SelectRow(m, row);
        m.Press(Input::kRight);
        CHECK_FALSE(m.local_reshape());
        SelectRow(m, row);
        m.Press(Input::kLeft);   // (back as it was)
        (void)m.TakeRequest();
    }
    SelectRow(m, "Place the windows");
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->text == "3");   // (the ask dropped: a plain Place, the kit asks again)
    for (const auto& row : m.view().rows) CHECK(row.name.size() + row.value.size() <= 46);
}

TEST_CASE("pause tab: Local co-op: the launcher's count, another game's session, and an extra game's page") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kLocal);
    LocalGames l;
    l.offered = true;
    l.asked = 4;   // (Start Squadala started 4: the row shows the session's count)
    l.running = 4;
    l.joined = 4;
    Session hosting;
    hosting.state = State::kHosting;
    hosting.hosting = true;
    m.SetSession(hosting);
    m.SetLocal(l);
    CHECK(m.local_count() == 4);
    CHECK(Names(m) == std::vector<std::string>{"Place the windows", "Games on this PC", "Layout", "Picture",
                                            "Players in: 4 of 4", "Closing this game ends the session."});
    // a friend's game (or an online one of this game's): no local start here
    Menu g;
    g.Show(CoopTitleMenu::Options{});
    g.Open(Page::kLocal);
    LocalGames off;
    off.offered = true;
    g.SetLocal(off);
    Session joined;
    joined.state = State::kJoined;
    g.SetSession(joined);
    CHECK(Names(g) == std::vector<std::string>{"Leave this game first (Host or Join page).", "Local co-op hosts a game of its own."});
    // player 3's own game: what it is, no Start
    Menu e;
    e.Show(CoopTitleMenu::Options{});
    e.Open(Page::kLocal);
    LocalGames extra;
    extra.player = 3;
    e.SetLocal(extra);
    const View v = e.view();
    REQUIRE(v.rows.size() == 3);
    CHECK(v.rows[0].name == "This game is player 3 of this PC's games.");
    for (const auto& row : v.rows) CHECK(row.kind == RowKind::kNote);
    CHECK(v.help.find("game 1 hosts") != std::string::npos);
}

TEST_CASE("pause tab: Local co-op lists the experimental split screen steps") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kLocal);
    CHECK(m.page() == Page::kLocal);
    const View v = m.view();
    REQUIRE(v.rows.size() == 5);
    for (const auto& row : v.rows) {
        CHECK(row.kind == RowKind::kNote);
    }
    CHECK(v.rows[0].name.find("experimental") != std::string::npos);
    CHECK(v.rows[2].name.find("Settings > Controller") != std::string::npos);
    CHECK(v.rows[4].name.find("PLAY-LAN.md") != std::string::npos);
    CHECK(v.selected == -1);   // nothing to choose
    CHECK(v.help.find("10 GB") != std::string::npos);   // the help box says what it costs
    CHECK(v.back == "Back");
    CHECK(m.Press(Input::kBack));
    CHECK(Selected(m) == "Local co-op");
}

TEST_CASE("pause tab: Commands lists the chat key and every chat command, each with its help") {
    CoopTitleMenu::Options o;
    o.chat_key = "Y";
    Menu m;
    m.Show(o);
    m.Open(Page::kSetControls);   // (design-menu-ux 3.1: Settings > Controls > Commands)
    SelectRow(m, "Commands");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kCommands);
    View v = m.view();
    CHECK(v.help_title == "Commands");
    REQUIRE(v.rows.size() == 2 + Commands().size());
    CHECK(v.rows[0].name == "Open the chat");
    CHECK(v.rows[0].value == "Y");
    CHECK(v.help.find("Press Y") != std::string::npos);
    CHECK(v.help.find("Settings, Chat key") != std::string::npos);
    CHECK(v.help.find("LICHII_") == std::string::npos);   // plain words, no file names
    CHECK(v.confirm.empty());   // read only: nothing happens on a press
    for (std::size_t i = 0; i < Commands().size(); ++i) {
        CHECK(v.rows[i + 1].name == Commands()[i].typed);
    }
    CHECK(v.rows.back().name == "Villain: left stick");   // (Heroes vs Villains: leave and hop)
    const auto names = Names(m);
    for (const char* typed : {"/teleport <player>", "/tp <player>", "/pvp"}) {
        CHECK(std::find(names.begin(), names.end(), std::string(typed)) != names.end());
    }
    m.Press(Input::kDown);
    CHECK(Selected(m) == "/teleport");
    CHECK(m.view().help.find("Lists the other players") != std::string::npos);
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kCommands);
    CHECK_FALSE(m.TakeRequest().has_value());
    CHECK(m.Press(Input::kBack));
    CHECK(Selected(m) == "Commands");
    // no chat key
    CHECK(ChatKeyWords("off") == "Off");
    CHECK(ChatKeyWords("") == "T");
    o.chat_key = "off";
    m.Show(o);
    m.Open(Page::kCommands);
    v = m.view();
    CHECK(v.rows[0].value == "Off");
    CHECK(v.help.find("Settings, Chat key") != std::string::npos);
    CHECK(v.help.find("LICHII_") == std::string::npos);
}

TEST_CASE("pause tab: Settings: name, Link's look, players and voice chat (off by default)") {
    Menu m;
    CoopTitleMenu::Options o;
    CHECK_FALSE(o.voice);   // off by default (row 401): no Voice mode row
    o.name = "Saria";
    m.Show(o);
    m.Open(Page::kSettings);
    // design-menu-ux 3.1: six group pages
    CHECK(Names(m) == std::vector<std::string>{"You", "Voice", "Controls", "Map", "Hosting", "Game"});
    CHECK(Selected(m) == "You");
    m.Open(Page::kSetHosting);
    CHECK(Names(m) == std::vector<std::string>{"Players when you host", "Port when you host", "Relay", "Room name",
                                               "List my room", "Password on this network"});
    View v = m.view();
    CHECK(v.rows[1].value == "27510");
    CHECK(v.rows[2].value == "Squadala relay");   // (the relay: the built-in one)
    CHECK(v.rows[3].value == "None");   // (no room name)
    CHECK_FALSE(v.rows[4].on);   // (List my room: off unless turned on)
    CHECK(v.rows[5].value == "Not needed");   // (the password on this network: not needed unless chosen, row 251)
    m.Open(Page::kSetGame);
    CHECK(Names(m) == std::vector<std::string>{"Auto-rejoin", "Damage taken", "New Game+", "Saves", "Original game"});
    CHECK_FALSE(m.view().rows[0].on);   // (Auto-rejoin: off unless turned on)
    m.Open(Page::kSetVoice);
    CHECK(Names(m) == std::vector<std::string>{"Proximity voice chat"});   // (off: no Voice mode row)
    CHECK(m.view().rows[0].kind == RowKind::kToggle);
    CHECK_FALSE(m.view().rows[0].on);
    m.Open(Page::kSetMap);
    CHECK(Names(m) == std::vector<std::string>{"Show players on map", "Names on map"});
    m.Open(Page::kSetControls);
    CHECK(Names(m) == std::vector<std::string>{"Commands"});   // (no patch 0015: no input rows)
    m.Open(Page::kSetYou);
    CHECK(Names(m) == std::vector<std::string>{"Your name", "Link's look", "Chat key"});
    v = m.view();
    CHECK(v.rows[0].value == "Saria");
    CHECK(v.rows[1].value == "By player number");
    // the name, typed
    m.Press(Input::kDecide);
    CHECK(m.typing());
    CHECK(m.view().confirm == "Done");
    CHECK(m.view().back == "Cancel");
    m.Char('!');
    CHECK(m.view().rows[0].value == "Saria!_");
    m.Press(Input::kDecide);
    CHECK(m.options().name == "Saria!");
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    // Back while typing: the name as it was
    m.Press(Input::kDecide);
    m.Char('?');
    m.Press(Input::kBack);
    CHECK(m.options().name == "Saria!");
    CHECK_FALSE(m.TakeRequest().has_value());
    CHECK(m.page() == Page::kSetYou);
    // Link's look: each change asks for it
    m.Press(Input::kDown);
    m.Press(Input::kRight);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kLook);
    CHECK(r->text == m.options().colour);
    CHECK_FALSE(r->text.empty());
    // voice: Right on, Left off, each saved
    SelectRow(m, "Proximity voice chat");
    m.Press(Input::kRight);
    CHECK(m.options().voice);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kLeft);
    CHECK_FALSE(m.options().voice);
    m.Press(Input::kDecide);   // A flips it
    CHECK(m.options().voice);
}

TEST_CASE("pause tab: Settings: voice on shows Voice mode, open mic first, push to talk the other choice") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSettings);
    SelectRow(m, "Proximity voice chat");
    m.Press(Input::kRight);
    m.TakeRequest();
    auto names = Names(m);
    auto at = std::find(names.begin(), names.end(), "Voice mode");
    REQUIRE(at != names.end());
    CHECK(at[-1] == "Proximity voice chat");   // right under it
    const auto row = static_cast<std::size_t>(at - names.begin());
    CHECK(m.view().rows[row].value == "Open mic");
    CHECK(m.view().rows[row].kind == RowKind::kChoice);
    SelectRow(m, "Voice mode");
    m.Press(Input::kRight);
    CHECK(m.options().voice_ptt);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    CHECK(m.view().rows[row].value == "Push to talk (V)");
    m.Press(Input::kLeft);
    CHECK_FALSE(m.options().voice_ptt);
    // voice off: the row goes, the choice stays for next time
    m.Press(Input::kRight);
    SelectRow(m, "Proximity voice chat");
    m.Press(Input::kLeft);
    names = Names(m);
    CHECK(std::find(names.begin(), names.end(), "Voice mode") == names.end());
    CHECK(m.options().voice_ptt);
}

TEST_CASE("pause tab: Settings: players on the map and their names, on unless turned off, each saved") {
    Menu m;
    CoopTitleMenu::Options o;
    o.voice = false;   // (no Voice mode row: the row numbers below)
    m.Show(o);
    m.Open(Page::kSetMap);
    View v = m.view();
    REQUIRE(v.rows.size() == 2);   // (Settings > Map)
    CHECK(v.rows[0].kind == RowKind::kToggle);
    CHECK(v.rows[0].on);
    CHECK(v.rows[1].on);
    SelectRow(m, "Show players on map");
    m.Press(Input::kLeft);
    CHECK_FALSE(m.options().map_players);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kDecide);
    CHECK(m.options().map_players);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    SelectRow(m, "Names on map");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.options().map_names);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kRight);
    CHECK(m.options().map_names);
}

TEST_CASE("pause tab: Settings: the password on this network, not needed unless chosen (row 251), saved") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSettings);
    SelectRow(m, "Password on this network");
    CHECK(m.view().rows[static_cast<std::size_t>(m.view().selected)].value == "Not needed");   // (the default)
    m.Press(Input::kDecide);
    CHECK_FALSE(m.options().same_network_open);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    CHECK(m.view().rows[static_cast<std::size_t>(m.view().selected)].value == "Needed");
    m.Press(Input::kLeft);   // (two choices: either way flips it)
    CHECK(m.options().same_network_open);
    // coop-options.ini: one line, the kit's own (Host.bat reads it too): same_network_password = on while this
    // network needs the password, none otherwise. A file without it (every older one, and the kit's, where the line
    // is commented out) lets the network in; an older build's line hand-set to off keeps the password.
    CHECK(CoopTitleMenu::Options::Read("", "").same_network_open);
    CHECK(CoopTitleMenu::Options::Read("", "# same_network_password = on\n").same_network_open);
    CHECK_FALSE(CoopTitleMenu::Options::Read("", "same_network_password = on\n").same_network_open);
    CHECK(CoopTitleMenu::Options::Read("", "same_network_password = off\n").same_network_open);
    CHECK(CoopTitleMenu::Options::Read("", "same_network_open = on\n").same_network_open);
    CHECK_FALSE(CoopTitleMenu::Options::Read("", "same_network_open = off\n").same_network_open);
    CoopTitleMenu::Options o;
    o.same_network_open = false;
    std::string coop_ini, options_ini = "same_network_open = on\n";
    o.Write(coop_ini, options_ini);
    CHECK(options_ini.find("same_network_password = on") != std::string::npos);
    CHECK(options_ini.find("# same_network_open = on") != std::string::npos);   // (the older line commented out)
    CHECK_FALSE(CoopTitleMenu::Options::Read(coop_ini, options_ini).same_network_open);
    o.same_network_open = true;
    o.Write(coop_ini, options_ini);
    CHECK(options_ini.find("# same_network_password = on") != std::string::npos);   // (commented out, as IniUnset does)
    CHECK(CoopTitleMenu::Options::Read(coop_ini, options_ini).same_network_open);
}

TEST_CASE("pause tab: a name the server would refuse is not kept") {
    Menu m;
    CoopTitleMenu::Options o;
    o.name = "Saria";
    m.Show(o);
    m.Open(Page::kSetYou);
    m.Press(Input::kDecide);
    for (int i = 0; i < 5; ++i) {
        m.Press(Input::kErase);
    }
    m.Press(Input::kDecide);   // empty
    CHECK(m.options().name == "Saria");
    CHECK(m.view().help.find("1 to 16") != std::string::npos);
    m.Press(Input::kDecide);
    for (int i = 0; i < 30; ++i) {
        m.Char('a');
    }
    m.Press(Input::kDecide);
    CHECK(m.options().name == "Sariaaaaaaaaaaaa");   // stops at 16 characters
}

TEST_CASE("pause tab: the mouse selects a row and clicks a value's halves") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSetVoice);
    m.Select(0);
    CHECK(Selected(m) == "Proximity voice chat");
    m.Click(0, 1);   // the On half
    CHECK(m.options().voice);
    m.Click(0, -1);
    CHECK_FALSE(m.options().voice);
    m.Open(Page::kSetYou);
    m.Click(1, 0);   // the name of a choice: selected only
    CHECK(Selected(m) == "Link's look");
    m.Click(0, 0);   // an action: as A
    CHECK(m.typing());
    m.Select(2);     // no selecting away while typing
    CHECK(Selected(m) == "Your name");
    m.Click(2, 0);   // a click elsewhere ends the typing first
    CHECK_FALSE(m.typing());
    m.Select(99);    // past the rows: nothing
    CHECK(Selected(m) == "Your name");
}

TEST_CASE("pause tab: the title's rows open their page, Start hosting under the cursor") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kHost);
    CHECK(m.page() == Page::kHost);
    CHECK(Selected(m) == "Start hosting");
    CHECK_FALSE(m.TakeRequest().has_value());
    m.SetSession(Hosting(1));
    m.Open(Page::kHost);   // hosting already: the page only
    CHECK(m.page() == Page::kHost);
    CHECK_FALSE(m.TakeRequest().has_value());
    m.Open(Page::kSettings);
    CHECK(m.page() == Page::kSettings);
    m.Open(Page::kMain);
    CHECK(m.page() == Page::kMain);
    CHECK(Selected(m) == "Your game");   // (hosting: row 1 is Your game)
}

TEST_CASE("pause tab: hiding it ends the typing and drops a half-typed name, the page stays") {
    Menu m;
    CoopTitleMenu::Options o;
    o.name = "Saria";
    m.Show(o);
    m.Open(Page::kSetYou);
    m.Press(Input::kDecide);
    m.Char('x');
    m.Hide();
    CHECK_FALSE(m.typing());
    CHECK(m.options().name == "Saria");
    CHECK_FALSE(m.Char('y'));   // no field
    m.Show(o);
    CHECK(m.page() == Page::kSetYou);
}

TEST_CASE("pause tab: a session that changes keeps the same row selected") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    SelectRow(m, "Settings");
    m.SetSession(Hosting(2));
    CHECK(Selected(m) == "Settings");
    m.SetSession(Session{});
    CHECK(Selected(m) == "Settings");
}

TEST_CASE("pause tab: Settings: the chat key goes round the keys, Off among them, and is saved") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSettings);
    SelectRow(m, "Chat key");
    CHECK(m.view().rows[static_cast<std::size_t>(m.view().selected)].value == "T");
    const auto& keys = CoopTitleMenu::ChatKeys();
    m.Press(Input::kRight);
    CHECK(m.options().chat_key == keys[1]);
    REQUIRE(m.TakeRequest().has_value());
    m.Press(Input::kLeft);
    m.Press(Input::kLeft);
    CHECK(m.options().chat_key == "off");   // (round the end: the last one)
    const auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kSave);
    CHECK(m.view().rows[static_cast<std::size_t>(m.view().selected)].value == "Off");
    m.Press(Input::kDecide);   // A goes on, as on the other choices
    CHECK(m.options().chat_key == "T");
    // the Commands page follows
    m.Open(Page::kCommands);
    CHECK(m.view().rows[0].value == "T");
}

TEST_CASE("pause tab: Settings: Controller and Keyboard rows when this Hookshot can choose (patch 0015)") {
    Menu m;
    CoopTitleMenu::Options o;
    o.voice = false;   // (no Voice mode row: the row list below)
    m.Show(o);
    m.Open(Page::kSetControls);
    SelectRow(m, "Commands");
    m.SetInputRows("Controller: all", "Keyboard + mouse: window in front");
    CHECK(Selected(m) == "Commands");   // (the rows came above it: the same row stays chosen)
    CHECK(Names(m) == std::vector<std::string>{"Controller", "Keyboard and mouse", "Commands"});   // (Settings > Controls)
    SelectRow(m, "Controller");
    View v = m.view();
    CHECK(v.rows[static_cast<std::size_t>(v.selected)].value == "all");
    CHECK(v.rows[static_cast<std::size_t>(v.selected)].kind == RowKind::kChoice);
    CHECK(v.help.find("Which controller") != std::string::npos);
    for (const Input in : {Input::kRight, Input::kLeft, Input::kDecide}) {   // each asks the module for the next one
        m.Press(in);
        const auto r = m.TakeRequest();
        REQUIRE(r.has_value());
        CHECK(r->kind == Request::Kind::kController);
    }
    m.SetInputRows("Controller: 2 - Xbox Wireless Controller", "Keyboard + mouse: window in front");
    v = m.view();
    CHECK(Selected(m) == "Controller");
    CHECK(v.rows[static_cast<std::size_t>(v.selected)].value == "2 - Xbox Wireless Controller");
    m.Press(Input::kDown);
    CHECK(Selected(m) == "Keyboard and mouse");
    CHECK(m.view().rows[static_cast<std::size_t>(m.view().selected)].value == "window in front");
    m.Press(Input::kRight);
    const auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kKeyboard);
    // gone again (the module found no patch 0015): the selection stays on a row there is
    m.SetInputRows({}, {});
    CHECK(Names(m) == std::vector<std::string>{"Commands"});
    CHECK_FALSE(Selected(m).empty());
}

TEST_CASE("pause tab: Customize Link opens the customizer, its changes are asked of the module, Back comes back") {
    Menu m;
    CoopTitleMenu::Options o;
    m.Show(o);
    CoopLook::Look worn;
    worn[CoopLook::Part::boots] = 0x112233u;
    m.SetLook(worn);
    CHECK(m.Picture().empty());   // the first page has no picture
    SelectRow(m, "Customize Link");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kCustomize);
    View v = m.view();
    CHECK(v.rows[0].name == "Your name");   // (the name first, then the parts)
    CHECK(v.rows[1].kind == RowKind::kHeading);
    CHECK(v.rows[1].name == "Tunic");
    CHECK(Selected(m) == "Kokiri Tunic");
    CHECK_FALSE(m.Picture().empty());
    CHECK_FALSE(m.TakeRequest());
    m.Press(Input::kRight);   // the tunic: red
    const auto r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kLookParts);
    CHECK(m.look()[CoopLook::Part::tunic] == CoopColors::Parse("red"));
    CHECK(m.look()[CoopLook::Part::boots] == 0x112233u);   // the rest as it was worn
    CHECK(m.options().colour == "red");                     // the Settings page's row agrees
    // The mouse: a click on a part's right half.
    m.Click(3, 1);   // Goron Tunic (Your name, Tunic, Kokiri Tunic above it)
    CHECK(m.look()[CoopLook::Part::goron_tunic] == CoopColors::Parse("red"));
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kMain);
    CHECK(Selected(m) == "Customize Link");
    CHECK(m.Picture().empty());
}

TEST_CASE("pause tab: Settings: the Microphone row, Default and the microphones listed, saved by name") {
    Menu m;
    CoopTitleMenu::Options o;
    o.voice = true;
    m.Show(o);
    m.Open(Page::kSetVoice);
    auto names = Names(m);
    CHECK(std::find(names.begin(), names.end(), "Microphone") == names.end());   // no list: this game cannot choose
    m.SetMicrophones(std::vector<std::string>{"Headset Microphone (USB)", "Webcam"});
    names = Names(m);
    auto at = std::find(names.begin(), names.end(), "Microphone");
    REQUIRE(at != names.end());
    CHECK(at[-1] == "Proximity voice chat");   // right under it
    CHECK(at[1] == "Voice mode");
    const auto row = static_cast<std::size_t>(at - names.begin());
    CHECK(m.view().rows[row].value == "Default");
    CHECK(m.view().rows[row].kind == RowKind::kChoice);
    SelectRow(m, "Microphone");
    m.Press(Input::kRight);
    CHECK(m.options().voice_mic == "Headset Microphone (USB)");
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    CHECK(m.view().rows[row].value == "Headset Microphone (USB)");
    m.Press(Input::kRight);
    CHECK(m.options().voice_mic == "Webcam");
    m.Press(Input::kRight);   // round to Default
    CHECK(m.options().voice_mic.empty());
    m.Press(Input::kLeft);   // and back the other way
    CHECK(m.options().voice_mic == "Webcam");
    // the chosen one unplugged: kept by its name, shown as not connected, still one of the choices
    m.SetMicrophones(std::vector<std::string>{"Headset Microphone (USB)"});
    CHECK(Selected(m) == "Microphone");
    CHECK(m.view().rows[row].value == "Webcam (not connected)");
    m.Press(Input::kRight);   // after it in the list: round to Default
    CHECK(m.options().voice_mic.empty());
    m.Press(Input::kLeft);   // once another is chosen the unplugged one is gone from the choices (as the Insert menu's)
    CHECK(m.options().voice_mic == "Headset Microphone (USB)");
    m.Press(Input::kRight);
    CHECK(m.options().voice_mic.empty());
    m.Press(Input::kRight);
    CHECK(m.options().voice_mic == "Headset Microphone (USB)");
    // voice off: no row, the choice kept
    SelectRow(m, "Proximity voice chat");
    m.Press(Input::kLeft);
    names = Names(m);
    CHECK(std::find(names.begin(), names.end(), "Microphone") == names.end());
    CHECK(m.options().voice_mic == "Headset Microphone (USB)");
}

TEST_CASE("pause tab: the Microphone row's choices and words") {
    using CoopPauseMenu::MicChoices;
    using CoopPauseMenu::MicWords;
    CHECK(MicChoices({}, "") == std::vector<std::string>{""});
    CHECK(MicChoices({"A", "B", "A", ""}, "") == std::vector<std::string>{"", "A", "B"});   // each name once
    CHECK(MicChoices({"A"}, "Gone") == std::vector<std::string>{"", "A", "Gone"});
    CHECK(MicWords("", {"A"}) == "Default");
    CHECK(MicWords("A", {"A"}) == "A");
    CHECK(MicWords("A", {}) == "A (not connected)");
    const std::string longer = "Microphone (Realtek(R) High Definition Audio)";
    CHECK(MicWords(longer, {longer}) == "Microphone (Realtek(R) Hi...");
    CHECK(CoopTitleMenu::CodePoints(MicWords(longer, {longer})) == CoopPauseMenu::kMicChars);
    const std::string wide = "Mikrofon \xC3\xA4\xC3\xA4\xC3\xA4\xC3\xA4\xC3\xA4\xC3\xA4\xC3\xA4\xC3\xA4\xC3\xA4"
                             "\xC3\xA4\xC3\xA4\xC3\xA4\xC3\xA4\xC3\xA4\xC3\xA4\xC3\xA4\xC3\xA4\xC3\xA4\xC3\xA4\xC3\xA4";
    const std::string cut = MicWords(wide, {wide});   // cut at a character's start, not inside one
    CHECK(CoopTitleMenu::CodePoints(cut) == CoopPauseMenu::kMicChars);
    CHECK(cut.substr(cut.size() - 5) == "\xC3\xA4...");
}

TEST_CASE("pause tab: Join accepts manual IP address and port, with default port replacement and validation") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kJoin);

    SelectRow(m, "Type a room or address");
    CHECK(m.view().confirm == "Type");
    m.Press(Input::kDecide);
    CHECK(m.typing());
    for (const char c : std::string("192.168.1.50")) {
        CHECK(m.Char(static_cast<unsigned char>(c)));
    }
    // Moving Down commits the IP and steps to Port cleanly rather than jumping straight to Join.
    m.Press(Input::kDown);
    CHECK_FALSE(m.typing());
    CHECK(m.join_ip() == "192.168.1.50");
    CHECK(m.join_text() == "192.168.1.50");
    CHECK(Selected(m) == "Port");

    // Typing a digit replaces the shown default 27510 cleanly.
    m.Press(Input::kDecide);
    CHECK(m.typing());
    for (const char c : std::string("28000")) {
        CHECK(m.Char(static_cast<unsigned char>(c)));
    }
    m.Press(Input::kDecide);
    CHECK_FALSE(m.typing());
    CHECK(m.join_port() == "28000");
    CHECK(m.join_text() == "192.168.1.50:28000");
    CHECK(Selected(m) == "Join");

    m.Press(Input::kDecide);
    const auto req = m.TakeRequest();
    REQUIRE(req.has_value());
    CHECK(req->kind == Request::Kind::kJoin);
    CHECK(req->text == "192.168.1.50:28000");

    // Backspace edits the current port digit-by-digit instead of clearing on first keystroke.
    SelectRow(m, "Port");
    m.Press(Input::kDecide);
    m.Press(Input::kErase);
    m.Char('5');
    m.Press(Input::kDecide);
    CHECK(m.join_port() == "28005");
    CHECK(m.join_text() == "192.168.1.50:28005");

    // Invalid IP or out-of-range port shows a clear note and keeps the prior value.
    SelectRow(m, "Type a room or address");
    m.Press(Input::kDecide);
    m.Char(' ');
    m.Char('!');
    m.Press(Input::kDecide);
    CHECK(m.join_ip() == "192.168.1.50");
    CHECK(m.view().help.find("valid IP address") != std::string::npos);

    SelectRow(m, "Port");
    m.Press(Input::kDecide);
    for (const char c : std::string("70000")) {
        m.Char(static_cast<unsigned char>(c));
    }
    m.Press(Input::kDecide);
    CHECK(m.join_port() == "28005");
    CHECK(m.view().help.find("1 to 65535") != std::string::npos);

    // Pasting a Same network / VPN line mirrors into IP address and Port as well.
    m.Paste("25.1.2.3:27512 ABCDEF\n");
    CHECK(m.join_ip() == "25.1.2.3");
    CHECK(m.join_port() == "27512");
    CHECK(m.join_text() == "25.1.2.3:27512 ABCDEF");
    // Editing Port keeps any password parsed from that line.
    SelectRow(m, "Port");
    m.Press(Input::kDecide);
    for (const char c : std::string("29000")) {
        m.Char(static_cast<unsigned char>(c));
    }
    m.Press(Input::kDecide);
    CHECK(m.join_text() == "25.1.2.3:29000 ABCDEF");

    // Typing host:port in IP address splits both cleanly.
    SelectRow(m, "Type a room or address");
    m.Press(Input::kDecide);
    for (int i = 0; i < 8; ++i) {
        m.Press(Input::kErase);
    }
    for (const char c : std::string("10.0.0.5:27777")) {
        m.Char(static_cast<unsigned char>(c));
    }
    m.Press(Input::kDecide);
    CHECK(m.join_ip() == "10.0.0.5");
    CHECK(m.join_port() == "27777");
    CHECK(m.join_text() == "10.0.0.5:27777");
}

TEST_CASE("pause tab: Join's Password row: typed or pasted, shown as stars, sent after the address, no default") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kJoin);
    SelectRow(m, "Type a room or address");
    m.Press(Input::kDecide);
    for (const char c : std::string("192.168.1.50:28000")) {
        m.Char(static_cast<unsigned char>(c));
    }
    m.Press(Input::kDecide);
    CHECK(m.join_text() == "192.168.1.50:28000");   // no password is made up ("coop" is gone)
    SelectRow(m, "Password");
    CHECK(m.view().confirm == "Type");
    m.Press(Input::kDecide);
    CHECK(m.typing());
    for (const char c : std::string("Secret7")) {
        m.Char(static_cast<unsigned char>(c));
    }
    CHECK(SelectedValue(m) == "*******_");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.typing());
    CHECK(Selected(m) == "Join");
    CHECK(m.join_text() == "192.168.1.50:28000 Secret7");
    SelectRow(m, "Password");
    CHECK(SelectedValue(m) == "*******");
    SelectRow(m, "Join");
    m.Press(Input::kDecide);
    const auto req = m.TakeRequest();
    REQUIRE(req.has_value());
    CHECK(req->text == "192.168.1.50:28000 Secret7");

    // a space is refused, Esc keeps the old one, a paste goes into the field
    SelectRow(m, "Password");
    m.Press(Input::kDecide);
    m.Char('a');
    m.Char(' ');
    m.Char('b');
    m.Press(Input::kDecide);
    CHECK(m.join_text() == "192.168.1.50:28000 Secret7");
    CHECK(m.view().help.find("no spaces") != std::string::npos);
    m.Press(Input::kDecide);
    m.Char('y');
    m.Press(Input::kBack);
    CHECK(m.join_text() == "192.168.1.50:28000 Secret7");
    m.Press(Input::kDecide);
    CHECK(m.Paste("Other9\n"));
    CHECK_FALSE(m.typing());
    CHECK(m.join_text() == "192.168.1.50:28000 Other9");
    CHECK(Selected(m) == "Join");

    // emptied: no password again
    SelectRow(m, "Password");
    m.Press(Input::kDecide);
    for (int i = 0; i < 6; ++i) {
        m.Press(Input::kErase);
    }
    m.Press(Input::kDecide);
    CHECK(m.join_text() == "192.168.1.50:28000");
}

TEST_CASE("pause tab: Host Port and Settings Port when you host validate, save, and restart hosting when active") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSettings);
    SelectRow(m, "Port when you host");
    CHECK(m.view().confirm == "Type");
    m.Press(Input::kDecide);
    for (const char c : std::string("28500")) {
        CHECK(m.Char(static_cast<unsigned char>(c)));
    }
    m.Press(Input::kDecide);
    CHECK(m.options().host_port == 28500);
    REQUIRE(m.TakeRequest()->kind == Request::Kind::kSave);

    // Back cancels without saving.
    m.Press(Input::kDecide);
    m.Char('1');
    m.Press(Input::kBack);
    CHECK(m.options().host_port == 28500);
    CHECK_FALSE(m.TakeRequest().has_value());

    // Host page while stopped saves without starting host; while hosting, changing port restarts hosting.
    m.Open(Page::kHost);   // (its page: Start hosting hosts)
    CHECK_FALSE(m.TakeRequest().has_value());
    m.SetSession(Session{});
    CHECK_FALSE(Has(m, "Port"));   // (design-menu-ux 3.1: the port is on Connection and Settings > Hosting)

    m.SetSession(Hosting(1));
    m.Open(Page::kConnection);
    SelectRow(m, "Port");
    m.Press(Input::kDecide);
    for (const char c : std::string("28700")) {
        m.Char(static_cast<unsigned char>(c));
    }
    m.Press(Input::kDecide);
    CHECK(m.options().host_port == 28700);
    CHECK(m.TakeRequest()->kind == Request::Kind::kHost);

    // Unchanged or out-of-range port does not restart hosting.
    m.Press(Input::kDecide);
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest().has_value());
    m.Press(Input::kDecide);
    m.Char('0');
    m.Press(Input::kDecide);
    CHECK(m.options().host_port == 28700);
    CHECK_FALSE(m.TakeRequest().has_value());
    CHECK(m.view().help.find("1 to 65535") != std::string::npos);
}

TEST_CASE("pause tab: q and e type into the code and the password, the page stays (Linux report)") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kJoin);
    SelectRow(m, "Type a room or address");
    m.Press(Input::kDecide);
    CHECK(m.typing());
    for (const char c : std::string("queue")) {
        CHECK(m.Char(static_cast<unsigned char>(c)));
    }
    CHECK(m.typing());
    CHECK(m.page() == Page::kJoin);
    m.Press(Input::kDecide);
    CHECK_FALSE(m.typing());
    CHECK(m.join_text() == "queue");   // (a typed bare name stays as typed: Join tries a PC first, then the room)
    // the Password row: the same
    Menu p;
    p.Show(CoopTitleMenu::Options{});
    p.Open(Page::kJoin);
    SelectRow(p, "Type a room or address");
    p.Press(Input::kDecide);
    for (const char c : std::string("10.0.0.2:28000")) {
        p.Char(static_cast<unsigned char>(c));
    }
    p.Press(Input::kDecide);
    SelectRow(p, "Password");
    p.Press(Input::kDecide);
    for (const char c : std::string("qEeQue")) {
        CHECK(p.Char(static_cast<unsigned char>(c)));
    }
    CHECK(p.typing());
    CHECK(p.page() == Page::kJoin);
    CHECK(SelectedValue(p) == "******_");
    p.Press(Input::kDecide);
    CHECK(p.join_text() == "10.0.0.2:28000 qEeQue");
}

// Owner photo 2026-11-19: the Multiplayer tab's value column was empty. Every page row says where it stands and
// carries the page arrow (right), so the cell is never blank.
TEST_CASE("pause tab: every first-page row has a value and the page arrow") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    const View v = m.view();
    REQUIRE(v.rows.size() == 5);
    for (const Row& r : v.rows) {
        CHECK_FALSE(r.value.empty());
        CHECK(r.right);
    }
    CHECK(v.rows[0].value == "Off");
    CHECK(v.rows[1].value == "Off");
}

TEST_CASE("pause tab: a long name is cut on the Settings row so the page arrow keeps its room") {
    Menu m;
    CoopTitleMenu::Options o;
    o.name = "AVeryLongPlayerName";
    m.Show(o);
    CHECK(m.view().rows[4].value == "AVeryLong...");
}

TEST_CASE("pause tab: the Settings row's name is cut on a character, not in the middle of one") {
    Menu m;
    CoopTitleMenu::Options o;
    o.name = "Ab\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9";   // 2 + 8 two-byte letters: byte 9 is mid-letter
    m.Show(o);
    const std::string v = m.view().rows[4].value;
    CHECK(v == "Ab\xC3\xA9\xC3\xA9\xC3\xA9...");   // (byte 9 is inside the fourth letter: the cut steps back to its start)
}

TEST_CASE("pause tab: Settings: the relay and the room name, typed, checked and saved") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSettings);
    SelectRow(m, "Relay");
    m.Press(Input::kDecide);
    CHECK(m.typing());
    for (const char c : std::string("relay.example net:27530")) m.Char(static_cast<unsigned char>(c));   // (no space)
    m.Press(Input::kDecide);
    CHECK(m.options().relay == "relay.examplenet:27530");
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kDecide);   // (a bad port: not kept, and a note says why)
    for (int i = 0; i < 5; ++i) m.Press(Input::kErase);
    for (const char c : std::string("99999")) m.Char(static_cast<unsigned char>(c));
    m.Press(Input::kDecide);
    CHECK(m.options().relay == "relay.examplenet:27530");
    CHECK_FALSE(m.TakeRequest().has_value());
    SelectRow(m, "Room name");
    m.Press(Input::kDecide);
    for (const char c : std::string("forest gang!")) m.Char(static_cast<unsigned char>(c));   // (letters, digits, - _)
    m.Press(Input::kDecide);
    CHECK(m.options().relay_room == "forestgang");
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kDecide);   // (too short: not kept)
    m.Press(Input::kErase);
    for (int i = 0; i < 9; ++i) m.Press(Input::kErase);
    m.Char('a');
    m.Press(Input::kDecide);
    CHECK(m.options().relay_room == "forestgang");
    CHECK_FALSE(m.TakeRequest().has_value());
}

TEST_CASE("pause tab: Customize Link: Your name first, typed on its row, saved, Up and Down round it") {
    Menu m;
    CoopTitleMenu::Options o;
    o.name = "Link";
    m.Show(o);
    m.Open(Page::kCustomize);
    REQUIRE(m.page() == Page::kCustomize);
    CHECK(Selected(m) == "Kokiri Tunic");
    // Up from the first part: Your name; Up again: round to the last part; Down from there: the name again.
    m.Press(Input::kUp);
    CHECK(Selected(m) == "Your name");
    CHECK(m.view().rows[0].value == "Link");
    CHECK(m.view().help_title == "Your name");
    m.Press(Input::kDown);
    CHECK(Selected(m) == "Kokiri Tunic");
    m.Press(Input::kUp);
    m.Press(Input::kUp);
    CHECK(Selected(m) != "Your name");
    CHECK(Selected(m) != "Kokiri Tunic");
    m.Press(Input::kDown);   // (the last part's Down: round to the list's top, its own way)
    m.Press(Input::kUp);
    // A on Your name: typing; Erase and characters; Enter keeps it and asks for a save.
    while (Selected(m) != "Your name") m.Press(Input::kUp);
    m.Press(Input::kDecide);
    CHECK(m.typing());
    CHECK(m.view().typing);
    CHECK(m.view().selected == 0);
    m.Press(Input::kErase);
    m.Char('k');
    m.Char('2');
    CHECK(m.view().rows[0].value == "Link2");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.typing());
    CHECK(m.options().name == "Link2");
    const auto saved = m.TakeRequest();
    REQUIRE(saved);
    CHECK(saved->kind == Request::Kind::kSave);
    // Esc (Back) while typing: the name as it was, no save.
    m.Press(Input::kDecide);
    m.Char('x');
    m.Press(Input::kBack);
    CHECK_FALSE(m.typing());
    CHECK(m.options().name == "Link2");
    CHECK_FALSE(m.TakeRequest());
    CHECK(m.page() == Page::kCustomize);   // (Back ended the typing only)
    // An empty name is not taken.
    m.Press(Input::kDecide);
    for (int i = 0; i < 10; ++i) m.Press(Input::kErase);
    m.Press(Input::kDecide);
    CHECK(m.options().name == "Link2");
    // The mouse: a click on row 0 types the name; a click on a part ends it and picks that part.
    m.Click(0, 0);
    CHECK(m.typing());
    m.Click(2, 0);
    CHECK_FALSE(m.typing());
    m.Select(2);
    CHECK(Selected(m) == "Kokiri Tunic");
    m.Select(0);
    CHECK(Selected(m) == "Your name");
    // In a colour's mixer there is no name row; Back from the list leaves the page.
    m.Select(2);
    m.Press(Input::kDecide);   // (A on a part: its mixer)
    CHECK(m.view().rows[0].name != "Your name");
    m.Press(Input::kBack);     // (the mixer shut)
    CHECK(m.view().rows[0].name == "Your name");
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kMain);
}

namespace {

// A row the page draws: its name at most 30 characters, its value at most 16 (bytes: the words here are ASCII).
bool Fits(const Row& r) {
    return r.name.size() <= 30 && r.value.size() <= 16;
}

const Row* RowNamed(const View& v, const std::string& name) {
    for (const Row& r : v.rows) {
        if (r.name == name) return &r;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("pause tab: Settings: List my room and Auto-rejoin, under Room name, off unless turned on, each saved") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSetHosting);
    const auto names = Names(m);
    const auto room = std::find(names.begin(), names.end(), "Room name");
    REQUIRE(room != names.end());
    REQUIRE(room + 1 < names.end());
    CHECK(room[1] == "List my room");   // (next to the room it lists)
    for (const char* name : {"List my room", "Auto-rejoin"}) {
        if (std::string(name) == "Auto-rejoin") m.Open(Page::kSetGame);   // (Settings > Game)
        const View v = m.view();
        const Row* r = RowNamed(v, name);
        REQUIRE(r != nullptr);
        CHECK(r->kind == RowKind::kToggle);
        CHECK_FALSE(r->on);
        CHECK(Fits(*r));
    }
    SelectRow(m, "List my room");
    CHECK(m.view().help.find("public list") != std::string::npos);
    m.Press(Input::kDecide);   // A flips it
    CHECK(m.options().list_room);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    CHECK(RowNamed(m.view(), "List my room")->on);
    m.Press(Input::kLeft);   // Left off, Right on
    CHECK_FALSE(m.options().list_room);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kRight);
    CHECK(m.options().list_room);
    SelectRow(m, "Auto-rejoin");
    CHECK(m.view().help.find("by itself") != std::string::npos);
    m.Press(Input::kDecide);
    CHECK(m.options().auto_rejoin);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kLeft);
    CHECK_FALSE(m.options().auto_rejoin);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    // "Damage taken": our own, on the Game page; A and Right go up and round, Left down.
    SelectRow(m, "Damage taken");
    CHECK(m.options().damage_taken == 100);
    m.Press(Input::kDecide);
    CHECK(m.options().damage_taken == 125);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kRight);
    m.Press(Input::kRight);
    CHECK(m.options().damage_taken == 50);
    m.Press(Input::kLeft);
    CHECK(m.options().damage_taken == 150);
    // As the files have them; written back as coop-options.ini's lines.
    CoopTitleMenu::Options o;
    o.list_room = true;
    o.auto_rejoin = true;
    Menu n;
    n.Show(o);
    n.Open(Page::kSetHosting);
    CHECK(RowNamed(n.view(), "List my room")->on);
    n.Open(Page::kSetGame);
    CHECK(RowNamed(n.view(), "Auto-rejoin")->on);
    std::string coop_ini, options_ini;
    n.options().Write(coop_ini, options_ini);
    CHECK(options_ini.find("list_room = on") != std::string::npos);
    CHECK(options_ini.find("auto_rejoin = on") != std::string::npos);
}

TEST_CASE("pause tab: Host: the Code row says Starting... until there is a code, None when none could be made") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kHost);
    m.TakeRequest();
    Session s = Hosting(1, "");
    s.code_done = false;
    m.SetSession(s);
    CHECK(m.view().rows[0].name == "Copy invite code");   // (Your game: the code's row first)
    CHECK(m.view().rows[0].value == "Starting...");
    s.code_done = true;
    m.SetSession(s);
    CHECK(m.view().rows[0].value != "Starting...");
    CHECK_FALSE(m.view().rows[0].value.empty());
    s.code = "ABCDE-FGHJK";
    m.SetSession(s);
    CHECK(m.view().rows[0].value == "ABCDE-FGHJK");
    // The title's Host page: the same row, the same words
    m.SetTitle(true);
    s.code.clear();
    s.code_done = false;
    m.SetSession(s);
    CHECK(m.view().rows[0].name == "Code");
    CHECK(m.view().rows[0].value == "Starting...");
    CHECK(m.view().help.find("Starting") == std::string::npos);   // (no status line saying it a second time)
}

TEST_CASE("pause tab: Host: the join password is hidden until A, shown in groups of five, A again hides it") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kHost);   // (its page: Start hosting hosts)
    CHECK_FALSE(m.TakeRequest().has_value());
    Session s = Hosting(1);
    m.SetSession(s);   // (no password: no row)
    m.Open(Page::kWhoCanJoin);   // (design-menu-ux 3.1: Your game > Who can join)
    CHECK(Names(m) == std::vector<std::string>{"Who can join", "Approve joins"});
    s.password = "abcdefghijklmnopqrst";
    m.SetSession(s);
    // design-menu-ux 3.1: Join password (A shows or hides it; shown: Change join password under it)
    CHECK(Names(m) == std::vector<std::string>{"Who can join", "Approve joins", "Join password"});
    SelectRow(m, "Join password");
    CHECK(SelectedValue(m) == "Hidden");
    CHECK(m.view().confirm == "Choose");
    CHECK(Fits(*RowNamed(m.view(), "Join password")));
    m.Press(Input::kDecide);   // shown: ten a line, in fives
    CHECK_FALSE(m.TakeRequest().has_value());
    View v = m.view();
    CHECK(v.rows[2].name == "Join password");
    CHECK(v.rows[2].value == "abcde fghij");
    CHECK(v.rows[3].name.empty());
    CHECK(v.rows[3].value == "klmno pqrst");
    CHECK(v.rows[4].name == "Change join password");
    CHECK(Fits(v.rows[4]));
    CHECK(Selected(m) == "Join password");
    m.Press(Input::kDown);   // A on its second line hides it too, back on the first
    CHECK(SelectedValue(m) == "klmno pqrst");
    m.Press(Input::kDecide);
    CHECK(Selected(m) == "Join password");
    CHECK(SelectedValue(m) == "Hidden");
    // A long one: three lines, the third cut
    s.password = std::string(40, 'x');
    m.SetSession(s);
    m.Press(Input::kDecide);
    v = m.view();
    CHECK(v.rows[2].value == "xxxxx xxxxx");
    CHECK(v.rows[4].value == "xxxxx xxxxx...");
    CHECK(v.rows[5].name == "Change join password");
    for (std::size_t i = 2; i <= 5; ++i) CHECK(Fits(v.rows[i]));
    // Another page, or the menu closed: hidden again
    m.Press(Input::kBack);
    m.Open(Page::kWhoCanJoin);
    CHECK(RowNamed(m.view(), "Join password")->value == "Hidden");
    SelectRow(m, "Join password");
    m.Press(Input::kDecide);
    m.Hide();
    m.Show(CoopTitleMenu::Options{});
    CHECK(RowNamed(m.view(), "Join password")->value == "Hidden");
    // Not while the server starts, nor for a guest
    Session starting;
    starting.state = State::kStarting;
    starting.hosting = true;
    starting.password = "abcde";
    m.SetSession(starting);
    CHECK(RowNamed(m.view(), "Join password") == nullptr);
    CHECK(RowNamed(m.view(), "Change join password") == nullptr);
    Session guest = Joined();
    guest.password = "abcde";
    m.SetSession(guest);
    m.Open(Page::kJoin);
    CHECK(RowNamed(m.view(), "Join password") == nullptr);
}

TEST_CASE("pause tab: Host: Change join password is typed as stars and handed to the host on Enter only") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kHost);
    m.TakeRequest();
    Session s = Hosting(1);
    s.password = "abcdefghijklmnopqrst";
    m.SetSession(s);
    m.Open(Page::kWhoCanJoin);
    SelectRow(m, "Join password");
    m.Press(Input::kDecide);   // (shown: Change join password under it)
    SelectRow(m, "Change join password");
    CHECK(SelectedValue(m) == "Type");
    CHECK(m.view().confirm == "Type");
    m.Press(Input::kDecide);
    REQUIRE(m.typing());
    CHECK(m.view().confirm == "Done");
    for (const char c : std::string("new pass")) m.Char(static_cast<unsigned char>(c));   // (the space is not typed)
    CHECK(SelectedValue(m) == "*******_");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kSetPassword);
    CHECK(r->text == "newpass");
    CHECK_FALSE(m.typing());
    CHECK(SelectedValue(m) == "Type");   // (not kept in the menu)
    s.password = "newpass";   // (the host took it: shown, so the host can give it out)
    m.SetSession(s);
    CHECK(RowNamed(m.view(), "Join password")->value == "newpa ss");
    // Esc, Up or a click elsewhere: dropped, nothing handed
    SelectRow(m, "Change join password");
    m.Press(Input::kDecide);
    m.Char('x');
    m.Press(Input::kBack);
    CHECK_FALSE(m.typing());
    CHECK_FALSE(m.TakeRequest().has_value());
    m.Press(Input::kDecide);
    m.Char('y');
    m.Press(Input::kUp);
    CHECK_FALSE(m.typing());
    CHECK_FALSE(m.TakeRequest().has_value());
    SelectRow(m, "Change join password");
    m.Press(Input::kDecide);
    m.Char('z');
    m.Click(0, 0);
    CHECK_FALSE(m.typing());
    CHECK_FALSE(m.TakeRequest().has_value());
    SelectRow(m, "Change join password");
    CHECK(SelectedValue(m) == "Type");   // (the half-typed one is gone)
    // Enter on nothing: the note says so
    m.Press(Input::kDecide);
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest().has_value());
    CHECK(m.view().help.find("type the new one first") != std::string::npos);
    // Pasted: in place of what was typed, handed on Enter; one with a space is refused
    m.Press(Input::kDecide);
    m.Char('q');
    CHECK(m.Paste("pasted-pw\n"));
    CHECK(m.typing());
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->text == "pasted-pw");
    m.Press(Input::kDecide);
    m.Paste("two words");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest().has_value());
    CHECK(m.view().help.find("no spaces") != std::string::npos);
    // Hosting stops while it is typed: dropped
    m.Press(Input::kDecide);
    m.Char('w');
    m.SetSession(Session{});
    CHECK_FALSE(m.typing());
    CHECK_FALSE(m.TakeRequest().has_value());
}

TEST_CASE("pause tab: Your game: who asks to join is one row, first, to the Lobby's Let in page") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    Session s = Hosting(1);
    m.SetSession(s);
    m.Open(Page::kYourGame);
    CHECK(Selected(m) == "Copy invite code");
    s.asking = {"Saria"};
    m.SetSession(s);
    CHECK(Names(m) == std::vector<std::string>{"Saria asks to join", "Copy invite code", "Players", "Who can join",
                                               "Game rules", "Connection", "Stop hosting"});
    CHECK(Fits(m.view().rows[0]));
    SelectRow(m, "Saria asks to join");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kOpenLobby);
    CHECK(r->text == "let-in");
    // More than one: how many
    s.asking = {"Saria", "Mido", "Darunia"};
    m.SetSession(s);
    CHECK(m.view().rows[0].name == "3 ask to join");
    CHECK(m.view().rows.size() <= 7u);
    // Nobody asks any more: the row goes
    s.asking.clear();
    m.SetSession(s);
    CHECK(Names(m).front() == "Copy invite code");
    // Not while the server starts
    Session starting;
    starting.state = State::kStarting;
    starting.hosting = true;
    starting.asking = {"Saria"};
    m.SetSession(starting);
    CHECK(RowNamed(m.view(), "Saria asks to join") == nullptr);
}

TEST_CASE("pause tab: List options: Refresh asks for the list again and empties it meanwhile") {
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    m.Open(Page::kFind);
    REQUIRE(m.page() == Page::kFind);
    m.SetFound({{"kokiri (Saria)", "1/4", "kokiri", 0, true, "Saria", 1, 4, true, false}}, "");
    CHECK(Names(m) == std::vector<std::string>{"List", "Search", "Show", "Sort", "Refresh"});
    SelectRow(m, "Refresh");
    CHECK(SelectedValue(m) == "Ask again");
    CHECK(m.view().confirm == "Choose");
    CHECK(m.view().help.find("relay") != std::string::npos);
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kRefreshFound);
    CHECK(Selected(m) == "Refresh");
    m.Press(Input::kBack);
    CHECK(Has(m, "Asking the relay..."));
    CHECK_FALSE(Has(m, "kokiri (Saria)"));
    m.SetFound({{"kokiri (Saria)", "1/4", "kokiri", 0, true, "Saria", 1, 4, true, false}}, "");
    CHECK(Has(m, "kokiri (Saria)"));
    // This network's list: its own words
    SelectRow(m, "List options");
    m.Press(Input::kDecide);
    SelectRow(m, "List");
    m.Press(Input::kRight);
    SelectRow(m, "Refresh");
    CHECK(m.view().help.find("listens again") != std::string::npos);
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kRefreshFound);
    m.Press(Input::kBack);
    CHECK(Has(m, "Looking for games..."));
}

TEST_CASE("pause tab: Customize Link with a Character Select character picked says Link's colours wait for Link") {
    Menu m;
    CoopTitleMenu::Options o;
    m.Show(o);
    SelectRow(m, "Customize Link");
    m.Press(Input::kDecide);
    REQUIRE(m.page() == Page::kCustomize);
    REQUIRE(Selected(m) == "Kokiri Tunic");
    const std::string own = m.view().help;
    CHECK_FALSE(own.empty());
    m.SetCharacter(true);
    CHECK(m.view().help == own + " " + Menu::kCharacterNote);   // after the row's own help
    CHECK(m.view().rows[0].name == "Your name");   // the rows stay as they are
    m.SetCharacter(false);
    CHECK(m.view().help == own);
}

TEST_CASE("pause tab: with Character Select's code in the game, Link's colours have one home: his Customize screen") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetSnailHome(true);
    // The main page's row says where, and still opens the page (Your name stays there).
    SelectRow(m, "Customize Link");
    CHECK(RowNamed(m.view(), "Customize Link")->value == "Characters tab");
    CHECK(m.view().help == Menu::kSnailHomeNote);
    m.Press(Input::kDecide);
    REQUIRE(m.page() == Page::kCustomize);
    View v = m.view();
    REQUIRE(v.rows.size() == 2);   // Your name, and the note: no part rows, no second place for the colours
    CHECK(v.rows[0].name == "Your name");
    CHECK(v.rows[1].kind == RowKind::kNote);
    CHECK(v.rows[1].name == Menu::kSnailHomeNote);
    CHECK(v.selected == 0);
    // The pad stays on Your name; nothing reaches the hidden part rows.
    m.Press(Input::kDown);
    m.Press(Input::kRight);
    m.Press(Input::kUp);
    CHECK(m.view().rows.size() == 2);
    CHECK(m.view().selected == 0);
    CHECK_FALSE(m.TakeRequest().has_value());
    m.Select(1);
    m.Click(1, 1);
    CHECK(m.view().rows.size() == 2);
    CHECK_FALSE(m.TakeRequest().has_value());
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kMain);
    // The Settings page has no tunic row of its own then.
    m.Open(Page::kSetYou);
    CHECK(RowNamed(m.view(), "Link's look") == nullptr);
    CHECK(RowNamed(m.view(), "Your name") != nullptr);
    // Without his code: our page is the home, as before.
    m.SetSnailHome(false);
    CHECK(RowNamed(m.view(), "Link's look") != nullptr);
    m.Open(Page::kMain);
    CHECK(RowNamed(m.view(), "Customize Link")->value == "Colours");
}

TEST_CASE("pause tab: Settings: A, Left and Right on Original game (d501ce95: A did nothing on Original)") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSetGame);
    REQUIRE(RowNamed(m.view(), "Original game") != nullptr);
    CHECK(RowNamed(m.view(), "Original game")->kind == RowKind::kToggle);
    CHECK_FALSE(RowNamed(m.view(), "Original game")->on);   // (off unless turned on)
    SelectRow(m, "Original game");
    CHECK(m.view().help.find("as it came") != std::string::npos);
    m.Press(Input::kDecide);   // A flips it, as Left and Right set it
    CHECK(m.options().original_game);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    CHECK(RowNamed(m.view(), "Original game")->on);
    m.Press(Input::kDecide);
    CHECK_FALSE(m.options().original_game);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kRight);
    CHECK(m.options().original_game);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kLeft);
    CHECK_FALSE(m.options().original_game);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    CHECK(RowNamed(m.view(), "Player list") == nullptr);   // (0.11.8's drawn player list size: removed)
}

TEST_CASE("pause tab: Settings: Original game, A flips it and asks for a save") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSettings);
    SelectRow(m, "Original game");
    CHECK_FALSE(m.options().original_game);
    m.Press(Input::kDecide);
    CHECK(m.options().original_game);
    const auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kSave);
}

TEST_CASE("pause tab: the title's Join opens on one list of both kinds, Enter a code after the games, B one step back") {
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    m.SetTitle(true);
    m.Open(Page::kJoin);
    REQUIRE(m.page() == Page::kFind);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kRefreshFound);   // (both lists asked at once)
    // None heard yet: "Looking for games...", the selection on Enter a code or address; no filter rows.
    CHECK(Names(m) == std::vector<std::string>{"Looking for games...", "Enter a code or address"});
    CHECK(Selected(m) == "Enter a code or address");
    CHECK(m.BackLeaves());
    // Both kinds, this network's first; a full one dimmed (fixed) and not pickable.
    Menu::Found lan{"Saria's game", "1/4", "192.168.1.5", 0, true, "Saria", 1, 4, true, false, false};
    Menu::Found pub{"forest-4821 (dauro)", "2/4", "forest-4821", 0, true, "dauro", 2, 4, true, true, true};
    Menu::Found priv{"kokiri (Mido)", "3/4", "kokiri", 0, true, "Mido", 3, 4, true, false, true};
    Menu::Found full{"lost-woods (Link2)", "Full", "lost-woods", 0, false, "Link2", 4, 4, true, true, true};
    m.SetFound({lan, pub, priv, full}, "");
    const View v = m.view();
    REQUIRE(v.rows.size() == 5);
    CHECK(v.rows[0].value == "1/4  This network");
    CHECK(v.rows[1].value == "2/4  Public");
    CHECK(v.rows[2].value == "3/4  Public, password");
    CHECK(v.rows[3].value == "Full");
    CHECK(v.rows[3].fixed);
    CHECK(v.rows[4].name == "Enter a code or address");
    // A public game joins at once.
    SelectRow(m, "forest-4821 (dauro)");
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kJoin);
    // A game with a password: its page, the password and Join; B: the list again.
    m.Open(Page::kJoin);
    (void)m.TakeRequest();
    m.SetFound({lan, pub, priv, full}, "");
    SelectRow(m, "kokiri (Mido)");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kJoin);
    CHECK(Names(m) == std::vector<std::string>{"kokiri (Mido) asks for a password", "Password", "Join"});
    CHECK(Selected(m) == "Password");
    CHECK_FALSE(m.BackLeaves());
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kFind);
    CHECK(m.BackLeaves());
    // Enter a code or address: Paste a code (the clipboard, no typing), Type an address, Join; Password once an
    // address is in.
    SelectRow(m, "Enter a code or address");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kJoin);
    CHECK(Names(m) == std::vector<std::string>{"Paste a code", "Type an address", "Join"});
    SelectRow(m, "Paste a code");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.typing());
    r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kPaste);
    m.Paste("192.168.1.9");
    CHECK(Selected(m) == "Join");
    CHECK_FALSE(m.TakeRequest().has_value());   // (an address waits on Join: it may still need its password)
    // A whole invite code: it joins at once (it holds the address and the password: Join was always the next press)
    SelectRow(m, "Paste a code");
    m.Press(Input::kDecide);
    REQUIRE(m.TakeRequest()->kind == Request::Kind::kPaste);
    m.Paste("ABCDE-FGHJK-LMNPQ-RSTUV-WXYZ2-34567\n");
    r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kJoin);
    CHECK(r->text == "ABCDE-FGHJK-LMNPQ-RSTUV-WXYZ2-34567");
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kFind);
    // Off the title: the overlay's Join page as before.
    m.SetTitle(false);
    m.Open(Page::kJoin);
    CHECK(m.page() == Page::kJoin);
    CHECK(Names(m)[0] == "Paste code and join");
}

TEST_CASE("pause tab: a title row's game name gives way, never its players, kind or words (title-join-shots)") {
    using CoopPauseMenu::TitleGameName;
    using CoopPauseMenu::kTitleRowBytes;
    // Fits: as it is.
    CHECK(TitleGameName("kokiri (Mido)", "Mido", 2 + std::string("3/4  Public").size()) == "kokiri (Mido)");
    // The relay's own public room was cut at its end on the run's list ("...: 0/16..."): the host's name goes first.
    const std::string value = "0/16  Public";
    CHECK(TitleGameName("Squadala public game (squadala)", "squadala", 2 + value.size()) == "Squadala public game");
    // Still too long: the room cut, "..." at its end, the whole row within a button.
    const std::string cut = TitleGameName("a-very-long-room-name-here-and-more (someone)", "someone", 2 + value.size());
    CHECK(cut.size() + 2 + value.size() <= kTitleRowBytes);
    CHECK(cut.substr(cut.size() - 3) == "...");
    // Never inside a letter of more bytes.
    std::string letters;
    for (int i = 0; i < 15; ++i) letters += "\xe7\x8e\xa9";   // (15 letters of 3 bytes)
    const std::string zh = TitleGameName(letters, "", 2 + value.size());
    CHECK((zh.size() - 3) % 3 == 0);

    // On the list and on the password page: the name the list showed (the room's join name can differ), and
    // "asks for a password" whole.
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    m.SetTitle(true);
    m.Open(Page::kJoin);
    (void)m.TakeRequest();
    Menu::Found big{"Squadala public game (squadala)", "0/16", "squadala-public", 0, true, "squadala", 0, 16, true, true,
                    true};
    Menu::Found priv{"kokiri (Mido)", "3/4", "test-kokiri", 0, true, "Mido", 3, 4, true, false, true};
    Menu::Found longpriv{"the-longest-room-name-24 (SomeoneLong)", "1/4", "the-longest-room-name-24", 0, true,
                         "SomeoneLong", 1, 4, true, false, true};
    m.SetFound({big, priv, longpriv}, "");
    CHECK(Names(m)[0] == "Squadala public game");
    CHECK(m.view().rows[0].value == "0/16  Public");
    SelectRow(m, "kokiri (Mido)");
    m.Press(Input::kDecide);
    CHECK(Names(m)[0] == "kokiri (Mido) asks for a password");
    m.Press(Input::kBack);
    m.SetFound({big, priv, longpriv}, "");
    CHECK(Names(m)[2] == "the-longest-ro...");   // (its "1/4  Public, password" whole)
    SelectRow(m, "the-longest-ro...");
    m.Press(Input::kDecide);
    CHECK(Names(m)[0] == "the-longest-room-... asks for a password");
    CHECK(Names(m)[0].size() <= kTitleRowBytes);
}

TEST_CASE("pause tab: the title's Host opens on its choices, hosts on Start hosting, then shows the code and password") {
    Menu m;
    CoopTitleMenu::Options o;
    m.Show(o);
    m.SetTitle(true);
    m.Open(Page::kHost);
    CHECK_FALSE(m.TakeRequest().has_value());   // (not hosted on opening)
    CHECK(Names(m) == std::vector<std::string>{"Who can join", "Players", "Level", "Scale with players", "Start hosting"});
    // (the cursor on Start hosting: one A hosts with the choices as they are, as most hosts want; Up to change them)
    CHECK(Selected(m) == "Start hosting");
    SelectRow(m, "Who can join");
    CHECK(SelectedValue(m) == "Private");
    // (Who can join is the title's toggle: its two cells, Private chosen; no other row has cells)
    CHECK(m.view().rows[0].cells == std::array<std::string, 2>{"Private", "Public"});
    CHECK(m.view().rows[0].cell == 0);
    CHECK(m.view().rows[1].cell == -1);
    CHECK(m.view().rows[2].cell == -1);
    m.Press(Input::kRight);   // (Anyone: the room name row)
    (void)m.TakeRequest();
    CHECK(Names(m) == std::vector<std::string>{"Who can join", "Players", "Room name", "Level", "Scale with players", "Start hosting"});
    CHECK(m.view().rows[0].cell == 1);
    CHECK(SelectedValue(m) == "Public");
    m.Press(Input::kDecide);   // (A flips it back, as the left and right do)
    (void)m.TakeRequest();
    CHECK(m.view().rows[0].cell == 0);
    CHECK(Names(m) == std::vector<std::string>{"Who can join", "Players", "Level", "Scale with players", "Start hosting"});
    m.Press(Input::kRight);
    (void)m.TakeRequest();
    CHECK(m.view().rows[0].cell == 1);
    m.Press(Input::kLeft);
    (void)m.TakeRequest();
    SelectRow(m, "Start hosting");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kHost);
    Session s = Hosting(1, "ABCD-EFGH-IJKL");
    // (hosting: Start hosting went, the cursor lands on Code, whose help warns: DMs only, it holds the address)
    m.SetSession(s);
    CHECK(Selected(m) == "Code");
    CHECK(m.view().help.find("Share it in DMs only") != std::string::npos);
    s.password = "1234567890";
    m.SetSession(s);
    const std::vector<std::string> names = Names(m);
    REQUIRE(names.size() >= 4);
    CHECK(names[0] == "Code");
    CHECK(names[1] == "Password");
    CHECK(names.back() == "Stop hosting");
    CHECK(m.BackLeaves());   // (Back keeps hosting: the Multiplayer rows)
    // A public game: its room and players, no code.
    s.public_game = true;
    s.password.clear();
    m.SetSession(s);
    const std::vector<std::string> pub = Names(m);
    CHECK(pub[0].rfind("Room", 0) == 0);
    CHECK(std::find(pub.begin(), pub.end(), std::string("Code")) == pub.end());
}

// --- Co-op settings' host rows (menu-parity-0119; row 226's audit: PvP, down but not out, join approval and the
// game's kind had no row in the native menu) ---

TEST_CASE("pause tab: Co-op settings' host rows, not in a session: what the next Host uses, each saved") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    // design-menu-ux 3.1: Who can join and Approve joins on Host a game, the rules on its Game rules page
    m.Open(Page::kHost);
    SelectRow(m, "Who can join");
    m.Press(Input::kRight);
    CHECK(m.options().public_game);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kLeft);
    CHECK_FALSE(m.options().public_game);
    (void)m.TakeRequest();
    SelectRow(m, "Approve joins");
    m.Press(Input::kDecide);
    CHECK(m.options().approve_joins);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    SelectRow(m, "Game rules");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kRules);
    // Row 63: Gold Skulltulas, Shared or Not shared, the next Host's (both menus: this model is the overlay's and the
    // game's Co-op settings page's).
    SelectRow(m, "Gold Skulltulas");
    CHECK(RowNamed(m.view(), "Gold Skulltulas")->value == "Shared");
    CHECK(m.view().help.find("Applies at your next Host") != std::string::npos);
    m.Press(Input::kRight);
    CHECK(m.options().gold_own);
    CHECK(RowNamed(m.view(), "Gold Skulltulas")->value == "Not shared");
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kDecide);
    CHECK_FALSE(m.options().gold_own);
    (void)m.TakeRequest();
    SelectRow(m, "PvP");
    m.Press(Input::kRight);
    CHECK(m.options().pvp);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);   // (no session: no chat line, the next Host's)
    CHECK(RowNamed(m.view(), "PvP")->on);
    // Down but not out: the session's rules, so dimmed until one runs; a press says why and asks nothing.
    m.Open(Page::kDownButNotOut);   // (Game rules > Down but not out)
    SelectRow(m, "Down but not out");
    CHECK(RowNamed(m.view(), "Down but not out")->fixed);
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest().has_value());
    CHECK_FALSE(m.NoteLines().empty());
    const auto names = Names(m);
    CHECK(std::find(names.begin(), names.end(), "Bleed-out time") == names.end());
    m.Open(Page::kCommands);
    CHECK(m.HostRulesRow() == 0);   // (another page)
}

TEST_CASE("pause tab: Co-op settings' host rows while hosting: the rules in force, changed by their chat commands") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    Session s = Hosting(2);
    s.rules = true;
    s.pvp = false;
    s.dbno = true;
    s.dbno_bleed_s = 45, s.dbno_revive_tenths = 50, s.dbno_revive_life = 12;
    m.SetSession(s);
    m.Open(Page::kDownButNotOut);   // (design-menu-ux 3.1: Your game > Game rules > Down but not out)
    View v = m.view();
    REQUIRE(RowNamed(v, "Bleed-out time") != nullptr);
    CHECK(RowNamed(v, "Bleed-out time")->value == "45 s");
    CHECK(RowNamed(v, "Revive hold")->value == "5 s");
    CHECK(RowNamed(v, "Revive hearts")->value == "3");
    CHECK_FALSE(RowNamed(v, "Down but not out")->fixed);
    CHECK(RowNamed(v, "Down but not out")->on);
    const auto chat = [&m](Input in) {
        m.Press(in);
        const auto r = m.TakeRequest();
        REQUIRE(r.has_value());
        CHECK(r->kind == Request::Kind::kChat);
        return r->text;
    };
    SelectRow(m, "PvP");
    CHECK(chat(Input::kDecide) == "/pvp on");
    CHECK(m.options().pvp);   // (and the next Host's: the module saves it)
    SelectRow(m, "Bleed-out time");
    CHECK(chat(Input::kRight) == "/dbno time 50");
    CHECK(chat(Input::kLeft) == "/dbno time 40");
    SelectRow(m, "Revive hold");
    CHECK(chat(Input::kLeft) == "/dbno hold 4.5");
    CHECK(chat(Input::kRight) == "/dbno hold 5.5");
    SelectRow(m, "Revive hearts");
    CHECK(chat(Input::kRight) == "/dbno hearts 3.5");
    SelectRow(m, "Down but not out");
    CHECK(chat(Input::kDecide) == "/dbno off");
    // At the ends they go round, as the other choices do.
    s.dbno_bleed_s = 240, s.dbno_revive_tenths = 5, s.dbno_revive_life = 80;
    m.SetSession(s);
    SelectRow(m, "Bleed-out time");
    CHECK(chat(Input::kRight) == "/dbno time 10");
    SelectRow(m, "Revive hold");
    CHECK(chat(Input::kLeft) == "/dbno hold 10");
    SelectRow(m, "Revive hearts");
    CHECK(chat(Input::kRight) == "/dbno hearts 0.5");
    // Off: its values do nothing, so they go.
    s.dbno = false;
    m.SetSession(s);
    const auto names = Names(m);
    CHECK(std::find(names.begin(), names.end(), "Bleed-out time") == names.end());
    CHECK_FALSE(RowNamed(m.view(), "Down but not out")->on);
}

TEST_CASE("pause tab: Co-op settings' host rows in a friend's game: the host's rules dimmed, our next Host's kept") {
    Menu m;
    CoopTitleMenu::Options o;
    o.pvp = false;
    m.Show(o);
    Session s = Joined();
    s.rules = true;
    s.pvp = true;   // (the host turned it on: shown, not our file's off)
    m.SetSession(s);
    m.Open(Page::kRules);   // (design-menu-ux 3.1: Your game > Game rules)
    REQUIRE(RowNamed(m.view(), "PvP") != nullptr);
    CHECK(RowNamed(m.view(), "PvP")->fixed);
    CHECK(RowNamed(m.view(), "PvP")->on);
    m.Open(Page::kDownButNotOut);
    for (const char* name : {"Down but not out", "Bleed-out time", "Revive hold", "Revive hearts"}) {
        REQUIRE(RowNamed(m.view(), name) != nullptr);
        CHECK(RowNamed(m.view(), name)->fixed);
    }
    m.Open(Page::kSharedItems);
    const View v = m.view();
    // The Gold Skulltulas: our own next Host's, still ours to change.
    for (const char* name : {"Gold Skulltulas"}) {
        REQUIRE(RowNamed(v, name) != nullptr);
        CHECK_FALSE(RowNamed(v, name)->fixed);
        SelectRow(m, name);
        CHECK(m.view().help.find("next game you host") != std::string::npos);
        m.Press(Input::kDecide);
        const auto r = m.TakeRequest();
        REQUIRE(r.has_value());
        CHECK(r->kind == Request::Kind::kSave);
    }
    CHECK(m.options().gold_own);
    SelectRow(m, "Gold Skulltulas");
    CHECK(m.view().help.find("This game: Shared.") != std::string::npos);   // (the session's, from the host)
    for (const char* name : {"PvP", "Down but not out", "Revive hold"}) {
        SelectRow(m, name);
        for (const Input in : {Input::kDecide, Input::kLeft, Input::kRight}) {
            m.Press(in);
            CHECK_FALSE(m.TakeRequest().has_value());
        }
        CHECK(m.view().help.find("Only the host") != std::string::npos);
    }
    CHECK_FALSE(m.options().pvp);   // (a guest's file untouched)
}

TEST_CASE("pause tab: Difficulty rows: Easy, Normal, Hard, Custom, the scaling apart") {
    using CoopDifficulty::Choice;
    using CoopDifficulty::Preset;
    Choice c;   // (the server's start: Normal, scaled)
    CHECK(DifficultyIndex(c) == 1);
    // Each row's choice, and round both ways; the scaling stays as it was.
    CHECK(DifficultyAt(c, 0).preset == Preset::easy);
    CHECK(DifficultyAt(c, 2).preset == Preset::hard);
    CHECK(DifficultyAt(c, 2).auto_scale);
    CHECK(DifficultyAt(c, 4).preset == Preset::easy);   // (past Custom: Easy)
    CHECK(DifficultyAt(c, -1).preset == Preset::custom);
    // Custom from Hard starts at Hard's values (the sliders open where the level is).
    const Choice custom = DifficultyAt(DifficultyAt(c, 2), 3);
    CHECK(custom.preset == Preset::custom);
    CHECK(custom.custom.hp_pct == 200);
    CHECK(custom.custom.damage_pct == 150);
    CHECK(custom.custom.count_pct == 150);
    for (int i = 0; i < kDifficultyRows; ++i) {
        CHECK(DifficultyIndex(DifficultyAt(c, i)) == i);
    }
}

TEST_CASE("pause tab: Settings: Difficulty: the host changes it, the sliders under Custom, guests and solo see it") {
    using CoopDifficulty::Preset;
    DifficultyState st;
    st.connected = true;
    st.can_edit = true;
    st.choice.auto_scale = false;   // the host chose Normal
    st.values = {};
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetSession(Hosting(2));
    m.SetDifficulty(st, 2);
    m.Open(Page::kRules);   // (design-menu-ux 3.1: Game rules > Difficulty, its own page)
    CHECK(RowNamed(m.view(), "Difficulty")->value == "Normal");
    m.Open(Page::kDifficulty);
    REQUIRE(RowNamed(m.view(), "Level") != nullptr);
    CHECK(RowNamed(m.view(), "Level")->value == "Normal");
    CHECK(RowNamed(m.view(), "Level")->kind == RowKind::kChoice);
    CHECK_FALSE(RowNamed(m.view(), "Level")->fixed);
    CHECK(RowNamed(m.view(), "Enemy life") == nullptr);   // (not Custom)
    SelectRow(m, "Level");
    CHECK(m.view().help.find("life 100%, damage 100%, enemies 100%") != std::string::npos);
    m.Press(Input::kRight);   // Normal -> Hard
    auto r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kDifficulty);
    auto asked = CoopDifficulty::ParseChoice(r->text);
    REQUIRE(asked);
    CHECK(asked->preset == Preset::hard);
    CHECK_FALSE(asked->auto_scale);   // (the level leaves the scaling alone)
    CHECK(SelectedValue(m) == "Hard");   // (shown until the server says it)
    m.SetDifficulty(st, 2);              // (the server has not said it yet: still Hard)
    CHECK(SelectedValue(m) == "Hard");
    m.Press(Input::kRight);              // Hard -> Custom, at Hard's values
    r = m.TakeRequest();
    REQUIRE(r);
    asked = CoopDifficulty::ParseChoice(r->text);
    REQUIRE(asked);
    CHECK(asked->preset == Preset::custom);
    CHECK(asked->custom.hp_pct == 200);
    // The server says it: what is in force on this page, the sliders on Custom values.
    st.choice = *asked;
    st.values = coop::protocol::clamp_difficulty(asked->custom);
    m.SetDifficulty(st, 2);
    for (const char* name : {"Level", "Scale with players", "In force: enemies", "In force: bosses", "Custom values"}) {
        INFO(name);
        REQUIRE(RowNamed(m.view(), name) != nullptr);
        CHECK(Fits(*RowNamed(m.view(), name)));
    }
    CHECK(RowNamed(m.view(), "In force: enemies")->value == "200% / 150%");
    CHECK(RowNamed(m.view(), "In force: bosses")->fixed);
    SelectRow(m, "Custom values");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kCustomDifficulty);
    const View v = m.view();
    for (const char* name : {"Enemy life", "Enemy damage", "Enemies", "Boss life", "Boss damage"}) {
        INFO(name);
        REQUIRE(RowNamed(v, name) != nullptr);
        CHECK(Fits(*RowNamed(v, name)));
    }
    CHECK(RowNamed(v, "Enemy life")->value == "200%");
    CHECK(RowNamed(v, "Enemies")->value == "150%");
    SelectRow(m, "Enemy life");
    m.Press(Input::kLeft);   // 200 -> 175
    r = m.TakeRequest();
    REQUIRE(r);
    asked = CoopDifficulty::ParseChoice(r->text);
    REQUIRE(asked);
    CHECK(asked->custom.hp_pct == 175);
    CHECK(asked->custom.damage_pct == 150);
    CHECK(asked->custom.boss_hp_pct == 175);   // (it followed: the two were the same)
    CHECK(SelectedValue(m) == "175%");
    SelectRow(m, "Boss life");
    m.Press(Input::kRight);   // its own from here
    SelectRow(m, "Enemy life");
    m.Press(Input::kLeft);
    r = m.TakeRequest();
    REQUIRE(r);
    asked = CoopDifficulty::ParseChoice(r->text);
    REQUIRE(asked);
    CHECK(asked->custom.hp_pct == 150);
    CHECK(asked->custom.boss_hp_pct == 200);
    SelectRow(m, "Boss life");
    m.Press(Input::kDecide);   // A steps a boss row up, as the enemy rows
    r = m.TakeRequest();
    REQUIRE(r);
    asked = CoopDifficulty::ParseChoice(r->text);
    REQUIRE(asked);
    CHECK(asked->custom.boss_hp_pct == 225);
    SelectRow(m, "Enemies");
    for (int i = 0; i < 10; ++i) {   // (to its end, 300%: no request past it)
        m.Press(Input::kRight);
        (void)m.TakeRequest();
    }
    CHECK(SelectedValue(m) == "300%");
    m.Press(Input::kRight);
    CHECK_FALSE(m.TakeRequest());
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kDifficulty);

    // A guest: the host's choice, dimmed, nothing asked.
    DifficultyState guest = st;
    guest.can_edit = false;
    Menu g;
    g.Show(CoopTitleMenu::Options{});
    g.SetSession(Joined());
    g.SetDifficulty(guest, 2);
    g.Open(Page::kDifficulty);
    REQUIRE(RowNamed(g.view(), "Level") != nullptr);
    CHECK(RowNamed(g.view(), "Level")->fixed);
    CHECK(RowNamed(g.view(), "Level")->value == "Custom");
    CHECK(RowNamed(g.view(), "Custom values") == nullptr);
    REQUIRE(RowNamed(g.view(), "In force: bosses") != nullptr);
    SelectRow(g, "Level");
    CHECK(g.view().help.find("Only the host can change it") != std::string::npos);
    CHECK(g.view().help.find("life 200%") != std::string::npos);
    g.Press(Input::kRight);
    g.Press(Input::kDecide);
    CHECK_FALSE(g.TakeRequest());

    // Solo (co-op idle): the next lobby's choice (Host settings is the lobby-creation step): Normal, scaled, until picked.
    Menu s;
    s.Show(CoopTitleMenu::Options{});
    s.Open(Page::kDifficulty);
    REQUIRE(RowNamed(s.view(), "Level") != nullptr);
    CHECK_FALSE(RowNamed(s.view(), "Level")->fixed);
    CHECK(RowNamed(s.view(), "Level")->value == "Normal");
    REQUIRE(RowNamed(s.view(), "Scale with players") != nullptr);
    CHECK(RowNamed(s.view(), "Scale with players")->value == "On");
    CHECK(Fits(*RowNamed(s.view(), "Scale with players")));
    SelectRow(s, "Level");
    CHECK(s.view().help.find("For the game you host") != std::string::npos);
    s.Press(Input::kRight);
    r = s.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kDifficulty);
    asked = CoopDifficulty::ParseChoice(r->text);
    REQUIRE(asked);
    CHECK(asked->auto_scale);
    CHECK(asked->preset == Preset::hard);
    SelectRow(s, "Scale with players");
    s.Press(Input::kLeft);
    r = s.TakeRequest();
    REQUIRE(r);
    asked = CoopDifficulty::ParseChoice(r->text);
    REQUIRE(asked);
    CHECK_FALSE(asked->auto_scale);
}

// The owner (2026-11-25): difficulty is picked when making the lobby. The Host pages (the title's and the pause
// menu's) offer it before Start hosting; it is this player's next lobby's (DifficultyState::next, the kept choice),
// the module gives it to the server (HosCoopHostOptions::difficulty) and the game lists show it.
TEST_CASE("pause tab: Host page: the lobby's Difficulty is picked before Start hosting, Custom with its sliders") {
    using CoopDifficulty::Preset;
    for (const bool title : {false, true}) {
        INFO(title);
        Menu m;
        m.Show(CoopTitleMenu::Options{});
        if (title) m.SetTitle(true);
        DifficultyState st;   // (no session)
        st.next.auto_scale = false;
        st.next.preset = Preset::hard;
        m.SetDifficulty(st, 1);
        m.Open(Page::kHost);
        if (!title) m.Open(Page::kDifficulty);   // (the pause menu: Host a game > Game rules > Difficulty page)
        const auto names = Names(m);
        const auto diff = std::find(names.begin(), names.end(), "Level");
        REQUIRE(diff != names.end());
        if (title) {
            CHECK(std::find(diff, names.end(), "Start hosting") != names.end());   // (picked before the start)
        }
        REQUIRE(RowNamed(m.view(), "Level") != nullptr);
        CHECK(RowNamed(m.view(), "Level")->value == "Hard");
        CHECK_FALSE(RowNamed(m.view(), "Level")->fixed);
        CHECK(Fits(*RowNamed(m.view(), "Level")));
        SelectRow(m, "Level");
        m.Press(Input::kRight);   // Hard -> Custom, at Hard's values
        auto r = m.TakeRequest();
        REQUIRE(r);
        CHECK(r->kind == Request::Kind::kDifficulty);
        auto asked = CoopDifficulty::ParseChoice(r->text);
        REQUIRE(asked);
        CHECK(asked->preset == Preset::custom);
        CHECK(asked->custom.hp_pct == 200);
        CHECK(SelectedValue(m) == "Custom");   // (shown until the module has kept it)
        st.next = *asked;
        m.SetDifficulty(st, 1);
        const Page from = m.page();
        REQUIRE(RowNamed(m.view(), "Custom values") != nullptr);
        CHECK(Fits(*RowNamed(m.view(), "Custom values")));
        SelectRow(m, "Custom values");
        m.Press(Input::kDecide);
        CHECK(m.page() == Page::kCustomDifficulty);
        for (const char* name : {"Enemy life", "Enemy damage", "Enemies", "Boss life", "Boss damage"}) {
            INFO(name);
            REQUIRE(RowNamed(m.view(), name) != nullptr);
            CHECK(Fits(*RowNamed(m.view(), name)));
        }
        CHECK(RowNamed(m.view(), "Enemy life")->value == "200%");
        m.Press(Input::kBack);
        CHECK(m.page() == from);
    }
    // Hosting: the title's Host page is the code and Stop; the lobby's difficulty is the session's then.
    Menu h;
    h.Show(CoopTitleMenu::Options{});
    h.SetTitle(true);
    h.SetSession(Hosting(1));
    h.Open(Page::kHost);
    CHECK(RowNamed(h.view(), "Level") == nullptr);
}

TEST_CASE("pause tab: Settings: Character by age shows only with the mod, then the two rows pick round the list") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSettings);
    CHECK(Has(m, "Character by age") == false);   // (no mod: no rows)
    m.SetCharacterAges(true, false, -1, -1, {{0, "Link"}, {2, "Saria"}, {8, "Zelda"}});
    SelectRow(m, "Character by age");
    CHECK(Has(m, "As a child") == false);   // (off: the two rows are hidden)
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kCharAges);
    CHECK(r->text == "on");
    m.SetCharacterAges(true, true, -1, 2, {{0, "Link"}, {2, "Saria"}, {8, "Zelda"}});
    SelectRow(m, "As a child");
    CHECK(SelectedValue(m) == "Not set");
    m.Press(Input::kRight);   // (not set counts as the first: Link, so the next is Saria)
    r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kCharAges);
    CHECK(r->text == "child=2");
    CHECK(SelectedValue(m) == "Saria");
    m.Press(Input::kLeft);
    CHECK(m.TakeRequest()->text == "child=0");
    CHECK(SelectedValue(m) == "Link");
    m.Press(Input::kLeft);   // (round: Link back to the last)
    CHECK(m.TakeRequest()->text == "child=8");
    SelectRow(m, "As an adult");
    CHECK(SelectedValue(m) == "Saria");
    m.Press(Input::kRight);
    CHECK(m.TakeRequest()->text == "adult=8");
    SelectRow(m, "Character by age");
    m.Press(Input::kLeft);
    CHECK(m.TakeRequest()->text == "off");
}

TEST_CASE("pause menu: every page has the word the play-test bridge's coop_menu member shows") {
    CHECK(std::string(PageWord(Page::kMain)) == "main");
    CHECK(std::string(PageWord(Page::kCustomize)) == "customize");
    CHECK(std::string(PageWord(Page::kFind)) == "find");
    CHECK(std::string(PageWord(Page::kSetYou)) == "set-you");   // (G2b: words with '-', as kMenuPages has them)
    for (const Page p : {Page::kMain, Page::kHost, Page::kJoin, Page::kLocal, Page::kSettings, Page::kCommands,
                         Page::kCustomize, Page::kFind, Page::kYourGame, Page::kInvite, Page::kConnection, Page::kRules,
                         Page::kQuestion, Page::kSetYou, Page::kSetVoice, Page::kSetControls, Page::kSetMap,
                         Page::kSetHosting, Page::kSetGame, Page::kWhoCanJoin, Page::kDownButNotOut,
                         Page::kSharedItems, Page::kDifficulty, Page::kGameModes}) {
        CHECK(std::string(PageWord(p)) != "unknown");
    }
}

TEST_CASE("pause tab: Settings: Shared floor switches, on unless turned off, kept in coop-options.ini") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSettings);
    SelectRow(m, "Shared floor switches");
    m.Press(Input::kLeft);
    CHECK_FALSE(m.options().floor_switches);
    std::string coop, options;
    m.options().Write(coop, options);
    CHECK(options.find("floor_switches = off") != std::string::npos);
    CHECK_FALSE(CoopTitleMenu::Options::Read(coop, options).floor_switches);
    m.Press(Input::kRight);
    CHECK(m.options().floor_switches);
    coop.clear();
    options.clear();
    m.options().Write(coop, options);
    CHECK(options.find("floor_switches") == std::string::npos);  // on: no line
    CHECK(CoopTitleMenu::Options::Read(coop, options).floor_switches);
}

TEST_CASE("pause tab: Settings: World never pauses, on unless turned off, kept in coop-options.ini") {
    CHECK(CoopTitleMenu::Options::Read("", "").pause_world);   // (no line: on, owner 2026-11-29)
    CHECK(CoopTitleMenu::Options::Read("", "pause_world = on\n").pause_world);   // (a 0.13.0 rc's line: still on)
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    CHECK(m.options().pause_world);
    m.Open(Page::kSettings);
    SelectRow(m, "World never pauses");
    CHECK(m.view().help.rfind("On: in a game you host, the world keeps going in menus, talks and cutscenes", 0) == 0);
    CHECK(m.view().help.find("not while you read") != std::string::npos);   // (design-pause-run-v2 owner question 1)
    CHECK(m.view().help.size() <= 160);   // (the caption's room)
    m.Press(Input::kLeft);
    CHECK_FALSE(m.options().pause_world);
    CHECK(m.view().help.rfind("Off: menus, talks and cutscenes stop your world", 0) == 0);
    CHECK(m.view().help.size() <= 160);
    std::string coop, options;
    m.options().Write(coop, options);
    CHECK(options.find("pause_world = off") != std::string::npos);
    CHECK_FALSE(CoopTitleMenu::Options::Read(coop, options).pause_world);
    m.Press(Input::kRight);
    CHECK(m.options().pause_world);
    coop.clear();
    options.clear();
    m.options().Write(coop, options);
    CHECK(options.find("pause_world") == std::string::npos);  // on: no line
    CHECK(CoopTitleMenu::Options::Read(coop, options).pause_world);
    m.Press(Input::kRight);   // (the next Host's choice stays on for the session part below)
    // A host live in a session whose next Host differs: the session keeps its setting until the next Host.
    Session s = Hosting(2);
    s.rules = true;
    s.pause_world = false;
    m.SetSession(s);
    SelectRow(m, "World never pauses");
    REQUIRE(m.options().pause_world);
    CHECK(m.view().help.rfind("Applies at your next Host: stop hosting", 0) == 0);
    CHECK(m.view().help.find("This game: Off.") != std::string::npos);
    // A guest reads the session's state.
    Session g = Joined();
    g.rules = true;
    g.pause_world = true;
    m.SetSession(g);
    SelectRow(m, "World never pauses");
    CHECK(m.view().help.find("This game: On.") != std::string::npos);
}

TEST_CASE("pause tab: Settings: Wait for the party, on unless turned off, kept in coop-options.ini") {
    CHECK(CoopTitleMenu::Options::Read("", "").party_wait);   // (no line: on, owner 2026-11-29)
    CHECK(CoopTitleMenu::Options::Read("", "party_wait = on\n").party_wait);   // (a 0.13.0 rc's line: still on)
    CHECK_FALSE(CoopTitleMenu::Options::Read("", "party_wait = off\n").party_wait);
    CoopTitleMenu::Options o;
    CHECK(o.party_wait);
    std::string coop, options;
    o.Write(coop, options);
    CHECK(options.find("party_wait") == std::string::npos);   // on: no line
    o.party_wait = false;
    o.Write(coop, options);
    CHECK(options.find("party_wait = off") != std::string::npos);
    CHECK_FALSE(CoopTitleMenu::Options::Read(coop, options).party_wait);
    o.party_wait = true;
    o.Write(coop, options);
    CHECK(options.find("# party_wait = off") != std::string::npos);   // (on again: the host's off line commented out)
    CHECK(CoopTitleMenu::Options::Read(coop, options).party_wait);
}

TEST_CASE("pause tab: Settings: Shared floor switches says race mode shares none, chosen or in the session") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSettings);
    SelectRow(m, "Shared floor switches");
    CHECK(m.view().help.find("Race mode") == std::string::npos);
    CHECK(m.view().help.rfind("On: another player", 0) == 0);
    SelectRow(m, "Race mode");
    m.Press(Input::kRight);   // race mode chosen for the next Host
    REQUIRE(m.options().race);
    SelectRow(m, "Shared floor switches");
    CHECK(m.view().help.rfind("Race mode is on, so floor switches are not shared", 0) == 0);
    SelectRow(m, "Race mode");
    m.Press(Input::kLeft);
    // A host in a race session whose own next choice is no race: the session's mode decides, and no "stop
    // hosting, then start again" (that would not share them in this game's mode).
    Session s = Hosting(2);
    s.rules = true;
    s.race = true;
    s.floor_switches = true;
    m.SetSession(s);
    SelectRow(m, "Shared floor switches");
    CHECK(m.view().help.rfind("Race mode is on, so floor switches are not shared", 0) == 0);
    CHECK(m.view().help.find("stop hosting") == std::string::npos);
    CHECK(m.view().help.size() <= 160);   // (the caption's room: a longer help is cut)
    // A guest there reads the session's state.
    Session g = Joined();
    g.rules = true;
    g.race = true;
    g.floor_switches = true;
    m.SetSession(g);
    SelectRow(m, "Shared floor switches");
    CHECK(m.view().help.find("This game: Off (race mode).") != std::string::npos);
    // A host live in a session with no race whose next Host is a race: the next-Host part follows the choice (a
    // race shares none), the "This game:" part the session.
    s.race = false;
    m.SetSession(s);
    SelectRow(m, "Race mode");
    m.Press(Input::kRight);
    REQUIRE(m.options().race);
    SelectRow(m, "Shared floor switches");
    CHECK(m.view().help.rfind("Race mode is on, so floor switches are not shared", 0) == 0);
    CHECK(m.view().help.find("This game: On.") != std::string::npos);
    CHECK(m.view().help.find("holds it down") == std::string::npos);
    CHECK(m.view().help.size() <= 160);
}

TEST_CASE("pause tab: Settings: Gold Skulltulas says race mode shares none, chosen or in the session") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSettings);
    SelectRow(m, "Gold Skulltulas");
    CHECK(m.view().help.rfind("Shared: a kill drops the token", 0) == 0);
    SelectRow(m, "Race mode");
    m.Press(Input::kRight);   // race mode chosen for the next Host
    REQUIRE(m.options().race);
    SelectRow(m, "Gold Skulltulas");
    CHECK(m.view().help.rfind("Race mode is on, so Gold Skulltulas are not shared", 0) == 0);
    // Live in a session with no race, next Host a race: the note, and this game's own state.
    Session s = Hosting(2);
    s.rules = true;
    m.SetSession(s);
    SelectRow(m, "Gold Skulltulas");
    CHECK(m.view().help.rfind("Race mode is on, so Gold Skulltulas are not shared", 0) == 0);
    CHECK(m.view().help.find("This game: Shared.") != std::string::npos);
    CHECK(m.view().help.size() <= 160);
    // A race session whose next choice is no race (and Gold Skulltulas set to differ): the session's race decides,
    // no "stop hosting" advice.
    SelectRow(m, "Race mode");
    m.Press(Input::kLeft);
    REQUIRE_FALSE(m.options().race);
    SelectRow(m, "Gold Skulltulas");
    m.Press(Input::kRight);
    s.race = true;
    m.SetSession(s);
    SelectRow(m, "Gold Skulltulas");
    CHECK(m.view().help.rfind("Race mode is on, so Gold Skulltulas are not shared", 0) == 0);
    CHECK(m.view().help.find("This game: Not shared (race mode).") != std::string::npos);
    CHECK(m.view().help.find("stop hosting") == std::string::npos);
    CHECK(m.view().help.size() <= 160);
    // A guest there reads the session's state.
    Session g = Joined();
    g.rules = true;
    g.race = true;
    m.SetSession(g);
    SelectRow(m, "Gold Skulltulas");
    CHECK(m.view().help.find("This game: Not shared (race mode).") != std::string::npos);
    CHECK(m.view().help.size() <= 160);
}

TEST_CASE("pause tab: BackTaken says what a Back would do, on every page (Hookshot's menu is answered from it, row 279)") {
    for (const bool title : {false, true}) {
        for (const Page page : {Page::kMain, Page::kHost, Page::kJoin, Page::kLocal, Page::kSettings, Page::kCommands,
                                Page::kCustomize, Page::kFind}) {
            CAPTURE(static_cast<int>(page));
            CAPTURE(title);
            Menu m;
            m.SetTitle(title);
            m.Show(CoopTitleMenu::Options{});
            m.Open(page);
            while (m.TakeRequest()) {
            }
            const bool predicted = m.BackTaken();
            CHECK(m.Press(Input::kBack) == predicted);
        }
    }
}

TEST_CASE("pause tab: Settings: row 229, the Voice rows say when the microphone reaches nobody") {
    using CoopPauseMenu::MicWords;
    CHECK(MicWords("", {"A"}, "") == "Default");
    CHECK(MicWords("", {"A"}, "(Off in Longshot)") == "Default (Off in Longshot)");
    CHECK(MicWords("A", {}, "(only silence)") == "A (not connected)");   // the name says it already
    CHECK(MicWords("A", {"A"}, "(not connected)") == "A");
    Menu m;
    CoopTitleMenu::Options o;
    o.voice = true;
    m.Show(o);
    m.Open(Page::kSettings);
    m.SetMicrophones(std::vector<std::string>{"Webcam"});
    SelectRow(m, "Proximity voice chat");
    const std::string plain = m.view().help;
    m.SetVoiceStatus("(Off in Longshot)", "Voice chat: the others hear nothing.");
    CHECK(Selected(m) == "Proximity voice chat");   // the cursor stays
    CHECK(m.view().help.find("Voice chat: the others hear nothing.") != std::string::npos);
    CHECK(m.view().help.find(plain) == 0);   // after the row's own help
    auto names = Names(m);
    const auto at = std::find(names.begin(), names.end(), "Microphone");
    REQUIRE(at != names.end());
    CHECK(m.view().rows[static_cast<std::size_t>(at - names.begin())].value == "Default (Off in Longshot)");
    m.SetVoiceStatus("", "");
    CHECK(m.view().help == plain);
}

// design-longshot4-ui 0028: with Longshot's Skip title screen on, the title (its Host and Join) is passed by: the
// Settings page's first lines say where Host and Join are; the cursor stays on its row; each line fits a title button.
TEST_CASE("pause tab: Settings: Skip title screen on, two lines say Host and Join are in the pause menu") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSettings);
    const auto plain = Names(m);
    SelectRow(m, "Hosting");
    m.SetSkipTitle(true);
    CHECK(Selected(m) == "Hosting");   // the cursor stays
    auto names = Names(m);
    REQUIRE(names.size() == plain.size() + 2);
    CHECK(names[0] == CoopPauseMenu::kSkipTitleNotes[0]);
    CHECK(names[1] == CoopPauseMenu::kSkipTitleNotes[1]);
    CHECK(m.view().rows[0].kind == CoopPauseMenu::RowKind::kNote);
    for (const char* line : CoopPauseMenu::kSkipTitleNotes) CHECK(std::string(line).size() <= CoopPauseMenu::kTitleRowBytes);
    m.SetSkipTitle(false);
    CHECK(Names(m) == plain);
    CHECK(Selected(m) == "Hosting");
    m.SetSkipTitle(true);
    m.Open(Page::kMain);
    for (const auto& n : Names(m)) CHECK(n != CoopPauseMenu::kSkipTitleNotes[0]);   // (the Settings page only)
}

// defaults-0130: coop-options.ini reconnect (on unless off; Write never adds a line) and upnp = no in the in-game Host.
TEST_CASE("co-op settings: reconnect on unless turned off, the in-game Host's router forward follows upnp") {
    using CoopTitleMenu::Options;
    CHECK(Options::Read("", "").reconnect);
    CHECK(Options::Read("", "reconnect = on").reconnect);
    CHECK_FALSE(Options::Read("", "reconnect = off").reconnect);
    CHECK_FALSE(Options::Read("", "reconnect = 0").reconnect);
    std::string coop_ini, options_ini;
    Options::Read("", "").Write(coop_ini, options_ini);
    CHECK(options_ini.find("reconnect") == std::string::npos);
    std::string kept = "reconnect = off", coop2;
    Options::Read("", kept).Write(coop2, kept);
    CHECK(kept.find("reconnect = off") != std::string::npos);   // (the player's line stays)
    CHECK(Options::Read("", "").HostAsksRouter(false));
    CHECK_FALSE(Options::Read("", "").HostAsksRouter(true));        // (the autotest's host: never)
    CHECK_FALSE(Options::Read("", "upnp = no").HostAsksRouter(false));
}

// Seed gate (docs/seed-gate.md): a join refused for the randomizer seed, its offer on the Join page.
TEST_CASE("pause tab: seed gate: the question's lines are notes, Yes the one row, Back is No") {
    Menu m;
    m.Show({});
    SeedOffer o;
    o.lines = {"Saria is playing a randomizer seed.", "Is this okay?", ""};
    o.yes = "Yes";
    m.SetSeedOffer(o);
    CHECK(m.page() == Page::kJoin);
    CHECK(Names(m) == std::vector<std::string>{"Saria is playing a randomizer seed.", "Is this okay?", "", "Yes"});
    CHECK(Selected(m) == "Yes");   // (one press says Yes)
    View v = m.view();
    CHECK(v.rows[0].kind == RowKind::kNote);
    CHECK(v.rows[2].kind == RowKind::kNote);
    CHECK(v.rows[0].own_name);   // (the module's words: never looked up)
    CHECK(v.help.empty());       // (nothing in the help line: nothing pages)
    CHECK_FALSE(m.BackLeaves());
    m.Press(Input::kDown);
    CHECK(Selected(m) == "Yes");   // (the notes are never selected)
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kSeedYes);

    // Building: notes only, nothing to press; Back does nothing then.
    SeedOffer working;
    working.state = SeedOffer::State::kWorking;
    working.lines = {"Seed: ABC", "Settings: default", "Building the randomizer seed.", "Please wait..."};
    m.SetSeedOffer(working);
    CHECK(Names(m) == working.lines);
    CHECK(m.view().selected == -1);
    m.Press(Input::kBack);
    CHECK_FALSE(m.TakeRequest());
    CHECK(m.seed_offer().has_value());

    // Done: Okay the one row, chosen; it asks to close the game, and so does Back.
    SeedOffer done;
    done.state = SeedOffer::State::kDone;
    done.lines = {"The randomizer seed has been built,", "and Squadala will now close.", ""};
    m.SetSeedOffer(done);
    CHECK(Names(m) == std::vector<std::string>{"The randomizer seed has been built,", "and Squadala will now close.", "",
                                               "Okay"});
    CHECK(Selected(m) == "Okay");
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kSeedOk);
    m.Press(Input::kBack);   // (Back closes the game too, as Okay)
    r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kSeedOk);
}

TEST_CASE("pause tab: seed gate: a failure says why in the help line, and Back drops it, no Yes: Back only") {
    Menu m;
    m.Show({});
    SeedOffer failed;
    failed.state = SeedOffer::State::kFailed;
    failed.lines = {"The seed could not be built.", ""};
    failed.help = "OOTRR is missing";
    m.SetSeedOffer(failed);
    CHECK(Names(m) == failed.lines);
    CHECK(m.view().help == "OOTRR is missing");
    m.Press(Input::kBack);
    auto r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kSeedNo);
    CHECK_FALSE(m.seed_offer().has_value());
    CHECK(m.page() == Page::kJoin);

    SeedOffer hand;
    hand.lines = {"Saria is playing a hand-made seed.", ""};
    m.SetSeedOffer(hand);
    CHECK(Names(m) == hand.lines);
    m.Press(Input::kBack);
    r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kSeedNo);
}

TEST_CASE("pause tab: seed gate: off the title the rows' values and the longer help, on the title the plain rows") {
    Menu m;
    m.Show({});
    SeedOffer o;
    o.lines = {"Saria is playing a randomizer.", ""};
    o.yes = "Yes";
    o.value = "Build the Seed";
    o.menu_help = "This will begin the seed building process. Please stay on this screen for a minute or two.";
    m.SetSeedOffer(o);
    View v = m.view();
    REQUIRE(v.rows.size() == 3);
    CHECK(v.rows[2].name == "Yes");
    CHECK(v.rows[2].value == "Build the Seed");
    CHECK(v.rows[2].own_value);
    CHECK(v.help == o.menu_help);

    SeedOffer done;
    done.state = SeedOffer::State::kDone;
    done.lines = {"Squadala will now close.", ""};
    done.value = "Close Squadala";
    done.menu_help = "The seed ABC has been built, and will be active the next time you launch Squadala.";
    m.SetSeedOffer(done);
    CHECK(m.view().rows[2].value == "Close Squadala");
    CHECK(m.view().help == done.menu_help);

    Menu title;   // (the title's own pages: SetTitle, as every page's title rows)
    title.SetTitle(true);
    title.Show({});
    title.SetSeedOffer(o);
    v = title.view();
    CHECK(v.rows[2].value.empty());
    CHECK(v.help.empty());
}

// ---- design-menu-ux G2: the tree's pages, per state ----

namespace {

Session StateOf(State st, bool host) {
    Session s;
    s.state = st;
    s.hosting = host;
    s.players = st == State::kOff || st == State::kFailed ? 0 : 2;
    if (host && st == State::kHosting) {
        s.code = "ABCDE-FGHJK";
        s.code_done = true;
    }
    if (st == State::kWaitHost) s.code = "ANSWR-CODE1";
    return s;
}

// Every page a player can reach in this state, opened as its rows would open it.
std::vector<Page> Reachable(bool in_game) {
    std::vector<Page> out{Page::kMain, Page::kLocal, Page::kSettings, Page::kSetYou, Page::kSetVoice,
                          Page::kSetControls, Page::kSetMap, Page::kSetHosting, Page::kSetGame, Page::kCommands,
                          Page::kRules, Page::kDownButNotOut, Page::kSharedItems, Page::kDifficulty,
                          Page::kGameModes};
    if (in_game) {
        for (const Page p : {Page::kYourGame, Page::kInvite, Page::kConnection, Page::kWhoCanJoin}) out.push_back(p);
    } else {
        for (const Page p : {Page::kHost, Page::kJoin, Page::kFind}) out.push_back(p);
    }
    return out;
}

int Actions(const View& v) {
    int n = 0;
    for (const auto& r : v.rows) n += r.kind == RowKind::kAction ? 1 : 0;
    return n;
}

}  // namespace

TEST_CASE("pause tab: G2: the first page's rows and first row per state, Your game's first row") {
    struct Case {
        const char* what;
        Session s;
        std::vector<std::string> main;
        std::string your_first;   // (Your game's first selectable row; "" not in a game)
    };
    Session asking = StateOf(State::kHosting, true);
    asking.asking = {"Saria"};
    Session launcher = StateOf(State::kJoined, false);
    launcher.by_launcher = true;
    Session failed = StateOf(State::kFailed, false);
    failed.lines = {"The host did not answer."};
    const std::vector<std::string> off{"Host a game", "Join a game", "Local co-op", "Customize Link", "Settings"};
    const std::vector<std::string> in{"Your game", "Invite a friend", "Local co-op", "Customize Link", "Settings"};
    const std::vector<Case> cases{
        {"solo", Session{}, off, ""},
        {"failed", failed, off, ""},
        {"hosting", StateOf(State::kHosting, true), in, "Copy invite code"},
        {"asking", asking, in, "Saria asks to join"},
        {"starting", StateOf(State::kStarting, true), in, "Copy invite code"},
        {"connecting", StateOf(State::kJoining, false), in, "Leave the game"},
        {"waiting", StateOf(State::kWaitHost, false), in, "Copy your answer code"},
        {"guest", StateOf(State::kJoined, false), in, "Resync from host"},
        {"by_launcher", launcher, in, "Resync from host"},
    };
    for (const Case& c : cases) {
        INFO(c.what);
        Menu m;
        m.Show(CoopTitleMenu::Options{});
        m.SetSession(c.s);
        CHECK(Names(m) == c.main);
        CHECK(Selected(m) == c.main[0]);   // (opening the tab: the cursor on row 1)
        if (c.your_first.empty()) continue;
        m.Press(Input::kDecide);
        CHECK(m.page() == Page::kYourGame);
        CHECK(Selected(m) == c.your_first);
    }
    // Turned away: the reason as a note at the top of Join a game, the rows under it
    Menu t;
    t.Show(CoopTitleMenu::Options{});
    t.SetSession(failed);
    t.SetNote({"Turned away: the host's game is full."});
    t.Open(Page::kJoin);
    t.SetNote({"Turned away: the host's game is full."});
    CHECK(t.view().rows[0].kind == RowKind::kNote);
    CHECK(t.view().rows[0].name.rfind("Turned away", 0) == 0);
    CHECK(Selected(t) == "Paste code and join");
}

TEST_CASE("pause tab: G2: B goes back one step from every page, to the first page, then closes") {
    for (const bool in_game : {false, true}) {
        for (const Page p : Reachable(in_game)) {
            INFO(in_game, static_cast<int>(p));
            Menu m;
            m.Show(CoopTitleMenu::Options{});
            if (in_game) m.SetSession(StateOf(State::kHosting, true));
            m.Open(p);
            CHECK(m.page() == p);
            int steps = 0;
            while (m.page() != Page::kMain && steps < 5) {
                CHECK(m.BackTaken());
                CHECK(m.Press(Input::kBack));
                ++steps;
            }
            CHECK(m.page() == Page::kMain);
            CHECK(steps <= 3);   // (at most three deep: Settings > Controls > Commands, Your game > Game rules > Shared items)
            CHECK_FALSE(m.Press(Input::kBack));   // (the first page: Hookshot closes the menu)
        }
    }
    // A question: B is No, back on the row that asked
    Menu q;
    q.Show(CoopTitleMenu::Options{});
    q.SetSession(StateOf(State::kJoined, false));
    q.Open(Page::kYourGame);
    SelectRow(q, "Leave the game");
    q.Press(Input::kDecide);
    REQUIRE(q.page() == Page::kQuestion);
    CHECK(Selected(q) == "No, stay");   // (No first)
    CHECK(q.Press(Input::kBack));
    CHECK(q.page() == Page::kYourGame);
    CHECK(Selected(q) == "Leave the game");
    CHECK_FALSE(q.TakeRequest().has_value());
}

TEST_CASE("pause tab: G2: no page over 7 rows except lists, the first pages at most 5 action rows, names at most 24 letters") {
    const auto check_page = [](const Menu& m) {
        const View v = m.view();
        const bool list = m.page() == Page::kCommands || m.page() == Page::kJoin;   // (lists: pages of their own)
        if (!list) CHECK(v.rows.size() <= 7u);
        for (const auto& r : v.rows) {
            if (r.kind == RowKind::kNote || r.kind == RowKind::kHeading || m.page() == Page::kCommands) continue;
            INFO(r.name);
            CHECK(r.name.size() <= 24u);
        }
    };
    for (const bool in_game : {false, true}) {
        for (const bool guest : {false, true}) {
            if (guest && !in_game) continue;
            for (const Page p : Reachable(in_game)) {
                INFO(in_game, guest, static_cast<int>(p));
                Menu m;
                CoopTitleMenu::Options o;
                o.voice = true;   // (the most rows Voice has)
                m.Show(o);
                if (in_game) m.SetSession(StateOf(guest ? State::kJoined : State::kHosting, !guest));
                m.Open(p);
                check_page(m);
                if (p == Page::kMain) CHECK(Actions(m.view()) <= 5);
            }
        }
    }
}

TEST_CASE("pause tab: G2: Child(row) shows the page the row opens, nothing asked") {
    for (const bool in_game : {false, true}) {
        for (const Page p : {Page::kMain, Page::kSettings, Page::kSetControls, Page::kYourGame, Page::kHost}) {
            if ((p == Page::kYourGame) != in_game && p != Page::kMain && p != Page::kSettings && p != Page::kSetControls) continue;
            if (p == Page::kHost && in_game) continue;
            Menu m;
            m.Show(CoopTitleMenu::Options{});
            if (in_game) m.SetSession(StateOf(State::kHosting, true));
            m.Open(p);
            const std::size_t rows = m.view().rows.size();
            for (std::size_t i = 0; i < rows; ++i) {
                const View child = m.Child(i);
                if (child.rows.empty()) continue;   // (the row opens no page)
                INFO(in_game, static_cast<int>(p), i);
                CHECK_FALSE(m.TakeRequest().has_value());
                Menu go = m;
                go.Select(i);
                go.Press(Input::kDecide);
                std::vector<std::string> want;
                for (const auto& r : go.view().rows) want.push_back(r.name);
                std::vector<std::string> got;
                for (const auto& r : child.rows) got.push_back(r.name);
                CHECK(got == want);
            }
        }
    }
}

TEST_CASE("pause tab: G2: Game rules in the design's order, Down but not out, Shared items, Difficulty and Who can join pages") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    Session s = Hosting(2);
    s.rules = true;
    s.dbno = true;
    s.password = "abcde";
    m.SetSession(s);
    m.Open(Page::kRules);
    CHECK(Names(m) == std::vector<std::string>{"PvP", "Down but not out", "Difficulty", "Game modes", "Wait for the party",
                                               "World never pauses", "Shared items"});
    CHECK(RowNamed(m.view(), "Down but not out")->value == "On");
    SelectRow(m, "Shared items");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kSharedItems);
    CHECK(Names(m) == std::vector<std::string>{"Gold Skulltulas", "Shared floor switches"});
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kRules);
    CHECK(Selected(m) == "Shared items");
    SelectRow(m, "Down but not out");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kDownButNotOut);
    CHECK(Names(m) == std::vector<std::string>{"Down but not out", "Bleed-out time", "Revive hold", "Revive hearts"});
    m.Press(Input::kBack);
    CHECK(Selected(m) == "Down but not out");
    SelectRow(m, "Difficulty");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kDifficulty);
    CHECK(Names(m).front() == "Level");
    m.Press(Input::kBack);
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kYourGame);
    CHECK(Selected(m) == "Game rules");
    SelectRow(m, "Who can join");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kWhoCanJoin);
    CHECK(Names(m) == std::vector<std::string>{"Who can join", "Approve joins", "Join password"});
    m.Press(Input::kBack);
    CHECK(Selected(m) == "Who can join");
    // the game ended under it: the first page
    m.Open(Page::kWhoCanJoin);
    m.SetSession(Session{});
    CHECK(m.page() == Page::kMain);
}

TEST_CASE("pause menu: Game rules > Game modes > Heroes vs Villains: the host's values, a guest sees the host's") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kRules);
    REQUIRE(RowNamed(m.view(), "Game modes") != nullptr);
    CHECK(RowNamed(m.view(), "Game modes")->value == "Off");
    m.Open(Page::kGameModes);
    CHECK(Names(m) == std::vector<std::string>{"Race mode", "Heroes vs Villains"});   // (off: its values hidden)
    SelectRow(m, "Heroes vs Villains");
    m.Press(Input::kDecide);
    REQUIRE(m.TakeRequest().has_value());
    CHECK(m.options().hv.on);
    CHECK(Names(m) == std::vector<std::string>{"Page", "Race mode", "Heroes vs Villains", "Preset", "Villains",
                                               "Villain lives"});
    CHECK(RowNamed(m.view(), "Preset")->value == "Casual");
    CHECK(RowNamed(m.view(), "Villains")->value == "Automatic");
    SelectRow(m, "Preset");
    m.Press(Input::kRight);
    CHECK(m.options().hv.bonus_pct == 150);
    CHECK(RowNamed(m.view(), "Preset")->value == "Hunt");
    m.Press(Input::kLeft);
    CHECK(m.options().hv.bonus_pct == 100);
    (void)m.TakeRequest();
    SelectRow(m, "Villains");
    m.Press(Input::kRight);
    REQUIRE(m.TakeRequest().has_value());
    CHECK(m.options().hv.villains == 1);
    CHECK(RowNamed(m.view(), "Preset")->value == "Custom");
    m.Press(Input::kRight);
    CHECK(m.options().hv.villains == 2);
    SelectRow(m, "Villain lives");
    CHECK(RowNamed(m.view(), "Villain lives")->value == "Unlimited");
    m.Press(Input::kRight);
    CHECK(m.options().hv.villain_lives == 1);
    SelectRow(m, "Page");
    m.Press(Input::kRight);
    CHECK(Names(m) == std::vector<std::string>{"Page", "Hero respawns", "Friendly fire", "Bonus life",
                                               "Respawn time", "Wait after leaving", "Wait between hops"});
    SelectRow(m, "Hero respawns");
    m.Press(Input::kLeft);   // (from Automatic back round to 20)
    CHECK(m.options().hv.hero_respawns == 20);
    SelectRow(m, "Page");
    m.Press(Input::kRight);
    CHECK(Names(m) == std::vector<std::string>{"Page", "Rounds"});
    SelectRow(m, "Page");
    m.Press(Input::kRight);   // (rounds off: only the rewards)
    CHECK(Names(m) == std::vector<std::string>{"Page", "Hearts for a banish", "Round score", "Banners and fanfares"});
    m.Press(Input::kLeft);
    SelectRow(m, "Rounds");
    m.Press(Input::kDecide);
    CHECK(m.options().hv.rounds);
    CHECK(Names(m) == std::vector<std::string>{"Page", "Rounds", "Round goal", "Round length"});
    CHECK(RowNamed(m.view(), "Round length")->value == "10 min");
    SelectRow(m, "Page");
    m.Press(Input::kRight);
    CHECK(Names(m) == std::vector<std::string>{"Page", "Infection", "Bound to one area", "Swap sides",
                                               "Hearts for a banish", "Round score", "Banners and fanfares"});
    SelectRow(m, "Swap sides");
    m.Press(Input::kDecide);
    CHECK(m.options().hv.swap_sides);
    SelectRow(m, "Infection");
    m.Press(Input::kDecide);
    CHECK(m.options().hv.infection);
    SelectRow(m, "Page");
    m.Press(Input::kRight);
    CHECK(Names(m) == std::vector<std::string>{"Page", "Spirit look", "Villains see Hero names", "Show Villain names",
                                               "Takeover warning", "Takeover wind-up"});
    SelectRow(m, "Spirit look");
    m.Press(Input::kDecide);
    CHECK(m.options().hv.navi_look);
    SelectRow(m, "Page");
    m.Press(Input::kRight);
    CHECK(Names(m) == std::vector<std::string>{"Page", "Ambush protection", "Fight lock time", "Counts as engaged",
                                               "No takes near a Hero", "Protect weak Heroes", "Respawn grace"});
    CHECK(RowNamed(m.view(), "No takes near a Hero")->value == "6 m");
    CHECK(RowNamed(m.view(), "Fight lock time")->value == "12 s");
    SelectRow(m, "Ambush protection");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.options().hv.ambush);
    CHECK(Names(m) == std::vector<std::string>{"Page", "Ambush protection", "No takes near a Hero",
                                               "Protect weak Heroes", "Respawn grace"});
    SelectRow(m, "Page");
    m.Press(Input::kRight);
    CHECK(Names(m) == std::vector<std::string>{"Page", "Malice spawns", "Starting raises", "A raise by time",
                                               "Malice for a loss", "Malice for a hit"});
    SelectRow(m, "A raise by time");
    m.Press(Input::kDecide);
    CHECK(m.options().hv.malice_s == 180);
    m.Open(Page::kRules);
    CHECK(RowNamed(m.view(), "Game modes")->value == "Heroes vs Villains");
    // Race mode and Heroes vs Villains are never both on, either way round.
    m.Open(Page::kGameModes);
    (void)m.TakeRequest();
    CHECK(RowNamed(m.view(), "Race mode")->fixed);
    SelectRow(m, "Race mode");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.options().race);
    {
        Menu raced;
        CoopTitleMenu::Options o;
        o.race = true;
        raced.Show(o);
        raced.Open(Page::kGameModes);
        CHECK(RowNamed(raced.view(), "Heroes vs Villains")->fixed);
        SelectRow(raced, "Heroes vs Villains");
        raced.Press(Input::kDecide);
        CHECK_FALSE(raced.options().hv.on);
    }
    {   // Sides: Host assigns, and the host's player rows (5 a page).
        Menu a;
        CoopTitleMenu::Options o;
        o.hv.on = true;
        o.hv.host_sides = true;
        a.Show(o);
        Session h = Hosting(7);
        h.rules = true;
        h.hv = o.hv;
        for (std::uint8_t n = 1; n <= 7; ++n) {
            h.sides.push_back({n, "P" + std::to_string(n), coop::protocol::HvSide::hero});
        }
        a.SetSession(h);
        a.Open(Page::kGameModes);
        CHECK(RowNamed(a.view(), "Your side")->fixed);
        SelectRow(a, "Page");
        a.Press(Input::kLeft);   // (round to the last page)
        CHECK(Names(a) == std::vector<std::string>{"Page", "Sides", "P6", "P7"});
        CHECK(RowNamed(a.view(), "Page")->value == "9/9");
        (void)a.TakeRequest();
        SelectRow(a, "P7");
        a.Press(Input::kRight);
        const auto set = a.TakeRequest();
        REQUIRE(set.has_value());
        CHECK(set->text == "/side #7 villain");
    }
    m.Open(Page::kRules);
    // The options file keeps them, and reads them back.
    std::string coop, opts;
    m.options().Write(coop, opts);
    CHECK(CoopTitleMenu::Options::Read(coop, opts).hv == m.options().hv);
    CHECK(opts.find("hv_round_goal") == std::string::npos);   // (a default: no line)

    (void)m.TakeRequest();   // (the last change's save)
    Session s = Joined();
    s.rules = true;
    s.hv.on = true;
    s.hv.villains = 4;
    m.SetSession(s);
    m.Open(Page::kGameModes);
    REQUIRE(RowNamed(m.view(), "Villains") != nullptr);
    CHECK(RowNamed(m.view(), "Villains")->value == "4");
    CHECK(RowNamed(m.view(), "Villains")->fixed);
    SelectRow(m, "Villains");
    m.Press(Input::kRight);
    CHECK_FALSE(m.TakeRequest().has_value());
    CHECK(m.options().hv.villains == 2);
    // Your side: every player's own, as /side switch
    REQUIRE(RowNamed(m.view(), "Your side") != nullptr);
    CHECK(RowNamed(m.view(), "Your side")->value == "Hero");
    SelectRow(m, "Your side");
    m.Press(Input::kRight);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kChat);
    CHECK(r->text == "/side switch");
    // The host's Start round row, on the third page with rounds on
    Session h = StateOf(State::kHosting, true);
    h.hv = m.options().hv;
    m.SetSession(h);
    m.Open(Page::kGameModes);
    SelectRow(m, "Page");
    m.Press(Input::kLeft);   // (round: from the first page back to the third)
    m.Press(Input::kLeft);
    m.Press(Input::kLeft);
    m.Press(Input::kLeft);
    m.Press(Input::kLeft);
    m.Press(Input::kLeft);
    REQUIRE(RowNamed(m.view(), "Start round") != nullptr);
    SelectRow(m, "Start round");
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->text == "/round start");
}

TEST_CASE("pause tab: Local co-op: audit-v4-21: local_split = on counts for nothing on Longshot 4 (the launcher's rule)") {
    const std::string ini = "local_split = on\nlocal_layout = side\n";
    CHECK(CoopTitleMenu::Options::Read("", ini).local_split);
    CHECK_FALSE(CoopTitleMenu::Options::Read("", ini, true).local_split);
    Menu m;
    m.Show(CoopTitleMenu::Options::Read("", ini, true));
    LocalGames l;
    l.offered = true;
    l.running = 1;
    m.SetLocal(l);
    m.Open(Page::kLocal);
    CHECK(Names(m) == std::vector<std::string>{"Start the games", "Games on this PC", "Layout", "Picture"});
    SelectRow(m, "Layout");
    CHECK(SelectedValue(m) == "Side by side (one monitor)");   // (the saved one-monitor layout, as Place uses it)
}

TEST_CASE("pause tab: audit-v4-21: Save writes only what this game changed, a newer line of another game stays") {
    const std::string read = "local_layout = side\r\nlocal_fit = 16:9\r\npvp = on\r\n";
    Menu m;
    m.Show(CoopTitleMenu::Options::Read("", read));
    LocalGames l;
    l.offered = true;
    l.running = 1;
    m.SetLocal(l);
    m.Open(Page::kLocal);
    SelectRow(m, "Layout");
    m.Press(Input::kRight);   // (side -> Top and bottom)
    REQUIRE(m.TakeRequest());
    // meanwhile game 2 (the same coop-options.ini) set Picture and Approve joins, and the HUD line went
    const std::string now = "local_layout = quarters\r\nlocal_fit = fill\r\npvp = on\r\napprove_joins = on\r\n";
    std::string coop, options = now;
    m.options().WriteChanges(m.shown(), coop, options);
    CHECK(CoopTitleMenu::IniGet(options, "local_layout") == "stacked");   // (this game's change)
    CHECK(CoopTitleMenu::IniGet(options, "local_fit") == "fill");         // (game 2's, not this menu's stale 16:9)
    CHECK(CoopTitleMenu::IniGet(options, "approve_joins") == "on");       // (game 2's, not this menu's stale off)
    CHECK(options.find("local_layout = stacked\r\n") != std::string::npos);   // (its spacing and line ends)
    CHECK(coop.find("name") != std::string::npos);                       // (coop.ini, this game's own: as Write)
    // saved: the next Save writes nothing over a newer file
    m.Saved();
    const std::string later = "local_layout = free\r\nLICHII_COOP_HUD=0\r\n";
    options = later;
    m.options().WriteChanges(m.shown(), coop, options);
    CHECK(options == later);
    // a change from outside the rows (the overlay's Room name): only its line
    CoopTitleMenu::Options o = m.options();
    o.relay_room = "forest-4821";
    o.hud = false;
    m.Edit(o);
    options = "local_layout = free\n";
    m.options().WriteChanges(m.shown(), coop, options);
    CHECK(options == "local_layout = free\nLICHII_COOP_HUD=0\nrelay_room = forest-4821\n");
    // the Write of the whole copy would have put the stale words back (the finding)
    options = now;
    m.options().Write(coop, options);
    CHECK(CoopTitleMenu::IniGet(options, "approve_joins") != "on");
}

TEST_CASE("pause tab: Local co-op: audit-v4-21: while it works, the Start row says what was pressed") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    LocalGames l;
    l.offered = true;
    l.asked = 3;
    l.running = 2;
    l.joined = 2;
    m.SetLocal(l);
    m.Open(Page::kLocal);
    SelectRow(m, "Start missing games");
    m.Press(Input::kDecide);
    REQUIRE(m.TakeRequest());
    l.starting = true;   // (and the missing game joins while it starts: every game runs now)
    l.running = 3;
    l.joined = 3;
    m.SetLocal(l);
    CHECK(Names(m)[0] == "Start the games");
    CHECK(m.view().rows[0].value == "Starting...");
    l.starting = false;
    m.SetLocal(l);
    CHECK(Names(m)[0] == "Place the windows");
    SelectRow(m, "Place the windows");
    m.Press(Input::kDecide);
    REQUIRE(m.TakeRequest());
    l.starting = true;
    m.SetLocal(l);
    CHECK(Names(m)[0] == "Place the windows");
    CHECK(m.view().rows[0].value == "Placing...");
}
