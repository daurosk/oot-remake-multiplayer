#pragma once
// design-boss-part-targets S2: how long one player keeps a boss (Session::next_turn) or one own part of it
// (boss_parts.hpp pick_part_owner) before the next player's turn. The changed rows are judgement, not measured:
// SessionConfig::boss_turn_table = false gives every boss the default row (the way back).

#include <cstdint>
#include <string_view>

namespace coop::server {

struct TurnRule {
  // Attack ends with one owner before a turn (counted since the last change of owner).
  std::uint32_t attack_ends_per_turn = 1;
  // The least time with one owner, in microseconds.
  std::uint64_t min_us = 0;
  // S3: an attack end of a plain (not own_owner) part of the group counts as the root's (Bongo Bongo: his hands'
  // phase has no attack on the body, so without it only the body's owner was ever attacked).
  bool part_edges = false;
  bool operator==(const TurnRule&) const = default;
};

// The row of a boss by its actor name (a part reads its ROOT's row). Every boss not listed, an unknown name and
// table = false (SessionConfig::boss_turn_table: the way back if a number is wrong) give the default row:
// one attack end and boss_turn_us, today's rule.
inline TurnRule turn_rule(std::string_view actor, std::uint64_t boss_turn_us, bool table = true) {
  const TurnRule fallback{1, boss_turn_us, false};
  if (!table) return fallback;
  // Twinrova: the Mirror Shield needs three absorbed shots of one element from ONE player; a turn at every shot
  // gives each player one and nobody ever charges. 4 = three and one to spare. The sisters' root is the battle
  // manager while it is loaded, else the fused Twinrova (coop_objects_sync.cpp GroupsOf), so both carry the row.
  // In stage 2 the manager and the sisters are gone (both games remove them at the merge, docs/dungeons-boss.md
  // "A part cut loose"), so the fused Twinrova is a root of her own and turns by this row.
  if (actor == "Enemy_KotakeKoumeBattleManager" || actor == "Enemy_DungeonBoss_Twinrova") {
    return {4, 12'000'000, false};
  }
  // Queen Gohma: her claw is one short attack and she must crawl to her target first; a turn at every claw sent her
  // back and forth between two players without reaching either (report 138's shuttle).
  if (actor == "Enemy_DungeonBoss_Gohma") return {2, 6'000'000, false};
  // Ganon (both halves: the second half is a part of his group): the player he faces is the bait and the others
  // need time behind him at the tail; a turn at every swing turned him round before anyone got there.
  if (actor == "Enemy_DungeonBoss_Ganon") return {2, 6'000'000, false};
  // Bongo Bongo: today's count and time, and his hands' attack ends turn the whole group (S3) until the hands have
  // players of their own (design phase 6b turns this off).
  if (actor == "Enemy_DungeonBoss_BongoBongo") return {1, boss_turn_us, true};
  return fallback;
}

}  // namespace coop::server
