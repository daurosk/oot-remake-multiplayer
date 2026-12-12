// SPDX-License-Identifier: GPL-3.0-or-later
// The chat log (lichii/hook/coop_chat.h): the banner reads the last kKeep lines, the session's history (row 282)
// the last kHistory.
#include <doctest/doctest.h>

#include <set>
#include <string>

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
                           NotSent::reconnecting, NotSent::not_in_room, NotSent::line_refused};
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
