// SPDX-License-Identifier: GPL-3.0-or-later
// What the Multiplayer tab works with (hookshot/src/coop_title_menu.h): the settings files, the Join field,
// Host and Join in plain words, the addresses for a home network or VPN, and the host's save loaded after a join.
#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <map>
#include <string>
#include <vector>
#include <variant>

#include "coop/protocol/join_password.hpp"
#include "coop_match_host.h"
#include "coop_start_env.h"
#include "coop_steam_link.h"
#include "coop_i18n.h"
#include "coop_title_menu.h"
#include "hos_coop_host.h"

using namespace CoopTitleMenu;

TEST_CASE("title menu: ini lines are read past comments, the last one wins") {
    const std::string t = "# color = red\r\nname = Saria\r\ncolor = blue  # mine\r\n; pvp = on\r\ncolor=green\r\n";
    CHECK(IniGet(t, "name") == "Saria");
    CHECK(IniGet(t, "color") == "green");
    CHECK_FALSE(IniGet(t, "pvp").has_value());
    CHECK_FALSE(IniGet(t, "nam").has_value());
    CHECK_FALSE(IniGet("names = x\n", "name").has_value());
    CHECK(IniGet("server = 1.2.3.4:27510\n", "server") == "1.2.3.4:27510");
}

TEST_CASE("title menu: a hand-saved coop.ini (UTF-8 mark, UTF-16) keeps its keys, written back once and without a mark") {
    // fix-coop-ini-bom-0152: Notepad's "UTF-8 with BOM" and "Unicode" saves.
    const std::string bom = "\xEF\xBB\xBF";
    CHECK(IniGet(bom + "name = Saria\r\nport = 1\r\n", "name") == "Saria");
    CHECK(IniSet(bom + "name = A\r\nport = 1\r\n", "name", "Saria", true) == "name = Saria\r\nport = 1\r\n");
    CHECK(IniSet(bom + "# comment\r\nname = A\r\n", "port", "2", true) == "# comment\r\nname = A\r\nport = 2\r\n");
    std::string utf16 = "\xFF\xFE";
    for (const char c : std::string("name = Saria\r\n")) {
        utf16 += c;
        utf16 += '\0';
    }
    CHECK(IniGet(utf16, "name") == "Saria");
    CHECK(IniSet(utf16, "name", "Navi", true) == "name = Navi\r\n");
    // a clean file reads and writes exactly as before
    CHECK(IniSet("name = A\nport = 1\n", "name", "B", true) == "name = B\nport = 1\n");
}

TEST_CASE("title menu: setting a key replaces its line, else uncomments it, else appends") {
    CHECK(IniSet("name = A\r\nport = 1\r\n", "name", "Saria", true) == "name = Saria\r\nport = 1\r\n");
    CHECK(IniSet("# Pick one:\n# color = blue\n", "color", "red", true) == "# Pick one:\ncolor = red\n");
    CHECK(IniSet("pvp = off\n", "LICHII_COOP_HUD", "0", false) == "pvp = off\nLICHII_COOP_HUD=0\n");
    CHECK(IniSet("", "name", "Saria", true) == "name = Saria\r\n");
    // a second active line is commented out, so the file says one thing
    CHECK(IniSet("a = 1\na = 2\n", "a", "3", true) == "a = 3\n# a = 2\n");
    // a longer key with the same start is another key
    CHECK(IniSet("LICHII_COOP_HUD_DIR=x\n", "LICHII_COOP_HUD", "0", false) == "LICHII_COOP_HUD_DIR=x\nLICHII_COOP_HUD=0\n");
}

TEST_CASE("title menu: unsetting comments the line out and leaves the rest") {
    CHECK(IniUnset("upnp = no\r\nx = 1\r\n", "upnp") == "# upnp = no\r\nx = 1\r\n");
    CHECK(IniUnset("x = 1\n", "upnp") == "x = 1\n");
}

TEST_CASE("title menu: names and join passwords as the server takes them") {
    CHECK(NameOk("Saria"));
    CHECK(NameOk("  Saria  "));
    CHECK(NameOk("abcdefghijklmnop"));
    CHECK_FALSE(NameOk("abcdefghijklmnopq"));
    CHECK_FALSE(NameOk(""));
    CHECK_FALSE(NameOk("   "));
    CHECK_FALSE(NameOk("a\tb"));
    CHECK(NameOk("\xC3\xA9\xC3\xA9"));   // two characters, four bytes
    CHECK(PasswordOk("ABCDEFGHJK"));
    CHECK_FALSE(PasswordOk("has space"));
    CHECK_FALSE(PasswordOk(""));
    CHECK_FALSE(PasswordOk(std::string(129, 'a')));
}

TEST_CASE("title menu: row 309: PvP is on without a pvp line, a line says on or off") {
    CHECK(Options::Read("", "").pvp);
    CHECK(Options::Read("", "# pvp = off\r\n").pvp);
    CHECK(Options::Read("", "pvp = on\r\n").pvp);
    CHECK_FALSE(Options::Read("", "pvp = off\r\n").pvp);
    CHECK(Options{}.pvp);
}

TEST_CASE("title menu: settings read from and written to the two files") {
    const std::string coop = "server = 1.2.3.4\r\nname = Saria\r\n";
    const std::string options = "# color = blue\r\npvp = off\r\nLICHII_COOP_PUPPET=1\r\n# LICHII_COOP_TUNICS=0\r\n";
    Options o = Options::Read(coop, options);
    CHECK(o.name == "Saria");
    CHECK(o.colour.empty());
    CHECK(o.tunics);
    CHECK(o.hud);
    CHECK(o.chat_key == "T");
    CHECK_FALSE(o.pvp);
    CHECK(o.upnp);
    CHECK(o.password.empty());

    o.name = "Malon";
    o.colour = "red";
    o.tunics = false;
    o.chat_key = "F2";
    o.pvp = true;
    o.upnp = false;
    o.password = "OURSECRET";
    o.cheats = true;
    std::string c2 = coop, o2 = options;
    o.Write(c2, o2);
    CHECK(c2 == "server = 1.2.3.4\r\nname = Malon\r\n");
    CHECK(IniGet(o2, "color") == "red");
    CHECK(IniGet(o2, "LICHII_COOP_TUNICS") == "0");
    CHECK(IniGet(o2, "LICHII_COOP_CHAT_KEY") == "F2");
    CHECK(IniGet(o2, "pvp") == "on");
    CHECK(IniGet(o2, "upnp") == "no");
    CHECK(IniGet(o2, "server_password") == "OURSECRET");
    CHECK(IniGet(o2, "LICHII_COOP_CHEATS") == "1");
    CHECK(IniGet(o2, "LICHII_COOP_PUPPET") == "1");   // what the menu does not edit stays
    CHECK(o2.find("# color = blue") == std::string::npos);   // the commented line became the setting

    const Options back = Options::Read(c2, o2);
    CHECK(back.name == "Malon");
    CHECK(back.colour == "red");
    CHECK_FALSE(back.tunics);
    CHECK(back.chat_key == "F2");
    CHECK(back.pvp);
    CHECK_FALSE(back.upnp);
    CHECK(back.password == "OURSECRET");
    CHECK(back.cheats);

    // back to the defaults: the lines are commented out again
    Options d;   // (as read from these files, then every setting set back)
    d.name = "Malon";
    d.colour_in_file = back.colour_in_file;
    d.Write(c2, o2);
    CHECK_FALSE(IniGet(o2, "color").has_value());
    CHECK_FALSE(IniGet(o2, "LICHII_COOP_TUNICS").has_value());
    CHECK_FALSE(IniGet(o2, "server_password").has_value());
    CHECK(IniGet(o2, "pvp") == "on");   // (row 309: PvP is on by default)
}

TEST_CASE("title menu: a made join password is kept with its room name until either changes") {
    Options o;
    o.relay_room = "Forest-Gang";
    const std::string room = PasswordRoom(o, false);
    CHECK(room == "forest-gang");
    // a file from before the two lines: nothing kept, so Host makes one; then the same name gets it again
    const std::string old = "# mine\r\nrelay_room = Forest-Gang\r\nserver_password =\r\n";
    CHECK(KeptPassword(old, room).empty());
    std::string text = KeepPassword(old, room, "ABCDEFGHJKLMNPQRSTUV");
    CHECK(text.rfind(old, 0) == 0);   // (the host's own lines as they were)
    CHECK(KeptPassword(text, room) == "ABCDEFGHJKLMNPQRSTUV");
    CHECK(KeptPassword(text, "FOREST-GANG") == "ABCDEFGHJKLMNPQRSTUV");   // (the relay's names have no case)
    CHECK(Options::Read("", text).password.empty());   // (never read as the host's own)
    // the menu's other rows saved: it stays
    Options base = Options::Read("", text), changed = base;
    changed.pvp = !base.pvp;
    std::string coop;
    changed.WriteChanges(base, coop, text);
    CHECK(KeptPassword(text, room) == "ABCDEFGHJKLMNPQRSTUV");
    // another room name: a new one, and the first room's is gone
    CHECK(KeptPassword(text, "lake-house").empty());
    text = KeepPassword(text, "lake-house", "WXYZ23456789ABCDEFGH");
    CHECK(KeptPassword(text, "lake-house") == "WXYZ23456789ABCDEFGH");
    CHECK(KeptPassword(text, room).empty());
    // changed while hosting: the new one is the kept one
    text = KeepPassword(text, "lake-house", "typed-by-host");
    CHECK(KeptPassword(text, "lake-house") == "typed-by-host");
    // none kept: the host's own password, a public game, Steam friends only, no room name, a bad one, no relay
    CHECK(PasswordRoom(o, true).empty());
    Options own = o;
    own.password = "my-own-one";
    CHECK(PasswordRoom(own, false).empty());
    Options open = o;
    open.public_game = true;
    CHECK(PasswordRoom(open, false).empty());
    CHECK(PasswordRoom(Options{}, false).empty());
    Options bad = o;
    bad.relay_room = "a b";
    CHECK(PasswordRoom(bad, false).empty());
    Options no_relay = o;
    no_relay.relay.clear();
    CHECK(PasswordRoom(no_relay, false).empty());
    CHECK(KeptPassword(text, "").empty());
    CHECK(KeepPassword(old, "", "ABCDEFGHJKLMNPQRSTUV") == old);
    // a kept line edited by hand into one no host may use: not used (Host makes a new one), never kept either
    CHECK(KeptPassword("kept_password = abc\nkept_password_room = forest-gang\n", room).empty());
    CHECK(KeptPassword("kept_password = squadala-public-game:forest-gang\nkept_password_room = forest-gang\n", room).empty());
    CHECK(KeepPassword(old, room, "abc") == old);
}

TEST_CASE("title menu: unknown values in the files read as the defaults") {
    const Options o = Options::Read("name = \r\n", "color = mauve\r\nLICHII_COOP_CHAT_KEY=k9\r\nserver_password = a b\r\n");
    CHECK(o.name == "Player");
    CHECK(o.colour == "mauve");   // (kept as written: the menu never deletes a colour line it did not change)
    CHECK(o.chat_key == "T");
    CHECK(o.password.empty());
    CHECK(Options::Read("", "color = Grey\r\n").colour == "Grey");   // (not one of the ten tunics: shown as written)
    CHECK(Options::Read("", "color = #ff8020\r\n").colour == "#ff8020");
    CHECK(Options::Read("", "color = Orange\r\n").colour == "orange");   // a tunic name: the row's value
    CHECK(Colours().size() == 11);   // none + the ten tunics
    CHECK(Options::Read("", "LICHII_COOP_CHAT_KEY=off\r\n").chat_key == "off");
}

TEST_CASE("title menu: the settings' variables for this run") {
    Options o;
    o.chat_key = "Y";
    o.hud = false;
    const auto env = o.Environment();
    bool hud = false, key = false;
    for (const auto& [k, v] : env) {
        hud |= k == "LICHII_COOP_HUD" && v == "0";
        key |= k == "LICHII_COOP_CHAT_KEY" && v == "Y";
    }
    CHECK(hud);
    CHECK(key);
}

TEST_CASE("title menu: coop.ini for joining") {
    const std::string t = CoopIniFor("server = old\r\nport = 27510\r\nname = A\r\n", "127.0.0.1:27512", "Saria", "PW");
    CHECK(IniGet(t, "server") == "127.0.0.1:27512");
    CHECK_FALSE(IniGet(t, "port").has_value());
    CHECK(IniGet(t, "name") == "Saria");
    CHECK(IniGet(t, "password") == "PW");
    CHECK_FALSE(IniGet(CoopIniFor(t, "x", "Saria", ""), "password").has_value());
}

TEST_CASE("title menu: the Join field is an invite code, an address or an error") {
    CodeResult none;
    CHECK(std::holds_alternative<std::string>(ReadJoin("   ", none)));
    const auto addr = ReadJoin(" 25.1.2.3:27510 ", none);
    REQUIRE(std::holds_alternative<JoinAddress>(addr));
    CHECK(std::get<JoinAddress>(addr).server == "25.1.2.3:27510");
    CHECK(std::holds_alternative<JoinAddress>(ReadJoin("myhost.example", none)));
    CHECK(std::holds_alternative<std::string>(ReadJoin("1.2.3.4:99999", none)));
    CHECK(std::holds_alternative<std::string>(ReadJoin("hello, there", none)));
    const auto with = ReadJoin("25.1.2.3 OURSECRET", none);
    REQUIRE(std::holds_alternative<JoinAddress>(with));
    CHECK(std::get<JoinAddress>(with).server == "25.1.2.3");
    CHECK(std::get<JoinAddress>(with).password == "OURSECRET");
    CHECK(std::get<JoinAddress>(addr).password.empty());
    CHECK(std::holds_alternative<std::string>(ReadJoin("25.1.2.3 two words", none)));

    CodeResult bad;
    bad.looks_like_code = true;
    bad.error = "a letter is wrong";
    CHECK(std::get<std::string>(ReadJoin("ABCDE-FGHJK", bad)) == "a letter is wrong");

    CodeResult good;
    good.looks_like_code = true;
    good.invite = JoinInvite{"203.0.113.5:27510", "PW"};
    const auto inv = ReadJoin("ABCDE", good);
    REQUIRE(std::holds_alternative<JoinInvite>(inv));
    CHECK(std::get<JoinInvite>(inv).host == "203.0.113.5:27510");
}

TEST_CASE("title menu: Host and Join in plain words, nothing about ports or passwords") {
    HostView solo;
    solo.host = true;
    solo.state = HOS_COOP_HOSTING;
    solo.invite = "ABCDE-FGHJK";
    solo.copied = true;
    solo.players = 1;
    // Hosting as it should: nothing. The Host page's rows say it (Code, Players, Room); the lines were the page's help
    // under them, the same words twice (the audit's item 16: "Code: Starting..." and "Starting...").
    auto s = PlainStatus(solo);
    CHECK(s.empty());
    solo.copied = false;
    solo.players = 3;
    CHECK(PlainStatus(solo).empty());
    solo.invite.clear();   // (the code still being made: the Code row says "Starting...")
    CHECK(PlainStatus(solo).empty());
    solo.invite_done = true;   // (none could be made: said, the row says "None")
    CHECK(PlainStatus(solo)[0] == "No code could be made: your internet connection blocks it.");
    solo.code_shown = true;   // (A293: the Code row shows the relay's room or code: friends join with that one)
    CHECK(PlainStatus(solo).empty());
    solo.code_shown = false;
    solo.invite_done = false;
    solo.problem = HOS_COOP_PROBLEM_UPNP_REFUSED;   // (what no row says stays)
    CHECK(PlainStatus(solo) == std::vector<std::string>{
                                "Your router may block friends: if so, turn on UPnP in its settings."});
    // UPnP error 718: UPnP is on, an old forward of the port is in the way, so not "turn on UPnP". No longer than the
    // refused line it stands in for (the page's lines fit it).
    const std::string refused_line = PlainStatus(solo)[0];
    solo.problem = HOS_COOP_PROBLEM_UPNP_PORT_TAKEN;
    CHECK(PlainStatus(solo) == std::vector<std::string>{
                                "Your router sends this port to another device: undo that there."});
    CHECK(PlainStatus(solo)[0].size() <= refused_line.size());
    solo.state = HOS_COOP_STARTING;
    solo.problem = HOS_COOP_PROBLEM_NONE;
    CHECK(PlainStatus(solo).empty());
    solo.state = HOS_COOP_HOSTING;
    solo.problem = HOS_COOP_PROBLEM_PORT_TAKEN;
    CHECK(PlainStatus(solo)[0] == "Another co-op window is already open on this PC.");
    solo.problem = HOS_COOP_PROBLEM_BAD_CODE;   // the host pasted an answer code that is not right
    solo.invite = "ABCDE-FGHJK";
    s = PlainStatus(solo);
    CHECK(s[0] == "That answer code didn't work: ask your friend to copy it again.");
    CHECK(s[2] == "ABCDE-FGHJK");   // (the invite code stays in sight)

    HostView j;
    j.state = HOS_COOP_CONNECTED;
    CHECK(PlainStatus(j)[0] == "Connected! Choose your file and play.");
    j.state = HOS_COOP_FAILED;
    j.problem = HOS_COOP_PROBLEM_BAD_CODE;
    CHECK(PlainStatus(j)[0] == "That code is not right.");
    j.problem = HOS_COOP_PROBLEM_NONE;
    CHECK(PlainStatus(j)[0] == "Your friend could not be reached.");
    // fix-refusal-text-in-game-0152: what the relay, Steam or the password check said is on the page, not only logged.
    j.message = "too many wrong ones: wait 10 minutes";
    CHECK(PlainStatus(j).size() == 3);   // (no problem of its own: the plain lines)
    for (const int problem : {HOS_COOP_PROBLEM_RELAY_JOIN, HOS_COOP_PROBLEM_STEAM}) {
        j.problem = problem;
        CHECK(PlainStatus(j) == std::vector<std::string>{"Your friend could not be reached.",
                                                         "Too many wrong ones: wait 10 minutes."});
    }
    // A Steam-friends-only Host without Steam says so, not "check that this PC is online".
    HostView nosteam;
    nosteam.host = true;
    nosteam.state = HOS_COOP_FAILED;
    nosteam.problem = HOS_COOP_PROBLEM_STEAM;
    nosteam.message = "Steam friends only needs the Steam link";
    CHECK(PlainStatus(nosteam) ==
          std::vector<std::string>{"Hosting did not start.", "Steam friends only needs the Steam link."});
    nosteam.problem = HOS_COOP_PROBLEM_ACCESS_KIND;   // (server_allow or server_bind: its own words, as before)
    CHECK(PlainStatus(nosteam)[0] == "Not hosted: server_allow or server_bind is set.");
    j.message = "type the join password the host sent you (every session has one)";
    for (const int problem : {HOS_COOP_PROBLEM_NO_PASSWORD, HOS_COOP_PROBLEM_BAD_PASSWORD}) {
        j.problem = problem;
        CHECK(PlainStatus(j) ==
              std::vector<std::string>{"Type the join password the host sent you (every session has one)."});
    }
    j.message.clear();
    j.problem = HOS_COOP_PROBLEM_NONE;
    j.state = HOS_COOP_WAIT_HOST;
    j.answer = "QWERT-YUPAS";
    s = PlainStatus(j);
    CHECK(s[0] == "Your friend's router blocks the way in.");
    CHECK(s[1] == "Send your friend this answer code; they press \"Paste answer code\" on their Host page:");
    CHECK(s[2] == "QWERT-YUPAS");
    // Row 209: still no way in after the helper's wait. That can be a host who has not pasted yet, so the answer code
    // and where to paste it stay on the page; the VPN is for when a paste did not help (review-ui-tabs-0119).
    j.problem = HOS_COOP_PROBLEM_NO_WAY;
    s = PlainStatus(j);
    REQUIRE(s.size() == 4);
    CHECK(s[0] == "Your friend's router blocks the way in.");
    CHECK(s[1] == "Send your friend this answer code; they press \"Paste answer code\" on their Host page:");
    CHECK(s[2] == "QWERT-YUPAS");
    CHECK(s[3].rfind("If they pasted it and nothing happens", 0) == 0);
    CHECK(s[3].find("Radmin VPN or Tailscale") != std::string::npos);
    CHECK(s[3].find("their VPN line (Your game, Connection)") != std::string::npos);
    j.problem = HOS_COOP_PROBLEM_NONE;
    for (const auto& st : {HOS_COOP_STARTING, HOS_COOP_HOSTING, HOS_COOP_JOINING, HOS_COOP_WAIT_HOST, HOS_COOP_CONNECTED,
                           HOS_COOP_FAILED}) {
        for (const bool host : {true, false}) {
            HostView v;
            v.state = st;
            v.host = host;
            v.invite = "ABCDE";
            for (const auto& line : PlainStatus(v)) {
                CHECK(line.find("port") == std::string::npos);
                CHECK(line.find("password") == std::string::npos);
                // (one exception: the host is told the invite code holds their internet address, privacy-name)
                CHECK((line.find("address") == std::string::npos || line.find("Share it in DMs only: it contains your internet address.") != std::string::npos));
            }
        }
    }
}

TEST_CASE("title menu: the kit's options as the launcher's variables") {
    const std::string t = "# LICHII_COOP_CHEATS=1\r\nauto_update = ask\r\npvp = off\r\ncolor = blue  # mine\r\n"
                          "LICHII_COOP_PUPPET=1\r\nLICHII_COOP_FLAGS = shared_flags.txt\r\nEDEN_NX2_X=2\r\n"
                          "LICHII_COOP_bad=1\r\nserver_password = PW\r\n";
    const auto v = KitVariables(t);
    REQUIRE(v.size() == 4);
    CHECK(v[0] == std::pair<std::string, std::string>{"LICHII_COOP_COLOR", "blue"});
    CHECK(v[1] == std::pair<std::string, std::string>{"LICHII_COOP_PUPPET", "1"});
    CHECK(v[2] == std::pair<std::string, std::string>{"LICHII_COOP_FLAGS", "shared_flags.txt"});
    CHECK(v[3] == std::pair<std::string, std::string>{"EDEN_NX2_X", "2"});
    CHECK(KitVariables("color =\r\n").empty());
}

namespace {
SaveWait::Input Look(bool ready, bool title, bool coming = false, bool in_game = false) {
    SaveWait::Input in;
    in.host_save_ready = ready;
    in.save_coming = coming;
    in.title_up = title;
    in.in_game = in_game;
    return in;
}
// Steps every 100 ms over [from, to) with the same look.
void Run(SaveWait& a, std::uint64_t from, std::uint64_t to, const SaveWait::Input& in) {
    for (std::uint64_t ms = from; ms < to; ms += 100) a.Step(ms, in);
}
}  // namespace

TEST_CASE("title menu: a guest back on the title waits for the host's save with its co-op rows open (A303)") {
    SaveWait a;
    a.Start(1000, "Saria", false);
    CHECK(a.waiting());
    CHECK_FALSE(a.active());   // (Leave stays in reach)
    CHECK(a.Line() == "Getting Saria's save: don't load a save yet...");
    a.Step(3000, Look(true, true));
    CHECK(a.Line() == "Saria's save is in: load any save.");
    a.Start(4000, "Saria");   // (a Join: the rows wait again)
    CHECK(a.active());
}

TEST_CASE("title menu: after Join the title says what the host's save does, and presses nothing") {
    // Tick has nothing that presses: only rearm (the host's save offered again).
    static_assert(sizeof(SaveWait::Tick) == sizeof(bool));
    SaveWait a;
    CHECK_FALSE(a.watching());
    CHECK(a.Line().empty());
    a.Start(1000, "Saria");
    CHECK(a.active());
    CHECK(a.Line() == "Getting Saria's save: don't load a save yet...");
    CHECK_FALSE(a.Step(2000, Look(false, true)).rearm);
    // the save is in and played from: the player loads a save themselves
    CHECK_FALSE(a.Step(3000, Look(true, true)).rearm);
    CHECK(a.watching());
    CHECK_FALSE(a.active());   // (the title's co-op rows work again)
    CHECK(a.Line() == "Saria's save is in: load any save.");
    Run(a, 3100, 60000, Look(true, true));   // (nothing changes while they look at the title)
    CHECK(a.Line() == "Saria's save is in: load any save.");
    // they load it: Link in the game, done
    a.Step(60100, Look(true, false, false, true));
    CHECK_FALSE(a.watching());
    CHECK(a.Line().empty());
}

TEST_CASE("title menu: only title time with nothing coming counts toward late, a late save is still announced") {
    SaveWait a;
    a.Start(0, "");
    // a menu over the title, a file list, a slow PC (no title steps): no wait counted
    Run(a, 100, 3 * SaveWait::kWaitSaveMs, Look(false, false));
    CHECK(a.active());
    // a transfer under way on the title: no wait counted either
    Run(a, 3 * SaveWait::kWaitSaveMs, 5 * SaveWait::kWaitSaveMs, Look(false, true, true));
    CHECK(a.active());
    // a hitch (a 10 s gap between two looks) counts as 1 s
    a.Step(10 * SaveWait::kWaitSaveMs, Look(false, true));
    CHECK(a.active());
    // a minute of title time with nothing coming: late
    Run(a, 10 * SaveWait::kWaitSaveMs, 11 * SaveWait::kWaitSaveMs + 200, Look(false, true));
    CHECK(a.waiting());
    CHECK_FALSE(a.active());
    CHECK(a.Line() == "your friend's save is not here yet (the chat says Success when it is): Continue plays your "
                      "own save, New Game starts a new one.");
    // parts start coming: back to "Getting"
    a.Step(11 * SaveWait::kWaitSaveMs + 300, Look(false, true, true));
    CHECK(a.active());
    // ... and in
    a.Step(11 * SaveWait::kWaitSaveMs + 400, Look(true, true));
    CHECK(a.Line() == "your friend's save is in: load any save.");
}

TEST_CASE("title menu: race mode: nothing waits for a host's save, the line says whose save it is (row 378b)") {
    const std::string line = "Race mode is on: Continue plays your own save, New Game starts a new one.";
    SaveWait a;
    a.OwnSaves();   // (no join: nothing)
    CHECK(a.Line().empty());
    a.Start(0, "Saria");
    a.Step(100, Look(false, true));
    CHECK(a.active());
    a.OwnSaves();
    CHECK_FALSE(a.active());   // (the title's co-op rows work)
    CHECK_FALSE(a.waiting());
    CHECK(a.watching());
    CHECK(a.Line() == line);
    Run(a, 200, 3 * SaveWait::kWaitSaveMs, Look(false, true));   // (never late)
    CHECK(a.Line() == line);
    a.Step(3 * SaveWait::kWaitSaveMs + 100, Look(false, false, false, true));   // (their own save loaded)
    CHECK(a.Line().empty());
    CHECK_FALSE(a.watching());
    // the session ends on the title: the line goes; a session not on yet is no end
    SaveWait b;
    SaveWait::Input off = Look(false, true);
    off.session_live = false;
    b.Start(0, "Saria");
    b.OwnSaves();
    b.Step(100, off);
    CHECK(b.Line() == line);
    b.Step(200, Look(false, true));
    b.Step(300, off);
    CHECK(b.Line().empty());
    // late: the setting came after the wait
    SaveWait c;
    c.Start(0, "Saria");
    Run(c, 100, SaveWait::kWaitSaveMs + 2000, Look(false, true));
    c.OwnSaves();
    CHECK(c.Line() == line);
    // a player's own pick stays theirs
    SaveWait d;
    d.Start(0, "Saria");
    d.PlayerChose();
    d.OwnSaves();
    CHECK(d.chose());
    CHECK(d.Line().empty());
    // the host's save in: nothing changes
    SaveWait e;
    e.Start(0, "Saria");
    e.Step(100, Look(true, true));
    e.OwnSaves();
    CHECK(e.Line() == "Saria's save is in: load any save.");
}

TEST_CASE("title menu: a host with no save: the wait stops at once (hostsave-fix)") {
    SaveWait a;
    a.Start(0, "Saria");
    a.Step(500, Look(false, true));
    a.NoSave();
    CHECK_FALSE(a.watching());
    CHECK(a.Line() == "Saria has no save yet: New Game starts one, Continue plays your own.");
    // late: "no save" still ends it
    SaveWait b;
    b.Start(0, "Saria");
    Run(b, 100, SaveWait::kWaitSaveMs + 2000, Look(false, true));
    CHECK(b.waiting());
    b.NoSave();
    CHECK_FALSE(b.watching());
    // once the save is in, "no save" changes nothing
    SaveWait c;
    c.Start(0, "Saria");
    c.Step(100, Look(true, true));
    c.NoSave();
    CHECK(c.watching());
}

TEST_CASE("title menu: the player picking a file while the host's save comes: no line, their choice") {
    // Only the player's own A on a title button that is not a co-op row counts.
    CHECK(SaveWait::PlayerPicksFile(true, 0, false));
    CHECK(SaveWait::PlayerPicksFile(true, 2, false));
    CHECK_FALSE(SaveWait::PlayerPicksFile(true, 4, true));    // Host / Join / Settings
    CHECK_FALSE(SaveWait::PlayerPicksFile(true, -1, false));  // no button focused
    CHECK_FALSE(SaveWait::PlayerPicksFile(false, 0, false));  // not the title
    SaveWait a;
    a.Start(0, "Saria");
    CHECK(a.waiting());
    a.PlayerChose();
    CHECK(a.chose());
    CHECK_FALSE(a.active());   // (the title's rows work)
    CHECK(a.Line().empty());   // (their choice: no line)
    // their file loads: Link in the game, done
    a.Step(3000, Look(true, false, false, true));
    CHECK_FALSE(a.watching());
    // once the save is in, a pick changes nothing
    SaveWait b;
    b.Start(0, "Saria");
    b.Step(100, Look(true, true));
    b.PlayerChose();
    CHECK_FALSE(b.chose());
}

TEST_CASE("title menu: backing out of their own file to the title offers the host's save again (Revirie 0.10.1)") {
    SaveWait a;
    a.Start(0, "Saria");
    a.Step(100, Look(false, true));
    a.PlayerChose();
    // the title still up a moment after the A (TitleUp's 300 ms): nothing yet
    for (std::uint64_t ms = 200; ms < 3000; ms += 100) CHECK_FALSE(a.Step(ms, Look(false, true)).rearm);
    // their file list (the title gone), then back on the title
    Run(a, 3000, 5000, Look(false, false));
    bool rearm = false;
    std::uint64_t ms = 5000;
    for (; ms < 5000 + SaveWait::kBackMs + 500 && !rearm; ms += 100) rearm = a.Step(ms, Look(false, true)).rearm;
    CHECK(rearm);
    CHECK(ms >= 5000 + SaveWait::kBackMs);
    CHECK(a.active());
    CHECK(a.Line() == "Getting Saria's save: don't load a save yet...");
    // A New Game the player went on with: in the game, done, nothing re-armed
    SaveWait b;
    b.Start(0, "Saria");
    b.PlayerChose();
    Run(b, 100, 2000, Look(false, false));
    b.Step(2000, Look(false, false, false, true));
    CHECK_FALSE(b.watching());
    CHECK_FALSE(b.Step(9000, Look(false, true)).rearm);
}

TEST_CASE("title menu: the host drops while the save is awaited: it stops waiting and says so") {
    SaveWait::Input off = Look(false, true);
    off.session_live = false;
    // a join still connecting (never on yet) is not a drop
    SaveWait a;
    a.Start(0, "Saria");
    Run(a, 100, 3000, off);
    CHECK(a.active());
    // on, then off: host gone
    Run(a, 3000, 4000, Look(false, true));
    a.Step(4000, off);
    CHECK_FALSE(a.watching());
    CHECK(a.Line() == "Saria's game ended before the save came: Continue plays your own save, New Game starts a "
                      "new one.");
    // our own Leave (A303): stopped before the session goes, so nobody's game "ended"
    SaveWait left;
    left.Start(0, "Saria", false);
    Run(left, 100, 3000, Look(false, true));
    left.Stop();
    left.Step(3100, off);
    CHECK_FALSE(left.watching());
    CHECK(left.Line().empty());
    // late: the same
    SaveWait late;
    late.Start(0, "Saria");
    Run(late, 100, SaveWait::kWaitSaveMs + 2000, Look(false, true));
    late.Step(SaveWait::kWaitSaveMs + 3000, off);
    CHECK_FALSE(late.watching());
    // that line ends too once Link is in the game (it came back on every later title)
    CHECK(a.told());
    a.Step(5000, off);
    CHECK_FALSE(a.Line().empty());
    a.Step(6000, Look(false, false, false, true));
    CHECK(a.Line().empty());
    // once the save is in, the session's end takes the line away: the title is back on this game's own saves
    SaveWait in;
    in.Start(0, "Saria");
    in.Step(100, Look(true, true));
    CHECK(in.Line() == "Saria's save is in: load any save.");
    SaveWait::Input gone = Look(true, true);
    gone.session_live = false;
    in.Step(200, gone);
    CHECK(in.Line().empty());
}

TEST_CASE("title menu: no line about the host's save outlives the session or a change of host") {
    SaveWait::Input off = Look(false, true);
    off.session_live = false;
    SaveWait none;   // the host has no save yet, then the session ends
    none.Start(0, "Saria");
    none.Step(100, Look(false, true));
    none.NoSave();
    none.Step(200, Look(false, true));
    CHECK(none.Line() == "Saria has no save yet: New Game starts one, Continue plays your own.");
    none.Step(300, off);
    CHECK(none.Line().empty());
    // this game is made the host because Saria's went: whatever still said "load Saria's save" ends
    SaveWait::Input host = Look(false, true);
    host.hosting = true;
    SaveWait ready;
    ready.Start(0, "Saria", false);
    ready.Step(100, Look(true, true));
    ready.Step(200, host);
    CHECK(ready.Line().empty());
    CHECK_FALSE(ready.watching());
}

TEST_CASE("title menu: the host goes while the title waits: the line stays, whichever is seen first (NEXT2-463)") {
    const std::string gone = "Saria's game ended before the save came: Continue plays your own save, New Game starts "
                             "a new one.";
    SaveWait::Input off = Look(false, true);
    off.session_live = false;
    SaveWait::Input host = Look(false, true);
    host.hosting = true;   // (the server makes this game the host as the real one leaves)
    // the session is off for one look (the save folder is chosen again), then on with this game as host, then over
    SaveWait a;
    a.Start(0, "Saria", false);
    a.Step(100, Look(false, true));
    a.Step(200, off);
    a.Step(300, host);
    CHECK(a.Line() == gone);
    a.Step(400, off);
    CHECK(a.Line() == gone);
    // no look in between: hosting is seen first
    SaveWait b;
    b.Start(0, "Saria", false);
    b.Step(100, Look(false, true));
    b.Step(200, host);
    CHECK_FALSE(b.waiting());
    CHECK(b.Line() == gone);
    b.Step(300, off);
    CHECK(b.Line() == gone);
    // until they load or start a game
    b.Step(400, Look(false, false, false, true));
    CHECK(b.Line().empty());
    CHECK_FALSE(b.told());
}

TEST_CASE("title menu: a join that is itself the host: nobody's game ended, no line (a dedicated server's first player)") {
    SaveWait::Input off = Look(false, true);
    off.session_live = false;
    SaveWait::Input host = Look(false, true);
    host.hosting = true;   // (on and hosting come in one look: the folder's choice already knows who hosts)
    SaveWait at_once;
    at_once.Start(0, "");
    at_once.Step(100, host);
    CHECK(at_once.Line().empty());
    CHECK_FALSE(at_once.watching());
    CHECK_FALSE(at_once.told());
    SaveWait later;   // still connecting for some looks first
    later.Start(0, "");
    later.Step(100, off);
    later.Step(200, off);
    later.Step(300, host);
    CHECK(later.Line().empty());
    CHECK_FALSE(later.told());
    // a wait begun again forgets the earlier one's guest looks
    SaveWait again;
    again.Start(0, "Saria");
    again.Step(100, Look(false, true));
    again.Start(200, "");
    again.Step(300, host);
    CHECK(again.Line().empty());
}

TEST_CASE("title menu: the host ended the session, co-op leaves by itself: the line stays (NEXT2-463)") {
    const std::string gone = "Saria's game ended before the save came: Continue plays your own save, New Game starts "
                             "a new one.";
    SaveWait waiting;   // the automatic Leave comes before the title's next look
    waiting.Start(0, "Saria", false);
    waiting.Step(100, Look(false, true));
    waiting.HostEnded();
    CHECK(waiting.Line() == gone);
    waiting.HostEnded();
    CHECK(waiting.Line() == gone);
    SaveWait late;
    late.Start(0, "Saria");
    Run(late, 100, SaveWait::kWaitSaveMs + 2000, Look(false, true));
    late.HostEnded();
    CHECK(late.Line() == gone);
    CHECK_FALSE(late.active());
    // nothing was waited for: every other line ends with the session, as a Leave ends it
    SaveWait ready;
    ready.Start(0, "Saria");
    ready.Step(100, Look(true, true));
    ready.HostEnded();
    CHECK(ready.Line().empty());
    SaveWait none;
    none.Start(0, "Saria");
    none.NoSave();
    none.HostEnded();
    CHECK(none.Line().empty());
    SaveWait own;
    own.Start(0, "Saria");
    own.OwnSaves();
    own.HostEnded();
    CHECK(own.Line().empty());
    SaveWait chose;
    chose.Start(0, "Saria");
    chose.PlayerChose();
    chose.HostEnded();
    CHECK_FALSE(chose.chose());
    CHECK(chose.Line().empty());
    SaveWait never;
    never.HostEnded();
    CHECK(never.Line().empty());
    // the player's own act takes the line away (Stop: Leave, Host, Join)
    waiting.Stop();
    CHECK(waiting.Line().empty());
}

TEST_CASE("Same network or VPN: the addresses a friend can use, and the line Join takes") {
    using namespace CoopTitleMenu;
    CHECK(LanLabel("192.168.1.20") == "home network");
    CHECK(LanLabel("10.0.0.5") == "home network");
    CHECK(LanLabel("172.16.4.4") == "home network");
    CHECK(LanLabel("172.32.4.4").empty());
    CHECK(LanLabel("26.12.34.56") == "Radmin VPN");
    CHECK(LanLabel("25.1.2.3") == "Hamachi");
    CHECK(LanLabel("100.100.1.2") == "Tailscale");
    CHECK(LanLabel("100.128.1.2").empty());
    CHECK(LanLabel("127.0.0.1").empty());
    CHECK(LanLabel("169.254.3.3").empty());
    CHECK(LanLabel("8.8.8.8").empty());
    CHECK(LanLabel("192.168.1").empty());
    CHECK(LanLabel("192.168.1.999").empty());
    CHECK(LanLabel("fe80::1").empty());
    // VPN addresses first, nothing twice, the unusable ones dropped.
    const auto a = LanAddresses({"127.0.0.1", "192.168.1.20", "26.12.34.56", "192.168.1.20", "8.8.8.8"});
    REQUIRE(a.size() == 2);
    CHECK(a[0].address == "26.12.34.56");
    CHECK(a[1].address == "192.168.1.20");
    // The copied line is what Join's field reads as an address with its password.
    const std::string line = LanJoinText(a[0].address, 27510, "abcdefghijklmnopqrst");
    CHECK(line == "26.12.34.56:27510 abcdefghijklmnopqrst");
    const JoinTarget t = ReadJoin(line, CodeResult{});
    REQUIRE(std::holds_alternative<JoinAddress>(t));
    CHECK(std::get<JoinAddress>(t).server == "26.12.34.56:27510");
    CHECK(std::get<JoinAddress>(t).password == "abcdefghijklmnopqrst");
    const auto lines = LanLines(a, 27510, "abcdefghijklmnopqrst", true);
    REQUIRE(lines.size() >= 4);   // (and the firewall line on Windows)
    CHECK(lines[0].find("Radmin VPN") != std::string::npos);
    CHECK(lines[1] == line);
    CHECK(lines[2].find("copied") != std::string::npos);
    CHECK(lines[3].find("192.168.1.20 (home network)") != std::string::npos);
    // No usable address: say what to do.
    const auto none = LanLines({}, 27510, "x", false);
    REQUIRE(none.size() == 2);
    CHECK(none[1].find("VPN program") != std::string::npos);
}

TEST_CASE("Same network and VPN: two rows, the VPN found by its card's name") {
    using namespace CoopTitleMenu;
    CHECK(VpnLabel("Radmin VPN | Famatech Radmin VPN Ethernet Adapter") == "Radmin VPN");
    CHECK(VpnLabel("Hamachi | LogMeIn Hamachi Virtual Ethernet Adapter") == "Hamachi");
    CHECK(VpnLabel("ham0") == "Hamachi");
    CHECK(VpnLabel("ZeroTier One [8056c2e21c000001] | ZeroTier Virtual Port") == "ZeroTier");
    CHECK(VpnLabel("ztc3qb6hok") == "ZeroTier");
    CHECK(VpnLabel("Tailscale | Tailscale Tunnel") == "Tailscale");
    CHECK(VpnLabel("tailscale0") == "Tailscale");
    CHECK(VpnLabel("wg0") == "WireGuard");
    CHECK(VpnLabel("Office | WireGuard Tunnel") == "WireGuard");
    CHECK(VpnLabel("Wi-Fi | Intel(R) Wi-Fi 6 AX201 160MHz").empty());
    CHECK(VpnLabel("Ethernet | Realtek PCIe GbE Family Controller").empty());
    CHECK(VpnLabel("eth0").empty());
    CHECK(VpnLabel("wlan0").empty());
    CHECK(VpnLabel("").empty());

    // A ZeroTier card on a private range is a VPN, not the home network; the card with the router comes first.
    const LanSplit split = SplitLan({
        {"127.0.0.1", "Loopback Pseudo-Interface 1", false},
        {"192.168.56.1", "Ethernet 2 | VirtualBox Host-Only Ethernet Adapter", false},
        {"192.168.1.20", "Wi-Fi | Intel(R) Wi-Fi 6", true},
        {"10.147.17.5", "ZeroTier One [8056c2e21c000001] | ZeroTier Virtual Port", false},
        {"26.12.34.56", "Radmin VPN | Famatech Radmin VPN Ethernet Adapter", false},
        {"169.254.7.7", "Ethernet 3", false},
        {"192.168.1.20", "Wi-Fi | Intel(R) Wi-Fi 6", true},
    });
    REQUIRE(split.home.size() == 2);
    CHECK(split.home[0].address == "192.168.1.20");
    CHECK(split.home[1].address == "192.168.56.1");
    REQUIRE(split.vpn.size() == 2);
    CHECK(split.vpn[0].address == "10.147.17.5");
    CHECK(split.vpn[0].label == "ZeroTier");
    CHECK(split.vpn[1].label == "Radmin VPN");
    // No card names (the system did not say): the address range, as before.
    const LanSplit bare = SplitLan({{"25.1.2.3", "", false}, {"192.168.0.9", "", false}, {"8.8.8.8", "", false}});
    REQUIRE(bare.vpn.size() == 1);
    CHECK(bare.vpn[0].label == "Hamachi");
    REQUIRE(bare.home.size() == 1);
    CHECK(bare.home[0].address == "192.168.0.9");
    // A card name it does not know (renamed, another language): the VPN range still decides. Linux's container and
    // VM bridges are left out.
    const LanSplit named = SplitLan({{"26.1.2.3", "Mein Netzwerk | Unbekannter Adapter", false},
                                     {"172.17.0.1", "docker0", false},
                                     {"192.168.122.1", "virbr0", false},
                                     {"192.168.1.30", "enp3s0", false}});
    REQUIRE(named.vpn.size() == 1);
    CHECK(named.vpn[0].label == "Radmin VPN");
    REQUIRE(named.home.size() == 1);
    CHECK(named.home[0].address == "192.168.1.30");

    const auto home = HomeLines(split.home, 27510, "pw", true);
    CHECK(home[0].find("home network") != std::string::npos);
    CHECK(home[1] == "192.168.1.20:27510 pw");
    CHECK(home[2].find("copied") != std::string::npos);
    CHECK(home[3] == "If that does not work, try another of this PC's addresses in its place: 192.168.56.1");
    const auto vpn = VpnLines(split.vpn, 27510, "pw", false);
    CHECK(vpn[0].find("ZeroTier") != std::string::npos);
    CHECK(vpn[1] == "10.147.17.5:27510 pw");
    CHECK(vpn[2].find("exactly as it is") != std::string::npos);
    CHECK(vpn[3] ==
          "If that does not work, try another of this PC's addresses in its place: 26.12.34.56 (Radmin VPN)");
    const auto no_vpn = VpnLines({}, 27510, "pw", false);
    CHECK(no_vpn[0] == "No VPN found.");
    CHECK(HomeLines({}, 27510, "pw", false)[0].find("No home-network address") != std::string::npos);
    // Row 251: a host that lets its own network in without the password (the default) gives a private address's
    // line without it, as its server takes them; a VPN's public range (Radmin VPN, Hamachi) or Tailscale's still
    // carries it.
    const auto open_home = HomeLines(split.home, 27510, "pw", true, true);
    CHECK(open_home[0] == "Friends on your home network paste this line in Join (no password needed):");
    CHECK(open_home[1] == "192.168.1.20:27510");
    const auto open_vpn = VpnLines(split.vpn, 27510, "pw", false, true);
    CHECK(open_vpn[1] == "10.147.17.5:27510");   // (ZeroTier's private range: the server lets it in by address)
    const auto radmin = VpnLines({{"26.12.34.56", "Radmin VPN"}}, 27510, "pw", false, true);
    CHECK(radmin[0].find("(address and password)") != std::string::npos);
    CHECK(radmin[1] == "26.12.34.56:27510 pw");
    CHECK(LanLinePassword("192.168.1.20", "pw", true).empty());
    CHECK(LanLinePassword("172.16.0.1", "pw", true).empty());
    CHECK(LanLinePassword("169.254.3.4", "pw", true).empty());
    CHECK(LanLinePassword("192.168.1.20", "pw", false) == "pw");   // (the host keeps the password for its network)
    CHECK(LanLinePassword("100.100.1.2", "pw", true) == "pw");     // (Tailscale)
    CHECK(LanLinePassword("25.1.2.3", "pw", true) == "pw");        // (Hamachi)
    CHECK(LanLinePassword("127.0.0.1", "pw", true) == "pw");       // (the server never takes the key from there)
    CHECK(LanLinePassword("172.32.0.1", "pw", true) == "pw");
    CHECK(LanLinePassword("not an address", "pw", true) == "pw");
}

TEST_CASE("title menu: players on the map are on unless turned off: off writes 0, on takes the line away") {
    Options o;
    CHECK(o.map_players);
    CHECK(o.map_names);
    std::string c, opt;
    o.map_players = false;
    o.map_names = false;
    o.Write(c, opt);
    CHECK(IniGet(opt, "LICHII_COOP_MAP") == "0");
    CHECK(IniGet(opt, "LICHII_COOP_MAP_NAMES") == "0");
    const Options back = Options::Read("", opt);
    CHECK_FALSE(back.map_players);
    CHECK_FALSE(back.map_names);
    int seen = 0;
    for (const auto& [k, v] : o.Environment()) {
        if (k == "LICHII_COOP_MAP" || k == "LICHII_COOP_MAP_NAMES") {
            CHECK(v == "0");
            ++seen;
        }
    }
    CHECK(seen == 2);
    o.map_players = o.map_names = true;
    o.Write(c, opt);
    CHECK_FALSE(IniGet(opt, "LICHII_COOP_MAP").has_value());
    CHECK_FALSE(IniGet(opt, "LICHII_COOP_MAP_NAMES").has_value());
    CHECK(Options::Read("", "LICHII_COOP_MAP=1\r\n").map_players);
}

TEST_CASE("title menu: name tags (player-markers-toggle-0144) are on unless turned off: off writes 0, on takes the line away") {
    Options o;
    CHECK(o.name_tags);
    CHECK(Options::Read("", "").name_tags);
    std::string c, opt;
    o.name_tags = false;
    o.Write(c, opt);
    CHECK(IniGet(opt, "LICHII_COOP_NAME_TAGS") == "0");
    CHECK_FALSE(IniGet(opt, "LICHII_COOP_MAP").has_value());   // (the map rows are their own)
    CHECK_FALSE(Options::Read("", opt).name_tags);
    CHECK(Options::Read("", opt).map_players);
    int seen = 0;
    for (const auto& [k, v] : o.Environment()) {
        if (k == "LICHII_COOP_NAME_TAGS") {
            CHECK(v == "0");
            ++seen;
        }
    }
    CHECK(seen == 1);
    CHECK(ViewKey("LICHII_COOP_NAME_TAGS"));   // (a game's own in local co-op, as the map's)
    CHECK_FALSE(PlayerKey("LICHII_COOP_NAME_TAGS"));
    o.name_tags = true;
    o.Write(c, opt);
    CHECK_FALSE(IniGet(opt, "LICHII_COOP_NAME_TAGS").has_value());
    CHECK(Options::Read("", "LICHII_COOP_NAME_TAGS=off\r\n").name_tags == false);
}

TEST_CASE("title menu: party health is hearts unless set to bar: bar writes 1, hearts takes the line away") {
    Options o = Options::Read("", "");
    CHECK_FALSE(o.party_bar);
    std::string c, opt;
    o.party_bar = true;
    o.Write(c, opt);
    CHECK(IniGet(opt, "LICHII_COOP_PARTY_BAR") == "1");
    CHECK(Options::Read("", opt).party_bar);
    bool seen = false;
    for (const auto& [k, v] : o.Environment()) {
        if (std::string(k) == "LICHII_COOP_PARTY_BAR") seen = std::string(v) == "1";
    }
    CHECK(seen);
    o.party_bar = false;
    o.Write(c, opt);
    CHECK_FALSE(IniGet(opt, "LICHII_COOP_PARTY_BAR").has_value());
}

TEST_CASE("title menu: aim with the left stick (design-n64-aim-stick-0152): off writes no line, a seat on writes the key") {
    using CoopAimStick::Mode;
    Options o;
    CHECK(o.aim_stick == CoopAimStick::Modes{});
    CHECK(Options::Read("", "").aim_stick == CoopAimStick::Modes{});
    std::string c, opt = "upnp = no\r\n";
    const std::string untouched = opt;
    o.Write(c, opt);
    CHECK_FALSE(IniGet(opt, "LICHII_COOP_AIM_STICK").has_value());
    o.aim_stick[0] = Mode::kInverted;
    o.Write(c, opt);
    CHECK(IniGet(opt, "LICHII_COOP_AIM_STICK") == "inverted,off,off,off");
    CHECK(Options::Read("", opt).aim_stick[0] == Mode::kInverted);
    int seen = 0;
    for (const auto& [k, v] : o.Environment()) {
        if (k == "LICHII_COOP_AIM_STICK") {
            CHECK(v == "inverted,off,off,off");
            ++seen;
        }
    }
    CHECK(seen == 1);
    CHECK_FALSE(IniGet(opt, "LICHII_COOP_DPAD").has_value());   // (the D-pad page: the same way)
    REQUIRE(o.dpad.Set(CoopDpadSlots::kAdult, CoopDpadSlots::kWithL, CoopDpadSlots::kUp, CoopDpadSlots::Item("Bow")));
    o.Write(c, opt);
    CHECK(IniGet(opt, "LICHII_COOP_DPAD") == "adult.l+up:Bow");
    CHECK(Options::Read("", opt).dpad == o.dpad);
    CHECK(PlayerKey("LICHII_COOP_DPAD"));
    CHECK(Options::Read("", "LICHII_COOP_AIM_STICK=on\r\n").aim_stick[0] == Mode::kOn);
    // Several games sharing one kit: it goes with the controller, each game's own, never another game's.
    CHECK(PlayerKey("LICHII_COOP_AIM_STICK"));
    const std::string kit = "LICHII_COOP_AIM_STICK=on,off,off,off\r\n";
    CHECK(Options::Read("", WithPlayerOptions(kit, "")).aim_stick[0] == Mode::kOff);
    std::string kit_out = kit, player_out;
    SplitPlayerOptions("LICHII_COOP_AIM_STICK=inverted,off,off,off\r\n", kit_out, player_out);
    CHECK(IniGet(kit_out, "LICHII_COOP_AIM_STICK") == "on,off,off,off");
    CHECK(Options::Read("", WithPlayerOptions(kit_out, player_out)).aim_stick[0] == Mode::kInverted);
    o.aim_stick[0] = Mode::kOff;
    o.Write(c, opt);
    CHECK_FALSE(IniGet(opt, "LICHII_COOP_AIM_STICK").has_value());
    // WriteChanges from a menu that changed nothing else: an untouched file stays byte-identical.
    std::string c2, opt2 = untouched;
    Options base = Options::Read("", opt2);
    base.WriteChanges(base, c2, opt2);
    CHECK(opt2 == untouched);
}

TEST_CASE("title menu: enemy hearts are off unless turned on: on writes 1, off takes the line away") {
    Options o;
    CHECK_FALSE(o.enemy_hearts);   // (design-enemy-health-display question 1: off by default)
    CHECK_FALSE(Options::Read("", "").enemy_hearts);
    std::string c, opt;
    o.enemy_hearts = true;
    o.Write(c, opt);
    CHECK(IniGet(opt, "LICHII_COOP_ENEMY_HEARTS") == "1");
    CHECK(Options::Read("", opt).enemy_hearts);
    bool seen = false;
    for (const auto& [k, v] : o.Environment()) {
        if (k == "LICHII_COOP_ENEMY_HEARTS") seen = v == "1";
    }
    CHECK(seen);
    o.enemy_hearts = false;
    o.Write(c, opt);
    CHECK_FALSE(IniGet(opt, "LICHII_COOP_ENEMY_HEARTS").has_value());
    CHECK_FALSE(Options::Read("", "LICHII_COOP_ENEMY_HEARTS=0\r\n").enemy_hearts);
}

TEST_CASE("title menu: the chat's dark background is off unless turned on: on writes 1, off takes the line away") {
    CHECK_FALSE(Options{}.chat_background);
    CHECK_FALSE(Options::Read("", "").chat_background);
    const Options base;
    Options o;
    o.chat_background = true;
    CHECK(o.LiveChanges(base) == Options::Live{.chat_background = true});   // (counts at once)
    std::string c, opt;
    o.WriteChanges(base, c, opt);
    CHECK(IniGet(opt, "LICHII_COOP_CHAT_BACKGROUND") == "1");
    CHECK(Options::Read("", opt).chat_background);
    const auto env = o.Environment();
    CHECK(std::find(env.begin(), env.end(), std::pair<std::string, std::string>{"LICHII_COOP_CHAT_BACKGROUND", "1"}) != env.end());
    const Options on = o;
    o.chat_background = false;
    o.WriteChanges(on, c, opt);
    CHECK_FALSE(IniGet(opt, "LICHII_COOP_CHAT_BACKGROUND").has_value());
    CHECK_FALSE(Options::Read("", "LICHII_COOP_CHAT_BACKGROUND=0\r\n").chat_background);
    // Local co-op: a game's own, as the chat key. Game 2 turns it on, then (the kit's on) off: the kit's line stays.
    CHECK(ViewKey("LICHII_COOP_CHAT_BACKGROUND"));
    for (const bool kit_on : {false, true}) {
        const std::string kit = kit_on ? "pvp = on\r\nLICHII_COOP_CHAT_BACKGROUND=1\r\n" : "pvp = on\r\n";
        const std::string merged = WithPlayerOptions(kit, "");
        const Options had = Options::Read("", merged);
        CHECK(had.chat_background == kit_on);
        Options mine = had;
        mine.chat_background = !kit_on;
        std::string coop, edited = merged, kit_out = kit, player;
        mine.WriteChanges(had, coop, edited);
        SplitPlayerOptions(edited, kit_out, player);
        CHECK(kit_out == kit);
        CHECK(Options::Read("", WithPlayerOptions(kit_out, player)).chat_background == !kit_on);
    }
}

TEST_CASE("title menu: voice chat is off unless turned on: on writes open, ptt stays ptt, off writes off") {
    Options o;
    CHECK_FALSE(o.voice);       // off by default (row 401, owner 2026-12-02 "mic should stay off for default")
    CHECK_FALSE(o.voice_ptt);
    CHECK(o.VoiceMode() == "open");   // turning it on: open mic
    std::string c, opt = "LICHII_COOP_VOICE=ptt\r\n";
    o.Write(c, opt);
    CHECK(IniGet(opt, "LICHII_COOP_VOICE") == "off");   // turned off: the line says so (no line is on)
    CHECK_FALSE(Options::Read("", opt).voice);
    // turned on: open mic
    o.voice = true;
    o.Write(c, opt);
    CHECK(IniGet(opt, "LICHII_COOP_VOICE") == "open");
    CHECK(Options::Read("", opt).voice);
    CHECK_FALSE(Options::Read("", opt).voice_ptt);
    // the Voice mode row's push to talk
    o.voice_ptt = true;
    o.Write(c, opt);
    CHECK(IniGet(opt, "LICHII_COOP_VOICE") == "ptt");
    // an older file's ptt (and on, 1) read back
    CHECK(Options::Read("", "LICHII_COOP_VOICE=ptt\r\n").voice_ptt);
    CHECK(Options::Read("", "LICHII_COOP_VOICE=PTT\r\n").VoiceMode() == "ptt");
    CHECK(Options::Read("", "LICHII_COOP_VOICE=on\r\n").VoiceMode() == "ptt");   // an older file's on: as it meant
    CHECK(Options::Read("", "LICHII_COOP_VOICE=1\r\n").voice_ptt);
    CHECK(Options::Read("", "LICHII_COOP_VOICE=open-mic\r\n").VoiceMode() == "open");
    CHECK(Options::Read("", "LICHII_COOP_VOICE=Open\r\n").VoiceMode() == "open");
    CHECK_FALSE(Options::Read("", "LICHII_COOP_VOICE=off\r\n").voice);
    // this run's variable: the mode, or off
    auto env_of = [](const Options& x) {
        for (const auto& [k, v] : x.Environment()) {
            if (k == "LICHII_COOP_VOICE") {
                return v;
            }
        }
        return std::string("(none)");
    };
    CHECK(env_of(o) == "ptt");
    o.voice_ptt = false;
    CHECK(env_of(o) == "open");
    o.voice = false;
    CHECK(env_of(o) == "off");
    // the push-to-talk key the Voice mode row names
    CHECK(Options{}.voice_key == "V");
    CHECK(Options::Read("", "LICHII_COOP_VOICE_KEY=b\r\n").voice_key == "B");
    CHECK(Options::Read("", "LICHII_COOP_VOICE_KEY=0x14\r\n").voice_key == "your key");
}

TEST_CASE("title menu: a fresh kit has voice off, an off line is off, and turning it on gives open mic") {
    for (const char* file : {"", "# LICHII_COOP_VOICE=open\r\n", "LICHII_COOP_VOICE=\r\n", "LICHII_COOP_VOICE=off\r\n",
                             "LICHII_COOP_VOICE=0\r\n"}) {
        CAPTURE(file);
        Options o = Options::Read("", file);
        CHECK_FALSE(o.voice);       // no line (row 401), an empty or commented one, off: off
        CHECK_FALSE(o.voice_ptt);   // and no push to talk waiting
        bool env_off = false;       // this run's variable says off: the microphone is never opened
        for (const auto& [k, v] : o.Environment()) {
            env_off |= k == "LICHII_COOP_VOICE" && v == "off";
        }
        CHECK(env_off);
        std::string c, opt = file;
        o.Write(c, opt);            // saving any other setting keeps it off
        CHECK(IniGet(opt, "LICHII_COOP_VOICE") == "off");
        CHECK_FALSE(Options::Read("", opt).voice);
    }
    CHECK(Options::Read("", "LICHII_COOP_VOICE=open\r\n").voice);   // turned on by hand: on
    CHECK_FALSE(Options::Read("", "LICHII_COOP_VOICE=open\r\n").voice_ptt);   // open mic
    CHECK(Options::Read("", "LICHII_COOP_VOICE=ptt\r\n").voice);    // push to talk: on too
    CHECK(Options::Read("", "LICHII_COOP_VOICE=ptt\r\n").voice_ptt);
    for (const char* file : {"LICHII_COOP_VOICE=off\r\n", "LICHII_COOP_VOICE=0\r\n"}) {
        CAPTURE(file);
        Options o = Options::Read("", file);
        CHECK_FALSE(o.voice);       // off: voice off
        CHECK_FALSE(o.voice_ptt);   // and no push to talk waiting
        o.voice = true;             // the menu's row turned on
        CHECK(o.VoiceMode() == "open");
        std::string c, opt = file;
        o.Write(c, opt);
        CHECK(IniGet(opt, "LICHII_COOP_VOICE") == "open");
        CHECK_FALSE(Options::Read("", opt).voice_ptt);
    }
}

TEST_CASE("title menu: the host's player count, 2 to 16, read and written") {
    Options o;
    o.max_players = 12;
    std::string c, opt;
    o.Write(c, opt);
    CHECK(IniGet(opt, "max_players") == "12");
    CHECK(Options::Read("", opt).max_players == 12);
    CHECK(Options::Read("", "max_players = 40\r\n").max_players == 16);
    CHECK(Options::Read("", "max_players = x\r\n").max_players == 4);
}

TEST_CASE("title menu: a colour the Look row does not list survives a Save that only changes the name") {
    for (const std::string colour : {"gray", "#F82", "0xFF8020", "#FF8020FF", "rgb(255, 128, 32)", "Orange"}) {
        const std::string file = "# Your colour\r\ncolor = " + colour + "  # mine\r\n";
        Options o = Options::Read("name = Saria\r\n", file);
        o.name = "Saria!";
        std::string coop = "name = Saria\r\n", opt = file;
        o.Write(coop, opt);
        CHECK(IniGet(coop, "name") == "Saria!");
        CHECK(opt.find("color = " + colour + "  # mine") != std::string::npos);   // the line exactly as it was
    }
    Options o = Options::Read("", "color = gray\r\n");
    o.colour = "red";   // the row changed: then it is written
    std::string coop, opt = "color = gray\r\n";
    o.Write(coop, opt);
    CHECK(IniGet(opt, "color") == "red");
}

// lobby-state-b (player report 22): a join is "Connected!" only once the session took this game in.
TEST_CASE("title menu: a join told to connect says joining until the session's welcome") {
    CHECK(ShownState(HOS_COOP_CONNECTED, false, false) == HOS_COOP_JOINING);
    CHECK(ShownState(HOS_COOP_CONNECTED, false, true) == HOS_COOP_CONNECTED);
    CHECK(ShownState(HOS_COOP_HOSTING, true, false) == HOS_COOP_HOSTING);
    // "Co-op is on" only while a session runs: never for a refused or failed Host, or one still starting.
    using CoopTitleMenu::SessionRuns;
    CHECK_FALSE(SessionRuns(HOS_COOP_FAILED, false));
    CHECK_FALSE(SessionRuns(HOS_COOP_IDLE, false));
    CHECK_FALSE(SessionRuns(HOS_COOP_STARTING, false));
    CHECK_FALSE(SessionRuns(HOS_COOP_JOINING, false));
    CHECK(SessionRuns(HOS_COOP_HOSTING, false));
    CHECK(SessionRuns(HOS_COOP_CONNECTED, false));
    CHECK(SessionRuns(HOS_COOP_WAIT_HOST, false));
    CHECK(SessionRuns(HOS_COOP_IDLE, true));   // (co-op that came with the game's start, in a session)
    CHECK(ShownState(HOS_COOP_JOINING, false, false) == HOS_COOP_JOINING);
    // Kit2 lanes (2026-12-11): a guest from the game's start (coop.ini) left the menu idle: its Your game page said
    // "Connecting..." while it was in. The session took it in: joined. Its host is joined too (fix-handover-host-page-0145:
    // the server outside the game names it host; an idle state gave it "Connecting..." and no Game rules).
    CHECK(LauncherState(HOS_COOP_IDLE, true) == HOS_COOP_CONNECTED);
    CHECK(LauncherState(HOS_COOP_IDLE, false) == HOS_COOP_IDLE);
    CHECK(LauncherState(HOS_COOP_HOSTING, true) == HOS_COOP_HOSTING);
    HostView h;
    h.state = HOS_COOP_CONNECTED;
    h.in_session = false;
    CHECK(PlainStatus(h).empty());   // (the Join page's note says it: "Joining your friend's game")
    h.state = HOS_COOP_JOINING;
    CHECK(PlainStatus(h).empty());
    h.state = HOS_COOP_CONNECTED;
    h.refused = "the session is full";
    CHECK(PlainStatus(h)[0] == "Your friend's game turned this one away: the session is full.");
    CHECK(PlainStatus(h)[1] == "Press Leave, then join again.");
    // One row: only the part before ':' (the full reason is in the chat and the log); a ban offers no join again.
    h.refused = "the host banned you from this game";
    h.banned = true;
    CHECK(PlainStatus(h) ==
          std::vector<std::string>{"The host banned you from this game.",
                                   "Press Leave."});
    h.banned = false;
    h.refused.clear();
    h.in_session = true;
    CHECK(PlainStatus(h) == std::vector<std::string>{"Connected! Choose your file and play."});
}

TEST_CASE("title menu: a refusal's row keeps the part before the first ':'") {
    CHECK(ShortReason("the session is full") == "the session is full");
    CHECK(ShortReason("a: b: c") == "a");
    CHECK(RefusedLine("x: y") == "Your friend's game turned this one away: x.");
    // kicked or banned: what the host did, a sentence that does not read like an error
    CHECK(RefusedLine("the host took you out of the game: you can join again") == "The host took you out of the game.");
    CHECK(TurnedAwayLine("the host took you out of the game: you can join again") == "The host took you out of the game.");
    CHECK(TurnedAwayLine("the host banned you from this game") == "The host banned you from this game.");
    CHECK(TurnedAwayLine("server full") == "Turned away: server full");
    CHECK(IsHostSentence("The host took you out of the game."));
    // (a vote's, an admin's or the server's own kick: never "the host took you out" on the page)
    CHECK(TurnedAwayLine("you were kicked by a vote") == "You were kicked by a vote.");
    CHECK(RefusedLine("you were kicked by a vote") == "You were kicked by a vote.");
    CHECK(TurnedAwayLine("you were taken out: idle for 11 minutes, and the game is full") == "You were taken out.");
    CHECK(IsHostSentence("You were kicked by a vote."));
    CHECK_FALSE(IsHostSentence("You were kicked by a vote"));
    CHECK_FALSE(IsHostSentence("The host ended the session."));
    CHECK_FALSE(IsHostSentence(""));
    for (const char* code : {"zh-Hans", "zh-Hant"}) {
        for (const char* line : {"The host took you out of the game.", "The host banned you from this game.",
                                 "You can Join again.", "Session ended"}) {
            CHECK(CoopI18n::Tr(CoopI18n::ForCode(code), line) != line);
        }
    }
    CHECK(RefusedLine("The connection keeps dropping (timeout)") ==
          "The connection keeps dropping (timeout).");
}

TEST_CASE("title menu: the voice's microphone in coop-options.ini") {
    CHECK(Options::Read("", "").voice_mic.empty());
    Options o = Options::Read("", "LICHII_COOP_VOICE=open\r\nLICHII_COOP_VOICE_MIC=Headset Microphone (USB)\r\n");
    CHECK(o.voice_mic == "Headset Microphone (USB)");
    // a name with " #" or " ;" in it is all of the name, not a comment (as the launcher reads the line)
    CHECK(Options::Read("", "LICHII_COOP_VOICE_MIC=Mic #2 ; left\r\n").voice_mic == "Mic #2 ; left");
    std::string c, opt;
    o.voice_mic = "Webcam";
    o.Write(c, opt);
    CHECK(IniGet(opt, "LICHII_COOP_VOICE_MIC") == "Webcam");
    o.voice = false;   // voice off: the microphone is kept for next time
    o.Write(c, opt);
    CHECK(IniGet(opt, "LICHII_COOP_VOICE_MIC") == "Webcam");
    o.voice_mic.clear();   // Default: no line
    o.Write(c, opt);
    CHECK_FALSE(IniGet(opt, "LICHII_COOP_VOICE_MIC").has_value());
    o.voice_mic = "Webcam";
    bool seen = false;
    for (const auto& [k, v] : o.Environment()) {
        seen |= k == "LICHII_COOP_VOICE_MIC" && v == "Webcam";
    }
    CHECK(seen);
}

TEST_CASE("title menu: a room or join code through a relay is an address, and the relay lines are read (issue 261)") {
    CHECK(AddressOk("forest-gang@relay.example.net"));
    CHECK(AddressOk("Forest_Gang@relay.example.net:27530"));
    CHECK(AddressOk("ABCD-EFGH@1.2.3.4"));
    CHECK_FALSE(AddressOk("ab@relay.example.net"));            // too short for a room
    CHECK_FALSE(AddressOk("forest gang@relay.example.net"));   // no spaces
    CHECK_FALSE(AddressOk("forest-gang@"));
    CHECK_FALSE(AddressOk("forest-gang@relay.example.net:0"));
    const auto t = ReadJoin("forest-gang@relay.example.net pw-room", CodeResult{});
    REQUIRE(std::holds_alternative<JoinAddress>(t));
    CHECK(std::get<JoinAddress>(t).server == "forest-gang@relay.example.net");
    CHECK(std::get<JoinAddress>(t).password == "pw-room");

    const Options o = Options::Read("", "relay = relay.example.net:27530\r\n# relay_room = old\r\nrelay_room = forest-gang \r\n");
    CHECK(o.relay == "relay.example.net:27530");
    CHECK(o.relay_key.empty());
    CHECK(o.relay_room == "forest-gang");
    CHECK(o.list_name.empty());   // (the public list shows the room name)
    CHECK(Options::Read("", "list_name =  Saria's forest \r\n").list_name == "Saria's forest");
    // Read only: writing the options leaves the relay lines as they are.
    std::string coop, options = "relay = relay.example.net:27530\r\nrelay_room = forest-gang\r\nlist_name = Saria's forest\r\n";
    o.Write(coop, options);
    CHECK(options.find("relay_room = forest-gang") != std::string::npos);
    CHECK(options.find("list_name = Saria's forest") != std::string::npos);
}

TEST_CASE("title menu: ParsePort and host port, 1 to 65535, read and written") {
    CHECK(ParsePort("27510") == std::uint16_t{27510});
    CHECK(ParsePort(" 1 ") == std::uint16_t{1});
    CHECK(ParsePort("65535") == std::uint16_t{65535});
    CHECK_FALSE(ParsePort("").has_value());
    CHECK_FALSE(ParsePort("0").has_value());
    CHECK_FALSE(ParsePort("65536").has_value());
    CHECK_FALSE(ParsePort("27510a").has_value());
    CHECK(AddressOk("192.168.1.50:28000"));
    CHECK_FALSE(AddressOk("192.168.1.50: 28000"));

    CHECK(Options::Read("", "").host_port == kDefaultPort);
    CHECK(Options::Read("host_port = 28000\r\n", "").host_port == 28000);
    CHECK(Options::Read("host_port = 28000\r\n", "server_port = 29000\r\n").host_port == 29000);
    CHECK(Options::Read("", "server_port = 99999\r\n").host_port == kDefaultPort);

    Options o;
    o.host_port = 28123;
    std::string coop, opt = "# server_port = 27510\r\n";
    o.Write(coop, opt);
    CHECK(IniGet(opt, "server_port") == "28123");
    CHECK(Options::Read("", opt).host_port == 28123);
    o.host_port = kDefaultPort;
    o.Write(coop, opt);
    CHECK_FALSE(IniGet(opt, "server_port").has_value());
}

TEST_CASE("title menu: the save list is re-read once after a switch, when the game's own test says idle") {
    using R = SaveListRefresh;
    R r;
    R::Input in;
    in.title = true;
    in.manager = true;
    in.busy = false;
    in.state = R::kRead;                     // the game's list after its boot read (state 4): idle
    in.now_ms = 1000;
    CHECK(r.Step(in) == R::Action::none);    // no switch: nothing asked
    CHECK(r.waiting() == R::Wait::none);
    in.stale = true;
    in.busy = true;                          // the game is reading already: wait for it
    in.state = 2;
    CHECK(r.Step(in) == R::Action::none);
    CHECK(r.pending());
    CHECK(r.waiting() == R::Wait::busy);
    in.stale = false;
    in.busy = false;
    in.state = R::kRead;
    CHECK(r.Step(in) == R::Action::ask);     // idle at state 4 (the case the first run missed): asked once
    CHECK(r.asked());
    in.state = 0;                            // reset, read not begun yet
    CHECK(r.Step(in) == R::Action::none);
    in.busy = true;
    in.state = 1;
    CHECK(r.Step(in) == R::Action::none);
    in.busy = false;
    in.state = R::kRead;
    CHECK(r.Step(in) == R::Action::done);    // read, idle again
    CHECK(r.Step(in) == R::Action::none);
}

TEST_CASE("title menu: the save list waits for the title and the manager, retries a refused reset, gives up") {
    using R = SaveListRefresh;
    R r;
    R::Input in;
    in.stale = true;
    in.busy = false;
    in.state = R::kRead;
    CHECK(r.Step(in) == R::Action::none);    // no title: kept
    CHECK(r.waiting() == R::Wait::title);
    in.stale = false;
    in.title = true;
    CHECK(r.Step(in) == R::Action::none);    // no manager yet
    CHECK(r.waiting() == R::Wait::manager);
    in.manager = true;
    CHECK(r.Step(in) == R::Action::ask);
    r.Refused();                             // the game's reset said not now (a save screen holds the list)
    CHECK(r.pending());
    CHECK(r.Step(in) == R::Action::ask);     // asked again
    in.state = 0;                            // never read
    in.now_ms = R::kSlowMs - 1;
    CHECK(r.Step(in) == R::Action::none);
    in.stale = true;                         // another switch meanwhile
    in.now_ms = R::kSlowMs;
    CHECK(r.Step(in) == R::Action::stopped); // idle and cleared: the read never ran
    in.stale = false;
    in.state = R::kRead;
    CHECK(r.Step(in) == R::Action::ask);     // the later switch: asked again
}

TEST_CASE("title menu: a slow re-read is said once and still ends in done (row 560)") {
    using R = SaveListRefresh;
    R r;
    R::Input in;
    in.title = true;
    in.manager = true;
    in.busy = false;
    in.state = R::kRead;
    in.stale = true;
    in.now_ms = 500;
    CHECK(r.Step(in) == R::Action::ask);
    CHECK(r.asked_ms() == 500);
    in.stale = false;
    in.busy = true;
    in.state = 1;                            // the game still reading (a slow disk)
    in.now_ms = 500 + R::kSlowMs;
    CHECK(r.Step(in) == R::Action::slow);    // said once
    CHECK(r.asked());
    in.busy = false;                         // its own idle test between parts of the read: not cleared, not done
    in.now_ms += 5000;
    CHECK(r.Step(in) == R::Action::none);
    in.busy = true;
    in.now_ms += 60000;
    CHECK(r.Step(in) == R::Action::none);    // not said again, not asked again
    in.busy = false;
    in.state = R::kRead;
    CHECK(r.Step(in) == R::Action::done);    // the late read arranges the title
    CHECK_FALSE(r.asked());
    CHECK(r.Step(in) == R::Action::none);
}

TEST_CASE("title menu: leaving the title ends a watched re-read, a switch meanwhile is still asked") {
    using R = SaveListRefresh;
    R r;
    R::Input in;
    in.title = true;
    in.manager = true;
    in.busy = false;
    in.state = R::kRead;
    in.stale = true;
    CHECK(r.Step(in) == R::Action::ask);
    in.stale = true;                         // another switch while the game reads
    in.busy = true;
    in.state = 2;
    CHECK(r.Step(in) == R::Action::none);
    CHECK(r.Left());                         // a new title set up
    CHECK_FALSE(r.Left());
    in.stale = false;
    in.busy = false;
    in.state = R::kRead;
    CHECK(r.Step(in) == R::Action::ask);     // the later switch: asked on the new title
}

TEST_CASE("title menu: after a re-read the open title gets OpenTitle's buttons for the list (report 124)") {
    // OpenTitle.module (read from the game): with a save BtnNum stops at frame 3, Continue (0001), New Game (0000),
    // Options (0002) on Pa_Button_00..02, sound arrangement 1; without one frame 2, New Game and Options, type 0.
    const TitleArrangement with = ArrangementFor(true);
    CHECK(with.btn_num_frame == 3.0f);
    CHECK(with.sound_type == 1);
    REQUIRE(with.count == 3);
    const char* panes[] = {"Pa_Button_00/T_Btn_00", "Pa_Button_01/T_Btn_00", "Pa_Button_02/T_Btn_00"};
    const char* labels_with[] = {"0001", "0000", "0002"};
    for (std::size_t i = 0; i < with.count; ++i) {
        INFO("button " << i);
        CHECK(std::string(with.texts[i].pane) == panes[i]);
        CHECK(std::string(with.texts[i].label) == labels_with[i]);
    }
    const TitleArrangement without = ArrangementFor(false);
    CHECK(without.btn_num_frame == 2.0f);
    CHECK(without.sound_type == 0);
    REQUIRE(without.count == 2);
    const char* labels_without[] = {"0000", "0002"};
    for (std::size_t i = 0; i < without.count; ++i) {
        INFO("button " << i);
        CHECK(std::string(without.texts[i].pane) == panes[i]);
        CHECK(std::string(without.texts[i].label) == labels_without[i]);
    }
    CHECK(without.texts[2].pane == nullptr);   // (the third button is hidden by the frame: no text set)
    // The frame is the number of buttons shown, as the game's BtnNum animation counts them.
    CHECK(static_cast<std::size_t>(with.btn_num_frame) == with.count);
    CHECK(static_cast<std::size_t>(without.btn_num_frame) == without.count);
}

TEST_CASE("title menu: the open title is arranged on its requests' layout, the screen's +0xf0 then +0x28 (row 193)") {
    // Player logs (row 193): the screen's +0xe0 held the layout + 0xb8 in every game: it is the request queue's slot
    // array, not a layout. The walk the game's update makes: the object at +0xf0, its +0x28.
    const std::uint64_t screen = 0x1000, owner = 0x5000, layout = 0x9d40;
    std::map<std::uint64_t, std::uint64_t> mem{{screen + 0x28, layout}, {screen + 0xe0, layout + 0xb8},
                                               {screen + 0xf0, owner}, {owner + 0x28, layout}};
    const auto read = [&](std::uint64_t a) { const auto it = mem.find(a); return it != mem.end() ? it->second : 0; };
    CHECK(CoopTitleMenu::RequestsLayout(read, screen) == layout);
    CHECK(CoopTitleMenu::RequestsLayout(read, screen) == read(screen + 0x28));   // (ArrangeTitle's check passes)
    CHECK(CoopTitleMenu::RequestsLayout(read, screen) != read(screen + 0xe0));
    mem[screen + 0xf0] = 0;   // (no owner yet: nothing is arranged)
    CHECK(CoopTitleMenu::RequestsLayout(read, screen) == 0);
    CHECK(CoopTitleMenu::RequestsLayout(read, 0) == 0);
    // With the check passing, an empty list gives New Game first again (Geno's #308: Start on a file select mod).
    CHECK(std::string(ArrangementFor(false).texts[0].label) == "0000");
    CHECK(ArrangementFor(false).sound_type == 0);
}

TEST_CASE("title menu: Skip title screen is free solo and held while co-op does anything (patch 0028, report 133)") {
    SkipTitleInput in;   // solo, co-op idle: Longshot's Skip title screen may choose
    CHECK(SkipTitleHold(in) == nullptr);
    for (const int state : {HOS_COOP_STARTING, HOS_COOP_HOSTING, HOS_COOP_JOINING, HOS_COOP_WAIT_HOST, HOS_COOP_CONNECTED,
                            HOS_COOP_FAILED}) {
        SkipTitleInput s;
        s.host_state = state;
        INFO("state " << state);
        CHECK(SkipTitleHold(s) != nullptr);
    }
    SkipTitleInput live;
    live.session_live = true;
    CHECK(std::string(SkipTitleHold(live)) == "a co-op session is live");
    SkipTitleInput coming;
    coming.save_coming = true;
    CHECK(std::string(SkipTitleHold(coming)) == "the host's save is on its way");
    SkipTitleInput wait;
    wait.save_wait = true;
    CHECK(std::string(SkipTitleHold(wait)) == "the host's save is on its way");
    SkipTitleInput host;
    host.host_state = HOS_COOP_HOSTING;
    CHECK(std::string(SkipTitleHold(host)) == "co-op is hosting");
    SkipTitleInput join;
    join.host_state = HOS_COOP_CONNECTED;
    CHECK(std::string(SkipTitleHold(join)) == "co-op is joining");
}

TEST_CASE("title menu: gold_skulltulas (the host's) is read from coop-options.ini, shared without a line") {
    CHECK_FALSE(Options::Read("", "").gold_own);
    CHECK_FALSE(Options::Read("", "gold_skulltulas = shared\r\n").gold_own);
    CHECK_FALSE(Options::Read("", "# gold_skulltulas = own\r\n").gold_own);
    CHECK(Options::Read("", "gold_skulltulas = own\r\n").gold_own);
    Options o;
    std::string coop, options;
    o.gold_own = true;
    o.Write(coop, options);
    CHECK(IniGet(options, "gold_skulltulas") == "own");
    CHECK(Options::Read("", options).gold_own);
    o.gold_own = false;
    o.Write(coop, options);
    CHECK_FALSE(IniGet(options, "gold_skulltulas").has_value());   // (shared: no line)
}

TEST_CASE("title menu: pickups (the host's item pickup rule) is read from coop-options.ini, not shared without a line") {
    CHECK_FALSE(Options::Read("", "").pickups_shared);
    CHECK_FALSE(Options::Read("", "pickups = own\r\n").pickups_shared);
    CHECK_FALSE(Options::Read("", "# pickups = shared\r\n").pickups_shared);
    CHECK(Options::Read("", "pickups = shared\r\n").pickups_shared);
    Options o;
    std::string coop, options;
    o.pickups_shared = true;
    o.Write(coop, options);
    CHECK(IniGet(options, "pickups") == "shared");
    CHECK(Options::Read("", options).pickups_shared);
    o.pickups_shared = false;
    o.Write(coop, options);
    CHECK_FALSE(IniGet(options, "pickups").has_value());   // (not shared: no line)
}

TEST_CASE("title menu: approve_joins (the host's) is read from coop-options.ini, off without a line, kept as written") {
    CHECK_FALSE(Options::Read("", "").approve_joins);
    CHECK_FALSE(Options::Read("", "# approve_joins = on\r\n").approve_joins);
    CHECK_FALSE(Options::Read("", "approve_joins = off\r\n").approve_joins);
    CHECK(Options::Read("", "approve_joins = on\r\n").approve_joins);
    // Unchanged, the line stays as the player wrote it; Co-op settings' Approve joins row writes a change.
    Options o = Options::Read("", "approve_joins = yes\r\n");
    CHECK(o.approve_joins);
    std::string coop, options = "approve_joins = yes\r\n";
    o.Write(coop, options);
    CHECK(IniGet(options, "approve_joins") == "yes");
    o.approve_joins = false;
    o.Write(coop, options);
    CHECK_FALSE(Options::Read("", options).approve_joins);
    o.approve_joins = true;
    o.Write(coop, options);
    CHECK(IniGet(options, "approve_joins") == "on");
}

TEST_CASE("title menu: public_approve_joins (a public game's Approve joins) is on without a line, off is written") {
    CHECK(Options::Read("", "").public_approve_joins);
    CHECK(Options::Read("", "public_approve_joins = on\r\n").public_approve_joins);
    CHECK_FALSE(Options::Read("", "public_approve_joins = off\r\n").public_approve_joins);
    Options o;
    std::string coop, options;
    o.public_approve_joins = false;
    o.Write(coop, options);
    CHECK(IniGet(options, "public_approve_joins") == "off");
    CHECK_FALSE(Options::Read("", options).public_approve_joins);
    o.public_approve_joins = true;
    o.Write(coop, options);
    CHECK(Options::Read("", options).public_approve_joins);
    CHECK_FALSE(IniGet(options, "public_approve_joins").has_value());
}

TEST_CASE("title menu: damage_taken is 100 unless coop-options.ini says one of the steps") {
    CHECK(Options::Read("", "").damage_taken == 100);
    CHECK(Options::Read("", "damage_taken = 75\r\n").damage_taken == 75);
    CHECK(Options::Read("", "damage_taken = 999\r\n").damage_taken == 150);
    CHECK(Options::Read("", "damage_taken = half\r\n").damage_taken == 100);
    Options o = Options::Read("", "");
    o.damage_taken = 50;
    std::string coop, options;
    o.Write(coop, options);
    CHECK(Options::Read(coop, options).damage_taken == 50);
    o.damage_taken = 100;
    o.Write(coop, options);
    CHECK(Options::Read(coop, options).damage_taken == 100);   // (the line is commented out)
}

TEST_CASE("title menu: match_host_mods is on unless coop-options.ini turns it off, and the page's row writes it") {
    CHECK(Options::Read("", "").match_host_mods);
    CHECK_FALSE(Options::Read("", "match_host_mods = off\r\n").match_host_mods);
    const Options base = Options::Read("", "");
    Options o = base;
    std::string coop, options = "color = red\r\n";
    o.match_host_mods = false;
    o.WriteChanges(base, coop, options);
    CHECK(options.find("match_host_mods = off") != std::string::npos);
    CHECK_FALSE(CoopMatchHost::OnIn(options));   // (as the match reads it)
    const Options off = Options::Read(coop, options);
    o = off;
    o.match_host_mods = true;
    o.WriteChanges(off, coop, options);
    CHECK_FALSE(IniGet(options, "match_host_mods").has_value());   // (on, the default: no line)
    CHECK(CoopMatchHost::OnIn(options));
}

TEST_CASE("title menu: auto_rejoin is off unless coop-options.ini turns it on, and the page's row writes it") {
    CHECK_FALSE(Options::Read("", "").auto_rejoin);
    CHECK(Options::Read("", "auto_rejoin = on\r\n").auto_rejoin);
    Options o = Options::Read("", "");
    o.auto_rejoin = true;
    std::string coop, options;
    o.Write(coop, options);
    CHECK(options.find("auto_rejoin = on") != std::string::npos);
    CHECK(Options::Read(coop, options).auto_rejoin);
    o.auto_rejoin = false;
    o.Write(coop, options);
    CHECK_FALSE(Options::Read(coop, options).auto_rejoin);
}

TEST_CASE("title menu: Start, Multiplayer, Options on the game's three, Multiplayer shows Host, Join, Local co-op, Settings") {
    using CoopTitleMenu::MenuFor;
    using CoopTitleMenu::RowOf;
    using CoopTitleMenu::TitleDo;
    // With a save screen mod (one Start) and a save the game's three are Continue, New Game, Options: Start is
    // Continue's own press, Options its own.
    auto l = MenuFor(true, false, true);
    CHECK(l.btn_num_frame == 3);
    CHECK(l.count == 3);
    CHECK(std::string(l.rows[0].label) == "0103");
    CHECK(l.rows[0].action == TitleDo::kGame);
    CHECK(l.rows[1].action == TitleDo::kMultiplayer);
    CHECK(l.rows[2].action == TitleDo::kGame);
    CHECK(l.focus == -1);
    // Without one the game shows New Game and Options: Start is New Game's press, Options the game's own second,
    // Multiplayer on the third slot (Options never decided on another slot: that showed its button pressed first).
    l = MenuFor(false, false, true);
    CHECK(l.btn_num_frame == 3);
    CHECK(std::string(l.rows[0].label) == "0103");
    CHECK(l.rows[0].action == TitleDo::kGame);
    CHECK(std::string(l.rows[1].label) == "0105");
    CHECK(l.rows[1].action == TitleDo::kGame);
    CHECK(l.rows[2].action == TitleDo::kMultiplayer);
    // The submenu: the game's fourth slot shown, all four the module's, the cursor on Host (first). No Back row: B
    // alone goes back.
    for (const bool any : {true, false}) {
        for (const bool one : {true, false}) {
            l = MenuFor(any, true, one);
            CHECK(l.btn_num_frame == 4);
            REQUIRE(l.count == 4);
            CHECK(l.focus == 0);
            const TitleDo actions[] = {TitleDo::kHost, TitleDo::kJoin, TitleDo::kLocal, TitleDo::kSettings};
            const char* words[] = {"Host", "Join", "Local co-op", "Settings"};
            for (int i = 0; i < 4; ++i) {
                CHECK(l.rows[static_cast<std::size_t>(i)].action == actions[i]);
                CHECK(RowOf(l, actions[i]) == i);
                REQUIRE(l.rows[static_cast<std::size_t>(i)].words != nullptr);
                CHECK(std::string(l.rows[static_cast<std::size_t>(i)].words) == words[i]);
                CHECK(std::string(words[i]).size() <= 24);
            }
            CHECK(RowOf(l, TitleDo::kBack) == -1);
            // The title's own rows keep the pack's labels, and B and a page's return find them.
            const auto top = MenuFor(any, false, one);
            CHECK(RowOf(top, TitleDo::kMultiplayer) >= 0);
            for (std::size_t i = 0; i < top.count; ++i) CHECK(top.rows[i].words == nullptr);
        }
    }
    // Every label a row uses is one of the pack's, or the game's own Continue (0001) and New Game (0000). Only a row
    // with live words may have none.
    for (const bool any : {true, false}) {
        for (const bool sub : {true, false}) {
            for (const bool one : {true, false}) {
                for (const bool live : {true, false}) {
                    const auto look = MenuFor(any, sub, one, live);
                    for (std::size_t i = 0; i < look.count; ++i) {
                        if (look.rows[i].label == nullptr) {
                            CHECK(look.rows[i].words != nullptr);
                            continue;
                        }
                        const std::string label = look.rows[i].label;
                        bool known = label == "0000" || label == "0001";
                        for (const auto& [id, text] : CoopTitleMenu::kMenuLabels) known = known || label == id;
                        CHECK(known);
                    }
                }
            }
        }
    }
}

TEST_CASE("title menu: Multiplayer's words go on as live texts, a pack without them keeps today's rows") {
    using CoopTitleMenu::MenuFor;
    using CoopTitleMenu::PutRowTexts;
    using CoopTitleMenu::TitleDo;
    std::vector<std::string> put;
    const auto pack = [&](std::size_t i, const char* label) {
        put.push_back(std::to_string(i) + " pack " + label);
        return true;
    };
    using CoopTitleMenu::LiveText;
    const auto live = [&](std::size_t i, const char* words) {
        put.push_back(std::to_string(i) + " live " + words);
        return LiveText::kSet;
    };
    auto r = PutRowTexts(MenuFor(true, true, false), live, pack);
    CHECK(r.set == 4);
    CHECK_FALSE(r.no_live);
    CHECK(put == std::vector<std::string>{"0 live Host", "1 live Join", "2 live Local co-op", "3 live Settings"});
    // A live text refused (no placeholder in the pack): said at once, nothing more put; the caller takes the pack's rows.
    put.clear();
    r = PutRowTexts(MenuFor(true, true, false), [](std::size_t, const char*) { return LiveText::kMissing; }, pack);
    CHECK(r.no_live);
    CHECK_FALSE(r.failed);
    CHECK(put.empty());
    // A live text that failed this time only (no scratch memory yet, a game call refused): not an older pack. The live
    // rows stay (no_live false), the other rows still go on, and the caller tries again.
    r = PutRowTexts(MenuFor(true, true, false),
                    [&](std::size_t i, const char* words) {
                        if (i == 1) return LiveText::kFailed;
                        put.push_back(std::to_string(i) + " live " + words);
                        return LiveText::kSet;
                    },
                    pack);
    CHECK_FALSE(r.no_live);
    CHECK(r.failed);
    CHECK(r.set == 3);
    CHECK(put == std::vector<std::string>{"0 live Host", "2 live Local co-op", "3 live Settings"});
    put.clear();
    const auto old = MenuFor(true, true, false, false);
    r = PutRowTexts(old, live, pack);
    CHECK_FALSE(r.no_live);
    CHECK(put == std::vector<std::string>{"0 pack 0101", "1 pack 0100", "2 pack 0102", "3 pack 0106"});
    CHECK(old.rows[0].action == TitleDo::kJoin);
    CHECK(old.rows[1].action == TitleDo::kHost);
    CHECK(old.rows[2].action == TitleDo::kSettings);
    CHECK(old.rows[3].action == TitleDo::kBack);
}

TEST_CASE("title menu: without a save screen mod, New Game stays reachable (playing alone)") {
    using CoopTitleMenu::MenuFor;
    using CoopTitleMenu::RowOf;
    using CoopTitleMenu::TitleDo;
    // A save: Continue, New Game and Options each the game's own press (its buttons 0, 1 and 2), Multiplayer in the
    // fourth slot (the module's row, the A kept).
    auto l = MenuFor(true, false, false);
    CHECK(l.btn_num_frame == 4);
    REQUIRE(l.count == 4);
    CHECK(std::string(l.rows[0].label) == "0001");
    CHECK(l.rows[0].action == TitleDo::kGame);
    CHECK(std::string(l.rows[1].label) == "0000");
    CHECK(l.rows[1].action == TitleDo::kGame);
    CHECK(std::string(l.rows[2].label) == "0105");
    CHECK(l.rows[2].action == TitleDo::kGame);
    CHECK(l.rows[3].action == TitleDo::kMultiplayer);
    CHECK(RowOf(l, TitleDo::kMultiplayer) == 3);   // (Back and B put the cursor there)
    // No save: New Game (the game's first), Options (its second), Multiplayer on the third slot.
    l = MenuFor(false, false, false);
    CHECK(l.btn_num_frame == 3);
    REQUIRE(l.count == 3);
    CHECK(std::string(l.rows[0].label) == "0000");
    CHECK(l.rows[0].action == TitleDo::kGame);
    CHECK(l.rows[1].action == TitleDo::kGame);
    CHECK(l.rows[2].action == TitleDo::kMultiplayer);
    CHECK(RowOf(l, TitleDo::kMultiplayer) == 2);
    CHECK(RowOf(l, TitleDo::kHost) == -1);
}

TEST_CASE("title menu: an A on the game's own rows and Options is the player's, the module's rows are not") {
    using CoopTitleMenu::MenuFor;
    using CoopTitleMenu::PlayersOwn;
    using CoopTitleMenu::TitleDo;
    CHECK_FALSE(PlayersOwn(nullptr));
    for (const bool any : {true, false}) {
        for (const bool one : {true, false}) {
            const auto top = MenuFor(any, false, one);
            for (std::size_t i = 0; i < top.count; ++i) {
                CHECK(PlayersOwn(&top.rows[i]) == (top.rows[i].action != TitleDo::kMultiplayer));
            }
            const auto sub = MenuFor(any, true, one);
            for (std::size_t i = 0; i < sub.count; ++i) {
                CHECK_FALSE(PlayersOwn(&sub.rows[i]));   // (Host in the first place too: not the game's Continue)
            }
        }
    }
}

TEST_CASE("title menu: list_room is off unless coop-options.ini turns it on, and it is written back") {
    using CoopTitleMenu::Options;
    CHECK_FALSE(Options::Read("", "").list_room);
    Options o = Options::Read("", "list_room = on\r\n");
    CHECK(o.list_room);
    std::string coop, options = "relay = relay.example:27600\r\n";
    o.list_room = true;
    o.Write(coop, options);
    CHECK(Options::Read(coop, options).list_room);
    o.list_room = false;
    o.Write(coop, options);
    CHECK_FALSE(Options::Read(coop, options).list_room);
    CHECK(options.find("relay = relay.example:27600") != std::string::npos);   // (the other lines kept)
}

TEST_CASE("title menu: public_game (the Host view's Private / Public choice) is private unless chosen, and remembered") {
    using CoopTitleMenu::Options;
    CHECK_FALSE(Options::Read("", "").public_game);   // private: the default
    CHECK(Options::Read("", "public_game = on\r\n").public_game);
    Options o = Options::Read("", "");
    std::string coop, options;
    o.public_game = true;
    o.Write(coop, options);
    CHECK(Options::Read(coop, options).public_game);
    o.public_game = false;
    o.Write(coop, options);
    CHECK_FALSE(Options::Read(coop, options).public_game);
    CHECK_FALSE(CoopTitleMenu::IniGet(options, "public_game").has_value());   // (the line is commented out, as others)
}

TEST_CASE("title menu: a ready room name for a public game is a word, a dash and four digits") {
    using CoopTitleMenu::Options;
    for (std::uint64_t seed = 0; seed < 200; ++seed) {
        const std::string n = Options::RandomRoomName(seed);
        const auto dash = n.find('-');
        REQUIRE(dash != std::string::npos);
        CHECK(n.size() == dash + 5);
        for (std::size_t i = 0; i < dash; ++i) CHECK((n[i] >= 'a' && n[i] <= 'z'));
        for (std::size_t i = dash + 1; i < n.size(); ++i) CHECK((n[i] >= '0' && n[i] <= '9'));
    }
    CHECK(Options::RandomRoomName(1) != Options::RandomRoomName(2));
}

namespace {
PlayerChoice::Pad TitlePad(std::uint64_t buttons, int focused, bool coop_row = false) {
    PlayerChoice::Pad p;
    p.buttons = buttons;
    p.title_up = true;
    p.focused = focused;
    p.on_coop_row = coop_row;
    return p;
}
constexpr std::uint64_t kPadA = PlayerChoice::kA;
}  // namespace

TEST_CASE("title menu: the player's own A drops the pending switch, on the A's edge only") {
    // (seen before a code mod's hold: Save Profiles' file select takes this A, so it is the only place it shows)
    PlayerChoice c;
    CHECK(c.Step(1000, TitlePad(kPadA, 0)).picks_file);
    CHECK_FALSE(c.Step(1016, TitlePad(kPadA, 0)).picks_file);   // held: no new edge
    CHECK_FALSE(c.Step(1032, TitlePad(0, 0)).picks_file);
    CHECK(c.Step(1048, TitlePad(kPadA, 2)).picks_file);         // Options or New Game: the player's own too
    c.Step(1064, TitlePad(0, 0));
    CHECK_FALSE(c.Step(1080, TitlePad(kPadA, 4, true)).picks_file);   // Host / Join / Settings: our menu
    c.Step(1096, TitlePad(0, 0));
    CHECK_FALSE(c.Step(1112, TitlePad(kPadA, -1)).picks_file);  // no button focused
    c.Step(1128, TitlePad(0, 0));
    PlayerChoice::Pad off = TitlePad(kPadA, 0);
    off.title_up = false;
    CHECK_FALSE(c.Step(1144, off).picks_file);                  // not the title
    c.Step(1160, TitlePad(0, 0));
    CHECK_FALSE(c.Step(1176, TitlePad(1ull << 1, 0)).picks_file);   // B is not a choice
}

TEST_CASE("title menu: the player's choice window: only the first button, kWindowMs, renewed by a later A") {
    PlayerChoice c;
    CHECK_FALSE(c.Lately(500));
    c.Step(1000, TitlePad(kPadA, 2));   // Options: drops the switch but is no choice of a file to load
    CHECK_FALSE(c.Lately(1001));
    c.Step(1016, TitlePad(0, 2));
    c.Step(1032, TitlePad(kPadA, 4, true));   // a co-op row in the first place (the title's own menu: Host)
    CHECK_FALSE(c.Lately(1033));
    c.Step(1048, TitlePad(0, 0));
    const auto seen = c.Step(2000, TitlePad(kPadA, 0));
    CHECK(seen.window_opened);
    CHECK(c.Lately(2000));
    CHECK(c.Lately(2000 + PlayerChoice::kWindowMs - 1));
    CHECK_FALSE(c.Lately(2000 + PlayerChoice::kWindowMs));
    c.Step(3000, TitlePad(0, 0));
    CHECK_FALSE(c.Step(4000, TitlePad(kPadA, 0)).window_opened);   // (inside the window: renewed, not new)
    CHECK(c.Lately(4000 + PlayerChoice::kWindowMs - 1));
    PlayerChoice z;
    z.Step(0, TitlePad(kPadA, 0));   // a clock at 0 still counts
    CHECK(z.Lately(0));
}

TEST_CASE("title menu: the player's choice window ends in the game, on a join and on Clear") {
    PlayerChoice c;
    c.Step(1000, TitlePad(kPadA, 0));
    PlayerChoice::Pad away = TitlePad(kPadA, 0);   // (Save Profiles' file select over the title, A still held)
    away.title_up = false;
    c.Step(1100, away);
    CHECK(c.Lately(1100));   // the title out of sight alone does not end it
    PlayerChoice::Pad in_game = TitlePad(0, -1);
    in_game.title_up = false;
    in_game.in_game = true;
    c.Step(5000, in_game);   // the load came: a return to the title later is a new choice
    CHECK_FALSE(c.Lately(5001));
    c.Step(9000, TitlePad(kPadA, 0));
    CHECK(c.Lately(9001));
    c.Clear();               // a join begun after the A, or the host's save offered again (backed out of the pick)
    CHECK_FALSE(c.Lately(9002));
}

TEST_CASE("title menu: an A on Host in the Multiplayer submenu (the game's Continue place) opens no choice window") {
    // (CoopTitle::OnCoopRow: in the title's own menu, a row that is not the player's own is a co-op row)
    using CoopTitleMenu::MenuFor;
    using CoopTitleMenu::PlayersOwn;
    for (const bool one : {true, false}) {
        PlayerChoice c;
        const auto sub = MenuFor(true, true, one);
        const auto seen = c.Step(1000, TitlePad(kPadA, 0, !PlayersOwn(&sub.rows[0])));
        CHECK_FALSE(seen.picks_file);
        CHECK_FALSE(c.Lately(1001));
        c.Step(1016, TitlePad(0, 0));
        const auto top = MenuFor(true, false, one);
        CHECK(c.Step(1032, TitlePad(kPadA, 0, !PlayersOwn(&top.rows[0]))).window_opened);   // Continue / Start
        c.Clear();
        c.Step(1048, TitlePad(0, 1));
        const int multiplayer = CoopTitleMenu::RowOf(top, CoopTitleMenu::TitleDo::kMultiplayer);
        CHECK_FALSE(c.Step(1064, TitlePad(kPadA, multiplayer, true)).picks_file);
    }
}

TEST_CASE("title menu: the relay and the room name: written when set, the kit's default needs no line") {
    Options o;
    CHECK(o.relay == kDefaultRelay);   // (the project's own relay, built in)
    CHECK(Options::Read("", "relay =\r\n").relay == kDefaultRelay);   // (an empty line: never no relay)
    std::string c, opt = "relay = old.example.net:27530\r\nrelay_room = old-room\r\n";
    o = Options::Read("", opt);
    CHECK(o.relay == "old.example.net:27530");
    CHECK(o.relay_room == "old-room");
    o.relay = "relay.example.net";
    o.relay_room = "forest-gang";
    o.Write(c, opt);
    CHECK(IniGet(opt, "relay") == "relay.example.net");
    CHECK(IniGet(opt, "relay_room") == "forest-gang");
    o.relay = kDefaultRelay;
    o.relay_room.clear();
    o.Write(c, opt);
    CHECK_FALSE(IniGet(opt, "relay").has_value());
    CHECK_FALSE(IniGet(opt, "relay_room").has_value());
    CHECK(Options::Read("", opt).relay == kDefaultRelay);
    CHECK(RoomNameOk("forest-gang"));
    CHECK(RoomNameOk(""));
    CHECK_FALSE(RoomNameOk("ab"));
    CHECK_FALSE(RoomNameOk("has space"));
    CHECK_FALSE(RoomNameOk(std::string(25, 'a')));
    CHECK(RelayOk("relay.example.net:27530"));
    CHECK(RelayOk(""));
    CHECK_FALSE(RelayOk("has space"));
    CHECK(RelayOk("relay.example.net"));
    CHECK(RelayOk("10.0.0.2:1"));
    CHECK(RelayOk("relay-1.example.net:65535"));
    CHECK_FALSE(RelayOk("relay.example.net:0"));       // (a port from 1 to 65535)
    CHECK_FALSE(RelayOk("relay.example.net:65536"));
    CHECK_FALSE(RelayOk("relay.example.net:"));
    CHECK_FALSE(RelayOk("relay.example.net:27x30"));
    CHECK_FALSE(RelayOk(":27530"));                    // (no host)
    CHECK_FALSE(RelayOk("relay_example.net"));         // (the server's host letters: letters, digits, . and -)
    CHECK_FALSE(RelayOk("a:b:27530"));
}

TEST_CASE("title menu: a host's relay line goes out with its join password, so a paste joins (private-lobby-fix)") {
    const std::string room = "Drumstick@159.54.182.85:27530";
    const std::string password = "KQ7MZ3XAHN4PWR8TBC2D";
    const std::string line = RelayShareLine(room, password);
    CHECK(line == room + " " + password);
    const auto target = ReadJoin(line, {});
    const auto* address = std::get_if<JoinAddress>(&target);
    REQUIRE(address != nullptr);
    CHECK(address->server == room);
    CHECK(address->password == password);
    // The join code's line too; an invite code (it holds its password) and empty parts as they are.
    CHECK(RelayShareLine("ABCD-EFGH@159.54.182.85:27530", password) == "ABCD-EFGH@159.54.182.85:27530 " + password);
    CHECK(RelayShareLine("ABCDE-FGHJK-LMNPQ", password) == "ABCDE-FGHJK-LMNPQ");
    CHECK(RelayShareLine(room, "") == room);
    CHECK(RelayShareLine("", password).empty());
    CHECK(RelayShareLine(room, "two words") == room);   // (no password Join could read back: none)
    // A public game's line: its password is the room's own, and it joins the same way.
    CHECK(RelayShareLine(" games@159.54.182.85 ", "pub-abc") == "games@159.54.182.85 pub-abc");
    // The line an older host copied: a room or code with its relay and nothing after it.
    CHECK(RelayLineWithoutPassword(room));
    CHECK(RelayLineWithoutPassword("  abcd-efgh@relay.example.net "));
    CHECK_FALSE(RelayLineWithoutPassword(line));
    CHECK_FALSE(RelayLineWithoutPassword("192.168.1.20:27510"));
    CHECK_FALSE(RelayLineWithoutPassword("mypc"));
    CHECK_FALSE(RelayLineWithoutPassword("bad room@relay"));
    // The Host page's Code row shows the bare line (never a letter of the password: ShownCode keeps the line's ends);
    // only the clipboard's has the password after it.
    CHECK(HostShareText(room, "ABCD-EFGH@159.54.182.85:27530", "", password, false) == room);
    CHECK(HostShareText(room, "ABCD-EFGH@159.54.182.85:27530", "", password, true) == line);
    CHECK(HostShareText("", "ABCD-EFGH@1.2.3.4", "INVITE", password, false) == "ABCD-EFGH@1.2.3.4");
    CHECK(HostShareText("", "ABCD-EFGH@1.2.3.4", "INVITE", password, true) == "ABCD-EFGH@1.2.3.4 " + password);
    CHECK(HostShareText("", "", "ABCDE-FGHJK", password, true) == "ABCDE-FGHJK");   // (the invite holds it already)
    CHECK(HostShareText("", "", "", password, true).empty());
    CHECK(HostShareText(room, "", "", password, false).find(password.substr(password.size() - 8)) == std::string::npos);
    // fix-copy-code-wrong-0143: a Copy row puts the code its row shows on the clipboard, never the invite code while a
    // relay line is shown (the copied text starts with the shown one), and its note names that code.
    const auto same = [&password](const std::string& r, const std::string& c, const std::string& i) {
        const std::string shown = HostShareText(r, c, i, password, false);
        const std::string copied = HostShareText(r, c, i, password, true);
        CHECK(copied.rfind(shown, 0) == 0);
        CHECK((copied == "INVITE") == (r.empty() && c.empty()));
    };
    same(room, "ABCD-EFGH@1.2.3.4", "INVITE");
    same("", "ABCD-EFGH@1.2.3.4", "INVITE");
    same("", "", "INVITE");
    CHECK(std::string(HostShareWords(room, "ABCD-EFGH@1.2.3.4")) == "room name");
    CHECK(std::string(HostShareWords(" ", "ABCD-EFGH@1.2.3.4")) == "join code");
    CHECK(std::string(HostShareWords("", "")) == "invite code");
}

TEST_CASE("title menu: a join address needs a name lookup only for a name (rows 1046, 980, 833)") {
    CHECK(NeedsNameLookup("mypc"));
    CHECK(NeedsNameLookup("forest-gang"));
    CHECK(NeedsNameLookup("mypc:27511"));
    CHECK(NeedsNameLookup(" friend.example.net "));
    CHECK_FALSE(NeedsNameLookup("192.168.1.20"));
    CHECK_FALSE(NeedsNameLookup("127.0.0.1:27600"));
    CHECK_FALSE(NeedsNameLookup("forest-gang@relay.example.net:27530"));   // (the relay's thread looks it up)
    CHECK_FALSE(NeedsNameLookup(""));
    CHECK_FALSE(NeedsNameLookup(":27511"));
    CHECK_FALSE(NeedsNameLookup("S-031G002RERX1F"));   // (a Steam code: the Steam join, no lookup)
}

// fix-steam-code-tab-join-0151: the Multiplayer tab's Join line of a Steam code (pasted alone, with its password, or
// a Steam friend's row) reads as its Steam code and password: no bare name, no lookup, so HostMenu's Steam join.
TEST_CASE("title menu: a Steam code Join line is the Steam join, never a room on the relay") {
    for (const char* line : {"S-031G002RERX1F Forest7", " S-031G002RERX1F  Forest7 ", "S-01G00000ABCDE"}) {
        CAPTURE(line);
        CHECK_FALSE(BareJoinName(line).has_value());
        const auto t = ReadJoin(line, {});
        REQUIRE(std::holds_alternative<JoinAddress>(t));
        const auto& a = std::get<JoinAddress>(t);
        CHECK(CoopSteamLink::IsSteamCode(a.server));
        CHECK_FALSE(NeedsNameLookup(a.server));
    }
    CHECK(std::get<JoinAddress>(ReadJoin("S-031G002RERX1F Forest7", {})).password == "Forest7");
}

TEST_CASE("title menu: a bare Join name is a PC or a room, and its line through the relay") {
    CHECK(BareJoinName("mypc") == "mypc");
    CHECK(BareJoinName("forest-gang kokiri") == "forest-gang");
    CHECK(BareJoinName("  DESKTOP-4F2A9 ") == "DESKTOP-4F2A9");
    CHECK_FALSE(BareJoinName("192.168.1.20 kokiri").has_value());   // (a dot: an address)
    CHECK_FALSE(BareJoinName("mypc:27511").has_value());            // (a port: a PC)
    CHECK_FALSE(BareJoinName("forest-gang@relay.example.net").has_value());
    CHECK_FALSE(BareJoinName("pc").has_value());                    // (too short for a room: a PC only)
    CHECK_FALSE(BareJoinName("").has_value());
    // fix-steam-code-tab-join-0151: a Steam code is never a bare name (it was joined as "S-<code>@relay", no room there)
    CHECK_FALSE(BareJoinName("S-031G002RERX1F").has_value());
    CHECK_FALSE(BareJoinName("  S-031G002RERX1F Forest7 ").has_value());   // (with the host's password)
    CHECK_FALSE(BareJoinName("s-031g002rerx1f").has_value());
    CHECK(BareJoinName("S-forest").has_value());   // (a room that only starts like one: still a room)
    CHECK(RoomJoinLine("forest-gang kokiri", "relay.example.net:27530") == "forest-gang@relay.example.net:27530 kokiri");
    CHECK(RoomJoinLine("forest-gang", " relay.example.net ") == "forest-gang@relay.example.net");
    // (the room line is one ReadJoin takes, and that the relay join reads)
    const auto t = ReadJoin(RoomJoinLine("forest-gang kokiri", "relay.example.net:27530"), {});
    REQUIRE(std::holds_alternative<JoinAddress>(t));
    CHECK(std::get<JoinAddress>(t).server == "forest-gang@relay.example.net:27530");
    CHECK(std::get<JoinAddress>(t).password == "kokiri");
}

TEST_CASE("title menu: a public game's line (coop_server --list-rooms, the launcher's Join) is one Paste code and join takes") {
    // (the password the game's own list makes for a public room; nobody types it)
    const std::string password = coop::protocol::public_join_password("Forest-Gang");
    const std::string line = "Forest-Gang@relay.example.net:27530 " + password;
    CHECK(OneLine(line) == line);
    CHECK_FALSE(RelayLineWithoutPassword(line));
    CHECK_FALSE(BareJoinName(line).has_value());
    const auto t = ReadJoin(line, {});
    REQUIRE(std::holds_alternative<JoinAddress>(t));
    CHECK(std::get<JoinAddress>(t).server == "Forest-Gang@relay.example.net:27530");
    CHECK(std::get<JoinAddress>(t).password == password);
    CHECK_FALSE(NeedsNameLookup(std::get<JoinAddress>(t).server));
}

TEST_CASE("title menu: an unchanged relay or room name line is kept as the player wrote it") {
    std::string c, opt = "relay=old.example.net:27530   # my friend's\r\nrelay_room = old-room ; ours\r\n";
    Options o = Options::Read("", opt);
    CHECK(o.relay == "old.example.net:27530");
    CHECK(o.relay_room == "old-room");
    o.pvp = true;   // (something else changes: the relay lines stay as they were)
    o.Write(c, opt);
    CHECK(opt.find("relay=old.example.net:27530   # my friend's\r\n") != std::string::npos);
    CHECK(opt.find("relay_room = old-room ; ours\r\n") != std::string::npos);
    o.relay_room = "new-room";   // (a changed one is written)
    o.Write(c, opt);
    CHECK(IniGet(opt, "relay_room") == "new-room");
    CHECK(opt.find("relay=old.example.net:27530   # my friend's\r\n") != std::string::npos);
}

TEST_CASE("title menu: a player's own settings over the shared kit's, and back into both files") {
    // (local co-op's local-players\playerN and Nucleus instances: coop-player.ini beside the game, the kit's file shared)
    CHECK(PlayerKey("LICHII_COOP_PAD"));
    CHECK(PlayerKey("LICHII_COOP_AIM_STICK"));
    {   // design-n64-aim-stick-0152: player 1's line in the kit never counts in game 2; game 2's own never changes player 1's
        const std::string shared = "race = on\r\nLICHII_COOP_AIM_STICK=on,off,off,off\r\n";
        std::string text = WithPlayerOptions(shared, "");
        CHECK(Options::Read("", text).aim_stick == CoopAimStick::Modes{});
        const Options base = Options::Read("", text);
        Options changed = base;
        changed.aim_stick[0] = CoopAimStick::Mode::kInverted;
        std::string coop, kit_file = shared, own;
        changed.WriteChanges(base, coop, text);
        SplitPlayerOptions(text, kit_file, own);
        CHECK(kit_file == shared);
        CHECK(IniGet(own, "LICHII_COOP_AIM_STICK") == "inverted,off,off,off");
        CHECK(Options::Read("", WithPlayerOptions(kit_file, own)).aim_stick[0] == CoopAimStick::Mode::kInverted);
        CHECK(Options::Read("", kit_file).aim_stick[0] == CoopAimStick::Mode::kOn);
    }
    CHECK(PlayerKey("LICHII_COOP_KEYBOARD"));
    CHECK(PlayerKey("color"));
    CHECK(PlayerKey("look_hat"));
    CHECK_FALSE(PlayerKey("auto_rejoin"));
    CHECK_FALSE(PlayerKey("LICHII_COOP_MAP"));

    const std::string kit = "auto_rejoin = on\r\ncolor = red\r\nLICHII_COOP_PAD=1\r\nLICHII_COOP_MAP=1\r\n";
    // No coop-player.ini lines: the kit's player keys are another player's, so they do not count here.
    const std::string bare = WithPlayerOptions(kit, "");
    CHECK(IniGet(bare, "auto_rejoin") == "on");
    CHECK_FALSE(IniGet(bare, "color").has_value());
    CHECK_FALSE(IniGet(bare, "LICHII_COOP_PAD").has_value());
    CHECK(IniGet(bare, "LICHII_COOP_MAP") == "1");

    const std::string mine = "LICHII_COOP_PAD=3\r\ncolor = blue\r\nlook_hat = green\r\n";
    std::string merged = WithPlayerOptions(kit, mine);
    CHECK(IniGet(merged, "LICHII_COOP_PAD") == "3");
    CHECK(IniGet(merged, "color") == "blue");
    CHECK(IniGet(merged, "look_hat") == "green");
    CHECK(IniGet(merged, "auto_rejoin") == "on");

    // The game edits the merged text (a shared setting and the player's own), then splits it back.
    merged = IniSet(merged, "auto_rejoin", "off", true);
    merged = IniSet(merged, "LICHII_COOP_PAD", "2", false);
    merged = IniUnset(merged, "look_hat");
    std::string kit_out = kit, player_out;
    SplitPlayerOptions(merged, kit_out, player_out);
    CHECK(IniGet(kit_out, "auto_rejoin") == "off");          // the shared one reaches the kit (every game)
    CHECK(IniGet(kit_out, "color") == "red");                // the kit's own player lines stay as they were
    CHECK(IniGet(kit_out, "LICHII_COOP_PAD") == "1");
    CHECK(IniGet(kit_out, "LICHII_COOP_MAP") == "1");
    CHECK(kit_out.find("look_hat") == std::string::npos);   // (never the kit's: not even a commented line is left there)
    CHECK(kit_out.find("auto_rejoin = off\r\ncolor = red\r\nLICHII_COOP_PAD=1\r\n") == 0);   // (in place, as it was)
    CHECK(IniGet(player_out, "LICHII_COOP_PAD") == "2");     // the player's go to coop-player.ini
    CHECK(IniGet(player_out, "color") == "blue");
    CHECK_FALSE(IniGet(player_out, "look_hat").has_value());
    CHECK_FALSE(IniGet(player_out, "auto_rejoin").has_value());
    CHECK(player_out.find("LICHII_COOP_PAD=2\r\n") != std::string::npos);   // (the kit's KEY=value form for switches)
    CHECK(player_out.find("color = blue\r\n") != std::string::npos);
    // Read again, the split files give the same settings.
    const std::string again = WithPlayerOptions(kit_out, player_out);
    CHECK(IniGet(again, "LICHII_COOP_PAD") == "2");
    CHECK(IniGet(again, "auto_rejoin") == "off");
    CHECK(IniGet(again, "color") == "blue");
}

TEST_CASE("title menu: design-local-coop-remember-0143 P3: view options are a game's own, else the kit's") {
    // (a player: "have the games remember their individual squadala ... settings": games 2-4 keep their own HUD, map
    // and chat-key choices in coop-player.ini; one that never changed one follows the kit's; game 1 has no such file)
    for (const char* k : {"LICHII_COOP_HUD", "LICHII_COOP_CHAT_KEY", "LICHII_COOP_SHOW_PLAYERS", "LICHII_COOP_MAP",
                          "LICHII_COOP_MAP_NAMES"}) {
        CHECK(ViewKey(k));
        CHECK_FALSE(PlayerKey(k));
    }
    CHECK_FALSE(ViewKey("LICHII_COOP_TUNICS"));   // (the kit's scripts read it too: shared)
    CHECK_FALSE(ViewKey("LICHII_COOP_PAD"));
    CHECK_FALSE(ViewKey("pvp"));

    const std::string kit = "pvp = on\r\nLICHII_COOP_HUD=0\r\nLICHII_COOP_MAP=0\r\n";
    // Merge: no line of the game's own = the kit's lines as they are.
    CHECK(WithPlayerOptions(kit, "").find("LICHII_COOP_HUD=0\r\nLICHII_COOP_MAP=0\r\n") != std::string::npos);
    // Merge: the game's own line wins.
    const std::string own_before = "LICHII_COOP_PAD=2\r\nLICHII_COOP_HUD=1\r\n";
    std::string merged = WithPlayerOptions(kit, own_before);
    CHECK(IniGet(merged, "LICHII_COOP_HUD") == "1");
    CHECK(IniGet(merged, "LICHII_COOP_MAP") == "0");
    CHECK(IniGet(merged, "LICHII_COOP_PAD") == "2");

    // Split: game 2 turns the map's players on (WriteChanges unsets the line: the default) and chat to F2.
    merged = IniUnset(merged, "LICHII_COOP_MAP");
    merged = IniSet(merged, "LICHII_COOP_CHAT_KEY", "F2", false);
    std::string kit_out = kit, player_out = own_before;
    SplitPlayerOptions(merged, kit_out, player_out);
    CHECK(kit_out == kit);   // the other games are unchanged
    CHECK(IniGet(player_out, "LICHII_COOP_MAP") == "1");        // (now another value than the kit's: its own, written as on)
    CHECK(IniGet(player_out, "LICHII_COOP_CHAT_KEY") == "F2");
    CHECK(IniGet(player_out, "LICHII_COOP_HUD") == "1");        // (it had it: stays its own)
    CHECK(IniGet(player_out, "LICHII_COOP_PAD") == "2");
    CHECK_FALSE(IniGet(player_out, "LICHII_COOP_MAP_NAMES").has_value());   // (never changed: follows the kit)
    CHECK_FALSE(IniGet(player_out, "LICHII_COOP_SHOW_PLAYERS").has_value());
    CHECK(player_out.find("LICHII_COOP_CHAT_KEY=F2\r\n") != std::string::npos);   // (the kit's KEY=value form)
    // Read again: the same settings; a later kit change reaches only what the game never made its own.
    const std::string kit_later = IniSet(IniSet(kit_out, "LICHII_COOP_MAP_NAMES", "0", false), "LICHII_COOP_HUD", "0", false);
    const std::string again = WithPlayerOptions(kit_later, player_out);
    CHECK(IniGet(again, "LICHII_COOP_MAP") == "1");
    CHECK(IniGet(again, "LICHII_COOP_CHAT_KEY") == "F2");
    CHECK(IniGet(again, "LICHII_COOP_HUD") == "1");
    CHECK(IniGet(again, "LICHII_COOP_MAP_NAMES") == "0");

    // Split with nothing changed and no own view lines: the kit's text byte for byte, no view line in coop-player.ini.
    const std::string kit_crlf = "# kit\r\nLICHII_COOP_HUD=0\r\n# LICHII_COOP_MAP=0\r\nrace = on\r\n";
    std::string k2 = kit_crlf, p2;
    SplitPlayerOptions(WithPlayerOptions(kit_crlf, ""), k2, p2);
    CHECK(k2 == kit_crlf);
    for (const char* k : {"LICHII_COOP_HUD", "LICHII_COOP_CHAT_KEY", "LICHII_COOP_SHOW_PLAYERS", "LICHII_COOP_MAP",
                          "LICHII_COOP_MAP_NAMES"}) {
        CHECK_FALSE(IniGet(p2, k).has_value());
    }
    // Game 2 changes a shared rule: it reaches the kit; its view keys stay as they were.
    std::string k3 = kit, p3 = "LICHII_COOP_HUD=1\r\n";
    SplitPlayerOptions(IniSet(WithPlayerOptions(kit, p3), "pvp", "off", true), k3, p3);
    CHECK(IniGet(k3, "pvp") == "off");
    CHECK(IniGet(k3, "LICHII_COOP_HUD") == "0");
    CHECK(IniGet(p3, "LICHII_COOP_HUD") == "1");
}

TEST_CASE("title menu: fix-local-controller-fov: a Longshot 4 game's coop-player.ini is its profile's, not the module home's") {
    // (owner 0.14.0 rc1, 2026-12-08: "my controller is controlling both instances". Game 2's log: "coop: controller
    // auto, keyboard focus" while profileB\squadala\coop-player.ini said LICHII_COOP_PAD=2, LICHII_COOP_KEYBOARD=off:
    // the module looked beside the module home, which every profile's game shares, and found no player file.)
    const std::filesystem::path home = std::filesystem::path("C:/Squadala/longshot-4.1.0") / "squadala";
    const std::filesystem::path prof_b = std::filesystem::path("C:/Squadala") / "profileB";
    CHECK(PlayerOptionsDir(home, prof_b) == prof_b / "squadala");   // (local-coop.ps1 Write-KitLocalPlayer's $Inst)
    CHECK(PlayerOptionsDir(home, std::filesystem::path("C:/Squadala") / "profile") ==
          std::filesystem::path("C:/Squadala") / "profile" / "squadala");   // (game 1: none there, the kit's file alone)
    // v3 (no LONGSHOT_PROFILE): beside the game, local-players\playerN or a Nucleus instance, as before.
    const std::filesystem::path v3 = std::filesystem::path("C:/kit/hookshot/game/local-players") / "player2";
    CHECK(PlayerOptionsDir(v3, std::filesystem::path()) == v3);
}

TEST_CASE("title menu: each of Multiplayer's rows has a hint that fits the title's line") {
    using namespace CoopTitleMenu;
    for (const bool live : {true, false}) {
        const auto sub = MenuFor(true, true, false, live);
        for (std::size_t i = 0; i < sub.count; ++i) {
            REQUIRE(MenuHint(sub.rows[i].action) != nullptr);
            // (within the hint pane's live text, and no longer than the Multiplayer page's Host help line, 135)
            CHECK(std::string(MenuHint(sub.rows[i].action)).size() <= 135);
        }
    }
}

TEST_CASE("title menu: fix-rejoin-port-0152: the start settings' game is joined again on its own port") {
    CHECK(StartJoinLine("192.0.2.7", 27600, "abc123") == "192.0.2.7:27600 abc123");
    CHECK(StartJoinLine("192.0.2.7", kDefaultPort, "") == "192.0.2.7");   // (as the Join page writes it)
    CHECK(StartJoinLine("my-pc", 27600, "") == "my-pc:27600");
    CHECK(StartJoinLine("192.0.2.7", 27600, "two words") == "192.0.2.7:27600");
    CHECK(StartJoinLine("", 27600, "abc123").empty());
    CHECK(StartJoinLine("::1", 27600, "").empty());   // (no IPv6 anywhere in Join)
    // Kept in coop.ini and read back, Join dials that port.
    const std::string ini = IniSet("server = 192.0.2.7\n", "last_invite", StartJoinLine("192.0.2.7", 27600, "abc123"), true);
    const auto t = ReadJoin(IniGet(ini, "last_invite").value_or(""), CodeResult{});
    const auto* a = std::get_if<JoinAddress>(&t);
    REQUIRE(a != nullptr);
    CHECK(a->server == "192.0.2.7:27600");
    CHECK(a->password == "abc123");
    // A password that only LICHII_COOP_PASSWORD gave is not written; this run's Join again still has it.
    const std::string line = "192.0.2.7:27600 abc123";
    CHECK(KeptStartLine("name = X\n", line) == "192.0.2.7:27600");
    CHECK(KeptStartLine("password = other\n", line) == "192.0.2.7:27600");
    CHECK(KeptStartLine("password = abc123\n", line) == line);         // (Join.bat wrote it there)
    CHECK(KeptStartLine("last_invite = " + line + "\n", line) == line);
    CHECK(KeptStartLine("", "192.0.2.7") == "192.0.2.7");
    CHECK(LastInvite("last_invite = 192.0.2.7:27600\n", line) == line);
    CHECK(LastInvite("last_invite = 192.0.2.7:27600\n", "") == "192.0.2.7:27600");
    CHECK(LastInvite("last_invite = 192.0.2.8\n", line) == "192.0.2.8");   // (another game: as it is)
    CHECK(LastInvite("", "").empty());
    CHECK(ThisPcAddress("127.0.0.1"));
    CHECK(ThisPcAddress("LocalHost"));
    CHECK_FALSE(ThisPcAddress("192.0.2.7"));
    CHECK_FALSE(ThisPcAddress("127.example.net"));
}

TEST_CASE("title menu: fix-local-same-world-2: a local co-op seat joins player 1's game on this PC") {
    // (the kit's coop.ini for player 2, local-coop.ps1 Write-KitLocalPlayer)
    const std::string ini = "# Local co-op\nserver = 127.0.0.1\nport = 27560\nname = Player 2\npassword = abc123\n";
    const auto line = LocalSeatJoinLine(ini);
    REQUIRE(line.has_value());
    CHECK(*line == "127.0.0.1:27560 abc123");
    const auto t = ReadJoin(*line, CodeResult{});
    const auto* a = std::get_if<JoinAddress>(&t);
    REQUIRE(a != nullptr);
    CHECK(a->server == "127.0.0.1:27560");
    CHECK(a->password == "abc123");
    // (the server line commented out by an older build's Join, or a player 1 file: nothing, the typed text is used)
    CHECK_FALSE(LocalSeatJoinLine("# server = 127.0.0.1\nport = 27560\n").has_value());
    CHECK(LocalSeatJoinLine("server = 127.0.0.1:27561\nport = 27560\n") == std::optional<std::string>("127.0.0.1:27561"));

    HostView v;
    v.state = HOS_COOP_FAILED;
    CHECK(PlainStatus(v).front() == "Your friend could not be reached.");
    v.local_seat = true;
    const auto s = PlainStatus(v);
    REQUIRE(!s.empty());
    CHECK(s.front() == "Player 1's game on this PC could not be reached.");
}

TEST_CASE("title menu: hv_place (Heroes vs Villains setup Phase 2) is read and written, no line is the whole world") {
    CHECK(Options::Read("", "").hv.place.empty());
    CHECK(Options::Read("", "hv_place = FireTemple\r\n").hv.place == "FireTemple");
    Options o;
    std::string coop, options;
    o.hv.place = "SpiritTemple";
    o.Write(coop, options);
    CHECK(IniGet(options, "hv_place") == "SpiritTemple");
    CHECK(Options::Read("", options).hv.place == "SpiritTemple");
    o.hv.place.clear();
    o.Write(coop, options);
    CHECK_FALSE(IniGet(options, "hv_place").has_value());
}

TEST_CASE("title menu: Come back where I left is on unless coop-options.ini says 0, and a hand-set start is kept") {
    CHECK(Options::Read("", "").come_back);
    CHECK_FALSE(Options::Read("", "LICHII_COOP_COME_BACK=0\r\n").come_back);
    Options o = Options::Read("", "LICHII_COOP_COME_BACK=start\r\n");
    CHECK(o.come_back);
    CHECK(o.come_back_start);
    std::string coop, opt = "LICHII_COOP_COME_BACK=start\r\n";
    o.Write(coop, opt);
    CHECK(IniGet(opt, "LICHII_COOP_COME_BACK") == "start");
    o.come_back = false;
    o.Write(coop, opt);
    CHECK(IniGet(opt, "LICHII_COOP_COME_BACK") == "0");
    bool seen = false;
    for (const auto& [k, v] : o.Environment()) seen |= k == "LICHII_COOP_COME_BACK" && v == "0";
    CHECK(seen);
    o = Options::Read("", "");
    o.Write(coop, opt);
    CHECK_FALSE(IniGet(opt, "LICHII_COOP_COME_BACK").has_value());
}

TEST_CASE("title options: Show others' custom models, on unless 0 (design-custom-models-0145)") {
    CoopTitleMenu::Options o = CoopTitleMenu::Options::Read("", "");
    CHECK(o.others_models);
    std::string coop, opt;
    o.others_models = false;
    o.Write(coop, opt);
    CHECK(IniGet(opt, "LICHII_COOP_OTHERS_MODELS") == "0");
    CHECK_FALSE(CoopTitleMenu::Options::Read(coop, opt).others_models);
    o.others_models = true;
    o.Write(coop, opt);
    CHECK_FALSE(IniGet(opt, "LICHII_COOP_OTHERS_MODELS").has_value());
}

TEST_CASE("title menu: Use Steam (steam-opt-in-0151): no line is not asked, the answer is kept and survives a reread") {
    using CoopTitleMenu::Options;
    CHECK(Options::Read("", "").steam == 0);
    CHECK(Options::Read("", "LICHII_COOP_STEAM =\n").steam == 0);
    CHECK(Options::Read("", "# LICHII_COOP_STEAM = off\n").steam == 0);   // (the kit's commented line: not asked)
    CHECK(Options::Read("", "LICHII_COOP_STEAM = on\n").steam == 1);
    CHECK(Options::Read("", "LICHII_COOP_STEAM = off\n").steam == 2);
    CHECK(Options::Read("", "LICHII_COOP_STEAM = 0\n").steam == 2);   // (an older install's off: asked no more)
    std::string coop, options = "relay_room = forest\n";
    const Options base = Options::Read(coop, options);
    {   // not asked: no line written
        std::string c = coop, o = options;
        base.Write(c, o);
        CHECK(o.find("LICHII_COOP_STEAM") == std::string::npos);
    }
    for (const int answer : {2, 1, 2}) {   // (No, then Settings' Use Steam on, then off again)
        Options now = Options::Read(coop, options);
        const Options shown = now;
        now.steam = answer;
        now.WriteChanges(shown, coop, options);
        CHECK(Options::Read(coop, options).steam == answer);
        CHECK(options.find("relay_room = forest") != std::string::npos);
    }
}

TEST_CASE("title menu: a launched switch the player changes and saves stops being the launcher's") {
    const std::map<std::string, std::string> env{{"LICHII_COOP_VOICE", "off"}, {"LICHII_COOP_HUD", "0"}};
    CoopStartEnv::Own own;
    const auto launched = [&](const std::string& key) {
        return own.Launched(key, [&](const std::string& name) -> CoopStartEnv::Value {
            const auto it = env.find(name);
            return it == env.end() ? CoopStartEnv::Value{} : CoopStartEnv::Value{it->second};
        });
    };
    std::string coop, options;
    const auto read = [&] {
        return CoopTitleMenu::Options::Read(coop, CoopTitleMenu::WithLaunchSwitches(options, launched), false);
    };
    const auto shown = read();
    CHECK_FALSE(shown.voice);
    auto now = shown;
    now.voice = true;
    now.WriteChanges(shown, coop, options);
    for (const auto& key : CoopTitleMenu::ChangedSwitches(shown, now)) own.Take(key);
    CHECK(read().voice);
    CHECK_FALSE(read().hud);   // untouched: the launcher's value still wins
}

TEST_CASE("title menu: a colour picked over a launcher's counts, also when it is the file's own or none") {
    using CoopTitleMenu::ColourTaken;
    CHECK(ColourTaken("blue", "blue", "red"));                         // the file's colour picked again
    CHECK(ColourTaken(std::nullopt, std::nullopt, "red"));             // "by player number"
    CHECK(ColourTaken("blue", "green", std::nullopt));                 // a change, no launcher
    CHECK_FALSE(ColourTaken("red", "red", "red"));                     // another part of the look saved
    CHECK_FALSE(ColourTaken("blue", "blue", std::nullopt));
    CHECK_FALSE(ColourTaken(std::nullopt, std::nullopt, std::nullopt));
}

TEST_CASE("title menu: a launcher's switch at its default stays over the file's after a host, a second one and a restart") {
    std::map<std::string, std::string> env{{"LICHII_COOP_CHEATS", "0"}, {"LICHII_COOP_NAME_TAGS", "1"}};
    const auto get = [&](const std::string& name) -> CoopStartEnv::Value {
        const auto it = env.find(name);
        return it == env.end() ? CoopStartEnv::Value{} : CoopStartEnv::Value{it->second};
    };
    const auto set = [&](const std::string& name, const CoopStartEnv::Value& v) {
        if (v && !v->empty()) env[name] = *v; else env.erase(name);
    };
    CoopStartEnv::Own own;
    const std::string options = "LICHII_COOP_CHEATS=1\nLICHII_COOP_NAME_TAGS=0\nLICHII_COOP_HUD=0\n";
    const auto read = [&](const std::string& file) {
        return Options::Read("", CoopTitleMenu::WithLaunchSwitches(
                                     file, [&](const std::string& key) { return own.Launched(key, get); }));
    };
    const auto host = [&](const Options& o) {   // (CoopFiles::SetCoopEnvironment)
        for (const auto& [key, value] : o.Environment()) {
            own.Note(key, env.count(key) != 0);
            set(key, CoopStartEnv::Value{value});
        }
    };
    for (int hosted = 0; hosted < 2; ++hosted) {
        const Options o = read(options);
        CHECK_FALSE(o.cheats);
        CHECK(o.name_tags);
        CHECK_FALSE(o.hud);   // (the file's own)
        host(o);
        CHECK(env.count("LICHII_COOP_CHEATS") == 0);   // (off is no variable: what lost it)
    }
    const auto before = env;
    const auto handed = own.Without(get, set, [&] { return env; });
    CHECK(handed == std::map<std::string, std::string>{{"LICHII_COOP_CHEATS", "0"}, {"LICHII_COOP_NAME_TAGS", "1"}});
    CHECK(env == before);
    own.Take("LICHII_COOP_NAME_TAGS");   // the player turned the tags off and saved: the file's 0 counts, also there
    CHECK_FALSE(read(options).name_tags);
    CHECK(own.Without(get, set, [&] { return env; }) == std::map<std::string, std::string>{{"LICHII_COOP_CHEATS", "0"}});
    // No options file: the player's change counts for this run, on and back.
    own.Keep("LICHII_COOP_CHEATS", "1");
    CHECK(read("").cheats);
    own.Keep("LICHII_COOP_CHEATS", "");
    CHECK_FALSE(read("").cheats);
}

TEST_CASE("title menu: a switch set before the game started is what hosting from the menu keeps") {
    const auto launched = [](const std::string& key) -> std::optional<std::string> {
        if (key == "LICHII_COOP_CHEATS") return "1";
        return std::nullopt;
    };
    const auto file = CoopTitleMenu::WithLaunchSwitches("LICHII_COOP_HUD=0\n", launched);
    const auto o = CoopTitleMenu::Options::Read("", file, false);
    CHECK(o.cheats);
    CHECK_FALSE(o.hud);
    bool cheats = false;
    for (const auto& [key, value] : o.Environment()) {
        if (key == "LICHII_COOP_CHEATS") cheats = value == "1";
    }
    CHECK(cheats);
    CHECK_FALSE(CoopTitleMenu::Options::Read("", "", false).cheats);
}

TEST_CASE("title menu: server_allow and server_bind are read from coop-options.ini for the in-game Host") {
    const auto o = CoopTitleMenu::Options::Read("", "server_allow = 25.1.2.3, 26.0.0.0/8\nserver_bind=25.1.2.3\n");
    CHECK(o.server_allow == "25.1.2.3, 26.0.0.0/8");
    CHECK(o.server_bind == "25.1.2.3");
    CHECK(CoopTitleMenu::Options::Read("", "# server_allow = 25.1.2.3\n").server_allow.empty());
    // (in any case, as the start scripts take the line)
    const auto mixed = CoopTitleMenu::Options::Read("", "Server_Allow = 25.1.2.3\nSERVER_BIND = 25.4.5.6\n");
    CHECK(mixed.server_allow == "25.1.2.3");
    CHECK(mixed.server_bind == "25.4.5.6");
}

TEST_CASE("title menu: with server_bind only that address is shown to friends") {
    const std::vector<CoopTitleMenu::LanAddress> all = {{"25.1.2.3", "Hamachi"}, {"192.168.1.5", "home network"}};
    const auto one = CoopTitleMenu::HeardAddresses(all, "25.1.2.3");
    REQUIRE(one.size() == 1);
    CHECK(one.front().address == "25.1.2.3");
    CHECK(CoopTitleMenu::HeardAddresses(all, "").size() == 2);
    CHECK(CoopTitleMenu::HeardAddresses(all, "10.0.0.1").empty());
}

TEST_CASE("title menu: Host takes server_allow and server_bind from the file as it is at the press") {
    CoopTitleMenu::Options page;   // (read before the lines were written)
    page.name = "Saria";
    const auto set = CoopTitleMenu::WithAccessNow(page, "server_allow = 25.1.2.3 \nserver_bind=25.4.5.6\n");
    CHECK(set.server_allow == "25.1.2.3");
    CHECK(set.server_bind == "25.4.5.6");
    CHECK(set.name == "Saria");
    // (and lines taken out, or a bad one mended, are gone at once)
    const auto gone = CoopTitleMenu::WithAccessNow(set, "");
    CHECK(gone.server_allow.empty());
    CHECK(gone.server_bind.empty());
}

// (#599: with server_bind on a loopback address the page said friends on the home network or VPN can still join)
TEST_CASE("title menu: a host only this PC reaches says so, code or none") {
    HostView v;
    v.host = true;
    v.state = HOS_COOP_HOSTING;
    v.invite_done = true;
    v.this_pc_only = true;
    CHECK(PlainStatus(v) == std::vector<std::string>{"Only this PC can join."});
    v.invite = "ABCDE-FGHJK";
    CHECK(PlainStatus(v) == std::vector<std::string>{"Only this PC can join."});
}

TEST_CASE("title menu: which settings changed while hosting count at the next Host") {
    const CoopTitleMenu::Options before;
    auto now = before;
    CHECK_FALSE(CoopTitleMenu::NextHostChange(before, now));
    now.voice = !now.voice;   // (counts at once)
    CHECK_FALSE(CoopTitleMenu::NextHostChange(before, now));
    now.public_game = !now.public_game;
    CHECK(CoopTitleMenu::NextHostChange(before, now));
    now = before;
    now.same_network_open = !now.same_network_open;
    CHECK(CoopTitleMenu::NextHostChange(before, now));
    for (const auto change : {+[](CoopTitleMenu::Options& o) { o.relay = "relay.example"; },
                              +[](CoopTitleMenu::Options& o) { o.relay_room = "a-room"; },
                              +[](CoopTitleMenu::Options& o) { o.list_room = !o.list_room; },
                              +[](CoopTitleMenu::Options& o) { o.host_port = 1234; }}) {
        now = before;
        change(now);
        CHECK(CoopTitleMenu::NextHostChange(before, now));
    }
}
