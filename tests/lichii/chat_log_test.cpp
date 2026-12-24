// SPDX-License-Identifier: GPL-3.0-or-later
// The chat log (lichii/hook/coop_chat.h): the banner reads the last kKeep lines, the session's history (row 282)
// the last kHistory.
#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "coop_chat.h"

TEST_CASE("chat log: the banner's last lines and the session's history, oldest first") {
    CoopChat::Log log;
    CHECK(log.Lines().empty());
    CHECK(log.History().empty());
    log.Add("Saria: hi", false);
    log.Add("Mido joined", true);
    REQUIRE(log.History().size() == 2);
    CHECK(log.History()[0].text == "Saria: hi");
    CHECK(log.History()[1].notice);
    CHECK(log.Lines().size() == 2);
    const int added = static_cast<int>(CoopChat::kHistory) + 50;
    for (int i = 0; i < added; ++i) log.Add("line " + std::to_string(i), false);
    // The ring: the history keeps the last kHistory, oldest first; the banner the last kKeep.
    const auto history = log.History();
    REQUIRE(history.size() == CoopChat::kHistory);
    CHECK(history.front().text == "line " + std::to_string(added - static_cast<int>(CoopChat::kHistory)));
    CHECK(history.back().text == "line " + std::to_string(added - 1));
    const auto lines = log.Lines();
    REQUIRE(lines.size() == CoopChat::kKeep);
    CHECK(lines.front().text == "line " + std::to_string(added - static_cast<int>(CoopChat::kKeep)));
    CHECK(lines.back().text == "line " + std::to_string(added - 1));
}

TEST_CASE("chat log: a typed line not sent says why, each reason its own line (row 563)") {
    using CoopChat::NotSent;
    const NotSent all[] = {NotSent::no_session, NotSent::co_op_off,   NotSent::joining,
                           NotSent::reconnecting, NotSent::not_in_room, NotSent::line_refused,
                           NotSent::too_fast,     NotSent::no_such_player, NotSent::own_game,
                           NotSent::nobody_to_reply, NotSent::whisper_usage};
    std::set<std::string> lines, names;
    for (const NotSent why : all) {
        const std::string line = CoopChat::NotSentLine(why);
        CHECK(line.rfind("not sent: ", 0) == 0);
        lines.insert(line);
        names.insert(CoopChat::NotSentName(why));
    }
    CHECK(lines.size() == std::size(all));
    CHECK(names.size() == std::size(all));
    // Solo (the chat key opens the box with no session): the player is told to Host or Join.
    CHECK(CoopChat::NotSentLine(NotSent::no_session).find("Host or Join first") != std::string::npos);

    // The no-session notices' log empties when a session starts (Clear).
    CoopChat::Log solo;
    solo.Add(CoopChat::NotSentLine(NotSent::no_session), true);
    REQUIRE(solo.Lines().size() == 1);
    CHECK(solo.Lines()[0].notice);
    solo.Clear();
    CHECK(solo.Lines().empty());
    CHECK(solo.History().empty());
}

TEST_CASE("chat log: a line keeps its channel, sender and peer (design-chat-global-private-0143)") {
    CoopChat::Log log;
    log.Add("Mido joined", true);
    log.Add("Saria: hi", false, CoopChat::Channel::all, 3, 0);
    log.Add("Saria -> you: psst", false, CoopChat::Channel::whisper, 3, 1);
    log.Add("you -> Saria: hey", false, CoopChat::Channel::whisper, 1, 3);
    const auto h = log.History();
    REQUIRE(h.size() == 4);
    CHECK(h[0].channel == CoopChat::Channel::all);
    CHECK(h[0].sender == 0);
    CHECK(h[1].sender == 3);
    CHECK(h[1].peer == 0);
    CHECK(h[2].channel == CoopChat::Channel::whisper);
    CHECK(h[2].sender == 3);
    CHECK(h[2].peer == 1);
    CHECK(h[3].sender == 1);
    CHECK(h[3].peer == 3);
    // The 1000-line cap holds for private lines too.
    for (std::size_t i = 0; i < CoopChat::kHistory + 5; ++i) log.Add("x", false, CoopChat::Channel::whisper, 2, 1);
    CHECK(log.History().size() == CoopChat::kHistory);
}

TEST_CASE("chat log: /w and /r are whole words, with a player and a text") {
    using CoopChat::ParseWhisper;
    CHECK_FALSE(ParseWhisper("hello"));
    CHECK_FALSE(ParseWhisper("/wait 30"));  // other commands that start with w or r
    CHECK_FALSE(ParseWhisper("/wave"));
    CHECK_FALSE(ParseWhisper("/round start"));
    CHECK_FALSE(ParseWhisper("w Saria hi"));
    const auto w = ParseWhisper("/w Saria  meet me at the well ");
    REQUIRE(w);
    CHECK_FALSE(w->reply);
    CHECK(w->who == "Saria");
    CHECK(w->text == "meet me at the well");
    const auto n = ParseWhisper("/W 3 hi");
    REQUIRE(n);
    CHECK(n->who == "3");
    CHECK(n->text == "hi");
    const auto r = ParseWhisper("/r on my way");
    REQUIRE(r);
    CHECK(r->reply);
    CHECK(r->who.empty());
    CHECK(r->text == "on my way");
    // Usage: no player or no text.
    const auto bare = ParseWhisper("/w");
    REQUIRE(bare);
    CHECK(bare->who.empty());
    CHECK(bare->text.empty());
    const auto no_text = ParseWhisper("/w Saria");
    REQUIRE(no_text);
    CHECK(no_text->text.empty());
    const auto no_reply = ParseWhisper("/r");
    REQUIRE(no_reply);
    CHECK(no_reply->text.empty());
}

TEST_CASE("chat log: /w finds a player by number, whole name or the start of one name") {
    const std::vector<std::pair<std::uint8_t, std::string>> players = {
        {1, "Link"}, {2, "Saria"}, {3, "Sarah"}, {4, "Mido"}, {12, "Darunia"}};
    using CoopChat::FindPlayer;
    CHECK(FindPlayer("4", players) == std::optional<std::uint8_t>(4));
    CHECK(FindPlayer("12", players) == std::optional<std::uint8_t>(12));
    CHECK_FALSE(FindPlayer("7", players));         // nobody has 7
    CHECK(FindPlayer("saria", players) == std::optional<std::uint8_t>(2));  // whole name, any case
    CHECK(FindPlayer("mi", players) == std::optional<std::uint8_t>(4));     // the start of one name
    CHECK(FindPlayer("Dar", players) == std::optional<std::uint8_t>(12));
    CHECK_FALSE(FindPlayer("Sar", players));       // two names start so
    CHECK_FALSE(FindPlayer("Zelda", players));
    CHECK_FALSE(FindPlayer("", players));
}

TEST_CASE("chat log: the send rate, 5 lines in any 5 seconds") {
    CoopChat::Rate rate;
    const auto t0 = CoopChat::Clock::now();
    for (std::size_t i = 0; i < CoopChat::kRateLines; ++i) {
        REQUIRE(rate.Allowed(t0 + std::chrono::milliseconds(i * 100)));
        rate.Sent(t0 + std::chrono::milliseconds(i * 100));
    }
    CHECK_FALSE(rate.Allowed(t0 + std::chrono::seconds(1)));  // the sixth
    CHECK_FALSE(rate.Allowed(t0 + CoopChat::kRateWindow - std::chrono::milliseconds(1)));
    CHECK(rate.Allowed(t0 + CoopChat::kRateWindow));  // the first has left the window
    // A refused line is not counted: only Sent counts.
    CoopChat::Rate quiet;
    for (int i = 0; i < 20; ++i) CHECK(quiet.Allowed(t0));
}


TEST_CASE("chat log: the note for an arrived line says who and how many, never what") {
    CHECK(CoopChat::ReceivedNote(2, 1, false) == "coop: chat line received from player 2 (number 1)");
    CHECK(CoopChat::ReceivedNote(0, 3, false) == "coop: chat line received from the server (number 3)");
    CHECK(CoopChat::ReceivedNote(4, 2, true) == "coop: whisper received from player 4 (number 2)");
}
