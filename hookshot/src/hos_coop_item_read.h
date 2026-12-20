/* SPDX-License-Identifier: GPL-3.0-or-later
   The saved selected item read, on Hookshot (oot-remake-multiplayer, design-carry-slot P3b: another player's real
   Player's item state is theirs; its patch 0098, after 0089's copy context).

   One wrapped game function more in the one wrap table (patch 0005's nx2/coop_world_wraps.py install; the row in
   nx2/coop_item_read.py, the id in the one wrap space of hos_coop_world.h). Hookshot announces it in
   HOS_COOP_WORLD_HELLO's bits only when the function's first words match. The row:
     (59, 0x17b6e0, (0xf95de009, 0xb4001c69, 0xd503237f, 0xd10143ff, 0xa9017bfd, 0xf90013f7)),
   Plain C; Hookshot's host/hos_coop_item_read.h is the same file (tests/hookshot/module_test.cpp checks it). */
#ifndef HOS_COOP_ITEM_READ_H
#define HOS_COOP_ITEM_READ_H

/* main+0x17b6e0: the save's selected item (x0 the GameData manager, w1 child/adult, w2 0; returns it in w0; 29
   callers, none with an actor). Every Player reads it for itself: the item aim/hold tests main+0xc03ab0 (in
   main+0x4b7190, under the update main+0x2c1e190) and main+0x5ea5dc (in main+0x5e9d00, under main+0x2c20b08) run inside
   the game's actor update pair that patch 0089 wraps, so for another player's real Player they read OUR item.
   host/coop_world.c calls the module for it only while a copy context note is open (the "open" word, host/
   coop_item_read.c): solo, or with no other player's actor in its update, a call costs a load or two. At phase 0 the
   module answers (return 1, w0 their item; the game's function not run) only when the note's actor is another
   player's real Player whose item it knows (PLAYER_EQUIP item, CoopPuppet::Director::ItemOf); else 0 and the game's
   read runs as shipped (our Link, a local co-op seat, a puppet, an older peer). */
#define HOS_COOP_WRAP_ITEM_READ 59u

#endif
