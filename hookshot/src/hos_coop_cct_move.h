/* SPDX-License-Identifier: GPL-3.0-or-later
   A boss copy's CCT move state on Hookshot (oot-remake-multiplayer, design-boss-rally-0151 phase B; patch 0102,
   patches-v4 0093).

   A boss copy (another player's boss in our game) runs on its owner's CCT move state: the module puts the owner's state
   in through the game's own change (lichii/hook/coop_brain_state.cpp, fix-gohma-walls-0144). The copy's own AI may
   still ask another one (Phantom Ganon's knock-down asks NextMoveState 1, the fall, every frame its end does not come),
   so its body fell under the floor between our puts. The change is one more game function in the one wrap table, and
   the module refuses there the ask of a gated boss copy for any state but its owner's (lichii/hook/coop_cct_gate.h).

   Read on main e0f3ccfa:
   - 63 OneShotPhysicsCctChangeMoveState's execute main+0x28fff10 (x0 the node; void). The actor is
     [[[node + 8] + 8] + 0x1f0], the asked state the u32 at [[node + 0x20] & ~3]. Its own end (main+0x28fffb0..c4)
     marks the node done: its state word +0x18 = 0x80000000 | (word & 0x3fffffff), as patch 0082's shoot node. Refused
     (phase 0 answers 1): the module writes that same done state and the function is skipped: the copy's AI goes on as
     after a change, its CCT keeps its owner's state. Our own puts run inside the module's own call and pass.
   Plain C; Hookshot's host/hos_coop_cct_move.h is the same file (tests/hookshot/module_test.cpp checks it). */
#ifndef HOS_COOP_CCT_MOVE_H
#define HOS_COOP_CCT_MOVE_H

#define HOS_COOP_WRAP_CCT_MOVE 63u              /* main+0x28fff10: OneShotPhysicsCctChangeMoveState's execute (x0 the node) */
#define HOS_COOP_CCT_MOVE_HOLDER 0x08u          /* node + 8: -> + 8 -> + 0x1f0 the actor */
#define HOS_COOP_CCT_MOVE_VALUE 0x20u           /* node + 0x20: the asked state's word (low 2 bits are tags) */
#define HOS_COOP_CCT_MOVE_STATE 0x18u           /* the node's state word */
#define HOS_COOP_CCT_MOVE_DONE 0x80000000u      /* its top bits when done (the function's own end) */
#define HOS_COOP_CCT_MOVE_KEEP 0x3fffffffu      /* the bits the end keeps */

#endif
