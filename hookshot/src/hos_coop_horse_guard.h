/* SPDX-License-Identifier: GPL-3.0-or-later
   The horse guard on Hookshot (oot-remake-multiplayer, reports/design-epona-native-seat-0144.md Phase 2, guard layer
   (b); its patch 0095). With LICHII_COOP_HORSE_SEAT another player's horse is drawn as the game's own Animal_Epona_Adult
   (the module's coop_ride.h), its brain held. Three game functions would make a horse ours; they go into the one wrap
   table (patch 0005's nx2/coop_world_wraps.py install; rows in nx2/coop_horse_guard.py, ids in the one wrap space of
   hos_coop_world.h) and reach the module's hos_coop_wrap. At phase 0 the module answers 1 (the game's function is not
   run: each returns nothing) when the horse is one of its copies, else 0 (as shipped). Solo and co-op with no copy:
   always 0.

   Read on main e0f3ccfa (coord-multiplayer reports/main.flat):
   - 56 last ridden main+0x329f0c0 (x0 the OwnedHorseMgr, x1 the horse, w2 a flag): links x1 at mgr+0xa0
     (main+0x2bc440 at main+0x329f0f8); callers 0x28e5280 (OneShotHorseSetLastRiddenAnimal), 0x26fdbb4, 0x26fddc0,
     0x2b23408, 0x2b23538, 0x2b236d0, 0x2b239f4.
   - 57 copy and register owned main+0x329d500 (x0 the manager, x1 the horse): ExecuteHorseCopyAndRegisterOwnedHorse's
     ask for a horse at that horse's place (sole caller main+0x26fd8e8).
   - 58 register owned main+0x2e3d170 (x0 a part, the horse at [x0+0x18], as main+0x2e3d2b0 reads it):
     OneShotHorseRegisterOwnedHorse's write into the owned list (sole caller main+0x28e3c00).
   Plain C; Hookshot's host/hos_coop_horse_guard.h is the same file (tests/hookshot/module_test.cpp checks it). */
#ifndef HOS_COOP_HORSE_GUARD_H
#define HOS_COOP_HORSE_GUARD_H

#define HOS_COOP_WRAP_HORSE_LAST_RIDDEN 56u   /* main+0x329f0c0: x1 linked as last ridden */
#define HOS_COOP_WRAP_HORSE_COPY_OWNED 57u    /* main+0x329d500: x1 copied into the owned list */
#define HOS_COOP_WRAP_HORSE_REGISTER 58u      /* main+0x2e3d170: [x0+0x18] registered as owned */
#define HOS_COOP_WRAP_HORSE_FIRST HOS_COOP_WRAP_HORSE_LAST_RIDDEN
#define HOS_COOP_WRAP_HORSE_LAST HOS_COOP_WRAP_HORSE_REGISTER

#endif
