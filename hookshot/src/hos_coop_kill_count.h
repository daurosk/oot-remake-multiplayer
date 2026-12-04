/* SPDX-License-Identifier: GPL-3.0-or-later
   The game's kill count add, on Hookshot (oot-remake-multiplayer, reports/design-form-unlock-counts.md phase 2a: the
   count gate; a kill in the Boss Rush hall, of another game's enemy copy, or with no player's hit adds nothing).

   One wrapped game function more in the one wrap table (patch 0005's nx2/coop_world_wraps.py WRAPS; the id is in the
   one wrap space of hos_coop_world.h). Patch 0070 adds its row and this file (Hookshot's host/hos_coop_kill_count.h
   is the same file). The module's hos_coop_wrap gets it; Hookshot announces it in HOS_COOP_WORLD_HELLO's bits. The row:
     (46, 0x94ba80, (0x79405808, 0x36581248, 0xd503237f, 0xd10103ff, 0xa9027bfd, 0xf9001bf3)),
   Plain C. */
#ifndef HOS_COOP_KILL_COUNT_H
#define HOS_COOP_KILL_COUNT_H

/* main+0x94ba80: the ONE place the game adds an enemy kill to its saved counter DefeatedEnemyNum.<kind> (called from
   the death procedure at main+0x2de76ec and from its thin caller main+0x94ba60). x0 is a component, [x0+0x18] its
   actor. It returns at once unless bit 0x800 of the halfword [x0+0x2c] is set (ldrh w8, [x0, #0x2c]; tbz w8, #0xb),
   clears that bit (and w8, w8, #0xfffff7ff; strh), then reads the actor's component table [[x0+0x18]+0x270] and adds
   1 to the kind's counter; it never asks who killed it. At phase 0, when the bit is set, the module asks its count
   gate (coop_kill_gate.h): "count" -> the game's function runs untouched; "no" -> the module clears bit 0x800 as the
   function would and answers 1, so the function is not run (it returns nothing). Bit clear: nothing (the function
   runs and returns at once). Every solo game with forms off gets the game's own add. */
#define HOS_COOP_WRAP_KILL_COUNT 46u

#endif
