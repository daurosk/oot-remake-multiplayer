// design-epona-native-seat-0144 Phase 2: the horse guard cave in Ocarina of Time's main (build e0f3ccfaf50065ae), at
// main+0x3c46800, after the pause counters' ring pointer (coop_counters.h). Patched in only with
// LICHII_COOP_HORSE_SEAT (coop_svc.cpp; bytes: coop_horse_guard.h).
//
// Another player's horse copy is the game's own Animal_Epona_Adult (coop_ride.h). Three game functions must never take
// one for ours; each one's first word becomes `b` to its entry here, which returns at once when the horse is in the
// table the emulator keeps at main+0x3c46900 (CoopRide's copies), else runs the moved word and goes on:
//   A main+0x329f0c0 (mgr, x1 horse, flag): links the horse as last ridden (mgr+0xa0, main+0x2bc440)   moved: pacibsp
//   B main+0x329d500 (mgr, x1 horse): ExecuteHorseCopyAndRegisterOwnedHorse's copy into the owned list  moved: cbz x1
//   C main+0x2e3d170 (x0 part, horse [x0+0x18]): OneShotHorseRegisterOwnedHorse's register (owned list) moved: pacibsp
// All three return nothing (void: their callers read no x0 after them). At the entry nothing is pushed yet, so `ret`
// returns to the caller as the function's own early returns do (B's cbz goes to a bare `ret` at main+0x329d6d4).
//   table +0x00  u32 count (at most 8)
//         +0x08  u64 horse actor, count times
// x9 to x13 are free at a function's entry (caller-saved temporaries).
//
// To rebuild the bytes (LLVM on Windows):
//   clang --target=aarch64-none-elf -march=armv8.3-a -c coop_horse_guard.s -o guard.o
//   ld.lld guard.o -o guard.elf --section-start=.text=0x3c46800 -e 0 --defsym=guard_table=0x3c46900 \
//       --defsym=a_next=0x329f0c4 --defsym=b_next=0x329d504 --defsym=c_next=0x2e3d174
//   llvm-objcopy -O binary guard.elf guard.bin

    .text
    .globl _start
_start:
entry_a:                        // main+0x3c46800
    mov   x9, x1
    adrp  x10, guard_table
    add   x10, x10, :lo12:guard_table
    ldr   w11, [x10]
    add   x12, x10, #8
1:  cbz   w11, 2f
    ldr   x13, [x12], #8
    cmp   x13, x9
    b.eq  3f
    sub   w11, w11, #1
    b     1b
3:  ret
2:  pacibsp
    b     a_next

    .balign 64
entry_b:                        // main+0x3c46840
    mov   x9, x1
    adrp  x10, guard_table
    add   x10, x10, :lo12:guard_table
    ldr   w11, [x10]
    add   x12, x10, #8
1:  cbz   w11, 2f
    ldr   x13, [x12], #8
    cmp   x13, x9
    b.eq  3f
    sub   w11, w11, #1
    b     1b
2:  cbz   x1, 3f
    b     b_next
3:  ret

    .balign 64
entry_c:                        // main+0x3c46880
    ldr   x9, [x0, #0x18]
    adrp  x10, guard_table
    add   x10, x10, :lo12:guard_table
    ldr   w11, [x10]
    add   x12, x10, #8
1:  cbz   w11, 2f
    ldr   x13, [x12], #8
    cmp   x13, x9
    b.eq  3f
    sub   w11, w11, #1
    b     1b
3:  ret
2:  pacibsp
    b     c_next
