// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <optional>

#include "coop_hv_malice.h"
#include "coop_hv_raise.h"

namespace hr = CoopHvRaise;
using Answered = hr::List::Answered;

namespace {
struct RaiseSeen {
    std::uint64_t actor = 0;
    std::string name;
    std::array<float, 3> at{};
    std::int32_t life = 0;
    std::optional<int> id;
};
const auto kNoneHidden = [](const RaiseSeen&) { return false; };
}  // namespace

TEST_CASE("hv raise: the model is the nearest living shared enemy of a kind a raise copies, within 6 m") {
    const std::vector<RaiseSeen> all{{1, "Enemy_Moblin", {5, 0, 0}, 4, 1},
                                {2, "Enemy_Stalfos", {3, 0, 0}, 4, 2},
                                {3, "Enemy_Wolfos", {1, 0, 0}, 0, 3},          // dead
                                {4, "Enemy_Wolfos", {1, 0, 0}, 4, std::nullopt},  // not shared
                                {5, "Enemy_Beamos", {1, 0, 0}, 4, 5},          // no kind a Villain takes
                                {6, "Enemy_Poe_Amy", {1, 0, 0}, 4, 6},
                                {7, "Enemy_Skullwalltula", {1, 0, 0}, 4, 7}};
    const hr::Point here{0, 0, 0};
    REQUIRE(hr::PickModel(all, here, kNoneHidden) != nullptr);
    CHECK(hr::PickModel(all, here, kNoneHidden)->actor == 2);
    CHECK(hr::PickModel(all, here, [](const RaiseSeen& e) { return e.actor == 2; })->actor == 1);  // another Villain in it
    CHECK(hr::PickModel(all, hr::Point{-1.1f, 0, 0}, [](const RaiseSeen& e) { return e.actor == 2; }) == nullptr);  // 6.1 m
    CHECK(hr::PickModel(all, hr::Point{0, 7, 0}, kNoneHidden) == nullptr);
}

TEST_CASE("hv raise: the spot is 1.5 m from the model toward the spirit, at the model's height") {
    const hr::Point a = hr::SpotBeside({10, 2, 10}, {14, 5, 10});
    CHECK(a[0] == doctest::Approx(11.5f));
    CHECK(a[1] == 2.0f);
    CHECK(a[2] == doctest::Approx(10.0f));
    CHECK(hr::SpotBeside({10, 2, 10}, {10, 5, 10}) == hr::Point{10, 2, 11.5f});  // right over it
}

TEST_CASE("hv raise: one ask open, the answer makes one enemy, a late or refused one none") {
    hr::List l;
    l.Scene("A");
    CHECK(l.Ask("Enemy_Moblin", {1, 2, 3}, 10'000) == 1);
    CHECK_FALSE(l.Ask("Enemy_Moblin", {1, 2, 3}, 12'000));  // open
    CHECK(l.Answer(0, true, 12'000) == Answered::none);     // a meter tick
    CHECK(l.Answer(1, true, 12'500) == Answered::allowed);
    REQUIRE(l.All().size() == 1);
    CHECK(l.All()[0].at == hr::Point{1, 2, 3});
    CHECK(l.Answer(1, true, 12'500) == Answered::late);  // never twice
    CHECK(l.Ask("Enemy_Moblin", {}, 13'000) == 2);
    CHECK(l.Answer(2, false, 13'100) == Answered::refused);
    CHECK_FALSE(l.Ask("Enemy_Moblin", {}, 14'100));  // the server would drop it
    CHECK(l.Ask("Enemy_Moblin", {}, 14'200) == 3);
    CHECK(l.Answer(3, true, 17'201) == Answered::late);
    CHECK(l.Ask("Enemy_Moblin", {}, 18'000) == 4);
    l.Scene("B");
    CHECK(l.Answer(4, true, 18'100) == Answered::late);  // its place is in the other scene
    CHECK(l.All().empty());
    // Unanswered: asked again after 3 s; the counter never says 0.
    std::uint64_t t = 20'000;
    for (int i = 0; i < 300; ++i, t += 3000) {
        const auto n = l.Ask("Enemy_Moblin", {}, t);
        REQUIRE(n);
        CHECK(*n != 0);
    }
}

TEST_CASE("hv raise: bound once by its key, off the list when it left the walk, given up after 4 s") {
    hr::List l;
    l.Scene("A");
    const auto n = l.Ask("Enemy_Moblin", {}, 1000);
    REQUIRE(l.Answer(*n, true, 1100) == Answered::allowed);
    const std::uint64_t key = l.All()[0].key;
    CHECK(l.Bind({}).empty());
    CHECK(l.Keep({}, 2000).empty());
    const auto bound = l.Bind({{key, 0x100}});
    REQUIRE(bound.size() == 1);
    CHECK(bound[0].address == 0x100);
    CHECK(l.Bind({{key, 0x100}}).empty());
    CHECK(l.Keep({0x100}, 60'000).empty());
    CHECK(l.All().size() == 1);
    CHECK(l.Keep({0x200}, 60'000).empty());
    CHECK(l.All().empty());

    const auto m = l.Ask("Enemy_Stalfos", {}, 70'000);
    REQUIRE(l.Answer(*m, true, 70'100) == Answered::allowed);
    CHECK(l.All()[0].key != key);  // a new key each
    CHECK(l.Keep({}, 74'099).empty());
    const auto gone = l.Keep({}, 74'100);
    REQUIRE(gone.size() == 1);
    CHECK(gone[0].name == "Enemy_Stalfos");
    CHECK(l.All().empty());
}

TEST_CASE("hv raise: a risen enemy is not taken until the spirit was off it once") {
    hr::Risen r;
    r.Add(9);
    const std::vector<RaiseSeen> before;
    const std::vector<RaiseSeen> here{{9, "Enemy_Moblin", {}, 4, 1}};
    r.Step(before, [](const RaiseSeen&) { return false; });  // not in a walk yet: still held
    CHECK(r.Holds(9));
    r.Step(here, [](const RaiseSeen&) { return true; });
    CHECK(r.Holds(9));
    r.Step(here, [](const RaiseSeen&) { return false; });
    CHECK_FALSE(r.Holds(9));
    r.Add(9);
    r.Step(here, [](const RaiseSeen&) { return true; });
    r.Step(before, [](const RaiseSeen&) { return true; });  // gone: its address may be another's next
    CHECK_FALSE(r.Holds(9));
}

TEST_CASE("hv raise: /raise is the command") {
    CHECK(CoopHvMalice::IsCommand(" /Raise ", CoopHvMalice::kRaiseWord));
    CHECK_FALSE(CoopHvMalice::IsCommand("/raised", CoopHvMalice::kRaiseWord));
    CHECK_FALSE(CoopHvMalice::IsCommand("/raise"));
}
