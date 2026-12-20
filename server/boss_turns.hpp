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
  // design-boss-target-steer-0142: the boss's owner game puts the player it goes at in its own target slot
  // (lichii/hook/coop_boss_aim.h): it takes no turns and keeps one owner for the fight (next_turn gives none); the
  // non-turn hand-overs (owner down, paused, away, left) are kept. table = false gives the default row back.
  bool steered = false;
  // design-boss-owner-model rule 1 (one owner for the fight; hand-over only when the owner is down, away, left or
  // paused, never mid-attack) and rule 4 (a hit on a copy goes to the owner, who decides): a stun by a copy does NOT
  // hand the boss over (Session::on_damage). Its DAMAGE 0 with the stun's hit record still goes to the owner, whose
  // game replays the hit (coop_objects_sync.cpp ReplayStuns): the owner's boss takes the stun in its own AI and every
  // copy follows. fix-dodongo-roll-0144 (issue 437): King Dodongo ate a bomb in a copy's game only, and the hand-over
  // to that player came mid-roll or mid-move; the new owner's body lay where its own copy ate the bomb while the
  // move state put in (his roll corner and target place) was the old owner's, so his next roll aimed across the
  // lava pit, where no wall ends it ('held Rolling_Loop 25 s'). table = false gives the default row (stuns hand over).
  bool stun_stays = false;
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
  // design-boss-target-steer-0142 phase 1: steered (CoopBossAim::Steered), no turns. Its old row was {2, 6 s}.
  if (actor == "Enemy_DungeonBoss_Gohma") return {2, 6'000'000, false, true};
  // King Dodongo: design-boss-target-steer-0142 phase 3, steered (no turns). Its old row was the default.
  // fix-dodongo-roll-0144: his stun (a bomb he ate in a copy's game) stays with his owner (stun_stays).
  if (actor == "Enemy_DungeonBoss_Dodongo") return {1, boss_turn_us, false, true, true};
  // Barinade: design-boss-target-steer-0142 phase 3, steered (no turns); her own-owner parts keep theirs.
  if (actor == "Enemy_DungeonBoss_Barinade") return {1, boss_turn_us, false, true};
  // Volvagia: design-boss-target-steer-0142 phase 3, steered (no turns).
  if (actor == "Enemy_DungeonBoss_Volvagia") return {1, boss_turn_us, false, true};
  // Ganon (both halves: the second half is a part of his group): the player he faces is the bait and the others
  // need time behind him at the tail; a turn at every swing turned him round before anyone got there.
  // design-boss-target-steer-0142 phase 3: steered (no turns); the player he goes at is the bait. Old row {2, 6 s}.
  if (actor == "Enemy_DungeonBoss_Ganon") return {2, 6'000'000, false, true};
  // Bongo Bongo: today's count and time, and his hands' attack ends turn the whole group (S3). Since design phase 6b
  // his hands are own_owner parts (a player each, S1) when the game wraps both hand sites (v3 0099 / v4 0076), which S3
  // never counts (session.cpp: plain parts only), so the row is left on: it acts only for a game whose hands are still
  // plain (an older client, or an exe without both wraps).
  if (actor == "Enemy_DungeonBoss_BongoBongo") return {1, boss_turn_us, true};
  return fallback;
}

}  // namespace coop::server
