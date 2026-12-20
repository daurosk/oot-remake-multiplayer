// SPDX-License-Identifier: GPL-3.0-or-later
// rca-trial-bystander-0144 fix 5.1: a Trial of Courage run is its own world on the wire (coop/protocol/scene_world.hpp).

#include <doctest/doctest.h>

#include <ostream>  // doctest prints string_view through it
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop/protocol/scene_world.hpp"
#include "samples.hpp"

using namespace coop::protocol;

TEST_CASE("scene world: a scene to the wire and from it, in each world") {
  CHECK(scene_to_wire("HyruleField_Adult", false) == "HyruleField_Adult");   // (no run: as before)
  CHECK(scene_to_wire("HyruleField_Adult", true) == "T~HyruleField_Adult");
  CHECK(scene_to_wire("~HyruleField_Adult", true) == "HyruleField_Adult");   // (the story, seen from a run)
  CHECK(scene_to_wire("~HyruleField_Adult", false) == "T~HyruleField_Adult");
  CHECK(scene_to_wire("", true).empty());
  CHECK(scene_from_wire("T~HyruleField_Adult", true) == "HyruleField_Adult");
  CHECK(scene_from_wire("T~HyruleField_Adult", false) == "~HyruleField_Adult");
  CHECK(scene_from_wire("HyruleField_Adult", true) == "~HyruleField_Adult");
  CHECK(scene_from_wire("HyruleField_Adult", false) == "HyruleField_Adult");
  CHECK(scene_from_wire("", false).empty());
  CHECK(scene_from_wire("", true).empty());
  for (const bool sender : {false, true}) {
    for (const bool receiver : {false, true}) {
      const std::string got = scene_from_wire(scene_to_wire("KokiriForest_Child", sender), receiver);
      CHECK(got == (sender == receiver ? "KokiriForest_Child" : "~KokiriForest_Child"));
      CHECK(other_world(got) == (sender != receiver));
      // Sent back by the receiver, the sender reads its own scene again.
      CHECK(scene_from_wire(scene_to_wire(got, receiver), sender) == "KokiriForest_Child");
    }
  }
  CHECK(bare_scene("~HyruleField_Adult") == "HyruleField_Adult");
  CHECK(bare_scene("T~HyruleField_Adult") == "HyruleField_Adult");
  CHECK(bare_scene("HyruleField_Adult") == "HyruleField_Adult");
  CHECK(other_world("~X"));
  CHECK_FALSE(other_world("X"));
  CHECK_FALSE(other_world(""));
}

TEST_CASE("scene world: the longest scene of a run still fits the codec") {
  PlayerSample s = test::full_sample();
  s.scene = scene_to_wire("KakarikoVillage_Adult_Alternative", true);
  std::vector<std::uint8_t> out;
  CHECK(encode(Message{s}, out) == Error::none);
}

// Every message type that carries a scene, as the codec writes one (codec.cpp: each scene string read with
// kMaxSceneChars, HV_SETUP's with kMaxActorNameChars, JOIN_PARTNER's target; LOCAL_SAMPLE's carried sample below).
// The world messages every_message() leaves out (codec_test.cpp builds them in its own cases).
std::vector<Message> with_world_messages() {
  std::vector<Message> all = test::every_message();
  GrassCut c;
  c.scene = "HyruleField_Child";
  c.position = {189.57f, 157.52f, 24.04f};
  c.radius = 0.525f;
  c.flags = 0x0c;
  all.push_back(c);
  WorldBreak b;
  b.scene = "KakarikoVillage_Child";
  b.hash = 0x8796851d6bbe37cull;
  b.position = {-16.6f, 30.7f, 4.0f};
  all.push_back(b);
  WorldMove v;
  v.scene = "ForestTemple";
  v.hash = 0x1122334455667788ull;
  v.time_us = 123'456'789;
  v.position = {1.0f, 2.0f, 3.0f};
  v.rotation = {0.0f, 0.70710678f, 0.0f, 0.70710678f};
  all.push_back(v);
  WorldPlace p;
  p.scene = "ForestTemple";
  p.hash = 0x1122334455667788ull;
  p.position = {4.0f, 2.0f, 3.0f};
  all.push_back(p);
  WorldHit h;
  h.scene = "Kakariko";
  h.hash = 0x70;
  h.at = {1.0f, 2.0f, 3.0f};
  h.from = {1.5f, 2.0f, 4.0f};
  all.push_back(h);
  SignCut s;
  s.scene = "KokiriForest_Child";
  s.hash = 0x99;
  SignWord w;
  w.key = std::uint64_t{2} << 32;
  s.words.push_back(w);
  all.push_back(s);
  PlatformClock k;
  k.player_number = 2;
  k.scene = "DodongoCavern";
  k.server_time_us = 123'456'789;
  k.ticks.push_back({0x7f36b7404e6b5890ull, (std::uint64_t{5} << 32) | 0x44, 3.25f, 1.0f, 6.0f});
  all.push_back(k);
  PlatformCounter n;
  n.player_number = 3;
  n.scene = "DodongoCavern";
  n.server_time_us = 77'000'000;
  n.ticks.push_back({0x1234567890abcdefull, 3'000'000, 1'250'000, 7});
  all.push_back(n);
  all.push_back(SwitchState{0, "DodongoCavern", "A", {}, 1, true});
  return all;
}

TEST_CASE("scene world: every message with a scene is visited, and no other") {
  const std::set<MessageType> expected = {
      MessageType::player_sample, MessageType::join_partner, MessageType::object_present, MessageType::grass_cut,
      MessageType::world_break,   MessageType::world_move,   MessageType::world_place,    MessageType::world_hit,
      MessageType::drop_spawn,    MessageType::drop_ask,     MessageType::boss_room,      MessageType::sign_cut,
      MessageType::dungeon_event, MessageType::platform_clock, MessageType::platform_counter,
      MessageType::boss_scene,    MessageType::switch_state, MessageType::player_form,    MessageType::hv_setup,
      MessageType::mirror_body,   MessageType::local_sample};
  std::set<MessageType> seen;
  std::size_t changed = 0;
  for (const Message& m : with_world_messages()) {
    std::vector<std::uint8_t> before;
    REQUIRE(encode(m, before) == Error::none);
    bool has = false;
    for_each_scene(m, [&](const std::string& s) { has = has || !s.empty(); });
    if (has) seen.insert(type_of(m));
    // No run: not a byte changes.
    CHECK_FALSE(scenes_change_to_wire(m, false));
    Message story = m;
    scenes_to_wire(story, false);
    CHECK(story == m);
    // In a run: every scene goes out as "T~" + name, and a run game reads it back as it was.
    Message run = m;
    scenes_to_wire(run, true);
    std::vector<std::uint8_t> wire;
    REQUIRE(encode(run, wire) == Error::none);
    CHECK((wire != before) == has);
    CHECK(scenes_change_to_wire(m, true) == has);
    if (!has) continue;
    ++changed;
    Message back = run;
    scenes_from_wire(back, true);
    CHECK(back == m);
    // A story game reads each as the other world's.
    Message other = run;
    scenes_from_wire(other, false);
    for_each_scene(std::as_const(other), [&](const std::string& s) { CHECK((s.empty() || other_world(s))); });
  }
  for (const MessageType t : expected) {
    INFO("type " << type_name(static_cast<std::uint16_t>(t)));
    CHECK(seen.count(t) == 1);
  }
  for (const MessageType t : seen) {
    INFO("type " << type_name(static_cast<std::uint16_t>(t)));
    CHECK(expected.count(t) == 1);
  }
  CHECK(changed >= expected.size());
}

TEST_CASE("scene world: the sample a LOCAL_SAMPLE carries goes out as the run's too") {
  const auto inner = encode(Message{test::full_sample()});
  REQUIRE(inner.has_value());
  const Message m = LocalSample{2, *inner};
  CHECK_FALSE(scenes_change_to_wire(m, false));
  CHECK(scenes_change_to_wire(m, true));
  Message run = m;
  scenes_to_wire(run, true);
  Message carried;
  REQUIRE(decode(std::span<const std::uint8_t>(std::get<LocalSample>(run).inner), carried) == Error::none);
  REQUIRE(std::get<PlayerSample>(carried).scene.has_value());
  CHECK(*std::get<PlayerSample>(carried).scene == "T~spot00");
  CHECK(std::get<LocalSample>(run).seat == 2);
  Message back = run;
  scenes_from_wire(back, true);
  CHECK(back == m);
}
