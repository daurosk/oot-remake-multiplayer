/* SPDX-License-Identifier: GPL-3.0-or-later
   The far-skip ask on Hookshot (oot-remake-multiplayer, reports/design-enemy-copy-awake-0145.md phase 2; our patch 0101,
   patches-v4 0087).

   A copy of another player's enemy that its owner fights can stand still in our game while it is present (actor state
   4): the actor's own pre-calc main+0x2c1bbb0 (vtable main+0x4b25e18 +0x190) reads the game's level-of-detail flags,
   u16 [[actor+0x270]+0xb0]+0xc4, at two tests and adds a request to the actor's request tree (+0x468; the OR at +0x464)
   for each one that says "far":
     site 1 (HOS_COOP_FAR_SKIP_CALC), main+0x2c1bc10  ldrh w9,[x20,#0xc4]; bics wzr,w10,w9; b.ne main+0x2c1bd14
       (x19 the actor, x20 the component): flag bits 1 and 2 set -> request 0x248e9a85, mask 0x1 or 0x201 (the calc's
       short path: no Life step, no BSA update); the exit main+0x2c1bd14 removes it when it is on.
     site 2 (HOS_COOP_FAR_SKIP_LEVEL), main+0x12bac8  ldrh w8,[x21,#0xc4]; tbz w8,#4,main+0x12c3e0 (in main+0x12ba80,
       called by the pre-calc at main+0x2c1c044; x20 the actor, x21 the component): flag bit 4 set -> request 0x69eb5887,
       mask 0xe040 + flag bits (the BSA update gated by 0x40); the exit main+0x12c3e0 (w8 = the flags) leaves 0xe040 out.
   The patch reads the module's held count first (hos_coop_far_skip_words()[0], a relaxed atomic load): 0, or no module,
   -> the game's own instructions and nothing else. Not 0 -> world event HOS_COOP_WORLD_CALC_SKIP_ASK (site 1) or
   HOS_COOP_WORLD_LEVEL_SKIP_ASK (site 2) (the module's hos_coop_actors.h: a = the actor, b = the address of a uint32
   holding 0). The module sets it to 1 only for an actor it holds (lichii/hook/coop_copy_awake.h Table): the pre-calc
   then goes on at that test's own "not far" exit, with the flags in w9 / w8 as the game's own load leaves them. Nothing
   is written to the game: release = the module stops answering, and the next frame's tests add the requests again.
   The word lives as long as the module (never unloaded). Hookshot's host/hos_coop_far_skip.h is the same file. Plain C. */
#ifndef HOS_COOP_FAR_SKIP_H
#define HOS_COOP_FAR_SKIP_H

#include <stdint.h>

#define HOS_COOP_FAR_SKIP_CALC 1u    /* site 1: the calc skip test (main+0x2c1bc10) */
#define HOS_COOP_FAR_SKIP_LEVEL 2u   /* site 2: the level test (main+0x12bac8) */
#define HOS_COOP_FAR_SKIP_WORDS 1    /* word 0: how many copies the module holds now (0: never asked) */

typedef const uint32_t *(*hos_coop_far_skip_words_fn)(void);   /* the module's held count word */

#endif
