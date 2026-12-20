/* SPDX-License-Identifier: GPL-3.0-or-later
   Our Link's battle stance on Hookshot (oot-remake-multiplayer, reports/design-battle-stance-per-player-0142.md P1;
   our patch 0097).

   The game's "in battle" state is one u32 per game ([[main+0x4e371e8]+0x3c90], 1 = set), set by the battle object's
   update from a list of the actors holding it. An enemy copy we do not own runs its own AI in our game and can hold it
   for another player's fight, and our Link then takes the ready stance. The stance test main+0xbbc50 (its head tests
   [x0+0x1c2e] bit 2; x0 a Player component, x21 = [x0+0x18] its actor) reads the state once, in main of
   e0f3ccfaf50065ae (word checked):
     main+0xbbca0 b97c9108 ldr w8,[x8,#0x3c90]  then cmp w8,#1 (main+0xbbca4); b.eq main+0xbbe58 (return 1)
   Patch 0097 (nx2/coop_stance.py) guards that load (Lifter.unless): when x21 is the actor the module names, w8 gets 0
   ("not in battle") and the test goes on to its other reasons (the Player's own attention, the recent-hit timers);
   else the load runs as shipped. The state itself, its other five readers and every other actor are untouched.
   The module's export hos_coop_stance_words() gives HOS_COOP_STANCE_WORDS words: word 0 is our Link's actor while
   every actor holding the state is another player's copy, not targeting us and no boss (lichii/hook/coop_stance.h),
   else 0. The module writes it with relaxed atomic stores; Hookshot reads it with relaxed atomic loads. The words live
   as long as the module (never unloaded). Hookshot's host/hos_coop_stance.h is the same file. Plain C. */
#ifndef HOS_COOP_STANCE_H
#define HOS_COOP_STANCE_H

#include <stdint.h>

#define HOS_COOP_STANCE_WORDS 1

typedef const uint64_t *(*hos_coop_stance_words_fn)(void);   /* the module's answer word */

#endif
