# Character Select (Snail's mod) for both Linux starts: build.sh (the 0.13 game in data/game) and longshot-install.sh
# squadala_charsel (Squadala on the player's Longshot 4, as longshot-install.ps1 Invoke-SquadalaCharacterSelect runs
# kit-paths.ps1 Invoke-KitCharacterSelectStep on the profile's mods folder). Sourced after lib.sh; nothing runs here.
# The caller sets:
#   CS_HOME   the mods folder his mod goes into ($GAME/mods; <Squadala home>/profile/mods)
#   CS_DL     his downloads ($B/charsel; <Squadala home>/downloads/charsel)
#   CS_ROMFS  the game's RomFS his tool reads ($GAME/romfs; <Squadala home>/downloads/charsel-romfs, the caller removes it)
#   CS_NUP    the game file CS_ROMFS is taken out of when his tool needs it ('' for the 0.13 game, whose build makes $GAME/romfs)
#   PY        Longshot's builder Python (data/builder/image: numpy, zstandard, astc-encoder-py, texture2ddecoder)
#   offline   OOT_COOP_OFFLINE as the start read it (kit_offline's FORCE: 1 offline, 0 online, '' probe)
# shellcheck shell=bash

# fix-linux-v4-charsel: the game's RomFS for his tool, his arm fold and the part check, as kit-paths.ps1 Get-KitCharselRomfs:
# there already, or taken out of CS_NUP with tools/puppet_pack/nup.py once a start (about 1 GB for a few minutes).
# charsel_romfs: 0 when CS_ROMFS holds the game, else 1 with the reason in cs_romfs_why (tried once a start).
cs_romfs_why=''
CHARSEL_NUP_PY='
import os, shutil, sys
sys.path.insert(0, sys.argv[1])
import nup
src, out = sys.argv[2], sys.argv[3]
tmp = out + ".part"
shutil.rmtree(tmp, ignore_errors=True)
count = [0]
with nup.Nup(src) as n:
    def walk(d):
        for name, (kind, _i) in sorted(n.listdir(d).items()):
            rel = d + "/" + name if d else name
            if kind == "d":
                walk(rel)
                continue
            nup.write_under(tmp, rel, n.read(rel))
            count[0] += 1
            if count[0] % 1000 == 0:
                print(count[0], "files", flush=True)
    walk("")
os.replace(tmp, out)
print(count[0], "files")
'
charsel_romfs_possible() { [[ -f $CS_ROMFS/Pack/ZsDic.pack.zs || ( -n ${CS_NUP-} && -f $CS_NUP ) ]]; }
charsel_romfs() {
    [[ -f $CS_ROMFS/Pack/ZsDic.pack.zs ]] && return 0
    [[ -z $cs_romfs_why ]] || return 1
    if [[ -z ${CS_NUP-} ]]; then cs_romfs_why="no game RomFS in $CS_ROMFS to make its files from"; return 1; fi
    if [[ ! -f $CS_NUP ]]; then cs_romfs_why="the game's files could not be read: no $CS_NUP"; return 1; fi
    if [[ ! -f $DATA/tools/puppet_pack/nup.py ]]; then cs_romfs_why="the game's files could not be read from $CS_NUP (no $DATA/tools/puppet_pack/nup.py)"; return 1; fi
    rm -rf "$CS_ROMFS" "$CS_ROMFS.part"
    mkdir -p "${CS_ROMFS%/*}"
    say "  taking the game's files out of your game file for Character Select's tool (about 1 GB for a few minutes, removed after) ..."
    local out rc=0
    out=$(charsel_py run "${CHARSEL_TOOL_IDLE:-900}" "${CHARSEL_TOOL_MAX:-7200}" -- "$PY" -I -B -u -c "$CHARSEL_NUP_PY" "$DATA/tools/puppet_pack" "$CS_NUP" "$CS_ROMFS" 2>&1) || rc=$?
    ((rc == 0)) && [[ -f $CS_ROMFS/Pack/ZsDic.pack.zs ]] && return 0
    rm -rf "$CS_ROMFS" "$CS_ROMFS.part"
    cs_romfs_why="the game's files could not be taken out of $CS_NUP ($(printf '%s\n' "$out" | grep -v '^[[:space:]]*$' | tail -n 1)); nothing of it was put in"
    return 1
}

# OoT Character Select by Snail (data/longshot/CHARACTER-SELECT.txt; owner, 0.11.8 and 0.11.9), as kit-paths.ps1's
# Invoke-KitCharacterSelectStep: every kit gets his Characters page (the default part); his NPC characters (a 145 MB download, 1.1 GB on disk)
# only on the player's yes (asked once: y is yes; Enter, n, 15 s or no terminal: no; data/coop-options.ini
# character_select = yes|no|off|ask wins, data/character-select-answer.txt keeps the answer; every later start in a
# terminal shows one line: off, n or y within 3 s downloads them (the in-game page says "press N at the kit's start"), on,
# n takes them out). off: uninstall-character-select.sh (his mod out, until reinstall-character-select.sh: that one sets
# the copy aside and asks again). A kit with no answer whose game has the kit's copy with the NPC part keeps it, no
# question (a reinstall: launcher-clarity). The kit's one rule for a timed question: its line says what y, n and no key do. Snail's own release and his characters.json are downloaded from his GitHub
# pages onto this PC, SHA-256 checked, his customizer left out of his code patch (co-op's own Customize fills his
# screen), and the mod's folder goes into data/game/mods, on (the Mods tab switches
# it off; the list is never written here). The kit carries none of its files. Before the game's stamp
# below: the build takes in its code patch (patches 0034/0035), the pack its characters.
# Before the kit changes <home>/<folder>: what the game was last built with is kept as <home>/_<folder>.prev (the
# folder) or <home>/_<folder>.none (nothing was there), both skipped by the game and the build ('_'); kept once, so a
# start that stopped in its build keeps the older state, the one the game has (kit-paths.ps1 Save-KitCharacterSelectPrevious).
charsel_save_previous() {
    local dir=$CS_HOME/$1 prev=$CS_HOME/_$1.prev none=$CS_HOME/_$1.none
    mkdir -p "$CS_HOME"
    if [[ ! -e $prev && ! -e $none ]]; then
        if [[ -e $dir ]]; then mv "$dir" "$prev"; else printf 'no %s before the kit'"'"'s change
' "$1" >"$none"; fi
    elif [[ -e $dir ]]; then
        rm -rf "$dir"
    fi
}
charsel_folder() { [[ -f $LS/CHARACTER-SELECT.txt ]] && pin_get "$LS/CHARACTER-SELECT.txt" folder; }
# The game could not be built with the change (review-geno-0118): the mods folder goes back to what the game was built
# with, so the game starts as it was. 0 when something was put back. The player's answer stays: the next start tries again.
charsel_undo() {
    local folder dir prev none
    folder=$(charsel_folder) || return 1
    [[ -n $folder ]] || return 1
    dir=$CS_HOME/$folder prev=$CS_HOME/_$folder.prev none=$CS_HOME/_$folder.none
    [[ -e $prev || -e $none ]] || return 1
    rm -rf "$dir"
    [[ -e $prev ]] && mv "$prev" "$dir"
    rm -f "$none"
    return 0
}
# The game was built (or needed no build) with the change: the kept state goes.
charsel_confirm() {
    local folder
    folder=$(charsel_folder) || return 0
    [[ -n $folder ]] && rm -rf "$CS_HOME/_$folder.prev" "$CS_HOME/_$folder.none"
    return 0
}
# The folder work in Python (kit-paths.ps1's Test-KitCharacterSelectNpcFile, Get-KitCharselStrippedIps,
# Copy-KitTreeLinked and Complete-KitCharacterSelectFolder, the same rules and regions):
#   derive <copy there> <new> <part>   the copy's files as hard links (a copy where a link cannot be made), the NPC part left out for ui
#   complete <new> <part> <characters.json> <newer .ips or ''> <stamp> <release>
#   strip <his .ips> <out .ips>        (tests) the stripped patch; one line per record left out
# His customizer (his MIT source, mods/customize.py): cz_head and cz_frame (the places that call it) and the bodies
# it fills; a record across a region's edge or a region with no record: refused (exit 1, the reason on stderr).
CHARSEL_PY='
import os, re, shutil, sys
CZ = [("cz_head (HEAD_CALL)", 0x804D756C, 0x804D7570), ("cz_frame (FRAME_SITE)", 0x8289D600, 0x8289D604),
      ("COLOUR_CODE", 0x832E1620, 0x832E19F0), ("COLOUR_DATA", 0x832E39D0, 0x832E3C00),
      ("COLOUR_MORE", 0x8103AE80, 0x8103B160), ("COLOUR_KEEP", 0x83BCDC10, 0x83BCDDE0),
      ("COLOUR_TEX", 0x83BCCE70, 0x83BCD000)]
SHIFT = 0x8001FF00
# The NPC part, below romfs/: one rule for npc() and for the v0.2.2 tool --exclude (charsel_tool_make reads it with
# "exclude"). Link own textures in Tex/ (*_Player_*, Angin_Tile_*: named by his kept Link models) are not NPC files
# (row 242), nor Model/Player_Dark_Animation.Skeleton (named by his adult Link packs; row 280). Same rule as
# kit-paths.ps1 Test-KitCharacterSelectNpcFile / $KitCharselToolExclude.
NPC_RULE = (r"^(Phive|Sound)/|^Tex/(?![^/]*_Player_|Angin_Tile_)|^Model/Player_(Adult|Child)_C\d{3}\."
            r"|^Pack/Actor/Enemy_MiddleBoss_DarkLink\.pack\.zs$")
def npc(rel):
    r = rel.replace("\\", "/")
    return r[:6].lower() == "romfs/" and bool(re.search(NPC_RULE, r[6:], re.I))
def voice(rel):
    # his release voices: Link clips changed by a voice model, never put into a game (kit-paths.ps1 Test-KitCharacterSelectVoiceFile)
    r = rel.replace("\\", "/")
    return bool(re.match(r"romfs/Sound/Resource/PlayerVoice_", r) or re.match(r"romfs/Sound/Resource/Stream/V[A-Za-z]{2}Pl(Child|Adult)_", r))
def records(d):
    if len(d) < 9 or d[:5] != b"IPS32":
        raise ValueError("not an IPS32 file")
    o, out = 5, []
    while True:
        if o + 4 > len(d):
            raise ValueError("no EEOF at its end")
        if d[o:o + 4] == b"EEOF":
            break
        if o + 6 > len(d):
            raise ValueError("a record is cut short")
        at, n, f = int.from_bytes(d[o:o + 4], "big"), int.from_bytes(d[o + 4:o + 6], "big"), o
        if n == 0:
            if o + 9 > len(d):
                raise ValueError("a run record is cut short")
            size, o = int.from_bytes(d[o + 6:o + 8], "big"), o + 9
        else:
            if o + 6 + n > len(d):
                raise ValueError("a record is cut short")
            size, o = n, o + 6 + n
        out.append((at, size, f, o))
    if o + 4 != len(d):
        raise ValueError("bytes after EEOF")
    return out
def strip(d):
    try:
        recs = records(d)
    except ValueError as e:
        sys.exit(f"his code patch cannot be read ({e})")
    hit, out, dropped = set(), bytearray(d[:5]), []
    for at, size, f, t in recs:
        lo, hi, name = at, at + size, None
        for g, a, b in CZ:
            glo, ghi = a - SHIFT, b - SHIFT
            if lo >= glo and hi <= ghi:
                name = g
                break
            if lo < ghi and glo < hi:
                sys.exit(f"his code patch changes {lo:08x}-{hi:08x} across the edge of {g}: not the layout his source names")
        if name:
            hit.add(name)
            dropped.append(f"{name} {lo:08x} {size}")
        else:
            out += d[f:t]
    for g, _, _ in CZ:
        if g not in hit:
            sys.exit(f"his code patch has nothing at {g}: not the layout his source names")
    return bytes(out + b"EEOF"), dropped
def rd(p):
    with open(p, "rb") as f:
        return f.read()
def fresh(p, b):
    if os.path.lexists(p):
        os.remove(p)   # (a hard link to the kept copy is never written through)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "wb") as f:
        f.write(b)
cmd = sys.argv[1]
if cmd == "exclude":
    print(NPC_RULE)
elif cmd == "run":
    # run IDLE MAX -- PROGRAM ARGS: the program with a time limit, its output passed on. One that writes nothing for IDLE s
    # or runs longer than MAX s is stopped with its whole process group (its worker processes too): exit 124, last line
    # "stopped: ...". (Character Select tool on a damaged game dump: its workers die at start and are started again for good.)
    import signal, subprocess, threading, time
    idle, most, argv = float(sys.argv[2]), float(sys.argv[3]), sys.argv[5:]
    p = subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True)
    last = [time.monotonic()]
    def pump():
        for line in iter(p.stdout.readline, b""):
            last[0] = time.monotonic()
            sys.stdout.write(line.decode("utf-8", "replace"))
            sys.stdout.flush()
    t = threading.Thread(target=pump, daemon=True)
    t.start()
    start, why = time.monotonic(), ""
    while p.poll() is None:
        now = time.monotonic()
        if now - last[0] >= idle:
            why = "it wrote nothing for %d s" % idle
        elif now - start >= most:
            why = "it ran longer than %d s" % most
        if why:
            try:
                os.killpg(p.pid, signal.SIGKILL)
            except OSError:
                pass
            p.wait()
            break
        time.sleep(0.5)
    t.join(5)
    if why:
        print("stopped: " + why)
        sys.exit(124)
    sys.exit(p.returncode)
elif cmd == "derive":
    src, dst, part = sys.argv[2:5]
    for r, _, fs in os.walk(src):
        for n in fs:
            a = os.path.join(r, n)
            rel = os.path.relpath(a, src)
            if (part == "ui" and npc(rel)) or voice(rel):
                continue
            b = os.path.join(dst, rel)
            os.makedirs(os.path.dirname(b), exist_ok=True)
            try:
                os.link(a, b)
            except OSError:
                shutil.copy2(a, b)
elif cmd == "complete":
    new, part, js, ips, want, rel = sys.argv[2:8]
    romfs = os.path.join(new, "romfs")
    for r, _, fs in os.walk(os.path.join(romfs, "Sound", "Resource")):
        for n in fs:
            p = os.path.join(r, n)
            if voice(os.path.relpath(p, new)):
                os.remove(p)
    if part == "ui":
        for r, _, fs in os.walk(romfs):
            for n in fs:
                p = os.path.join(r, n)
                if npc(os.path.relpath(p, new)):
                    os.remove(p)
        for d in ("Phive", "Sound"):   # (romfs/Tex goes file by file above: Link own textures stay)
            shutil.rmtree(os.path.join(romfs, d), ignore_errors=True)
    ex = os.path.join(new, "exefs")
    code = sorted(n for n in os.listdir(ex) if n.lower().endswith(".ips") and os.path.isfile(os.path.join(ex, n))) if os.path.isdir(ex) else []
    if len(code) != 1:
        sys.exit(f"the release has {len(code)} code patches, not one")
    mine = os.path.join(new, "coop-charsel-code.ips")
    his = rd(ips) if ips else rd(mine) if os.path.isfile(mine) else rd(os.path.join(ex, code[0]))
    data, dropped = strip(his)
    fresh(mine, his)
    fresh(os.path.join(ex, code[0]), data)
    fresh(os.path.join(new, "characters.json"), rd(js))
    fresh(os.path.join(new, "coop-charsel.txt"), (want + "\n").encode())
    npcs = "with its NPC characters" if part == "full" else "without its NPC characters (reinstall-character-select.sh in the kit folder gets them)"
    fresh(os.path.join(new, "CREDITS-coop.txt"), "\n".join([
        f"OoT Character Select {rel} by snaildev99 (Snail): https://github.com/snaildev99/OoT-Character-Select",
        f"Downloaded by the Squadala co-op kit from his own release page onto this PC, {npcs}; the kit carries none of its files.",
        "His Customize code is left out of its code patch (co-op'"'"'s own Customize fills his Customize screen); the patch as he made it is coop-charsel-code.ips.",
        "Its code is under the MIT licence (Copyright (c) 2026 snaildev99; LICENSE.txt here when it could be fetched).",
        "The Legend of Zelda: Ocarina of Time and its characters belong to Nintendo.",
        "Switch it off in the game'"'"'s Mods tab.", ""]).encode())
elif cmd == "copies":
    # black-cs-01112, as kit-paths.ps1 Resolve-KitCharacterSelectCopies: every Character Select copy the game loads (a
    # mod folder, found as host/mods.c finds them, whose romfs has Sequence/CharacterMenu.module.ainb and that has exefs;
    # never the pack coop-puppet) but the kit own (mods/<folder>) is set aside as _<name> when the kit copy is there and
    # on: two copies put two code patches into one game. A row "off" in coop-mods.list: left alone.
    mods, mine = sys.argv[2], sys.argv[3]
    fold = lambda n: "".join(chr(ord(c) + 32) if "A" <= c <= "Z" else c for c in n.replace(chr(92), "/"))
    off, seen, default_off = set(), set(), False   # (default_off: a "default off" line in the list, Original game)
    try:
        rows = open(os.path.join(mods, "coop-mods.list"), encoding="utf-8").read().split(chr(10))
    except OSError:
        rows = []
    if rows and rows[0].rstrip(chr(13)) == "coop-mods 1":
        for row in rows[1:]:
            default_off = default_off or row.rstrip(chr(13)) == "default off"
            m = re.match(r"^(on|off) (.+)$", row.rstrip(chr(13)))
            if m and fold(m.group(2)) not in seen:
                seen.add(fold(m.group(2)))
                if m.group(1) == "off":
                    off.add(fold(m.group(2)))
    copies = []
    def walk(d, name, depth):
        try:
            entries = sorted(os.listdir(d))
        except OSError:
            return
        for e in entries:
            p = os.path.join(d, e)
            if e.startswith((".", "-", "_")) or not os.path.isdir(p):
                continue
            rel = name + "/" + e if name else e
            if any(os.path.isdir(os.path.join(p, x)) for x in ("romfs", "exefs", "cheats")):
                own_copy = fold(rel) == fold(mine)   # (the kit copy: by its folder, whatever part of his romfs it has)
                if (e.lower() != "coop-puppet" and (own_copy or os.path.isfile(os.path.join(p, "romfs", "Sequence", "CharacterMenu.module.ainb")))
                        and os.path.isdir(os.path.join(p, "exefs"))):
                    copies.append((rel, p, fold(rel) in off or (default_off and fold(rel) not in seen)))
                continue
            if depth < 4:
                walk(p, rel, depth + 1)
    walk(mods, "", 1)
    own = [c for c in copies if fold(c[0]) == fold(mine)]
    others = [c for c in copies if fold(c[0]) != fold(mine) and not c[2]]
    if others and (not own or own[0][2]):
        if len(others) > 1:
            print("Character Select: %d copies are on (%s): their code patches go into one game and can give a black screen "
                  "or a crash. Switch all but one off in the Mods tab." % (len(others), ", ".join("mods/" + c[0] for c in others)))
        others = []
    for rel, p, _ in others:
        to = os.path.join(os.path.dirname(p), "_" + os.path.basename(p))
        i = 2
        while os.path.exists(to):
            to = os.path.join(os.path.dirname(p), "_%s.%d" % (os.path.basename(p), i))
            i += 1
        try:
            os.rename(p, to)
            print("Character Select: a second copy, mods/%s, was set aside as %s: two copies put two code patches into one "
                  "game (a black screen or a crash). The kit copy, mods/%s, stays. To play with yours: switch the kit copy "
                  "off in the Mods tab, close the game, rename yours back." % (rel, os.path.relpath(to, mods), mine))
        except OSError as ex:
            print("Character Select: a second copy, mods/%s, could not be set aside (%s): two code patches go into one game "
                  "and can give a black screen or a crash. Close the game, then remove one of them." % (rel, ex.strerror or ex))
elif cmd == "strip":
    data, dropped = strip(rd(sys.argv[2]))
    fresh(os.path.abspath(sys.argv[3]), data)
    print("\n".join(dropped))
'
charsel_py() { "$PY" -I -B -c "$CHARSEL_PY" "$@"; }

# Character Select v0.2.2's tool (the zip's build-from-your-game, unpacked into $CS_DL/tool) makes the mod's game-derived
# files from CS_ROMFS: byte patches and colour recipes, each source and result checked by SHA-1; a game of another
# version is refused file by file. charsel_tool_make <mod folder> <part>: 0, or 1 with the reason in cs_tool_why. Part ui
# skips the NPC part's files (--exclude: charsel's NPC_RULE, the one npc() uses). Needs numpy, zstandard, astc-encoder-py and texture2ddecoder in $PY.
cs_tool_why=''
charsel_tool_make() {
    local mod=$1 part=$2 tout dl=$CS_DL
    local -a ex=()
    cs_tool_why=''
    if [[ $part != full ]]; then
        local rule
        rule=$(charsel_py exclude 2>/dev/null) || rule=''
        # (an empty rule would exclude nothing: the ui part would get the NPC part's files, so no rule = no install)
        [[ -n $rule ]] || { cs_tool_why="the kit could not read its own NPC rule (charsel exclude)"; return 1; }
        ex=(--exclude "$rule")
    fi
    say "  making Character Select's files from your game (a minute or two, once) ..."
    # (the exit code decides: a warning on its stderr is only text. -I drops PYTHON* variables and the current folder; player.py
    # puts its own folder and lib/ on sys.path itself (checked: it runs under -I from another folder), so nothing else is needed)
    # (time limits as on Windows: stopped after 15 minutes without a line (it prints one every 100 files, the slowest first) or
    # 2 hours in all, with its worker processes; -u: each line reaches the watcher at once)
    local rc=0
    tout=$(charsel_py run "${CHARSEL_TOOL_IDLE:-900}" "${CHARSEL_TOOL_MAX:-7200}" -- "$PY" -I -B -u "$dl/tool/player.py" --romfs "$CS_ROMFS" --mod "$mod" ${ex[@]+"${ex[@]}"} 2>&1) || rc=$?
    if ((rc == 124)); then
        cs_tool_why="making its files from your game was stopped ($(printf '%s
' "$tout" | grep -v '^[[:space:]]*$' | tail -n 1 | sed 's/^stopped: //')): its tool stopped answering. The game files it reads may be damaged (dump the game again)"
        return 1
    fi
    if ((rc != 0)); then
        # (the reason: its last line that is not a Python warning ('file:N: SomeWarning: ...' and its indented source line))
        cs_tool_why="making its files from your game failed ($(printf '%s\n' "$tout" | awk '/:[0-9]+: [A-Za-z]*Warning: /{w=1;next} w&&/^[[:space:]]/{next} {w=0} /[^[:space:]]/' | tail -n 1)). Its tool needs the same game the kit builds (a RomFS of another version or dump is refused file by file)"
        return 1
    fi
    return 0
}
# Row 280: tools/puppet_pack/part_check.py on a part the kit makes, as the Windows kit's Invoke-KitPartCheck. 'list'
# (before any file is left out: <mod>/coop-release-files.txt) or 'check' (after: a kept file naming a released file
# neither the part nor the game has is left out, the game's own used, <mod>/coop-fallback.txt holds one line the module
# shows). Its lines on stdout; its exit code (2: could not; 0 also when the tool is not in the kit).
part_check() {
    [[ -f $DATA/tools/puppet_pack/part_check.py ]] || return 0
    "$PY" -I -B "$DATA/tools/puppet_pack/part_check.py" "$@" 2>&1
}
# owner5b 1 (fix-owner5b-u3), as kit-paths.ps1 Get-KitCharacterSelectWanted: the character the last game wanted (the
# module's note coop-charsel-wanted.txt: "coop-charsel-wanted 1", then "pick <n>", written when it put a pick whose model
# is not here back to Link), 0 when none. MODS: the folder holding his mod; in a profile*/mods, every profile beside it too.
charsel_wanted_files() {
    local mods=$1 prof=${1%/*} d
    printf '%s\n' "$mods/coop-charsel-wanted.txt"
    [[ ${mods##*/} == mods && ${prof##*/} == profile* ]] || return 0
    for d in "${prof%/*}"/profile*/mods; do
        [[ $d != "$mods" ]] && printf '%s\n' "$d/coop-charsel-wanted.txt"
    done
    return 0
}
charsel_wanted() {
    local f head pick
    while IFS= read -r f; do
        [[ -f $f ]] || continue
        head='' pick=''
        { IFS= read -r head; IFS= read -r pick || true; } <"$f" || continue
        head=${head%$'\r'} pick=${pick%$'\r'}
        if [[ $head =~ ^[[:space:]]*"coop-charsel-wanted 1"[[:space:]]*$ && $pick =~ ^pick\ ([0-9]{1,5})[[:space:]]*$ ]] &&
           ((10#${BASH_REMATCH[1]} > 0)); then
            printf '%s\n' "$((10#${BASH_REMATCH[1]}))"; return 0
        fi
    done < <(charsel_wanted_files "$1")
    printf '0\n'
}
charsel_clear_wanted() {
    local f
    while IFS= read -r f; do rm -f "$f"; done < <(charsel_wanted_files "$1")
}
charsel_step() {
    local wanted=0 asked=0
    local pin=$LS/CHARACTER-SELECT.txt choice='' line rel url zip zsha zfolder folder ourl osha iurl isha want dir new dl why='' part have derive=0 json ips a=''
    [[ -f $pin ]] || return 0
    rel=$(pin_get "$pin" release || true) url=$(pin_get "$pin" url || true) zip=$(pin_get "$pin" zip || true)
    zsha=$(pin_get "$pin" zip_sha256 || true) zfolder=$(pin_get "$pin" zip_folder || true) folder=$(pin_get "$pin" folder || true)
    ourl=$(pin_get "$pin" overlay_url || true) osha=$(pin_get "$pin" overlay_sha256 || true)
    iurl=$(pin_get "$pin" ips_url || true) isha=$(pin_get "$pin" ips_sha256 || true)
    if [[ ! $rel =~ ^[A-Za-z0-9._-]+$ || ! $url =~ ^https:// || ! $zip =~ ^[A-Za-z0-9._-]+$ || ! $zsha =~ ^[0-9a-fA-F]{64}$ ||
          -z $zfolder || $zfolder == *..* || ! $folder =~ ^[A-Za-z0-9][^/\\:*?\"\<\>\|]*$ || ! $ourl =~ ^https:// || ! $osha =~ ^[0-9a-fA-F]{64}$ ]]; then
        warn 'data/longshot/CHARACTER-SELECT.txt is incomplete: Character Select is left out.'; return 0
    fi
    [[ -n $iurl && ( ! $iurl =~ ^https:// || ! $isha =~ ^[0-9a-fA-F]{64}$ ) ]] && iurl=''
    zsha=${zsha,,} osha=${osha,,} isha=${isha,,}
    dir=$CS_HOME/$folder
    # A first start has no game RomFS yet (the game is built after this step) and the tool needs it: the mod is put in at the
    # next start (then the game is built again with its code patch, as for any change). Nothing is half-installed.
    if [[ -n $(pin_get "$pin" tool_folder || true) && ! -d $dir ]] && ! charsel_romfs_possible; then
        say 'Character Select (the Characters page) is put in at the next start, once the game is built: its files are made from your game, and that start builds the game again (a few minutes) with its code patch.'
        return 0
    fi
    if [[ -f $DATA/character-select-reinstall.txt ]]; then
        # (reinstall-character-select.sh: the kit's copy set aside, kept until the game is built again, and his zip fetched again)
        if [[ -d $dir && ! -f $dir/coop-charsel.txt ]]; then
            warn "Character Select: $dir is your own copy (the kit did not put it in): remove it yourself, then run reinstall-character-select.sh again."
        else
            [[ -d $dir ]] && charsel_save_previous "$folder"
            rm -f "$CS_DL/$zip"
        fi
        rm -f "$DATA/character-select-reinstall.txt"
    fi
    line=$(sed -n 's/^[[:space:]]*character_select[[:space:]]*=[[:space:]]*\(yes\|no\|off\|ask\)[[:space:]]*\([#;].*\)\{0,1\}$/\1/p' "$DATA/coop-options.ini" 2>/dev/null | head -n1 || true)
    if [[ -n $line ]]; then choice=$line; [[ $choice == ask ]] && rm -f "$DATA/character-select-answer.txt"
    else choice=$(head -n1 "$DATA/character-select-answer.txt" 2>/dev/null | tr -d '\r[:space:]' || true); [[ $choice == yes || $choice == no || $choice == off ]] || choice=ask
    fi
    local get_later='  To get them later: run reinstall-character-select.sh in the kit folder, or press n (for NPC) at a start while the kit shows the NPC characters line.'
    local take_out='  To take them out later: press n at a start while the kit shows the NPC characters line.'
    if [[ $choice == off ]]; then
        dir=$CS_HOME/$folder
        if [[ ! -f $dir/coop-charsel.txt ]]; then
            [[ -d $dir ]] && say "Character Select: uninstalled ($dir is your own copy, used as it is). To put it back: run reinstall-character-select.sh." \
                          || say 'Character Select: uninstalled. To put it back: run reinstall-character-select.sh.'
            return 0
        fi
        charsel_save_previous "$folder"
        say 'Character Select: uninstalled now (the game is built again without it). To put it back: run reinstall-character-select.sh.'
        return 0
    fi
    # (owner5b 1: the last game put a pick of his NPC characters back to Link, as they were not downloaded: asked again
    # with yes as the default; the note goes once asked, so a start without a terminal keeps it)
    if [[ $choice != yes ]]; then
        wanted=$(charsel_wanted "$CS_HOME")
        ((wanted)) && say "Character Select: your last game picked character $wanted, which needs the NPC characters (not downloaded)."
    fi
    have=$(head -n1 "$CS_HOME/$folder/coop-charsel.txt" 2>/dev/null | tr -d '\r' || true)
    local -a hf0=()
    read -r -a hf0 <<<"$have"
    # (an ask line in coop-options.ini, by hand or by reinstall-character-select.sh: asked, never kept without a question)
    if [[ $choice == ask && $line != ask && -d $CS_HOME/$folder/romfs && ${#hf0[@]} -ge 4 && ${hf0[4]:-full} == full ]]; then
        # (a reinstalled kit, or one pointed at a game made before: the characters there stay, no question)
        choice=yes
        say 'NPC characters (Characters page): found in your game from before, kept.'
        say "$take_out"
        printf '%s\n' "$choice" >"$DATA/character-select-answer.txt"
    elif [[ $choice == ask ]]; then
        say ''
        say 'The Characters page (in the - menu) comes with the kit: Character Select by Snail (snaildev99).'
        say "  Its NPC characters (Saria, Sheik, Darunia and over a hundred more) are an extra download from Snail's own"
        say '  GitHub page (a 145 MB download, about 1.1 GB on disk, made from your game in a few minutes, once). Without them you play as Link, and the page tells you when a character is not'
        say '  downloaded. The Legend of Zelda: Ocarina of Time and its characters belong to Nintendo.'
        local q='NPC characters: press y to download them, n to skip' s nokey='skip this start, asked again next start' keep=0
        choice=no
        if kit_tty; then
            if ((wanted)); then
                nokey=download asked=1
                say "  Your last game picked character $wanted on the Characters page and showed Link: it needs them, so no key downloads them."
            fi
            for ((s = ${OOT_COOP_CHARSEL_WAIT:-15}; s > 0; s--)); do
                printf '\r%s (no key in %d s: %s)  ' "$q" "$s" "$nokey"
                if IFS= read -r -s -n 1 -t 1 a; then break; fi
                a=timeout
            done
            [[ $a == [yY] || ( $a == timeout && $wanted != 0 ) ]] && choice=yes
            # (fix-snail-mod-not-downloaded-0142, as kit-paths.ps1 Invoke-KitCharacterSelectStep: kept only when answered,
            # or the no-key yes of a character the last game wanted; no key keeps nothing, asked again at the next start)
            [[ $a != timeout || $choice == yes ]] && keep=1
            if [[ $a == timeout ]]; then printf 'no key\n'; elif [[ $choice == yes ]]; then printf 'y\n'; else printf 'n\n'; fi
        else
            say "$q: skipped for this start (no terminal); asked again next start"
        fi
        if ((keep)); then
            printf '%s\n' "$choice" >"$DATA/character-select-answer.txt"
            # (review-pool-b2: an ask line in coop-options.ini takes the answer too, else it wins over the kept answer and the
            # question comes back at every start, with no n line)
            [[ -f $DATA/coop-options.ini ]] && sed -i "s/^[[:space:]]*character_select[[:space:]]*=.*/character_select = $choice/" "$DATA/coop-options.ini"
        fi
        if [[ $choice == yes ]]; then say '  Downloading them now (once).'; say "$take_out"
        elif ((keep)); then say '  Skipped: you play as Link.'; say "$get_later"
        else say '  No answer: you play as Link this start, and the question comes back at the next start.'; fi
    elif kit_tty && ((wanted)); then
        # (owner5b 1: off and wanted, as Read-KitCharacterSelectToggle: the full wait; n starts without them, no key or
        # another key downloads them)
        say "NPC characters (Characters page): not downloaded, and your last game picked character $wanted (shown as Link). They download now (145 MB, about 1.1 GB on disk); press n within ${OOT_COOP_CHARSEL_WAIT:-15} s to start without them."
        asked=1
        if ! IFS= read -r -s -n 1 -t "${OOT_COOP_CHARSEL_WAIT:-15}" a; then a=''; fi
        if [[ $a == [nN] ]]; then
            say '  n: the game starts without them.'
        else
            choice=yes
            say '  downloading them now.'
            printf '%s\n' "$choice" >"$DATA/character-select-answer.txt"
            [[ -f $DATA/coop-options.ini ]] && sed -i "s/^[[:space:]]*character_select[[:space:]]*=.*/character_select = $choice/" "$DATA/coop-options.ini"
        fi
    elif kit_tty; then
        # (row 206: on or off from the kit itself, no file to edit; coop-options.ini's line follows the change. Off: n (the
        # in-game page says "press N at the kit's start") or y downloads them; on: n takes them out; another key goes on)
        if [[ $choice == yes ]]; then say 'NPC characters (Characters page): on. To take them out press n within 3 s (no key: they stay).'
        else say 'NPC characters (Characters page): not downloaded. To download them now (145 MB, about 1.1 GB on disk) press n or y within 3 s (no key: the game starts without them).'; fi
        if IFS= read -r -s -n 1 -t 3 a && [[ $a == [nN] || ( $choice == no && $a == [yY] ) ]]; then
            if [[ $choice == yes ]]; then choice=no; say '  n: taking them out now.'; else choice=yes; say "  $a: downloading them now."; fi
            printf '%s\n' "$choice" >"$DATA/character-select-answer.txt"
            [[ -f $DATA/coop-options.ini ]] && sed -i "s/^[[:space:]]*character_select[[:space:]]*=.*/character_select = $choice/" "$DATA/coop-options.ini"
        fi
    fi
    if ((asked)) || [[ $choice == yes ]]; then charsel_clear_wanted "$CS_HOME"; fi
    part=ui
    [[ $choice == yes ]] && part=full
    want="$rel $zsha $osha ${isha:--} $part cz4a"   # (cz4a, row 314: the characters' arm stubs folded for the hand IK. cz2, row 242: the default part keeps Link own textures; an older ui copy is never derived from. cz2v: his voice files deleted. cz3, row 280: it keeps Model/Player_Dark_Animation.Skeleton. cz3g, row 280: each part is checked by part_check.py)
    local what='the Characters page (NPC characters not downloaded: reinstall-character-select.sh or n at a start gets them)'
    [[ $part == full ]] && what='with its NPC characters'
    if [[ -d $dir && ! -f $dir/coop-charsel.txt ]]; then say "Character Select: your own copy in $dir is used as it is."; return 0; fi
    have=$(head -n1 "$dir/coop-charsel.txt" 2>/dev/null | tr -d '\r' || true)
    if [[ -d $dir/romfs && $have == "$want" ]]; then say "Character Select $rel -> $dir, $what (there already)"; return 0; fi
    # The copy there, of this release (a 0.11.8 stamp, four fields: full): its part decides whether it can give the one wanted.
    local hf wf
    read -r -a hf <<<"$have"; read -r -a wf <<<"$want"
    if [[ -d $dir/romfs && ${#hf[@]} -ge 4 && "${hf[*]:0:4}" == "${wf[*]:0:4}" && ( ${hf[4]:-full} == full || ( $part == ui && ${hf[5]:-} == cz4a ) ) ]]; then derive=1; fi
    dl=$CS_DL new=$CS_HOME/_$folder.new json=$dl/characters.json ips=''
    mkdir -p "$dl" "$CS_HOME"
    rm -rf "$new"
    if ((derive)); then
        mkdir -p "$new"
        # (row 280: a copy made before the release list was kept lists what it has; the copy below takes the list along)
        [[ -f $dir/coop-release-files.txt ]] || part_check list --mod "$dir" >/dev/null || true
        charsel_py derive "$dir" "$new" "$part" || why='the copy there could not be linked'
        json=$dir/characters.json
    else
        local free_kb
        free_kb=$(df -Pk "$CS_HOME" | awk 'NR == 2 { print $4 }')
        if [[ -n $free_kb && $free_kb -lt $((3 * 1024 * 1024)) && ! ( -f $dl/$zip && $(sha256_of "$dl/$zip") == "$zsha" ) ]]; then
            why='too little disk space (about 3 GB free needed)'
        elif [[ ! -f $dl/$zip || $(sha256_of "$dl/$zip") != "$zsha" ]] && kit_offline "$offline"; then
            why=offline
        else
            # (fetch_verified always downloads: a file here already with the pinned SHA-256 is used as it is)
            charsel_get() { [[ -f $1 && $(sha256_of "$1") == "$2" ]] && return 0; say "  downloading ${1##*/} ..."; fetch_verified "$1" "$2" "$3"; }
            charsel_get "$dl/$zip" "$zsha" "$url/$zip" || why="the download of Snail's release failed ($KIT_FETCH_WHY)"
            [[ -z $why ]] && { charsel_get "$dl/characters.json" "$osha" "$ourl" || why="the download of characters.json failed ($KIT_FETCH_WHY)"; }
            [[ -z $why && -n $iurl ]] && { charsel_get "$dl/code.ips" "$isha" "$iurl" && ips=$dl/code.ips || why="the download of the newer code patch failed ($KIT_FETCH_WHY)"; }
        fi
        if [[ -z $why ]]; then
            mkdir -p "$new"
            # (the zip: <release>/mods/OoT Character Select/{romfs,exefs}; only that folder is taken, by Python's zipfile:
            # no unzip on every system. Names with '..' or a leading '/' are refused)
            if ! "$PY" -I -B -c '
import os, sys, zipfile, shutil
z, top, out = sys.argv[1], sys.argv[2].rstrip("/") + "/", sys.argv[3]
with zipfile.ZipFile(z) as f:
    for i in f.infolist():
        if not i.filename.startswith(top) or i.is_dir():
            continue
        rel = i.filename[len(top):]
        if not rel or rel.startswith("/") or ".." in rel.split("/"):
            sys.exit("bad name in the zip: " + i.filename)
        dst = os.path.join(out, *rel.split("/"))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with f.open(i) as a, open(dst, "wb") as b:
            shutil.copyfileobj(a, b, 1 << 20)
' "$dl/$zip" "$zfolder" "$new" || [[ ! -d $new/romfs ]]; then
                why="unpacking $zip failed"
            fi
            # Since Character Select v0.2.2 (snaildev99) the zip's tool folder (the pin's tool_folder) makes the mod's
            # game-derived files (models, textures, menus, tables) from the game's own RomFS on this PC (charsel_tool_make).
            # All or nothing, as the Windows kit: a mod without them (its code patch alone) would build into the game and
            # leave the Characters page with no menus, tables or models. So the mod is only put in when its files can be made
            # in the same step; a first start (no data/game/romfs yet) waits (see the check before the question).
            local tfolder
            tfolder=$(pin_get "$pin" tool_folder || true)
            if [[ -z $why && -n $tfolder ]]; then
                if [[ $tfolder == *..* || $tfolder == /* ]]; then why="the pin's tool_folder is not a folder of the zip"
                else
                    rm -rf "$dl/tool"
                    if ! "$PY" -I -B -c '
import os, sys, zipfile, shutil
z, top, out = sys.argv[1], sys.argv[2].rstrip("/") + "/", sys.argv[3]
with zipfile.ZipFile(z) as f:
    for i in f.infolist():
        if not i.filename.startswith(top) or i.is_dir():
            continue
        rel = i.filename[len(top):]
        if not rel or rel.startswith("/") or ".." in rel.split("/"):
            sys.exit("bad name in the zip: " + i.filename)
        dst = os.path.join(out, *rel.split("/"))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with f.open(i) as a, open(dst, "wb") as b:
            shutil.copyfileobj(a, b, 1 << 20)
' "$dl/$zip" "$tfolder" "$dl/tool" || [[ ! -f $dl/tool/player.py ]]; then
                        why="$zip has no $tfolder/player.py"; rm -rf "$dl/tool"
                    elif ! charsel_romfs; then why=$cs_romfs_why; rm -rf "$dl/tool"
                    elif charsel_tool_make "$new" "$part"; then
                        # (row 280: the release's files, the ones its tool made and the ones it was told to leave out,
                        # before any is left out; the check after charsel_py complete reads them)
                        part_check list --mod "$new" --recipes "$dl/tool/recipes.json" >/dev/null || true
                        rm -rf "$dl/tool"
                    else why=$cs_tool_why; rm -rf "$dl/tool"
                    fi
                fi
            elif [[ -z $why ]]; then part_check list --mod "$new" >/dev/null || true
            fi
        fi
    fi
    if [[ -z $why ]]; then
        local err
        if ! err=$(charsel_py complete "$new" "$part" "$json" "$ips" "$want" "$rel" 2>&1 >/dev/null); then why=${err:-the folder could not be made ready}; fi
    fi
    if [[ -z $why ]] && charsel_romfs; then
        # (row 280: a kept file that names a file neither this part nor the game has makes every load of it wait for good
        # (a black world); such files are left out, so the game's own are used, and the module says so. Character models
        # are guarded by the module itself (coop_char_slots). Never stops the install.)
        local pc prc=0 ar arc=0
        # (row 314: each character's arm stubs folded for the game's hand IK, as the Windows kit's Invoke-KitCharselArms)
        if [[ -f $DATA/tools/puppet_pack/charsel_arms.py ]]; then
            ar=$("$PY" -I -B "$DATA/tools/puppet_pack/charsel_arms.py" --mod "$new" --romfs "$CS_ROMFS" 2>&1) || arc=$?
            ((arc == 2)) && warn "Character Select: $(printf '%s\n' "$ar" | grep -v '^[[:space:]]*$' | tail -n 1); the characters' arms stay as his release has them."
        fi
        pc=$(part_check check --mod "$new" --romfs "$CS_ROMFS" --name 'Character Select' --guarded '^Model/Player_(Adult|Child)_C\d{3}\.') || prc=$?
        if ((prc == 2)); then warn "Character Select: its files could not be checked ($(printf '%s\n' "$pc" | grep -v '^[[:space:]]*$' | tail -n 1)); it is put in as it is."
        elif [[ -f $new/coop-fallback.txt ]]; then warn "$(head -n1 "$new/coop-fallback.txt")"
        fi
    fi
    if [[ -z $why ]]; then
        ((derive)) || curl -fsSL --max-time 30 -o "$new/LICENSE.txt" "https://raw.githubusercontent.com/snaildev99/OoT-Character-Select/$rel/LICENSE" 2>/dev/null || rm -f "$new/LICENSE.txt"
        # (what was there is kept until the game is built with the new one: charsel_undo / charsel_confirm)
        if charsel_save_previous "$folder" && mv "$new" "$dir"; then
            ((derive)) || rm -f "$dl/$zip"
        else
            charsel_undo
            why='it could not be put in place: close the game and start again'
        fi
    fi
    rm -rf "$new"
    if [[ $why == offline ]]; then say 'offline: Character Select is downloaded at the next start with internet; the game starts without it.'
    elif [[ -n $why ]]; then warn "Character Select was not installed: $why. The game and co-op work without it; start again to retry."
    else say "Character Select $rel by Snail -> $dir, $what (on; the Mods tab switches it off)"
    fi
    return 0
}
# black-cs-01112: one copy of his mod in the game (a hand copy beside the kit copy is set aside; kit-paths.ps1
# Resolve-KitCharacterSelectCopies), after the kit's own copy is in place. Its lines as notes.
charsel_copies() {
    local cs_folder l
    [[ -d $CS_HOME ]] && cs_folder=$(charsel_folder) || return 0
    while IFS= read -r l; do [[ -n $l ]] && warn "$l"; done < <(charsel_py copies "$CS_HOME" "$cs_folder" || true)
    return 0
}
