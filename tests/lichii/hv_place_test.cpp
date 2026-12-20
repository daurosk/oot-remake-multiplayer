// SPDX-License-Identifier: GPL-3.0-or-later
// Heroes vs Villains setup Phase 2, the place (lichii/hook/coop_hv_place.h, design-hv-setup-menu-0144).
#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <string_view>

#include "coop_hv_place.h"

namespace proto = coop::protocol;
using CoopHvPlace::Mover;

namespace {
struct StartPoint {
    std::string_view scene;
    std::string_view name;
    float x, y, z;
    bool entrance_actor;
};
constexpr StartPoint kStartPoints[] = {
#include "coop_start_points.inc"
};

proto::HvSetup started(std::uint32_t number, std::string scene, std::string start) {
    return proto::HvSetup{proto::HvStage::started, number, 0, std::move(scene), std::move(start)};
}

Mover::Facts at(std::string scene, std::uint64_t now_ms, bool busy = false) {
    Mover::Facts f;
    f.in_play = !scene.empty();
    f.link = f.in_play;
    f.scene = std::move(scene);
    f.busy = busy;
    f.now_ms = now_ms;
    return f;
}
}  // namespace

TEST_CASE("hv place: every place is an entrance start point with its arrival actor, no age variant") {
    for (const proto::HvPlace& p : proto::kHvPlaces) {
        CAPTURE(p.scene);
        bool found = false;
        for (const StartPoint& s : kStartPoints) {
            if (s.scene == p.scene && s.name == p.start) found = s.entrance_actor;
        }
        CHECK(found);
        CHECK_FALSE(p.scene.ends_with("_Child"));
        CHECK_FALSE(p.scene.ends_with("_Adult"));
        CHECK_FALSE(p.name.empty());
        CHECK(proto::hv_place_row(p.scene).has_value());
    }
    CHECK(CoopHvPlace::FloorsFlag(0) == "DungeonInfo.InsideTheDekuTree.EnteredFloorBit");
    CHECK(CoopHvPlace::FloorsFlag(proto::kHvPlaces.size()).empty());
    CHECK_FALSE(proto::hv_place_row("").has_value());
    CHECK_FALSE(proto::hv_place_row("Market_Child").has_value());
    CHECK(proto::hv_place_ok(""));
    CHECK_FALSE(proto::hv_place_ok("Market_Child"));
}

TEST_CASE("hv place: the entered bits from the floors, nothing with no save") {
    CHECK_FALSE(CoopHvPlace::Entered([](std::size_t) { return std::optional<std::uint32_t>(); }).has_value());
    const auto bits = CoopHvPlace::Entered([](std::size_t i) {
        return std::optional<std::uint32_t>(i == 0 || i == 4 ? 3u : 0u);
    });
    REQUIRE(bits.has_value());
    CHECK(*bits == ((1u << 0) | (1u << 4)));
}

TEST_CASE("hv place: one ask per setup number, settled first, never in an event or at the title") {
    Mover m;
    CHECK_FALSE(m.Frame(at("Kakariko", 0)).ask);   // no setup: nothing
    m.Setup(proto::HvSetup{proto::HvStage::started, 1, 0, {}, {}});   // the whole world: nothing to do
    CHECK_FALSE(m.Waiting());
    m.Setup(started(2, "ForestTemple", "ForestTemple"));
    REQUIRE(m.Waiting());
    CHECK_FALSE(m.Frame(at("", 0)).ask);                    // the title / a load
    CHECK_FALSE(m.Frame(at("Kakariko", 100, true)).ask);    // an event
    CHECK_FALSE(m.Frame(at("Kakariko", 200)).ask);          // settling
    CHECK_FALSE(m.Frame(at("Kakariko", 200 + CoopHvPlace::kSettleMs - 1)).ask);
    const Mover::Step s = m.Frame(at("Kakariko", 200 + CoopHvPlace::kSettleMs));
    REQUIRE(s.ask);
    CHECK(s.scene == "ForestTemple");
    CHECK(s.start == "ForestTemple");
    REQUIRE_FALSE(s.log.empty());
    CHECK(s.log[0].starts_with("hv place: #2 asked ForestTemple"));
    CHECK_FALSE(m.Frame(at("Kakariko", 3000)).ask);        // waits for the scene
    CHECK(m.Frame(at("", 4000)).log == std::vector<std::string>{"hv place: #2 taken (loading)"});
    const Mover::Step arrived = m.Frame(at("ForestTemple", 9000));
    REQUIRE_FALSE(arrived.log.empty());
    CHECK(arrived.log[0] == "hv place: #2 arrived in ForestTemple");
    CHECK_FALSE(m.Waiting());
    // The same setup told again (a reconnect, a save reload): no second move.
    m.Setup(started(2, "ForestTemple", "ForestTemple"));
    CHECK_FALSE(m.Waiting());
    // A new Start: moved again. Already there: no ask.
    m.Setup(started(3, "ForestTemple", "ForestTemple"));
    REQUIRE(m.Waiting());
    const Mover::Step there = m.Frame(at("ForestTemple", 20000));
    CHECK_FALSE(there.ask);
    CHECK(there.log == std::vector<std::string>{"hv place: #3 already in ForestTemple"});
    // A lost connection, then a rejoin told the same setup: still no second move.
    m.Drop();
    m.Setup(started(3, "ForestTemple", "ForestTemple"));
    CHECK_FALSE(m.Waiting());
    // A new session counts its setups from 1 again.
    m.NewSession();
    m.Setup(started(2, "FireTemple", "FireTemple"));
    CHECK(m.Waiting());
    // Stopped before the move: dropped.
    m.Setup(proto::HvSetup{proto::HvStage::staged, 2, 0, {}, {}});
    CHECK_FALSE(m.Waiting());
}

TEST_CASE("hv place: three tries, then the chat line, a refused ask gives up at once") {
    Mover m;
    m.Setup(started(1, "WaterTemple", "WaterTemple_FromLakeHylia"));
    std::uint64_t now = 0;
    int asks = 0;
    std::string chat;
    for (int i = 0; i < 200 && m.Waiting(); ++i) {
        const Mover::Step s = m.Frame(at("LakeHylia", now));
        asks += s.ask ? 1 : 0;
        if (!s.chat.empty()) chat = s.chat;
        now += 500;
    }
    CHECK(asks == CoopHvPlace::kTries);
    CHECK(chat == "Heroes vs Villains: could not move you to Water Temple: /teleport to the host");
    CHECK_FALSE(m.Waiting());
    Mover r;
    r.Setup(started(1, "IceCavern", "IceCavern_FromZoraFountain"));
    (void)r.Frame(at("ZoraFountain", 0));
    REQUIRE(r.Frame(at("ZoraFountain", CoopHvPlace::kSettleMs)).ask);
    const Mover::Step refused = r.Refused();
    CHECK(refused.chat == "Heroes vs Villains: could not move you to Ice Cavern: /teleport to the host");
    CHECK_FALSE(r.Waiting());
    // The host has no host to teleport to: it goes there itself.
    Mover h;
    h.Setup(started(1, "IceCavern", "IceCavern_FromZoraFountain"), true);
    (void)h.Frame(at("ZoraFountain", 0));
    REQUIRE(h.Frame(at("ZoraFountain", CoopHvPlace::kSettleMs)).ask);
    CHECK(h.Refused().chat == "Heroes vs Villains: could not move you to Ice Cavern: go there yourself; the others are sent there");
}

TEST_CASE("hv place: a round outside the setup's place is not started silently (the host is told)") {
    using CoopHvPlace::RoundOutsideLine;
    CHECK(RoundOutsideLine("", "Kakariko", "x").empty());                     // the whole world
    CHECK(RoundOutsideLine("FireTemple", "FireTemple", "Fire Temple").empty());   // there
    CHECK(RoundOutsideLine("FireTemple", "", "Fire Temple").empty());           // no scene read: the server decides
    CHECK(RoundOutsideLine("FireTemple", "DeathMountainCrater", "Fire Temple") ==
          "round: this setup's rounds are played in Fire Temple: go there first");
}

TEST_CASE("hv place: in play with no Link's actor yet (the first frames after a load): no ask, settled after he stands") {
    // rca-trial-start-warp-0144: the scene outlives Link (issue #341); a map change asked then is lost.
    Mover m;
    m.Setup(started(2, "ForestTemple", "ForestTemple"));
    REQUIRE(m.Waiting());
    Mover::Facts f = at("Kakariko", 0);
    f.link = false;
    for (std::uint64_t ms = 0; ms <= 3 * CoopHvPlace::kSettleMs; ms += 100) {
        f.now_ms = ms;
        CHECK_FALSE(m.Frame(f).ask);
    }
    const std::uint64_t t = 3 * CoopHvPlace::kSettleMs + 100;
    CHECK_FALSE(m.Frame(at("Kakariko", t)).ask);   // Link stands: settling from here
    CHECK_FALSE(m.Frame(at("Kakariko", t + CoopHvPlace::kSettleMs - 1)).ask);
    CHECK(m.Frame(at("Kakariko", t + CoopHvPlace::kSettleMs)).ask);
}
