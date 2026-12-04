// Tests for the form unlock notice's queue (lichii/hook/coop_form_unlock_notice.cpp, design-form-unlock-banner).
#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <vector>

#include "coop_form_unlock_notice.h"

using namespace CoopFormUnlockNotice;

namespace {
const std::vector<std::string> kNone;
}  // namespace

TEST_CASE("form unlock notice: not taken while not free, taken once free play has lasted kSettleMs") {
    Notice n;
    n.Frame({"Enemy_Stalfos"}, false, false, true, 1000);
    CHECK_FALSE(n.Take());
    n.Frame(kNone, false, true, true, 2000);  // free from here
    CHECK_FALSE(n.Take());
    n.Frame(kNone, false, true, true, 2000 + kSettleMs - 1);
    CHECK_FALSE(n.Take());
    n.Frame(kNone, false, true, true, 2000 + kSettleMs);
    const auto r = n.Take();
    REQUIRE(r);
    CHECK(r->enemy == "Enemy_Stalfos");
    CHECK(r->actor == "CoopForm_Stalfos");
    CHECK(r->fits_age);
    CHECK_FALSE(n.Take());
}

TEST_CASE("form unlock notice: free lost inside the second starts it again") {
    Notice n;
    n.Frame({"Enemy_Stalfos"}, false, true, true, 0);
    n.Frame(kNone, false, true, true, 600);
    n.Frame(kNone, false, false, true, 700);  // a cutscene
    n.Frame(kNone, false, true, true, 800);
    n.Frame(kNone, false, true, true, 1500);
    CHECK_FALSE(n.Take());  // (only 700 ms free)
    n.Frame(kNone, false, true, true, 1800);
    CHECK(n.Take());
}

TEST_CASE("form unlock notice: once per form until the title, two kinds in order, one per Take") {
    Notice n;
    n.Frame({"Enemy_Stalfos", "Enemy_Moblin"}, false, true, true, 0);
    n.Frame(kNone, false, true, true, kSettleMs);
    auto a = n.Take();
    auto b = n.Take();
    REQUIRE(a);
    REQUIRE(b);
    CHECK(a->enemy == "Enemy_Stalfos");
    CHECK(b->enemy == "Enemy_Moblin");
    n.Frame({"Enemy_Stalfos"}, false, true, true, kSettleMs + 1);  // (a reload, killed again)
    CHECK_FALSE(n.Take());
    // A kind waiting twice is queued once.
    n.Frame({"Enemy_Wolfos", "Enemy_Wolfos"}, false, true, true, kSettleMs + 2);
    CHECK(n.Waiting() == 1);
    // The title: the waiting one is dropped, the announced set forgotten.
    const auto lines = n.Frame(kNone, true, false, std::nullopt, kSettleMs + 3);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("dropped") != std::string::npos);
    CHECK(n.Waiting() == 0);
    n.Frame({"Enemy_Stalfos"}, false, true, true, 10000);
    n.Frame(kNone, false, true, true, 10000 + kSettleMs);
    CHECK(n.Take());
}

TEST_CASE("form unlock notice: at most kMaxWaiting wait, the oldest dropped with a log line") {
    Notice n;
    std::vector<std::string> kinds;
    for (std::size_t i = 0; i <= kMaxWaiting; ++i) {
        kinds.push_back("Enemy_Kind" + std::to_string(i));
    }
    const auto lines = n.Frame(kinds, false, true, true, 0);
    CHECK(n.Waiting() == kMaxWaiting);
    bool said = false;
    for (const auto& l : lines) {
        said = said || l == "form unlock notice: too many waiting, Enemy_Kind0 dropped";
    }
    CHECK(said);
    n.Frame(kNone, false, true, true, kSettleMs);
    const auto r = n.Take();
    REQUIRE(r);
    CHECK(r->enemy == "Enemy_Kind1");
    CHECK(r->actor.empty());  // (not a kind of the table)
}

TEST_CASE("form unlock notice: a child-only kind unlocked as adult gets the child text, the two English lines") {
    Notice n;
    n.Frame({"Enemy_Stalchild"}, false, true, true, 0);  // adult
    n.Frame(kNone, false, true, true, kSettleMs);
    auto r = n.Take();
    REQUIRE(r);
    CHECK_FALSE(r->fits_age);
    Notice c;
    c.Frame({"Enemy_Stalchild"}, false, true, false, 0);  // child
    c.Frame(kNone, false, true, false, kSettleMs);
    r = c.Take();
    REQUIRE(r);
    CHECK(r->fits_age);
    CHECK(Line("Stalfos", true) == "Stalfos form unlocked! Hold the left stick down to swap.");
    CHECK(Line("Stalchild", false) == "Stalchild form unlocked! Child Link can swap to it.");
}
