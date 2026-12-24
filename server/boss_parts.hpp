#pragma once
// design-boss-part-targets S1: the player a boss part with its own player (object_group::own_owner, Morpha's
// tentacles) should have. One pure function over plain structs; Session::part_owner fills the view.
//
// - Its owner is kept while fit, unless it holds 2+ of the root's own parts while a fit player holds none (even out).
// - Rotation: right at the part's own attack end (the edge, as a boss turn reads it), once it has counted the
//   root's turn_rule attack ends since its last owner change and held this owner turn_rule min_us, it goes to the
//   fit player holding the fewest of the root's own parts, if that player holds fewer than the owner would keep
//   (owner's count - 1 >= theirs). Ties: the next player number after the owner's, round. Only to a player that takes
//   turns (an owner that reads no attacks sends no edge: the part would stay with it for good) and stands within
//   reach. Never mid-attack (the caller holds it) or while the part is at life 0 or in its death or event animation.
// - Owner unfit or none: the fit player holding the fewest, then the nearest, then the lowest number; nobody fit:
//   the root's owner.
// - Joined attack (6a, object_state::parts_join on the root's samples): while the root's owner's game has a joined
//   order out (Bongo Bongo's clap), every own part goes to the root's owner when that player is fit; while the bit is
//   on, and after it until no own part of the root is mid-attack (hold), no rotation and no even out. A part at life
//   0 or in its death never joins. Mid-attack parts are held by the caller, so a part in its attack is not pulled.

#include "boss_turns.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace coop::server::boss_parts {

using PlayerKey = std::uint32_t;  // a ConnectionId

struct PartPlayer {
  PlayerKey id = 0;
  std::uint8_t number = 0;
  bool fit = false;           // up, playing, loaded the part, ready for the root's fight
  bool busy = false;          // (busy players are never picked; an owner is not let go for it)
  bool takes_turns = false;   // its game reads attacks (object_presence::takes_turns on the part)
  std::size_t held = 0;       // the root's own parts it holds (an asked part counts for the player it goes to)
  std::optional<double> distance;  // metres from its Link to the part; none: not known
};

struct PartState {
  bool attack_edge = false;        // its attack ended right now in its owner's game, after its last owner change
  std::uint32_t attack_ends = 0;   // attack ends since its last owner change
  std::uint64_t held_us = 0;       // time with this owner
  bool dying = false;              // life 0, or its death or event animation
};

struct PartView {
  std::optional<PlayerKey> owner;       // the part's owner
  std::optional<PlayerKey> root_owner;  // nobody fit: the part goes here, when its game has it
  std::vector<PartPlayer> players;          // every game that has the part (the owner too)
  PartState part;
  TurnRule rule;                        // the ROOT's row
  double reach_m = 40.0;                // boss_turn_m: a rotation's target stands within it
  bool join = false;                    // 6a: the root's last sample says parts_join (a joined order is out)
  bool hold = false;                    // 6a: after a join, an own part of the root is still mid-attack
  // design-boss-owner-model-0144 P1a (SessionConfig::boss_one_owner): one owner per part for the fight: no rotation and
  // no even out; it moves on the first pick, an unfit owner, nobody fit and a joined attack only.
  bool one_owner = false;
};

enum class Why { keep, first_pick, rotation, owner_unfit, even_out, nobody_fit, joined };

struct Pick {
  std::optional<PlayerKey> to;
  Why why = Why::keep;
  bool operator==(const Pick&) const = default;
};

inline const char* why_text(Why w) {
  switch (w) {
    case Why::keep: return "kept";
    case Why::first_pick: return "first pick";
    case Why::rotation: return "rotation: its attack ended";
    case Why::owner_unfit: return "owner unfit";
    case Why::even_out: return "even out";
    case Why::nobody_fit: return "nobody fit: the root's owner";
    case Why::joined: return "joined attack";
  }
  return "?";
}

inline Pick pick_part_owner(const PartView& v) {
  const PartPlayer* owner = nullptr;
  for (const PartPlayer& p : v.players) {
    if (v.owner && p.id == *v.owner) owner = &p;
  }
  const auto candidate = [&](const PartPlayer& p) { return p.fit && !p.busy && !(v.owner && p.id == *v.owner); };
  // First pick and even out: the fewest held, then the nearest (a known distance before none), then the lowest number.
  const PartPlayer* best = nullptr;
  const auto nearer = [](const PartPlayer& a, const PartPlayer& b) {
    if (a.distance && b.distance) return *a.distance < *b.distance;
    return a.distance.has_value() && !b.distance.has_value();
  };
  const auto same_place = [](const PartPlayer& a, const PartPlayer& b) {
    return a.distance.has_value() == b.distance.has_value() && (!a.distance || *a.distance == *b.distance);
  };
  for (const PartPlayer& p : v.players) {
    if (!candidate(p)) continue;
    if (!best || p.held < best->held ||
        (p.held == best->held && (nearer(p, *best) || (same_place(p, *best) && p.number < best->number)))) {
      best = &p;
    }
  }
  if (v.join && v.root_owner && !v.part.dying) {
    for (const PartPlayer& p : v.players) {
      if (p.id == *v.root_owner && p.fit && !p.busy) return {p.id, owner == &p ? Why::keep : Why::joined};
    }
  }
  if (owner && owner->fit) {
    if (v.join || v.hold) return {owner->id, Why::keep};
    if (v.one_owner) return {owner->id, Why::keep};
    if (owner->held >= 2 && best && best->held == 0) return {best->id, Why::even_out};
    const PartState& part = v.part;
    if (part.attack_edge && !part.dying && part.attack_ends >= v.rule.attack_ends_per_turn &&
        part.held_us >= v.rule.min_us && owner->held >= 1) {
      const PartPlayer* next = nullptr;
      const auto rank = [&](const PartPlayer& p) { return p.number > owner->number ? p.number : p.number + 256; };
      for (const PartPlayer& p : v.players) {
        if (!candidate(p) || !p.takes_turns || !p.distance || *p.distance > v.reach_m) continue;
        if (p.held + 1 > owner->held) continue;  // owner's count - 1 >= theirs
        if (!next || p.held < next->held || (p.held == next->held && rank(p) < rank(*next))) next = &p;
      }
      if (next) return {next->id, Why::rotation};
    }
    return {owner->id, Why::keep};
  }
  if (best) return {best->id, v.owner ? Why::owner_unfit : Why::first_pick};
  // Only when the root's owner has the part: Session drops a hand-over to a game without it, and it was asked again
  // on every tick (Morpha's tentacle, 2026-12-23).
  for (const PartPlayer& p : v.players) {
    if (v.root_owner && p.id == *v.root_owner) return {p.id, Why::nobody_fit};
  }
  return {};
}

}  // namespace coop::server::boss_parts
