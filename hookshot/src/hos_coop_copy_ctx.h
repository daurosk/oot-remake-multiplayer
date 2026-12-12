/* SPDX-License-Identifier: GPL-3.0-or-later
   The copy context on Hookshot (oot-remake-multiplayer, reports/design-copy-context-0142.md; its patch 0089).

   Every real Player in our game (our Link, another player's native copy, a local co-op seat's Link) runs the game's
   whole Player code against the ONE save of this game. The guards of patches 0078 / 0080 / 0085 close one save write at
   a time. The copy context marks the whole update instead: Hookshot wraps the game's actor update pair (main+0x2c1d740
   and main+0x2c1fab0, both x0 = the actor, neighbour slots of one vtable, no direct callers) and the game's save setters
   (struct members and flags, below). When the updating actor is another player's (hos_coop_other_kind, host/
   coop_native_guard.c: the very test the per-site guards make, in one home), the module notes "this actor, this kind" for
   the guest context that runs it; a save write made while that note is open is the copy's (or the seat's) write. Phase 1
   only logs it (once per member and caller) and counts the per-site guards' hits against it (N8).

   The note is kept per guest context (the Ctx), not per host thread: Longshot runs nn::async fibers that may resume on
   another host thread (host/hos_thread.c "fibers"), while a fiber's lifted frames keep their Ctx wherever they run.
   A nest is told apart by the guest SP at the wrapped call (x[31], the same at its return).

   Wrap ids (nx2/coop_copy_ctx.py ROWS: one id may cover several functions with the same registers):
   - HOS_COOP_WRAP_COPY_UPDATE: the actor update pair (x0 = the actor).
   - HOS_COOP_WRAP_SAVE_SET_W3 / _W2 / _W1: the save setters whose member (or flag) hash is in w3 / w2 / w1. A setter
     given hash 0 writes nothing (the struct setters' `cbz w3` / `cbz w2`, the flag setters' `cbz w2` / `cbz w1`).
   The module's export hos_coop_copy_ctx() gives the table below (NULL: a module without the context: Hookshot then
   never calls it). Called on the game's threads and fibers: quick, no lock the game waits on, no game call.
   Hookshot's host/hos_coop_copy_ctx.h is the same file (tests/hookshot/module_test.cpp checks it). Plain C. */
#ifndef HOS_COOP_COPY_CTX_H
#define HOS_COOP_COPY_CTX_H

#include <stdint.h>

#define HOS_COOP_WRAP_COPY_UPDATE 49u   /* main+0x2c1d740 / main+0x2c1fab0: the game updates one actor (x0) */
#define HOS_COOP_WRAP_SAVE_SET_W3 50u   /* a save setter, member hash in w3 (struct x2) or flag hash in w3 */
#define HOS_COOP_WRAP_SAVE_SET_W2 51u   /* a save setter, hash in w2 (the f32 member setter: struct x1; flag setters) */
#define HOS_COOP_WRAP_SAVE_SET_W1 52u   /* a save setter, flag hash in w1 */

/* Kind bits of hos_coop_other_kind (0: our Link, a puppet, any other actor). The per-site guards take any bit as
   "another player's"; the bits say which test said so (phase 2 refuses by kind, feel guards ask COPY only). */
#define HOS_COOP_KIND_COPY 1u    /* its component table is a listed remote copy's (patch 0053's hos_coop_native_copy) */
#define HOS_COOP_KIND_SEAT 2u    /* its component table is a local co-op seat's Link's (hos_coop_seat_link) */
#define HOS_COOP_KIND_NAMED 4u   /* its name starts with "Coop" (every actor the co-op pack makes) */

/* The per-site guards that stay on hos_coop_other_kind (N8: each counts its "other" hits in / outside the context). */
#define HOS_COOP_SITE_POS 1u          /* 0078 main+0x608220: PlayerStatus.CurrentPos (frame step main+0x6080c0) */
#define HOS_COOP_SITE_DIR 2u          /* 0080 DIR_SITE main+0x60827c: PlayerStatus.CurrentDir */
#define HOS_COOP_SITE_SLOT 3u         /* 0080 SLOT_SITE main+0x6082c4: the saved place (system-12 block) */
#define HOS_COOP_SITE_STATUS_FIRST 4u /* 0085 S1..S11 = 4..14, in coop_player_status.py SITES order */
#define HOS_COOP_SITE_COUNT 15u       /* ids 1..14 */

/* The name test of the per-site guards: the first four bytes of the actor's name (NULL: none). */
static inline uint32_t hos_coop_kind_bits(const unsigned char *name, int listed_copy, int seat) {
    uint32_t k = 0;
    if (name && name[0] == 'C' && name[1] == 'o' && name[2] == 'o' && name[3] == 'p') k |= HOS_COOP_KIND_NAMED;
    if (listed_copy) k |= HOS_COOP_KIND_COPY;
    if (seat) k |= HOS_COOP_KIND_SEAT;
    return k;
}

typedef struct HosCoopCopyCtx {
    uint32_t on;     /* (atomic) 0: the context is off (LICHII_COOP_COPY_CTX=0, or no game): Hookshot calls nothing */
    uint32_t open;   /* (atomic) guest contexts with a note open now; 0: a setter wrap calls nothing */
    uint32_t updates;   /* (atomic, Hookshot adds 1 per actor update while on: the module's per-60 s count, N4) */
    uint32_t reserved;
    /* the update of `actor` (kind bits, never 0) starts on guest context `ctx` with guest SP `sp` */
    void (*enter)(uint32_t kind, uint64_t actor, void *ctx, uint64_t sp);
    /* an update (any actor's) returns on `ctx` at guest SP `sp`: closes the note opened at that SP, if any */
    void (*leave)(void *ctx, uint64_t sp);
    /* a wrapped save setter is called (id HOS_COOP_WRAP_SAVE_SET_*, x = the guest registers, phase 0); returns 0 */
    int (*write)(uint32_t id, uint64_t *x, void *ctx);
    /* a per-site guard said "another player's" (kind bits) for `actor` on `ctx` */
    void (*site)(uint32_t site, uint32_t kind, uint64_t actor, void *ctx);
} HosCoopCopyCtx;

typedef const HosCoopCopyCtx *(*hos_coop_copy_ctx_fn)(void);   /* the module's export hos_coop_copy_ctx */

#endif
