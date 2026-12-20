// SPDX-License-Identifier: GPL-3.0-or-later
// fix-charsel-black-screen-0144: coop_charsel_swap_watch.h, each step of a Character Select swap in the log.

#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "coop_charsel_swap_watch.h"

using CoopCharselSwapWatch::Values;
using CoopCharselSwapWatch::Watch;

namespace {
Values V(int swap, int page, int camera, int pick, bool link) {
    Values v;
    v.field_swap = swap;
    v.page_open = page;
    v.keep_camera = camera;
    v.pick = pick;
    v.link = link;
    return v;
}
}  // namespace

TEST_CASE("charsel swap watch: no mod, nothing") {
    Watch w;
    CHECK(w.Frame(Values{}, 0).empty());
    CHECK(w.Frame(Values{}, 60000).empty());
}

TEST_CASE("charsel swap watch: each step said once, nothing while unchanged") {
    Watch w;
    CHECK(w.Frame(V(0, 0, 0, 0, true), 0).empty());   // the first frame: the start, not a step
    CHECK(w.Frame(V(0, 0, 0, 0, true), 16).empty());
    auto out = w.Frame(V(0, 1, 0, 0, true), 32);       // his page opens
    REQUIRE(out.size() == 1);
    CHECK(out[0] == "characters: swap step: FieldSwapPending 0, IsPageOpen 1, KeepUICamera 0, pick 0, our Link yes");
    out = w.Frame(V(1, 1, 0, 19, true), 48);           // a pick: the field swap is set
    REQUIRE(out.size() == 1);
    CHECK(out[0].find("FieldSwapPending 1") != std::string::npos);
    CHECK(out[0].find("pick 19") != std::string::npos);
    CHECK(w.Frame(V(1, 1, 0, 19, true), 64).empty());
}

TEST_CASE("charsel swap watch: the field swap waiting for our Link is said after 10 s, then every 30 s, and its end") {
    Watch w;
    w.Frame(V(1, 0, 0, 19, true), 0);
    auto out = w.Frame(V(1, 0, 0, 19, false), 1000);   // the old Link gone under his fade
    REQUIRE(out.size() == 1);
    CHECK(out[0].find("our Link no") != std::string::npos);
    CHECK(w.Frame(V(1, 0, 0, 19, false), 1000 + CoopCharselSwapWatch::kWaitMs - 1).empty());
    out = w.Frame(V(1, 0, 0, 19, false), 1000 + CoopCharselSwapWatch::kWaitMs);
    REQUIRE(out.size() == 1);
    CHECK(out[0].find("field swap has waited 10 s for the game to make our Link") != std::string::npos);
    CHECK(w.Frame(V(1, 0, 0, 19, false), 20000).empty());
    out = w.Frame(V(1, 0, 0, 19, false), 11000 + CoopCharselSwapWatch::kAgainMs);
    REQUIRE(out.size() == 1);
    CHECK(out[0].find("waited 40 s") != std::string::npos);
    out = w.Frame(V(0, 0, 0, 19, true), 50000);          // made: the swap ends
    REQUIRE(out.size() == 2);
    CHECK(out[1].find("our Link is there again after 49 s") != std::string::npos);
}

TEST_CASE("charsel swap watch: a short swap (our Link back within 10 s) says no wait line") {
    Watch w;
    w.Frame(V(1, 0, 0, 3, true), 0);
    w.Frame(V(1, 0, 0, 3, false), 100);
    auto out = w.Frame(V(0, 0, 0, 3, true), 900);
    REQUIRE(out.size() == 1);   // the step only
    CHECK(out[0].find("swap step") != std::string::npos);
}
