// SPDX-License-Identifier: GPL-3.0-or-later
// The play-test bridge's `screen` state member (hookshot/src/coop_screen_watch.h).
#include <doctest/doctest.h>

#include <string>

#include "coop_screen_watch.h"

using namespace CoopScreenWatch;

namespace {

Seen At(const char* name, int state, std::uint64_t ms, std::uint64_t frame = 0, const char* focused = "", int index = -1) {
    Seen s;
    s.name = name;
    s.state = state;
    s.ms = ms;
    s.frame = frame;
    s.focused = focused;
    s.focused_index = index;
    s.ready = index >= 0;
    return s;
}

}  // namespace

TEST_CASE("screen watch: the game's screen classes by vtable") {
    CHECK(std::string(NameOf(0x4bf06e8)) == "title");
    CHECK(std::string(NameOf(0x4beeba0)) == "load_list");
    CHECK(std::string(NameOf(0x4bef840)) == "load_question");
    CHECK(std::string(NameOf(0x4bebaa8)) == "pause");
    CHECK(NameOf(0x1234) == nullptr);
    CHECK(TakesInput("title"));
    CHECK_FALSE(TakesInput("hud"));
    CHECK(std::string(CategoryWord(4)) == "items");
    CHECK(std::string(CategoryWord(9)).empty());
}

TEST_CASE("screen watch: the save list over the title, its focused save") {
    Watch w;
    w.Note(At("title", 2, 1000, 0, "Pa_Button_00", 0));
    w.Note(At("load_list", 1, 1000, 0, "Pa_Save_01", 1));
    const auto up = w.Up(1100, 0, false);
    REQUIRE(up.size() == 2);
    CHECK(up[0].name == "load_list");
    const std::string j = Json(up, "");
    CHECK(j == "{\"name\":\"load_list\",\"focused\":\"Pa_Save_01\",\"focused_index\":1,\"ready\":true,\"page\":null,"
               "\"up\":[\"load_list\",\"title\"]}");
}

TEST_CASE("screen watch: closed and old screens are not up, a held game keeps its last frame's") {
    Watch w;
    w.Note(At("title", 3, 1000));          // closing
    w.Note(At("load_question", 0, 1000));  // not shown
    w.Note(At("hud", 2, 1000, 50));
    CHECK(Json(w.Up(1200, 50, false), "") ==
          "{\"name\":\"game\",\"focused\":null,\"focused_index\":null,\"ready\":false,\"page\":null,\"up\":[\"hud\"]}");
    CHECK(w.Up(5000, 50, false).empty());   // 4 s later, the game running: gone
    CHECK(w.Up(5000, 52, true).size() == 1);   // held since: still its last frame's
    CHECK(w.Up(5000, 53, true).empty());
    CHECK(Json({}, "") == "{\"name\":null,\"focused\":null,\"focused_index\":null,\"ready\":false,\"page\":null,\"up\":[]}");
}

TEST_CASE("screen watch: the pause menu names its page, also from its tab strip alone") {
    Watch w;
    w.Note(At("hud", 2, 1000));
    w.Note(At("menu_strip", 2, 1000));
    w.Note(At("pause", 2, 1000, 0, "Pa_Button_02", 2));
    CHECK(Json(w.Up(1000, 0, false), "items").find("\"name\":\"pause\",\"focused\":\"Pa_Button_02\"") != std::string::npos);
    CHECK(Json(w.Up(1000, 0, false), "items").find("\"page\":\"items\"") != std::string::npos);
    Watch map;   // the - menu's Map page: the strip and the HUD
    map.Note(At("hud", 2, 1000));
    map.Note(At("menu_strip", 2, 1000));
    const std::string j = Json(map.Up(1000, 0, false), "map");
    CHECK(j.find("\"name\":\"pause\"") != std::string::npos);
    CHECK(j.find("\"page\":\"map\"") != std::string::npos);
    Watch play;   // in play the page is not said
    play.Note(At("hud", 2, 1000));
    CHECK(Json(play.Up(1000, 0, false), "items").find("\"page\":null") != std::string::npos);
}
