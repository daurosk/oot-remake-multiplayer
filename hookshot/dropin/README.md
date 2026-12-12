<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# hookshot/dropin/ (v1 P0 proof, not shipped)

Co-op as a drop-in on a STOCK Longshot game (built by the player's own Longshot Builder), with no Longshot rebuild for
co-op. Design and the per-patch table: `coord-multiplayer/reports/v1-longshot-dropin.md`.

| File | What |
|---|---|
| `dropin.c` | Loaded as `winmm.dll` beside the game's `bin\longshot.exe` (a stock game folder's own `longshot.exe` is the builder's launcher copy). Reads the exe's own COFF symbol table from the file (`f_<guest address>` for every lifted function, plus the host's functions), skips the game's own `--crash-watch` helper (same exe), puts a 5-byte jump at the lifted frame function's entry (`f_83b6e300`, main+0x3b4e300) and logs to `squadala-dropin.log`. `SQUADALA_DROPIN=0`: forwards winmm only. |
| `gen_winmm.py` | Writes the forwarders for every export of this PC's System32 `winmm.dll` (names only; each resolves on its first call). |
| `build.ps1` | Builds `out/winmm.dll` with the kit's llvm-mingw. |
| `selftest.c` | Offline check on a `longshot.exe` file: symbols found, prologues hookable. `--symbols-only <exe>`: only lists which wanted symbols the exe has (see below). |
| `fake_syms.c` | Stand-ins with every wanted symbol, one short, or stripped: the three `--symbols-only` exit codes in `test.ps1`. |
| `test.ps1` | The test with no game: builds both, runs a stand-in game 7 ways, (hook on, wrong guest word, `SQUADALA_DROPIN=0`, `--crash-watch` helper), then `--symbols-only`. |
| `proof-run.ps1` | Stock games only: `-SetupOnly` (the official tools) and `-BuildOnly` (the stock build by the release's own builder + selftest) into `C:\lsb\<tag>`. |
| `tools/autotest/ingame/test_dropin_longshot.py` | The game start (a bridge pytest test, `--env BT_DROPIN=1`): drop in, start, `dropin: frame 600`, one hook (the game's `--crash-watch` helper only forwards), window shot, close. Longshot's report addresses are blanked in the stock stamp first. |

## Checking a stock v4.1.0 exe (1 minute, no game window)

After `build.ps1` (or `test.ps1`, which builds `out\selftest.exe`), on a stock Longshot v4.1.0 build (the pin is `hookshot/PIN-v4`):

    hookshot\dropin\out\selftest.exe --symbols-only <path to the stock bin\longshot.exe>

It starts nothing: it reads the exe's COFF symbol table from the file and prints `FOUND`/`MISSING` for `f_83b6e300`, `hos_guest_base` and the 31 wrap targets of `hookshot/patches-v4/0014` (the first bytes and prologue shape of each found one). Exit 0 = all 33 found, 2 = some missing (listed), 3 = no symbol table (a stripped exe: the drop-in cannot work on it), 64 = not a PE file / no argument. The coordinator or the owner runs it on the real stock exe; `test.ps1` only proves it on stand-ins.

The drop-in is Windows-only (a `winmm.dll` proxy, COFF symbols); there is no Linux version.
