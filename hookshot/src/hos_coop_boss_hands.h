/* SPDX-License-Identifier: GPL-3.0-or-later
   Bongo Bongo's hands, on Hookshot (oot-remake-multiplayer, lichii/hook/coop_boss_orders.h, design-boss-part-targets P6b;
   docs/dungeons-boss.md "Bongo Bongo's messages").

   Two wrapped game functions more in the one wrap table (patch 0005's nx2/coop_world_wraps.py WRAPS; the ids are in
   the one wrap space of hos_coop_world.h). Patch 0099 adds their rows and this file (Hookshot's host/hos_coop_boss_hands.h
   is the same file). The module's hos_coop_wrap gets them; Hookshot announces them in HOS_COOP_WORLD_HELLO's bits. Rows:
     (60, 0x264ecb0, (0xd503237f, 0xd10243ff, 0xa9067bfd, 0xa90757f6)),  # pacibsp; sub sp, sp, #0x90; stp x29, x30, [sp, #0x60]; stp x22, x21, [sp, #0x70]
     (61, 0x2650550, (0xd503237f, 0xd102c3ff, 0xa9077bfd, 0xf90043f7)),  # pacibsp; sub sp, sp, #0xb0; stp x29, x30, [sp, #0x70]; str x23, [sp, #0x80]
   Phase 0 may return 1 (skip); the module then sets x0 to 1 (the message taken). Plain C. */
#ifndef HOS_COOP_BOSS_HANDS_H
#define HOS_COOP_BOSS_HANDS_H

/* main+0x264ecb0, the message handler of a hand's AI node ExecuteBongoBongoHnadUtility (vtable main+0x4983c30, slot 39):
   Bongo Bongo's RightHand and LeftHand take the body's orders here. x0 the node, x1 the message: +0 the sender's actor
   id, +4 the type, +0x10 the payload. 0x34260000 order {s32 StateId, the body's matrix (0x30)} is written into the
   hand's ActionState and ParentMtx keys, 0x34260003 sets IsInterruptAttack, 0x34260004 IsForceInterruptEnd. Returns
   whether its order receiver took the message. */
#define HOS_COOP_WRAP_BOSS_HAND 60u

/* main+0x2650550, the message handler of the body's AI node ExecuteBongoBongoUtility (vtable main+0x4984048, slot 39):
   the body takes its hands' answers here, telling the hands apart by the sender's actor id (its ActorHolder's RightHand
   and LeftHand). 0x34260001 action end (ActionEnd), 0x34260002 ready (PreparationRight / Left), 0x34260005 clap ready
   (PreparationClapRight / Left). x0 the node, x1 the message, as above. */
#define HOS_COOP_WRAP_BOSS_BODY 61u

#endif
