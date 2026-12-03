/* SPDX-License-Identifier: GPL-3.0-or-later
   The Player's vote on the game's event veto, on Hookshot (oot-remake-multiplayer, reports/design-native-veto.md:
   another player's native copy never holds our NPC talks, signs and chests).

   One wrapped game function more in the one wrap table (patch 0005's nx2/coop_world_wraps.py WRAPS; the id is in the
   one wrap space of hos_coop_world.h). Patch 0069 adds its row and this file (Hookshot's host/hos_coop_event_veto.h
   is the same file). The module's hos_coop_wrap gets it; Hookshot announces it in HOS_COOP_WORLD_HELLO's bits. The row:
     (45, 0xe559b0, (0xd503237f, 0xd100c3ff, 0xa9017bfd, 0xa9024ff4, 0x910043fd, 0xaa0003f4)),
   Plain C. */
#ifndef HOS_COOP_EVENT_VETO_H
#define HOS_COOP_EVENT_VETO_H

/* main+0xe559b0: the Player component's slot on the event manager's veto signal (main+0x4e947c0, connected by the
   Player's constructor main+0x11a6ef0 through main+0xecd160; x0 the Player component, x1 the event argument; no
   direct caller). Its answer is "this Player is busy" (main+0x6a81f0(comp, 1)). The manager's main+0xd7afa0 calls
   every slot under the signal's lock and refuses an NPC talk, sign or chest if ANY slot answers true, so every
   Player in the game votes: our Link and each native copy of another player. A parked copy (500 m up, gravity 0)
   or a busy shown copy answered "busy" and every such event in our game was refused (probe v6, lane 2: 2 slots with
   the native Player on, the copy's refusing; 1 slot with it off, the talk taken). At phase 0, for a Player whose
   component table [[x0+0x18]+0x270] CoopNativeGuard lists (a remote copy), the module answers 0 ("not busy") and
   the game's function is not run; every other Player (our Link, a local co-op player, any solo game) gets the
   game's own answer. Every other call: one read. */
#define HOS_COOP_WRAP_EVENT_VETO 45u

#endif
