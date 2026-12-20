// SPDX-License-Identifier: GPL-3.0-or-later
//
// A Trial of Courage run is its own world (rca-trial-bystander-0144 fix 5.1). A game that plays its run file names
// its scene "T~" + name on the wire, so the server's tables (scene-scoped relays, kept breaks, drops, switches) and
// every game's own same-scene checks hold the run and the story apart, though the field arena IS a story scene.
// Inside a game a scene of the OTHER world reads "~" + name: never a game scene, so it is "elsewhere" everywhere
// (puppets, made enemies, hits, lifting, drops, DBNO's here). The server sees opaque strings; an older game reads
// "T~name" as an unknown scene (elsewhere). Only the client's two funnels convert (coop/net/src/client.cpp: sending,
// and the head of the receive path). A game with no run on sends every byte as before.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop/protocol/messages.hpp"

namespace coop::protocol {

inline constexpr std::string_view kRunWorldPrefix = "T~";  // on the wire: a scene of a run
inline constexpr char kOtherWorldMark = '~';                // in a game: a scene of the other world
// The longest scene name the game has (KakarikoVillage_Adult_Alternative): with the prefix it still fits the codec.
inline constexpr std::size_t kLongestSceneChars = 33;
static_assert(kLongestSceneChars + kRunWorldPrefix.size() <= kMaxSceneChars);
static_assert(kLongestSceneChars + kRunWorldPrefix.size() <= kMaxActorNameChars);  // (HV_SETUP's scene)

// True for a scene as a game holds it that is in the other world ("~name").
inline bool other_world(std::string_view scene) { return !scene.empty() && scene.front() == kOtherWorldMark; }

// The game's own scene name, for labels (party list, map): without "~" or "T~".
inline std::string_view bare_scene(std::string_view scene) {
  if (scene.starts_with(kRunWorldPrefix)) return scene.substr(kRunWorldPrefix.size());
  if (other_world(scene)) return scene.substr(1);
  return scene;
}

// A scene as a game holds it -> as the wire has it. `in_run`: the sending game plays its run file.
inline std::string scene_to_wire(std::string_view scene, bool in_run) {
  if (scene.empty()) return {};
  const bool other = other_world(scene);
  const std::string_view bare = other ? scene.substr(1) : scene;
  const bool run_world = in_run != other;  // ours in a run, or the other world's seen from the story
  return run_world ? std::string(kRunWorldPrefix) + std::string(bare) : std::string(bare);
}

// A scene as the wire has it -> as a game holds it: our world's the bare name, the other world's "~" + name.
inline std::string scene_from_wire(std::string_view wire, bool in_run) {
  if (wire.empty()) return {};
  const bool run_world = wire.starts_with(kRunWorldPrefix);
  const std::string_view bare = run_world ? wire.substr(kRunWorldPrefix.size()) : wire;
  return run_world == in_run ? std::string(bare) : kOtherWorldMark + std::string(bare);
}

namespace scene_world_detail {
// The scene strings of one message itself (a LOCAL_SAMPLE's carried sample: for_each_scene).
template <class M, class F>
void visit_flat(M& message, F& f) {
  std::visit(
      [&](auto& m) {
        using T = std::remove_cvref_t<decltype(m)>;
        if constexpr (std::is_same_v<T, JoinPartner>) {
          if (m.target) f(m.target->scene);
        } else if constexpr (requires { m.scene; }) {
          using S = std::remove_cvref_t<decltype(m.scene)>;
          if constexpr (std::is_same_v<S, std::string>) {
            f(m.scene);
          } else if constexpr (std::is_same_v<S, std::optional<std::string>>) {
            if (m.scene) f(*m.scene);
          }
        }
      },
      message);
}
}  // namespace scene_world_detail

// Calls f(scene) for EVERY scene string of the message (a scene member of any type, PLAYER_SAMPLE's optional one,
// JOIN_PARTNER's target, and the sample a LOCAL_SAMPLE carries: decoded, and written back when f changed it).
// M is Message or const Message; f takes std::string& or const std::string&.
template <class M, class F>
  requires std::is_same_v<std::remove_const_t<M>, Message>
void for_each_scene(M& message, F&& f) {
  if (auto* local = std::get_if<LocalSample>(&message)) {
    Message inner;
    if (decode(std::span<const std::uint8_t>(local->inner), inner) != Error::none) return;
    if constexpr (std::is_const_v<M>) {
      scene_world_detail::visit_flat(std::as_const(inner), f);
    } else {
      bool changed = false;
      auto g = [&](std::string& s) {
        const std::string was = s;
        f(s);
        changed = changed || s != was;
      };
      scene_world_detail::visit_flat(inner, g);
      if (!changed) return;
      if (auto bytes = encode(inner)) local->inner = std::move(*bytes);
    }
    return;
  }
  scene_world_detail::visit_flat(message, f);
}

// True when scenes_to_wire would change the message (no copy needed otherwise).
inline bool scenes_change_to_wire(const Message& message, bool in_run) {
  bool change = false;
  for_each_scene(message, [&](const std::string& s) { change = change || (!s.empty() && (in_run || other_world(s))); });
  return change;
}

inline void scenes_to_wire(Message& message, bool in_run) {
  for_each_scene(message, [&](std::string& s) { s = scene_to_wire(s, in_run); });
}

inline void scenes_from_wire(Message& message, bool in_run) {
  for_each_scene(message, [&](std::string& s) {
    if (in_run || s.starts_with(kRunWorldPrefix)) s = scene_from_wire(s, in_run);
  });
}

}  // namespace coop::protocol
