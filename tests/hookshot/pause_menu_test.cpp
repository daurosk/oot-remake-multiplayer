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

void SelectRow(Menu& m, const std::string& name) {
    for (int i = 0; i < 40 && Selected(m) != name; ++i) {
        m.Press(Input::kDown);
    }
    REQUIRE(Selected(m) == name);
}

bool Has(const Menu& m, const std::string& name) {
    const auto names = Names(m);
    return std::find(names.begin(), names.end(), name) != names.end();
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

TEST_CASE("pause tab: the first page is Host, Join, Local co-op, Settings and Commands, Back there closes the menu") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    CHECK(m.page() == Page::kMain);
    CHECK(Names(m) == std::vector<std::string>{"Host a game", "Join a game", "Local co-op", "Settings", "Customize Link", "Commands"});
    CHECK(Selected(m) == "Host a game");
    m.Press(Input::kUp);   // round the ends
    CHECK(Selected(m) == "Commands");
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

TEST_CASE("pause tab: Host hosts in one press, then the page shows the code, the players and Stop") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kHost);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kHost);
    Session starting;
    starting.state = State::kStarting;
    starting.hosting = true;
    m.SetSession(starting);
    CHECK(m.view().gold == "Starting your game...");
    m.SetSession(Hosting(1));
    CHECK(Names(m) == std::vector<std::string>{"Code", "Paste answer code (or Ctrl+V)",
                                               "Same network", "VPN", "Port", "Game", "Stop hosting"});
    // Ctrl+V (or Shift+Insert) on the Host page is Paste answer code, wherever the cursor is.
    CHECK(m.Press(Input::kPaste));
    const auto paste = m.TakeRequest();
    REQUIRE(paste.has_value());
    CHECK(paste->kind == Request::Kind::kPasteAnswer);
    View v = m.view();
    CHECK(v.hint == "ABCDE-FGHJK");
    CHECK(v.gold == "Hosting: waiting for friends");
    // (the code is the Code row's value, as on the title; the help is the row's: no status line saying it again)
    CHECK(v.rows[0].value == "ABCDE-FGHJK");
    CHECK(v.help.find("ABCDE-FGHJK") == std::string::npos);
    m.SetSession(Hosting(3));
    CHECK(m.view().gold == "Hosting: 3 players");
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kCopyInvite);
    m.Press(Input::kDown);
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kPasteAnswer);
    m.Press(Input::kDown);
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kCopyLan);
    m.Press(Input::kDown);
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kCopyVpn);
    // Port row, then Stop hosting
    m.Press(Input::kDown);
    REQUIRE(Selected(m) == "Port");
    m.Press(Input::kDown);
    REQUIRE(Selected(m) == "Game");
    m.Press(Input::kDown);
    REQUIRE(Selected(m) == "Stop hosting");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest().has_value());
    CHECK(m.view().rows[6].value == "Press again to confirm");   // (Stop hosting is after the Game row)
    m.Press(Input::kUp);   // anything else: not confirmed
    m.Press(Input::kDown);
    CHECK(m.view().rows[6].value == "Stop");
    m.Press(Input::kDecide);
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kLeave);
    // the first page says it is hosting, and Join waits
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kMain);
    CHECK(Selected(m) == "Host a game");
    CHECK(m.view().rows[0].value == "Hosting");
    CHECK(m.view().rows[1].fixed);
    m.Press(Input::kDown);
    const std::string hover = m.view().help;   // what selecting the dim row shows already
    m.Press(Input::kDecide);   // a fixed row says why, and does nothing else
    CHECK(m.page() == Page::kMain);
    CHECK_FALSE(m.TakeRequest().has_value());
    CHECK(m.view().help.find("stop yours first") != std::string::npos);
    CHECK(m.view().help.rfind("Not now.", 0) == 0);   // the press is seen: the help changes
    CHECK(m.view().help != hover);
    m.Press(Input::kUp);
    m.Press(Input::kDown);
    m.Click(1, 0);   // a click on it: the same answer
    CHECK(m.page() == Page::kMain);
    CHECK(m.view().help.rfind("Not now.", 0) == 0);
}

TEST_CASE("pause tab: the host's player count goes round 2 to 16 and is saved") {
    Menu m;
    CoopTitleMenu::Options o;
    o.max_players = 4;
    m.Show(o);
    m.Open(Page::kHost);
    REQUIRE(m.TakeRequest()->kind == Request::Kind::kHost);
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

TEST_CASE("pause tab: Host page: Private game is the default, Public game offers a ready room name, is remembered, "
          "and while hosting public no row holds an address") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kHost);
    REQUIRE(m.TakeRequest()->kind == Request::Kind::kHost);
    m.SetSession(Session{});   // (stopped: the Start row and the choices)
    SelectRow(m, "Game");
    CHECK(m.view().help.find("Private game") != std::string::npos);
    m.Press(Input::kDecide);
    CHECK(m.options().public_game);
    CHECK_FALSE(m.options().relay_room.empty());   // a ready name, as forest-4821
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    CHECK(Names(m) == std::vector<std::string>{"Start hosting", "Game", "Room name", "Players", "Difficulty", "Port"});
    CHECK(m.view().help.find("no password") != std::string::npos);
    Session s = Hosting(1, "");
    s.public_game = true;
    m.SetSession(s);
    // (its room as a note first, as on the title's Host page: no status line saying it again)
    const std::vector<std::string> pub = Names(m);
    REQUIRE(pub.size() == 4);
    CHECK(pub[0] == "Room  " + m.options().relay_room);
    CHECK(std::vector<std::string>(pub.begin() + 1, pub.end()) == std::vector<std::string>{"Port", "Game", "Stop hosting"});
    // Switched to private while hosting public: it says plainly it applies at the next Host.
    SelectRow(m, "Game");
    m.Press(Input::kDecide);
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
    CHECK(Names(m) == std::vector<std::string>{"Browse games", "Room or address", "Port", "Password", "Join"});
    CHECK(m.view().rows[1].value == "Type");
    CHECK(m.view().rows[2].value == "27510");
    CHECK(m.view().rows[4].fixed);   // nothing to join yet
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
    type("Room or address", "forest-gang");
    type("Password", "kokiri");
    CHECK(m.join_text() == "forest-gang kokiri");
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
    SelectRow(d, "Room or address");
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
    SelectRow(m, "Room or address");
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
    SelectRow(m, "Room or address");
    m.Press(Input::kDecide);
    m.Paste("25.1.2.3:27512 ABCDEF");
    CHECK_FALSE(m.typing());
    CHECK(m.join_text() == "25.1.2.3:27512 ABCDEF");
    // Any other text on the clipboard is left alone: the field stays open to be typed, nothing changes
    Menu t;
    t.Show(CoopTitleMenu::Options{});
    t.Open(Page::kJoin);
    SelectRow(t, "Room or address");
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
    SelectRow(k, "Room or address");
    k.Press(Input::kDecide);
    k.Char('1');
    k.Paste("ABCDE-FGHJK-LMNPQ-RSTUV-WXYZ2-34567");   // (the clipboard asked on open, come late)
    CHECK(k.typing());
    k.Press(Input::kDecide);
    CHECK(k.join_text() == "1");
    SelectRow(k, "Room or address");   // (a Ctrl+V while typing: the player's own paste, used)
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
    SelectRow(b, "Room or address");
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
    CHECK(Names(m) == std::vector<std::string>{"Join Saria again", "Browse games", "Room or address", "Port", "Password", "Join"});
    CHECK(Selected(m) == "Join Saria again");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kJoin);
    CHECK(r->text == "ABCDE-FGHJK");
    m.SetRejoin("", "ABCDE-FGHJK");
    CHECK(m.view().rows[0].name == "Join your friend again");
    m.SetRejoin("Saria", "");
    CHECK(m.view().rows[0].name == "Browse games");
}

TEST_CASE("pause tab: Browse games: a public game joins in one press with no password, a private one asks for it") {
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    m.Open(Page::kJoin);
    SelectRow(m, "Browse games");
    m.Press(Input::kDecide);
    REQUIRE(m.page() == Page::kFind);
    CoopPauseMenu::Menu::Found pub{"forest-4821", "Public game, Players 1/8", "forest-4821", 0, true, "forest-4821",
                                   1, 8, true, true};
    CoopPauseMenu::Menu::Found priv{"kokiri (Saria)", "Needs the host's password, Players 1/4", "kokiri", 0, true,
                                    "Saria", 1, 4, true, false};
    m.SetFound({pub, priv}, "");
    SelectRow(m, "forest-4821");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kJoin);
    CHECK(r->text == "forest-4821@relay.example.net:27530 " + coop::protocol::public_join_password("forest-4821"));
    // A private game: the Join page with the room typed and the password row chosen; nothing is tried.
    m.Open(Page::kJoin);
    SelectRow(m, "Browse games");
    m.Press(Input::kDecide);
    m.SetFound({pub, priv}, "");
    SelectRow(m, "kokiri (Saria)");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kJoin);
    CHECK(Selected(m) == "Password");
    CHECK_FALSE(m.TakeRequest().has_value());
    REQUIRE_FALSE(m.NoteLines().empty());
    CHECK(m.NoteLines()[0].find("needs the host's password") != std::string::npos);
}

TEST_CASE("pause tab: Find a game pages its games by kFindPerPage under a Page row, round both ways (row 264)") {
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    m.Open(Page::kJoin);
    SelectRow(m, "Browse games");
    m.Press(Input::kDecide);
    REQUIRE(m.page() == Page::kFind);
    const auto nm = [](int i) { return std::string("room-") + (i < 10 ? "0" : "") + std::to_string(i); };
    const auto rooms = [&](int n) {
        std::vector<Menu::Found> out;
        for (int i = 0; i < n; ++i) {
            out.push_back({nm(i), "1/32", nm(i), 0, true, "Host", 31 - i, 32, true, false});   // (most players first)
        }
        return out;
    };
    m.SetFound(rooms(kFindPerPage), "");   // (one page: no Page row)
    std::vector<std::string> names = Names(m);
    CHECK(std::find(names.begin(), names.end(), "Page") == names.end());
    CHECK(names.size() == 5u + kFindPerPage);
    m.SetFound(rooms(2 * kFindPerPage + 3), "");   // (three pages)
    names = Names(m);
    REQUIRE(names.size() == 6u + kFindPerPage);
    CHECK(names[5] == "Page");   // (right under Refresh, before the games)
    CHECK(m.view().rows[5].value == "1/3");
    CHECK(m.view().rows[5].kind == CoopPauseMenu::RowKind::kChoice);
    CHECK(names[6] == "room-00");
    SelectRow(m, "Page");
    m.Press(Input::kRight);
    CHECK(m.view().rows[5].value == "2/3");
    CHECK(Selected(m) == "Page");   // (the cursor stays on it)
    CHECK(Names(m)[6] == nm(kFindPerPage));
    m.Press(Input::kDecide);   // (A: the page after)
    CHECK(m.view().rows[5].value == "3/3");
    CHECK(Names(m).size() == 6u + 3u);   // (the last page's three)
    m.Press(Input::kRight);   // (round: the first)
    CHECK(m.view().rows[5].value == "1/3");
    m.Press(Input::kLeft);    // (round: the last)
    CHECK(m.view().rows[5].value == "3/3");
    // A game on the last page fills the Join page with its own room.
    SelectRow(m, nm(2 * kFindPerPage + 2));
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kJoin);
    CHECK(m.join_text() == nm(2 * kFindPerPage + 2) + "@relay.example.net:27530");
    // Back on the list: it opens on its first page again; Sort starts it there too.
    SelectRow(m, "Browse games");
    m.Press(Input::kDecide);
    m.SetFound(rooms(2 * kFindPerPage + 3), "");
    CHECK(m.view().rows[5].value == "1/3");
    SelectRow(m, "Page");
    m.Press(Input::kRight);
    SelectRow(m, "Sort");
    m.Press(Input::kRight);
    CHECK(m.view().rows[5].value == "1/3");
}

TEST_CASE("pause tab: Find a game lists what is heard, searches the relay's rooms, and a pick fills the Join page") {
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    m.Open(Page::kJoin);
    SelectRow(m, "Browse games");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kFind);
    CHECK(m.find_online());
    CHECK(Names(m) == std::vector<std::string>{"List", "Search", "Show", "Sort", "Refresh", "Asking the relay..."});
    m.SetFound({{"kokiri (Saria)", "1/4", "kokiri", 0, true, "Saria", 1, 4, true, false},
                {"forest (Mido)", "Full", "forest", 0, false, "Mido", 4, 4, true, false}}, "");
    // (the most players first)
    CHECK(Names(m) == std::vector<std::string>{"List", "Search", "Show", "Sort", "Refresh", "forest (Mido)", "kokiri (Saria)"});
    CHECK(m.view().rows[5].fixed);   // (full: not joinable)
    SelectRow(m, "Show");   // (only the ones this game can join)
    m.Press(Input::kRight);
    CHECK(Names(m) == std::vector<std::string>{"List", "Search", "Show", "Sort", "Refresh", "kokiri (Saria)"});
    m.Press(Input::kLeft);
    SelectRow(m, "Sort");   // (by name)
    m.Press(Input::kLeft);
    CHECK(Names(m).at(5) == "forest (Mido)");
    m.Press(Input::kRight);
    // The search: only the rooms that hold it, any case
    SelectRow(m, "Search");
    m.Press(Input::kDecide);
    REQUIRE(m.typing());
    for (const char c : std::string("MID")) m.Char(static_cast<unsigned char>(c));
    m.Press(Input::kDecide);
    CHECK(Names(m) == std::vector<std::string>{"List", "Search", "Show", "Sort", "Refresh", "forest (Mido)"});
    SelectRow(m, "Search");
    m.Press(Input::kDecide);
    for (const char c : std::string("xyz")) m.Char(static_cast<unsigned char>(c));
    m.Press(Input::kDecide);
    CHECK(Names(m).back() == "None match the search or Show");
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
    // A room picked: the Join page with its name, through the relay, the password next
    SelectRow(m, "kokiri (Saria)");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kJoin);
    CHECK(Selected(m) == "Password");
    CHECK(m.join_text() == "kokiri@relay.example.net:27530");
    // This network's games: an address and its port, Join next; B goes back to the Join page
    SelectRow(m, "Browse games");
    m.Press(Input::kDecide);
    SelectRow(m, "List");
    m.Press(Input::kRight);
    CHECK_FALSE(m.find_online());
    CHECK(Names(m) == std::vector<std::string>{"List", "Search", "Show", "Sort", "Refresh", "Looking for games..."});
    m.SetFound({{"Saria's game", "1/4", "192.168.1.20", 27511, true, "Saria", 1, 4, true, false}}, "");
    SelectRow(m, "Saria's game");
    m.Press(Input::kDecide);
    CHECK(Selected(m) == "Join");
    CHECK(m.join_text() == "192.168.1.20:27511");
    SelectRow(m, "Browse games");
    m.Press(Input::kDecide);
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kJoin);
    CHECK(Selected(m) == "Browse games");
}

TEST_CASE("pause tab: a guest sees the friend's game and Leave, a blocked way in offers the answer code") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kJoin);
    m.Paste("ABCDE-FGHJK");
    m.Press(Input::kDecide);
    REQUIRE(m.TakeRequest()->kind == Request::Kind::kJoin);
    Session wait;
    wait.state = State::kWaitHost;
    wait.code = "ANSWR-CODE1";
    wait.lines = {"Your friend's router blocks the way in."};
    m.SetSession(wait);
    CHECK(Names(m) == std::vector<std::string>{"Copy your answer code", "Leave the game"});
    CHECK(m.view().hint == "ANSWR-CODE1");
    CHECK(m.view().gold == "Joining...");
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kCopyAnswer);
    m.SetSession(Joined());
    CHECK(Names(m) == std::vector<std::string>{"In your friend's game", "Leave the game"});   // (the title: Back under them)
    CHECK(m.view().gold == "In a friend's game");
    m.Press(Input::kDecide);
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kLeave);
    m.Press(Input::kBack);
    CHECK(m.view().rows[1].value == "Joined");
    CHECK(m.view().rows[0].fixed);   // Host waits until the guest leaves
}

TEST_CASE("pause tab: co-op that came with the game's start is shown, not started or stopped here") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    Session s;
    s.by_launcher = true;
    s.state = State::kJoined;   // (the harness's and Join.bat's: connected from the start)
    m.SetSession(s);
    // Host and Join are not dim: a press opens their page, which says what is on (the owner, 2026-11-19: "Clicking
    // on Host Game or Join Game doesn't do anything" with co-op from the game's start)
    CHECK_FALSE(m.view().rows[0].fixed);
    CHECK_FALSE(m.view().rows[1].fixed);
    CHECK(m.view().rows[0].value == "Co-op is on");
    CHECK(m.view().rows[1].value == "Co-op is on");
    CHECK(m.view().gold == "Co-op is on");
    CHECK(m.view().help.find("Host.bat") != std::string::npos);
    s.players = 3;
    m.SetSession(s);
    CHECK(m.view().gold == "Co-op is on: 3 players");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kHost);
    CHECK_FALSE(m.TakeRequest().has_value());   // nothing is started
    const std::vector<std::string> launcher{"Co-op is on: 3 players",
                                            "Co-op started with the game: Host.bat, Join.bat or coop.ini.",
                                            "Who is in the game: the Lobby tab.",
                                            "To host or join another game, start the game again."};
    CHECK(Names(m) == launcher);
    CHECK(m.view().selected == -1);   // notes only: nothing to press
    CHECK(m.view().help.find("Host.bat") != std::string::npos);
    m.Press(Input::kDecide);
    m.Click(0, 0);
    CHECK(m.page() == Page::kHost);
    CHECK_FALSE(m.TakeRequest().has_value());
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kMain);
    CHECK(Selected(m) == "Host a game");
    m.Press(Input::kDown);
    m.Click(1, 0);   // a click opens Join's page the same way
    CHECK(m.page() == Page::kJoin);
    CHECK(Names(m) == launcher);
    CHECK_FALSE(m.TakeRequest().has_value());
    m.Press(Input::kBack);
    SelectRow(m, "Settings");   // the settings still open
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kSettings);
}

TEST_CASE("pause tab: Local co-op from the game: pick how many games, Start hosts them and starts the others") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    LocalGames l;
    l.offered = true;
    l.running = 1;
    m.SetLocal(l);
    m.Open(Page::kLocal);
    CHECK(Names(m) == std::vector<std::string>{"Games on this PC", "Start the games"});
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
    SelectRow(m, "Start the games");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kLocalStart);
    CHECK(r->text == "3");
    // starting: the row says so and a second press asks nothing
    l.asked = 3;
    l.starting = true;
    m.SetLocal(l);
    CHECK(SelectedValue(m) == "Starting...");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest());
    // fewer than asked started (or one closed later): Start missing games, into the same session
    l.starting = false;
    l.running = 2;
    l.joined = 2;
    l.note = "Did not start: player 3.";
    m.SetLocal(l);
    CHECK(Names(m) == std::vector<std::string>{"Games on this PC", "Start missing games", "Players in: 2 of 3",
                                               "Closing this game ends the session.", "Did not start: player 3."});
    CHECK(Selected(m) == "Start missing games");   // (the same row kept under the cursor)
    CHECK(SelectedValue(m) == "2 of 3");
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->text == "3");
    // every game runs: no Start row until the count is raised
    l.running = 3;
    l.joined = 3;
    l.note.clear();
    m.SetLocal(l);
    CHECK(Names(m) == std::vector<std::string>{"Games on this PC", "Players in: 3 of 3", "Closing this game ends the session."});
    SelectRow(m, "Games on this PC");
    m.Press(Input::kRight);
    CHECK(SelectedValue(m) == "4");
    CHECK(Names(m)[1] == "Start missing games");
    // every row of the page fits a native list line
    for (const auto& row : m.view().rows) CHECK(row.name.size() + row.value.size() <= 46);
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
    CHECK(Names(m) == std::vector<std::string>{"Games on this PC", "Players in: 4 of 4", "Closing this game ends the session."});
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
    SelectRow(m, "Commands");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kCommands);
    View v = m.view();
    CHECK(v.help_title == "Commands");
    REQUIRE(v.rows.size() == 1 + Commands().size());
    CHECK(v.rows[0].name == "Open the chat");
    CHECK(v.rows[0].value == "Y");
    CHECK(v.help.find("Press Y") != std::string::npos);
    CHECK(v.help.find("Settings, Chat key") != std::string::npos);
    CHECK(v.help.find("LICHII_") == std::string::npos);   // plain words, no file names
    CHECK(v.confirm.empty());   // read only: nothing happens on a press
    for (std::size_t i = 0; i < Commands().size(); ++i) {
        CHECK(v.rows[i + 1].name == Commands()[i].typed);
    }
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
    CHECK(Names(m) == std::vector<std::string>{"Your name", "Link's look", "Players when you host",
                                               "Port when you host", "Relay", "Room name", "List my room", "Auto-rejoin",
                                               "Password on this network", "Game", "Approve joins", "Gold Skulltulas", "Race mode", "Shared floor switches", "World never pauses", "PvP",
                                               "Wait for the party", "Down but not out", "Difficulty",
                                               "Proximity voice chat", "Chat key", "Show players on map", "Names on map", "New Game+",
                                               "Saves", "Original game"});   // (no patch 0015: no input rows)
    View v = m.view();
    CHECK(v.rows[0].value == "Saria");
    CHECK(v.rows[1].value == "By player number");
    CHECK(v.rows[3].value == "27510");
    CHECK(v.rows[4].value == "Squadala relay");   // (the relay: the built-in one)
    CHECK(v.rows[5].value == "None");   // (no room name)
    CHECK_FALSE(v.rows[6].on);   // (List my room: off unless turned on)
    CHECK_FALSE(v.rows[7].on);   // (Auto-rejoin too)
    CHECK(v.rows[8].value == "Not needed");   // (the password on this network: not needed unless chosen, row 251)
    CHECK(v.rows[9].value == "Private game");   // (the host rows: what the next Host uses)
    CHECK_FALSE(v.rows[10].on);   // (Approve joins: off unless turned on)
    CHECK(v.rows[11].value == "Shared");   // (Gold Skulltulas: shared unless chosen)
    CHECK_FALSE(v.rows[12].on);   // (Race mode: off unless chosen)
    CHECK(v.rows[13].on);         // (Shared floor switches: on unless turned off)
    CHECK(v.rows[14].on);         // (World never pauses: on unless turned off, row 299, owner 2026-11-29)
    CHECK(v.rows[15].on);         // (PvP: on unless turned off, row 309)
    CHECK(v.rows[16].on);         // (Wait for the party: on unless turned off, row 298, owner 2026-11-29)
    CHECK(v.rows[17].fixed);      // (Down but not out: the session's, so not in one it waits, dimmed)
    CHECK(v.rows[19].kind == RowKind::kToggle);
    CHECK_FALSE(v.rows[19].on);   // turned off above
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
    CHECK(m.page() == Page::kSettings);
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
    m.Open(Page::kSettings);
    View v = m.view();
    REQUIRE(v.rows.size() == 26);   // (the port, relay, room, network password, host rows and chat key rows before them, New Game+, Saves and Original game after)
    CHECK(v.rows[21].kind == RowKind::kToggle);
    CHECK(v.rows[21].on);
    CHECK(v.rows[22].on);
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
    m.Open(Page::kSettings);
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
    m.Open(Page::kSettings);
    m.Select(19);
    CHECK(Selected(m) == "Proximity voice chat");
    m.Click(19, 1);   // the On half
    CHECK(m.options().voice);
    m.Click(19, -1);
    CHECK_FALSE(m.options().voice);
    m.Click(14, 0);   // the name: selected only
    CHECK_FALSE(m.options().voice);
    m.Click(0, 0);   // an action: as A
    CHECK(m.typing());
    m.Select(2);     // no selecting away while typing
    CHECK(Selected(m) == "Your name");
    m.Click(2, 0);   // a click elsewhere ends the typing first
    CHECK_FALSE(m.typing());
    m.Select(99);    // past the rows: nothing
    CHECK(Selected(m) == "Your name");
}

TEST_CASE("pause tab: the title's rows open their page, Host hosts at once") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kHost);
    CHECK(m.page() == Page::kHost);
    CHECK(m.TakeRequest()->kind == Request::Kind::kHost);
    m.SetSession(Hosting(1));
    m.Open(Page::kHost);   // hosting already: the page only
    CHECK(m.page() == Page::kHost);
    CHECK_FALSE(m.TakeRequest().has_value());
    m.Open(Page::kSettings);
    CHECK(m.page() == Page::kSettings);
    m.Open(Page::kMain);
    CHECK(m.page() == Page::kMain);
    CHECK(Selected(m) == "Host a game");
}

TEST_CASE("pause tab: hiding it ends the typing and drops a half-typed name, the page stays") {
    Menu m;
    CoopTitleMenu::Options o;
    o.name = "Saria";
    m.Show(o);
    m.Open(Page::kSettings);
    m.Press(Input::kDecide);
    m.Char('x');
    m.Hide();
    CHECK_FALSE(m.typing());
    CHECK(m.options().name == "Saria");
    CHECK_FALSE(m.Char('y'));   // no field
    m.Show(o);
    CHECK(m.page() == Page::kSettings);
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
    m.Open(Page::kSettings);
    SelectRow(m, "Chat key");
    m.SetInputRows("Controller: all", "Keyboard + mouse: window in front");
    CHECK(Selected(m) == "Chat key");   // (the rows came under it: the same row stays chosen)
    CHECK(Names(m) == std::vector<std::string>{"Your name", "Link's look", "Players when you host",
                                               "Port when you host", "Relay", "Room name", "List my room", "Auto-rejoin",
                                               "Password on this network", "Game", "Approve joins", "Gold Skulltulas", "Race mode", "Shared floor switches", "World never pauses", "PvP",
                                               "Wait for the party", "Down but not out", "Difficulty",
                                               "Proximity voice chat", "Chat key", "Controller",
                                               "Keyboard and mouse", "Show players on map", "Names on map",
                                               "New Game+", "Saves", "Original game"});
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
    CHECK(Names(m).size() == 26);   // (with the port, the relay and room rows, the network password, the host rows, two map rows, New Game+, Saves and Original game)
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
    m.Open(Page::kSettings);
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

    SelectRow(m, "Room or address");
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
    SelectRow(m, "Room or address");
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
    SelectRow(m, "Room or address");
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
    SelectRow(m, "Room or address");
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
    m.Open(Page::kHost);
    REQUIRE(m.TakeRequest()->kind == Request::Kind::kHost);
    m.SetSession(Session{});
    CHECK(Names(m) == std::vector<std::string>{"Start hosting", "Game", "Players", "Difficulty", "Port"});
    SelectRow(m, "Port");
    m.Press(Input::kDecide);
    for (const char c : std::string("28600")) {
        m.Char(static_cast<unsigned char>(c));
    }
    m.Press(Input::kDecide);
    CHECK(m.options().host_port == 28600);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);

    m.SetSession(Hosting(1));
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
    SelectRow(m, "Room or address");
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
    SelectRow(p, "Room or address");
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
    REQUIRE(v.rows.size() == 6);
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
    CHECK(m.view().rows[3].value == "AVeryLong...");
}

TEST_CASE("pause tab: the Settings row's name is cut on a character, not in the middle of one") {
    Menu m;
    CoopTitleMenu::Options o;
    o.name = "Ab\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9";   // 2 + 8 two-byte letters: byte 9 is mid-letter
    m.Show(o);
    const std::string v = m.view().rows[3].value;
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
    m.Open(Page::kSettings);
    const auto names = Names(m);
    const auto room = std::find(names.begin(), names.end(), "Room name");
    REQUIRE(room != names.end());
    REQUIRE(room + 2 < names.end());
    CHECK(room[1] == "List my room");   // (next to the room it lists)
    CHECK(room[2] == "Auto-rejoin");
    const View v = m.view();
    for (const char* name : {"List my room", "Auto-rejoin"}) {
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
    // As the files have them; written back as coop-options.ini's lines.
    CoopTitleMenu::Options o;
    o.list_room = true;
    o.auto_rejoin = true;
    Menu n;
    n.Show(o);
    n.Open(Page::kSettings);
    CHECK(RowNamed(n.view(), "List my room")->on);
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
    CHECK(m.view().rows[0].name == "Code");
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
    m.Open(Page::kHost);
    REQUIRE(m.TakeRequest()->kind == Request::Kind::kHost);
    Session s = Hosting(1);
    m.SetSession(s);   // (no password: no row)
    CHECK(Names(m) == std::vector<std::string>{"Code", "Paste answer code (or Ctrl+V)",
                                               "Same network", "VPN", "Port", "Game", "Stop hosting"});
    s.password = "abcdefghijklmnopqrst";
    m.SetSession(s);
    CHECK(Names(m) == std::vector<std::string>{"Code", "Paste answer code (or Ctrl+V)",
                                               "Same network", "VPN", "Join password", "Change join password",
                                               "Port", "Game", "Stop hosting"});
    SelectRow(m, "Join password");
    CHECK(SelectedValue(m) == "Hidden");
    CHECK(m.view().confirm == "Choose");
    CHECK(Fits(*RowNamed(m.view(), "Join password")));
    CHECK(Fits(*RowNamed(m.view(), "Change join password")));
    m.Press(Input::kDecide);   // shown: ten a line, in fives
    CHECK_FALSE(m.TakeRequest().has_value());
    View v = m.view();
    CHECK(v.rows[4].name == "Join password");
    CHECK(v.rows[4].value == "abcde fghij");
    CHECK(v.rows[5].name.empty());
    CHECK(v.rows[5].value == "klmno pqrst");
    CHECK(v.rows[6].name == "Change join password");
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
    CHECK(v.rows[4].value == "xxxxx xxxxx");
    CHECK(v.rows[6].value == "xxxxx xxxxx...");
    CHECK(v.rows[7].name == "Change join password");
    for (std::size_t i = 4; i <= 7; ++i) CHECK(Fits(v.rows[i]));
    // Another page, or the menu closed: hidden again
    m.Press(Input::kBack);
    m.Open(Page::kHost);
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

TEST_CASE("pause tab: Host: the player asking to join is let in or refused from the page, the oldest first") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kHost);
    m.TakeRequest();
    Session s = Hosting(1);
    m.SetSession(s);
    CHECK(Selected(m) == "Code");
    s.asking = {"Saria"};
    m.SetSession(s);
    CHECK(Names(m) == std::vector<std::string>{"Let in Saria", "Refuse Saria", "Code",
                                               "Paste answer code (or Ctrl+V)", "Same network", "VPN", "Port",
                                               "Game", "Stop hosting"});
    CHECK(Selected(m) == "Code");   // (the rows came above it: the same row stays chosen)
    CHECK(Fits(m.view().rows[0]));
    CHECK(Fits(m.view().rows[1]));
    SelectRow(m, "Let in Saria");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kAllow);
    CHECK(r->text == "Saria");
    SelectRow(m, "Refuse Saria");
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kDeny);
    CHECK(r->text == "Saria");
    // More than one: the oldest, and how many more
    s.asking = {"Saria", "Mido", "Darunia"};
    m.SetSession(s);
    const View v = m.view();
    CHECK(v.rows[0].name == "Let in Saria");
    CHECK(v.rows[1].name == "Refuse Saria");
    CHECK(v.rows[2].name == "+2 more ask");
    CHECK(v.rows[2].kind == RowKind::kNote);
    // Nobody asks any more: the rows go
    s.asking.clear();
    m.SetSession(s);
    CHECK(Names(m).front() == "Code");
    // Not while the server starts
    Session starting;
    starting.state = State::kStarting;
    starting.hosting = true;
    starting.asking = {"Saria"};
    m.SetSession(starting);
    CHECK(RowNamed(m.view(), "Let in Saria") == nullptr);
}

TEST_CASE("pause tab: Browse games: Refresh asks for the list again and empties it meanwhile") {
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    m.Open(Page::kFind);
    REQUIRE(m.page() == Page::kFind);
    m.SetFound({{"kokiri (Saria)", "1/4", "kokiri", 0, true, "Saria", 1, 4, true, false}}, "");
    CHECK(Names(m) == std::vector<std::string>{"List", "Search", "Show", "Sort", "Refresh", "kokiri (Saria)"});
    SelectRow(m, "Refresh");
    CHECK(SelectedValue(m) == "Ask again");
    CHECK(m.view().confirm == "Choose");
    CHECK(m.view().help.find("relay") != std::string::npos);
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kRefreshFound);
    CHECK(Names(m) == std::vector<std::string>{"List", "Search", "Show", "Sort", "Refresh", "Asking the relay..."});
    CHECK(Selected(m) == "Refresh");
    m.SetFound({{"kokiri (Saria)", "1/4", "kokiri", 0, true, "Saria", 1, 4, true, false}}, "");
    CHECK(Names(m).back() == "kokiri (Saria)");
    // This network's list: its own words
    SelectRow(m, "List");
    m.Press(Input::kRight);
    SelectRow(m, "Refresh");
    CHECK(m.view().help.find("listens again") != std::string::npos);
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kRefreshFound);
    CHECK(Names(m).back() == "Looking for games...");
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
    m.Open(Page::kSettings);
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
    m.Open(Page::kSettings);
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
    CHECK(Names(m)[0] == "Browse games");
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
    CHECK(Names(m) == std::vector<std::string>{"Who can join", "Players", "Difficulty", "Start hosting"});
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
    CHECK(Names(m) == std::vector<std::string>{"Who can join", "Players", "Room name", "Difficulty", "Start hosting"});
    CHECK(m.view().rows[0].cell == 1);
    CHECK(SelectedValue(m) == "Public");
    m.Press(Input::kDecide);   // (A flips it back, as the left and right do)
    (void)m.TakeRequest();
    CHECK(m.view().rows[0].cell == 0);
    CHECK(Names(m) == std::vector<std::string>{"Who can join", "Players", "Difficulty", "Start hosting"});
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
    m.Open(Page::kSettings);
    CHECK(m.HostRulesRow() == 9);   // (Game: the Host view's Host settings opens the page there)
    SelectRow(m, "Game");
    m.Press(Input::kDecide);
    CHECK(m.options().public_game);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kDecide);
    CHECK_FALSE(m.options().public_game);
    (void)m.TakeRequest();
    SelectRow(m, "Approve joins");
    m.Press(Input::kDecide);
    CHECK(m.options().approve_joins);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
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
    m.Open(Page::kSettings);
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
    m.Open(Page::kSettings);
    const View v = m.view();
    for (const char* name : {"PvP", "Down but not out", "Bleed-out time", "Revive hold", "Revive hearts"}) {
        REQUIRE(RowNamed(v, name) != nullptr);
        CHECK(RowNamed(v, name)->fixed);
    }
    // The game's kind, the approval and the Gold Skulltulas: our own next Host's, still ours to change.
    for (const char* name : {"Game", "Approve joins", "Gold Skulltulas"}) {
        REQUIRE(RowNamed(v, name) != nullptr);
        CHECK_FALSE(RowNamed(v, name)->fixed);
        SelectRow(m, name);
        CHECK(m.view().help.find("next game you host") != std::string::npos);
        m.Press(Input::kDecide);
        const auto r = m.TakeRequest();
        REQUIRE(r.has_value());
        CHECK(r->kind == Request::Kind::kSave);
    }
    CHECK(m.options().public_game);
    CHECK(m.options().approve_joins);
    CHECK(m.options().gold_own);
    SelectRow(m, "Gold Skulltulas");
    CHECK(m.view().help.find("This game: Shared.") != std::string::npos);   // (the session's, from the host)
    CHECK(RowNamed(v, "PvP")->on);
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

TEST_CASE("pause tab: Difficulty rows: Automatic, Easy, Normal, Hard, Custom as the host's choice") {
    using CoopDifficulty::Choice;
    using CoopDifficulty::Preset;
    Choice c;   // (the server's start: automatic)
    CHECK(DifficultyIndex(c) == 0);
    c.auto_scale = false;
    CHECK(DifficultyIndex(c) == 2);   // (normal)
    const CoopDifficulty::Values hard = coop::protocol::preset_difficulty(Preset::hard);
    // Each row's choice, and round both ways.
    CHECK(DifficultyAt(c, hard, 0).auto_scale);
    CHECK(DifficultyAt(c, hard, 1).preset == Preset::easy);
    CHECK_FALSE(DifficultyAt(c, hard, 1).auto_scale);
    CHECK(DifficultyAt(c, hard, 3).preset == Preset::hard);
    CHECK(DifficultyAt(c, hard, 5).auto_scale);    // (past Custom: Automatic)
    CHECK(DifficultyAt(c, hard, -1).preset == Preset::custom);
    // Custom from Hard starts at Hard's values (the sliders open where the game is).
    const Choice custom = DifficultyAt(DifficultyAt(c, hard, 3), hard, 4);
    CHECK(custom.preset == Preset::custom);
    CHECK(custom.custom.hp_pct == 200);
    CHECK(custom.custom.damage_pct == 150);
    CHECK(custom.custom.count_pct == 150);
    for (int i = 0; i < kDifficultyRows; ++i) {
        CHECK(DifficultyIndex(DifficultyAt(c, hard, i)) == i);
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
    m.Open(Page::kSettings);
    const auto names = Names(m);
    const auto pw = std::find(names.begin(), names.end(), "Password on this network");
    REQUIRE(pw != names.end());
    CHECK(std::find(pw, names.end(), "Difficulty") != names.end());   // (among the host's rows, after the network password)
    REQUIRE(RowNamed(m.view(), "Difficulty") != nullptr);
    CHECK(RowNamed(m.view(), "Difficulty")->value == "Normal");
    CHECK(RowNamed(m.view(), "Difficulty")->kind == RowKind::kChoice);
    CHECK_FALSE(RowNamed(m.view(), "Difficulty")->fixed);
    CHECK(RowNamed(m.view(), "Enemy life") == nullptr);   // (not Custom)
    SelectRow(m, "Difficulty");
    CHECK(m.view().help.find("life 100%, damage 100%, enemies 100%") != std::string::npos);
    m.Press(Input::kRight);   // Normal -> Hard
    auto r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kDifficulty);
    auto asked = CoopDifficulty::ParseChoice(r->text);
    REQUIRE(asked);
    CHECK(asked->preset == Preset::hard);
    CHECK_FALSE(asked->auto_scale);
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
    // The server says it: the three sliders show its values.
    st.choice = *asked;
    st.values = coop::protocol::clamp_difficulty(asked->custom);
    m.SetDifficulty(st, 2);
    const View v = m.view();
    for (const char* name : {"Difficulty", "Enemy life", "Enemy damage", "Enemies"}) {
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
    CHECK(SelectedValue(m) == "175%");
    SelectRow(m, "Enemies");
    for (int i = 0; i < 10; ++i) {   // (to its end, 300%: no request past it)
        m.Press(Input::kRight);
        (void)m.TakeRequest();
    }
    CHECK(SelectedValue(m) == "300%");
    m.Press(Input::kRight);
    CHECK_FALSE(m.TakeRequest());

    // A guest: the host's choice, dimmed, nothing asked.
    DifficultyState guest = st;
    guest.can_edit = false;
    Menu g;
    g.Show(CoopTitleMenu::Options{});
    g.SetSession(Joined());
    g.SetDifficulty(guest, 2);
    g.Open(Page::kSettings);
    REQUIRE(RowNamed(g.view(), "Difficulty") != nullptr);
    CHECK(RowNamed(g.view(), "Difficulty")->fixed);
    CHECK(RowNamed(g.view(), "Difficulty")->value == "Custom");
    CHECK(RowNamed(g.view(), "Enemy life") == nullptr);
    SelectRow(g, "Difficulty");
    CHECK(g.view().help.find("Only the host can change it") != std::string::npos);
    CHECK(g.view().help.find("life 200%") != std::string::npos);
    g.Press(Input::kRight);
    g.Press(Input::kDecide);
    CHECK_FALSE(g.TakeRequest());

    // Solo (co-op idle): the next lobby's choice (Host settings is the lobby-creation step): Automatic until picked.
    Menu s;
    s.Show(CoopTitleMenu::Options{});
    s.Open(Page::kSettings);
    REQUIRE(RowNamed(s.view(), "Difficulty") != nullptr);
    CHECK_FALSE(RowNamed(s.view(), "Difficulty")->fixed);
    CHECK(RowNamed(s.view(), "Difficulty")->value == "Automatic");
    SelectRow(s, "Difficulty");
    CHECK(s.view().help.find("For the game you host") != std::string::npos);
    s.Press(Input::kRight);
    r = s.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kDifficulty);
    asked = CoopDifficulty::ParseChoice(r->text);
    REQUIRE(asked);
    CHECK_FALSE(asked->auto_scale);
    CHECK(asked->preset == Preset::easy);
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
        const auto names = Names(m);
        const auto diff = std::find(names.begin(), names.end(), "Difficulty");
        REQUIRE(diff != names.end());
        if (title) {
            CHECK(std::find(diff, names.end(), "Start hosting") != names.end());   // (picked before the start)
        }
        REQUIRE(RowNamed(m.view(), "Difficulty") != nullptr);
        CHECK(RowNamed(m.view(), "Difficulty")->value == "Hard");
        CHECK_FALSE(RowNamed(m.view(), "Difficulty")->fixed);
        CHECK(Fits(*RowNamed(m.view(), "Difficulty")));
        SelectRow(m, "Difficulty");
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
        for (const char* name : {"Enemy life", "Enemy damage", "Enemies"}) {
            INFO(name);
            REQUIRE(RowNamed(m.view(), name) != nullptr);
            CHECK(Fits(*RowNamed(m.view(), name)));
        }
        CHECK(RowNamed(m.view(), "Enemy life")->value == "200%");
    }
    // Hosting: the title's Host page is the code and Stop; the lobby's difficulty is the session's then.
    Menu h;
    h.Show(CoopTitleMenu::Options{});
    h.SetTitle(true);
    h.SetSession(Hosting(1));
    h.Open(Page::kHost);
    CHECK(RowNamed(h.view(), "Difficulty") == nullptr);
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
    for (const Page p : {Page::kMain, Page::kHost, Page::kJoin, Page::kLocal, Page::kSettings, Page::kCommands,
                         Page::kCustomize, Page::kFind}) {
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
