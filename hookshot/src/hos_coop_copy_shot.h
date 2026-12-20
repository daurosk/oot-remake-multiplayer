/* SPDX-License-Identifier: GPL-3.0-or-later
   The copy context's shot on Hookshot (oot-remake-multiplayer, design-native-copies-uses-0144 U3; patches-v4 0082).

   A native copy (another player's real Player in our game) given their bow, slingshot or hookshot press plays the
   game's own aim and fire. What leaves its hand is data (AssginableItemParam / HookshotParam .ShootableActor:
   NormalArrow, Item_DekuSeed, Shootable_Hook): the AINB node OneShotShooterRequestCreateShootableActors (work
   main+0x293ff50) only RESERVES the shot (main+0x374d20 raises a count; the actor is made later, outside the copy's
   update), and OneShotShooterShoot WAKES the prepared one in the copy's own AINB update (read-native-copies-uses-0144
   N-U2). That shoot node's work is one more game function in the one wrap table (host/coop_bridge.c
   hos_coop_wrap_62); host/coop_world.c sends it to 0077's filter hos_coop_copy_ctx_wrap (host/coop_native_guard.c),
   which calls the module's write only while a copy context note is open: our own Link, an enemy and everyone else
   with no note open pass as shipped for a load or two.

   Read on main e0f3ccfa:
   - 62 shoot node work main+0x29408a0 (x0 the node; void). Its own end (main+0x2940dbc..dc8) marks the node done:
     its state word +0x18 = 0x80000000 | (word & 0x3fffffff), on every path. Refused inside a COPY's note (the module's
     write answers 1): the module writes that same done state and the function is skipped (phase 1 still comes): the
     copy's AINB goes on as after a shot, nothing is woken, the owner's stand-in stays the only shot.
   Plain C; Hookshot's host/hos_coop_copy_shot.h is the same file (tests/hookshot/module_test.cpp checks it). */
#ifndef HOS_COOP_COPY_SHOT_H
#define HOS_COOP_COPY_SHOT_H

#define HOS_COOP_WRAP_COPY_SHOOT 62u            /* main+0x29408a0: OneShotShooterShoot's work (x0 the node) */
#define HOS_COOP_COPY_SHOOT_STATE 0x18u         /* the node's state word */
#define HOS_COOP_COPY_SHOOT_DONE 0x80000000u    /* its top bits when done (the function's own end) */
#define HOS_COOP_COPY_SHOOT_KEEP 0x3fffffffu    /* the bits the end keeps */

#endif
