/* SPDX-License-Identifier: GPL-3.0-or-later
   An enemy AI's choice of its target on Hookshot (oot-remake-multiplayer, larvae-targets; patches-v4 0102).

   A boss's small enemies (Gohma's larvae, King Dodongo's babies) are shared out among the players by the owner's game
   (lichii/hook/coop_boss_aim.h HelperShare). Their AI chose the nearest Link again and wrote it over the share. The write
   is one more game function in the one wrap table, and the module refuses there the choice of another player for a slot
   that holds the player our share gives it (lichii/hook/coop_target_hold.h).

   Read on main e0f3ccfa:
   - 21 main+0x88eb10: write a perceived actor into a Target slot (x0 the slot; x1 the perceived actor's data, its object
     at +0xd0, 0: nothing is written; x2 the options; void). 18 callers: EnemyCommonTargetSearchAndSetModule's choice
     (main+0x838170, twice) and behaviour nodes. Refused (phase 0 answers 1): the slot stays as it is.
   Id 21 is also the pad's stick site (patches-v4 0008), which comes at phase 2 only; a wrap comes at 0 and 1.
   Plain C; Hookshot's host/hos_coop_target_set.h is the same file (tests/hookshot/module_test.cpp checks it). */
#ifndef HOS_COOP_TARGET_SET_H
#define HOS_COOP_TARGET_SET_H

#define HOS_COOP_WRAP_TARGET_SET 21u            /* main+0x88eb10 (x0 the slot, x1 the perceived actor's data) */
#define HOS_COOP_TARGET_SET_ACTOR 0xd0u         /* the data's perceived object, not the actor */

#endif
