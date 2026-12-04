/* SPDX-License-Identifier: GPL-3.0-or-later
   The Insert menu's Restart through the kit's start file (oot-remake-multiplayer rows 472 + 473,
   reports/design-restart-472.md).

   Hookshot's restart (host/hos_relaunch.c: the Gameplay tab's Restart, the "Restart now" asked when the menu closes)
   started the game's own executable again with the environment of the first start. Every step of the kit's start
   (update, the game built with the mods switched on the Mods tab, pack, merge, options, problem report) was skipped.
   In a game the kit started, relaunch() now asks the kit's start file instead, and the launcher runs as at a
   double-click:
     Windows (HOS_COOP_RESTART_KIT_SPAWN): the game starts "<kit>\Start Squadala.bat" in a new console, with the
       environment block it started with plus HOS_COOP_RESTART_OF_ENV=<its process id> (scripts\start.ps1 waits for
       that process to end) and without Hookshot's own restart marks, then exits.
     Linux (HOS_COOP_RESTART_KIT_EXIT): start.sh still waits for the game (it exported HOS_COOP_RESTART_LOOP_ENV=1),
       so the game exits with HOS_COOP_RESTART_EXIT_CODE and start.sh starts itself again.
   Every other game (started by hand, Nucleus Co-op, local co-op on one PC, a test without the kit's mark) keeps
   Hookshot's own restart (HOS_COOP_RESTART_DIRECT).

   The same file is in Hookshot's host/ through our patch 0072 and in our repository (hookshot/src): keep them equal
   (tests/hookshot/kit_restart_test.cpp checks it). Plain C, header only, no Hookshot or co-op include. */
#ifndef HOS_COOP_RESTART_H
#define HOS_COOP_RESTART_H
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#define HOS_COOP_RESTART_DIRECT 0      /* Hookshot's own restart: the executable started again (unchanged) */
#define HOS_COOP_RESTART_KIT_SPAWN 1   /* Windows: the kit's Start Squadala.bat started, then the game exits */
#define HOS_COOP_RESTART_KIT_EXIT 2    /* Linux: the game exits with HOS_COOP_RESTART_EXIT_CODE for start.sh */

#define HOS_COOP_RESTART_KIT_START_ENV "OOT_COOP_KIT_START"   /* set by the kit's start file (play.ps1, start.sh) */
#define HOS_COOP_RESTART_KIT_ENV "OOT_COOP_KIT"               /* the kit's folder (start.ps1, start.sh) */
#define HOS_COOP_RESTART_LOCAL_HOST_ENV "OOT_COOP_LOCAL_HOST" /* a local co-op game on one PC (local-coop.ps1) */
#define HOS_COOP_RESTART_LOOP_ENV "OOT_COOP_RESTART_LOOP"     /* Linux: start.sh starts itself again on the exit code */
#define HOS_COOP_RESTART_OF_ENV "OOT_COOP_RESTART_OF"         /* Windows: the old game's process id, for start.ps1 */
#define HOS_COOP_RESTART_START_FILE "Start Squadala.bat"      /* Windows: the kit's start file, in the kit's folder */
#define HOS_COOP_RESTART_EXIT_CODE 75   /* Linux: "start me again" (free in Hookshot: no exit(75) in host/) */
/* Hookshot's own restart marks, left out of the block the kit's start file gets: the game the launcher starts is a
   first start (HOS_RESTART_OF would make it wait for a process long gone; OOT_COOP_RESTART would run the in-game merge
   the launcher has run already, hos_coop_mods.h) */
#define HOS_COOP_RESTART_DROP_1 L"HOS_RESTART_OF"
#define HOS_COOP_RESTART_DROP_2 L"OOT_COOP_RESTART"

static inline int hos_coop_restart_env_on(const char *v) { return v && v[0] && !(v[0] == '0' && !v[1]); }

/* Which restart this game makes. kit_start, kit_dir, local_host, loop: those variables' values (NULL: not set);
   start_file_exists: Windows: <kit_dir>\Start Squadala.bat is a file; Linux: kit_dir is a folder; windows: 1 on Windows.
   The kit's start file only when ALL hold: the kit started the game, names its folder, the start file is there (Windows)
   or start.sh waits to start itself again (Linux), and the game is not a local co-op game on one PC. */
static inline int hos_coop_restart_how(const char *kit_start, const char *kit_dir, const char *local_host,
                                       const char *loop, int start_file_exists, int windows) {
    if (!hos_coop_restart_env_on(kit_start) || !kit_dir || !kit_dir[0] || !start_file_exists) return HOS_COOP_RESTART_DIRECT;
    if (local_host && local_host[0]) return HOS_COOP_RESTART_DIRECT;
    if (windows) return HOS_COOP_RESTART_KIT_SPAWN;
    return hos_coop_restart_env_on(loop) ? HOS_COOP_RESTART_KIT_EXIT : HOS_COOP_RESTART_DIRECT;
}

/* Two names of an environment block, each ended by '=' or a NUL, as Windows compares them (case left out) */
static inline int hos_coop_restart_name_cmp(const wchar_t *a, const wchar_t *b) {
    for (;; a++, b++) {
        const wint_t x = *a == L'=' ? 0 : towupper((wint_t)*a), y = *b == L'=' ? 0 : towupper((wint_t)*b);
        if (x != y || !x) return x < y ? -1 : x > y;
    }
}

/* Windows: the block the kit's start file is given: start_env (the block the game started with, strings ended by a NUL
   each and the block by one more) without HOS_COOP_RESTART_DROP_1/2 and any old HOS_COOP_RESTART_OF_ENV, with
   HOS_COOP_RESTART_OF_ENV=<pid> put in at its place by name (as Windows keeps a block). A new block (malloc), or NULL */
static inline wchar_t *hos_coop_restart_env_block(const wchar_t *start_env, unsigned long pid) {
    static const wchar_t of[] = L"OOT_COOP_RESTART_OF";
    wchar_t value[24];
    {   /* (the id in decimal, without swprintf: MinGW's and MSVC's disagree on its arguments) */
        wchar_t rev[24];
        int n = 0;
        do rev[n++] = (wchar_t)(L'0' + pid % 10), pid /= 10; while (pid && n < 23);
        for (int i = 0; i < n; i++) value[i] = rev[n - 1 - i];
        value[n] = 0;
    }
    size_t total = 0;
    for (const wchar_t *e = start_env; e && *e; e += wcslen(e) + 1) total += wcslen(e) + 1;
    const size_t on = wcslen(of), vn = wcslen(value), add = on + 1 + vn + 1;
    wchar_t *out = (wchar_t *)malloc((total + add + 1) * sizeof *out), *o = out;
    if (!out) return NULL;
    int put = 0;
    for (const wchar_t *e = start_env; e && *e; e += wcslen(e) + 1) {
        const int skip = *e != L'=' && (!hos_coop_restart_name_cmp(e, HOS_COOP_RESTART_DROP_1) ||
                                        !hos_coop_restart_name_cmp(e, HOS_COOP_RESTART_DROP_2));
        const int c = *e == L'=' ? -1 : hos_coop_restart_name_cmp(e, of);   /* (=C: and the like stay first) */
        if (!put && c >= 0) {
            memcpy(o, of, on * sizeof *o), o[on] = L'=', memcpy(o + on + 1, value, (vn + 1) * sizeof *o);
            o += add;
            put = 1;
        }
        if (skip || c == 0) continue;
        const size_t n = wcslen(e) + 1;
        memcpy(o, e, n * sizeof *o);
        o += n;
    }
    if (!put) {
        memcpy(o, of, on * sizeof *o), o[on] = L'=', memcpy(o + on + 1, value, (vn + 1) * sizeof *o);
        o += add;
    }
    *o = 0;
    return out;
}

#endif
