// SPDX-License-Identifier: GPL-3.0-or-later
/* A stand-in longshot.exe that has EVERY symbol `selftest --symbols-only` wants (test.ps1 builds it as out\fake\syms_all.exe,
   with every f_ name but the last left out as syms_most.exe, and linked with -s as syms_stripped.exe: the three exit codes).
   Never started; the symbols are only read from the file. -DOMIT_LAST leaves the last wrap target out. */
#include <stdint.h>
#include <stdio.h>

#define F(n) __attribute__((noinline, used)) void n(void *c) { volatile void *k = c; (void)k; }
F(f_83b6e300)
F(f_80bb9980)
F(f_80f0e640)
F(f_80d9a820)
F(f_806933b0)
F(f_800e08f0)
F(f_80460630)
F(f_832f8690)
F(f_832e1db0)
F(f_832e2080)
F(f_832dbce0)
F(f_82743f80)
F(f_80459520)
F(f_8078a460)
F(f_8379a990)
F(f_82ed1ed0)
F(f_82ed2a40)
F(f_82ed26b0)
F(f_8303ac50)
F(f_80226d80)
F(f_80c7aa20)
F(f_80125f60)
F(f_827f3640)
F(f_809552f0)
F(f_82e16c80)
F(f_827df960)
F(f_830350a0)
F(f_800c6740)
F(f_800c66a0)
F(f_80e759b0)
F(f_8096ba80)
#ifndef OMIT_LAST
F(f_80487340)
#endif
__attribute__((noinline, used)) uint8_t *hos_guest_base(void) { return 0; }

int main(void) {
    void (*const keep[])(void *) = {f_83b6e300, f_80bb9980, f_80f0e640, f_80d9a820, f_806933b0, f_800e08f0, f_80460630, f_832f8690, f_832e1db0, f_832e2080, f_832dbce0, f_82743f80, f_80459520, f_8078a460, f_8379a990, f_82ed1ed0, f_82ed2a40, f_82ed26b0, f_8303ac50, f_80226d80, f_80c7aa20, f_80125f60, f_827f3640, f_809552f0, f_82e16c80, f_827df960, f_830350a0, f_800c6740, f_800c66a0, f_80e759b0, f_8096ba80
#ifndef OMIT_LAST
        , f_80487340
#endif
    };
    printf("%d\n", (int)(sizeof keep / sizeof keep[0]) + (hos_guest_base() != 0));
    return 0;
}
