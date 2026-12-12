/* SPDX-License-Identifier: GPL-3.0-or-later
   (oot-remake-multiplayer, our patch 0020) Texture overrides for the co-op module: hos_coop_texture.h.
   nvn_native.c tells this file each texture the game makes and finalizes (hos_coop_texture_made / _gone); the module
   asks for them (hos_coop_textures) and sets overrides on their storage (hos_coop_texture_override), each for one
   texture by its serial; the renderers read a texture's storage through hos_coop_texture_overlay, which lays the
   overrides over the guest's bytes; a painting (hos_coop_texture_paint) is laid by this file itself on each texture
   made with its texels. Guest memory is never written here: setting or taking an override marks its pages
   written (the soft write watch), so the renderers upload the texture again, from the overlay.
   The same file is in Longshot's host/ through our patch and in our repository (hookshot/src, where the unit tests
   build it with stand-ins for the two functions below): keep them equal (tests/hookshot/module_test.cpp checks it). */
#include "hos_coop_texture.h"
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
typedef SRWLOCK coop_lock;
#define COOP_LOCK_INIT SRWLOCK_INIT
#define coop_write_lock(l) AcquireSRWLockExclusive(l)
#define coop_write_unlock(l) ReleaseSRWLockExclusive(l)
#define coop_read_lock(l) AcquireSRWLockShared(l)
#define coop_read_unlock(l) ReleaseSRWLockShared(l)
#define coop_count_set(p, v) InterlockedExchange((p), (v))
#define coop_count_get(p) InterlockedCompareExchange((p), 0, 0)
#define COOP_TEXTURE_EXPORT __declspec(dllexport)
#else
#include <pthread.h>
typedef pthread_rwlock_t coop_lock;
#define COOP_LOCK_INIT PTHREAD_RWLOCK_INITIALIZER
#define coop_write_lock(l) pthread_rwlock_wrlock(l)
#define coop_write_unlock(l) pthread_rwlock_unlock(l)
#define coop_read_lock(l) pthread_rwlock_rdlock(l)
#define coop_read_unlock(l) pthread_rwlock_unlock(l)
#define coop_count_set(p, v) __atomic_store_n((p), (v), __ATOMIC_SEQ_CST)
#define coop_count_get(p) __atomic_load_n((p), __ATOMIC_SEQ_CST)
#define COOP_TEXTURE_EXPORT __attribute__((visibility("default")))
#endif

void hos_mark_written(const void *p, size_t n);   /* (hos_mem.c: the GPU mirror picks the pages up) */
uint8_t *hos_guest_base(void);                    /* (hos_main.c) */

/* A guest address in this process (the unit tests have no guest memory: a null base, so through integers). */
static const void *guest_at(uint64_t address) {
    return (const void *)((uintptr_t)hos_guest_base() + (uintptr_t)address);
}

typedef struct {
    const void *tex;   /* the game's nvn_tex (its key) */
    HosCoopTexture t;
} Made;
typedef struct {
    uint64_t address, n, serial;   /* serial: the texture it lies on */
    uint8_t *bytes;
    uint64_t paint;   /* 0: the module's own; else the Paint (its id) it was laid from */
} Override;
/* fix-donor-tunic-flash-0142: a painting (hos_coop_texture_paint): a texture whose storage starts with `from` is drawn
   with `to` from the moment the game makes it, or first uploads it, without waiting for the module's next look. */
typedef struct {
    uint64_t id, n;
    uint8_t *from, *to;
} Paint;

static coop_lock lock = COOP_LOCK_INIT;
static Made *made;
static size_t made_n, made_cap;
static Override *over;
static size_t over_n, over_cap;
static Paint *paints;
static size_t paint_n, paint_cap;
static uint64_t generation, serials, paint_ids;   /* (lock held) */
static volatile long overrides;        /* over_n + paint_n, read without the lock (the renderers' fast path) */

static void count_set(void) {   /* (lock held) */
    coop_count_set(&overrides, (long)(over_n + paint_n));
}

static void drop_at(size_t i) {   /* (lock held) */
    const Override o = over[i];
    free(o.bytes);
    over[i] = over[--over_n];
    count_set();
    hos_mark_written(guest_at(o.address), (size_t)o.n);   /* (the game's own texels uploaded again) */
}

/* (lock held) every override of that texture (serial), or of any texture (0), that overlaps [a, a + n) */
static void drop_overlapping(uint64_t a, uint64_t n, uint64_t serial) {
    for (size_t i = over_n; i-- > 0;)
        if ((!serial || over[i].serial == serial) && over[i].address < a + n && a < over[i].address + over[i].n)
            drop_at(i);
}

static void drop_serial(uint64_t serial) {   /* (lock held) */
    for (size_t i = over_n; i-- > 0;)
        if (over[i].serial == serial) drop_at(i);
}

/* (lock held) a new override of `n` bytes (copied) at `address` for that serial, over any other there: 1 when set */
static int add_override(uint64_t address, uint64_t n, uint64_t serial, const void *bytes, uint64_t paint) {
    uint8_t *copy = (uint8_t *)malloc((size_t)n);
    if (copy && over_n == over_cap) {
        const size_t cap = over_cap ? over_cap * 2 : 64;
        Override *o = (Override *)realloc(over, cap * sizeof *o);
        if (o) over = o, over_cap = cap;
    }
    if (!copy || over_n == over_cap) {
        free(copy);
        return 0;
    }
    memcpy(copy, bytes, (size_t)n);
    drop_overlapping(address, n, 0);
    over[over_n].address = address, over[over_n].n = n, over[over_n].serial = serial, over[over_n].bytes = copy;
    over[over_n].paint = paint;
    over_n++;
    count_set();
    hos_mark_written(guest_at(address), (size_t)n);   /* (uploaded again, from the overlay) */
    return 1;
}

/* (lock held) whether the guest's bytes at `p` are the painting's `from` (its first bytes first: most differ there) */
static int holds_from(const Paint *q, const uint8_t *p) {
    const size_t head = q->n < 64 ? (size_t)q->n : 64;
    return memcmp(p, q->from, head) == 0 && memcmp(p + head, q->from + head, (size_t)q->n - head) == 0;
}

/* (lock held) the made texture i, drawn as a painting when its storage holds one's `from` and nothing overrides it yet
   (a texture the game made again over the same texels, a puppet's copy made anew, texels that came in late) */
static void paint_made(size_t i) {
    const HosCoopTexture *t = &made[i].t;
    for (size_t k = 0; k < over_n; k++)
        if (over[k].serial == t->serial) return;
    for (size_t k = 0; k < paint_n; k++) {
        if (paints[k].n > t->size || !holds_from(&paints[k], (const uint8_t *)guest_at(t->address))) continue;
        add_override(t->address, paints[k].n, t->serial, paints[k].to, paints[k].id);
        return;
    }
}

void hos_coop_texture_made(const void *tex, uint64_t address, uint64_t size, uint32_t width, uint32_t height,
                           uint32_t levels, uint32_t format) {
    if (!tex || !address || !size) return;
    coop_write_lock(&lock);
    size_t i = 0;
    while (i < made_n && made[i].tex != tex) i++;
    if (i == made_n) {
        if (made_n == made_cap) {
            const size_t cap = made_cap ? made_cap * 2 : 1024;
            Made *m = (Made *)realloc(made, cap * sizeof *m);
            if (!m) {
                coop_write_unlock(&lock);
                return;
            }
            made = m, made_cap = cap;
        }
        made_n++;
    } else {
        drop_serial(made[i].t.serial);   /* (made again without a finalize: another texture now) */
    }
    made[i].tex = tex;
    made[i].t.address = address, made[i].t.size = size, made[i].t.serial = ++serials;
    made[i].t.width = width, made[i].t.height = height, made[i].t.levels = levels, made[i].t.format = format;
    generation++;
    if (paint_n) paint_made(i);   /* (before the renderer's first upload of it) */
    coop_write_unlock(&lock);
}

void hos_coop_texture_gone(const void *tex) {
    coop_write_lock(&lock);
    for (size_t i = 0; i < made_n; i++) {
        if (made[i].tex != tex) continue;
        drop_serial(made[i].t.serial);
        made[i] = made[--made_n];
        generation++;
        break;
    }
    coop_write_unlock(&lock);
}

COOP_TEXTURE_EXPORT int hos_coop_textures(uint64_t size_min, uint64_t size_max, HosCoopTexture *out, int max,
                                          uint64_t *gen) {
    int count = 0;
    coop_read_lock(&lock);
    for (size_t i = 0; i < made_n; i++) {
        if (made[i].t.size < size_min || made[i].t.size > size_max) continue;
        if (out && count < max) out[count] = made[i].t;
        count++;
    }
    if (gen) *gen = generation;
    coop_read_unlock(&lock);
    return count;
}

COOP_TEXTURE_EXPORT int hos_coop_texture_override(uint64_t address, uint64_t serial, const void *bytes, uint64_t n) {
    if (!n || !serial) return 0;
    int ok = 0;
    coop_write_lock(&lock);
    if (!bytes) {
        drop_overlapping(address, n, serial);
        ok = 1;
    } else {
        size_t i = 0;   /* only inside the storage of the texture of that serial, while the game has it */
        while (i < made_n && made[i].t.serial != serial) i++;
        const int inside = i < made_n && made[i].t.address <= address && address + n <= made[i].t.address + made[i].t.size;
        ok = inside && add_override(address, n, serial, bytes, 0);
    }
    coop_write_unlock(&lock);
    return ok;
}

/* (lock held) the painting of that id; NULL when it was taken away */
static const Paint *paint_of(uint64_t id) {
    for (size_t k = 0; k < paint_n; k++)
        if (paints[k].id == id) return &paints[k];
    return NULL;
}

COOP_TEXTURE_EXPORT int hos_coop_texture_paint(const void *from, const void *to, uint64_t n) {
    if (!from || !n) return 0;
    int ok = 1;
    coop_write_lock(&lock);
    size_t k = 0;
    while (k < paint_n && !(paints[k].n == n && memcmp(paints[k].from, from, (size_t)n) == 0)) k++;
    if (!to) {
        if (k < paint_n) {   /* its overrides go with it: the game's own texels are drawn again */
            const uint64_t id = paints[k].id;
            for (size_t i = over_n; i-- > 0;)
                if (over[i].paint == id) drop_at(i);
            free(paints[k].from), free(paints[k].to);
            paints[k] = paints[--paint_n];
            count_set();
        }
    } else if (k < paint_n) {
        if (memcmp(paints[k].to, to, (size_t)n) != 0) {   /* painted anew: what it lies on is drawn so at once */
            memcpy(paints[k].to, to, (size_t)n);
            for (size_t i = 0; i < over_n; i++) {
                if (over[i].paint != paints[k].id) continue;
                memcpy(over[i].bytes, to, (size_t)over[i].n);
                hos_mark_written(guest_at(over[i].address), (size_t)over[i].n);
            }
        }
    } else {
        uint8_t *f = (uint8_t *)malloc((size_t)n), *t = (uint8_t *)malloc((size_t)n);
        if (f && t && paint_n == paint_cap) {
            const size_t cap = paint_cap ? paint_cap * 2 : 16;
            Paint *p = (Paint *)realloc(paints, cap * sizeof *p);
            if (p) paints = p, paint_cap = cap;
        }
        if (!f || !t || paint_n == paint_cap) {
            free(f), free(t);
            ok = 0;
        } else {
            memcpy(f, from, (size_t)n), memcpy(t, to, (size_t)n);
            paints[paint_n].id = ++paint_ids, paints[paint_n].n = n, paints[paint_n].from = f, paints[paint_n].to = t;
            paint_n++;
            count_set();
            for (size_t i = 0; i < made_n; i++)   /* the textures the game has now */
                if (made[i].t.size >= n) paint_made(i);
        }
    }
    coop_write_unlock(&lock);
    return ok;
}

/* (lock held) whether [address, address + n) starts a texture the game has that a painting may draw (paint_made) */
static int paint_due(uint64_t address) {
    for (size_t i = 0; i < made_n; i++) {
        const HosCoopTexture *t = &made[i].t;
        if (t->address != address) continue;
        for (size_t k = 0; k < over_n; k++)
            if (over[k].serial == t->serial) return 0;
        for (size_t k = 0; k < paint_n; k++)
            if (paints[k].n <= t->size && holds_from(&paints[k], (const uint8_t *)guest_at(address))) return 1;
    }
    return 0;
}

/* (lock held) whether any override overlaps [address, address + n) */
static int any_over(uint64_t address, uint64_t n) {
    for (size_t i = 0; i < over_n; i++)
        if (over[i].address < address + n && address < over[i].address + over[i].n) return 1;
    return 0;
}

/* For the renderers (the Vulkan one finds it in the exe by name): whether any override overlaps [address, address+n).
   A texture whose texels came after the game made it is painted here, at its upload (fix-donor-tunic-flash-0142). */
COOP_TEXTURE_EXPORT int hos_coop_texture_overridden(uint64_t address, uint64_t n) {
    if (!coop_count_get(&overrides)) return 0;
    coop_read_lock(&lock);
    int hit = any_over(address, n);
    const int due = !hit && paint_n && paint_due(address);
    coop_read_unlock(&lock);
    if (!due) return hit;
    coop_write_lock(&lock);
    for (size_t i = 0; i < made_n; i++)
        if (made[i].t.address == address) paint_made(i);
    hit = any_over(address, n);
    coop_write_unlock(&lock);
    return hit;
}

/* The overrides over `data`, which holds guest memory [address, address + n): how many lay on it. A painting's lies
   only where the guest's bytes are still the texels it paints (the game may have put others there since). */
COOP_TEXTURE_EXPORT int hos_coop_texture_overlay(uint64_t address, uint8_t *data, uint64_t n) {
    if (!coop_count_get(&overrides) || !data) return 0;
    int laid = 0;
    coop_read_lock(&lock);
    for (size_t i = 0; i < over_n; i++) {
        const Override *o = &over[i];
        const uint64_t lo = o->address > address ? o->address : address;
        const uint64_t hi = o->address + o->n < address + n ? o->address + o->n : address + n;
        if (lo >= hi) continue;
        if (o->paint) {
            const Paint *q = paint_of(o->paint);
            if (!q || memcmp(data + (lo - address), q->from + (lo - o->address), (size_t)(hi - lo)) != 0) continue;
        }
        memcpy(data + (lo - address), o->bytes + (lo - o->address), (size_t)(hi - lo));
        laid++;
    }
    coop_read_unlock(&lock);
    return laid;
}
