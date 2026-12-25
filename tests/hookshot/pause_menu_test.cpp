// SPDX-License-Identifier: GPL-3.0-or-later
// The Multiplayer tab of Hookshot's pause menu (hookshot/src/coop_pause_menu.h): its pages, what a press asks the
// module to do, and what Hookshot is given to draw.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "coop/protocol/join_password.hpp"
#include "coop/protocol/difficulty.hpp"
#include "coop_colors.h"
#include "coop_difficulty.h"
#include "coop_i18n.h"
#include "coop_pause_tab.h"
#include "coop_title_native.h"
#include "coop_hook.h"   // (CoopHook::KeepShownTags: player-markers-toggle-0144)
#include "coop_lobby_tab.h"
#include "coop_mods.h"
#include "coop_mods_tab.h"
#include "coop_pause_menu.h"
#include "coop_menu_tint.h"
#include "coop_player_report.h"
#include "coop_rogue_feats.h"
#include "coop_rogue_kits.h"
#include "coop_testinput.h"
#include "hos_coop_host.h"
#include "hos_coop_menu.h"
#include "mod_temp.h"
#include "row_fit.h"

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
    case Page::kDifficulty: case Page::kCustomDifficulty: case Page::kGameModes: case Page::kHvSetup: case Page::kHvRules:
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
                             Page::kGameModes, Page::kHvSetup, Page::kHvRules}) {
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
    CHECK(v.title.empty());   // (the first page: the tab's name stays)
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
    CHECK(Names(m) == std::vector<std::string>{"Players", "Who can join", "Game rules", "Unstuck", "Connection", "Stop hosting"});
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
    CHECK(Names(m) == std::vector<std::string>{"Copy invite code", "Players", "Who can join", "Game rules", "Unstuck",
                                               "Connection", "Stop hosting"});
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
    CHECK(Names(m) == std::vector<std::string>{"Stop hosting?", "Everyone goes back to their own game.",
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
    // design-native-tabs-redesign P2: Paste code and join first, the two lists, Type an address (a page of its own)
    CHECK(Names(m) == std::vector<std::string>{"Paste code and join", "Games near you", "Public games", "Type an address"});
    CHECK(Selected(m) == "Paste code and join");
    SelectRow(m, "Type an address");
    m.Press(Input::kDecide);
    REQUIRE(m.page() == Page::kAddress);
    CHECK(Selected(m) == "Type a room or address");
    CHECK(m.view().rows[0].value == "Type");
    CHECK_FALSE(Has(m, "Join"));   // (Port, Password and Join once a room or address is in)
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kJoin);
    CHECK(Selected(m) == "Type an address");
    m.Press(Input::kDecide);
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
    CHECK(m.view().rows[1].value == "27510");
    CHECK(m.view().rows[2].value == "******");
    SelectRow(m, "Join");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kJoin);
    CHECK(r->text == "forest-gang kokiri");
    // An address: directly, with the password
    Menu d;
    d.Show(CoopTitleMenu::Options{});
    d.Open(Page::kAddress);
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
    m.Open(Page::kAddress);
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
    CHECK(m.view().rows[0].value == "ABCDE-FG...Z2-34567 (35)");   // (the code shown on its row)
    CHECK_FALSE(m.view().rows[3].fixed);
    // An address line: its address, port and password
    SelectRow(m, "Type a room or address");
    m.Press(Input::kDecide);
    m.Paste("25.1.2.3:27512 ABCDEF");
    CHECK_FALSE(m.typing());
    CHECK(m.join_text() == "25.1.2.3:27512 ABCDEF");
    // Any other text on the clipboard is left alone: the field stays open to be typed, nothing changes
    Menu t;
    t.Show(CoopTitleMenu::Options{});
    t.Open(Page::kAddress);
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
    k.Open(Page::kAddress);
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
    b.Open(Page::kAddress);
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

TEST_CASE("pause tab: Join: Cancel join while the game is saved first, Join without saving once that was refused") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kJoin);
    CHECK_FALSE(Has(m, "Cancel join"));
    CHECK_FALSE(Has(m, "Join without saving"));
    Session s;
    s.save_first = s.saving = true;
    m.SetSession(s);
    CHECK(Names(m) == std::vector<std::string>{"Cancel join", "Paste code and join", "Games near you", "Public games",
                                               "Type an address"});
    CHECK(Selected(m) == "Paste code and join");   // (the row pressed keeps the cursor: a second A does not cancel)
    SelectRow(m, "Cancel join");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kJoin);   // (no question page: nothing has started)
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kLeave);
    s.saving = false;
    s.unsaved = true;
    m.SetSession(s);
    CHECK(Selected(m) == "Paste code and join");   // (an A meant for Cancel join never joins without the save)
    CHECK_FALSE(Has(m, "Cancel join"));
    CHECK(Names(m)[0] == "Join without saving");
    SelectRow(m, "Join without saving");
    CHECK(m.view().help.find("since your last save is lost") != std::string::npos);
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kJoinUnsaved);
    s.unsaved = false;
    m.SetSession(s);
    CHECK_FALSE(Has(m, "Join without saving"));
}

TEST_CASE("pause tab: Join without saving? asks with No first, Yes joins, No stays, and it goes with its join") {
    for (const char* const answer : {"Yes", "No, stay", "back", "gone"}) {
        CAPTURE(answer);
        Menu m;
        m.Show(CoopTitleMenu::Options{});
        Session s;
        s.save_first = s.unsaved = true;
        m.SetSession(s);
        m.Open(Page::kJoin);
        m.AskUnsaved("Your game could not save a moment ago.", "Your last save is 3 minutes old.");
        REQUIRE(m.page() == Page::kQuestion);
        CHECK(Names(m) == std::vector<std::string>{"Join without saving?", "Your game could not save a moment ago.",
                                                   "Your last save is 3 minutes old.", "No, stay", "Yes"});
        CHECK(Selected(m) == "No, stay");   // (a second A never joins)
        s.players = 3;
        m.SetSession(s);   // (a session's news does not close it: this game is in none)
        REQUIRE(m.page() == Page::kQuestion);
        const std::string a = answer;
        if (a == "gone") {
            s.unsaved = false;
            m.SetSession(s);
            CHECK(m.page() == Page::kJoin);
            CHECK_FALSE(m.TakeRequest().has_value());
            continue;
        }
        if (a == "back") {
            m.Press(Input::kBack);
        } else {
            SelectRow(m, a);
            m.Press(Input::kDecide);
        }
        CHECK(m.page() == Page::kJoin);
        CHECK(Selected(m) == "Paste code and join");
        const auto r = m.TakeRequest();
        REQUIRE(r.has_value());
        CHECK(r->kind == (a == "Yes" ? Request::Kind::kJoinUnsaved : Request::Kind::kStaySaving));
    }
}

TEST_CASE("pause tab: Join: the rows that join say the game is saved first, only while it would be") {
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    CoopPauseMenu::Menu::Found pub{"forest-4821", "Public game, Players 1/8", "forest-4821", 0, true, "forest-4821",
                                   1, 8, true, true, false, {}};
    CoopPauseMenu::Menu::Found priv{"kokiri (Saria)", "Needs the host's password, Players 1/4", "kokiri", 0, true,
                                    "Saria", 1, 4, true, false, false, {}};
    const auto help = [&m](const std::string& row) {
        SelectRow(m, row);
        return m.view().help;
    };
    for (const bool first : {false, true, false}) {
        CAPTURE(first);
        Session s;
        s.save_first = first;
        m.SetSession(s);
        m.Open(Page::kJoin);
        m.SetRejoin("Saria", "ABCDE-FGHJK");
        CHECK((help("Paste code and join") == CoopPauseMenu::kPasteSavesHelp) == first);
        CHECK((help("Join Saria again") == CoopPauseMenu::kRejoinSavesHelp) == first);
        s.rejoin_keeps = true;   // (back into the game whose link kept dropping: nothing is saved, the game goes on)
        m.SetSession(s);
        CHECK(help("Join Saria again").find("Joins the last game you were in") == 0);
        CHECK((help("Paste code and join") == CoopPauseMenu::kPasteSavesHelp) == first);
        m.SetFound({pub, priv}, "");
        SelectRow(m, "Public games");
        m.Press(Input::kDecide);
        REQUIRE(m.page() == Page::kFind);
        CHECK((help("forest-4821") == CoopPauseMenu::kJoinSavesHelp) == first);
        CHECK(help("kokiri (Saria)").find("Fills in the Join page") == 0);   // (this press joins nothing yet)
        m.Press(Input::kDecide);
        REQUIRE(m.page() == Page::kAddress);
        CHECK(help("Join") == (first ? CoopPauseMenu::kJoinSavesHelp : "Joins your friend's game."));
    }
}

TEST_CASE("pause tab: Join offers the last game again under Paste, one press") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kJoin);
    m.SetRejoin("Saria", "ABCDE-FGHJK");
    // (P2: Paste code and join stays first and keeps the cursor; the title's list still takes it: SetRejoin)
    CHECK(Names(m) == std::vector<std::string>{"Paste code and join", "Join Saria again", "Games near you",
                                               "Public games", "Type an address"});
    CHECK(Selected(m) == "Paste code and join");
    SelectRow(m, "Join Saria again");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kJoin);
    CHECK(r->text == "ABCDE-FGHJK");
    m.SetRejoin("", "ABCDE-FGHJK");
    CHECK(m.view().rows[1].name == "Join your friend again");
    m.SetRejoin("Saria", "");
    CHECK(m.view().rows[1].name == "Games near you");
}

TEST_CASE("pause tab: Join a game: the games found are its rows, a public game joins in one press with no password, a "
          "private one asks for it") {
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    m.Open(Page::kJoin);
    CoopPauseMenu::Menu::Found pub{"forest-4821", "Public game, Players 1/8", "forest-4821", 0, true, "forest-4821",
                                   1, 8, true, true, false, {}};
    CoopPauseMenu::Menu::Found priv{"kokiri (Saria)", "Needs the host's password, Players 1/4", "kokiri", 0, true,
                                    "Saria", 1, 4, true, false, false, {}};
    m.SetFound({pub, priv}, "");
    CHECK(SelectedValue(m) == "Paste");
    CHECK(m.view().rows[static_cast<std::size_t>(Index(m, "Public games"))].value == "2");   // (P2: the list's count on its row)
    SelectRow(m, "Public games");
    m.Press(Input::kDecide);
    REQUIRE(m.page() == Page::kFind);
    // design-native-tabs-redesign P2: List options first, then the games
    CHECK(Names(m) == std::vector<std::string>{"List options", "forest-4821", "kokiri (Saria)"});
    SelectRow(m, "forest-4821");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kJoin);
    CHECK(r->text == "forest-4821@relay.example.net:27530 " + coop::protocol::public_join_password("forest-4821"));
    // A private game: Type an address's page with the room typed and the password row chosen; nothing is tried.
    m.Open(Page::kFind);
    m.SetFound({pub, priv}, "");
    SelectRow(m, "kokiri (Saria)");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kAddress);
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
    m.Open(Page::kFind);
    const auto nm = [](int i) { return std::string("room-") + (i < 10 ? "0" : "") + std::to_string(i); };
    const auto rooms = [&](int n) {
        std::vector<Menu::Found> out;
        for (int i = 0; i < n; ++i) {
            out.push_back({nm(i), "1/32", nm(i), 0, true, "Host", 31 - i, 32, true, false, false, {}});   // (most players first)
        }
        return out;
    };
    m.SetFound(rooms(kFindPerPage), "");   // (one page: no Page row)
    CHECK(Index(m, "Page") == -1);
    CHECK(Names(m).size() == 1u + kFindPerPage);
    m.SetFound(rooms(2 * kFindPerPage + 3), "");   // (three pages)
    REQUIRE(Names(m).size() == 2u + kFindPerPage);
    const int page = Index(m, "Page");
    REQUIRE(page == 1);   // (right under List options, before the games)
    const auto at = [&]() { return m.view().rows[static_cast<std::size_t>(page)].value; };
    CHECK(at() == "1/3");
    CHECK(m.view().rows[1].kind == CoopPauseMenu::RowKind::kChoice);
    CHECK(Names(m)[2] == "room-00");
    SelectRow(m, "Page");
    m.Press(Input::kRight);
    CHECK(at() == "2/3");
    CHECK(Selected(m) == "Page");   // (the cursor stays on it)
    CHECK(Names(m)[2] == nm(kFindPerPage));
    m.Press(Input::kDecide);   // (A: the page after)
    CHECK(at() == "3/3");
    CHECK(Names(m).size() == 2u + 3u);   // (the last page's three)
    m.Press(Input::kRight);   // (round: the first)
    CHECK(at() == "1/3");
    m.Press(Input::kLeft);    // (round: the last)
    CHECK(at() == "3/3");
    // A game on the last page fills Type an address's page with its own room.
    SelectRow(m, nm(2 * kFindPerPage + 2));
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kAddress);
    CHECK(m.join_text() == nm(2 * kFindPerPage + 2) + "@relay.example.net:27530");
}

TEST_CASE("pause tab: List options: which list, a search, what to show and the order, the Join page shows the games") {
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    m.Open(Page::kJoin);
    SelectRow(m, "Public games");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kFind);
    CHECK(m.find_online());
    SelectRow(m, "List options");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kFindOptions);
    CHECK(Names(m) == std::vector<std::string>{"Search", "Show", "Sort", "Refresh"});   // (P2: no List: a row each)
    CHECK(Selected(m) == "Search");
    m.SetFound({{"kokiri (Saria)", "1/4", "kokiri", 0, true, "Saria", 1, 4, true, false},
                {"forest (Mido)", "Full", "forest", 0, false, "Mido", 4, 4, true, false}}, "");
    const auto games = [&]() {
        Menu j = m;
        j.Press(Input::kBack);   // (B: the list's page, on its List options row)
        CHECK(j.page() == Page::kFind);
        CHECK(Selected(j) == "List options");
        std::vector<std::string> out = Names(j);
        out.erase(out.begin());   // (List options)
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
    // This network's games (Games near you): an address and its port, Join next
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kFind);
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kJoin);
    CHECK(Selected(m) == "Public games");   // (B: back on the row that opened the list)
    SelectRow(m, "Games near you");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.find_online());
    CHECK(Names(m) == std::vector<std::string>{"List options", "Looking for games..."});
    m.SetFound({{"Saria's game", "1/4", "192.168.1.20", 27511, true, "Saria", 1, 4, true, false}}, "");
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
    CHECK(Names(m) == std::vector<std::string>{"In your friend's game", "Resync from host", "Unstuck", "Auto-rejoin", "Game rules", "Leave the game"});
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

TEST_CASE("pause tab: a guest in the friend's save: Leave says it goes to the title, any other end leaves a Title screen row") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    Session s = Joined();
    s.leave_to_title = s.title_row = true;
    s.lines.clear();   // (they stand in for the rows' help on Your game)
    m.SetSession(s);
    CHECK_FALSE(Has(m, "Title screen"));   // (in the game: Leave is the way)
    m.Open(Page::kYourGame);
    SelectRow(m, "Leave the game");
    CHECK(m.view().help == CoopPauseMenu::kLeaveToTitleHelp);
    m.Press(Input::kDecide);
    CHECK(Has(m, "Back to the title and your own saves."));   // (seen with the cursor still on No)
    m.Press(Input::kDown);
    CHECK(Selected(m) == "Yes");
    CHECK(m.view().help == CoopPauseMenu::kLeaveToTitleHelp);
    m.Press(Input::kBack);
    // the host ended it, turned away, the link lost: the row, never under the cursor by itself
    Session over;
    over.title_row = true;
    m.Open(Page::kMain);
    m.SetSession(over);
    CHECK(Names(m) == std::vector<std::string>{"Host a game", "Join a game", "Title screen", "Local co-op", "Settings"});
    CHECK(Selected(m) != "Title screen");
    SelectRow(m, "Title screen");
    CHECK(m.view().help == CoopPauseMenu::kTitleRowHelp);
    m.Press(Input::kDecide);
    const auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kToTitle);
    // on the title, on the player's own save, a host and a race guest: as before
    m.SetTitle(true);
    CHECK_FALSE(Has(m, "Title screen"));
    m.SetTitle(false);
    m.SetSession(Session{});
    CHECK_FALSE(Has(m, "Title screen"));
    s = Joined();
    s.lines.clear();
    m.SetSession(s);
    m.Open(Page::kYourGame);
    SelectRow(m, "Leave the game");
    CHECK(m.view().help == "Leaves your friend's game (asks first).");
    m.Press(Input::kDecide);
    CHECK(Has(m, "Your friend's game goes on without you."));
}

TEST_CASE("pause tab: co-op that came with the game's start: Your game works as a guest's, Host and Join say why not") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    Session s;
    s.by_launcher = true;
    s.state = State::kJoined;   // (the harness's and Join.bat's: connected from the start)
    s.players = 3;
    m.SetSession(s);
    // (M11: a guest has no code to give: no Invite a friend row)
    CHECK(Names(m) == std::vector<std::string>{"Your game", "Local co-op", "Customize Link", "Settings"});
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kYourGame);
    CHECK(Has(m, "Leave the game"));   // (design 4.4: Your game works as a guest's)
    CHECK_FALSE(m.TakeRequest().has_value());
    // Host and Join (only by Open: F-keys, the title): one NOTE, nothing to press, nothing started
    const std::vector<std::string> launcher{"Leave this game first (Your game page)."};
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
    m.Press(Input::kDecide);   // (P2: a question page asks, No first; no "Press again")
    CHECK_FALSE(m.TakeRequest());
    REQUIRE(m.page() == Page::kQuestion);
    CHECK(m.view().rows[0].name == "Start the games?");
    CHECK(Names(m) == std::vector<std::string>{"Start the games?", "No, stay", "Yes"});   // (no note row)
    CHECK(Selected(m) == "No, stay");
    CHECK(m.view().help.find("Save first") != std::string::npos);
    m.Press(Input::kDecide);   // (No: back on the row, nothing started)
    CHECK_FALSE(m.TakeRequest());
    CHECK(m.page() == Page::kLocal);
    CHECK(Selected(m) == "Start the games");
    m.Press(Input::kDecide);
    m.Press(Input::kBack);     // (B is No too)
    CHECK(m.page() == Page::kLocal);
    CHECK_FALSE(m.TakeRequest());
    m.Press(Input::kDecide);
    SelectRow(m, "Yes");
    m.Press(Input::kDecide);   // (Yes starts)
    CHECK(m.page() == Page::kLocal);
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
    CHECK(m.view().help.find("it asks first: everyone saves, then Yes.") != std::string::npos);
    m.Press(Input::kDecide);   // (the first press: a plain Place)
    auto r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->text == "3");
    // the kit answers: games 2 and 3 no longer fit
    l.note = "Everyone save, then Yes: restarts 2, 3.";
    l.confirm = {2, 3};
    m.SetLocal(l);   // (P2: the ask comes on the Local page: a question page, No first)
    REQUIRE(m.page() == Page::kQuestion);
    CHECK(Names(m) == std::vector<std::string>{"Start the games?", "No, stay", "Yes"});
    CHECK(Selected(m) == "No, stay");
    CHECK(m.view().help.find("it asks first: everyone saves, then Yes.") != std::string::npos);
    CHECK(m.local_reshape());
    // kept while the menu closes and opens again (the players save in the game)
    m.Hide();
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kLocal);
    CHECK(m.local_reshape());
    SelectRow(m, "Place the windows");
    CHECK(SelectedValue(m).empty());   // (no "Press again")
    m.Press(Input::kDecide);   // (Place asks again; Yes confirms the list)
    CHECK_FALSE(m.TakeRequest());
    REQUIRE(m.page() == Page::kQuestion);
    SelectRow(m, "Yes");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kLocal);
    CHECK(Selected(m) == "Place the windows");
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
    CHECK(m.page() == Page::kQuestion);
    l.confirm.clear();
    m.SetLocal(l);   // (nothing left to ask: the question page goes, back on Place)
    CHECK_FALSE(m.local_reshape());
    CHECK(m.page() == Page::kLocal);
    CHECK(Selected(m) == "Place the windows");
    REQUIRE(armed(l));
    m.Press(Input::kBack);   // (B on the question: No, the ask forgotten)
    CHECK(m.page() == Page::kLocal);
    CHECK_FALSE(m.local_reshape());
    REQUIRE(armed(l));
    SelectRow(m, "No, stay");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.local_reshape());
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kMain);
    for (const char* row : {"Layout", "Picture", "Games on this PC"}) {
        CAPTURE(row);
        REQUIRE(armed(l));   // (armed off the page: no question; the Local page then)
        CHECK(m.page() == Page::kMain);
        m.Open(Page::kLocal);
        CHECK(m.local_reshape());
        SelectRow(m, row);
        m.Press(Input::kRight);
        CHECK_FALSE(m.local_reshape());
        SelectRow(m, row);
        m.Press(Input::kLeft);   // (back as it was)
        (void)m.TakeRequest();
        m.Press(Input::kBack);
    }
    m.Open(Page::kLocal);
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
    CHECK(Names(g) == std::vector<std::string>{"Leave this game first (Your game page).", "Local co-op hosts a game of its own."});
    // player 3's own game: what it is, no Start
    Menu e;
    e.Show(CoopTitleMenu::Options{});
    e.Open(Page::kLocal);
    LocalGames extra;
    extra.player = 3;
    e.SetLocal(extra);
    const View v = e.view();
    REQUIRE(v.rows.size() == 3);
    CHECK(v.rows[0].name == "This game is player 3 on this PC.");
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
    CHECK(v.rows[2].name.find("Settings, Controls") != std::string::npos);
    CHECK(v.rows[4].name.find("docs/play-lan.md") != std::string::npos);   // (M7: the kit ships no PLAY-LAN.md)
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
    CHECK(v.title == "Commands");   // (the title is the open page's name)
    for (const auto& [page, title] : {std::pair{Page::kSetGame, "Game settings"}, std::pair{Page::kSetYou, "Your player"},
                                      std::pair{Page::kHvRules, "Villain rules"}}) {
        Menu other;
        other.Show(o);
        other.Open(page);
        CHECK(other.view().title == title);
    }
    REQUIRE(v.rows.size() == 2 + Commands().size());
    CHECK(v.rows[0].name == "Open the chat");
    CHECK(v.rows[0].value == "Y");
    CHECK(v.help.find("Press Y") != std::string::npos);
    CHECK(v.help.find("Settings, You, Chat key") != std::string::npos);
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
    CHECK(v.help.find("Settings, You, Chat key") != std::string::npos);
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
                                               "List my room", "Password on this network",
                                               "Ask about new players"});
    View v = m.view();
    CHECK(v.rows[1].value == "27510");
    CHECK(v.rows[2].value == "Squadala relay");   // (the relay: the built-in one)
    CHECK(v.rows[3].value == "None");   // (no room name)
    CHECK_FALSE(v.rows[4].on);   // (List my room: off unless turned on)
    CHECK(v.rows[5].value == "Not needed");   // (the password on this network: not needed unless chosen, row 251)
    m.Open(Page::kSetGame);
    CHECK(Names(m) == std::vector<std::string>{"Auto-rejoin", "Match the host's mods", "Come back where I left",
                                               "Damage taken", "New Game+", "Saves", "Original game"});
    CHECK_FALSE(m.view().rows[0].on);   // (Auto-rejoin: off unless turned on)
    CHECK(m.view().rows[1].on);   // (Match the host's mods: on unless turned off, design-mods-in-multiplayer-0152)
    CHECK(m.view().rows[2].on);   // (Come back where I left: on unless turned off, design-join-load-place-0142)
    m.Open(Page::kSetVoice);
    CHECK(Names(m) == std::vector<std::string>{"Proximity voice chat"});   // (off: no Voice mode row)
    CHECK(m.view().rows[0].kind == RowKind::kToggle);
    CHECK_FALSE(m.view().rows[0].on);
    m.Open(Page::kSetMap);
    CHECK(Names(m) == std::vector<std::string>{"Show players on map", "Names on map", "Name tags", "Party health", "Enemy hearts"});
    CHECK_FALSE(m.view().rows[4].on);   // (Enemy hearts: off unless turned on, design-enemy-health-display)
    m.Open(Page::kSetControls);
    CHECK(Names(m) == std::vector<std::string>{"Commands", "Aim with the left stick"});   // (no patch 0015: no input rows)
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
    REQUIRE(v.rows.size() == 5);   // (Settings > Map: the two map rows, then Name tags, Party health, Enemy hearts)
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

TEST_CASE("pause tab: Settings > Map > Party health: Hearts unless switched to Bar, alone, saved") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSetMap);
    SelectRow(m, "Party health");
    const auto row = [&] { return m.view().rows[static_cast<std::size_t>(m.view().selected)]; };
    CHECK(row().value == "Hearts");
    CHECK_FALSE(m.options().party_bar);
    m.Press(Input::kDecide);
    CHECK(m.options().party_bar);
    CHECK(row().value == "Bar");
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kLeft);
    CHECK_FALSE(m.options().party_bar);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kRight);
    CHECK(m.options().party_bar);
    CHECK(m.options().name_tags);   // (its own option: nothing else moves)
    CHECK_FALSE(m.options().enemy_hearts);
}

TEST_CASE("pause tab: Settings > Map > Name tags (player-markers-toggle-0144): on unless turned off, alone, saved") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSetMap);
    SelectRow(m, "Name tags");
    const auto row = [&] { return m.view().rows[static_cast<std::size_t>(m.view().selected)]; };
    CHECK(row().kind == RowKind::kToggle);
    CHECK(row().on);   // (default ON: as before the row)
    CHECK(m.options().name_tags);
    m.Press(Input::kDecide);   // name tags off alone: the map rows stay on
    CHECK_FALSE(m.options().name_tags);
    CHECK(m.options().map_players);
    CHECK(m.options().map_names);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    CHECK_FALSE(row().on);
    SelectRow(m, "Show players on map");   // both off
    m.Press(Input::kLeft);
    CHECK_FALSE(m.options().map_players);
    CHECK_FALSE(m.options().name_tags);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Open(Page::kSettings);
    SelectRow(m, "Map");
    CHECK(row().value == "Off");   // (the page row: Off only when neither shows anyone)
    m.Open(Page::kSetMap);
    SelectRow(m, "Name tags");
    m.Press(Input::kRight);
    CHECK(m.options().name_tags);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kRight);   // (right keeps it on)
    CHECK(m.options().name_tags);
    SelectRow(m, "Show players on map");   // map off alone: name tags stay on
    CHECK_FALSE(m.options().map_players);
    CHECK(m.options().name_tags);
}

TEST_CASE("pause tab: Settings > Controls > Aim with the left stick (design-n64-aim-stick-0152): Off, On, Inverted, saved") {
    using CoopAimStick::Mode;
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSetControls);
    SelectRow(m, "Aim with the left stick");
    const auto row = [&] { return m.view().rows[static_cast<std::size_t>(m.view().selected)]; };
    CHECK(row().kind == RowKind::kChoice);
    CHECK(row().value == "Off");   // (default OFF)
    m.Press(Input::kDecide);
    CHECK(m.options().aim_stick[0] == Mode::kOn);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    CHECK(row().value == "On");
    m.Press(Input::kRight);
    CHECK(m.options().aim_stick[0] == Mode::kInverted);
    CHECK(row().value == "Inverted");
    m.Press(Input::kRight);
    CHECK(m.options().aim_stick[0] == Mode::kOff);
    m.Press(Input::kLeft);
    CHECK(m.options().aim_stick[0] == Mode::kInverted);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    for (int seat = 1; seat < CoopAimStick::kSeats; ++seat) CHECK(m.options().aim_stick[static_cast<std::size_t>(seat)] == Mode::kOff);
    m.Open(Page::kSetMap);   // (one home: not on the other pages)
    for (const auto& r : m.view().rows) CHECK(r.name != "Aim with the left stick");
}

TEST_CASE("pause tab: Settings > Controls: one left stick aim row per extra local player in play (design-n64-aim-stick-0152)") {
    using CoopAimStick::Mode;
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetInputRows("Controller: 1 - Pad", "Keyboard and mouse: Window in front");
    m.Open(Page::kSetControls);
    const auto seats = [&] {
        std::vector<std::string> out;
        for (const auto& r : m.view().rows) {
            if (r.name.find("left stick aim") != std::string::npos) out.push_back(r.name);
        }
        return out;
    };
    CHECK(seats().empty());   // (no extra local player: the page as it was)
    m.SetAimSeats({false, true, false, true});
    CHECK(seats() == std::vector<std::string>{"Player 2: left stick aim", "Player 4: left stick aim"});
    m.SetAimSeats({false, true, true, true});
    CHECK(seats().size() == 3);
    CHECK(m.view().rows.size() <= 7u);
    for (const auto& r : m.view().rows) CHECK(r.name.size() <= 24u);
    SelectRow(m, "Player 3: left stick aim");
    CHECK(m.view().help.size() <= 160);
    m.Press(Input::kDecide);
    CHECK(m.options().aim_stick == CoopAimStick::Modes{Mode::kOff, Mode::kOff, Mode::kOn, Mode::kOff});   // its own entry alone
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kRight);
    CHECK(m.options().aim_stick[2] == Mode::kInverted);
    CHECK(m.view().rows[static_cast<std::size_t>(m.view().selected)].value == "Inverted");
    m.Press(Input::kRight);
    CHECK(m.options().aim_stick == CoopAimStick::Modes{});
}

TEST_CASE("name tags switch (player-markers-toggle-0144): off hides every other player's marker, on hides nothing more") {
    CoopHook::Markers in;
    CoopHook::Marker hero, edge, self;
    hero.tag = "Saria";
    hero.tag_head = true;
    edge.tag = "Darunia";
    edge.edge = true;
    self.self = true;
    // (a Villain the host's rule hides never reaches the list: CoopHvSideGame::TagShown, view.hidden)
    in.items = {hero, edge, self};
    CoopHook::Markers on = in;
    CoopHook::KeepShownTags(on, true);
    CHECK(on.items.size() == 3);   // on: exactly what the producer gave (nothing added, nothing taken)
    CoopHook::Markers off = in;
    CoopHook::KeepShownTags(off, false);
    REQUIRE(off.items.size() == 1);   // off: no tag over a head, no edge arrow; our own debug marker only
    CHECK(off.items[0].self);
    CoopHook::Markers none;   // (solo: no markers at all, either way)
    CoopHook::KeepShownTags(none, false);
    CHECK(none.items.empty());
    CoopHook::Markers hidden_villain;   // a hidden Villain stays hidden with tags on: the switch never adds one
    hidden_villain.items = {self};
    CoopHook::KeepShownTags(hidden_villain, true);
    CHECK(hidden_villain.items.size() == 1);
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
    CHECK(Names(m) == std::vector<std::string>{"Controller", "Keyboard and mouse", "Commands", "Aim with the left stick"});   // (Settings > Controls)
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
    CHECK(Names(m) == std::vector<std::string>{"Commands", "Aim with the left stick"});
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
    CHECK(v.rows[1].kind == RowKind::kNote);   // (fix-menu-help-fit-0141-2: how the colour rows work, on the page)
    CHECK(v.rows[1].name == CoopLookMenu::kListHowTo);
    CHECK(v.rows[2].kind == RowKind::kHeading);
    CHECK(v.rows[2].name == "Tunic");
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
    m.Click(4, 1);   // Goron Tunic (Your name, the note, Tunic, Kokiri Tunic above it)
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
    m.Open(Page::kAddress);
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
    m.Open(Page::kAddress);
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
    m.Open(Page::kAddress);
    SelectRow(m, "Type a room or address");
    m.Press(Input::kDecide);
    CHECK(m.typing());
    for (const char c : std::string("queue")) {
        CHECK(m.Char(static_cast<unsigned char>(c)));
    }
    CHECK(m.typing());
    CHECK(m.page() == Page::kAddress);
    m.Press(Input::kDecide);
    CHECK_FALSE(m.typing());
    CHECK(m.join_text() == "queue");   // (a typed bare name stays as typed: Join tries a PC first, then the room)
    // the Password row: the same
    Menu p;
    p.Show(CoopTitleMenu::Options{});
    p.Open(Page::kAddress);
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
    CHECK(p.page() == Page::kAddress);
    CHECK(SelectedValue(p) == "******_");
    p.Press(Input::kDecide);
    CHECK(p.join_text() == "10.0.0.2:28000 qEeQue");
}

// Owner photo 2026-11-19: the Multiplayer tab's value column was empty. Every page row says where it stands and
// carries the page arrow (right), so the cell is never blank.
TEST_CASE("pause tab: every first-page row has the page arrow, a value but Settings'") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    const View v = m.view();
    REQUIRE(v.rows.size() == 5);
    for (const Row& r : v.rows) {
        CHECK(r.value.empty() == (r.name == "Settings"));   // (M17: Settings says nothing beside it)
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
    m.Open(Page::kSettings);   // (P2, M17: the name is on Settings' You row, not on the first page)
    CHECK(m.view().rows[static_cast<std::size_t>(Index(m, "You"))].value == "AVeryLong...");
}

TEST_CASE("pause tab: the Settings row's name is cut on a character, not in the middle of one") {
    Menu m;
    CoopTitleMenu::Options o;
    o.name = "Ab\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9";   // 2 + 8 two-byte letters: byte 9 is mid-letter
    m.Show(o);
    m.Open(Page::kSettings);
    const std::string v = m.view().rows[static_cast<std::size_t>(Index(m, "You"))].value;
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

// The row called NAME, a copy it owns (or none: == nullptr). A copy, not a Row* into the View: m.view() is a
// temporary, and a pointer kept past its full expression read freed memory (tsan, Build 48604599216).
struct FoundRow {
    std::optional<Row> row;
    const Row* operator->() const { return &*row; }
    const Row& operator*() const { return *row; }
    bool operator==(std::nullptr_t) const { return !row; }
    bool operator!=(std::nullptr_t) const { return row.has_value(); }
};

// Every Page: the enum from kMain until PageWord names no more (its switch names each value; "unknown" past the last).
std::vector<Page> AllPages() {
    std::vector<Page> all;
    for (int i = 0; std::string(PageWord(static_cast<Page>(i))) != "unknown"; ++i) all.push_back(static_cast<Page>(i));
    return all;
}

FoundRow RowNamed(const View& v, const std::string& name) {
    for (const Row& r : v.rows) {
        if (r.name == name) return {r};
    }
    return {};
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
        const auto r = RowNamed(m.view(), name);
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
    // "Match the host's mods": on unless turned off, saved at once.
    SelectRow(m, "Match the host's mods");
    CHECK(Fits(*RowNamed(m.view(), "Match the host's mods")));
    CHECK(m.options().match_host_mods);
    m.Press(Input::kDecide);
    CHECK_FALSE(m.options().match_host_mods);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kRight);
    CHECK(m.options().match_host_mods);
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
    // "Enemy hearts" (design-enemy-health-display P3): our own, on the Map page; A turns it, Left off, Right on.
    m.Open(Page::kSetMap);
    SelectRow(m, "Enemy hearts");
    CHECK(m.view().help.find("Z-target") != std::string::npos);
    CHECK_FALSE(m.options().enemy_hearts);
    m.Press(Input::kDecide);
    CHECK(m.options().enemy_hearts);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kLeft);
    CHECK_FALSE(m.options().enemy_hearts);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    m.Press(Input::kRight);
    CHECK(m.options().enemy_hearts);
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
    CHECK(Names(m) == std::vector<std::string>{"Who can join", "Approve joins", "Ask about new players"});
    s.password = "abcdefghijklmnopqrst";
    m.SetSession(s);
    // design-menu-ux 3.1: Join password (A shows or hides it; shown: Change join password under it)
    CHECK(Names(m) == std::vector<std::string>{"Who can join", "Approve joins", "Ask about new players",
                                               "Join password"});
    SelectRow(m, "Join password");
    CHECK(SelectedValue(m) == "Hidden");
    CHECK(m.view().confirm == "Choose");
    CHECK(Fits(*RowNamed(m.view(), "Join password")));
    m.Press(Input::kDecide);   // shown: ten a line, in fives
    CHECK_FALSE(m.TakeRequest().has_value());
    View v = m.view();
    CHECK(v.rows[3].name == "Join password");   // (under Who can join, Approve joins, Ask about new players)
    CHECK(v.rows[3].value == "abcde fghij");
    CHECK(v.rows[4].name.empty());
    CHECK(v.rows[4].value == "klmno pqrst");
    CHECK(v.rows[5].name == "Change join password");
    CHECK(Fits(v.rows[5]));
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
    CHECK(v.rows[3].value == "xxxxx xxxxx");
    CHECK(v.rows[5].value == "xxxxx xxxxx...");
    CHECK(v.rows[6].name == "Change join password");
    for (std::size_t i = 3; i <= 6; ++i) CHECK(Fits(v.rows[i]));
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

// owner-rando-settings-string-too-long-0152, its related rows: the window's text field starts from View::field and sends
// all it holds back (Menu::SetTyped), so a row's drawing (stars, a "_" cursor) must never be in it.
TEST_CASE("pause tab: the window's field is the typed text, a password's starts empty and never holds its stars") {
    const auto cps = [](const std::string& s) { return std::vector<std::uint32_t>(s.begin(), s.end()); };
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    CHECK_FALSE(m.view().field.has_value());
    m.Open(Page::kSetYou);
    SelectRow(m, "Your name");
    m.Press(Input::kDecide);
    REQUIRE(m.typing());
    REQUIRE(m.SetTyped(cps("Saria_")));
    CHECK(m.view().field == std::optional<std::string>("Saria_"));   // (a "_" typed is the name's own)
    m.Press(Input::kDecide);
    CHECK_FALSE(m.view().field.has_value());

    m.Open(Page::kAddress);
    SelectRow(m, "Type a room or address");
    m.Press(Input::kDecide);
    REQUIRE(m.SetTyped(cps("192.168.1.50:28000")));
    CHECK(m.view().field == std::optional<std::string>("192.168.1.50:28000"));
    m.Press(Input::kDecide);
    SelectRow(m, "Password");
    m.Press(Input::kDecide);
    REQUIRE(m.typing());
    REQUIRE(m.SetTyped(cps("Secret7")));
    CHECK(m.view().field == std::optional<std::string>(""));
    m.Press(Input::kDecide);
    CHECK(m.join_text() == "192.168.1.50:28000 Secret7");
    // Opened again: the field starts empty (before: "*******_", sent back as the password). Enter alone keeps it.
    SelectRow(m, "Password");
    m.Press(Input::kDecide);
    REQUIRE(m.typing());
    CHECK(m.view().field == std::optional<std::string>(""));
    m.Press(Input::kDecide);
    CHECK(m.join_text() == "192.168.1.50:28000 Secret7");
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
    // Enter on nothing: a new random one is asked for, and the row said so while it was empty
    m.Press(Input::kDecide);
    CHECK(m.view().help.find("leave it empty and press Enter") != std::string::npos);
    CHECK(m.view().help.find("at least 6 characters") != std::string::npos);   // (the host's rule, said before it refuses)
    m.Char('x');
    CHECK(m.view().help.find("6 to 128 characters") != std::string::npos);
    CHECK(m.view().help.find("leave it empty") == std::string::npos);
    m.Press(Input::kErase);
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kSetPassword);
    CHECK(r->text.empty());
    SelectRow(m, "Change join password");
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
    CHECK(Names(m) == std::vector<std::string>{"Saria asks to join", "Players", "Who can join", "Game rules",
                                               "Unstuck", "Connection", "Stop hosting"});   // (design-unstuck-row-0143: Copy invite code yields)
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
    m.Open(Page::kFindOptions);
    REQUIRE(m.page() == Page::kFindOptions);
    m.SetFound({{"kokiri (Saria)", "1/4", "kokiri", 0, true, "Saria", 1, 4, true, false}}, "");
    CHECK(Names(m) == std::vector<std::string>{"Search", "Show", "Sort", "Refresh"});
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
    // This network's list (Games near you): its own words
    m.Press(Input::kBack);
    REQUIRE(m.page() == Page::kJoin);
    SelectRow(m, "Games near you");
    m.Press(Input::kDecide);
    SelectRow(m, "List options");
    m.Press(Input::kDecide);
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
    const std::size_t rows = m.view().rows.size();
    m.SetCharacter(true);
    // (fix-menu-help-fit-0141-2: said once on the page, two note lines under how the rows work; the row's own help
    // stays as it is, so it fits the - page's 4 lines)
    View v = m.view();
    CHECK(v.help == own);
    CHECK(v.rows[0].name == "Your name");   // the rows stay as they are
    REQUIRE(v.rows.size() == rows + 2);
    CHECK(v.rows[1].name == CoopLookMenu::kListHowTo);
    CHECK(v.rows[2].kind == RowKind::kNote);
    CHECK(v.rows[2].name == Menu::kCharacterNote);
    CHECK(v.rows[3].name == Menu::kCharacterOwnNote);
    CHECK(Selected(m) == "Kokiri Tunic");   // (the row picked stays picked)
    for (const char* note : {Menu::kCharacterNote, Menu::kCharacterOwnNote}) CHECK(std::string(note).size() <= 46);
    m.Press(Input::kDown);
    CHECK(Selected(m) == "Goron Tunic");
    m.SetCharacter(false);
    CHECK(m.view().rows.size() == rows);
    CHECK(Selected(m) == "Goron Tunic");
    m.Press(Input::kUp);
    m.Press(Input::kUp);
    CHECK(Selected(m) == "Your name");   // (Up from the first part, past the notes)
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
    // Your name, and the note over the rows it needs: no part rows, no second place for the colours
    const std::size_t rows = v.rows.size();
    REQUIRE(rows == 3);
    CHECK(v.rows[0].name == "Your name");
    CHECK(v.rows[1].kind == RowKind::kNote);
    CHECK(v.rows[1].name + " " + v.rows[2].name == Menu::kSnailHomeNote);
    RowFit::NothingCut(v, "Customize, Link's colours elsewhere");
    CHECK(v.selected == 0);
    // The pad stays on Your name; nothing reaches the hidden part rows.
    m.Press(Input::kDown);
    m.Press(Input::kRight);
    m.Press(Input::kUp);
    CHECK(m.view().rows.size() == rows);
    CHECK(m.view().selected == 0);
    CHECK_FALSE(m.TakeRequest().has_value());
    m.Select(1);
    m.Click(1, 1);
    CHECK(m.view().rows.size() == rows);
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
    REQUIRE(v.rows.size() == 6);   // (ntr-p6b: Search after the games, M18)
    CHECK(v.rows[0].value == "1/4  This network");
    CHECK(v.rows[1].value == "2/4  Public");
    CHECK(v.rows[2].value == "3/4  Public, password");
    CHECK(v.rows[3].value == "Full");
    CHECK(v.rows[3].fixed);
    CHECK(v.rows[4].name == "Search");
    CHECK(v.rows[5].name == "Enter a code or address");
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

TEST_CASE("pause tab: hosting, the Join pages' dim rows say why and how to join instead (fix-join-rows-blocked)") {
    // The player's report (12-10): Paste a code and Type an address dim, and A on them said "Not now." with the row's
    // own help ("Your friend sees the code on their Host screen..."), which read as the rows being broken.
    Menu m;
    CoopTitleMenu::Options o;
    m.Show(o);
    m.SetTitle(true);
    m.Open(Page::kJoin);
    (void)m.TakeRequest();
    m.SetFound({}, "");
    SelectRow(m, "Enter a code or address");
    m.Press(Input::kDecide);
    REQUIRE(m.page() == Page::kJoin);
    CHECK(Names(m) == std::vector<std::string>{"Paste a code", "Type an address", "Join"});
    // Not hosting: each row its own help.
    SelectRow(m, "Paste a code");
    CHECK(m.view().help.find("You are hosting") == std::string::npos);
    m.SetSession(Hosting(1));
    for (const char* row : {"Paste a code", "Type an address", "Join"}) {
        SelectRow(m, row);
        CHECK_MESSAGE(m.view().help.find("You are hosting a game.") != std::string::npos, row);
        CHECK_MESSAGE(m.view().help.find("Host, then Stop hosting") != std::string::npos, row);
    }
    SelectRow(m, "Paste a code");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest().has_value());   // (still nothing tried while hosting)
    CHECK(m.view().help.find("Stop hosting") != std::string::npos);
    // The title's list: every row dim while hosting, each says the same (B from the Join page while hosting goes
    // back to the title's menu; the list opened again).
    m.Open(Page::kFind);
    REQUIRE(m.page() == Page::kFind);
    SelectRow(m, "Enter a code or address");
    CHECK(m.view().help.find("You are hosting a game.") != std::string::npos);
    // The pause menu's Join page: the way out is under Your game.
    m.SetTitle(false);
    m.Open(Page::kJoin);
    SelectRow(m, "Paste code and join");
    CHECK(m.view().help.find("Your game, then Stop hosting") != std::string::npos);
    // Not hosting any more: the rows' own help again.
    m.SetSession(Session{});
    SelectRow(m, "Paste code and join");
    CHECK(m.view().help.find("You are hosting") == std::string::npos);
}

TEST_CASE("pause tab: a game of another version says which one it runs, and why it cannot be joined (fix-join-rows-blocked)") {
    Menu m;
    CoopTitleMenu::Options o;
    m.Show(o);
    m.SetTitle(true);
    m.Open(Page::kJoin);
    (void)m.TakeRequest();
    Menu::Found old{"Squadala public game (squadala)", "Runs 0.13.7", "squadala", 0, false, "squadala", 0, 16, false,
                    true, true, "This game runs co-op 0.13.7, an older version. Its host needs to update before you can join."};
    m.SetFound({old}, "");
    CHECK(m.view().rows[0].value == "Runs 0.13.7");
    SelectRow(m, "Squadala public game");
    CHECK(m.view().help.find("runs co-op 0.13.7") != std::string::npos);
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest().has_value());
    CHECK(m.view().help.find("Its host needs to update") != std::string::npos);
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
    CHECK(Names(m) == std::vector<std::string>{"Who can join", "Players", "Approve joins", "Level", "Scale with players", "Heroes vs Villains", "Trial of Courage", "Start hosting"});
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
    CHECK(Names(m) == std::vector<std::string>{"Who can join", "Players", "Room name", "Approve joins", "Level", "Scale with players", "Heroes vs Villains", "Trial of Courage", "Start hosting"});
    CHECK(m.view().rows[0].cell == 1);
    CHECK(SelectedValue(m) == "Public");
    m.Press(Input::kDecide);   // (A flips it back, as the left and right do)
    (void)m.TakeRequest();
    CHECK(m.view().rows[0].cell == 0);
    CHECK(Names(m) == std::vector<std::string>{"Who can join", "Players", "Approve joins", "Level", "Scale with players", "Heroes vs Villains", "Trial of Courage", "Start hosting"});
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
    CHECK(m.view().help.find("in DMs only") != std::string::npos);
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
    // (fix-public-join-guard-0144) A public game's own Approve joins: on by default, the row shows and flips it.
    SelectRow(m, "Who can join");
    m.Press(Input::kRight);
    (void)m.TakeRequest();
    REQUIRE(m.options().public_game);
    CHECK(m.options().public_approve_joins);
    SelectRow(m, "Approve joins");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.options().public_approve_joins);
    CHECK(m.options().approve_joins);   // (the private game's stays)
    (void)m.TakeRequest();
    m.Press(Input::kDecide);
    CHECK(m.options().public_approve_joins);
    (void)m.TakeRequest();
    SelectRow(m, "Who can join");
    m.Press(Input::kLeft);
    (void)m.TakeRequest();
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
    // Down but not out: the session's rules, so an INFO row until one runs (P2): A does nothing, no note; no On on
    // it alone (fix-menu-nits-pages-0141 M9: nothing reads switched on that cannot be changed)
    m.Open(Page::kDownButNotOut);   // (Game rules > Down but not out)
    SelectRow(m, "Down but not out");
    CHECK_FALSE(RowNamed(m.view(), "Down but not out")->fixed);
    CHECK(RowNamed(m.view(), "Down but not out")->value.empty());
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest().has_value());
    CHECK(m.NoteLines().empty());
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
    SelectRow(m, "Longer revives in boss fights");   // design-dbno-boss-revive-grow-0142: default On
    CHECK(RowNamed(m.view(), "Longer revives in boss fights")->on);
    CHECK(chat(Input::kDecide) == "/dbno boss off");
    s.dbno_boss = false;
    m.SetSession(s);
    CHECK(chat(Input::kDecide) == "/dbno boss on");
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
    // (P2: INFO rows, read, not dim: no arrows, the value as words; A does nothing)
    const auto info = [&](const char* name) {
        const auto row = RowNamed(m.view(), name);
        REQUIRE(row != nullptr);
        CHECK_FALSE(row->fixed);
        CHECK_FALSE(row->left);
        CHECK_FALSE(row->right);
        CHECK(row->kind == RowKind::kAction);
    };
    info("PvP");
    CHECK(RowNamed(m.view(), "PvP")->value == "On");
    m.Open(Page::kDownButNotOut);
    for (const char* name : {"Down but not out", "Bleed-out time", "Revive hold", "Revive hearts"}) info(name);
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
        CHECK(m.view().help.find("The host sets this") != std::string::npos);
        CHECK(m.view().confirm.empty());   // (nothing to press)
    }
    CHECK_FALSE(m.options().pvp);   // (a guest's file untouched)
}

// design-ngplus-dedicated-0153: the New Game+ row's help says whose level counts in the game we are in.
TEST_CASE("pause tab: New Game+'s help: ours counts alone and hosting, not as a guest or with no host") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetNgPlus(1, 2, 20);
    const auto help = [&m](const Session& s) {
        m.SetSession(s);
        m.Open(Page::kSetGame);
        SelectRow(m, "New Game+");
        return m.view().help;
    };
    const std::string ours = "In a game you host your level counts for everyone.";
    Session s;
    CHECK(help(s).find(ours) != std::string::npos);
    s = Joined();
    s.lines.clear();
    CHECK(help(s).find("Here the host's level counts, not yours.") != std::string::npos);
    s.no_host = true;
    CHECK(help(s).find("This server has no host: your level does not count here.") != std::string::npos);
    CHECK(help(s).find(ours) == std::string::npos);
    s.no_host = false;
    s.host_now = true;   // (the host left: this game hosts)
    CHECK(help(s).find(ours) != std::string::npos);
}

// design-official-game-host-rows-0145: a server with no hosting game (coop_pause: host_now false, no_host true even
// for the game HOST names): the guest's pages with the server's words; a press asks nothing and keeps the file.
TEST_CASE("pause tab: official game host rows: no host: guest rows, the server's words, PvP asks nothing") {
    Session s = Joined();
    s.lines.clear();   // (its status line would stand in for the rows' help on Your game)
    s.rules = true, s.dbno = true;
    s.no_host = true;
    Menu m;
    CoopTitleMenu::Options own;
    own.pvp = false;   // (not the default, so a press that changed it would show)
    m.Show(own);
    m.SetSession(s);
    m.SetRejoin("Saria", "ABCDE-FGHJK");
    m.Open(Page::kYourGame);
    REQUIRE_FALSE(m.view().rows.empty());
    CHECK(m.view().rows.front().name == "This public game has no host.");
    CHECK_FALSE(Has(m, "Players"));   // (no host's rows)
    SelectRow(m, "Game rules");
    CHECK(m.view().help == "This game's rules, set by its server.");
    m.Open(Page::kRules);
    for (const char* name : {"PvP", "Wait for the party", "Down but not out"}) {
        INFO(name);
        SelectRow(m, name);
        for (const Input in : {Input::kDecide, Input::kLeft, Input::kRight}) {
            m.Press(in);
            CHECK_FALSE(m.TakeRequest().has_value());
        }
        CHECK(m.view().help.find("The server sets this") != std::string::npos);
    }
    CHECK_FALSE(m.options().pvp);   // (the player's own next Host untouched)
    // The same game on a server with a hosting game, handed over: the migrated host's rows, a press asks.
    Session handed = Joined();
    handed.rules = true, handed.dbno = true;
    handed.host_now = true;
    Menu h;
    h.Show(CoopTitleMenu::Options{});
    h.SetSession(handed);
    h.Open(Page::kRules);
    SelectRow(h, "PvP");
    h.Press(Input::kDecide);
    const auto r = h.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->text == "/pvp on");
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

// Kit2 lanes (2026-12-11): the host's Scale with players row did not change on RIGHT or A while it was On (both
// asked for On). It has two values: A and either arrow flip it.
TEST_CASE("pause tab: Difficulty: Scale with players flips on A and on either arrow") {
    DifficultyState st;
    st.connected = true;
    st.can_edit = true;
    st.choice.auto_scale = true;
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetSession(Hosting(2));
    m.SetDifficulty(st, 2);
    m.Open(Page::kDifficulty);
    SelectRow(m, "Scale with players");
    for (const Input in : {Input::kRight, Input::kDecide, Input::kLeft}) {
        CAPTURE(static_cast<int>(in));
        m.Press(in);
        const auto r = m.TakeRequest();
        REQUIRE(r);
        const auto asked = CoopDifficulty::ParseChoice(r->text);
        REQUIRE(asked);
        CHECK(asked->auto_scale != st.choice.auto_scale);
        st.choice = *asked;   // (the server says it)
        m.SetDifficulty(st, 2);
    }
}

// Kit2 lanes (2026-12-11): a guest's Your game page had no way to the host's rules, so it never saw the Difficulty
// page's In force rows. Game rules is there now, and its Difficulty is the host's, read only.
TEST_CASE("pause tab: a guest's Your game opens the host's Game rules, Difficulty read only with In force") {
    DifficultyState st;
    st.connected = true;
    st.can_edit = false;
    for (const bool launcher : {false, true}) {
        CAPTURE(launcher);
        Session s = Joined();
        s.by_launcher = launcher;   // (a guest that came with the game's start: coop.ini's Join)
        Menu m;
        m.Show(CoopTitleMenu::Options{});
        m.SetSession(s);
        m.SetDifficulty(st, 2);
        m.Open(Page::kYourGame);
        CHECK(RowNamed(m.view(), "Connecting...") == nullptr);
        REQUIRE(RowNamed(m.view(), "Game rules") != nullptr);
        SelectRow(m, "Game rules");
        m.Press(Input::kDecide);
        CHECK(m.page() == Page::kRules);
        SelectRow(m, "Difficulty");
        m.Press(Input::kDecide);
        CHECK(m.page() == Page::kDifficulty);
        REQUIRE(RowNamed(m.view(), "In force: enemies") != nullptr);
        CHECK(RowNamed(m.view(), "Level")->fixed);
        m.Press(Input::kBack);
        m.Press(Input::kBack);
        CHECK(m.page() == Page::kYourGame);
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
    CHECK_FALSE(RowNamed(m.view(), "In force: enemies")->fixed);   // (there to be read: not dim)
    CHECK_FALSE(RowNamed(m.view(), "In force: bosses")->fixed);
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
    // Every page has a word: the enum walked up to the first value PageWord does not name (no hand list to forget).
    CHECK(AllPages().size() == static_cast<std::size_t>(Page::kReport) + 1);
    for (const Page p : AllPages()) CHECK(std::string(PageWord(p)) != "unknown");
}

// CoopTestInput::kMenuPages (the bridge's `menu open PAGE` words) is every page's word but the question page's (only
// a row asks one). In ctest, so dev-build -Test fails when a page is added and the list is not (fix-ntr-p2-red: P2's
// address + find-options reached hookshot.py, not the header; only the CI python-tools job compared them).
TEST_CASE("pause tab: kMenuPages names every page a step can open, PageWord's words") {
    std::vector<std::string> want;
    for (const Page p : AllPages()) {
        if (p != Page::kQuestion) want.emplace_back(PageWord(p));
    }
    std::vector<std::string> have(CoopTestInput::kMenuPages.begin(), CoopTestInput::kMenuPages.end());
    std::sort(want.begin(), want.end());
    std::sort(have.begin(), have.end());
    CHECK(have == want);
}

// design-perma-ban-0144 Phase 2: Settings > Hosting's "Ask about new players", on unless turned off.
TEST_CASE("pause tab: Settings: Ask about new players, on unless turned off, kept in coop-options.ini") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    CHECK(m.options().ask_new_players);
    m.Open(Page::kSetHosting);
    SelectRow(m, "Ask about new players");
    CHECK(RowNamed(m.view(), "Ask about new players")->on);
    m.Press(Input::kLeft);
    CHECK_FALSE(m.options().ask_new_players);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    std::string coop, options;
    m.options().Write(coop, options);
    CHECK(options.find("ask_new_players = off") != std::string::npos);
    CHECK_FALSE(CoopTitleMenu::Options::Read(coop, options).ask_new_players);
    m.Press(Input::kRight);
    CHECK(m.options().ask_new_players);
    coop.clear();
    options.clear();
    m.options().Write(coop, options);
    CHECK(options.find("ask_new_players") == std::string::npos);  // on: no line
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

// Review note 1b (voice-linux P2): player 2 to 9 of this PC's local co-op has voice off for the run (game 1 has it), so
// its Voice page shows that as a value to read, built like a guest's "The host sets this" lock; a plain game unchanged.
TEST_CASE("pause tab: Settings: a local seat's Voice rows are locked (game 1 has voice), a plain game's are not") {
    Menu m;
    CoopTitleMenu::Options o;
    o.voice = true;   // (the kit's file says on: game 1's setting)
    m.Show(o);
    m.SetMicrophones(std::vector<std::string>{"Mic A"});
    m.Open(Page::kSetVoice);
    const auto plain = Names(m);
    CHECK(plain == std::vector<std::string>{"Proximity voice chat", "Microphone", "Voice mode"});   // (no seat: as it was)
    m.SetLocalSeat(true);
    m.Open(Page::kSettings);
    SelectRow(m, "Voice");
    CHECK(SelectedValue(m) == "Off");   // (off in this game)
    m.Open(Page::kSetVoice);
    REQUIRE(Names(m) == std::vector<std::string>{"Proximity voice chat"});
    View v = m.view();
    CHECK(v.rows[0].kind == RowKind::kAction);   // (a value to read: no arrows, not dim)
    CHECK(v.rows[0].value == "Off");
    CHECK_FALSE(v.rows[0].fixed);
    CHECK(v.help.find("Game 1 has voice") != std::string::npos);
    CHECK(v.confirm.empty());   // (nothing to press)
    for (const Input in : {Input::kRight, Input::kLeft, Input::kDecide}) {
        m.Press(in);
        CHECK(m.options().voice);   // (the kit's line is not changed from a seat)
        CHECK_FALSE(m.TakeRequest().has_value());
    }
    m.SetLocalSeat(false);
    m.Open(Page::kSetVoice);
    CHECK(Names(m) == plain);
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
    REQUIRE(names.size() == plain.size() + 1);   // (P2: one line, so the page is <= 7 rows)
    CHECK(names[0] == CoopPauseMenu::kSkipTitleNotes[1]);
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
    CHECK(Options::Read("", "").group_save_offer);   // (design-rehost-newer-save-0153 phase 4: on unless turned off)
    CHECK(Options::Read("", "group_save_offer = on").group_save_offer);
    CHECK_FALSE(Options::Read("", "group_save_offer = off").group_save_offer);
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
                          Page::kGameModes, Page::kHvSetup, Page::kHvRules};
    if (in_game) {
        for (const Page p : {Page::kYourGame, Page::kInvite, Page::kConnection, Page::kWhoCanJoin}) out.push_back(p);
    } else {
        for (const Page p : {Page::kHost, Page::kJoin, Page::kFind, Page::kAddress, Page::kFindOptions}) out.push_back(p);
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
    const std::vector<std::string> guest{"Your game", "Local co-op", "Customize Link", "Settings"};   // (M11)
    const std::vector<Case> cases{
        {"solo", Session{}, off, ""},
        {"failed", failed, off, ""},
        {"hosting", StateOf(State::kHosting, true), in, "Copy invite code"},
        {"asking", asking, in, "Saria asks to join"},
        {"starting", StateOf(State::kStarting, true), in, "Copy invite code"},
        {"connecting", StateOf(State::kJoining, false), guest, "Leave the game"},
        {"waiting", StateOf(State::kWaitHost, false), guest, "Copy your answer code"},
        {"guest", StateOf(State::kJoined, false), guest, "Resync from host"},
        {"by_launcher", launcher, guest, "Resync from host"},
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

TEST_CASE("pause tab: fix-host-migration-page-0141: the page role follows the server's host now (RoleOf)") {
    struct Case {
        State state;
        bool hosting, host_now, launcher;
        Role role;
    };
    const std::vector<Case> cases{
        {State::kOff, false, false, false, Role::kNone},       {State::kFailed, true, false, false, Role::kNone},
        {State::kOff, false, true, false, Role::kNone},        // (left: a stale host flag is no host)
        {State::kOff, false, false, true, Role::kGuest},       // (launcher co-op not in yet: as before, in a session)
        {State::kStarting, true, false, false, Role::kHost},   {State::kHosting, true, false, false, Role::kHost},
        {State::kHosting, true, true, false, Role::kHost},     // (its own server hosts it: the own-server page)
        {State::kJoining, false, false, false, Role::kGuest},  {State::kWaitHost, false, false, false, Role::kGuest},
        {State::kJoined, false, false, false, Role::kGuest},   {State::kJoined, false, true, false, Role::kHostNow},
        {State::kJoining, false, true, false, Role::kGuest},   // (a reconnect: never the host page for a moment)
        {State::kWaitHost, false, true, false, Role::kGuest},  {State::kJoined, false, true, true, Role::kHostNow},
        {State::kJoined, false, false, true, Role::kGuest},
    };
    for (const Case& c : cases) {
        Session s;
        s.state = c.state;
        s.hosting = c.hosting;
        s.host_now = c.host_now;
        s.by_launcher = c.launcher;
        INFO(static_cast<int>(c.state), " hosting ", c.hosting, " host_now ", c.host_now, " launcher ", c.launcher);
        CHECK(RoleOf(s) == c.role);
    }
}

TEST_CASE("pause tab: fix-host-migration-page-0141: a migrated host sees a host's rows, without its own server's") {
    Session moved = Joined();
    moved.host_now = true;
    moved.players = 3;
    moved.rules = true;
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetSession(moved);
    // (no Invite a friend: the code was the first host's server's)
    CHECK(Names(m) == std::vector<std::string>{"Your game", "Local co-op", "Customize Link", "Settings"});
    CHECK(m.view().rows[0].value == "Hosting");
    CHECK(m.view().gold == "Hosting: 3 players");
    m.Press(Input::kDecide);
    REQUIRE(m.page() == Page::kYourGame);
    CHECK(Names(m) ==
          std::vector<std::string>{"You host now; the server runs elsewhere.", "Players", "Game rules", "Unstuck", "Auto-rejoin", "Leave the game"});
    CHECK(m.view().rows[1].value == "3");   // (the server's count; no "of N": the player cap is the first host's)
    CHECK(Selected(m) == "Players");
    SelectRow(m, "Leave the game");
    m.Press(Input::kDecide);
    REQUIRE(m.page() == Page::kQuestion);
    CHECK(m.view().rows[0].name == "Leave the game?");   // (not Stop hosting: leaving hands hosting on, the game goes on)
    CHECK(m.view().rows[1].name == "The player in it longest hosts it next.");
    // A join asked of it (the server's JoinKnock goes to the host now): the Let in row first
    moved.asking = {"Saria"};
    Menu a;
    a.Show(CoopTitleMenu::Options{});
    a.SetSession(moved);
    a.Open(Page::kYourGame);
    CHECK(Selected(a) == "Saria asks to join");
    // The rules in force are its to change (the server's hosts_rules), as the first host's; a guest's are values to read
    const auto pvp_kind = [](const Session& s) {
        Menu r;
        r.Show(CoopTitleMenu::Options{});
        r.SetSession(s);
        r.Open(Page::kRules);
        const int i = Index(r, "PvP");
        REQUIRE(i >= 0);
        return r.view().rows[static_cast<std::size_t>(i)].kind;
    };
    Session first = Hosting(3);
    first.rules = true;
    Session guest = Joined();
    guest.rules = true;
    CHECK(pvp_kind(moved) == pvp_kind(first));
    CHECK(pvp_kind(moved) != pvp_kind(guest));
}

// fix-handover-host-page-0145: a game started with a server line (coop.ini / LICHII_COOP_SERVER) and a server outside
// it: the menu started nothing, so its state is idle. Built the way SessionNow builds it (LauncherState, ShownState,
// host_now), the server's host, first in or after a hand-over, gets the host page with Game rules > Game modes > Trial.
namespace {
Session LauncherSession(bool self_is_host) {
    const int menu = CoopTitleMenu::LauncherState(HOS_COOP_IDLE, true);
    Session s;
    switch (CoopTitleMenu::ShownState(menu, false, true)) {
    case HOS_COOP_CONNECTED: s.state = State::kJoined; break;
    case HOS_COOP_JOINING: s.state = State::kJoining; break;
    default: s.state = State::kOff; break;
    }
    s.hosting = false;
    s.by_launcher = true;
    s.players = 2;
    s.rules = true;
    const int self = 2, host = self_is_host ? 2 : 1;   // (the server's numbers: Lobby().self / .host)
    s.host_now = !s.hosting && s.state == State::kJoined && host != 0 && host == self;
    return s;
}
}  // namespace

TEST_CASE("pause tab: fix-handover-host-page-0145: a launcher game the server names host gets the host page") {
    const Session moved = LauncherSession(true);
    CHECK(moved.state == State::kJoined);
    CHECK(moved.host_now);
    CHECK(RoleOf(moved) == Role::kHostNow);
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetSession(moved);
    CHECK(m.view().rows[0].value == "Hosting");
    m.Open(Page::kYourGame);
    CHECK(Names(m) ==
          std::vector<std::string>{"You host now; the server runs elsewhere.", "Players", "Game rules", "Unstuck", "Auto-rejoin", "Leave the game"});
    Menu g;
    g.Show(CoopTitleMenu::Options{});
    Session trial = moved;
    trial.trial.shown = true;   // (build-hide-trial-0144: its row needs LICHII_COOP_TRIAL=1)
    g.SetSession(trial);
    g.Open(Page::kGameModes);
    REQUIRE(g.page() == Page::kGameModes);
    CHECK(RowNamed(g.view(), "Trial of Courage") != nullptr);
    // Same start, another player hosts: the guest page
    const Session other = LauncherSession(false);
    CHECK(RoleOf(other) == Role::kGuest);
    Menu o;
    o.Show(CoopTitleMenu::Options{});
    o.SetSession(other);
    o.Open(Page::kYourGame);
    const std::vector<std::string> rows = Names(o);
    REQUIRE(!rows.empty());
    CHECK(rows.front() == "In your friend's game");
    CHECK(std::find(rows.begin(), rows.end(), "Leave the game") != rows.end());
}

TEST_CASE("pause tab: a guest's page names who hosts now, before the name kept for a rejoin") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetRejoin("", "code");   // (joined before the player list came: no name kept)
    Session s = Joined();
    m.SetSession(s);
    m.Open(Page::kYourGame);
    CHECK(Names(m).front() == "Host: your friend");
    s.host_name = "Saria";
    m.SetSession(s);
    CHECK(Names(m).front() == "Host: Saria");
    s.host_name = "Malon";   // (the host changed)
    m.SetSession(s);
    CHECK(Names(m).front() == "Host: Malon");
}

TEST_CASE("pause tab: fix-host-migration-page-0141: the other players keep the guest page, a reconnect never flashes the host's") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetSession(Joined());
    m.Open(Page::kYourGame);
    CHECK(Names(m) ==
          std::vector<std::string>{"In your friend's game", "Resync from host", "Unstuck", "Auto-rejoin", "Game rules", "Leave the game"});
    Session again;
    again.state = State::kJoining;   // (the host number is 0 or stale while it reconnects)
    again.host_now = true;
    m.SetSession(again);
    CHECK(Names(m) == std::vector<std::string>{"Connecting...", "Leave the game"});
    CHECK(m.view().gold == "Joining...");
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
            // (at most three deep: Settings > Controls > Commands, Your game > Game rules > Shared items; design-hv-setup-
            // menu-0144: Game modes > Heroes vs Villains > More rules, one and two more)
            CHECK(steps <= (p == Page::kHvSetup ? 4 : p == Page::kHvRules ? 5 : 3));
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
        const bool list = m.page() == Page::kCommands;   // (a list to read; Join and its games fit: M12)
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

// fix-local-coop-not-offered-ingame-0143 (0.14.1, a player's shot): the - menu's tree previews Local co-op from the
// first page (Child), where the module never counts the games; offered unknown there, a game that had not started
// local co-op at the title showed the by-hand steps, notes only, and its list could not be entered.
TEST_CASE("pause tab: Local co-op previewed from the first page: offered kept, its rows can be picked") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kMain);
    std::size_t row = 0;
    const auto rows = m.view().rows;
    while (row < rows.size() && rows[row].name != "Local co-op") ++row;
    REQUIRE(row < rows.size());
    const auto pickable = [](const View& v) {
        int n = 0;
        for (const auto& r : v.rows) n += r.kind != RowKind::kNote && r.kind != RowKind::kHeading ? 1 : 0;
        return n;
    };
    CHECK(pickable(m.Child(row)) == 0);   // (not known: the by-hand steps)
    m.SetLocalKnown(0, true);
    CHECK(m.local().offered);
    CHECK(m.page() == Page::kMain);
    const View child = m.Child(row);
    REQUIRE(!child.rows.empty());
    CHECK(child.rows[0].name == "Start the games");
    CHECK(pickable(child) > 0);
    // (an extra game, not counted yet: its own notes in the preview, and its main row is not "Leave game first")
    Menu e;
    e.Show(CoopTitleMenu::Options{});
    e.SetSession(StateOf(State::kJoined, false));
    e.SetLocalKnown(2, true);
    CHECK_FALSE(e.local().offered);
    CHECK(e.local().player == 2);
    e.Open(Page::kMain);
    std::size_t er = 0;
    const auto erows = e.view().rows;
    while (er < erows.size() && erows[er].name != "Local co-op") ++er;
    REQUIRE(er < erows.size());
    CHECK(erows[er].value == "2 players");
    const View echild = e.Child(er);
    REQUIRE(!echild.rows.empty());
    CHECK(echild.rows[0].name.find("player 2") != std::string::npos);
}

TEST_CASE("pause tab: the first page's Local co-op row says Leave game first in a session not its own") {
    const auto local_row = [](const Menu& m) {
        for (const auto& r : m.view().rows) {
            if (r.name == "Local co-op") return r;
        }
        return CoopPauseMenu::Row{};
    };
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kMain);
    CHECK(local_row(m).value == "2 players");
    m.SetSession(StateOf(State::kJoined, false));
    m.Open(Page::kMain);
    CHECK(local_row(m).value == "Leave game first");
    for (std::size_t i = 0; i < m.view().rows.size(); ++i) {
        if (m.view().rows[i].name != "Local co-op") continue;
        m.Select(i);
        CHECK(m.view().help == CoopPauseMenu::kLocalLeaveHelp);
    }
    LocalGames l;   // (its own local session: the row as before)
    l.offered = true, l.asked = 2;
    m.SetLocal(l);
    m.SetSession(StateOf(State::kHosting, true));
    m.Open(Page::kMain);
    CHECK(local_row(m).value == "2 players");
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
    CHECK(Names(m) == std::vector<std::string>{"Gold Skulltulas", "Shared floor switches", "Item pickups"});
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kRules);
    CHECK(Selected(m) == "Shared items");
    SelectRow(m, "Down but not out");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kDownButNotOut);
    CHECK(Names(m) == std::vector<std::string>{"Down but not out", "Bleed-out time", "Revive hold", "Revive hearts",
                                               "Longer revives in boss fights"});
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
    CHECK(Names(m) == std::vector<std::string>{"Who can join", "Approve joins", "Ask about new players",
                                               "Join password"});
    m.Press(Input::kBack);
    CHECK(Selected(m) == "Who can join");
    // the game ended under it: the first page
    m.Open(Page::kWhoCanJoin);
    m.SetSession(Session{});
    CHECK(m.page() == Page::kMain);
}

TEST_CASE("pause menu: Game modes > Heroes vs Villains: the setup page, More rules, a guest sees the host's") {
    namespace proto = coop::protocol;
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kRules);
    REQUIRE(RowNamed(m.view(), "Game modes") != nullptr);
    CHECK(RowNamed(m.view(), "Game modes")->value == "Off");
    m.Open(Page::kGameModes);
    // design-hv-setup-menu-0144: Race mode and one row to the setup page; the mode's toggle and values are not here.
    // (build-unhide-trial-0144: Trial of Courage is on by default, the default Session)
    CHECK(Names(m) == std::vector<std::string>{"Race mode", "Heroes vs Villains", "Trial of Courage"});
    CHECK(RowNamed(m.view(), "Heroes vs Villains")->value == "Off");
    SelectRow(m, "Heroes vs Villains");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kHvSetup);
    CHECK_FALSE(m.TakeRequest().has_value());
    CHECK(Names(m) == std::vector<std::string>{"Heroes vs Villains"});   // (off: only the mode)
    SelectRow(m, "Heroes vs Villains");
    m.Press(Input::kDecide);
    REQUIRE(m.TakeRequest().has_value());
    CHECK(m.options().hv.on);
    // Not hosting: the lobby's difficulty row, and Start grey ("Start hosting first").
    CHECK(Names(m) == std::vector<std::string>{"Page", "Heroes vs Villains", "Place", "Level", "Rules", "More rules",
                                               "Start"});
    CHECK(RowNamed(m.view(), "Heroes vs Villains")->value == "Ready to start");
    CHECK(RowNamed(m.view(), "Start")->fixed);
    SelectRow(m, "Start");
    CHECK(m.view().help.find("Start hosting first") != std::string::npos);
    CHECK(RowNamed(m.view(), "Rules")->value == "Casual");
    CHECK(RowNamed(m.view(), "Place")->value == "Whole world");
    SelectRow(m, "Rules");
    m.Press(Input::kRight);
    CHECK(m.options().hv.bonus_pct == 150);
    CHECK(RowNamed(m.view(), "Rules")->value == "Hunt");
    m.Press(Input::kLeft);
    CHECK(m.options().hv.bonus_pct == 100);
    (void)m.TakeRequest();
    SelectRow(m, "More rules");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kHvRules);
    CHECK(Names(m) == std::vector<std::string>{"Page", "Villains", "Villain lives"});
    CHECK(RowNamed(m.view(), "Villains")->value == "Automatic");
    SelectRow(m, "Villains");
    m.Press(Input::kRight);
    REQUIRE(m.TakeRequest().has_value());
    CHECK(m.options().hv.villains == 1);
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
    SelectRow(m, "Page");
    m.Press(Input::kRight);
    CHECK(Names(m) == std::vector<std::string>{"Page", "Infection", "Bound to one area", "Swap sides",
                                               "Hearts for a banish", "Round score", "Banners and fanfares"});
    SelectRow(m, "Page");
    m.Press(Input::kRight);
    CHECK(Names(m) == std::vector<std::string>{"Page", "Spirit look", "Villains see Hero names", "Show Villain names",
                                               "Takeover warning", "Takeover wind-up"});
    SelectRow(m, "Page");
    m.Press(Input::kRight);
    CHECK(Names(m) == std::vector<std::string>{"Page", "Ambush protection", "Fight lock time", "Counts as engaged",
                                               "No takes near a Hero", "Protect weak Heroes", "Respawn grace"});
    SelectRow(m, "Page");
    m.Press(Input::kRight);
    CHECK(Names(m) == std::vector<std::string>{"Page", "Malice spawns", "Starting raises", "A raise by time",
                                               "Malice for a loss", "Malice for a hit"});
    CHECK(RowNamed(m.view(), "Page")->value == "7/7");
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kHvSetup);
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kGameModes);
    m.Open(Page::kRules);
    CHECK(RowNamed(m.view(), "Game modes")->value == "Heroes vs Villains");
    // Race mode and Heroes vs Villains are never both on, either way round.
    m.Open(Page::kGameModes);
    (void)m.TakeRequest();
    CHECK(RowNamed(m.view(), "Race mode")->fixed);
    {
        Menu raced;
        CoopTitleMenu::Options o;
        o.race = true;
        raced.Show(o);
        raced.Open(Page::kHvSetup);
        CHECK(RowNamed(raced.view(), "Heroes vs Villains")->fixed);
        SelectRow(raced, "Heroes vs Villains");
        raced.Press(Input::kDecide);
        CHECK_FALSE(raced.options().hv.on);
    }
    {   // Hosting: Sides: Host assigns, the host's player rows (5 a page), the checklist, Start.
        Menu a;
        CoopTitleMenu::Options o;
        o.hv.on = true;
        o.hv.host_sides = true;
        a.Show(o);
        Session h = Hosting(7);
        h.rules = true;
        h.hv = o.hv;
        h.hv_stage = proto::HvStage::staged;
        h.self_number = 1;
        for (std::uint8_t n = 1; n <= 7; ++n) {
            h.sides.push_back({n, "P" + std::to_string(n), proto::HvSide::hero});
        }
        a.SetSession(h);
        a.Open(Page::kHvSetup);
        CHECK(Names(a) == std::vector<std::string>{"Page", "Heroes vs Villains", "Place", "Rules", "More rules",
                                                   "Start"});
        CHECK(RowNamed(a.view(), "Page")->value == "1/4");
        CHECK(RowNamed(a.view(), "Start")->fixed);   // (no check from the server yet)
        SelectRow(a, "Page");
        a.Press(Input::kRight);
        CHECK(Names(a) == std::vector<std::string>{"Page", "Sides", "P1", "P2", "P3", "P4", "P5"});
        CHECK(RowNamed(a.view(), "Sides")->value == "Host assigns");
        a.Press(Input::kRight);
        CHECK(Names(a) == std::vector<std::string>{"Page", "Sides", "P6", "P7"});
        (void)a.TakeRequest();
        SelectRow(a, "P7");
        a.Press(Input::kRight);
        const auto set = a.TakeRequest();
        REQUIRE(set.has_value());
        CHECK(set->text == "/side #7 villain");
        // The server's check: P2's mods differ. Start is grey and says so; the checklist names it.
        h.hv_preflight = proto::HvPreflight{0, {{1, 0}, {2, proto::kHvCheckModsDiffer}}};
        a.SetSession(h);
        SelectRow(a, "Page");
        a.Press(Input::kRight);
        CHECK(Names(a) == std::vector<std::string>{"Page", "P2", "Copy setup"});
        CHECK(RowNamed(a.view(), "P2")->value == "Mods differ");
        SelectRow(a, "Page");
        a.Press(Input::kRight);
        CHECK(RowNamed(a.view(), "Start")->fixed);
        SelectRow(a, "Start");
        CHECK(a.view().help == "P2: mods differ from yours (Mods tab says which)");
        // All green: Start goes (the module's /hv start).
        h.hv_preflight = proto::HvPreflight{0, {{1, 0}, {2, 0}}};
        a.SetSession(h);
        CHECK_FALSE(RowNamed(a.view(), "Start")->fixed);
        SelectRow(a, "Start");
        a.Press(Input::kDecide);
        auto go = a.TakeRequest();
        REQUIRE(go.has_value());
        CHECK(go->kind == Request::Kind::kChat);
        CHECK(go->text == "/hv start");
        // Alone: Start grey ("Nobody to play against"), Test alone beside it.
        h.hv_preflight = proto::HvPreflight{proto::kHvSessionAlone, {{1, 0}}};
        a.SetSession(h);
        CHECK(RowNamed(a.view(), "Start")->fixed);
        SelectRow(a, "Test alone");
        a.Press(Input::kDecide);
        go = a.TakeRequest();
        REQUIRE(go.has_value());
        CHECK(go->text == "/hv start alone");
        // Running: Stop, and the mode's row fixed until stopped.
        h.hv_stage = proto::HvStage::started;
        a.SetSession(h);
        CHECK(RowNamed(a.view(), "Heroes vs Villains")->value == "Running");
        CHECK(RowNamed(a.view(), "Heroes vs Villains")->fixed);
        SelectRow(a, "Stop");
        a.Press(Input::kDecide);
        go = a.TakeRequest();
        REQUIRE(go.has_value());
        CHECK(go->text == "/hv stop");
    }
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
    s.hv_stage = proto::HvStage::staged;
    s.self_number = 2;
    s.sides = {{1, "Host", proto::HvSide::hero}, {2, "Me", proto::HvSide::hero}};
    s.hv_preflight = proto::HvPreflight{0, {{1, 0}, {2, proto::kHvCheckModsDiffer}}};
    m.SetSession(s);
    m.Open(Page::kHvRules);
    REQUIRE(RowNamed(m.view(), "Villains") != nullptr);
    CHECK(RowNamed(m.view(), "Villains")->value == "4");
    CHECK(RowNamed(m.view(), "Villains")->fixed);
    SelectRow(m, "Villains");
    m.Press(Input::kRight);
    CHECK_FALSE(m.TakeRequest().has_value());
    CHECK(m.options().hv.villains == 2);
    // A guest's setup page: every row fixed, its own failing line on Start; its own side row, as /side switch.
    m.Open(Page::kHvSetup);
    CHECK(RowNamed(m.view(), "Heroes vs Villains")->fixed);
    CHECK(RowNamed(m.view(), "Start")->fixed);
    SelectRow(m, "Start");
    CHECK(m.view().help.find("Your mods differ: open the Mods tab") != std::string::npos);
    SelectRow(m, "Page");
    m.Press(Input::kRight);
    CHECK_FALSE(RowNamed(m.view(), "Host")->right);   // (another player's side: shown only)
    SelectRow(m, "Me");
    m.Press(Input::kRight);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kChat);
    CHECK(r->text == "/side switch");
    m.Press(Input::kRight);   // (the checklist: its own line first, as "You")
    (void)m.TakeRequest();
    SelectRow(m, "Page");
    m.Press(Input::kRight);
    REQUIRE(RowNamed(m.view(), "Your mods differ: open the Mods tab") != nullptr);   // (Phase 3: the fix is the row)
    CHECK(RowNamed(m.view(), "Your mods differ: open the Mods tab")->value.empty());
    CHECK(Names(m).back() == "Copy setup");
    // The host's Start round row, on More rules' third page with rounds on
    Session h = StateOf(State::kHosting, true);
    h.hv = m.options().hv;
    m.SetSession(h);
    m.Open(Page::kHvRules);
    SelectRow(m, "Page");
    for (int i = 0; i < 5; ++i) m.Press(Input::kLeft);   // (round: from the first page back to the third)
    REQUIRE(RowNamed(m.view(), "Start round") != nullptr);
    SelectRow(m, "Start round");
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->text == "/round start");
}

TEST_CASE("pause menu: Heroes vs Villains: A flips every two-value row both ways") {
    Menu m;
    CoopTitleMenu::Options o;
    o.hv.on = true;
    o.hv.rounds = true;   // (so Bound to one area and Swap sides show)
    m.Show(o);
    using Hv = coop::protocol::HvSettings;
    const std::pair<const char*, bool Hv::*> rows[] = {
        {"Bound to one area", &Hv::round_area}, {"Swap sides", &Hv::swap_sides},
        {"Hearts for a banish", &Hv::banish_hearts}, {"Round score", &Hv::score},
        {"Banners and fanfares", &Hv::fanfare}, {"Spirit look", &Hv::navi_look},
        {"Villains see Hero names", &Hv::see_heroes}, {"Infection", &Hv::infection},
        {"Friendly fire", &Hv::friendly_fire}, {"Ambush protection", &Hv::ambush},
        {"Protect weak Heroes", &Hv::protect}, {"Malice spawns", &Hv::malice},
    };
    for (const auto& [name, field] : rows) {
        const std::string label = name;
        CAPTURE(label);
        m.Open(Page::kHvRules);
        const auto shown = [&] {   // (keep the view alive while RowNamed looks in it)
            const auto v = m.view();
            return RowNamed(v, name) != nullptr;
        };
        for (int page = 0; page < 12 && !shown(); ++page) {
            SelectRow(m, "Page");
            m.Press(Input::kRight);
        }
        REQUIRE(shown());
        SelectRow(m, name);
        const bool was = m.options().hv.*field;
        m.Press(Input::kDecide);
        CHECK(m.options().hv.*field == !was);
        m.Press(Input::kDecide);
        CHECK(m.options().hv.*field == was);
        (void)m.TakeRequest();
    }
}

TEST_CASE("pause menu: Difficulty: A flips Scale with players both ways") {
    Menu s;
    s.Show(CoopTitleMenu::Options{});
    s.Open(Page::kDifficulty);
    REQUIRE(RowNamed(s.view(), "Scale with players") != nullptr);
    REQUIRE(RowNamed(s.view(), "Scale with players")->value == "On");
    SelectRow(s, "Scale with players");
    s.Press(Input::kDecide);
    auto r = s.TakeRequest();
    REQUIRE(r);
    auto asked = CoopDifficulty::ParseChoice(r->text);
    REQUIRE(asked);
    CHECK_FALSE(asked->auto_scale);
    CHECK(RowNamed(s.view(), "Scale with players")->value == "Off");
    s.Press(Input::kDecide);
    r = s.TakeRequest();
    REQUIRE(r);
    asked = CoopDifficulty::ParseChoice(r->text);
    REQUIRE(asked);
    CHECK(asked->auto_scale);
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

TEST_CASE("pause tab: a save puts in force only what this menu changed, a start option stays") {
    using Live = CoopTitleMenu::Options::Live;
    Menu m;
    CHECK(m.options().LiveChanges(m.in_force()) == Live{});   // never shown yet (the Steam answer's save)
    m.Show(CoopTitleMenu::Options::Read("", "pvp = on\n"));   // no Party health line: started with the variable
    CHECK(m.options().LiveChanges(m.in_force()) == Live{});   // Host's save: nothing changed, the bars stay
    CoopTitleMenu::Options o = m.options();
    o.relay_room = "forest-4821";
    m.Edit(o);
    CHECK(m.options().LiveChanges(m.in_force()) == Live{});   // another setting saved
    o.party_bar = true;
    m.Edit(o);
    CHECK(m.options().LiveChanges(m.in_force()) == Live{.party_bar = true});   // the row itself: at once
    m.PutInForce();
    m.Saved();
    CHECK(m.options().LiveChanges(m.in_force()) == Live{});
    o.party_bar = false;   // back to hearts, and the neighbours
    o.enemy_hearts = !o.enemy_hearts;
    o.map_names = !o.map_names;
    o.name_tags = !o.name_tags;
    o.voice_ptt = !o.voice_ptt;
    o.voice_mic = "Desk";
    o.chat_key = "Y";
    o.come_back = !o.come_back;
    m.Edit(o);
    CHECK(m.options().LiveChanges(m.in_force()) ==
          Live{.voice = true, .voice_mic = true, .chat_key = true, .map = true, .name_tags = true, .enemy_hearts = true,
               .party_bar = true, .come_back = true});
}

TEST_CASE("pause tab: a setting changed back after a failed save is put in force again") {
    using Live = CoopTitleMenu::Options::Live;
    Menu m;
    const CoopTitleMenu::Options files = CoopTitleMenu::Options::Read("", "pvp = on\n");
    m.Show(files);
    CoopTitleMenu::Options o = files;
    o.voice = !o.voice;
    o.voice_mic = "Desk";
    o.chat_key = "Y";
    o.map_players = !o.map_players;
    o.name_tags = !o.name_tags;
    o.aim_stick = CoopAimStick::FromKey("on");
    o.enemy_hearts = !o.enemy_hearts;
    o.party_bar = !o.party_bar;
    o.come_back = !o.come_back;
    const Live all{.voice = true, .voice_mic = true, .chat_key = true, .map = true, .name_tags = true, .aim_stick = true,
                   .enemy_hearts = true, .party_bar = true, .come_back = true};
    m.Edit(o);
    CHECK(m.options().LiveChanges(m.in_force()) == all);
    m.PutInForce();   // (the file could not be written: no Saved)
    CHECK(m.options().LiveChanges(m.in_force()) == Live{});
    m.Edit(files);
    CHECK(m.options().LiveChanges(m.in_force()) == all);   // changed back: all nine count
    m.Show(files);   // or the menu opened again, with what the files still say
    CHECK(m.options().LiveChanges(m.in_force()) == all);
    m.PutInForce();
    CHECK(m.options().LiveChanges(m.in_force()) == Live{});
    // another game of this PC wrote the shared file: this game follows at its next save
    o = files;
    o.party_bar = !o.party_bar;
    m.Show(o);
    CHECK(m.options().LiveChanges(m.in_force()) == Live{.party_bar = true});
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

TEST_CASE("pause tab: P2: every page fits 7 rows, opens on its first row to press, and every row to press says what it does") {
    // design-native-tabs-redesign P2: at most 7 rows a page in every state; the long reading lists are the found games
    // (kFind: a page of kFindPerPage under List options) and Commands (a list to read, as decided: the 5th long list).
    Session guest = Joined();
    guest.rules = true;
    Session host = Hosting(3);
    host.rules = true;
    std::vector<std::pair<const char*, Session>> states;
    states.emplace_back("solo", Session());
    states.emplace_back("host", host);
    states.emplace_back("guest", guest);
    for (const auto& [what, s] : states) {
        for (const Page p : Reachable(s.state != Session{}.state)) {
            INFO(what, " ", PageWord(p));
            Menu m;
            m.Show(CoopTitleMenu::Options{});
            m.SetSession(s);
            m.Open(p);
            if (m.page() != p) continue;   // (a page this state does not open)
            const View v = m.view();
            if (p != Page::kCommands) CHECK(v.rows.size() <= 7u);   // (kFind too: kFindPerPage fits it, M12)
            int first = -1;
            for (std::size_t i = 0; i < v.rows.size(); ++i) {
                const Row& r = v.rows[i];
                if (r.kind == RowKind::kNote || r.kind == RowKind::kHeading || r.fixed) continue;
                if (first < 0) first = static_cast<int>(i);
                m.Select(i);
                CHECK_MESSAGE(!m.view().help.empty(), r.name);   // (no row to press that does nothing unsaid)
            }
            if (first >= 0 && p != Page::kQuestion) {   // (the question page opens on No, stay: its own case)
                Menu fresh;
                fresh.Show(CoopTitleMenu::Options{});
                fresh.SetSession(s);
                fresh.Open(p);
                CHECK(fresh.view().selected == first);
            }
        }
    }
    // a guest has no Invite a friend row, and Invite's page (by Open) has no code to copy
    Menu g;
    g.Show(CoopTitleMenu::Options{});
    g.SetSession(guest);
    CHECK(Index(g, "Invite a friend") == -1);
    // the Relay row on Connection is read: not dim, A does nothing and asks nothing
    Menu h;
    h.Show(CoopTitleMenu::Options{});
    h.SetSession(host);
    h.Open(Page::kConnection);
    SelectRow(h, "Relay");
    CHECK_FALSE(h.view().rows[static_cast<std::size_t>(Index(h, "Relay"))].fixed);
    h.Press(Input::kDecide);
    CHECK_FALSE(h.TakeRequest().has_value());
    CHECK_FALSE(h.typing());
    CHECK(h.NoteLines().empty());
}

TEST_CASE("pause tab: the title's Join list has the pause Join's Search (native-tabs M18, ntr-p6b)") {
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    m.SetTitle(true);
    m.Open(Page::kJoin);
    (void)m.TakeRequest();
    // 0 games: nothing to search, no Search row
    CHECK(Names(m) == std::vector<std::string>{"Looking for games...", "Enter a code or address"});
    Menu::Found lan{"Saria's game", "1/4", "192.168.1.5", 0, true, "Saria", 1, 4, true, false, false};
    Menu::Found pub{"forest-4821 (dauro)", "2/4", "forest-4821", 0, true, "dauro", 2, 4, true, true, true};
    Menu::Found priv{"kokiri (Mido)", "3/4", "kokiri", 0, true, "Mido", 3, 4, true, false, true};
    Menu::Found old{"zora (Ruto)", "Runs 0.13.7", "zora", 0, false, "Ruto", 1, 4, false, true, true,
                    "Runs another version of co-op."};
    // 1 game: the game, Search, the code row; the first row is the game's
    m.SetFound({lan}, "");
    CHECK(Names(m) == std::vector<std::string>{"Saria's game", "Search", "Enter a code or address"});
    // a Join again row stays first, never filtered out
    m.SetRejoin("Link", "ABCD-1234");
    m.SetFound({lan, pub, priv, old}, "");
    CHECK(Names(m).front() == "Join Link again");
    CHECK(Names(m).size() == 7);
    SelectRow(m, "Search");
    CHECK(m.view().help == "Only the games whose name, or whose host's name, holds these letters.");
    m.Press(Input::kDecide);
    REQUIRE(m.typing());
    for (const char c : std::string("mI")) m.Char(static_cast<unsigned char>(c));   // (the host's name, any case)
    CHECK(Names(m).size() == 7);   // (typing: the rows stay put under the field)
    m.Press(Input::kDecide);
    CHECK_FALSE(m.typing());
    CHECK(m.find_search() == "mI");
    CHECK(Names(m) == std::vector<std::string>{"Join Link again", "kokiri (Mido)", "Search", "Enter a code or address"});
    CHECK(Selected(m) == "Search");   // (the selection stays on the field)
    // B while typing: the search as it was (the field left), then B leaves the page
    m.Press(Input::kDecide);
    m.Char('z');
    m.Press(Input::kBack);
    CHECK_FALSE(m.typing());
    CHECK(m.find_search() == "mI");
    CHECK(m.BackLeaves());
    // the picked game is the shown one (the filtered list's, not found_'s)
    SelectRow(m, "kokiri (Mido)");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kJoin);
    CHECK(Names(m).front() == "kokiri (Mido) asks for a password");
    m.Press(Input::kBack);   // (the list again, the search kept)
    CHECK(m.page() == Page::kFind);
    CHECK(m.find_search() == "mI");
    // a game that leaves the list while it is filtered: none match, the Search row stays to clear it
    m.SetFound({lan, pub, old}, "");
    CHECK(Names(m) == std::vector<std::string>{"Join Link again", "None match the search", "Search", "Enter a code or address"});
    // Refresh (Y): the list empties and comes back, the search kept
    m.RefreshFound();
    CHECK(m.find_search() == "mI");
    CHECK(Names(m) == std::vector<std::string>{"Join Link again", "Looking for games...", "Search", "Enter a code or address"});
    m.SetFound({lan, pub, priv, old}, "");
    CHECK(Names(m) == std::vector<std::string>{"Join Link again", "kokiri (Mido)", "Search", "Enter a code or address"});
    // another version: dim, its reason, when the search keeps it
    SelectRow(m, "Search");
    m.Press(Input::kDecide);
    m.Press(Input::kErase);
    m.Press(Input::kErase);
    for (const char c : std::string("zora")) m.Char(static_cast<unsigned char>(c));
    m.Press(Input::kDecide);
    View v = m.view();
    REQUIRE(v.rows.size() == 4);
    CHECK(v.rows[1].fixed);
    CHECK(v.rows[1].value == "Runs 0.13.7");
    // an empty Search: all games, in the order handed (this network's first)
    SelectRow(m, "Search");
    m.Press(Input::kDecide);
    for (int i = 0; i < 4; ++i) m.Press(Input::kErase);
    m.Press(Input::kDecide);
    CHECK(m.find_search().empty());
    CHECK(Names(m) == std::vector<std::string>{"Join Link again", "Saria's game", "forest-4821 (dauro)", "kokiri (Mido)",
                                               "zora (Ruto)", "Search", "Enter a code or address"});
    // the Join page left and opened again: no search
    SelectRow(m, "Search");
    m.Press(Input::kDecide);
    m.Char('x');
    m.Press(Input::kDecide);
    CHECK(m.find_search() == "x");
    m.Open(Page::kJoin);
    CHECK(m.find_search().empty());
}

TEST_CASE("pause tab: the title's Search pages with more games than a page (ntr-p6b)") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetTitle(true);
    m.Open(Page::kJoin);
    (void)m.TakeRequest();
    std::vector<Menu::Found> many;
    for (int i = 0; i < 20; ++i) {
        const std::string room = (i % 2 == 0 ? "lake-" : "hill-") + std::to_string(i);
        many.push_back({room + " (Host)", "1/4", room, 0, true, "Host", 1, 4, true, false, true});
    }
    m.SetFound(many, "");
    CHECK(Names(m).size() == 22);   // (20 games, Search, the code row: the title pages them)
    CHECK(Selected(m) == "hill-1 (Host)");   // (the cursor's row as before Search: Enter a code's index, SetFound kept it)
    SelectRow(m, "Search");
    m.Press(Input::kDecide);
    for (const char c : std::string("hill")) m.Char(static_cast<unsigned char>(c));
    m.Press(Input::kDecide);
    CHECK(Names(m).size() == 12);
    CHECK(Names(m).front() == "hill-1 (Host)");
    // the picked game on the filtered list: the 3rd hill one
    SelectRow(m, "hill-5 (Host)");
    m.Press(Input::kDecide);
    CHECK(Names(m).front() == "hill-5 (Host) asks for a password");
}

TEST_CASE("pause tab: the pause list handed anew keeps the cursor on its game, not on its row (games-list-cursor-0153)") {
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    m.Open(Page::kJoin);
    SelectRow(m, "Public games");
    m.Press(Input::kDecide);
    REQUIRE(m.page() == Page::kFind);
    const auto room = [](const std::string& name, int count) {
        return Menu::Found{name, std::to_string(count) + "/32", name, 0, true, "Host", count, 32, true, true, false};
    };
    m.SetFound({room("aaa", 9), room("bbb", 5), room("ccc", 3)}, "");
    SelectRow(m, "bbb");
    // the most players first: B goes up, then down, with its count
    m.SetFound({room("bbb", 12), room("aaa", 9), room("ccc", 3)}, "");
    CHECK(Names(m) == std::vector<std::string>{"List options", "bbb", "aaa", "ccc"});
    CHECK(Selected(m) == "bbb");
    m.SetFound({room("aaa", 9), room("bbb", 1), room("ccc", 3)}, "");
    CHECK(Names(m).back() == "bbb");
    CHECK(Selected(m) == "bbb");
    // the room above it closes
    m.SetFound({room("bbb", 1), room("ccc", 3)}, "");
    CHECK(Selected(m) == "bbb");
    // a note and the session's news leave the cursor on it too (not on the first game)
    m.SetNote({"A note."});
    CHECK(Selected(m) == "bbb");
    Session s;
    s.steam_link = true;   // (the Section row comes above the games)
    m.SetSession(s);
    CHECK(Names(m).front() == "Section");
    CHECK(Selected(m) == "bbb");
    m.SetRejoin("Saria", "ABCDE-FGHJK");
    CHECK(Selected(m) == "bbb");
    // A joins B
    Menu joins = m;
    joins.Press(Input::kDecide);
    const auto r = joins.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kJoin);
    CHECK(r->text.find("bbb@") != std::string::npos);
    // B gone: a row that can be chosen
    m.SetFound({room("ccc", 3)}, "");
    CHECK(Selected(m) == "ccc");
    m.SetFound({}, "");
    CHECK(Selected(m) == "Section");
}

TEST_CASE("pause tab: a game that moves to another page of the pause list takes the page with it (games-list-cursor-0153)") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kFind);
    const auto rooms = [](int first_count) {
        std::vector<Menu::Found> out;
        for (int i = 0; i < 2 * kFindPerPage; ++i) {
            const std::string name = "room-" + std::to_string(10 + i);
            const int count = i == 0 ? first_count : 31 - i;
            out.push_back({name, std::to_string(count) + "/32", name, 0, true, "Host", count, 32, true, false, false});
        }
        return out;
    };
    m.SetFound(rooms(31), "");
    SelectRow(m, "room-10");
    REQUIRE(m.view().rows[1].value == "1/2");
    m.SetFound(rooms(0), "");   // (its players left: the last of the last page)
    CHECK(m.view().rows[1].value == "2/2");
    CHECK(Selected(m) == "room-10");
    m.SetFound(rooms(31), "");
    CHECK(m.view().rows[1].value == "1/2");
    CHECK(Selected(m) == "room-10");
    // two pages become one: no Page row above it
    const auto all = rooms(31);
    m.SetFound({all[0], all[1]}, "");
    CHECK(Index(m, "Page") == -1);
    CHECK(Selected(m) == "room-10");
}

TEST_CASE("pause tab: the title's list handed anew keeps the cursor on its game (games-list-cursor-0153)") {
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    m.SetTitle(true);
    m.Open(Page::kJoin);
    (void)m.TakeRequest();
    const Menu::Found lan{"Saria's game", "1/4", "192.168.1.5", 0, true, "Saria", 1, 4, true, false, false};
    const Menu::Found a{"forest (dauro)", "2/4", "forest", 0, true, "dauro", 2, 4, true, true, true};
    Menu::Found b{"kokiri (Mido)", "3/4", "kokiri", 0, true, "Mido", 3, 4, true, true, true};
    const Menu::Found c{"zora (Ruto)", "1/4", "zora", 0, true, "Ruto", 1, 4, true, true, true};
    m.SetFound({a, b, c}, "");
    SelectRow(m, "kokiri (Mido)");
    b.count = 1, b.players = "1/4";
    m.SetFound({lan, a, b, c}, "");   // (a game heard on the network goes first)
    CHECK(Selected(m) == "kokiri (Mido)");
    m.SetFound({b, c}, "");
    CHECK(Selected(m) == "kokiri (Mido)");
    // the same room as the Steam friend's game who hosts it, first on the list; then as the relay's again
    Menu::Found f{"Mido's game", "Steam", "S-01G00000ABCDE", 0, true, "Mido", 0, 0, true, true, false};
    f.steam = true, f.steam_room = "Kokiri";
    m.SetFound({lan, f, a, c}, "");
    CHECK(Selected(m) == "Mido's game");
    m.SetFound({a, c, b}, "");
    CHECK(Selected(m) == "kokiri (Mido)");
    Menu joins = m;
    joins.Press(Input::kDecide);
    const auto r = joins.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->text.find("kokiri@") != std::string::npos);
    // it is gone: a row of the list
    m.SetFound({a}, "");
    CHECK_FALSE(Selected(m).empty());
    // the rows under the games stay chosen as games come and go (else A on Search joins the game that came)
    m.SetFound({a, b, c}, "");
    SelectRow(m, "Search");
    m.SetFound({lan, a, b, c}, "");
    CHECK(Selected(m) == "Search");
    m.SetFound({a}, "");
    CHECK(Selected(m) == "Search");
    m.SetFound({}, "");   // (no game: no Search row; a row that can be chosen)
    CHECK(Selected(m) == "Enter a code or address");
    m.SetFound({a, b, c}, "");
    SelectRow(m, "Enter a code or address");
    m.SetFound({lan, a, b, c}, "");
    CHECK(Selected(m) == "Enter a code or address");
    m.SetFound({a}, "");
    CHECK(Selected(m) == "Enter a code or address");
}

TEST_CASE("pause menu: Resync from host is held off with its reason when the save cannot ask (row 620)") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kJoin);   // (a joined game's page: as the tab shows it once the join is in)
    Session held = Joined();
    held.resync_held = "Resync from host: only a guest in a session can ask for the host's save.";
    m.SetSession(held);
    CHECK(Names(m) == std::vector<std::string>{"In your friend's game", "Resync from host", "Unstuck", "Auto-rejoin", "Game rules", "Leave the game"});
    SelectRow(m, "Resync from host");
    CHECK(m.view().rows[1].fixed);   // the game's own dim row
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest());   // nothing asked: no "Asked the host" note
    CHECK(m.view().help.find("only a guest in a session") != std::string::npos);   // "Not now." and why
    m.SetSession(Joined());          // the save can ask again (the next frame of a live guest)
    SelectRow(m, "Resync from host");
    CHECK_FALSE(m.view().rows[1].fixed);
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kResync);
}

// ---------------------------------------------------------------------------------------------------------------------
// design-native-tabs-redesign P7 (appendix C, "NOTHING LOST"): every menu action a 0.14.0 player had is still found
// after P1-P6. One line per action of appendix C: the path of rows from the tab's first page, and per state (co-op idle:
// solo; hosting; a guest) the pad presses that put the cursor on it ("D" one Down, "D3" three, "A" one A; the action's
// own A, Left or Right not counted), or nullptr where appendix C has no such action. Each line is walked by those presses
// on the page model, and again by the mouse (a click on each row's name, the last only pointed at). A keyboard sends the
// same presses (the module's keys are these Inputs). A line that fails is an action lost: a FINDING, never a line
// deleted to get green.
namespace {

// A row's name as appendix C names it: the name, or the name with its count after it ("Players (3)").
bool MapIs(const std::string& name, const std::string& want) {
    return name == want || name.rfind(want + " (", 0) == 0;
}

int MapRow(const View& v, const std::string& want) {
    for (std::size_t i = 0; i < v.rows.size(); ++i) {
        if (MapIs(v.rows[i].name, want)) return static_cast<int>(i);
    }
    return -1;
}

std::vector<std::string> MapSplit(const std::string& path) {
    std::vector<std::string> out;
    std::size_t at = 0;
    for (std::size_t next; (next = path.find(" > ", at)) != std::string::npos; at = next + 3) {
        out.push_back(path.substr(at, next - at));
    }
    out.push_back(path.substr(at));
    return out;
}

std::string MapNames(const View& v) {
    std::string out;
    for (const auto& r : v.rows) out += (out.empty() ? "" : ", ") + r.name;
    return out;
}

void MapAdd(std::string& out, const std::string& press) {
    out += (out.empty() ? "" : " ") + press;
}

// PATH walked on M by pad presses from the page it shows: Down (Up for a row above the cursor) until each row has the
// cursor, A on each but the last (then `opened`: what comes to the page after it opens, as games found). The presses
// ("U2": two Ups), or "MISSING <row> on [<rows>]" / "STUCK <row>" (the presses never bring the cursor to it).
template <class M, class In>
std::string MapWalk(M& m, const std::string& path, In up, In down, In decide,
                    const std::function<void(M&)>& opened = nullptr) {
    std::string out;
    const auto steps = MapSplit(path);
    for (std::size_t s = 0; s < steps.size(); ++s) {
        const View v = m.view();   // (held: never a Row* into a temporary View)
        const int at = MapRow(v, steps[s]);
        if (at < 0) return "MISSING " + steps[s] + " on [" + MapNames(v) + "]";
        const bool above = v.selected > at;
        int moves = 0;
        for (;;) {
            const View now = m.view();
            if (now.selected >= 0 && MapIs(now.rows[static_cast<std::size_t>(now.selected)].name, steps[s])) break;
            if (moves == 64) return "STUCK " + steps[s];
            m.Press(above ? up : down);
            ++moves;
        }
        if (moves > 0) MapAdd(out, (above ? "U" : "D") + (moves == 1 ? std::string() : std::to_string(moves)));
        if (s + 1 < steps.size()) {
            m.Press(decide);
            MapAdd(out, "A");
            if (opened) opened(m);
        }
    }
    return out;
}

// The same PATH by the mouse: a click on each row's name, the last row pointed at. "" when the cursor is on it.
template <class M>
std::string MapClick(M& m, const std::string& path, const std::function<void(M&)>& opened = nullptr) {
    const auto steps = MapSplit(path);
    for (std::size_t s = 0; s < steps.size(); ++s) {
        const View v = m.view();
        const int at = MapRow(v, steps[s]);
        if (at < 0) return "MISSING " + steps[s] + " on [" + MapNames(v) + "]";
        if (s + 1 < steps.size()) {
            m.Click(static_cast<std::size_t>(at), 0);
            if (opened) opened(m);
        } else {
            m.Select(static_cast<std::size_t>(at));
        }
    }
    const View v = m.view();
    return v.selected >= 0 && MapIs(v.rows[static_cast<std::size_t>(v.selected)].name, steps.back()) ? ""
                                                                                                       : "NOT POINTED";
}

// What a line needs set before it is walked (a session's ask, a kit that starts games, games found, ...).
enum class MapSet {
    kNone, kPublic, kAsking, kWaitHost, kRejoin, kFound, kManyFound, kSeed, kAddress, kLocal, kLocalMissing,
    kLocalAll, kVoice, kInput, kTitleHost, kTitleJoin
};

struct MapLine {
    const char* path;   // "Game rules > ..." starts at Host a game (solo) or Your game (host, guest)
    MapSet set;
    const char* solo;   // presses, or nullptr: not an action there
    const char* host;
    const char* guest;
};

// The Multiplayer tab (and the title's Host / Join, which open its pages): appendix C's lines in its order.
const MapLine kMapMultiplayer[] = {
    // Main buttons
    {"Host a game", MapSet::kNone, "", nullptr, nullptr},
    {"Join a game", MapSet::kNone, "D", nullptr, nullptr},
    {"Your game", MapSet::kNone, nullptr, "", ""},
    {"Invite a friend", MapSet::kNone, nullptr, "D", nullptr},
    {"Local co-op", MapSet::kNone, "D2", "D2", "D"},
    {"Customize Link", MapSet::kNone, "D3", "D3", "D2"},
    {"Settings", MapSet::kNone, "D4", "D4", "D3"},
    // Host
    {"Host a game > Start hosting", MapSet::kNone, "A", nullptr, nullptr},
    {"Host a game > Who can join", MapSet::kNone, "A D", nullptr, nullptr},
    {"Host a game > Room name", MapSet::kPublic, "A D2", nullptr, nullptr},
    {"Host a game > Players", MapSet::kNone, "A D2", nullptr, nullptr},
    {"Host a game > Approve joins", MapSet::kNone, "A D3", nullptr, nullptr},
    {"Host a game > Game rules", MapSet::kNone, "A D4", nullptr, nullptr},
    // Your game: the host's, then a guest's
    {"Your game > Saria asks to join", MapSet::kAsking, nullptr, "A", nullptr},
    {"Your game > Copy invite code", MapSet::kNone, nullptr, "A", nullptr},
    {"Your game > Players", MapSet::kNone, nullptr, "A D", nullptr},
    {"Your game > Who can join", MapSet::kNone, nullptr, "A D2", nullptr},
    {"Your game > Game rules", MapSet::kNone, nullptr, "A D3", "A D3"},
    {"Your game > Unstuck", MapSet::kNone, nullptr, "A D4", "A D"},   // design-unstuck-row-0143
    {"Your game > Connection", MapSet::kNone, nullptr, "A D5", nullptr},
    {"Your game > Stop hosting > Yes", MapSet::kNone, nullptr, "A D6 A D", nullptr},
    {"Your game > Copy your answer code", MapSet::kWaitHost, nullptr, nullptr, "A"},
    {"Your game > Resync from host", MapSet::kNone, nullptr, nullptr, "A"},
    {"Your game > Auto-rejoin", MapSet::kNone, nullptr, nullptr, "A D2"},
    {"Your game > Leave the game > Yes", MapSet::kNone, nullptr, nullptr, "A D4 A D"},
    // Who can join, Invite a friend, Connection
    {"Your game > Who can join > Who can join", MapSet::kNone, nullptr, "A D2 A", nullptr},
    {"Your game > Who can join > Approve joins", MapSet::kNone, nullptr, "A D2 A D", nullptr},
    {"Invite a friend > Copy invite code", MapSet::kNone, nullptr, "D A", nullptr},
    {"Invite a friend > Copy network address", MapSet::kNone, nullptr, "D A D", nullptr},
    {"Your game > Connection > Port", MapSet::kNone, nullptr, "A D5 A", nullptr},
    {"Your game > Connection > Copy address: network", MapSet::kNone, nullptr, "A D5 A D", nullptr},
    {"Your game > Connection > Copy address: VPN", MapSet::kNone, nullptr, "A D5 A D2", nullptr},
    {"Your game > Connection > Paste answer code", MapSet::kNone, nullptr, "A D5 A D3", nullptr},
    {"Your game > Connection > Relay", MapSet::kNone, nullptr, "A D5 A D4", nullptr},
    // Game rules and its pages (usable outside a game)
    {"Game rules > PvP", MapSet::kNone, "A D4 A", "A D3 A", nullptr},
    {"Game rules > Down but not out > Down but not out", MapSet::kNone, "A D4 A D A", "A D3 A D A", nullptr},
    {"Game rules > Down but not out > Bleed-out time", MapSet::kNone, nullptr, "A D3 A D A D", nullptr},
    {"Game rules > Down but not out > Revive hold", MapSet::kNone, nullptr, "A D3 A D A D2", nullptr},
    {"Game rules > Down but not out > Revive hearts", MapSet::kNone, nullptr, "A D3 A D A D3", nullptr},
    {"Game rules > Difficulty > Level", MapSet::kNone, "A D4 A D2 A", "A D3 A D2 A", nullptr},
    {"Game rules > Difficulty > Scale with players", MapSet::kNone, "A D4 A D2 A D", "A D3 A D2 A D", nullptr},
    {"Game rules > Game modes > Race mode", MapSet::kNone, "A D4 A D3 A", "A D3 A D3 A", nullptr},
    {"Game rules > Game modes > Heroes vs Villains", MapSet::kNone, "A D4 A D3 A D", "A D3 A D3 A D", nullptr},
    {"Game rules > Wait for the party", MapSet::kNone, "A D4 A D4", "A D3 A D4", nullptr},
    {"Game rules > World never pauses", MapSet::kNone, "A D4 A D5", "A D3 A D5", nullptr},
    {"Game rules > Shared items > Gold Skulltulas", MapSet::kNone, "A D4 A D6 A", "A D3 A D6 A", nullptr},
    {"Game rules > Shared items > Shared floor switches", MapSet::kNone, "A D4 A D6 A D", "A D3 A D6 A D", nullptr},
    // Join (MOVED: found games one A deeper, List options the first row of each list)
    {"Join a game > Paste code and join", MapSet::kNone, "D A", nullptr, nullptr},
    {"Join a game > Join Saria again", MapSet::kRejoin, "D A D", nullptr, nullptr},
    {"Join a game > Games near you > Saria's game", MapSet::kFound, "D A D A D2", nullptr, nullptr},
    {"Join a game > Public games > forest-4821 (dauro)", MapSet::kFound, "D A D2 A D", nullptr, nullptr},
    {"Join a game > Public games > List options > Search", MapSet::kFound, "D A D2 A A", nullptr, nullptr},
    {"Join a game > Public games > List options > Show", MapSet::kFound, "D A D2 A A D", nullptr, nullptr},
    {"Join a game > Public games > List options > Sort", MapSet::kFound, "D A D2 A A D2", nullptr, nullptr},
    {"Join a game > Public games > List options > Refresh", MapSet::kFound, "D A D2 A A D3", nullptr, nullptr},
    {"Join a game > Games near you > List options > Refresh", MapSet::kFound, "D A D A A D3", nullptr, nullptr},
    {"Join a game > Public games > Page", MapSet::kManyFound, "D A D2 A D", nullptr, nullptr},
    {"Join a game > Type an address > Type a room or address", MapSet::kNone, "D A D3 A", nullptr, nullptr},
    {"Join a game > Type an address > Port", MapSet::kAddress, "D A D3 A D", nullptr, nullptr},
    {"Join a game > Type an address > Password", MapSet::kAddress, "D A D3 A D2", nullptr, nullptr},
    {"Join a game > Type an address > Join", MapSet::kAddress, "D A D3 A D3", nullptr, nullptr},
    {"Join a game > Yes", MapSet::kSeed, "D A", nullptr, nullptr},
    // Local co-op (a kit that starts this PC's games)
    {"Local co-op > Start the games", MapSet::kLocal, "D2 A", nullptr, nullptr},
    {"Local co-op > Start missing games", MapSet::kLocalMissing, "D2 A", "D2 A", "D A"},
    {"Local co-op > Place the windows", MapSet::kLocalAll, "D2 A", "D2 A", "D A"},
    {"Local co-op > Games on this PC", MapSet::kLocal, "D2 A D", nullptr, nullptr},
    {"Local co-op > Layout", MapSet::kLocal, "D2 A D2", nullptr, nullptr},
    {"Local co-op > Picture", MapSet::kLocal, "D2 A D3", nullptr, nullptr},
    // Settings: You, Voice, Controls (+ Commands), Map, Hosting, Game
    {"Settings > You > Your name", MapSet::kNone, "D4 A A", "D4 A A", "D3 A A"},
    {"Settings > You > Link's look", MapSet::kNone, "D4 A A D", "D4 A A D", "D3 A A D"},
    {"Settings > You > Chat key", MapSet::kNone, "D4 A A D2", "D4 A A D2", "D3 A A D2"},
    {"Settings > Voice > Proximity voice chat", MapSet::kNone, "D4 A D A", "D4 A D A", "D3 A D A"},
    {"Settings > Voice > Voice mode", MapSet::kVoice, "D4 A D A D2", "D4 A D A D2", "D3 A D A D2"},
    {"Settings > Voice > Microphone", MapSet::kVoice, "D4 A D A D", "D4 A D A D", "D3 A D A D"},
    {"Settings > Controls > Controller", MapSet::kInput, "D4 A D2 A", "D4 A D2 A", "D3 A D2 A"},
    {"Settings > Controls > Keyboard and mouse", MapSet::kInput, "D4 A D2 A D", "D4 A D2 A D", "D3 A D2 A D"},
    {"Settings > Controls > Commands > Open the chat", MapSet::kNone, "D4 A D2 A A", "D4 A D2 A A", "D3 A D2 A A"},
    {"Settings > Controls > Commands > /teleport <player>", MapSet::kNone, "D4 A D2 A A D2", "D4 A D2 A A D2", "D3 A D2 A A D2"},
    {"Settings > Map > Show players on map", MapSet::kNone, "D4 A D3 A", "D4 A D3 A", "D3 A D3 A"},
    {"Settings > Map > Names on map", MapSet::kNone, "D4 A D3 A D", "D4 A D3 A D", "D3 A D3 A D"},
    {"Settings > Map > Name tags", MapSet::kNone, "D4 A D3 A D2", "D4 A D3 A D2", "D3 A D3 A D2"},
    {"Settings > Map > Party health", MapSet::kNone, "D4 A D3 A D3", "D4 A D3 A D3", "D3 A D3 A D3"},
    {"Settings > Map > Enemy hearts", MapSet::kNone, "D4 A D3 A D4", "D4 A D3 A D4", "D3 A D3 A D4"},
    {"Settings > Hosting > Players when you host", MapSet::kNone, "D4 A D4 A", "D4 A D4 A", "D3 A D4 A"},
    {"Settings > Hosting > Port when you host", MapSet::kNone, "D4 A D4 A D", "D4 A D4 A D", "D3 A D4 A D"},
    {"Settings > Hosting > Relay", MapSet::kNone, "D4 A D4 A D2", "D4 A D4 A D2", "D3 A D4 A D2"},
    {"Settings > Hosting > Room name", MapSet::kNone, "D4 A D4 A D3", "D4 A D4 A D3", "D3 A D4 A D3"},
    {"Settings > Hosting > List my room", MapSet::kNone, "D4 A D4 A D4", "D4 A D4 A D4", "D3 A D4 A D4"},
    {"Settings > Hosting > Password on this network", MapSet::kNone, "D4 A D4 A D5", "D4 A D4 A D5", "D3 A D4 A D5"},
    {"Settings > Game > Auto-rejoin", MapSet::kNone, "D4 A D5 A", "D4 A D5 A", "D3 A D5 A"},
    {"Settings > Game > Match the host's mods", MapSet::kNone, "D4 A D5 A D", "D4 A D5 A D", "D3 A D5 A D"},
    {"Settings > Game > Come back where I left", MapSet::kNone, "D4 A D5 A D2", "D4 A D5 A D2", "D3 A D5 A D2"},
    {"Settings > Game > Damage taken", MapSet::kNone, "D4 A D5 A D3", "D4 A D5 A D3", "D3 A D5 A D3"},
    {"Settings > Game > New Game+", MapSet::kNone, "D4 A D5 A D4", "D4 A D5 A D4", "D3 A D5 A D4"},
    {"Settings > Game > Saves", MapSet::kNone, "D4 A D5 A D5", "D4 A D5 A D5", "D3 A D5 A D5"},
    {"Settings > Game > Original game", MapSet::kNone, "D4 A D5 A D6", "D4 A D5 A D6", "D3 A D5 A D6"},
    // Customize Link
    {"Customize Link > Your name", MapSet::kNone, "D3 A U", "D3 A U", "D2 A U"},
    {"Customize Link > Kokiri Tunic", MapSet::kNone, "D3 A", "D3 A", "D2 A"},
    {"Customize Link > All parts to the game's own", MapSet::kNone, "D3 A D31", "D3 A D31", "D2 A D31"},
    // The title's Host and Join (their pages open straight from the title's buttons)
    {"Who can join", MapSet::kTitleHost, "U7", nullptr, nullptr},   // (Approve joins under Players: fix-public-join-guard-0144)
    {"Heroes vs Villains", MapSet::kTitleHost, "U2", nullptr, nullptr},   // (design-hv-setup-menu-0144)
    {"Trial of Courage", MapSet::kTitleHost, "U", nullptr, nullptr},   // (fix-host-page-trial-row-0144)
    {"Start hosting", MapSet::kTitleHost, "", nullptr, nullptr},
    {"Enter a code or address", MapSet::kTitleJoin, "D2", nullptr, nullptr},   // (past the games and the title's Search, ntr-p6b)
    {"Saria's game", MapSet::kTitleJoin, "U", nullptr, nullptr},
};

Session MapState(int who) {
    if (who == 0) return Session{};
    Session s = who == 1 ? Hosting(3) : Joined();
    s.rules = true;
    return s;
}

std::vector<Menu::Found> MapFound(MapSet set) {
    if (set == MapSet::kManyFound) {
        std::vector<Menu::Found> out;
        for (int i = 0; i < 2 * static_cast<int>(kFindPerPage) + 1; ++i) {
            const std::string room = "room-" + std::to_string(10 + i);
            out.push_back({room, "1/32", room, 0, true, "Host", 31 - i, 32, true, true, true, {}});
        }
        return out;
    }
    return {{"Saria's game", "1/4", "192.168.1.5", 0, true, "Saria", 1, 4, true, false, false, {}},
            {"forest-4821 (dauro)", "2/4", "forest-4821", 0, true, "dauro", 2, 4, true, true, true, {}}};
}

// A Multiplayer tab as a player in state WHO (0 solo, 1 host, 2 guest) has it, LINE's setting set, on the page the
// line's path starts from.
void MapStart(Menu& m, const MapLine& line, int who) {
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    if (line.set == MapSet::kPublic) {
        o.public_game = true;
        o.relay_room = "forest-4821";
    }
    if (line.set == MapSet::kVoice) o.voice = true;
    m.Show(o);
    Session s = MapState(who);
    if (line.set == MapSet::kAsking) s.asking = {"Saria"};
    if (line.set == MapSet::kWaitHost) {
        s.state = State::kWaitHost;
        s.code = "ANSWR-CODE1";
    }
    m.SetSession(s);
    if (who != 0) {   // (in a session the server has said its difficulty: the host may change it, a guest sees it)
        DifficultyState d;
        d.connected = true;
        d.can_edit = who == 1;
        m.SetDifficulty(d, s.players);
    }
    LocalGames l;
    l.offered = true;
    l.running = 1;
    switch (line.set) {
    case MapSet::kRejoin: m.SetRejoin("Saria", "ABCDE-FGHJK"); break;
    case MapSet::kFound: case MapSet::kManyFound: break;   // (MapFoundOpened: after the list opens)
    case MapSet::kSeed: {
        SeedOffer so;
        so.lines = {"Saria is playing a randomizer seed.", "Is this okay?", ""};
        so.yes = "Yes";
        m.SetSeedOffer(so);
        break;
    }
    case MapSet::kAddress:
        m.Open(Page::kAddress);
        m.Press(Input::kDecide);
        for (const char c : std::string("192.168.1.50")) m.Char(static_cast<unsigned char>(c));
        m.Press(Input::kDown);   // (the address kept, its Port, Password and Join rows shown)
        break;
    case MapSet::kLocal: m.SetLocal(l); break;
    case MapSet::kLocalMissing:
        l.asked = 3;
        l.running = 2;
        l.joined = 2;
        m.SetLocal(l);
        break;
    case MapSet::kLocalAll:
        l.asked = 3;
        l.running = 3;
        l.joined = 3;
        m.SetLocal(l);
        break;
    case MapSet::kVoice: m.SetMicrophones(std::vector<std::string>{"Webcam"}); break;
    case MapSet::kInput: m.SetInputRows("Controller: all", "Keyboard + mouse: window in front"); break;
    case MapSet::kTitleHost: case MapSet::kTitleJoin:
        m.SetTitle(true);
        m.Open(line.set == MapSet::kTitleHost ? Page::kHost : Page::kJoin);
        if (line.set == MapSet::kTitleJoin) m.SetFound(MapFound(MapSet::kFound), "");
        return;
    default: break;
    }
    m.Open(Page::kMain);
}

// A found-games list asks again when it opens and is empty meanwhile: the games come after (as the relay answers).
std::function<void(Menu&)> MapFoundOpened(const MapLine& line) {
    if (line.set != MapSet::kFound && line.set != MapSet::kManyFound) return nullptr;
    return [set = line.set](Menu& m) {
        if (m.page() == Page::kFind) m.SetFound(MapFound(set), "");
    };
}

std::string MapPath(const MapLine& line, int who) {
    const std::string path = line.path;
    if (path.rfind("Game rules", 0) == 0) return (who == 0 ? "Host a game > " : "Your game > ") + path;
    return path;
}

// Lobby: its own lines (Players, a player, Let in, Chat; not in a game: the one row to Multiplayer).
struct MapLobbyLine {
    const char* path;
    bool asking;   // somebody asks to join the host (Let in)
    const char* solo;
    const char* host;
    const char* guest;
};

const MapLobbyLine kMapLobby[] = {
    {"Host or join a game", false, "", nullptr, nullptr},
    {"Players", false, nullptr, "", ""},
    {"Chat", false, nullptr, "D", "D"},
    {"Let in", true, nullptr, "D2", nullptr},
    {"Players > Mido > Teleport to Mido", false, nullptr, "A D2 A", "A D A"},
    {"Players > Mido > Mute their voice", false, nullptr, "A D2 A D", "A D A D"},
    {"Players > Mido > Mute their chat", false, nullptr, "A D2 A D2", "A D A D2"},
    {"Players > Mido > Mute voice for all", false, nullptr, "A D2 A D3", nullptr},
    {"Players > Mido > Mute chat for all", false, nullptr, "A D2 A D4", nullptr},
    {"Players > Mido > Kick > Yes", false, nullptr, "A D2 A D5 A D", nullptr},
    {"Players > Mido > Ban > Yes", false, nullptr, "A D2 A D6 A D", nullptr},
    {"Let in > Let in Malon", true, nullptr, "D2 A", nullptr},
    {"Let in > Refuse Malon", true, nullptr, "D2 A D", nullptr},
    {"Chat > Say something", false, nullptr, "D A", "D A"},
    {"Chat > Quick message", false, nullptr, "D A D", "D A D"},
};

CoopLobbyTab::Lobby MapLobby(int who, bool asking) {
    CoopLobbyTab::Lobby l;
    if (who == 0) return l;
    l.connected = true;
    l.hosting = who == 1;
    l.max_players = 4;
    const auto player = [&](std::uint8_t n, const char* name) {
        CoopLobbyTab::Player p;
        p.number = n;
        p.name = name;
        p.self = (n == 1) == (who == 1);
        p.host = n == 1;
        p.colour = "blue";
        return p;
    };
    l.players = {player(1, "Link"), player(2, "Saria"), player(3, "Mido")};
    if (asking) l.asking = {"Malon"};
    CoopChatHistory::Msg said;
    said.speaker = "Saria";
    said.text = "over here";
    said.time = "12:03";
    l.chat = {said};
    return l;
}

// Mods: a mods folder with one mod with settings (Big HUD) and one without; Reset game set.
void MapPut(const std::filesystem::path& p, const std::string& text) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << text;
}

struct MapLineMods {
    const char* path;
    const char* solo;
    const char* host;
    const char* guest;
};

const MapLineMods kMapMods[] = {
    {"Big HUD 2", "", "", ""},
    {"Big HUD 2 > On", "A", "A", "A"},
    {"Big HUD 2 > Size", "A D", "A D", "A D"},
    {"Big HUD 2 > Seed", "A D2", "A D2", "A D2"},
    {"Reset game > Yes", "D2 A D", "D2 A D", "D2 A D"},
};

// A failed walk, or presses other than the line's: what the report's list says for it.
void MapCheck(const char* tab, const std::string& path, int who, const char* want, const std::string& pad,
              const std::string& mouse) {
    static const char* const kWho[] = {"solo", "host", "guest"};
    INFO(tab, " | ", path, " | ", kWho[who]);
    CHECK(pad == want);
    CHECK(mouse == "");
}

}  // namespace

TEST_CASE("pause tab: P7 action map: every 0.14.0 action of appendix C found by its presses, host, guest and solo") {
    for (const MapLine& line : kMapMultiplayer) {
        const char* const per[3] = {line.solo, line.host, line.guest};
        for (int who = 0; who < 3; ++who) {
            if (per[who] == nullptr) continue;
            const std::string path = line.set == MapSet::kTitleHost || line.set == MapSet::kTitleJoin
                                         ? line.path
                                         : MapPath(line, who);
            Menu pad;
            MapStart(pad, line, who);
            const std::string pressed =
                MapWalk(pad, path, Input::kUp, Input::kDown, Input::kDecide, MapFoundOpened(line));
            Menu mouse;
            MapStart(mouse, line, who);
            MapCheck("Multiplayer", path, who, per[who], pressed, MapClick(mouse, path, MapFoundOpened(line)));
        }
    }
    for (const MapLobbyLine& line : kMapLobby) {
        const char* const per[3] = {line.solo, line.host, line.guest};
        for (int who = 0; who < 3; ++who) {
            if (per[who] == nullptr) continue;
            CoopLobbyTab::Tab pad;
            pad.Show();
            pad.Set(MapLobby(who, line.asking));
            const std::string pressed = MapWalk(pad, line.path, Input::kUp, Input::kDown, Input::kDecide);
            CoopLobbyTab::Tab mouse;
            mouse.Show();
            mouse.Set(MapLobby(who, line.asking));
            MapCheck("Lobby", line.path, who, per[who], pressed, MapClick(mouse, line.path));
        }
    }
    {   // the chat is read back on its page: the line said shows above Say something
        CoopLobbyTab::Tab t;
        t.Show();
        t.Set(MapLobby(2, false));
        MapWalk(t, "Chat > Say something", Input::kUp, Input::kDown, Input::kDecide);
        const View v = t.view();
        CHECK(MapRow(v, "Saria") >= 0);
        CHECK(MapRow(v, "over here") >= 0);
        CHECK(MapRow(v, "over here") < MapRow(v, "Say something"));
    }
    namespace fs = std::filesystem;
    const fs::path root = ModTestDir("coop-action-map-test");
    std::error_code ec;
    fs::remove_all(root, ec);
    MapPut(root / "coop-mods.applied", "coop-mods-applied 1 1\non 1 a-tunic\non 1 b-hud\n");
    MapPut(root / "b-hud" / "romfs" / "UI" / "a.zs", "x");
    MapPut(root / "b-hud" / "mod.json", R"({"id": "hud", "name": "Big HUD", "version": "2", "author": "someone",
        "description": "Bigger hearts.", "settings": [
          {"key": "size", "name": "Size", "type": "number", "min": 1, "max": 3, "default": 2},
          {"key": "seed", "name": "Seed", "type": "text", "shared": true}]})");
    MapPut(root / "a-tunic" / "romfs" / "UI" / "a.zs", "y");
    {
        CoopMods::Loader loader(root, CoopMods::Loader::Hooks{nullptr, 1, nullptr, nullptr});
        loader.Start();
        for (const MapLineMods& line : kMapMods) {
            const char* const per[3] = {line.solo, line.host, line.guest};
            for (int who = 0; who < 3; ++who) {
                if (per[who] == nullptr) continue;
                // (a guest: the host's shared value is locked; solo and host: none)
                std::vector<CoopMods::SharedValue> host;
                if (who == 2) host.push_back({"hud", "seed", "HOST"});
                loader.SetHostValues(std::move(host));
                CoopModsTab::Tab pad({&loader, nullptr, nullptr});
                pad.OnReset([] {});
                pad.Show();
                const std::string pressed =
                    MapWalk(pad, line.path, CoopModsTab::Input::kUp, CoopModsTab::Input::kDown, CoopModsTab::Input::kDecide);
                CoopModsTab::Tab mouse({&loader, nullptr, nullptr});
                mouse.OnReset([] {});
                mouse.Show();
                MapCheck("Mods", line.path, who, per[who], pressed, MapClick(mouse, line.path));
                if (who == 2 && std::string(line.path) == "Big HUD 2 > Seed") {
                    const View v = pad.view();
                    REQUIRE(v.selected >= 0);   // (a broken walk must fail here, never index -1)
                    CHECK(v.rows[static_cast<std::size_t>(v.selected)].fixed);
                    CHECK(v.help == "The host sets this");
                }
            }
        }
        loader.SetHostValues(std::vector<CoopMods::SharedValue>{});
    }
    fs::remove_all(root, ec);
    {   // no mods: the page says where they go, and Reset game is still there
        fs::create_directories(root, ec);
        CoopMods::Loader loader(root, CoopMods::Loader::Hooks{nullptr, 1, nullptr, nullptr});
        loader.Start();
        CoopModsTab::Tab tab({&loader, nullptr, nullptr});
        tab.OnReset([] {});
        tab.Show();
        const View v = tab.view();
        REQUIRE_FALSE(v.rows.empty());
        CHECK(v.rows[0].kind == RowKind::kNote);
        CHECK(MapWalk(tab, "Reset game > Yes", CoopModsTab::Input::kUp, CoopModsTab::Input::kDown,
                      CoopModsTab::Input::kDecide) == "A D");
    }
    fs::remove_all(root, ec);
}

TEST_CASE("pause menu: a guest that joined by the launcher sees the host's rules and Heroes vs Villains, read only") {
    // (lane 2 2026-12-11: B joined from the game's start; RIGHT on Villains saved hv_villains = 2 in its options)
    Menu m;
    CoopTitleMenu::Options o;
    o.hv.on = true;
    o.hv.villains = 1;
    m.Show(o);
    Session s = Joined();
    s.by_launcher = true;
    s.rules = true;
    s.hv.on = true;
    s.hv.villains = 1;
    s.self_number = 2;
    s.sides = {{1, "Host", coop::protocol::HvSide::hero}, {2, "Me", coop::protocol::HvSide::hero}};
    m.SetSession(s);
    m.Open(Page::kHvRules);
    REQUIRE(RowNamed(m.view(), "Villains") != nullptr);
    CHECK(RowNamed(m.view(), "Villains")->fixed);
    SelectRow(m, "Villains");
    m.Press(Input::kRight);
    CHECK_FALSE(m.TakeRequest().has_value());
    CHECK(m.options().hv.villains == 1);
    m.Open(Page::kHvSetup);
    CHECK(RowNamed(m.view(), "Heroes vs Villains")->fixed);
    SelectRow(m, "Heroes vs Villains");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest().has_value());
    CHECK(m.options().hv.on);
    // Your side stays the guest's own
    SelectRow(m, "Page");   // (the players page: its own row is the guest's, Players pick)
    m.Press(Input::kRight);
    REQUIRE(RowNamed(m.view(), "Me") != nullptr);
    CHECK_FALSE(RowNamed(m.view(), "Me")->fixed);
    SelectRow(m, "Me");
    m.Press(Input::kRight);
    const auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->text == "/side switch");
    // The Game rules page's host rules too: PvP is the host's, to read
    m.Open(Page::kRules);
    REQUIRE(RowNamed(m.view(), "PvP") != nullptr);
    SelectRow(m, "PvP");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest().has_value());
}

// fix-menu-nits-pages-0141 M12: every Multiplayer page counted in every role, each with the most rows it can have
// (a refusal note, a last game to join again, 20 games heard, an address typed, three asking, a long password, local
// co-op game 1 and an extra game): the sheet has 7 slots (coop_pause_tab.h kMenuMost); only Commands, a list to read,
// scrolls. The title's Host and Join pages are not the sheet: the title pages every page's rows on its own buttons,
// three a page (coop_title_native.h LookFor), so they are not counted here.
namespace {
constexpr std::size_t kSheetRows = 7;

std::vector<Menu::Found> ManyRooms(int n) {
    std::vector<Menu::Found> out;
    for (int i = 0; i < n; ++i) {
        const std::string name = "room-" + std::to_string(i);
        out.push_back({name, "1/32", name, 0, true, "Host", 31 - i, 32, true, false, false, {}});
    }
    return out;
}
}  // namespace

// menu-cut-texts: no text of ours is cut, on the - page's list (row_fit.h), on the pause's tree buttons for the first
// page, or on the title's buttons; in every language we ship.
namespace {
// The most rows the page has in any language we ship: a note breaks into other rows in each.
std::size_t MostRows(const Menu& m) {
    std::size_t most = 0;
    for (const char* code : {"en", "zh-Hans", "zh-Hant"}) {
        CoopI18n::ForceLanguage(code);
        most = std::max(most, m.view().rows.size());
    }
    CoopI18n::ForceLanguage(nullptr);
    return most;
}

void NothingCut(const Menu& m, const std::string& where, bool title) {
    const View v = m.view();
    if (!title) RowFit::NothingCut(v, where);
    for (const char* code : {"en", "zh-Hans", "zh-Hant"}) {
        CoopI18n::ForceLanguage(code);
        INFO(where << " " << code);
        if (title) {
            for (const auto& r : v.rows) {
                if (r.own_name && r.kind != RowKind::kNote) continue;   // (a room's name is cut before its players)
                const std::string shown = CoopTitleNative::RowText(r);
                CHECK_MESSAGE((!RowFit::EndsCut(shown) || RowFit::EndsCut(CoopI18n::Tr(r.name)) || RowFit::EndsCut(r.value)),
                              r.name);
            }
        } else if (m.page() == Page::kMain) {
            for (const std::string& b : CoopPauseTab::TreeRows(v).rows) CHECK_MESSAGE(!RowFit::EndsCut(b), b);
        }
    }
    CoopI18n::ForceLanguage(nullptr);
}
}  // namespace

TEST_CASE("pause tab: no row of a question, of local co-op or of a session's state is cut") {
    const auto ask = [](Session s, const char* row, bool title) {
        Menu m;
        m.Show(CoopTitleMenu::Options{});
        if (title) m.SetTitle(true);
        m.SetSession(s);
        m.Open(Page::kYourGame);
        if (!Has(m, row)) return;
        SelectRow(m, row);
        m.Press(Input::kDecide);
        REQUIRE(m.page() == Page::kQuestion);
        NothingCut(m, row, title);
    };
    Session moved = Joined();
    moved.host_now = true;
    Session walks = Joined();   // (its Leave goes to the title: other words)
    walks.leave_to_title = walks.title_row = true;
    Session over;   // (out of the game, still in the friend's save: the Title screen row)
    over.title_row = true;
    Menu first;
    first.Show(CoopTitleMenu::Options{});
    first.SetSession(over);
    REQUIRE(Has(first, "Title screen"));
    NothingCut(first, "first page, Title screen row", false);
    CHECK(MostRows(first) <= kSheetRows);
    for (const bool title : {false, true}) {
        ask(Hosting(4), "Stop hosting", title);
        ask(walks, "Leave the game", title);
        ask(Joined(), "Leave the game", title);
        ask(moved, "Leave the game", title);
        Session s;
        s.steam_here = true;
        Menu steam;
        steam.Show(CoopTitleMenu::Options{});
        if (title) steam.SetTitle(true);
        steam.SetSession(s);
        steam.Open(Page::kJoin);
        REQUIRE(steam.page() == Page::kQuestion);
        NothingCut(steam, "Use Steam", title);

        // The state's own words, longer than a row: rows of their own on Connection, within the sheet.
        // (the longest ones CoopTitleMenu::PlainStatus has for a host)
        for (const char* line : {"Your router sends this port to another device: undo that there.",
                                 "Your router may block friends: if so, turn on UPnP in its settings.",
                                 "No code could be made: your internet connection blocks it."}) {
            Session h = Hosting(2);
            h.lines = {line};
            Menu c;
            c.Show(CoopTitleMenu::Options{});
            if (title) c.SetTitle(true);
            c.SetSession(h);
            c.Open(Page::kConnection);
            if (c.page() != Page::kConnection) continue;
            NothingCut(c, "Connection", title);
            if (!title) CHECK(MostRows(c) <= kSheetRows);
        }

        // A refusal longer than its row says where the whole is: in the help.
        const std::string why = "Turned away: the host is not in yet (this server keeps a ban list)";
        Menu j;
        j.Show(CoopTitleMenu::Options{});
        if (title) j.SetTitle(true);
        j.SetSession(Session{});
        j.Open(Page::kJoin);
        j.SetNote({why});
        NothingCut(j, "Turned away", title);
        CHECK(j.view().help.find(why) != std::string::npos);
        for (const char* code : {"zh-Hans", "zh-Hant"}) {   // (its own words, not the "Turned away: {}" shape's half)
            CoopI18n::ForceLanguage(code);
            CHECK(CoopI18n::Tr("Turned away: the help says why.").find("help") == std::string::npos);
        }
        CoopI18n::ForceLanguage(nullptr);
    }
}

TEST_CASE("pause tab: M12: every Multiplayer page in every role fits the sheet's 7 rows") {
    struct Role {
        const char* what;
        Session s;
        bool title = false;
        int local_player = -1;   // (SetLocalKnown: 0 game 1 that offers, 2 an extra game; -1 none)
    };
    Session host = Hosting(4);
    host.rules = true, host.dbno = true, host.password = std::string(40, 'x'), host.asking = {"Saria", "Mido", "Ruto"};
    Session guest = Joined();
    guest.rules = true, guest.dbno = true;
    Session migrated = guest;
    migrated.host_now = true;
    Session launcher_host = host;
    launcher_host.by_launcher = true;
    Session launcher_guest = guest;
    launcher_guest.by_launcher = true;
    Session launcher_migrated = migrated;   // (fix-handover-host-page-0145)
    launcher_migrated.by_launcher = true;
    Session no_host = guest;   // (design-official-game-host-rows-0145: the official game, whoever HOST names)
    no_host.no_host = true;
    Session saving;   // (a join that saves this player's own game first, and one whose save was refused)
    saving.save_first = saving.saving = true;
    Session unsaved;
    unsaved.save_first = unsaved.unsaved = true;
    std::vector<Role> roles = {
        {"no host", no_host}, {"saving first", saving}, {"save refused", unsaved},
        {"solo", Session{}},          {"host", host},                  {"guest", guest},    {"migrated host", migrated},
        {"launcher host", launcher_host}, {"launcher guest", launcher_guest}, {"launcher migrated host", launcher_migrated},
        {"local game 1", Session{}, false, 0}, {"local game 2", guest, false, 2},
    };
    for (const Role& role : roles) {
        const bool in_game = role.s.state != Session{}.state;
        std::vector<Page> pages = Reachable(in_game);
        for (const Page p : {Page::kHost, Page::kJoin, Page::kFind, Page::kAddress, Page::kFindOptions, Page::kYourGame,
                             Page::kWhoCanJoin, Page::kInvite, Page::kConnection}) {
            if (std::find(pages.begin(), pages.end(), p) == pages.end()) pages.push_back(p);
        }
        for (const Page p : pages) {
            for (const bool typed : {false, true}) {
                const std::string where = std::string(role.what) + " " + PageWord(p) + (typed ? " (address typed)" : "");
                INFO(where);
                Menu m;
                CoopTitleMenu::Options o;
                o.voice = true;
                o.relay = "relay.example.net:27530";
                m.Show(o);
                if (role.title) m.SetTitle(true);
                m.SetSession(role.s);
                if (role.local_player >= 0) m.SetLocalKnown(role.local_player, role.local_player == 0);
                m.SetRejoin("Saria", "ABCDE-FGHJK");
                m.SetFound(ManyRooms(20), "");
                m.SetNote({"Turned away: the game is full."});
                m.Open(p);
                if (m.page() != p) continue;   // (a page this role does not open)
                if (typed) {
                    (void)m.Paste("192.168.1.5:27510");
                    (void)m.TakeRequest();
                }
                if (p == Page::kWhoCanJoin && Has(m, "Join password")) {
                    SelectRow(m, "Join password");
                    m.Press(Input::kDecide);   // (shown: its lines, a row each)
                }
                const View v = m.view();
                NothingCut(m, where, false);
                {   // (the title's own page of the same name)
                    Menu t;
                    t.Show(o);
                    t.SetTitle(true);
                    t.SetSession(role.s);
                    if (role.local_player >= 0) t.SetLocalKnown(role.local_player, role.local_player == 0);
                    t.SetFound(ManyRooms(20), "");
                    t.Open(p);
                    if (t.page() == p) NothingCut(t, where + " title", true);
                }
                if (p == Page::kCommands) continue;
                CHECK_MESSAGE(MostRows(m) <= kSheetRows, [&] {
                    std::string names;
                    for (const auto& r : v.rows) names += r.name + " | ";
                    return names;
                }());
            }
        }
    }
}

// fix-menu-nits-pages-0141 M9 (Solo works): alone, Game rules > Down but not out has no On that cannot be changed and
// that does nothing; it says where the rule is set. Hosting it is the session's switch; a guest reads the host's.
TEST_CASE("pause tab: M9: Down but not out alone reads no On, a host switches it, a guest reads the host's") {
    {   // solo, in a game or at its start: nothing hosted
        Menu m;
        m.Show(CoopTitleMenu::Options{});
        m.Open(Page::kRules);
        CHECK(RowNamed(m.view(), "Down but not out")->value.empty());
        m.Open(Page::kDownButNotOut);
        REQUIRE(Names(m) == std::vector<std::string>{"Down but not out"});   // (its values only while in force)
        const FoundRow r = RowNamed(m.view(), "Down but not out");
        REQUIRE(r != nullptr);
        CHECK(r->value.empty());
        CHECK(r->value != "On");
        CHECK_FALSE(r->fixed);
        CHECK(m.view().help.find("Every game you host starts with it on") != std::string::npos);
        m.Press(Input::kDecide);
        CHECK_FALSE(m.TakeRequest().has_value());   // (A changes nothing alone)
    }
    {   // host: the session's switch, its values below it
        Menu m;
        m.Show(CoopTitleMenu::Options{});
        Session s = Hosting(2);
        s.rules = true, s.dbno = true;
        m.SetSession(s);
        m.Open(Page::kRules);
        CHECK(RowNamed(m.view(), "Down but not out")->value == "On");
        m.Open(Page::kDownButNotOut);
        CHECK(RowNamed(m.view(), "Down but not out")->kind == RowKind::kToggle);
        CHECK(RowNamed(m.view(), "Down but not out")->on);
        CHECK(Has(m, "Bleed-out time"));
    }
    {   // guest: the host's rule, to read
        Menu m;
        m.Show(CoopTitleMenu::Options{});
        Session s = Joined();
        s.rules = true, s.dbno = false;
        m.SetSession(s);
        m.Open(Page::kRules);
        CHECK(RowNamed(m.view(), "Down but not out")->value == "Off");
        m.Open(Page::kDownButNotOut);
        CHECK(RowNamed(m.view(), "Down but not out")->value == "Off");
        SelectRow(m, "Down but not out");
        CHECK(m.view().help == "The host sets this");
    }
}

// design-unstuck-row-0143 phase 1: Your game's Unstuck row, only in a live session and never on the title; the pages stay
// within 7 rows (a host's Copy invite code yields while an ask row shows); held off it is the game's dim row with the
// hook's line as its help; a press asks the module for "/unstuck".
TEST_CASE("pause tab: unstuck-row: the Unstuck row on Your game, live sessions only, 7 rows at most") {
    const auto your_game = [](const Session& s, bool title = false) {
        Menu m;
        m.Show(CoopTitleMenu::Options{});
        if (title) m.SetTitle(true);
        m.SetSession(s);
        m.Open(Page::kYourGame);
        return m;
    };
    // No session: no page shows it
    for (const Page p : Reachable(false)) {
        Menu m;
        m.Show(CoopTitleMenu::Options{});
        m.Open(p);
        INFO(static_cast<int>(p));
        CHECK_FALSE(Has(m, "Unstuck"));
    }
    // Guest: 6 rows
    {
        const Menu m = your_game(StateOf(State::kJoined, false));
        CHECK(Names(m) == std::vector<std::string>{"In your friend's game", "Resync from host", "Unstuck", "Auto-rejoin",
                                                   "Game rules", "Leave the game"});
    }
    // Own host hosting: 7 rows
    {
        const Menu m = your_game(StateOf(State::kHosting, true));
        CHECK(Names(m) == std::vector<std::string>{"Copy invite code", "Players", "Who can join", "Game rules", "Unstuck",
                                                   "Connection", "Stop hosting"});
    }
    // Own host with an ask row: still 7, Copy invite code yields
    {
        Session s = StateOf(State::kHosting, true);
        s.asking = {"Saria"};
        const Menu m = your_game(s);
        CHECK(Names(m) == std::vector<std::string>{"Saria asks to join", "Players", "Who can join", "Game rules",
                                                   "Unstuck", "Connection", "Stop hosting"});
    }
    // Migrated host with an ask row: 7
    {
        Session s = Joined();
        s.host_now = true;
        s.asking = {"Saria"};
        const Menu m = your_game(s);
        CHECK(Has(m, "Unstuck"));
        CHECK(m.view().rows.size() <= 7u);
    }
    // Not live: an own host starting, a guest connecting or waiting; and the title: no row
    CHECK_FALSE(Has(your_game(StateOf(State::kStarting, true)), "Unstuck"));
    CHECK_FALSE(Has(your_game(StateOf(State::kJoining, false)), "Unstuck"));
    CHECK_FALSE(Has(your_game(StateOf(State::kWaitHost, false)), "Unstuck"));
    CHECK_FALSE(Has(your_game(StateOf(State::kHosting, true), true), "Unstuck"));
    CHECK_FALSE(Has(your_game(StateOf(State::kJoined, false), true), "Unstuck"));
    {
        // (on the title an own host's ask row keeps Copy invite code: no Unstuck there to make room for)
        Session s = StateOf(State::kHosting, true);
        s.asking = {"Saria"};
        CHECK(Has(your_game(s, true), "Copy invite code"));
    }
}

TEST_CASE("pause tab: unstuck-row: held off it is dim with the hook's line, a press asks for /unstuck") {
    Session s = StateOf(State::kJoined, false);
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetSession(s);
    m.Open(Page::kYourGame);
    SelectRow(m, "Unstuck");
    CHECK(SelectedValue(m) == "Go");
    CHECK_FALSE(m.view().rows[static_cast<std::size_t>(m.view().selected)].fixed);
    CHECK(m.view().help.rfind("To the nearest entrance here", 0) == 0);
    m.Press(Input::kDecide);
    const auto r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kUnstuck);
    // held off: dim, the line as its help, no request
    s.unstuck_held = "unstuck: wait 12 s";
    Menu h;
    h.Show(CoopTitleMenu::Options{});
    h.SetSession(s);
    h.Open(Page::kYourGame);
    SelectRow(h, "Unstuck");
    CHECK(h.view().rows[static_cast<std::size_t>(h.view().selected)].fixed);
    CHECK(h.view().help == "unstuck: wait 12 s");
    h.Press(Input::kDecide);
    CHECK_FALSE(h.TakeRequest().has_value());
}

TEST_CASE("pause tab: unstuck-row: /unstuck is on the Commands page") {
    bool found = false;
    for (const auto& c : Commands()) found = found || std::string(c.typed) == "/unstuck";
    CHECK(found);
}

TEST_CASE("pause tab: Shared items: Item pickups, Not shared unless set, kept in coop-options.ini (shared pickups)") {
    CHECK_FALSE(CoopTitleMenu::Options::Read("", "").pickups_shared);   // (no line: Not shared, today's co-op)
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSharedItems);
    SelectRow(m, "Item pickups");
    CHECK(RowNamed(m.view(), "Item pickups")->value == "Not shared");
    CHECK(m.view().help.find("Applies at your next Host") != std::string::npos);
    m.Press(Input::kRight);
    CHECK(m.options().pickups_shared);
    CHECK(RowNamed(m.view(), "Item pickups")->value == "Shared");
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);
    CHECK(m.view().help.size() <= 160);
    std::string coop, options;
    m.options().Write(coop, options);
    CHECK(options.find("pickups = shared") != std::string::npos);
    CHECK(CoopTitleMenu::Options::Read(coop, options).pickups_shared);
    m.Press(Input::kDecide);
    CHECK_FALSE(m.options().pickups_shared);
    coop.clear();
    options.clear();
    m.options().Write(coop, options);
    CHECK(options.find("pickups") == std::string::npos);   // not shared: no line
}

TEST_CASE("pause tab: Shared items: Item pickups for a guest, in race mode and in Heroes vs Villains (shared pickups)") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kSharedItems);
    // A guest reads the host's rule in force.
    Session g = Joined();
    g.rules = true;
    g.pickups_shared = true;
    m.SetSession(g);
    SelectRow(m, "Item pickups");
    CHECK(m.view().help.find("This game: Shared.") != std::string::npos);
    g.pickups_shared = false;
    m.SetSession(g);
    SelectRow(m, "Item pickups");
    CHECK(m.view().help.find("This game: Not shared.") != std::string::npos);
    // A host in a race: none shared whatever the row says.
    Session s = Hosting(2);
    s.rules = true;
    s.race = true;
    s.pickups_shared = true;
    m.SetSession(s);
    SelectRow(m, "Item pickups");
    CHECK(m.view().help.rfind("Race mode is on, so item pickups are not shared", 0) == 0);
    CHECK(m.view().help.find("This game: Not shared (race mode).") != std::string::npos);
    CHECK(m.view().help.size() <= 160);
    // Heroes vs Villains: the same.
    s.race = false;
    s.hv.on = true;
    m.SetSession(s);
    SelectRow(m, "Item pickups");
    CHECK(m.view().help.rfind("Heroes vs Villains is on, so item pickups are not shared", 0) == 0);
    CHECK(m.view().help.find("This game: Not shared (Heroes vs Villains).") != std::string::npos);
    CHECK(m.view().help.size() <= 160);
}

// Trial of Courage tests below say the switch on (shown) where it matters; LICHII_COOP_TRIAL=0 hides the mode.
Session TrialShown(Session s) {
    s.trial.shown = true;
    return s;
}

Session TrialHidden(Session s) {
    s.trial.shown = false;
    return s;
}

TEST_CASE("pause menu: Trial of Courage shown by default: Game modes row, the title's row, the help names it") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetSession(Session{});   // (trial.shown true: the game's default, no LICHII_COOP_TRIAL set)
    m.Open(Page::kGameModes);
    CHECK(RowNamed(m.view(), "Trial of Courage") != nullptr);
    m.Open(Page::kTrial);
    CHECK(m.page() == Page::kTrial);
    m.Open(Page::kRules);
    SelectRow(m, "Game modes");
    CHECK(m.view().help.find("Trial of Courage") != std::string::npos);
    Menu t;   // the title's first page, solo
    t.Show(CoopTitleMenu::Options{});
    t.SetTitle(true);
    t.SetSession(Session{});
    t.Open(Page::kMain);
    CHECK(RowNamed(t.view(), "Trial of Courage") != nullptr);
}

// design-trial-feats-0153 phase 1: the Feats row last on the Trial page, its page: 5 feats a page, numbers or Done.
// Phase 2: the Feat rewards switch, and what each feat gives in its help.
Session WithFeats(Session s) {
    s.trial.shown = true;
    s.trial.feats.clear();
    for (const auto& f : CoopRogueFeats::kFeats) s.trial.feats.push_back({f.id, 0, false});
    s.trial.feats[0] = {1, 5, true};
    s.trial.feats[1] = {2, 6, false};
    return s;
}

TEST_CASE("pause menu: Trial of Courage > Feats: last row in every state, pages, read only, Back to its row") {
    for (const bool title : {true, false}) {
        CAPTURE(title);
        Menu m;
        m.Show(CoopTitleMenu::Options{});
        m.SetTitle(title);
        m.SetSession(WithFeats(Session{}));
        m.Open(Page::kTrial);
        CHECK(Names(m) == std::vector<std::string>{"Arena", "Kit", "Shrines", "Start run", "Feats"});
        CHECK(RowNamed(m.view(), "Feats")->value == "1 / 15");
        SelectRow(m, "Feats");
        m.Press(Input::kDecide);
        CHECK(std::string(PageWord(m.page())) == "trial-feats");
        CHECK(Names(m) == std::vector<std::string>{"Page", "Feat rewards", "Reach wave 5", "Reach wave 10",
                                                   "Reach wave 20", "Reach wave 30", "Defeat 1000 enemies"});
        CHECK(RowNamed(m.view(), "Page")->value == "1/3");
        CHECK(RowNamed(m.view(), "Reach wave 5")->value == "Done");
        CHECK(RowNamed(m.view(), "Reach wave 5")->tint == CoopMenuTint::kGold);
        CHECK(RowNamed(m.view(), "Reach wave 10")->value == "6 / 10");
        CHECK(RowNamed(m.view(), "Reach wave 10")->tint == CoopMenuTint::kNone);
        SelectRow(m, "Reach wave 10");
        CHECK(m.view().help.find("from wave 1 on") != std::string::npos);
        CHECK(m.view().help.find("Gives: +1 reroll each run.") != std::string::npos);
        m.Press(Input::kDecide);   // (nothing to press on a feat)
        CHECK_FALSE(m.TakeRequest().has_value());
        CHECK(m.page() == Page::kTrialFeats);
        SelectRow(m, "Page");
        m.Press(Input::kRight);
        CHECK(Names(m).size() == 7);
        m.Press(Input::kRight);
        CHECK(Names(m) == std::vector<std::string>{"Page", "Feat rewards", "Make a combo", "Defeat 300 Stalchildren",
                                                   "Defeat 100 Wolfos", "Defeat 50 elites", "Beat 5 boss waves"});
        CHECK(RowNamed(m.view(), "Make a combo")->value == "0 / 1");
        m.Press(Input::kRight);   // (round)
        CHECK(RowNamed(m.view(), "Page")->value == "1/3");
        m.Press(Input::kLeft);
        CHECK(RowNamed(m.view(), "Page")->value == "3/3");
        m.Press(Input::kBack);
        CHECK(m.page() == Page::kTrial);
        CHECK(Selected(m) == "Feats");
        m.Open(Page::kTrialFeats);   // (a page word: through the Trial page)
        CHECK(m.page() == Page::kTrialFeats);
    }
}

TEST_CASE("pause menu: Trial of Courage > Feats > Feat rewards: each player's own switch, a guest's too, saved at once") {
    CHECK_FALSE(CoopTitleMenu::Options::Read("", "").trial_feats_all);
    CHECK(CoopTitleMenu::Options::Read("", "trial_feat_rewards = all\n").trial_feats_all);
    CHECK_FALSE(CoopTitleMenu::Options::Read("", "trial_feat_rewards = earned\n").trial_feats_all);
    for (const bool guest : {false, true}) {
        for (const int state : {0, 3}) {
            CAPTURE(guest);
            CAPTURE(state);
            Menu m;
            m.Show(CoopTitleMenu::Options{});
            Session s = WithFeats(guest ? Joined() : Session{});
            s.trial.state = state;
            m.SetSession(s);
            m.Open(Page::kTrialFeats);
            CHECK(RowNamed(m.view(), "Feat rewards")->value == "Earned");
            SelectRow(m, "Feat rewards");
            m.Press(Input::kDecide);
            CHECK(RowNamed(m.view(), "Feat rewards")->value == "All open");
            CHECK(m.options().trial_feats_all);
            const auto r = m.TakeRequest();
            REQUIRE(r.has_value());
            CHECK(r->kind == Request::Kind::kSave);
            m.Press(Input::kRight);   // (there already)
            CHECK_FALSE(m.TakeRequest().has_value());
            CHECK(RowNamed(m.view(), "Reach wave 10")->value == "6 / 10");   // (it marks nothing done)
            m.Press(Input::kDecide);
            CHECK(RowNamed(m.view(), "Feat rewards")->value == "Earned");
            CHECK_FALSE(m.options().trial_feats_all);
        }
    }
}

TEST_CASE("pause menu: Trial of Courage > Feats: a guest and a result have it too, at most 7 rows, none without the mode") {
    for (int state = 0; state <= 6; ++state) {
        for (const bool guest : {false, true}) {
            for (const bool orphan : {false, true}) {
                CAPTURE(state);
                CAPTURE(guest);
                Session s = WithFeats(guest ? Joined() : Session{});
                s.trial.state = state;
                s.trial.wave = 3;
                if (state == 5) {
                    s.trial.result = "Wave 3   1:05   4 kills";
                    s.trial.record = true;
                    if (orphan) s.trial.orphan = "The host left the game.";
                }
                Menu m;
                m.Show(CoopTitleMenu::Options{});
                m.SetSession(s);
                m.Open(Page::kTrial);
                const auto names = Names(m);
                CHECK(names.size() <= 7);
                CHECK(names.back() == "Feats");
            }
        }
    }
    Menu off;
    off.Show(CoopTitleMenu::Options{});
    off.SetSession(TrialHidden(WithFeats(Session{})));
    off.Open(Page::kTrialFeats);
    CHECK(off.page() == Page::kGameModes);
    Session kit = WithFeats(Session{});
    kit.trial.offered = false;
    Menu e;
    e.Show(CoopTitleMenu::Options{});
    e.SetSession(kit);
    e.Open(Page::kTrial);
    CHECK(Names(e) == std::vector<std::string>{"Not on this version."});
}

TEST_CASE("pause tab: no row of the Trial of Courage and its Feats is cut, within the sheet's 7 rows") {
    for (const bool title : {false, true}) {
        for (int state = 0; state <= 6; ++state) {
            for (const bool guest : {false, true}) {
                for (const int host_state : {0, 3}) {
                    Session s = WithFeats(guest ? Joined() : Session{});
                    for (auto& f : s.trial.feats) f = {f.id, 4999, false};   // (the widest counts)
                    s.trial.state = state;
                    s.trial.wave = 100;
                    s.trial.elapsed_ms = 7199000;
                    s.trial.host_state = host_state;
                    s.trial.host_wave = 100;
                    if (state == 5) {
                        s.trial.result = "Wave 100   119:59   12345 kills";
                        s.trial.record = true;
                    }
                    Menu m;
                    m.Show(CoopTitleMenu::Options{});
                    if (title) m.SetTitle(true);
                    m.SetSession(s);
                    m.Open(Page::kTrial);
                    REQUIRE(m.page() == Page::kTrial);
                    const std::string where = "Trial, state " + std::to_string(state) + (guest ? " guest" : "");
                    NothingCut(m, where, title);
                    if (!title) CHECK(MostRows(m) <= kSheetRows);
                    m.Open(Page::kTrialFeats);
                    REQUIRE(m.page() == Page::kTrialFeats);
                    NothingCut(m, where + " Feats", title);
                    SelectRow(m, "Page");
                    m.Press(Input::kRight);
                    NothingCut(m, where + " Feats 2", title);
                }
            }
        }
    }
}

TEST_CASE("pause menu: Trial of Courage hidden with LICHII_COOP_TRIAL=0: no row, no page, no Start") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetSession(TrialHidden(Session{}));   // (trial.shown false: the off switch)
    m.Open(Page::kGameModes);
    CHECK(Names(m) == std::vector<std::string>{"Race mode", "Heroes vs Villains"});
    SelectRow(m, "Heroes vs Villains");   // (the cursor walks the two rows only)
    m.Press(Input::kDown);
    CHECK(Selected(m) != "Trial of Courage");
    m.Open(Page::kTrial);   // (a test input's page word or an old link: Game modes, never the page)
    CHECK(m.page() == Page::kGameModes);
    CHECK_FALSE(m.TakeRequest().has_value());
    m.Open(Page::kRules);
    SelectRow(m, "Game modes");
    CHECK(m.view().help.find("Trial") == std::string::npos);
    Menu t;   // the title's first page, solo
    t.Show(CoopTitleMenu::Options{});
    t.SetTitle(true);
    t.SetSession(TrialHidden(Session{}));
    t.Open(Page::kMain);
    CHECK(RowNamed(t.view(), "Trial of Courage") == nullptr);
    Menu h;   // a host's Game modes
    h.Show(CoopTitleMenu::Options{});
    h.SetSession(TrialHidden(Hosting(2)));
    h.Open(Page::kGameModes);
    CHECK(Names(h) == std::vector<std::string>{"Race mode", "Heroes vs Villains"});
}

// design-rogue-core P1b: Game rules > Game modes > Trial of Courage, solo (no session) and host; refusals; interplay.
TEST_CASE("pause menu: Game modes > Trial of Courage: solo Start run, its refusals, End run, a guest's page") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    Session solo;   // (no Host/Join: the page works alone)
    solo.trial.shown = true;
    solo.trial.arena = "BarinadeStage";
    m.SetSession(solo);
    m.Open(Page::kGameModes);
    REQUIRE(RowNamed(m.view(), "Trial of Courage") != nullptr);
    CHECK(RowNamed(m.view(), "Trial of Courage")->value == "Off");
    m.Open(Page::kTrial);
    CHECK(std::string(PageWord(m.page())) == "trial");
    CHECK(Names(m) == std::vector<std::string>{"Arena", "Kit", "Shrines", "Start run"});
    CHECK(RowNamed(m.view(), "Arena")->value == "Sealed room");
    CHECK_FALSE(RowNamed(m.view(), "Start run")->fixed);
    SelectRow(m, "Start run");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kTrialStart);
    // A refusal: the row is fixed, its help says why, A asks nothing.
    solo.trial.problem = "Not with Race on: one game mode at a time.";
    m.SetSession(solo);
    CHECK(RowNamed(m.view(), "Start run")->fixed);
    SelectRow(m, "Start run");
    CHECK(m.view().help.find("Race") != std::string::npos);
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest().has_value());
    // A run on: the wave on the row and the page, End run; Race and Heroes vs Villains cannot be turned on.
    solo.trial.problem.clear();
    solo.trial.state = 3;
    solo.trial.wave = 4;
    solo.trial.elapsed_ms = 75000;
    m.SetSession(solo);
    CHECK(Names(m) == std::vector<std::string>{"Arena", "Kit", "Wave 4   1:15", "End run"});
    SelectRow(m, "End run");
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kTrialEnd);
    m.Open(Page::kGameModes);
    CHECK(RowNamed(m.view(), "Trial of Courage")->value == "Wave 4");
    CHECK(RowNamed(m.view(), "Race mode")->fixed);
    SelectRow(m, "Race mode");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.options().race);
    // (design-hv-setup-menu-0144: Heroes vs Villains is turned on on its setup page; there its row is fixed in a run)
    SelectRow(m, "Heroes vs Villains");
    m.Press(Input::kDecide);
    REQUIRE(m.page() == Page::kHvSetup);
    CHECK(RowNamed(m.view(), "Heroes vs Villains")->fixed);
    SelectRow(m, "Heroes vs Villains");
    CHECK(m.view().help.find("Trial of Courage") != std::string::npos);
    m.Press(Input::kDecide);
    CHECK_FALSE(m.options().hv.on);
    m.Open(Page::kRules);
    CHECK(RowNamed(m.view(), "Game modes")->value == "Trial of Courage");
    // Back from the page goes to Game modes.
    m.Open(Page::kTrial);
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kGameModes);
}

TEST_CASE("pause menu: Trial of Courage: a guest reads the host's run, an emulator kit reads Not on this version") {
    {
        Menu g;
        g.Show(CoopTitleMenu::Options{});
        Session s = TrialShown(Joined());
        g.SetSession(s);
        g.Open(Page::kTrial);
        CHECK(Names(g) == std::vector<std::string>{"Arena", "Kit", "The host starts the run."});
    }
    {
        Menu e;
        e.Show(CoopTitleMenu::Options{});
        Session s;
        s.trial.offered = false;
        s.trial.shown = true;
        e.SetSession(s);
        e.Open(Page::kGameModes);
        REQUIRE(RowNamed(e.view(), "Trial of Courage") != nullptr);
        CHECK(RowNamed(e.view(), "Trial of Courage")->value == "Not on this version.");
    }
    {   // the host: its own Start row (the session's refusals come in trial.problem)
        Menu h;
        h.Show(CoopTitleMenu::Options{});
        Session s = TrialShown(Hosting(2));
        h.SetSession(s);
        h.Open(Page::kTrial);
        CHECK(Names(h) == std::vector<std::string>{"Arena", "Kit", "Shrines", "Start run"});
    }
}

TEST_CASE("pause menu: rca-trial-stale-run-rejoin-0144: a guest that owns its run keeps End run (Back at the result)") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    Session s = TrialShown(Joined());
    s.trial.state = 3;
    s.trial.wave = 4;
    s.trial.elapsed_ms = 75000;
    s.trial.own = true;
    m.SetSession(s);
    m.Open(Page::kTrial);
    CHECK(Names(m) == std::vector<std::string>{"Arena", "Kit", "Wave 4   1:15", "End run"});
    SelectRow(m, "End run");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kTrialEnd);
    // every state of a run of ours has a row home: End run (greyed nowhere before the way home), Back at the result
    for (const int st : {1, 2, 4}) {
        s.trial.state = st;
        m.SetSession(s);
        REQUIRE(RowNamed(m.view(), "End run") != nullptr);
        CHECK_FALSE(RowNamed(m.view(), "End run")->fixed);
    }
    s.trial.state = 5;
    s.trial.result = "Wave 4   1:15   9 kills";
    m.SetSession(s);
    CHECK(Names(m) == std::vector<std::string>{"Arena", "Result", "Wave 4   1:15   9 kills", "Back"});
    SelectRow(m, "Back");
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kTrialEnd);
    // the host's run (not ours): the guest's page (design-trial-guest-page-0145: Leave run), no End run
    s.trial.own = false;
    s.trial.state = 3;
    s.trial.result.clear();
    m.SetSession(s);
    CHECK(Names(m) == std::vector<std::string>{"Arena", "Kit", "Wave 4   1:15", "Leave run"});
    CHECK(RowNamed(m.view(), "End run") == nullptr);
}

TEST_CASE("pause menu: Trial of Courage on the title's first page, with no Host or Join") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetTitle(true);
    m.SetSession(TrialShown(Session{}));
    m.Open(Page::kMain);
    REQUIRE(RowNamed(m.view(), "Trial of Courage") != nullptr);
    SelectRow(m, "Trial of Courage");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kTrial);
    CHECK(Names(m) == std::vector<std::string>{"Arena", "Kit", "Shrines", "Start run"});
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kMain);
    // (in a session the title's first page keeps its rows; the host reaches the page by Game rules)
    m.SetSession(TrialShown(Hosting(2)));
    m.Open(Page::kMain);
    CHECK(RowNamed(m.view(), "Trial of Courage") == nullptr);
}

TEST_CASE("pause menu: Trial of Courage's result: the line, Again and Back (design-rogue-core P1c)") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    Session s;
    s.trial.shown = true;
    s.trial.state = 5;
    s.trial.wave = 6;
    s.trial.result = "Wave 6   4:02   21 kills";
    s.trial.record = true;
    m.SetSession(s);
    m.Open(Page::kTrial);
    CHECK(Names(m) == std::vector<std::string>{"Arena", "Result", "Wave 6   4:02   21 kills", "A new record!", "Again",
                                               "Back"});
    SelectRow(m, "Again");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kTrialAgain);
    SelectRow(m, "Back");
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kTrialEnd);
    // A guest reads the result, nothing to press.
    Session g = Joined();
    g.trial = s.trial;
    m.SetSession(g);
    CHECK(Names(m) == std::vector<std::string>{"Arena", "Result", "Wave 6   4:02   21 kills", "A new record!",
                                               "The host chooses Again or Back.", "Back"});
}

// design-trial-guest-page-0145 P1: a guest's page names the run's state in every state (was "The host starts the run."
// for all of them); solo and host rows unchanged.
TEST_CASE("pause menu: Trial of Courage: a guest's page says the run's state, 0 to 6") {
    Menu g;
    g.Show(CoopTitleMenu::Options{});
    Session s = TrialShown(Joined());
    s.trial.wave = 3;
    s.trial.elapsed_ms = 65000;
    g.SetSession(s);
    g.Open(Page::kTrial);
    CHECK(Names(g) == std::vector<std::string>{"Arena", "Kit", "The host starts the run."});
    s.no_host = true;
    g.SetSession(s);
    CHECK(Names(g) == std::vector<std::string>{"Arena", "Kit", "Not in a game without a host."});
    s.no_host = false;
    s.trial.state = 1;
    g.SetSession(s);
    CHECK(Names(g) == std::vector<std::string>{"Arena", "Kit", "Travelling", "Leave run"});
    s.trial.state = 2;
    g.SetSession(s);
    CHECK(Names(g) == std::vector<std::string>{"Arena", "Kit", "Get ready", "Leave run"});
    s.trial.state = 3;
    g.SetSession(s);
    CHECK(Names(g) == std::vector<std::string>{"Arena", "Kit", "Wave 3   1:05", "Leave run"});
    s.trial.state = 4;
    g.SetSession(s);
    CHECK(Names(g) == std::vector<std::string>{"Arena", "Kit", "Over", "Leave run"});
    s.trial.state = 5;
    s.trial.result = "Wave 3   1:05   4 kills";
    g.SetSession(s);
    CHECK(Names(g) == std::vector<std::string>{"Arena", "Result", "Wave 3   1:05   4 kills",
                                               "The host chooses Again or Back.", "Back"});
    s.trial.state = 6;
    g.SetSession(s);
    CHECK(Names(g) == std::vector<std::string>{"Arena", "Kit", "Going back", "Back to your story file."});
    // the host's page in the same run: End run as before
    Session h = TrialShown(Hosting(2));
    h.trial.state = 3;
    h.trial.wave = 3;
    h.trial.elapsed_ms = 65000;
    g.SetSession(h);
    CHECK(Names(g) == std::vector<std::string>{"Arena", "Kit", "Wave 3   1:05", "End run"});
}

// design-trial-guest-page-0145 P2: Leave run at 1-4 (fixed while the trip cannot be left), Back at 5, none at 6, Rejoin
// run while out of the host's run (fixed once it is ending); their requests; solo and host rows unchanged.
TEST_CASE("pause menu: Trial of Courage: a guest's Leave run, Back and Rejoin run") {
    Menu g;
    g.Show(CoopTitleMenu::Options{});
    Session s = TrialShown(Joined());
    s.trial.state = 3;
    s.trial.wave = 2;
    g.SetSession(s);
    g.Open(Page::kTrial);
    SelectRow(g, "Leave run");
    CHECK_FALSE(RowNamed(g.view(), "Leave run")->fixed);
    g.Press(Input::kDecide);
    auto r = g.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kTrialLeave);
    // the trip under way: fixed with its reason, nothing asked
    s.trial.trip_busy = true;
    g.SetSession(s);
    CHECK(RowNamed(g.view(), "Leave run")->fixed);
    SelectRow(g, "Leave run");
    CHECK(g.view().help == "Wait: the trip to the arena is under way.");
    g.Press(Input::kDecide);
    CHECK_FALSE(g.TakeRequest().has_value());
    s.trial.trip_busy = false;
    for (const int st : {1, 2, 4}) {
        s.trial.state = st;
        g.SetSession(s);
        CHECK(RowNamed(g.view(), "Leave run") != nullptr);
    }
    // the result: Back is the guest's own way home
    s.trial.state = 5;
    g.SetSession(s);
    SelectRow(g, "Back");
    g.Press(Input::kDecide);
    r = g.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kTrialLeave);
    CHECK(RowNamed(g.view(), "Again") == nullptr);
    // going back: no row
    s.trial.state = 6;
    g.SetSession(s);
    CHECK(RowNamed(g.view(), "Leave run") == nullptr);
    CHECK(RowNamed(g.view(), "Back") == nullptr);
    // home, out of the host's run in waves: Rejoin run
    s.trial.state = 0;
    s.trial.host_state = 3;
    s.trial.host_wave = 5;
    g.SetSession(s);
    CHECK(Names(g) == std::vector<std::string>{"Arena", "Kit", "You left the run.", "The host's run: Wave 5", "Rejoin run"});
    SelectRow(g, "Rejoin run");
    g.Press(Input::kDecide);
    r = g.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kTrialRejoin);
    s.trial.host_state = 1;
    g.SetSession(s);
    CHECK(Names(g) == std::vector<std::string>{"Arena", "Kit", "You left the run.", "The host's run: Travelling", "Rejoin run"});
    // design-trial-midrun-players-0152 P2: a run on when we came: Join run, the same request
    s.trial.host_state = 3;
    s.trial.never_in = true;
    g.SetSession(s);
    CHECK(Names(g) == std::vector<std::string>{"Arena", "Kit", "A run is on.", "The host's run: Wave 5", "Join run"});
    SelectRow(g, "Join run");
    g.Press(Input::kDecide);
    r = g.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kTrialRejoin);
    s.trial.host_state = 5;
    g.SetSession(s);
    CHECK(RowNamed(g.view(), "Join run")->fixed);
    s.trial.never_in = false;
    // the host's run is ending: fixed, nothing asked
    s.trial.host_state = 5;
    g.SetSession(s);
    CHECK(Names(g) == std::vector<std::string>{"Arena", "Kit", "You left the run.", "The host's run: Result", "Rejoin run"});
    CHECK(RowNamed(g.view(), "Rejoin run")->fixed);
    SelectRow(g, "Rejoin run");
    CHECK(g.view().help == "The run is ending: wait for the host's next one.");
    g.Press(Input::kDecide);
    CHECK_FALSE(g.TakeRequest().has_value());
    // the host and solo: no guest rows, the same fields set
    Session h = TrialShown(Hosting(2));
    h.trial.state = 3;
    h.trial.wave = 2;
    h.trial.host_state = 3;
    g.SetSession(h);
    CHECK(Names(g) == std::vector<std::string>{"Arena", "Kit", "Wave 2   0:00", "End run"});
    Session solo = TrialShown(Session{});
    solo.trial.host_state = 3;
    g.SetSession(solo);
    CHECK(Names(g) == std::vector<std::string>{"Arena", "Kit", "Shrines", "Start run"});
}

TEST_CASE("design-trial-midrun-players-0152 P3: the run's owner gone: its line and Back, with or without a session") {
    for (const bool joined : {true, false}) {
        Menu g;
        g.Show(CoopTitleMenu::Options{});
        Session s = TrialShown(joined ? Joined() : Session{});
        s.trial.state = 5;
        s.trial.result = "Wave 5   3:07   14 kills";
        s.trial.orphan = "The host left the game.";
        g.SetSession(s);
        g.Open(Page::kTrial);
        CHECK(Names(g) == std::vector<std::string>{"Arena", "Result", "Wave 5   3:07   14 kills",
                                                   "The host left the game.", "Back"});
        SelectRow(g, "Back");
        g.Press(Input::kDecide);
        const auto r = g.TakeRequest();
        REQUIRE(r.has_value());
        CHECK(r->kind == Request::Kind::kTrialLeave);
    }
}

TEST_CASE("design-trial-midrun-players-0152 P3: Start hosting is fixed in a run, with its reason") {
    for (const bool title : {false, true}) {
        Menu m;
        m.Show(CoopTitleMenu::Options{});
        m.SetTitle(title);
        for (int st = 1; st <= 6; ++st) {
            Session s = TrialShown(Session{});
            s.trial.state = st;
            m.SetSession(s);
            m.Open(Page::kHost);
            REQUIRE(RowNamed(m.view(), "Start hosting") != nullptr);
            CHECK(RowNamed(m.view(), "Start hosting")->fixed);
            SelectRow(m, "Start hosting");
            CHECK(m.view().help == "Not during a Trial of Courage run.");
            m.Press(Input::kDecide);
            CHECK_FALSE(m.TakeRequest().has_value());
        }
        m.SetSession(TrialShown(Session{}));   // home: it hosts again
        CHECK_FALSE(RowNamed(m.view(), "Start hosting")->fixed);
        SelectRow(m, "Start hosting");
        m.Press(Input::kDecide);
        const auto r = m.TakeRequest();
        REQUIRE(r.has_value());
        CHECK(r->kind == Request::Kind::kHost);
    }
}

TEST_CASE("pause menu: Heroes vs Villains setup Phase 2: the Place row, only entered dungeons, Start waits for the save") {
    namespace proto = coop::protocol;
    Menu m;
    CoopTitleMenu::Options o;
    o.hv.on = true;
    m.Show(o);
    m.Open(Page::kHvSetup);
    // Not hosting, no save to tell: the whole world, then every place in order (and round).
    REQUIRE(RowNamed(m.view(), "Place") != nullptr);
    CHECK(RowNamed(m.view(), "Place")->value == "Whole world");
    SelectRow(m, "Place");
    m.Press(Input::kRight);
    CHECK(m.options().hv.place == "InsideTheDekuTree");
    CHECK(RowNamed(m.view(), "Place")->value == "Deku Tree");
    REQUIRE(m.TakeRequest().has_value());   // (saved, and the host's MOD_SETTINGS carry it)
    m.Press(Input::kLeft);
    m.Press(Input::kLeft);
    CHECK(m.options().hv.place == "InsideGanonCastle");
    // Hosting with a save that entered the Deku Tree and the Fire Temple only: those two and the whole world.
    Session h = Hosting(2);
    h.rules = true;
    h.hv = m.options().hv;
    h.hv_stage = proto::HvStage::staged;
    h.self_number = 1;
    h.sides = {{1, "Link", proto::HvSide::hero}, {2, "Zelda", proto::HvSide::villain}};
    h.hv_preflight = proto::HvPreflight{0, {{1, 0}, {2, 0}}};
    h.hv_entered = static_cast<std::uint16_t>((1u << 0) | (1u << 4));
    h.hv_place_names[4] = "Fire Temple (the game's)";
    m.SetSession(h);
    CHECK(Names(m) == std::vector<std::string>{"Page", "Heroes vs Villains", "Place", "Rules", "More rules", "Start"});
    // Ganon's Castle (kept from before) is not entered: Start waits and says why.
    CHECK(RowNamed(m.view(), "Start")->fixed);
    SelectRow(m, "Start");
    CHECK(m.view().help == "Ganon's Castle is not yet entered on this save: pick another Place.");
    SelectRow(m, "Place");
    m.Press(Input::kRight);   // (not in the list: from its start)
    CHECK(m.options().hv.place.empty());
    m.Press(Input::kRight);
    CHECK(m.options().hv.place == "InsideTheDekuTree");
    m.Press(Input::kRight);
    CHECK(m.options().hv.place == "FireTemple");
    CHECK(RowNamed(m.view(), "Place")->value == "Fire Temple (the game's)");
    m.Press(Input::kRight);
    CHECK(m.options().hv.place.empty());
    m.Press(Input::kLeft);
    CHECK(m.options().hv.place == "FireTemple");
    (void)m.TakeRequest();
    h.hv = m.options().hv;
    m.SetSession(h);
    CHECK_FALSE(RowNamed(m.view(), "Start")->fixed);
    // The host's save not in play (the title): Start waits for it.
    h.hv_entered.reset();
    m.SetSession(h);
    CHECK(RowNamed(m.view(), "Start")->fixed);
    SelectRow(m, "Start");
    CHECK(m.view().help == "Load your save first: the Place is checked against it.");
    // Running: the place is fixed until a Stop.
    h.hv_entered = static_cast<std::uint16_t>(1u << 4);
    h.hv_stage = proto::HvStage::started;
    m.SetSession(h);
    CHECK(RowNamed(m.view(), "Place")->fixed);
    SelectRow(m, "Place");
    m.Press(Input::kRight);
    CHECK(m.options().hv.place == "FireTemple");
    // A guest sees the host's place, fixed.
    Menu g;
    g.Show(CoopTitleMenu::Options{});
    Session s = Joined();
    s.rules = true;
    s.hv.on = true;
    s.hv.place = "ShadowTemple";
    s.hv_stage = proto::HvStage::staged;
    s.self_number = 2;
    g.SetSession(s);
    g.Open(Page::kHvSetup);
    REQUIRE(RowNamed(g.view(), "Place") != nullptr);
    CHECK(RowNamed(g.view(), "Place")->value == "Shadow Temple");
    CHECK(RowNamed(g.view(), "Place")->fixed);
}

TEST_CASE("pause menu: Heroes vs Villains setup Phase 3: the checklist on the title's rows, Copy setup") {
    namespace proto = coop::protocol;
    using CoopPauseMenu::kTitleRowBytes;
    Menu m;
    CoopTitleMenu::Options o;
    o.hv.on = true;
    m.Show(o);
    m.SetTitle(true);
    Session h = Hosting(3);
    h.rules = true;
    h.hv = o.hv;
    h.hv_stage = proto::HvStage::staged;
    h.self_number = 1;
    h.sides = {{1, "Link", proto::HvSide::hero},
               {2, "Somebody-with-a-very-long-nickname-here", proto::HvSide::villain},
               {3, "Zelda", proto::HvSide::hero}};
    h.hv_preflight = proto::HvPreflight{0, {{1, proto::kHvCheckRelease}, {2, proto::kHvCheckModsDiffer | proto::kHvCheckSeed}, {3, 0}}};
    m.SetSession(h);
    m.Open(Page::kHvSetup);
    const auto fits = [&m] {
        for (const auto& r : m.view().rows) {
            CHECK(r.name.size() + (r.value.empty() ? 0 : 2 + r.value.size()) <= kTitleRowBytes);
        }
    };
    fits();
    SelectRow(m, "Page");
    m.Press(Input::kRight);   // (the players)
    fits();
    REQUIRE(m.view().rows.size() >= 3);
    SelectRow(m, "Page");
    m.Press(Input::kRight);   // (the checklist)
    fits();
    const std::vector<std::string> names = Names(m);
    CHECK(names.size() <= 7);
    REQUIRE(names.size() >= 3);
    CHECK(names[1] == "Your co-op release differs: run Update");   // (your own fix first, as the row)
    CHECK(names.back() == "Copy setup");
    SelectRow(m, "Copy setup");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kCopyHvSetup);
    // Every check passed: every player Ready, Copy setup still last, at most 7 rows.
    h.hv_preflight = proto::HvPreflight{0, {{1, 0}, {2, 0}, {3, 0}}};
    m.SetSession(h);
    fits();
    CHECK(Names(m).size() <= 7);
    CHECK(Names(m).back() == "Copy setup");
    CHECK(RowNamed(m.view(), "All players ready") != nullptr);
}

// design-rando-settings-menu-0143 phase 3: off the title the question has a View settings row (its value the host's
// settings in words) listing what the host changed; B goes back to the question, never No. The title's own offer page
// has the rows of before (no layout insert).
TEST_CASE("pause tab: seed gate: View settings lists the host's settings off the title, the title's rows as before") {
    SeedOffer o;
    o.lines = {"Saria is playing a randomizer.", ""};
    o.yes = "Yes";
    o.value = "Build the Seed";
    o.settings = "Custom (2 changed)";
    o.settings_lines = {"Kokiri Forest: Open", "Enemy health: 1.25x"};
    Menu m;
    m.Show({});
    m.SetSeedOffer(o);
    CHECK(Names(m) == std::vector<std::string>{"Saria is playing a randomizer.", "", "Yes", "View settings"});
    CHECK(Selected(m) == "Yes");   // (one press still says Yes)
    CHECK(m.view().rows[3].value == "Custom (2 changed)");
    m.Press(Input::kDown);
    CHECK(Selected(m) == "View settings");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest());
    CHECK(Names(m) == o.settings_lines);
    m.Press(Input::kBack);
    CHECK_FALSE(m.TakeRequest());   // (back to the question: not the offer's No)
    CHECK(m.seed_offer().has_value());
    CHECK(Selected(m) == "View settings");
    m.Press(Input::kBack);           // (now the No)
    auto r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kSeedNo);

    Menu title;
    title.SetTitle(true);
    title.Show({});
    title.SetSeedOffer(o);
    CHECK(Names(title) == std::vector<std::string>{"Saria is playing a randomizer.", "", "Yes"});
}

// design-rando-settings-menu-0143 phase 5 (Q4): with the randomizer there (SetRandoShortcut), the Host page before
// hosting ends with Randomizer settings, which asks the module for the Mods tab; the title's Host page has none.
TEST_CASE("pause tab: the Host page's Randomizer settings row (phase 5), only off the title and with the randomizer") {
    Menu m;
    m.SetRandoShortcut(true);
    m.Show(CoopTitleMenu::Options{});
    m.Press(Input::kDecide);   // Host a game
    REQUIRE(m.page() == Page::kHost);
    CHECK(Names(m) == std::vector<std::string>{"Start hosting", "Who can join", "Players", "Approve joins", "Game rules",
                                               "Randomizer settings"});
    for (int i = 0; i < 5; ++i) m.Press(Input::kDown);
    REQUIRE(Selected(m) == "Randomizer settings");
    CHECK(SelectedValue(m) == "Mods tab");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kOpenRando);

    Menu title;
    title.SetTitle(true);
    title.SetRandoShortcut(true);
    title.Show(CoopTitleMenu::Options{});
    title.Press(Input::kDecide);
    if (title.page() == Page::kHost) CHECK(RowNamed(title.view(), "Randomizer settings") == nullptr);
}

// design-rogue-field-arena F1 + design-rogue-core-p2-rows-0145 B: the Arena row's three values, Sealed room ->
// Ganon's Tower (GanondorfStage) -> Hyrule Field (trial_arena), both ways round, solo or the host, no run on.
TEST_CASE("pause menu: Trial of Courage's Arena: Sealed room, Ganon's Tower or Hyrule Field, saved, fixed in a run and for a guest") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    Session solo;
    solo.trial.shown = true;
    solo.trial.arena = "BarinadeStage";
    m.SetSession(solo);
    m.Open(Page::kTrial);
    REQUIRE(RowNamed(m.view(), "Arena") != nullptr);
    CHECK(RowNamed(m.view(), "Arena")->value == "Sealed room");
    CHECK_FALSE(RowNamed(m.view(), "Arena")->fixed);
    SelectRow(m, "Arena");
    m.Press(Input::kRight);
    CHECK(m.options().trial_arena == "GanondorfStage");
    CHECK(RowNamed(m.view(), "Arena")->value == "Ganon's Tower");
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kSave);
    m.Press(Input::kRight);
    CHECK(m.options().trial_arena == "HyruleField");
    CHECK(RowNamed(m.view(), "Arena")->value == "Hyrule Field");
    (void)m.TakeRequest();
    m.Press(Input::kDecide);   // (A turns it as Right does: round to the first)
    CHECK(m.options().trial_arena.empty());
    CHECK(RowNamed(m.view(), "Arena")->value == "Sealed room");
    (void)m.TakeRequest();
    m.Press(Input::kLeft);     // (Left: the other way round)
    CHECK(m.options().trial_arena == "HyruleField");
    m.Press(Input::kLeft);
    CHECK(m.options().trial_arena == "GanondorfStage");
    CHECK(RowNamed(m.view(), "Arena")->value == "Ganon's Tower");
    m.Press(Input::kLeft);
    CHECK(m.options().trial_arena.empty());
    r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kSave);
    // A run on: the run's arena, fixed.
    solo.trial.state = 3;
    solo.trial.wave = 1;
    solo.trial.arena = "HyruleField";
    m.SetSession(solo);
    CHECK(RowNamed(m.view(), "Arena")->value == "Hyrule Field");
    CHECK(RowNamed(m.view(), "Arena")->fixed);
    SelectRow(m, "Arena");
    m.Press(Input::kRight);
    CHECK(m.options().trial_arena.empty());
    CHECK_FALSE(m.TakeRequest().has_value());
    // A guest: fixed.
    Menu g;
    g.Show(CoopTitleMenu::Options{});
    g.SetSession(TrialShown(Joined()));
    g.Open(Page::kTrial);
    CHECK(RowNamed(g.view(), "Arena")->fixed);
    // A guest in the host's Ganon's Tower run: its words, still fixed; Left/Right change nothing.
    Session gs = TrialShown(Joined());
    gs.trial.state = 3;
    gs.trial.wave = 1;
    gs.trial.arena = "GanondorfStage";
    g.SetSession(gs);
    CHECK(RowNamed(g.view(), "Arena")->value == "Ganon's Tower");
    CHECK(RowNamed(g.view(), "Arena")->fixed);
    SelectRow(g, "Arena");
    g.Press(Input::kLeft);
    CHECK(g.options().trial_arena.empty());
    CHECK_FALSE(g.TakeRequest().has_value());
}

// design-trial-hero-kits-0153 phase 1: the Kit row under Arena, each player's own, fixed in a run and for a rejoin.
TEST_CASE("pause menu: Trial of Courage's Kit: every kit in turn, saved, a guest's own too, fixed in a run and while Rejoin run stands") {
    const auto value = [](const Menu& m) { return RowNamed(m.view(), "Kit")->value; };
    for (const bool guest : {false, true}) {
        for (const bool title : {false, true}) {
            if (guest && title) continue;
            CAPTURE(guest);
            CAPTURE(title);
            Session s = guest ? Joined() : Session{};
            s.trial.shown = true;
            Menu m;
            m.Show(CoopTitleMenu::Options{});
            m.SetTitle(title);
            m.SetSession(s);
            m.Open(Page::kTrial);
            CHECK(Names(m)[1] == "Kit");
            CHECK(value(m) == "Starter kit");
            CHECK_FALSE(RowNamed(m.view(), "Kit")->fixed);
            SelectRow(m, "Kit");
            std::vector<std::string> seen;
            for (int i = 0; i < 6; ++i) {
                m.Press(i % 2 == 0 ? Input::kRight : Input::kDecide);
                CHECK(m.view().help.size() <= 160);   // (the caption's room)
                seen.push_back(value(m) + "=" + m.options().trial_kit);
                const auto r = m.TakeRequest();
                REQUIRE(r.has_value());
                CHECK(r->kind == Request::Kind::kSave);
            }
            CHECK(seen == std::vector<std::string>{"Sword=sword", "Slingshot / Bow=slingshot", "Bombs=bombs",
                                                   "Sticks / Hammer=sticks", "Magic=magic", "Starter kit="});
            m.Press(Input::kLeft);
            CHECK(value(m) == "Magic");
            CHECK(m.view().help.find("Din's Fire") != std::string::npos);
            CHECK(RowNamed(m.view(), "Arena")->value == "Sealed room");
        }
    }
    // our kit of the run on, whatever the settings say; nothing turns it
    CoopTitleMenu::Options o;
    o.trial_kit = "bombs";
    Session s = Joined();
    s.trial.shown = true;
    s.trial.kit = 2;
    Menu m;
    m.Show(o);
    const auto fixed = [&](const char* kit) {
        m.SetSession(s);
        m.Open(Page::kTrial);
        CHECK(value(m) == kit);
        const bool is = RowNamed(m.view(), "Kit")->fixed;
        SelectRow(m, "Kit");
        m.Press(Input::kRight);
        m.Press(Input::kDecide);
        const bool turned = m.options().trial_kit != "bombs" || m.TakeRequest().has_value();
        CHECK(is != turned);
        return is;
    };
    s.trial.state = 3;
    s.trial.wave = 2;
    CHECK(fixed("Slingshot / Bow"));
    s.trial.state = 0;
    s.trial.host_state = 3;   // (Rejoin run: the kit we left with)
    CHECK(fixed("Slingshot / Bow"));
    s.trial.never_in = true;  // (Join run: our own choice still)
    CHECK_FALSE(fixed("Bombs"));
}

TEST_CASE("options: trial_kit is written, read and left out for the Starter kit") {
    CoopTitleMenu::Options o;
    std::string coop, options;
    o.trial_kit = "sticks";
    o.Write(coop, options);
    CHECK(options.find("trial_kit") != std::string::npos);
    CHECK(CoopTitleMenu::Options::Read(coop, options, false).trial_kit == "sticks");
    o.trial_kit.clear();
    o.Write(coop, options);
    CHECK_FALSE(CoopTitleMenu::IniGet(options, "trial_kit").has_value());   // (its line stands as a comment)
    // a word this version does not know (a newer one's kit): the Starter kit, and the line stays as it is
    const auto newer = CoopTitleMenu::Options::Read("", "trial_kit = moon\n", false);
    CHECK(newer.trial_kit == "moon");
    CHECK(CoopRogueKits::ByKey(newer.trial_kit) == 0);
}

// design-trial-arena-shrines-0153 phase 3: the Shrines row under Kit, for who can start a run and while none is on.
TEST_CASE("pause menu: Trial of Courage's Shrines: On or Off, saved, on the title, solo and for a host, never in a run or for a guest") {
    for (const bool title : {false, true}) {
        for (const bool host : {false, true}) {
            if (title && host) continue;
            CAPTURE(title);
            CAPTURE(host);
            Menu m;
            CoopTitleMenu::Options o;
            o.trial_shrines = true;
            m.Show(o);
            m.SetTitle(title);
            Session s = TrialShown(host ? Hosting(2) : Session{});
            m.SetSession(s);
            m.Open(Page::kTrial);
            CHECK(Names(m) == std::vector<std::string>{"Arena", "Kit", "Shrines", "Start run"});
            CHECK(RowNamed(m.view(), "Shrines")->on);
            CHECK_FALSE(RowNamed(m.view(), "Shrines")->fixed);
            SelectRow(m, "Shrines");
            CHECK(m.view().help.find("torch") != std::string::npos);
            m.Press(Input::kDecide);
            CHECK_FALSE(m.options().trial_shrines);
            CHECK_FALSE(RowNamed(m.view(), "Shrines")->on);
            auto r = m.TakeRequest();
            REQUIRE(r.has_value());
            CHECK(r->kind == Request::Kind::kSave);
            m.Press(Input::kLeft);   // (off already: nothing to save)
            CHECK_FALSE(m.options().trial_shrines);
            CHECK_FALSE(m.TakeRequest().has_value());
            m.Press(Input::kRight);
            CHECK(m.options().trial_shrines);
            r = m.TakeRequest();
            REQUIRE(r.has_value());
            CHECK(r->kind == Request::Kind::kSave);
            s.trial.state = 3;   // (a run keeps what it began with)
            s.trial.wave = 2;
            m.SetSession(s);
            CHECK(RowNamed(m.view(), "Shrines") == nullptr);
        }
    }
    Menu g;
    g.Show(CoopTitleMenu::Options{});
    g.SetSession(TrialShown(Joined()));
    g.Open(Page::kTrial);
    CHECK(RowNamed(g.view(), "Arena") != nullptr);
    CHECK(RowNamed(g.view(), "Shrines") == nullptr);
}

TEST_CASE("options: trial_shrines is read as written, kept, and has no line at the default") {
    using CoopTitleMenu::Options;
    constexpr bool kDefault = CoopTitleMenu::kTrialShrinesByDefault;
    const auto read = [](std::string_view ini) { return Options::Read("", ini, false).trial_shrines; };
    CHECK(read("") == kDefault);
    CHECK(read("trial_shrines =\n") == kDefault);
    CHECK(read("trial_shrines = 1\n"));
    CHECK(read("trial_shrines = on\n"));
    CHECK_FALSE(read("trial_shrines = 0\n"));
    CHECK_FALSE(read("trial_shrines = Off\n"));
    Options o;
    std::string coop, options;
    o.trial_shrines = !kDefault;
    o.Write(coop, options);
    CHECK(CoopTitleMenu::IniGet(options, "trial_shrines").has_value());
    CHECK(read(options) == !kDefault);
    o.trial_shrines = kDefault;
    o.Write(coop, options);
    CHECK_FALSE(CoopTitleMenu::IniGet(options, "trial_shrines").has_value());
    CHECK(read(options) == kDefault);
}

// fix-seed-builds-old-one-0144 (a player's logs, v0.14.3): a join made on the title closes its page; the refusal's offer
// came with no page showing it, and the title's Join then opened on the list (the title's Join opens there): the player
// joined again, was refused again, and never saw the offer. Join opens on an offer not answered yet, title or not; once
// it is answered (No), Join goes to the list again.
TEST_CASE("pause tab: seed gate: Join opens on an offer not answered yet, on the title too (fix-seed-builds-old-one-0144)") {
    SeedOffer o;
    o.lines = {"Saria is playing a randomizer.", ""};
    o.yes = "Yes";
    Menu title;
    title.SetTitle(true);
    title.Show({});
    title.SetSeedOffer(o);
    title.Open(Page::kMain);   // (the title's page closed: its Multiplayer rows)
    title.Open(Page::kJoin);   // (the title's Join row)
    CHECK(title.page() == Page::kJoin);
    CHECK(Names(title) == std::vector<std::string>{"Saria is playing a randomizer.", "", "Yes"});
    CHECK(Selected(title) == "Yes");
    title.Press(Input::kBack);   // (No)
    auto r = title.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kSeedNo);
    CHECK_FALSE(title.seed_offer().has_value());
    title.Open(Page::kMain);
    title.Open(Page::kJoin);
    CHECK(title.page() == Page::kFind);   // (no offer: the title's Join is the list again)

    Menu m;   // (the pause menu's Join page)
    m.Show({});
    m.SetSeedOffer(o);
    m.Open(Page::kMain);
    m.Open(Page::kJoin);
    CHECK(m.page() == Page::kJoin);
    CHECK(Selected(m) == "Yes");
}

TEST_CASE("pause tab: Join a game > Friends: only with the Steam link, a friend's game fills the Join page with its Steam code") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kJoin);
    CHECK(Index(m, "Friends") < 0);   // (no Steam link program: no row, nothing of Steam starts)
    Session s;
    s.steam_link = true;
    m.SetSession(s);
    CHECK(Names(m) == std::vector<std::string>{"Paste code and join", "Friends", "Games near you", "Public games",
                                               "Type an address"});   // (design-lobby-sections-0144: Friends first)
    SelectRow(m, "Friends");
    m.Press(Input::kDecide);
    REQUIRE(m.page() == Page::kFind);
    CHECK(m.find_steam());
    CHECK(Names(m) == std::vector<std::string>{"Section", "List options", "Asking Steam..."});
    Menu::Found saria{"Saria's game", "Steam", "S-01G00000ABCDE", 0, true, "Saria", 0, 0, true, false, false, {}};
    saria.steam = true;
    Menu::Found mido{"Mido's game", "Older version", "S-01G00000ABCDF", 0, false, "Mido", 0, 0, false, false, false,
                     "Runs another version"};
    mido.steam = true;
    m.SetFound({saria, mido}, "");
    CHECK(Names(m) == std::vector<std::string>{"Section", "List options", "Mido's game", "Saria's game"});   // (the list's sort)
    SelectRow(m, "Saria's game");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kAddress);
    CHECK(Selected(m) == "Password");
    CHECK(m.join_text() == "S-01G00000ABCDE");   // (the code as it is: never a room on the relay)
    CHECK_FALSE(m.TakeRequest().has_value());
    // B: the Join page again, on the Friends row; Public games lists the relay again
    m.Open(Page::kFind);
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kJoin);
    CHECK(Selected(m) == "Friends");
    SelectRow(m, "Public games");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.find_steam());
    CHECK(m.find_online());
}

// The value of the row named name ("" none).
std::string RowValue(const Menu& m, const std::string& name) {
    for (const auto& r : m.view().rows) {
        if (r.name == name) return r.value;
    }
    return {};
}

TEST_CASE("pause tab: Join a game's sections: the Section row flips Friends, Games near you, Public games round both ways, B goes to the one shown") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    Session s;
    s.steam_link = true;
    m.SetSession(s);
    m.Open(Page::kJoin);
    SelectRow(m, "Friends");
    m.Press(Input::kDecide);
    REQUIRE(m.page() == Page::kFind);
    CHECK(Selected(m) == "Section");   // (the top row)
    CHECK(RowValue(m, "Section") == "Friends");
    CHECK(m.section() == Section::kFriends);
    m.Press(Input::kRight);
    CHECK(RowValue(m, "Section") == "Games near you");
    CHECK(m.section() == Section::kNear);
    CHECK(m.page() == Page::kFind);
    CHECK(Selected(m) == "Section");   // (the cursor stays)
    m.Press(Input::kDecide);           // (A: one step right)
    CHECK(RowValue(m, "Section") == "Public games");
    CHECK(m.find_online());
    m.Press(Input::kRight);            // (round)
    CHECK(m.find_steam());
    m.Press(Input::kLeft);
    CHECK(RowValue(m, "Section") == "Public games");
    m.Press(Input::kLeft);
    CHECK(RowValue(m, "Section") == "Games near you");
    m.Press(Input::kBack);             // (the Join page's row of the section shown)
    CHECK(m.page() == Page::kJoin);
    CHECK(Selected(m) == "Games near you");
    // 7 rows at most: under the Section row, 4 games a page
    SelectRow(m, "Public games");
    m.Press(Input::kDecide);
    std::vector<Menu::Found> rooms;
    for (int i = 0; i < 9; ++i) {
        const std::string room = "room-" + std::to_string(i);
        rooms.push_back({room, "1/4", room, 0, true, "Host", 1, 4, true, false, true, {}});
    }
    m.SetFound(rooms, "");
    CHECK(Names(m).size() == 7u);   // Section, List options, Page and 4 games
    CHECK(RowValue(m, "Page") == "1/3");
    // no Steam link: today's pages, no Section row, 5 games a page
    Menu n;
    n.Show(CoopTitleMenu::Options{});
    n.Open(Page::kJoin);
    CHECK(Names(n) == std::vector<std::string>{"Paste code and join", "Games near you", "Public games", "Type an address"});
    SelectRow(n, "Public games");
    n.Press(Input::kDecide);
    REQUIRE(n.page() == Page::kFind);
    CHECK(Index(n, "Section") < 0);
    n.SetFound(rooms, "");
    CHECK(Names(n).size() == 7u);   // List options, Page and 5 games
    CHECK(RowValue(n, "Page") == "1/2");
}

TEST_CASE("pause tab: the title's Browse games with the Steam link: Section All first, the cursor below it, friends' games marked") {
    Menu m;
    CoopTitleMenu::Options o;
    o.relay = "relay.example.net:27530";
    m.Show(o);
    m.SetTitle(true);
    Session s;
    s.steam_link = true;
    m.SetSession(s);
    m.Open(Page::kJoin);
    REQUIRE(m.page() == Page::kFind);
    CHECK(m.section() == Section::kAll);
    CHECK(Names(m) == std::vector<std::string>{"Section", "Looking for games...", "Enter a code or address"});
    CHECK(RowValue(m, "Section") == "All");
    CHECK(Selected(m) == "Enter a code or address");   // (where it opened before the Section row)
    Menu::Found saria{"Saria's game", "Steam", "S-01G00000ABCDE", 0, true, "Saria", 0, 0, true, false, false, {}};
    saria.steam = true;
    Menu::Found lan{"Mido's game", "1/4", "192.168.1.5", 0, true, "Mido", 1, 4, true, false, false};
    m.SetFound({saria, lan}, "");
    CHECK(m.view().rows[1].value == "Steam  Steam friend");
    CHECK(m.view().rows[2].value == "1/4  This network");
    SelectRow(m, "Section");
    m.Press(Input::kRight);
    CHECK(m.section() == Section::kFriends);
    CHECK(Selected(m) == "Section");
    CHECK(Names(m) == std::vector<std::string>{"Section", "Asking Steam...", "Enter a code or address"});
    m.SetFound({}, "Steam: Steam is not running");   // (Steam's why: said in Friends)
    CHECK(Names(m).at(1) == "Steam: Steam is not running");
    m.Press(Input::kLeft);
    CHECK(m.section() == Section::kAll);
    m.Press(Input::kLeft);
    CHECK(m.section() == Section::kPublic);
    CHECK(m.BackLeaves());
    // the title's code page has no Steam friends row any more (the Section row is its way in)
    m.SetSession(s);
    SelectRow(m, "Enter a code or address");
    m.Press(Input::kDecide);
    CHECK(Index(m, "Friends") < 0);
    CHECK(Index(m, "Steam friends") < 0);
    // without the link: no Section row, All
    Menu n;
    n.Show(o);
    n.SetTitle(true);
    n.Open(Page::kJoin);
    CHECK(Index(n, "Section") < 0);
    CHECK(n.section() == Section::kAll);
}

TEST_CASE("pause tab: Friends: a friend's public game joins at once with its room's public password, a private one asks it") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    Session s;
    s.steam_link = true;
    m.SetSession(s);
    m.Open(Page::kJoin);
    SelectRow(m, "Friends");
    m.Press(Input::kDecide);
    REQUIRE(m.find_steam());
    Menu::Found saria{"Saria's game", "Steam", "S-01G00000ABCDE", 0, true, "Saria", 0, 0, true, true, false, {}};
    saria.steam = true;
    saria.steam_room = "forest-4821";
    Menu::Found odd = saria;   // (a room that is no room name: the password asked)
    odd.name = "Mido's game";
    odd.join = "S-01G00000ABCDF";
    odd.steam_room = "x";
    m.SetFound({saria, odd}, "");
    SelectRow(m, "Saria's game");
    m.Press(Input::kDecide);
    const auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kJoin);
    CHECK(r->text == "S-01G00000ABCDE " + coop::protocol::public_join_password("forest-4821"));
    CHECK_FALSE(CoopTitleMenu::BareJoinName(r->text).has_value());   // (fix-steam-code-tab-join-0151: the Steam join)
    m.Open(Page::kJoin);
    SelectRow(m, "Friends");
    m.Press(Input::kDecide);
    m.SetFound({saria, odd}, "");
    SelectRow(m, "Mido's game");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kAddress);
    CHECK(Selected(m) == "Password");
    CHECK_FALSE(m.TakeRequest().has_value());
}

// fix-steam-password-paste-0151: the host's copied Steam line ("S-<code> <password>") pasted into a Steam friend's
// game's Password row: its password is taken (it was refused for its space), and a Ctrl+V on the row before it is
// opened goes into the password, not in place of the Steam code.
TEST_CASE("pause tab: Friends: the host's copied Steam line pastes into a private game's Password") {
    const auto pick = [](Menu& m) {
        m.Show(CoopTitleMenu::Options{});
        Session s;
        s.steam_link = true;
        m.SetSession(s);
        m.Open(Page::kJoin);
        SelectRow(m, "Friends");
        m.Press(Input::kDecide);
        Menu::Found mido{"Mido's game", "Steam", "S-01G00000ABCDF", 0, true, "Mido", 0, 0, true, false, false, {}};   // (private)
        mido.steam = true;
        m.SetFound({mido}, "");
        SelectRow(m, "Mido's game");
        m.Press(Input::kDecide);
        REQUIRE(Selected(m) == "Password");
        REQUIRE(m.join_ip() == "S-01G00000ABCDF");
    };
    // Ctrl+V on the Password row (not opened): the copied line, with the newline a chat copy brings
    Menu a;
    pick(a);
    CHECK_FALSE(a.typing());
    a.Press(Input::kPaste);
    const auto r = a.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kPaste);
    CHECK(a.Paste("S-01G00000ABCDF Forest7\r\n"));
    CHECK_FALSE(a.typing());
    CHECK(a.join_ip() == "S-01G00000ABCDF");
    CHECK(a.join_text() == "S-01G00000ABCDF Forest7");
    // fix-steam-code-tab-join-0151: the Friends row's Join line goes to the Steam join, never "S-<code>@relay"
    CHECK_FALSE(CoopTitleMenu::BareJoinName(a.join_text()).has_value());
    // the password alone, Ctrl+V on the row: into the password, the Steam code above it stays
    SelectRow(a, "Password");
    a.Press(Input::kPaste);
    REQUIRE(a.TakeRequest().has_value());
    CHECK(a.Paste("Forest6\n"));
    CHECK(a.join_ip() == "S-01G00000ABCDF");
    CHECK(a.join_text() == "S-01G00000ABCDF Forest6");
    // typing in the field, then Ctrl+V: the same line, spaces around it
    Menu b;
    pick(b);
    b.Press(Input::kDecide);
    REQUIRE(b.typing());
    b.Press(Input::kPaste);
    CHECK(b.Paste("  S-01G00000ABCDF Forest8 \n"));
    CHECK_FALSE(b.typing());
    CHECK(b.view().help.find("no spaces") == std::string::npos);
    CHECK(b.join_text() == "S-01G00000ABCDF Forest8");
    // the password alone still pastes as it is
    SelectRow(b, "Password");
    b.Press(Input::kDecide);
    CHECK(b.Paste("Forest9\n"));
    CHECK(b.join_text() == "S-01G00000ABCDF Forest9");
    // a line for another game: its address with its password, as Type a room or address takes it
    SelectRow(b, "Password");
    b.Press(Input::kDecide);
    CHECK(b.Paste("kokiri@relay.example.net Deku4"));
    CHECK(b.join_ip() == "kokiri@relay.example.net");
    CHECK(b.join_text() == "kokiri@relay.example.net Deku4");
    // two words that name no game: no join line, refused as a password as before; the Steam code above stays
    Menu c;
    pick(c);
    c.Press(Input::kDecide);
    REQUIRE(c.typing());
    CHECK(c.Paste("hello world"));
    CHECK(c.join_ip() == "S-01G00000ABCDF");
    CHECK(c.view().help.find("no spaces") != std::string::npos);
    CHECK(c.join_text() == "S-01G00000ABCDF");
}

TEST_CASE("pause tab: hosting with the Steam link: the Steam code row comes first and copies the Steam code") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kHost);
    Session s = Hosting(1);
    s.steam_state = 1;
    m.SetSession(s);
    REQUIRE(Index(m, "Steam code") >= 0);
    CHECK(m.view().rows[static_cast<std::size_t>(Index(m, "Steam code"))].value == "Starting...");
    CHECK(Index(m, "Steam code") < Index(m, "Copy invite code"));
    s.steam_state = 2;
    s.steam_code = "S-01G00000ABCDE";
    m.SetSession(s);
    SelectRow(m, "Steam code");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kCopySteam);
    // the Code row keeps the other code (friends without Steam)
    CHECK(m.view().rows[static_cast<std::size_t>(Index(m, "Copy invite code"))].value == "ABCDE-FGHJK");
    s.steam_state = 0;   // (no Steam link: no row)
    s.steam_code.clear();
    m.SetSession(s);
    CHECK(Index(m, "Steam code") < 0);
}


// design-lobby-sections-0144 phase 2: Who can join's third value, Steam friends only, only with the Steam link.
TEST_CASE("pause tab: Who can join: Steam friends only is a third value only with the Steam link, round both ways") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kHost);
    SelectRow(m, "Who can join");
    m.Press(Input::kRight);   // (no link: two values, as before)
    CHECK(SelectedValue(m) == "Anyone (public list)");
    m.Press(Input::kRight);
    CHECK(SelectedValue(m) == "Friends with the code");
    CHECK_FALSE(m.options().friends_only);
    Session s;
    s.steam_link = true;
    m.SetSession(s);
    (void)m.TakeRequest();
    SelectRow(m, "Who can join");
    m.Press(Input::kRight);
    CHECK(SelectedValue(m) == "Steam friends only");
    CHECK(m.options().friends_only);
    CHECK_FALSE(m.options().public_game);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);   // (remembered: coop-options.ini friends_only)
    CHECK(m.view().help == "Only your Steam friends see this game and can join. Steam must be open.");
    CHECK(Index(m, "Room name") < 0);   // (no new row: the 7-row cap)
    m.Press(Input::kRight);
    CHECK(SelectedValue(m) == "Anyone (public list)");
    CHECK(m.options().public_game);
    CHECK_FALSE(m.options().friends_only);
    m.Press(Input::kDecide);   // (A: one step right, round)
    CHECK(SelectedValue(m) == "Friends with the code");
    m.Press(Input::kLeft);
    CHECK(SelectedValue(m) == "Anyone (public list)");
    m.Press(Input::kLeft);
    CHECK(SelectedValue(m) == "Steam friends only");
    CHECK(RowValue(m, "Who can join") == "Steam friends only");
    // A saved friends_only without the link (Steam turned off) shows today's two values
    m.SetSession(Session{});
    CHECK(RowValue(m, "Who can join") == "Friends with the code");
}

TEST_CASE("pause tab: hosting Steam friends only: the Steam code and password, no invite code, address or answer code rows") {
    Menu m;
    CoopTitleMenu::Options o;
    o.friends_only = true;
    m.Show(o);
    Session s = Hosting(1, "");
    s.steam_link = true;
    s.friends_only = true;
    s.no_code = true;   // (no invite round: HosCoopStatus::no_invite)
    s.steam_state = 2;
    s.steam_code = "S-01G00000ABCDE";
    s.password = "pw-steam";
    m.SetSession(s);
    m.Open(Page::kYourGame);
    CHECK(Index(m, "Steam code") >= 0);
    CHECK(Index(m, "Copy invite code") < 0);
    CHECK(RowValue(m, "Who can join") == "Steam friends");
    m.Open(Page::kInvite);
    CHECK(Index(m, "Steam code") >= 0);
    CHECK(Index(m, "Copy invite code") < 0);
    CHECK(Index(m, "Copy network address") < 0);
    m.Open(Page::kConnection);
    CHECK(Index(m, "Copy address: network") < 0);
    CHECK(Index(m, "Paste answer code") < 0);
    m.Open(Page::kWhoCanJoin);
    CHECK(RowValue(m, "Who can join") == "Steam friends only");
    CHECK(Index(m, "Join password") >= 0);   // (still asked: owner question 2)
    SelectRow(m, "Who can join");
    m.Press(Input::kRight);   // (changed while hosting: the next Host's)
    CHECK(m.view().help.find("next Host") != std::string::npos);
}

TEST_CASE("pause tab: the title's Host with the Steam link: Who can join is a plain choice of three, and hosting friends only shows the Steam code") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetTitle(true);
    Session s;
    s.steam_link = true;
    m.SetSession(s);
    m.Open(Page::kHost);
    SelectRow(m, "Who can join");
    CHECK(SelectedValue(m) == "Private");
    CHECK(m.view().rows[0].cell == -1);   // (no two-cell toggle with three values)
    m.Press(Input::kRight);
    (void)m.TakeRequest();
    CHECK(SelectedValue(m) == "Steam friends only");
    CHECK(Names(m) == std::vector<std::string>{"Who can join", "Players", "Approve joins", "Level", "Scale with players", "Heroes vs Villains", "Trial of Courage", "Start hosting"});
    m.Press(Input::kRight);
    (void)m.TakeRequest();
    CHECK(SelectedValue(m) == "Public");
    CHECK(Index(m, "Room name") >= 0);
    m.Press(Input::kLeft);
    (void)m.TakeRequest();
    Session h = Hosting(1, "");
    h.steam_link = true;
    h.friends_only = true;
    h.no_code = true;
    h.steam_state = 2;
    h.steam_code = "S-01G00000ABCDE";
    h.password = "pw-steam";
    m.SetSession(h);
    CHECK(Index(m, "Steam code") >= 0);
    CHECK(Index(m, "Password") >= 0);
    CHECK(Index(m, "Code") < 0);
    CHECK(Index(m, "Same network") < 0);
    CHECK(Index(m, "Paste answer code") < 0);
    CHECK(Index(m, "Stop hosting") >= 0);
}

TEST_CASE("pause tab: custom models: the Model row, its Restart and Show others' custom models (design-custom-models-0145)") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kMain);
    CHECK_FALSE(Has(m, "Model"));
    m.Open(Page::kSetYou);
    CHECK_FALSE(Has(m, "Model"));   // (no model installed: no row, the menu as before)
    m.SetModels({"SSLink", "Kid2"}, "sslink");
    m.Open(Page::kMain);
    CHECK_FALSE(Has(m, "Model"));   // (A293: the - menu's first page has five buttons)
    m.Open(Page::kSetYou);
    REQUIRE(Has(m, "Model"));
    SelectRow(m, "Model");
    CHECK(SelectedValue(m) == "SSLink");   // (the one worn, as the pack names it)
    CHECK_FALSE(Has(m, "Restart to wear it"));
    m.Press(Input::kRight);
    CHECK(SelectedValue(m) == "Kid2");
    auto r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kModel);
    CHECK(r->text == "Kid2");
    CHECK(Has(m, "Restart to wear it"));
    m.Press(Input::kRight);
    CHECK(SelectedValue(m) == "Link");
    CHECK(m.TakeRequest()->text.empty());
    m.Press(Input::kLeft);
    m.Press(Input::kLeft);
    CHECK(SelectedValue(m) == "SSLink");
    CHECK(m.TakeRequest()->text == "SSLink");
    CHECK_FALSE(Has(m, "Restart to wear it"));   // (back to the one worn: nothing to restart for)
    m.Press(Input::kDecide);
    CHECK(SelectedValue(m) == "Kid2");
    m.TakeRequest();
    SelectRow(m, "Restart to wear it");
    m.Press(Input::kDecide);   // (once: armed only)
    CHECK_FALSE(m.TakeRequest());
    CHECK(SelectedValue(m) == "Press again");
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r);
    CHECK(r->kind == Request::Kind::kRestart);

    m.Open(Page::kSetYou);
    REQUIRE(Has(m, "Show others' custom models"));
    CHECK(m.options().others_models);   // (on by default)
    SelectRow(m, "Show others' custom models");
    m.Press(Input::kDecide);
    CHECK_FALSE(m.options().others_models);
    CHECK(m.TakeRequest()->kind == Request::Kind::kSave);

    Menu none;
    none.Show(CoopTitleMenu::Options{});
    none.SetModels({"SSLink"}, "Gone");   // (a model no longer in the pack: worn as Link)
    none.Open(Page::kSetYou);
    SelectRow(none, "Model");
    CHECK(SelectedValue(none) == "Link");
    Menu title;   // (the title's own rows open Settings, never the first page)
    title.Show(CoopTitleMenu::Options{});
    title.SetTitle(true);
    title.SetModels({"SSLink"}, "");
    title.Open(Page::kMain);
    CHECK_FALSE(Has(title, "Model"));
    title.Open(Page::kSetYou);
    CHECK(Has(title, "Model"));
    CHECK(Has(none, "Show others' custom models"));
    Menu bare;
    bare.Show(CoopTitleMenu::Options{});
    bare.Open(Page::kSetYou);
    CHECK_FALSE(Has(bare, "Show others' custom models"));
}

// fix-host-page-trial-row-0144 (owner 12-20: "Trial of courage should be there"): the title's Host page has the
// Trial of Courage row beside Heroes vs Villains, before hosting and while hosting; Back comes back to the Host page.
TEST_CASE("pause tab: the title's Host page has Trial of Courage beside Heroes vs Villains, and Back returns there") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetTitle(true);
    m.SetSession(TrialShown(Session{}));
    m.Open(Page::kHost);
    REQUIRE(Index(m, "Trial of Courage") == Index(m, "Heroes vs Villains") + 1);
    CHECK(RowNamed(m.view(), "Trial of Courage")->value == "Off");
    SelectRow(m, "Trial of Courage");
    CHECK(m.view().help.find("Waves of enemies") != std::string::npos);
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kTrial);
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kHost);
    CHECK(Selected(m) == "Trial of Courage");
    m.Open(Page::kTrial);   // (a page word: back through the Host page it came from)
    CHECK(m.page() == Page::kTrial);
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kHost);

    m.SetSession(TrialShown(Hosting(2)));   // (once hosting: after Heroes vs Villains, before Stop hosting)
    REQUIRE(Index(m, "Trial of Courage") >= 0);
    CHECK(Index(m, "Trial of Courage") == Index(m, "Heroes vs Villains") + 1);
    CHECK(Index(m, "Stop hosting") == Index(m, "Trial of Courage") + 1);
    SelectRow(m, "Trial of Courage");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kTrial);
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kHost);

    Menu g;   // (Game modes keeps its own Back)
    g.Show(CoopTitleMenu::Options{});
    g.SetSession(TrialShown(Session{}));
    g.Open(Page::kGameModes);
    SelectRow(g, "Trial of Courage");
    g.Press(Input::kDecide);
    CHECK(g.page() == Page::kTrial);
    g.Press(Input::kBack);
    CHECK(g.page() == Page::kGameModes);

    Menu off;   // (LICHII_COOP_TRIAL=0: no row on the Host page either)
    off.Show(CoopTitleMenu::Options{});
    off.SetTitle(true);
    off.SetSession(TrialHidden(Session{}));
    off.Open(Page::kHost);
    CHECK(Index(off, "Trial of Courage") < 0);
    off.SetSession(TrialHidden(Hosting(2)));
    CHECK(Index(off, "Trial of Courage") < 0);
}

// steam-opt-in-0151 (owner 12-20): asked once before anything of Steam can start; no answer and No keep it all off.
TEST_CASE("pause tab: Use Steam: asked before Join a game, B is No, No keeps every Steam row off, Settings turns it on") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    Session s;
    s.steam_here = true;   // (the kit has the Steam link; not asked yet, so steam_link stays off)
    m.SetSession(s);
    m.Open(Page::kJoin);
    REQUIRE(m.page() == Page::kQuestion);
    CHECK(Names(m) == std::vector<std::string>{"Use Steam?", "Links players and finds friends' games.", "Your Steam friends can see you play.", "No", "Yes"});
    CHECK(Selected(m) == "No");
    CHECK_FALSE(m.TakeRequest().has_value());   // (nothing kept, nothing started before the answer)
    m.Press(Input::kBack);   // (B: No)
    CHECK(m.page() == Page::kJoin);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kSteam);
    CHECK(r->text == "off");
    CHECK(m.options().steam == 2);
    CHECK(Index(m, "Friends") < 0);   // (No: no Friends section)
    m.Open(Page::kHost);
    CHECK(m.page() == Page::kHost);   // (asked once)
    m.Open(Page::kSettings);
    REQUIRE(Index(m, "Use Steam") >= 0);
    CHECK(m.view().rows.size() <= 7u);
    SelectRow(m, "Use Steam");
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kSteam);
    CHECK(r->text == "on");
    CHECK(m.options().steam == 1);
    s.steam_link = true;   // (the module: the Steam link may run now)
    m.SetSession(s);
    m.Open(Page::kJoin);
    CHECK(Index(m, "Friends") >= 0);
    m.Open(Page::kSettings);
    SelectRow(m, "Use Steam");
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->text == "off");
    CHECK(m.options().steam == 2);
}

TEST_CASE("pause tab: Use Steam: Yes before Host a game goes on to it, no Steam link in the kit: never asked, no row") {
    {
        Menu m;
        m.Show(CoopTitleMenu::Options{});
        Session s;
        s.steam_here = true;
        m.SetSession(s);
        m.Open(Page::kHost);
        REQUIRE(m.page() == Page::kQuestion);
        SelectRow(m, "Yes");
        m.Press(Input::kDecide);
        CHECK(m.page() == Page::kHost);
        const auto r = m.TakeRequest();
        REQUIRE(r.has_value());
        CHECK(r->kind == Request::Kind::kSteam);
        CHECK(r->text == "on");
        CHECK(m.options().steam == 1);
    }
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kJoin);
    CHECK(m.page() == Page::kJoin);
    CHECK_FALSE(m.AskSteam("S-01G00000ABCDE"));
    m.Open(Page::kSettings);
    CHECK(Index(m, "Use Steam") < 0);
    m.SetSkipTitle(true);
    CHECK(Names(m)[0] == CoopPauseMenu::kSkipTitleNotes[1]);
}

TEST_CASE("pause tab: Use Steam: a Steam code join with Steam off asks, Yes joins it, No stays") {
    CoopTitleMenu::Options off;
    off.steam = 2;
    for (const bool yes : {true, false}) {
        CAPTURE(yes);
        Menu m;
        m.Show(off);
        Session s;
        s.steam_here = true;
        m.SetSession(s);
        m.Open(Page::kJoin);
        CHECK(m.page() == Page::kJoin);   // (answered before: not asked on the way in)
        REQUIRE(m.AskSteam("S-01G00000ABCDE"));
        REQUIRE(m.page() == Page::kQuestion);
        SelectRow(m, yes ? "Yes" : "No");
        m.Press(Input::kDecide);
        CHECK(m.page() == Page::kJoin);
        const auto r = m.TakeRequest();
        REQUIRE(r.has_value());
        CHECK(r->kind == Request::Kind::kSteam);
        CHECK(r->text == (yes ? std::string("on\nS-01G00000ABCDE") : std::string("off")));
    }
}

// fix-steam-code-tab-join-0151: a friend's Steam code pasted on Type a room or address (alone, or the host's copied
// "S-<code> <password>" line) is a join line: taken whole, and its Join is the Steam join, no bare room name.
TEST_CASE("pause tab: a pasted Steam code joins by Steam, never as a room on the relay") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.Open(Page::kAddress);
    SelectRow(m, "Type a room or address");
    m.Press(Input::kDecide);
    m.Paste("S-031G002RERX1F");
    CHECK_FALSE(m.typing());
    CHECK(m.join_ip() == "S-031G002RERX1F");
    CHECK(m.join_text() == "S-031G002RERX1F");
    CHECK_FALSE(CoopTitleMenu::BareJoinName(m.join_text()).has_value());
    Menu p;
    p.Show(CoopTitleMenu::Options{});
    p.Open(Page::kAddress);
    SelectRow(p, "Type a room or address");
    p.Press(Input::kDecide);
    p.Paste("S-031G002RERX1F Forest7\r\n");
    CHECK_FALSE(p.typing());
    CHECK(p.join_ip() == "S-031G002RERX1F");
    CHECK(p.join_text() == "S-031G002RERX1F Forest7");
    CHECK_FALSE(CoopTitleMenu::BareJoinName(p.join_text()).has_value());
}

TEST_CASE("rehost-newer-save p2: the host's row Newer save on this PC: Take / Keep, only while one waits") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    Session s = Hosting(2);
    m.SetSession(s);
    m.Open(Page::kYourGame);
    const auto without = Names(m);
    CHECK(RowNamed(m.view(), "Newer save on this PC") == nullptr);
    s.newer_save = "12ab34cd";
    s.newer_save_help = "Saved 2 hours after the one you loaded.";
    m.SetSession(s);
    CHECK(Names(m).front() == "Newer save on this PC");
    CHECK(m.view().rows.size() <= 7u);
    const auto row = RowNamed(m.view(), "Newer save on this PC");
    REQUIRE(row != nullptr);
    CHECK(Fits(*row));
    CHECK(row->value == "Take");
    SelectRow(m, "Newer save on this PC");
    m.Press(Input::kRight);
    CHECK_FALSE(m.TakeRequest().has_value());   // (choosing is not answering)
    CHECK(RowNamed(m.view(), "Newer save on this PC")->value == "Keep");
    m.Press(Input::kDecide);
    auto r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kNewerSave);
    CHECK(r->text == "keep 12ab34cd");
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->text == "take 12ab34cd");
    // Phase 3: on a guest's PC. The row has its name.
    s.newer_save_from = "Zelda";
    m.SetSession(s);
    CHECK(Names(m).front() == "Newer save: Zelda");
    CHECK(RowNamed(m.view(), "Newer save on this PC") == nullptr);
    s.newer_save_from = "WWWWWWWWWWWWWWWW";   // (the longest)
    m.SetSession(s);
    CHECK(Fits(m.view().rows.front()));
    s.newer_save_from.clear();
    m.SetSession(s);
    // Phase 4: Keep answered before: no row here, one on Shared items that brings it back (a host's only).
    const auto shared = [&](const Session& now) {
        m.SetSession(now);
        m.Open(Page::kSharedItems);
        return RowNamed(m.view(), "Newer save turned down");
    };
    CHECK(shared(s) == nullptr);
    s.newer_save_down = true;
    const auto down = shared(s);
    REQUIRE(down != nullptr);
    CHECK(Fits(*down));
    SelectRow(m, "Newer save turned down");
    m.Press(Input::kDecide);
    r = m.TakeRequest();
    REQUIRE(r.has_value());
    CHECK(r->kind == Request::Kind::kNewerSave);
    CHECK(r->text == "ask");
    s.newer_save_down = false;
    CHECK(shared(s) == nullptr);
    m.Open(Page::kYourGame);
    // Someone asks to join: that row first, this one after it is answered.
    s.asking = {"Saria"};
    m.SetSession(s);
    CHECK(Names(m).front() == "Saria asks to join");
    CHECK(RowNamed(m.view(), "Newer save on this PC") == nullptr);
    s.asking.clear();
    s.newer_save.clear();
    m.SetSession(s);
    CHECK(Names(m) == without);
    // The first player on a server that runs elsewhere hosts too: the same rows (and none in a game without a host).
    Session there;
    there.state = State::kJoined;
    there.host_now = true;
    there.newer_save = "12ab34cd";
    m.SetSession(there);
    CHECK(RowNamed(m.view(), "Newer save on this PC") != nullptr);
    CHECK(m.view().rows.size() <= 7u);
    there.newer_save_down = true;
    CHECK(shared(there) != nullptr);
    there.host_now = false;
    there.no_host = true;
    CHECK(shared(there) == nullptr);
    m.Open(Page::kYourGame);
    CHECK(RowNamed(m.view(), "Newer save on this PC") == nullptr);
}

// ---- design-ingame-bug-report-0153: Report a problem ----

namespace {
Menu::ReportState ReportHere() {
    Menu::ReportState s;
    s.here = true;
    return s;
}
}  // namespace

TEST_CASE("pause menu: report: the row is Settings' last, never the first page's, none without the module's word") {
    for (const bool title : {false, true}) {
        for (const bool in_game : {false, true}) {
            for (const bool models : {false, true}) {
                INFO(title, in_game, models);
                Menu m;
                m.Show(CoopTitleMenu::Options{});
                m.SetTitle(title);
                Session s = in_game ? Hosting(2) : Session{};
                s.trial.shown = true;
                m.SetSession(s);
                if (models) m.SetModels({"zelda"}, "zelda");
                m.Open(Page::kMain);
                const auto first = Names(m);
                m.SetReport(ReportHere());
                CHECK(Names(m) == first);   // (it took the - menu's fifth button, Settings' own)
                m.SetReport({});
                m.Open(Page::kSettings);
                CHECK_FALSE(Has(m, "Report a problem"));
                SelectRow(m, "Game");
                m.SetReport(ReportHere());
                CHECK(Selected(m) == "Game");   // (the row came: the cursor stays on its own)
                CHECK(Has(m, "Report a problem") == !title);   // (the title's own rows: as before, the key only)
                if (!title) CHECK(Names(m).back() == "Report a problem");
                m.Open(Page::kReport);   // (the key opens it everywhere)
                CHECK(m.page() == Page::kReport);
            }
        }
    }
}

TEST_CASE("pause menu: report: picked and typed, sent, cancelled") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetReport(ReportHere());
    m.Open(Page::kSettings);
    SelectRow(m, "Report a problem");
    m.Press(Input::kDecide);
    CHECK(m.page() == Page::kReport);
    CHECK(m.TakeRequest()->kind == Request::Kind::kReportOpen);
    CHECK(Names(m) == std::vector<std::string>{"About", "What happened?", "Picture", "What is sent", "Send", "Cancel"});
    for (std::size_t i = 0; i < m.view().rows.size(); ++i) {
        m.Select(i);
        CHECK_FALSE(m.view().help.empty());
    }
    // nothing said yet: Send is dim and says what is missing
    SelectRow(m, "Send");
    CHECK(m.view().rows[4].fixed);
    m.Press(Input::kDecide);
    CHECK_FALSE(m.TakeRequest());
    CHECK(m.view().help.find("Pick what it is about") != std::string::npos);
    // no picture: its row is dim and names the key
    SelectRow(m, "Picture");
    CHECK(SelectedValue(m) == "None");
    CHECK(m.view().rows[2].fixed);
    CHECK(m.view().help.find("F7") != std::string::npos);
    // About: round both ways
    SelectRow(m, "About");
    m.Press(Input::kLeft);
    CHECK(SelectedValue(m) == "Other");
    m.Press(Input::kRight);
    CHECK(SelectedValue(m) == "Enemy");
    CHECK_FALSE(m.view().rows[4].fixed);   // (that alone is enough)
    // the words: 500 characters, kept when Esc ends the typing, the row's value never wider than its cell
    SelectRow(m, "What happened?");
    m.Press(Input::kDecide);
    REQUIRE(m.typing());
    CHECK(m.Field() == "");
    m.SetTyped(std::vector<std::uint32_t>(600, 0xE9));
    CHECK(CoopTitleMenu::CodePoints(m.report_draft().text) == 500);
    CHECK(SelectedValue(m).size() <= 30u);
    CHECK(m.Field() == m.report_draft().text);
    m.Press(Input::kBack);
    CHECK_FALSE(m.typing());
    CHECK(CoopTitleMenu::CodePoints(m.report_draft().text) == 500);
    m.Press(Input::kDecide);
    m.SetTyped({'a'});
    m.Press(Input::kPaste);   // (Ctrl+V: the clipboard asked for, then what it held)
    CHECK(m.TakeRequest()->kind == Request::Kind::kPaste);
    m.Paste("the door\nshut");
    m.Press(Input::kDecide);
    CHECK(m.report_draft().text == "athe door shut");
    // a session that comes or goes keeps the page and the draft
    m.SetSession(Joined());
    m.SetSession(Session{});
    CHECK(m.page() == Page::kReport);
    // the picture's switch
    Menu::ReportState s = ReportHere();
    s.picture = Menu::ReportState::Picture::kReady;
    s.taken_s = 20;
    m.SetReport(s);
    SelectRow(m, "Picture");
    CHECK(SelectedValue(m) == "On, 20 s ago");
    m.Press(Input::kRight);
    CHECK(SelectedValue(m) == "Off");
    CHECK_FALSE(m.report_draft().picture);
    // Send; while it goes the row is dim and says so (its end: the next test)
    SelectRow(m, "Send");
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->kind == Request::Kind::kReportSend);
    s.sending = true;
    s.said = s.brief = "Sending...";
    m.SetReport(s);
    CHECK(m.view().rows[4].fixed);
    CHECK(SelectedValue(m) == "Sending...");
    CHECK(m.view().help == "Sending...");
    // Cancel: the draft goes, Settings again on the row
    SelectRow(m, "Cancel");
    m.Press(Input::kDecide);
    const auto r = m.TakeRequest();
    CHECK(r->kind == Request::Kind::kReportCancel);
    CHECK(r->text.empty());
    CHECK(m.page() == Page::kSettings);
    CHECK(Selected(m) == "Report a problem");
    CHECK(m.report_draft().kind == -1);
    CHECK(m.report_draft().text.empty());
    CHECK(m.report_draft().picture);
}

TEST_CASE("pause menu: report: beside another player's report, or on its own") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetSession(Joined());
    m.SetReport(ReportHere());
    m.Open(Page::kSettings);
    SelectRow(m, "Report a problem");
    CHECK(SelectedValue(m).empty());
    Menu::ReportState s = ReportHere();
    s.with = "None";   // (a player's own name, never looked up)
    m.SetReport(s);
    CHECK(Selected(m) == "Add your report");   // (the row's own name says it)
    CHECK(m.view().help.rfind("None sent a problem report.", 0) == 0);
    m.Press(Input::kDecide);
    CHECK(Names(m) == std::vector<std::string>{"About", "Together with", "What happened?", "Picture", "What is sent", "Send",
                                               "Cancel"});
    SelectRow(m, "Together with");
    CHECK(SelectedValue(m) == "None");
    CHECK(m.view().rows[1].own_value);
    CHECK_FALSE(m.view().help.empty());
    CHECK(m.report_draft().with);
    SelectRow(m, "About");
    m.Press(Input::kRight);
    SelectRow(m, "Send");
    CHECK(m.view().help.find("are told") == std::string::npos);   // (they were told of the first one)
    SelectRow(m, "Together with");
    m.Press(Input::kRight);
    CHECK(SelectedValue(m) == "Nobody");
    CHECK_FALSE(m.report_draft().with);
    SelectRow(m, "Send");
    CHECK(m.view().help.find("are told") != std::string::npos);
    m.SetReport(ReportHere());   // (done with: the row goes, the cursor stays on its own)
    CHECK(Selected(m) == "Send");
    CHECK(Names(m).size() == 6u);
    m.SetSession(Session{});
    CHECK(m.view().help.find("are told") == std::string::npos);   // (alone: nobody is told)
    m.ClearReport();
    CHECK(m.report_draft().with);
}

TEST_CASE("pause menu: report: how a Send ended is on the page: the row's cell and the help, for every answer") {
    using CoopPlayerReport::State;
    using CoopPlayerReport::Status;
    for (const Status& status : {Status{State::kSent, 4}, Status{State::kOffline, 0}, Status{State::kKept, 0},
                                 Status{State::kDev, 0}, Status{State::kLimit, 0}, Status{State::kHeld, 0},
                                 Status{State::kTooSoon, 2}, Status{State::kHourFull, 9}, Status{State::kFailed, 0}}) {
        const std::string said = CoopPlayerReport::Said(status);
        INFO(said);
        Menu m;
        m.Show(CoopTitleMenu::Options{});
        m.SetReport(ReportHere());
        m.Open(Page::kReport);
        SelectRow(m, "About");
        m.Press(Input::kRight);
        SelectRow(m, "Send");
        m.Press(Input::kDecide);
        const bool refused = CoopPlayerReport::Refused(status);
        if (!refused) m.ClearReport();   // (written: the draft is done with)
        Menu::ReportState s = ReportHere();
        s.sending = true;
        s.said = s.brief = "Sending...";
        m.SetReport(s);
        SelectRow(m, "What is sent");   // (the player moved on meanwhile: seen there too, until the next press)
        s.sending = false;
        s.said = said;
        s.brief = CoopPlayerReport::Brief(status);
        s.refused = refused;
        m.SetReport(s);
        CHECK(m.view().help == said);
        CHECK(CoopPauseTab::HelpText(said).find("...") == std::string::npos);   // (whole on the caption)
        m.Press(Input::kDown);
        CHECK(Selected(m) == "Send");
        CHECK(m.view().help == said);
        CHECK(SelectedValue(m) == s.brief);
        CHECK_FALSE(s.brief.empty());
        CHECK(m.view().rows[4].fixed == !refused);   // (refused: the draft is there to send again)
        if (!refused) {
            m.Press(Input::kDecide);   // (nothing picked: says what is missing, never the old answer)
            CHECK(m.view().help.find("Pick what it is about") != std::string::npos);
            SelectRow(m, "About");
            m.Press(Input::kRight);
            SelectRow(m, "Send");
            CHECK(SelectedValue(m).empty());   // (a new report)
            CHECK(m.view().help.find("Sends this report") == 0);
        }
    }
}

TEST_CASE("pause menu: report: opened by its key, Back and Cancel close the menu, and opened by its row they go back") {
    Menu m;
    m.Show(CoopTitleMenu::Options{});
    m.SetReport(ReportHere());
    m.Open(Page::kReport);
    CHECK(m.BackTaken());
    m.SetReportByKey(true);
    CHECK_FALSE(m.BackTaken());
    SelectRow(m, "What happened?");
    m.Press(Input::kDecide);
    CHECK(m.BackTaken());            // (the typing ends first)
    m.Char('x');
    CHECK(m.Press(Input::kBack));
    CHECK_FALSE(m.Press(Input::kBack));
    CHECK(m.page() == Page::kMain);
    CHECK(m.report_draft().text == "x");   // (the draft waits)
    m.Open(Page::kReport);
    CHECK(m.BackTaken());
    CHECK(m.Press(Input::kBack));
    CHECK(m.page() == Page::kSettings);   // (its row's page)
    m.Open(Page::kReport);
    m.SetReportByKey(true);
    SelectRow(m, "Cancel");
    (void)m.TakeRequest();
    m.Press(Input::kDecide);
    CHECK(m.TakeRequest()->text == "close");
}

TEST_CASE("the title's Trial page opened by its name comes through the Host page, B back to it (the launcher's request)") {
    Session s;
    s.state = State::kHosting;
    s.hosting = true;
    Menu m;
    m.SetTitle(true);
    m.Show(CoopTitleMenu::Options{});
    m.SetSession(s);
    m.Open(Page::kTrial);
    CHECK(m.page() == Page::kTrial);
    const auto names = Names(m);
    CHECK(std::find(names.begin(), names.end(), "Start run") != names.end());
    m.Press(Input::kBack);
    CHECK(m.page() == Page::kHost);
}
