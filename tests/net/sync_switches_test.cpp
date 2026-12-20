// SPDX-License-Identifier: GPL-3.0-or-later
// build-sync-net-lanes-0144 P2: the sync switches (coop/net/sync_switches.hpp).
#include <doctest/doctest.h>

#include <map>
#include <string>
#include <vector>

#include "coop/net/lanes.hpp"
#include "coop/net/sync_switches.hpp"

using namespace coop::net;
using coop::protocol::MessageType;

TEST_CASE("sync switches: on unless 0 or off, each with its own line") {
  CHECK(switch_on(nullptr));
  CHECK(switch_on(""));
  CHECK(switch_on("1"));
  CHECK(switch_on("on"));
  CHECK_FALSE(switch_on("0"));
  CHECK_FALSE(switch_on("off"));
  CHECK_FALSE(switch_on("OFF"));
  CHECK_FALSE(switch_on("Off"));
  // Every line is its own, and every feature has one.
  for (std::size_t i = 0; i < kSyncSwitches.size(); ++i) {
    CHECK(static_cast<std::size_t>(kSyncSwitches[i].feature) == i);
    for (std::size_t j = i + 1; j < kSyncSwitches.size(); ++j) CHECK(kSyncSwitches[i].env != kSyncSwitches[j].env);
  }
}

TEST_CASE("sync switches: from the lines, the types a switched-off feature neither sends nor takes") {
  std::map<std::string, std::string> env{{"LICHII_COOP_SYNC_SOUNDS", "0"}, {"LICHII_COOP_SYNC_DOORS", "off"},
                                         {"LICHII_COOP_SYNC_CARRY", "0"}, {"LICHII_COOP_SYNC_HORSES", "1"}};
  const auto s = SyncSwitches::from([&](const char* name) -> const char* {
    auto it = env.find(name);
    return it == env.end() ? nullptr : it->second.c_str();
  });
  CHECK(s.on(SyncFeature::horses));
  CHECK_FALSE(s.on(SyncFeature::doors));
  CHECK_FALSE(s.on(SyncFeature::sounds));
  CHECK(s.on(SyncFeature::navi));
  CHECK_FALSE(s.on(SyncFeature::carry));
  CHECK(s.on(SyncFeature::boss_pull));
  CHECK(s.line() == "horses on, doors off, sounds off, navi on, carry off, boss pull-in on");
  // Carry is a step in the game (our Link refuses every lift), not a type: its asks and answers still go.
  CHECK(s.off_types() == std::vector<std::uint16_t>{static_cast<std::uint16_t>(MessageType::door_play),
                                                    static_cast<std::uint16_t>(MessageType::link_sound),
                                                    static_cast<std::uint16_t>(MessageType::link_effect),
                                                    static_cast<std::uint16_t>(MessageType::enemy_sound)});
  // None set: everything on, nothing kept back.
  const auto all = SyncSwitches::from([](const char*) -> const char* { return nullptr; });
  CHECK(all.off_types().empty());
  CHECK(all.line() == "horses on, doors on, sounds on, navi on, carry on, boss pull-in on");
  // The older Navi line switches the Navi lane.
  const auto navi = SyncSwitches::from([](const char* n) -> const char* {
    return std::string(n) == "LICHII_COOP_FAIRY" ? "0" : nullptr;
  });
  CHECK(navi.off_types() == std::vector<std::uint16_t>{static_cast<std::uint16_t>(MessageType::navi_sample),
                                                       static_cast<std::uint16_t>(MessageType::navi_state)});
}

TEST_CASE("lane lines: what a sync switch kept back is counted as off") {
  LaneTable t;
  t.off(Lane::sounds);
  t.off(Lane::sounds);
  CHECK(lane_lines(t.take(), 30'000) ==
        std::vector<std::string>{"sounds: out 0.0 KB/s, in 0.0 KB/s, skipped 0, lost 0, off 2"});
}
