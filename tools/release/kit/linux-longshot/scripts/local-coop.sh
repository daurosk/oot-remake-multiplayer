#!/usr/bin/env bash
# local-coop.sh: local co-op on one Linux PC (2 to 4 players: a game window and a controller each), the Linux twin of
# the Windows kit's Start-KitLocalCoopV4 (scripts/local-coop.ps1; design reports/design-linux-local-coop.md, phase 1).
# Sourced by start.sh once every step of a solo start is done (update, build, pack, merges, tunic, Discord), when
# start-squadala-local-coop.sh (or OOT_COOP_LOCAL_PLAYERS=2..4, or start-squadala.sh --local N) asked for it:
#   local_coop_start N    starts N games of Squadala's program, one profile each, game 1 first (it hosts on
#                         127.0.0.1), games 2..N once game 1 runs (they join it from their coop.ini); waits for all.
# The same files as on Windows: profileB..D beside Squadala's profile (profile.json as player 1's with its own name,
# settings/ once, trust.json, a mirror of player 1's mods/), <profile>/squadala/coop.ini, coop-player.ini (controller N,
# no keyboard), coop-kit.txt, player-key.txt, and <module home>/local-players/instances.txt. Each game's window has its
# picture of its own shape (HOS_ASPECT + output_res); phase 2: scripts/local_place.py reads the monitors and the setup's
# layout (coop-options.ini local_layout, local_monitors, local_full, local_share, local_fit: the Windows kit's keys) and
# puts each window in its place (X11 or XWayland); without X, the screen's size from xrandr and the desktop places them.
# Nothing here runs on a solo start.
# Tests: tools/release/tests/linux_local_coop_test.sh (a fake program). Knobs for them: KIT_LOCAL_PROC (/proc),
# KIT_LOCAL_WAIT (s for game 1's game to show, 120), KIT_LOCAL_SETTLE (s it must still run, 10), KIT_LOCAL_SCREEN
# ("W H": the screen, no xrandr), KIT_LOCAL_POLL (s between looks at the games, 1).
# shellcheck shell=bash

# Every variable a game of the session starts with (Set-KitLocalEnvironment's run keys; Linux has no
# HOS_WINDOW_NOACTIVATE / HOS_COOP_WINDOW_RECT: host/posix/display_sdl.c reads neither; local_place.py places the
# windows instead, phase 2). HOS_COOP_WINDOW_STATE: window memory (design-local-coop-remember-0143 phase 4, patch-v4
# 0065): a seat on X writes its window's place to <profile>/squadala/window-now.txt; local_place.py plan folds it. OOT_COOP_RESTART_LOOP is never set for a local game: the menu's Restart restarts that game
# as before (Windows: known-issues 291). LONGSHOT_KEEP / _BASE: each game's own (local_coop_launch).
LOCAL_COOP_RUN_KEYS=(LICHII_COOP_PAD LICHII_COOP_KEYBOARD LICHII_COOP_AIM_STICK LICHII_COOP_COLOR OOT_COOP_LOCAL_HOST HOS_FULLSCREEN HOS_FPS_MAX
    HOS_ASPECT HOS_OUTPUT_RES HOS_WINDOW_SIZE HOS_FOV_DEFAULT LONGSHOT_SET OOT_COOP_RESTART_LOOP LONGSHOT_KEEP LONGSHOT_KEEP_BASE
    LICHII_COOP_MUSIC HOS_COOP_WINDOW_STATE)
# The placer beside this file (design-linux-local-coop phase 2: layouts, a monitor per player, full screen per seat).
LOCAL_COOP_PLACE=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" 2>/dev/null && pwd)/local_place.py
# The run value every session start sets (local-coop.ps1 KitSkipTitleOff, design-longshot4-ui 0028): the title waits.
LOCAL_COOP_SKIP_TITLE_OFF='system/skip-title:skip_title_screen=0'

# The players asked for: 2, 3 or 4 from OOT_COOP_LOCAL_PLAYERS; nothing (solo) for anything else.
local_coop_wanted() {
    case ${OOT_COOP_LOCAL_PLAYERS-} in 2 | 3 | 4) printf '%s\n' "$OOT_COOP_LOCAL_PLAYERS" ;; *) return 1 ;; esac
}

# Steam Deck's Game Mode (gamescope shows one app window at a time: N windows cannot be seen together).
local_coop_gamescope() { [[ ${XDG_CURRENT_DESKTOP-} == *[Gg]amescope* ]]; }

local_coop_log() {   # say and keep in data/logs/local-coop.log
    local l
    for l in "$@"; do
        say "$l"
        local_coop_keep "$l"
    done
    return 0
}
local_coop_keep() {   # keep in data/logs/local-coop.log only
    [[ -n ${LOGS-} && -d $LOGS ]] && printf '%s %s\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$1" >>"$LOGS/local-coop.log" 2>/dev/null
    return 0
}

# --- ini files (the kit's coop-options.ini, a game's coop.ini and coop-player.ini) -----------------------------------
# local_ini_get FILE KEY: the value of the last active "key = value" line; fails when there is none.
local_ini_get() {
    [[ -f $1 ]] || return 1
    LC_ALL=C awk -v k="$2" '
        { sub(/\r$/, "") }
        NR == 1 { sub(/^\357\273\277/, "") }   # (a UTF-8 mark a hand edit left: fix-coop-ini-bom-0152)
        /^[ \t]*[#;]/ { next }
        { i = index($0, "="); if (!i) next; n = substr($0, 1, i - 1); gsub(/^[ \t]+|[ \t]+$/, "", n)
          if (n == k) { v = substr($0, i + 1); gsub(/^[ \t]+|[ \t]+$/, "", v); got = 1 } }
        END { if (got) print v; exit !got }' "$1"
}

# local_coop_music: which games of the session play the game's music, from the kit's coop-options.ini local_music:
# all (every game, as before 0.15.0), else one (the default, and any other value: game 1 alone). Windows:
# local-coop.ps1 Get-KitLocalMusic; design-local-coop-music-0144 phase 2.
local_coop_music() {
    local v
    v=$(local_ini_get "$DATA/coop-options.ini" local_music 2>/dev/null) || v=
    if [[ ${v,,} == all ]]; then printf 'all\n'; else printf 'one\n'; fi
}
# local_ini_set FILE KEY VALUE [spaced]: the key's first active line becomes key=value (later ones go), else it is
# added; spaced: "key = value" (as Windows' Set-KitLocalIniValue -Spaced writes coop-options.ini and coop.ini).
local_ini_set() {
    local f=$1 tmp=$1.tmp eq==
    [[ ${4-} == spaced ]] && eq=' = '
    { [[ -f $f ]] && cat -- "$f"; true; } | LC_ALL=C awk -v k="$2" -v v="$3" -v eq="$eq" '
        { line = $0; sub(/\r$/, "", line) }
        NR == 1 { sub(/^\357\273\277/, "", line) }   # (written back without the mark)
        line !~ /^[ \t]*[#;]/ && index(line, "=") {
            n = substr(line, 1, index(line, "=") - 1); gsub(/^[ \t]+|[ \t]+$/, "", n)
            if (n == k) { if (!done) print k eq v; done = 1; next }
        }
        { print line }
        END { if (!done) print k eq v }' >"$tmp" && mv -f -- "$tmp" "$f"
}

# --- the session ------------------------------------------------------------------------------------------------------
# A UDP port on 127.0.0.1 nobody holds, from 27560 up (Get-KitLocalPort; a dedicated server may hold the kit's 27510).
local_coop_port() {
    "$1" -I -B -c 'import socket, sys
for p in range(27560, 27600):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.bind(("127.0.0.1", p)); print(p); sys.exit(0)
    except OSError:
        pass
    finally:
        s.close()
print(27560)' 2>/dev/null || echo 27560
}
local_coop_hex() { od -An -N"$1" -tx1 /dev/urandom | tr -d ' \n'; }   # $1 bytes as hex

# Player N's profile: profile (1), profileB, profileC, profileD beside it (kit-paths.ps1 Get-KitV4ProfileDir).
local_coop_profile_dir() {
    if (($2 <= 1)); then printf '%s\n' "$1"; else printf '%s/profile%b\n' "${1%/*}" "\\x$(printf %x $((64 + $2)))"; fi
}

# The co-op module's home: <version>/squadala (patch-v4 0027), the version folder from install.json, else the program's.
local_coop_module_home() {
    local v
    v=$(squadala_install_get version_dir 2>/dev/null) || v=
    [[ -n $v && -d $v ]] || v=${SQUADALA_PROGRAM%/*}
    printf '%s/squadala\n' "$v"
}

# local_coop_sign PATH: a mod's listing (each file's path, size and time): the same for a hard-linked or copied mirror.
local_coop_sign() {
    if [[ -d $1 ]]; then (cd -- "$1" && find . -type f -printf '%P|%s|%T@\n' | LC_ALL=C sort)
    elif [[ -e $1 ]]; then stat -c '|%s|%Y' -- "$1"
    fi
}

# local_coop_copy_mod FROM TO PLAYER LABEL: hard links to player 1's files (same disk: no space, no time), else a copy
# (reflinks where the disk has them) after a free-space check. Fails with LOCAL_COOP_WHY.
local_coop_copy_mod() {
    local need free
    LOCAL_COOP_WHY=''
    cp -al -- "$1" "$2" 2>/dev/null && return 0
    rm -rf -- "$2"
    need=$(du -sb -- "$1" 2>/dev/null | cut -f1) || need=0
    free=$(df -B1 --output=avail -- "${2%/*}" 2>/dev/null | tail -n 1 | tr -d ' ') || free=
    if [[ $free =~ ^[0-9]+$ ]] && ((${need:-0} + 67108864 > free)); then
        LOCAL_COOP_WHY="no room to copy it: $(((need + 1048575) / 1048576)) MB needed, $((free / 1048576)) MB free"
        return 1
    fi
    say "Local co-op: player $3: copying $4 ($(((need + 1048575) / 1048576)) MB)..."
    cp -a --reflink=auto -- "$1" "$2" 2>/dev/null && return 0
    LOCAL_COOP_WHY='the copy did not finish'
    return 1
}

# Player N's mods/ made player 1's (Sync-KitV4LocalMods): Longshot 4 never follows a link (api disk.rs: a symlink is
# EntryKind::Other), so every mod of player 1's (each folder and .lsmod in mods/ but _* ones, which Longshot skips) is
# mirrored at the same name; a mirror whose listing is player 1's stays; a mod player 1 no longer has goes; files at
# the top of mods/ (the module's own coop-mods.settings.json) are player N's own and stay, but for the settings the
# host decides (local_coop_shared_settings: player 1's at every start).
local_coop_sync_mods() {
    local src=$1/mods dst=$2/mods p=$3 i name to tmp label
    local -A want=()
    [[ -d $src ]] || return 0
    mkdir -p -- "$dst" || return 1
    for i in "$src"/* "$src"/.[!.]*; do
        [[ -e $i ]] || continue
        name=${i##*/}
        [[ $name == _* ]] && continue
        [[ -d $i || $name == *.lsmod ]] && want[$name]=1
    done
    for i in "$dst"/* "$dst"/.[!.]*; do
        [[ -e $i || -L $i ]] || continue
        name=${i##*/}
        [[ -d $i || -L $i || $name == *.lsmod ]] || continue
        [[ -n ${want[$name]-} ]] && continue
        [[ $name == _* && $name != _squadala-sync-* ]] && continue
        rm -rf -- "$i"
    done
    while IFS= read -r name; do
        [[ -n $name ]] || continue
        to=$dst/$name
        if [[ -e $to && ! -L $to && "$(local_coop_sign "$src/$name")" == "$(local_coop_sign "$to")" ]]; then continue; fi
        label=$name
        [[ $name == coop-puppet ]] && label='the co-op pack'
        tmp=$dst/_squadala-sync-$name
        rm -rf -- "$tmp"
        if ! local_coop_copy_mod "$src/$name" "$tmp" "$p" "$label"; then
            rm -rf -- "$tmp" "$to"
            warn "Local co-op: player $p: $label is not in game $p ($LOCAL_COOP_WHY); game $p starts without it."
            continue
        fi
        rm -rf -- "$to"
        mv -- "$tmp" "$to"
    done < <(printf '%s\n' "${!want[@]}" | LC_ALL=C sort)
    return 0
}

# fix-local-coop-join-wait-0144 (Sync-KitV4LocalSharedSettings): player N's mods/coop-mods.settings.json is its own, but
# its SHARED settings (each mod's mod.json "shared": true: the randomizer's on/seed/preset/settings) are the host's in
# co-op and player 1 hosts every local session: at every start they become player 1's (one player 1 has not set: player
# N's goes too); the others stay. Player 1's file not readable: left as it is. A stale seed there made game 2 build a
# seed nobody played for a minute before its join went out (Wolf, 0.14.2).
local_coop_shared_settings() {   # MAIN DIR PLAYER PYTHON
    local n
    n=$("$4" -I -B -c 'import json, os, sys
m1, mn = os.path.join(sys.argv[1], "mods"), os.path.join(sys.argv[2], "mods")
if not os.path.isdir(mn): print(0); sys.exit(0)
shared = {}
for d in sorted(os.listdir(m1)) if os.path.isdir(m1) else []:
    if d.startswith("_"): continue
    try:
        with open(os.path.join(m1, d, "mod.json"), encoding="utf-8") as f: man = json.load(f)
    except Exception: continue
    if not isinstance(man, dict) or not isinstance(man.get("id"), str) or not man["id"]: continue
    keys = [s["key"] for s in man.get("settings") or [] if isinstance(s, dict) and s.get("shared") is True and isinstance(s.get("key"), str)]
    if keys: shared[man["id"]] = keys
if not shared: print(0); sys.exit(0)
def table(path):
    with open(path, encoding="utf-8") as f: doc = json.load(f)
    s = doc.get("settings") if isinstance(doc, dict) else None
    if not isinstance(s, dict): raise ValueError("no settings")
    return {i: {k: v for k, v in (vals.items() if isinstance(vals, dict) else []) if isinstance(v, str)} for i, vals in s.items()}
f1, fn = os.path.join(m1, "coop-mods.settings.json"), os.path.join(mn, "coop-mods.settings.json")
one = {}
if os.path.isfile(f1):
    try: one = table(f1)
    except Exception: print(0); sys.exit(0)
try: allv = table(fn) if os.path.isfile(fn) else {}
except Exception: allv = {}
changed = 0
for i in sorted(shared):
    src, to = one.get(i, {}), allv.setdefault(i, {})
    for k in shared[i]:
        if k in src:
            if to.get(k) != src[k]: to[k] = src[k]; changed += 1
        elif k in to: del to[k]; changed += 1
    if not to: del allv[i]
if changed:
    with open(fn + ".new", "w", encoding="utf-8") as f: f.write(json.dumps({"settings": allv}, indent=2) + "\n")
    os.replace(fn + ".new", fn)
print(changed)' "$1" "$2") || n=x
    if [[ $n == x ]]; then
        warn "Local co-op: player $3: the host's mod settings were not taken from player 1's; game $3 keeps its own until it joins."
    elif [[ $n != 0 ]]; then
        say "Local co-op: player $3: $n of the host's mod settings (the randomizer's seed among them) taken from player 1's."
    fi
    return 0
}

# Player N's profile (Initialize-KitV4LocalProfile): profile.json written at every start from player 1's (the same game
# and mods list, its own name), settings/ copied once, trust.json as player 1's, mods/ mirrored; its own saves.
local_coop_profile() {   # MAIN DIR PLAYER PYTHON
    local main=$1 dir=$2 p=$3 py=$4
    mkdir -p -- "$dir" || return 1
    "$py" -I -B -c 'import json, sys
with open(sys.argv[1], encoding="utf-8") as f: d = json.load(f)
d["name"] = "Squadala player " + sys.argv[3]
with open(sys.argv[2] + ".new", "w", encoding="utf-8") as f: f.write(json.dumps(d, indent=2) + "\n")' \
        "$main/profile.json" "$dir/profile.json" "$p" && mv -f -- "$dir/profile.json.new" "$dir/profile.json" || {
        rm -f -- "$dir/profile.json.new"
        say "Local co-op: player $p's profile could not be made in $dir (player 1's profile.json: $main/profile.json)."
        return 1
    }
    [[ -d $main/settings && ! -e $dir/settings ]] && cp -a -- "$main/settings" "$dir/settings"
    if [[ -f $main/trust.json ]]; then cp -f -- "$main/trust.json" "$dir/trust.json"; else rm -f -- "$dir/trust.json"; fi
    # (a link would be "no mods" to the game but player 1's to our module: only the link goes)
    [[ -L $dir/mods ]] && rm -f -- "$dir/mods"
    local_coop_sync_mods "$main" "$dir" "$p" ||
        warn "Local co-op: player $p: player 1's mods were not copied; game $p starts without them."
    local_coop_shared_settings "$main" "$dir" "$p" "$py"
    return 0
}

# Player N's own files for this session (Write-KitLocalPlayer -V4) in <profileN>/squadala: coop.ini (the session; the
# name kept, else "Player N"; color/look_ lines kept), coop-player.ini (controller N and no keyboard unless the player
# chose another there), coop-kit.txt, player-key.txt (made once).
local_coop_player_files() {   # DIR PLAYER PORT PASSWORD
    local sq=$1/squadala p=$2 name look want
    mkdir -p -- "$sq" || return 1
    name=$(local_ini_get "$sq/coop.ini" name 2>/dev/null) || name=
    want=OOT_COOP_LOCAL_NAME_$p
    want=$(local_setup_name "${!want-}") && name=$want   # (the setup's name for this start: phase 3)
    [[ -n $name ]] || name="Player $p"
    look=$(grep -E '^[[:space:]]*(color|look_[a-z_]+)[[:space:]]*=' -- "$sq/coop.ini" 2>/dev/null | tr -d '\r') || look=
    {
        echo "# Local co-op (start-squadala-local-coop.sh, scripts/local-coop.sh): player $p of this PC, written at each start."
        echo 'server = 127.0.0.1'
        echo "port = $3"
        echo "name = $name"
        echo "password = $4"
        if [[ -n $look ]]; then printf '%s\n' "$look"; fi
    } >"$sq/coop.ini.tmp" && mv -f -- "$sq/coop.ini.tmp" "$sq/coop.ini" || return 1
    if [[ ! -f $sq/coop-player.ini ]]; then
        printf '%s\n' "# This player's own co-op settings (controller, keyboard, look) on a PC where several games share one kit." \
            "# Everything else is in the kit's coop-options.ini. Written by the game." >"$sq/coop-player.ini"
    fi
    local_ini_get "$sq/coop-player.ini" LICHII_COOP_PAD >/dev/null || local_ini_set "$sq/coop-player.ini" LICHII_COOP_PAD "$p"
    local_ini_get "$sq/coop-player.ini" LICHII_COOP_KEYBOARD >/dev/null || local_ini_set "$sq/coop-player.ini" LICHII_COOP_KEYBOARD off
    # (the setup's tunic: this game's look file, coop-player.ini, as Write-KitLocalPlayer; coop.ini's color is not read
    # by a local co-op game)
    want=OOT_COOP_LOCAL_COLOR_$p
    want=${!want-}
    if [[ -n $want ]] && local_setup_is "$want" "${LOCAL_COOP_COLORS[@]}"; then local_ini_set "$sq/coop-player.ini" color "$want" spaced; fi
    printf '%s\n' "$(cd -- "$DATA" && pwd)" >"$sq/coop-kit.txt"
    [[ -n $(head -n 1 -- "$sq/player-key.txt" 2>/dev/null | tr -d '[:space:]') ]] || local_coop_hex 16 >"$sq/player-key.txt"
    return 0
}

# --- each game's picture ----------------------------------------------------------------------------------------------
# The screen's size: "W H" of the primary output (xrandr --current), else nothing (no X, no xrandr: Wayland alone).
local_coop_screen() {
    if [[ -n ${KIT_LOCAL_SCREEN-} ]]; then printf '%s\n' "$KIT_LOCAL_SCREEN"; return 0; fi
    [[ -n ${DISPLAY-} ]] && command -v xrandr >/dev/null 2>&1 || return 1
    # (xrandr read whole first and awk reads to the end: an awk that quits early under start.sh's pipefail kills a long
    # xrandr with SIGPIPE, and the pipe's code 141 threw the size away)
    local out
    out=$(xrandr --current 2>/dev/null) || return 1
    awk '
        !found && / connected/ { for (i = 1; i <= NF; i++) if ($i ~ /^[0-9]+x[0-9]+\+/) { split($i, a, /[x+]/)
            if ($0 ~ / primary /) { primary = a[1] " " a[2]; found = 1 } else if (!first) first = a[1] " " a[2]; break } }
        END { if (found) print primary; else if (first) print first; exit !(found || first) }' <<<"$out"
}

# local_coop_shape W H COUNT PLAYER: the switches for one game's window (Get-KitLocalShapeEnv over the tile of
# Get-KitLocalRects 'tile': 2 side by side, each the whole height; 3-4 in quarters), as KEY=VALUE lines: HOS_ASPECT,
# HOS_OUTPUT_RES + OUTPUT_SET (system/graphics:output_res, the picture's pixels: a multiple of 8 each way, at most 5120 x
# 2880's), HOS_WINDOW_SIZE (the window at that size). The client is the tile without a title bar and a panel's share
# (80 px: the window manager's frames are not known before phase 2 places the windows). None under 320 x 360.
local_coop_shape() {
    awk -v W="$1" -v H="$2" -v n="$3" -v p="$4" 'BEGIN {
        cols = 2; rows = (n <= 2) ? 1 : 2
        w = int(W / cols); h = int(H / rows) - 80
        if (w < 320 || h < 360) exit
        k = 1.0; if (w * h > 5120 * 2880) k = sqrt(5120 * 2880 / (w * h))
        ow = int(w * k / 8) * 8; oh = int(h * k / 8) * 8
        print "HOS_ASPECT=" w ":" h
        if (ow >= 320 && oh >= 360) { print "HOS_OUTPUT_RES=" ow "x" oh; print "OUTPUT_SET=system/graphics:output_res=" ow "x" oh }
        print "HOS_WINDOW_SIZE=" w "x" h
    }'
}

# local_coop_set_add LIST ENTRY: a comma list of mod:key=value run values with ENTRY in it (its mod:key's other entry goes).
local_coop_set_add() {
    local out=() e key=${2%%=*}
    local IFS=,
    for e in $1; do
        e=${e# }
        [[ -n $e && ${e%%=*} != "$key" ]] && out+=("$e")
    done
    out+=("$2")
    printf '%s\n' "${out[*]}"
}

# --- the games --------------------------------------------------------------------------------------------------------
# The game process a builder (play) started: the builder itself once it became the game, else its child, whose
# program is longshot-game. Never the builder's shader preparation, a short longshot-game child too that ends at a
# profile's first start (its first argument --prepare-shaders; from Longshot v4.2.0 its program is prepare/longshot-game):
# taken for game 1, its end read as "game 1 closed at its start". The same rule as the Windows kit's
# Test-KitV4GameProgram and local_place.py game_pid. Prints its pid; fails when there is none (yet).
local_coop_game_pid() {
    local proc=${KIT_LOCAL_PROC:-/proc} d pid exe st ppid a1
    for d in "$proc"/[0-9]*; do
        pid=${d##*/}
        exe=$(readlink -- "$d/exe" 2>/dev/null) || continue
        [[ ${exe##*/} == longshot-game* ]] || continue
        [[ ${exe%/*} == */prepare ]] && continue
        a1=
        { IFS= read -r -d '' _ && IFS= read -r -d '' a1; } 2>/dev/null <"$d/cmdline" || true
        [[ $a1 == --prepare-shaders ]] && continue
        if [[ $pid != "$1" ]]; then
            st=$(cat -- "$d/stat" 2>/dev/null) || continue
            st=${st##*) }
            read -r _ ppid _ <<<"$st"
            [[ $ppid == "$1" ]] || continue
        fi
        printf '%s\n' "$pid"
        return 0
    done
    return 1
}

# Whether builder BUILDER's shader preparation (local_coop_game_pid's rule) runs: minutes on some cards before the game
# starts, not counted in KIT_LOCAL_WAIT (Get-KitV4GameProcess the same). An ended one (no exe link) does not.
local_coop_preparing() {
    local proc=${KIT_LOCAL_PROC:-/proc} d exe st ppid a1
    for d in "$proc"/[0-9]*; do
        exe=$(readlink -- "$d/exe" 2>/dev/null) || continue
        [[ ${exe##*/} == longshot-game* ]] || continue
        a1=
        { IFS= read -r -d '' _ && IFS= read -r -d '' a1; } 2>/dev/null <"$d/cmdline" || true
        [[ ${exe%/*} == */prepare || $a1 == --prepare-shaders ]] || continue
        st=$(cat -- "$d/stat" 2>/dev/null) || continue
        st=${st##*) }
        read -r _ ppid _ <<<"$st"
        [[ $ppid == "$1" ]] && return 0
    done
    return 1
}

# Row 508: game 1 (the host, builder BUILDER) is up for the others to join: its game shows within KIT_LOCAL_WAIT s and
# still runs KIT_LOCAL_SETTLE s later (a game that dies at its start does so within seconds).
local_coop_wait_host() {
    local b=$1 g= t=0 wait=${KIT_LOCAL_WAIT:-120} settle=${KIT_LOCAL_SETTLE:-10}
    while ((t < wait)); do
        g=$(local_coop_game_pid "$b") && break
        kill -0 "$b" 2>/dev/null || return 1
        sleep 1
        local_coop_preparing "$b" || t=$((t + 1))
    done
    [[ -n $g ]] || return 1
    for ((t = 0; t < settle; t++)); do
        sleep 1
        kill -0 "$g" 2>/dev/null || return 1
    done
    kill -0 "$g" 2>/dev/null
}

# local_coop_launch PLAYER PROFILE LOG PORT PASSWORD FPS SHAPE-LINES [PLACED]: starts one game in the background (its
# builder's pid in LOCAL_COOP_PID). Each game: Squadala's program, play --profile <its profile> with the run values as
# --set (play --set replaces LONGSHOT_SET: the list's entries go in too), its output into LOG. The same list is
# LONGSHOT_KEEP, with LONGSHOT_KEEP_BASE from the profile's settings.toml (kit-paths.ps1 Start-KitV4Play, patch-v4 0032,
# fix-v4-restart-runset): the builder drops LONGSHOT_SET when Longshot restarts the game itself, the kept entries
# bring the seat back with its window size, camera and cap (a change the player saves in the game wins). PLACED=1: the
# window is placed by local_place.py, which X does (SDL_VIDEODRIVER=x11: an X11 session or XWayland; on Wayland a
# client has no place of its own). Placed, or on X: HOS_COOP_WINDOW_STATE=<profile>/squadala/window-now.txt (window
# memory, patch-v4 0065: the game writes its window's place there; never on a solo start). Games 2..N have no voice chat (LICHII_COOP_VOICE=off: one PC, one microphone,
# design-voice-linux phase 2: voice is game 1's) and no music (LICHII_COOP_MUSIC=off: one track, played once, by game 1;
# their sound effects play: design-local-coop-music-0144; local_music = all in coop-options.ini: every game's music,
# LOCAL_COOP_MUSIC, local_coop_music).
local_coop_launch() {
    local p=$1 prof=$2 log=$3 port=$4 pw=$5 fps=$6 shape=$7 placed=${8-} list l k title
    local -a args=(play --profile "$prof")
    list=$(local_coop_set_add "$LOCAL_COOP_BASE_SET" "$LOCAL_COOP_SKIP_TITLE_OFF")
    l=$(sed -n 's/^OUTPUT_SET=//p' <<<"$shape")
    [[ -n $l ]] && list=$(local_coop_set_add "$list" "$l")
    list=$(local_coop_set_add "$list" 'system/graphics:fullscreen=0')
    if ((p > 1)); then
        list=$(local_coop_set_add "$list" 'system/controls:mouse_camera=2')   # (2 = Off: the keyboard and mouse are game 1's)
        ((fps == 30)) && list=$(local_coop_set_add "$list" 'system/graphics:frame_rate_cap=-1')
        ((fps == 60)) && list=$(local_coop_set_add "$list" 'system/graphics:frame_rate_cap=0')
    fi
    local IFS=,
    for l in $list; do [[ -n $l ]] && args+=(--set "$l"); done
    unset IFS
    local base=
    [[ -n ${LOCAL_COOP_PY-} && -f $LOCAL_COOP_PLACE ]] &&
        base=$("$LOCAL_COOP_PY" -I -B "$LOCAL_COOP_PLACE" keep-base --settings "$prof/settings/settings.toml" --entries "$list" 2>/dev/null)
    args+=(--output user)
    [[ -f $log ]] && mv -f -- "$log" "${log%.log}.1.log" 2>/dev/null
    title="$LOCAL_COOP_TITLE - player $p"
    (
        for k in "${LOCAL_COOP_RUN_KEYS[@]}"; do unset "$k"; done
        while IFS='=' read -r k l; do
            case $k in HOS_ASPECT | HOS_OUTPUT_RES | HOS_WINDOW_SIZE) export "$k=$l" ;; esac
        done <<<"$shape"
        export HOS_WINDOW_TITLE=$title LONGSHOT_CACHE=$SQUADALA_CACHE LONGSHOT_KEEP=$list LONGSHOT_KEEP_BASE=$base
        [[ $placed == 1 ]] && export SDL_VIDEODRIVER=x11
        [[ $placed == 1 || -n ${x11-} ]] && export HOS_COOP_WINDOW_STATE=$prof/squadala/window-now.txt
        ((p > 1)) && export LICHII_COOP_VOICE=off
        ((p > 1)) && [[ ${LOCAL_COOP_MUSIC-one} != all ]] && export LICHII_COOP_MUSIC=off   # (music: game 1's alone, patch-v4 0064)
        if ((p == 1)); then
            export OOT_COOP_LOCAL_HOST="$port:$pw" LICHII_COOP_PAD=1 LICHII_COOP_KEYBOARD=focus HOS_FULLSCREEN=0
            ((fps > 0)) && export HOS_FPS_MAX=$fps
            [[ -n $LOCAL_COOP_P1_COLOR ]] && export LICHII_COOP_COLOR=$LOCAL_COOP_P1_COLOR
        fi
        cd -- "${SQUADALA_PROGRAM%/*}" || exit 1
        kit_game_preload   # (Steam's overlay back for the game alone: lib.sh kit_helper_env)
        exec "$SQUADALA_PROGRAM" "${args[@]}" </dev/null >"$log" 2>&1 9>&-
    ) &
    LOCAL_COOP_PID=$!
}

# local_coop_plan_seats N: phase 2's monitors and the setup's layout for N parts of the screen (local_place.py plan; exit
# 3 = no X to ask: as phase 1, its line says why), into the CALLER's shapes[p], placed[p], x11 and pcode (local_coop_start
# and local_coop_add, each with its own; py, planf and framef are theirs too). Window memory: the CALLER's own[p] = the
# profile of each seat about to start (its window-now.txt folded, its own place looked up; none: a seat that runs).
local_coop_plan_seats() {
    local n=$1 line p screen profs=
    for ((p = 1; p <= n; p++)); do profs+=${own[p]-}$'\n'; done
    if [[ -f $LOCAL_COOP_PLACE ]]; then
        pcode=
        while IFS= read -r line; do
            case $line in
                say:*) local_coop_log "${line#say:}" ;;
                log:*) local_coop_keep "${line#log:}" ;;
                env:*) line=${line#env:}; p=${line%%:*}; shapes[p]+="${line#*:}"$'\n' ;;
                place:*) placed[${line#place:}]=1 ;;
                x11) x11=1 ;;
                code:*) pcode=${line#code:} ;;
            esac
        done < <("$py" -I -B "$LOCAL_COOP_PLACE" plan --data "$DATA" --players "$n" --frame "$framef" --out "$planf" \
            --profiles "$profs" 2>&1; echo "code:$?")
    else
        local_coop_log 'Local co-op: scripts/local_place.py is not in this kit: the windows are where your desktop puts them.'
    fi
    if [[ $pcode != 0 ]]; then
        shapes=() placed=() x11=
        screen=$(local_coop_screen) || screen=
        if [[ -n $screen ]]; then
            local_coop_log "Local co-op: screen ${screen/ /x}: each window opens at its part of it; your desktop places them (move them where you want)."
            for ((p = 1; p <= n; p++)); do shapes[p]=$(local_coop_shape ${screen% *} ${screen#* } "$n" "$p"); done
        elif [[ $pcode != 3 ]]; then   # (3: local_place.py said why)
            local_coop_log 'Local co-op: the screen size is not known (no xrandr): each game opens at its own size; your desktop places the windows.'
        fi
    elif [[ -n $x11 ]]; then
        local_coop_log 'Local co-op: each window goes to its place once it shows (asked and got: data/logs/local-coop.log).'
    fi
}
# local_coop_placer PLAYER BUILDER PROFILE: seat PLAYER's placer, beside its builder until it ends (Longshot's own restart
# too: at the place its window-now.txt has, window memory).
local_coop_placer() {
    "$py" -I -B "$LOCAL_COOP_PLACE" place --plan "$planf" --player "$1" --pid "$2" --log "$LOGS/local-coop.log" \
        --frame "$framef" --state "$3/squadala/window-now.txt" </dev/null >/dev/null 2>&1 9>&- &
}

# local_coop_start N: the whole start (Start-KitLocalCoopV4). Its exit code: game 1's (any number, 2 too). When it could
# not start local co-op and the solo game should open instead, it says why and sets LOCAL_COOP_SOLO=1 (out of band:
# no exit code of game 1 can be mistaken for it).
local_coop_start() {
    local n=$1 py main dir port pw fps screen p shape code=0 alive t line pcode=3 x11=
    local -a dirs=() logs=() pids=() closed=() shapes=() placed=() own=()
    LOCAL_COOP_SOLO=
    py=$(command -v python3 || true)
    if [[ -z $py ]]; then
        warn 'Local co-op needs Python 3 (python3) on this PC: this start opens one game.'
        LOCAL_COOP_SOLO=1
        return 1
    fi
    LOCAL_COOP_PY=$py
    main=$SQUADALA_PROFILE
    port=$(local_coop_port "$py")
    pw=$(local_coop_hex 12)
    fps=$(local_ini_get "$DATA/coop-options.ini" local_fps 2>/dev/null) || fps=0
    [[ $fps == 30 || $fps == 60 ]] || fps=0
    LOCAL_COOP_MUSIC=$(local_coop_music)
    LOCAL_COOP_BASE_SET=${LONGSHOT_SET-}
    LOCAL_COOP_P1_COLOR=${LICHII_COOP_COLOR-}
    LOCAL_COOP_TITLE=${HOS_WINDOW_TITLE:-Squadala!}
    : >"$LOGS/local-coop.log" 2>/dev/null || true
    # (player 1's name from the setup into game 1's own coop.ini, where the game reads it: Set-KitLocalPlayer1Name)
    if line=$(local_setup_name "${OOT_COOP_LOCAL_NAME_1-}"); then
        mkdir -p -- "$main/squadala" && local_ini_set "$main/squadala/coop.ini" name "$line" spaced ||
            local_coop_log "Local co-op: player 1's name '$line' was not saved in $main/squadala/coop.ini."
    fi
    dirs[1]=$main
    for ((p = 2; p <= n; p++)); do
        dir=$(local_coop_profile_dir "$main" "$p")
        local_coop_profile "$main" "$dir" "$p" "$py" && local_coop_player_files "$dir" "$p" "$port" "$pw" || {
            local_coop_log "Local co-op: player $p's files could not be written in $dir: no game was started."
            return 1
        }
        dirs[p]=$dir
    done
    # (game 1's module counts the session's games from it: the Local co-op page's count; collect-logs)
    dir=$(local_coop_module_home)
    if mkdir -p -- "$dir/local-players" 2>/dev/null; then
        for ((p = 2; p <= n; p++)); do echo "$p=${dirs[p]}"; done >"$dir/local-players/instances.txt"
    else
        local_coop_log "Local co-op: instances.txt not written in $dir/local-players."
    fi
    local_coop_log "Local co-op: $n games on this PC. Game 1 (keyboard and controller 1) hosts; games 2-$n (controllers 2-$n) join it." \
        '  In each game, load your save or press Continue as usual. Closing game 1 ends the session.'
    # (phase 2: the monitors and the setup's layout; no X: phase 1's sizes)
    local planf=$LOGS/local-place-plan.json framef=$LOGS/local-place-frame.txt
    for ((p = 1; p <= n; p++)); do own[p]=${dirs[p]}; done   # (window memory: every seat starts now)
    local_coop_plan_seats "$n"
    for ((p = 1; p <= n; p++)); do
        logs[p]=$LOGS/game-output-player$p.log
        local_coop_launch "$p" "${dirs[p]}" "${logs[p]}" "$port" "$pw" "$fps" "${shapes[p]-}" "${placed[p]-}"
        pids[p]=$LOCAL_COOP_PID
        [[ -n $x11 && ${placed[p]-} == 1 ]] && local_coop_placer "$p" "${pids[p]}" "${dirs[p]}"
        ((p > 1)) && { local_coop_log "Local co-op: game $p started (its log: ${logs[p]})."; continue; }
        local_coop_log "Local co-op: game 1 started; waiting for it before games 2-$n ..."
        if ! local_coop_wait_host "${pids[1]}"; then
            local_coop_log "Local co-op: game 1 did not start, or closed at once. Its log: ${logs[1]}. Run bash start-squadala.sh --logs and send the zip." \
                'Local co-op: no other game was started (they would join game 1, which closed).'
            kill "${pids[1]}" 2>/dev/null
            wait "${pids[1]}" 2>/dev/null
            return 1
        fi
    done
    # (each game's close said once, with its log; the others keep playing)
    alive=$n
    while ((alive > 0)); do
        for ((p = 1; p <= n; p++)); do
            [[ -n ${closed[p]-} ]] && continue
            kill -0 "${pids[p]}" 2>/dev/null && continue
            t=0
            wait "${pids[p]}" 2>/dev/null || t=$?
            closed[p]=1; alive=$((alive - 1))
            ((p == 1)) && code=$t
            if ((p == 1)); then
                local_coop_log "Local co-op: game 1 closed (code $t): the session ended. Its log: ${logs[1]}."
            elif ((t != 0)); then
                local_coop_log "Local co-op: game $p closed (code $t). Its log: ${logs[p]}."
            else
                local_coop_log "Local co-op: game $p closed."
            fi
        done
        ((alive > 0)) && sleep "${KIT_LOCAL_POLL:-1}"
    done
    return "$code"
}

# --- the setup (design-linux-local-coop phase 3: start-squadala-local-coop.sh, the "Squadala Local Co-op" menu entry) --
# The questions of the Windows kit's setup window (scripts/local-setup.ps1): how many players, the layout, each
# player's monitor, name and tunic colour, and Save as (a named setup); each filled with the last setup, Enter = start.
# The answers go in the SAME coop-options.ini keys as Windows' Save-KitLocalSetup / Save-KitLocalPreset
# (local-coop.ps1: local_players, local_layout, local_monitors, local_share, local_fit, local_full, color,
# local_preset_1..3), so one kit folder means the same on both. Looks are this start's, as on Windows: player 1's
# colour is the kit's color (and LICHII_COOP_COLOR), player 1's name goes into game 1's coop.ini (local_coop_start),
# players 2-4's name and colour into their own files (local_coop_player_files) from OOT_COOP_LOCAL_NAME_N /
# OOT_COOP_LOCAL_COLOR_N. Asked in the terminal; without one by kdialog, else zenity; else the saved setup as it is.
# An answer is only ever data: never run, never eval'd (start-squadala-local-coop.sh takes known KEY=VALUE lines only).
# Knobs (tests): KIT_LOCAL_ASK (term, kdialog, zenity or none instead of looking), KIT_LOCAL_ASK_SECONDS (the first
# question's wait, 15).
LOCAL_COOP_COLORS=(red orange yellow green cyan blue purple pink white black brown gray)   # (local-setup.ps1's list)
LOCAL_COOP_LAYOUTS=(auto monitors side stacked quarters tile free)   # (local-coop.ps1 KitLocalLayoutWords, its order)
LOCAL_COOP_PRESET_MAX=3   # (KitLocalPresetMax)

local_setup_is() {   # WORD LIST...: WORD is one of them
    local w=$1 x
    shift
    for x in "$@"; do [[ $x == "$w" ]] && return 0; done
    return 1
}
local_setup_layout_words() {   # (KitLocalLayoutWords)
    case $1 in
        auto) echo 'Auto: own monitor each if there are enough, else shared' ;;
        monitors) echo 'One monitor each (full screen or window per player)' ;;
        side) echo 'Side by side (one monitor)' ;;
        stacked) echo 'Top and bottom (one monitor)' ;;
        quarters) echo 'Quarters (one monitor)' ;;
        tile) echo 'Shared monitor (as before)' ;;
        free) echo 'Free: windows as the game opens them' ;;
        *) echo "$1" ;;
    esac
}
local_setup_layout_short() {   # (KitLocalLayoutShort)
    case $1 in
        monitors) echo 'own monitor each' ;; side) echo 'side by side' ;; stacked) echo 'top and bottom' ;;
        tile) echo 'shared monitor' ;; free) echo 'free windows' ;; *) echo "$1" ;;
    esac
}
local_setup_summary() { echo "$LS_PLAYERS players, $(local_setup_layout_short "$LS_LAYOUT")"; }   # (Get-KitLocalSetupSummary)

# A name the game takes (coop-ini.ps1 Test-CoopName): 1 to 16 letters, no control characters, outer spaces cut;
# fails for any other.
local_setup_name() {
    local n=$1
    n=${n#"${n%%[![:space:]]*}"}
    n=${n%"${n##*[![:space:]]}"}
    [[ -n $n && ${#n} -le 16 && $n != *[[:cntrl:]]* ]] || return 1
    printf '%s\n' "$n"
}
# A setup's name as kept (Get-KitLocalPresetName): letters, digits, space, - _ . only, at most 20; '' = none.
local_setup_preset_name() {
    local n
    n=$(printf '%s' "$1" | sed -E 's/[^[:alnum:] _.-]//g; s/[[:space:]]+/ /g; s/^ //; s/ $//')
    n=${n:0:20}
    printf '%s\n' "${n% }"
}
# local_setup_list TEXT: TEXT's comma list into LS_LIST (each trimmed), trailing empty ones dropped.
local_setup_list() {
    local IFS=, x
    LS_LIST=()
    for x in $1; do
        x=${x#"${x%%[![:space:]]*}"}
        LS_LIST+=("${x%"${x##*[![:space:]]}"}")
    done
    while ((${#LS_LIST[@]})) && [[ -z ${LS_LIST[-1]} ]]; do unset 'LS_LIST[-1]'; done
}
local_setup_join() {   # N VALUES...: the first N joined by commas, trailing empty ones dropped
    local n=$1 out=() i
    shift
    for ((i = 1; i <= n && i <= $#; i++)); do out+=("${!i}"); done
    while ((${#out[@]})) && [[ -z ${out[-1]} ]]; do unset 'out[-1]'; done
    local IFS=,
    printf '%s\n' "${out[*]}"
}

# local_setup_load DATA PROFILE: the last setup (Get-KitLocalSetupStart) into LS_*: LS_PLAYERS (2-4, else 2),
# LS_LAYOUT (auto when none), LS_MONS[1..4] (local_monitors), LS_FULL[1..4], LS_SHARE, LS_FIT, and each player's
# own name and colour now (LS_NAME, LS_COLOR: player 1's from game 1's coop.ini and the kit's color, 2-4 from their
# profiles). LS_NEWNAME / LS_NEWCOLOR: this start's answers ('' = keep).
local_setup_load() {
    local ini=$1/coop-options.ini v p d i
    LS_INI=$ini LS_PROFILE=$2
    v=$(local_ini_get "$ini" local_players 2>/dev/null) || v=
    [[ $v == [234] ]] || v=2
    LS_PLAYERS=$v
    v=$(local_ini_get "$ini" local_layout 2>/dev/null) || v=
    v=${v,,}
    local_setup_is "$v" "${LOCAL_COOP_LAYOUTS[@]}" || v=auto
    LS_LAYOUT=$v
    v=$(local_ini_get "$ini" local_share 2>/dev/null) || v=
    v=${v,,}
    [[ $v == side || $v == stacked || $v == quarters ]] || v=side
    LS_SHARE=$v
    v=$(local_ini_get "$ini" local_fit 2>/dev/null) || v=
    v=${v,,}
    [[ $v == fill || $v == 16:9 ]] || v=fill
    LS_FIT=$v
    LS_MONS=() LS_FULL=() LS_NAME=() LS_COLOR=() LS_NEWNAME=() LS_NEWCOLOR=()
    local_setup_list "$(local_ini_get "$ini" local_monitors 2>/dev/null)"
    for ((i = 0; i < ${#LS_LIST[@]} && i < 4; i++)); do LS_MONS[i + 1]=${LS_LIST[i]}; done
    local_setup_list "$(local_ini_get "$ini" local_full 2>/dev/null)"
    for ((i = 0; i < ${#LS_LIST[@]} && i < 4; i++)); do LS_FULL[i + 1]=${LS_LIST[i],,}; done
    for ((p = 1; p <= 4; p++)); do
        d=$(local_coop_profile_dir "$2" "$p")
        LS_NAME[p]=$(local_ini_get "$d/squadala/coop.ini" name 2>/dev/null) || LS_NAME[p]=
        if ((p == 1)); then
            LS_COLOR[p]=$(local_ini_get "$ini" color 2>/dev/null) || LS_COLOR[p]=
        else
            LS_COLOR[p]=$(local_ini_get "$d/squadala/coop-player.ini" color 2>/dev/null) || LS_COLOR[p]=
        fi
        LS_NEWNAME[p]='' LS_NEWCOLOR[p]=''
    done
}

# The setup as a local_preset line (ConvertTo-KitLocalPresetLine): Name | players=N | split=off | layout=L |
# monitors=a,b | share=S | fit=F | full=f (looks are not part of a setup: each player keeps their own).
local_setup_preset_line() {
    printf '%s | players=%s | split=off | layout=%s | monitors=%s | share=%s | fit=%s | full=%s\n' "$1" "$LS_PLAYERS" \
        "$LS_LAYOUT" "$(local_setup_join "$LS_PLAYERS" "${LS_MONS[1]-}" "${LS_MONS[2]-}" "${LS_MONS[3]-}" "${LS_MONS[4]-}")" \
        "$LS_SHARE" "$LS_FIT" "$(local_setup_join "$LS_PLAYERS" "${LS_FULL[1]-}" "${LS_FULL[2]-}" "${LS_FULL[3]-}" "${LS_FULL[4]-}")"
}
# The kit's named setups (Get-KitLocalPresets), one "SLOT<TAB>NAME<TAB>LINE" each; a line that is not a setup (no
# name, players not 2-4, a layout this kit does not have) is left out (ConvertFrom-KitLocalPresetLine).
local_setup_presets() {
    local i line name players layout
    for ((i = 1; i <= LOCAL_COOP_PRESET_MAX; i++)); do
        line=$(local_ini_get "$LS_INI" "local_preset_$i" 2>/dev/null) || continue
        name=${line%%|*}
        name=${name#"${name%%[![:space:]]*}"}
        name=${name%"${name##*[![:space:]]}"}
        [[ -n $name && $(local_setup_preset_name "$name") == "$name" ]] || continue
        players=$(local_setup_preset_get "$line" players)
        layout=$(local_setup_preset_get "$line" layout)
        [[ $players == [234] ]] && local_setup_is "${layout,,}" "${LOCAL_COOP_LAYOUTS[@]}" || continue
        printf '%s\t%s\t%s\n' "$i" "$name" "$line"
    done
}
local_setup_preset_get() {   # LINE KEY: the key's value in a preset line ('' none)
    local part k
    local IFS='|'
    for part in $1; do
        k=${part%%=*}
        k=${k//[[:space:]]/}
        [[ $part == *=* && ${k,,} == "$2" ]] || continue
        part=${part#*=}
        part=${part#"${part%%[![:space:]]*}"}
        printf '%s\n' "${part%"${part##*[![:space:]]}"}"
        return 0
    done
}
local_setup_use_preset() {   # LINE: its setup into LS_* (the looks stay as they are)
    local v i
    LS_PLAYERS=$(local_setup_preset_get "$1" players)
    v=$(local_setup_preset_get "$1" layout)
    LS_LAYOUT=${v,,}
    v=$(local_setup_preset_get "$1" share)
    v=${v,,}
    [[ $v == side || $v == stacked || $v == quarters ]] || v=side
    LS_SHARE=$v
    v=$(local_setup_preset_get "$1" fit)
    v=${v,,}
    [[ $v == fill || $v == 16:9 ]] || v=fill
    LS_FIT=$v
    LS_MONS=() LS_FULL=()
    local_setup_list "$(local_setup_preset_get "$1" monitors)"
    for ((i = 0; i < ${#LS_LIST[@]} && i < 4; i++)); do LS_MONS[i + 1]=${LS_LIST[i]}; done
    local_setup_list "$(local_setup_preset_get "$1" full)"
    for ((i = 0; i < ${#LS_LIST[@]} && i < 4; i++)); do
        v=${LS_LIST[i],,}
        [[ $v == full || $v == window ]] || v=
        LS_FULL[i + 1]=$v
    done
}
# Save as (Save-KitLocalPreset): the setup kept as NAME: the same name (any case) is replaced, else the first free
# slot; all 3 taken: nothing written. Fails with LS_WHY.
local_setup_save_preset() {
    local n slot= i name
    n=$(local_setup_preset_name "$1")
    LS_WHY=
    [[ -n $n ]] || { LS_WHY='Type a name for this setup first (letters, digits, spaces).'; return 1; }
    local -A have=()
    while IFS=$'\t' read -r i name _; do
        have[$i]=1
        [[ ${name,,} == "${n,,}" ]] && slot=$i
    done < <(local_setup_presets)
    if [[ -z $slot ]]; then
        for ((i = 1; i <= LOCAL_COOP_PRESET_MAX; i++)); do [[ -n ${have[$i]-} ]] || { slot=$i; break; }; done
    fi
    [[ -n $slot ]] || { LS_WHY="$LOCAL_COOP_PRESET_MAX setups are saved already: save as one of their names to replace it."; return 1; }
    local_ini_set "$LS_INI" "local_preset_$slot" "$(local_setup_preset_line "$n")" spaced ||
        { LS_WHY="$LS_INI could not be written."; return 1; }
    LS_SAVED=$n
}
# Start (Save-KitLocalSetup): every key into the kit's coop-options.ini; player 1's colour as the kit's color.
local_setup_save() {
    local k v
    for k in players layout monitors share fit full; do
        case $k in
            players) v=$LS_PLAYERS ;;
            layout) v=$LS_LAYOUT ;;
            monitors) v=$(local_setup_join 4 "${LS_MONS[1]-}" "${LS_MONS[2]-}" "${LS_MONS[3]-}" "${LS_MONS[4]-}") ;;
            share) v=$LS_SHARE ;;
            fit) v=$LS_FIT ;;
            full) v=$(local_setup_join 4 "${LS_FULL[1]-}" "${LS_FULL[2]-}" "${LS_FULL[3]-}" "${LS_FULL[4]-}") ;;
        esac
        local_ini_set "$LS_INI" "local_$k" "$v" spaced || return 1
    done
    if [[ -n ${LS_NEWCOLOR[1]-} ]]; then local_ini_set "$LS_INI" color "${LS_NEWCOLOR[1]}" spaced || return 1; fi
}
# This start's answers for start-squadala-local-coop.sh, one KEY=VALUE a line (it takes only these keys).
local_setup_emit() {
    local p
    printf 'OOT_COOP_LOCAL_PLAYERS=%s\n' "$LS_PLAYERS"
    for ((p = 1; p <= 4 && p <= LS_PLAYERS; p++)); do
        [[ -n ${LS_NEWNAME[p]-} ]] && printf 'OOT_COOP_LOCAL_NAME_%d=%s\n' "$p" "${LS_NEWNAME[p]}"
        if [[ -n ${LS_NEWCOLOR[p]-} ]]; then
            if ((p == 1)); then printf 'LICHII_COOP_COLOR=%s\n' "${LS_NEWCOLOR[p]}"
            else printf 'OOT_COOP_LOCAL_COLOR_%d=%s\n' "$p" "${LS_NEWCOLOR[p]}"; fi
        fi
    done
    return 0
}
# The monitors local_place.py sees (LS_MON_NAME[i], LS_MON_LABEL[i], i = 1..): none without X or Python.
local_setup_monitors() {
    local py k i name size prim
    LS_MON_NAME=() LS_MON_LABEL=()
    py=$(command -v python3) || return 0
    [[ -f $LOCAL_COOP_PLACE ]] || return 0
    while IFS=$'\t' read -r k i name size prim; do
        [[ $k == mon && $i =~ ^[0-9]+$ ]] || continue
        LS_MON_NAME[i]=$name
        LS_MON_LABEL[i]="$name $size$([[ $prim == 1 ]] && echo ', main')"
    done < <("$py" -I -B "$LOCAL_COOP_PLACE" monitors 2>/dev/null)
    return 0
}
local_setup_own_monitors() { [[ $LS_LAYOUT == monitors || $LS_LAYOUT == auto ]] && ((${#LS_MON_NAME[@]} >= 2)); }
local_setup_name_answer() {   # PLAYER ANSWER: a new name (said when the game would not take it)
    local v
    [[ -n $2 ]] || return 0
    if v=$(local_setup_name "$2"); then
        [[ $v == "${LS_NAME[$1]:-Player $1}" ]] || LS_NEWNAME[$1]=$v   # (the name shown as it is: kept)
    else
        local_setup_say "Player $1's name is kept: a name is 1 to 16 letters."
    fi
    return 0
}
local_setup_color_answer() {   # PLAYER ANSWER: a word or a number of LOCAL_COOP_COLORS
    local v=${2,,}
    [[ -n $v && $v != '(keep)' ]] || return 0
    [[ $v =~ ^[0-9]+$ ]] && ((v >= 1 && v <= ${#LOCAL_COOP_COLORS[@]})) && v=${LOCAL_COOP_COLORS[v - 1]}
    if local_setup_is "$v" "${LOCAL_COOP_COLORS[@]}"; then LS_NEWCOLOR[$1]=$v
    else local_setup_say "Player $1's tunic is kept: $2 is not one of the colours."; fi
    return 0
}
local_setup_say() { printf '%s\n' "$@" >&2; }
local_setup_read() {   # PROMPT [SECONDS]: one answer into LS_A ('' for Enter, the end of the input or no answer in time)
    printf '%s ' "$1" >&2
    LS_A=
    if [[ -n ${2-} ]]; then IFS= read -r -t "$2" LS_A || LS_A=; else IFS= read -r LS_A || LS_A=; fi
    LS_A=${LS_A%$'\r'}
}

# In the terminal: the last setup, Enter = start with it, c = change it, 1-3 = a saved setup (then the same question).
local_setup_ask_term() {
    local i name line nums
    while :; do
        local_setup_say '' "Local co-op: $(local_setup_summary)."
        nums=
        while IFS=$'\t' read -r i name line; do
            local_setup_say "  $i: saved setup '$name'"
            nums+=$i
        done < <(local_setup_presets)
        local_setup_read "Enter: start. c: change the setup.${nums:+ Or the number of a saved setup.}" "${KIT_LOCAL_ASK_SECONDS:-15}"
        case $LS_A in
            '') return 0 ;;
            c | C) local_setup_change_term; return 0 ;;
            [1-9])
                line=$(local_setup_presets | awk -F '\t' -v s="$LS_A" '$1 == s { print $3 }')
                if [[ -n $line ]]; then local_setup_use_preset "$line"; local_setup_say 'Setup loaded.'
                else local_setup_say "No saved setup $LS_A."; fi ;;
            *) local_setup_say "Press Enter, c or a saved setup's number." ;;
        esac
    done
}
local_setup_change_term() {
    local i p v
    local_setup_read "How many players? 2, 3 or 4 [$LS_PLAYERS]:"
    [[ $LS_A == [234] ]] && LS_PLAYERS=$LS_A
    for ((i = 0; i < ${#LOCAL_COOP_LAYOUTS[@]}; i++)); do
        local_setup_say "  $((i + 1)): $(local_setup_layout_words "${LOCAL_COOP_LAYOUTS[i]}")"
    done
    local_setup_read "Layout [$(local_setup_layout_short "$LS_LAYOUT")]:"
    v=${LS_A,,}
    [[ $v =~ ^[1-7]$ ]] && v=${LOCAL_COOP_LAYOUTS[v - 1]}
    local_setup_is "$v" "${LOCAL_COOP_LAYOUTS[@]}" && LS_LAYOUT=$v
    local_setup_monitors
    if local_setup_own_monitors; then
        for i in "${!LS_MON_NAME[@]}"; do local_setup_say "  $i: ${LS_MON_LABEL[i]}"; done
        for ((p = 1; p <= LS_PLAYERS; p++)); do
            local_setup_read "Player $p's monitor (a number; 0: auto) [${LS_MONS[p]:-auto}]:"
            if [[ $LS_A == 0 ]]; then LS_MONS[p]=
            elif [[ $LS_A =~ ^[0-9]+$ && -n ${LS_MON_NAME[LS_A]-} ]]; then LS_MONS[p]=${LS_MON_NAME[LS_A]}; fi
        done
    fi
    local_setup_say "Tunic colours: ${LOCAL_COOP_COLORS[*]}"
    for ((p = 1; p <= LS_PLAYERS; p++)); do
        local_setup_read "Player $p's name [${LS_NAME[p]:-Player $p}]:"
        local_setup_name_answer "$p" "$LS_A"
        local_setup_read "Player $p's tunic colour [${LS_COLOR[p]:-as now}]:"
        local_setup_color_answer "$p" "$LS_A"
    done
    local_setup_read 'Save this setup as (a name; Enter: not saved):'
    if [[ -n $LS_A ]]; then
        if local_setup_save_preset "$LS_A"; then local_setup_say "Saved as '$LS_SAVED'."; else local_setup_say "$LS_WHY"; fi
    fi
    return 0
}

local_setup_kd() { kdialog --title 'Squadala Local Co-op' "$@" 2>/dev/null; }
# kdialog (KDE, the Steam Deck's Desktop Mode): a menu (start, change, a saved setup), then one small dialog per answer.
# Cancel on the menu: one game (Windows' Start alone).
local_setup_ask_kdialog() {
    local a i name line
    local -a items
    while :; do
        items=(start "Start: $(local_setup_summary)" change 'Change the setup')
        while IFS=$'\t' read -r i name line; do items+=("preset$i" "Saved setup: $name"); done < <(local_setup_presets)
        a=$(local_setup_kd --menu 'Squadala local co-op' "${items[@]}") || { LS_PLAYERS=1; return 0; }
        case $a in
            change) local_setup_change_kdialog; return 0 ;;
            preset[1-9])
                line=$(local_setup_presets | awk -F '\t' -v s="${a#preset}" '$1 == s { print $3 }')
                [[ -n $line ]] && local_setup_use_preset "$line" ;;
            *) return 0 ;;
        esac
    done
}
local_setup_change_kdialog() {
    local a i p def words=() labels=()
    a=$(local_setup_kd --combobox 'How many players?' 2 3 4 --default "$LS_PLAYERS") && [[ $a == [234] ]] && LS_PLAYERS=$a
    for i in "${LOCAL_COOP_LAYOUTS[@]}"; do words+=("$(local_setup_layout_words "$i")"); done
    if a=$(local_setup_kd --combobox 'Layout' "${words[@]}" --default "$(local_setup_layout_words "$LS_LAYOUT")"); then
        for ((i = 0; i < ${#words[@]}; i++)); do [[ $a == "${words[i]}" ]] && LS_LAYOUT=${LOCAL_COOP_LAYOUTS[i]}; done
    fi
    local_setup_monitors
    if local_setup_own_monitors; then
        for i in "${!LS_MON_NAME[@]}"; do labels+=("${LS_MON_LABEL[i]}"); done
        for ((p = 1; p <= LS_PLAYERS; p++)); do
            def=Auto
            for i in "${!LS_MON_NAME[@]}"; do [[ ${LS_MONS[p]-} == "${LS_MON_NAME[i]}" ]] && def=${LS_MON_LABEL[i]}; done
            a=$(local_setup_kd --combobox "Player $p's monitor" Auto "${labels[@]}" --default "$def") || continue
            [[ $a == Auto ]] && { LS_MONS[p]=; continue; }
            for i in "${!LS_MON_NAME[@]}"; do [[ $a == "${LS_MON_LABEL[i]}" ]] && LS_MONS[p]=${LS_MON_NAME[i]}; done
        done
    fi
    for ((p = 1; p <= LS_PLAYERS; p++)); do
        a=$(local_setup_kd --inputbox "Player $p's name (1 to 16 letters)" "${LS_NAME[p]:-Player $p}") &&
            local_setup_name_answer "$p" "$a"
        a=$(local_setup_kd --combobox "Player $p's tunic colour" '(keep)' "${LOCAL_COOP_COLORS[@]}" --default "${LS_COLOR[p]:-(keep)}") &&
            local_setup_color_answer "$p" "$a"
    done
    if a=$(local_setup_kd --inputbox 'Save this setup as (a name; empty: not saved)' '') && [[ -n $a ]]; then
        local_setup_save_preset "$a" || local_setup_kd --sorry "$LS_WHY"
    fi
    return 0
}
# zenity (GNOME and others): one form; an empty field keeps the last setup; a saved setup picked there comes first,
# the other fields change it.
local_setup_ask_zenity() {
    local out rest i p name line mons=Auto colors k=0 pick
    local -a f=() names=()
    local -a args=(--forms --title='Squadala Local Co-op' --separator=$'\t'
        --text="Local co-op: $(local_setup_summary). An empty field keeps what it is.")
    while IFS=$'\t' read -r i name line; do names+=("$name"); done < <(local_setup_presets)
    colors=$(IFS='|'; echo "${LOCAL_COOP_COLORS[*]}")
    ((${#names[@]})) && args+=(--add-combo='Saved setup' --combo-values="$(IFS='|'; echo "${names[*]}")")
    args+=(--add-combo="Players (now $LS_PLAYERS)" --combo-values='2|3|4')
    args+=(--add-combo="Layout (now $(local_setup_layout_short "$LS_LAYOUT"))" --combo-values="$(IFS='|'; echo "${LOCAL_COOP_LAYOUTS[*]}")")
    local_setup_monitors
    for i in "${!LS_MON_NAME[@]}"; do mons+="|${LS_MON_NAME[i]}"; done
    if ((${#LS_MON_NAME[@]} >= 2)); then
        for ((p = 1; p <= 4; p++)); do args+=(--add-combo="Player $p's monitor (now ${LS_MONS[p]:-auto})" --combo-values="$mons"); done
    fi
    for ((p = 1; p <= 4; p++)); do
        args+=(--add-entry="Player $p's name (now ${LS_NAME[p]:-Player $p})")
        args+=(--add-combo="Player $p's tunic (now ${LS_COLOR[p]:-as now})" --combo-values="$colors")
    done
    args+=(--add-entry='Save this setup as (empty: not saved)')
    out=$(zenity "${args[@]}" 2>/dev/null) || { LS_PLAYERS=1; return 0; }
    rest=${out%$'\n'}   # (split by hand: read would join empty fields, a tab being blank to it)
    while [[ $rest == *$'\t'* ]]; do f+=("${rest%%$'\t'*}"); rest=${rest#*$'\t'}; done
    f+=("$rest")
    if ((${#names[@]})); then
        pick=${f[k]-}
        k=$((k + 1))
        if [[ -n $pick ]]; then
            line=$(local_setup_presets | awk -F '\t' -v n="$pick" '$2 == n { print $3 }')
            [[ -n $line ]] && local_setup_use_preset "$line"
        fi
    fi
    [[ ${f[k]-} == [234] ]] && LS_PLAYERS=${f[k]}
    k=$((k + 1))
    local_setup_is "${f[k]-}" "${LOCAL_COOP_LAYOUTS[@]}" && LS_LAYOUT=${f[k]}
    k=$((k + 1))
    if ((${#LS_MON_NAME[@]} >= 2)); then
        for ((p = 1; p <= 4; p++)); do
            case ${f[k]-} in '') ;; Auto) LS_MONS[p]= ;; *) LS_MONS[p]=${f[k]} ;; esac
            k=$((k + 1))
        done
    fi
    for ((p = 1; p <= 4; p++)); do
        ((p <= LS_PLAYERS)) && local_setup_name_answer "$p" "${f[k]-}"
        k=$((k + 1))
        ((p <= LS_PLAYERS)) && local_setup_color_answer "$p" "${f[k]-}"
        k=$((k + 1))
    done
    if [[ -n ${f[k]-} ]]; then local_setup_save_preset "${f[k]}" || zenity --error --text="$LS_WHY" 2>/dev/null; fi
    return 0
}

# bash local-coop.sh --setup: the questions (the terminal, else kdialog, else zenity, else none: the saved setup), the
# keys saved, this start's answers on stdout (local_setup_emit). Players 1 (a dialog closed): one game, nothing saved.
local_setup_main() {
    local how=${KIT_LOCAL_ASK-}
    local_setup_load "$DATA" "${SQUADALA_PROFILE:-$(squadala_profile_dir)}"
    if [[ -z $how ]]; then
        if [[ -t 0 && -t 2 ]]; then how=term
        elif [[ -n ${DISPLAY-}${WAYLAND_DISPLAY-} ]] && command -v kdialog >/dev/null 2>&1; then how=kdialog
        elif [[ -n ${DISPLAY-}${WAYLAND_DISPLAY-} ]] && command -v zenity >/dev/null 2>&1; then how=zenity
        else how=none; fi
    fi
    case $how in
        term) local_setup_ask_term ;;
        kdialog) local_setup_ask_kdialog ;;
        zenity) local_setup_ask_zenity ;;
    esac
    if ((LS_PLAYERS < 2)); then echo 'OOT_COOP_LOCAL_PLAYERS=1'; return 0; fi
    local_setup_save || local_setup_say "Local co-op: the setup was not saved ($LS_INI could not be written); this start uses it."
    local_setup_emit
}

# --- the game's Start the games / Start missing games (design-linux-local-coop phase 4) ---------------------------------
# Game 1's module (its Local co-op page; hookshot/src/coop_local_start_os.cpp Launch, a process of its own with no
# terminal) runs: bash local-coop.sh --add --exe EXE --players N --port PORT --password PW --host-pid PID --result FILE
# [--restart] [--reshape LIST] [--keep-host] [--place-only]: the twin of Windows' local-coop-start.ps1 /
# Add-KitLocalCoopV4. Game 1 runs and hosts the session on PORT; the games of players 2..N that do not run are started
# into it with the same files as local_coop_start (their profiles, mods, coop.ini, controllers, frame cap), each in its
# part of phase 2's plan of every running seat; the running ones are left as they are. Game 1 is never closed or
# restarted on Linux (it keeps its save, its window and its place: notrefit=1 when -Restart/-Reshape asked for it), and a
# game Longshot restarts by itself is placed again by its own placer, so --place-only has nothing to do. While it works,
# "working=..." lines; at the end the answer (started= running= failed= problem= restart= restarted= lost= notrefit=).
# Its own lines: data/logs/local-coop-start.log.

# local_coop_seat_pid PROFILE: the pid of a game that plays PROFILE now (its builder gives the game its profile in
# LONGSHOT_PROFILE: /proc/*/environ of a longshot program); fails when none does. The same rule as the module's
# RunningPlayers.
local_coop_seat_pid() {
    local proc=${KIT_LOCAL_PROC:-/proc} d exe v
    for d in "$proc"/[0-9]*; do
        exe=$(readlink -- "$d/exe" 2>/dev/null) || continue
        [[ ${exe##*/} == *longshot* ]] || continue
        v=$(tr '\0' '\n' <"$d/environ" 2>/dev/null | sed -n 's/^LONGSHOT_PROFILE=//p') || continue
        v=${v%%$'\n'*}
        v=${v%/}
        [[ -n $v ]] || continue
        if [[ $v == "${1%/}" || ( -d $v && $v -ef $1 ) ]]; then
            printf '%s\n' "${d##*/}"
            return 0
        fi
    done
    return 1
}
local_coop_join() { local IFS=,; printf '%s' "$*"; }   # VALUES...: joined by commas
# local_coop_answer: the launcher's answer into LOCAL_COOP_RESULT (Write-KitLocalWorking's file; the page reads it).
local_coop_answer() {
    [[ -n ${LOCAL_COOP_RESULT-} ]] || return 0
    printf '%s\n' "$@" >"$LOCAL_COOP_RESULT.tmp" 2>/dev/null && mv -f -- "$LOCAL_COOP_RESULT.tmp" "$LOCAL_COOP_RESULT" 2>/dev/null
    return 0
}
local_coop_working() { local_coop_keep "add: $1"; local_coop_answer "working=$1"; }

# Squadala's program, profile and cache for a launcher the game started (start.sh's are not in its environment
# for sure): the environment's, else Squadala's install.json (version_dir + scripts/squadala-builders.json's
# program, cache) and player 1's profile (game 1's LONGSHOT_PROFILE, else Squadala's). Fails when the program is not there.
local_coop_add_paths() {
    local v list prog
    if [[ -z ${SQUADALA_PROGRAM-} || ! -x $SQUADALA_PROGRAM ]]; then
        v=$(squadala_install_get version_dir 2>/dev/null) || v=
        list=$KIT/scripts/squadala-builders.json
        prog=
        [[ -f $list ]] && prog=$(json_flat_get "$(json_flat "$list")" platforms/linux-x64/program 2>/dev/null)
        SQUADALA_PROGRAM=
        [[ -n $v && -n $prog && $prog != */* ]] && SQUADALA_PROGRAM=$v/$prog
    fi
    if [[ -z ${SQUADALA_PROFILE-} ]]; then
        v=${LONGSHOT_PROFILE-}
        v=${v%/}
        [[ -n $v && ${v##*/} == profile ]] || v=$(squadala_profile_dir)
        SQUADALA_PROFILE=$v
    fi
    if [[ -z ${SQUADALA_CACHE-} ]]; then
        SQUADALA_CACHE=$(squadala_install_get cache 2>/dev/null) || SQUADALA_CACHE=
        [[ -n $SQUADALA_CACHE ]] || SQUADALA_CACHE=${LONGSHOT_CACHE-}
    fi
    [[ -n $SQUADALA_PROGRAM && -x $SQUADALA_PROGRAM && -d $SQUADALA_PROFILE ]]
}

# local_coop_add: the --add start (LA_* from the command line). Its exit code: 0 (the answer says what happened).
local_coop_add() {
    local n=$LA_PLAYERS port=$LA_PORT pw=$LA_PASSWORD py main dir p g t fps last problem= pcode=3 x11= v
    local -a running=() started=() failed=() dirs=() shapes=() placed=() logs=() pids=() notrefit=() own=()
    LOCAL_COOP_RESULT=$LA_RESULT
    [[ $n =~ ^[0-9]+$ ]] || n=2
    ((n < 2)) && n=2
    ((n > 4)) && n=4
    local_coop_keep "add: players $n, port $port, game 1 pid ${LA_HOST_PID:-?} (${LA_EXE:-?})${LA_RESTART:+, restart asked}${LA_RESHAPE:+, reshape $LA_RESHAPE}${LA_KEEP_HOST:+, keep-host}"
    if [[ -n ${LA_PLACE_ONLY-} ]]; then   # (no answer file: as Windows' -PlaceOnly)
        local_coop_keep 'add: place only: each window has its own placer (local_place.py place), nothing to do.'
        return 0
    fi
    # (game 1 is never closed or restarted here: it keeps its save and its window)
    [[ -n ${LA_RESTART-} || ,${LA_RESHAPE-}, == *,1,* ]] && notrefit=(1)
    if local_coop_gamescope; then
        problem='Local co-op on one Steam Deck needs Desktop Mode (or a docked screen in Desktop Mode): Game Mode shows one game window at a time.'
    elif ! py=$(command -v python3); then
        problem='Local co-op needs Python 3 (python3) on this PC.'
    elif ! [[ $port =~ ^[0-9]+$ ]] || ((port < 1 || port > 65535)) || [[ -z $pw || $pw == *[[:space:]]* ]]; then
        problem="The game asked with no session (port $port)."
    elif ! local_coop_add_paths; then
        problem="Squadala's program was not found (${SQUADALA_PROGRAM:-install.json has none}). Start Squadala again."
    fi
    if [[ -n $problem ]]; then
        for ((p = 2; p <= n; p++)); do failed+=("$p"); done
        local_coop_log "Local co-op: $problem"
        local_coop_answer "started=" "running=" "failed=$(local_coop_join "${failed[@]}")" "problem=$problem" \
            "restart=" "restarted=" "lost=" "notrefit=$(local_coop_join "${notrefit[@]}")"
        return 0
    fi
    LOCAL_COOP_PY=$py
    main=${SQUADALA_PROFILE%/}
    # (the launcher has game 1's environment: none of its seat's own values go on to the others)
    unset SDL_VIDEODRIVER LICHII_COOP_VOICE LONGSHOT_PROFILE
    LOCAL_COOP_BASE_SET=
    local IFS=,
    for v in ${LONGSHOT_SET-}; do
        [[ -n $v && $v != system/graphics:output_res=* ]] && LOCAL_COOP_BASE_SET+=${LOCAL_COOP_BASE_SET:+,}$v
    done
    unset IFS
    LOCAL_COOP_P1_COLOR=
    v=${HOS_WINDOW_TITLE:-Squadala!}
    LOCAL_COOP_TITLE=${v% - player [0-9]}
    fps=$(local_ini_get "$DATA/coop-options.ini" local_fps 2>/dev/null) || fps=0
    [[ $fps == 30 || $fps == 60 ]] || fps=0
    LOCAL_COOP_MUSIC=$(local_coop_music)
    for ((p = 2; p <= 4; p++)); do
        dirs[p]=$(local_coop_profile_dir "$main" "$p")
        local_coop_seat_pid "${dirs[p]}" >/dev/null && running+=("$p")
    done
    last=$n
    for p in "${running[@]}"; do ((p > last)) && last=$p; done
    local_coop_log "Local co-op: Start from game 1: players 2-$n into its session (port $port); running already: ${running[*]:-none}."
    # (game 1's module counts the session's games from it: every running one too, as Write-KitLocalInstances)
    dir=$(local_coop_module_home)
    if mkdir -p -- "$dir/local-players" 2>/dev/null; then
        for ((p = 2; p <= last; p++)); do echo "$p=${dirs[p]}"; done >"$dir/local-players/instances.txt"
    fi
    # (the plan of every running seat and the new ones; game 1 and the running games stay where they are)
    local planf=$LOGS/local-place-plan.json framef=$LOGS/local-place-frame.txt
    for ((p = 2; p <= n; p++)); do local_setup_is "$p" "${running[@]}" || own[p]=${dirs[p]}; done   # (window memory: the new seats)
    local_coop_plan_seats "$last"
    # (free memory for the games about to start, not the ones that run)
    local memory new=0
    for ((p = 2; p <= n; p++)); do local_setup_is "$p" "${running[@]}" || new=$((new + 1)); done
    memory=$(kit_memory_problem "$new")
    [[ -z $memory ]] || local_coop_log "Local co-op: $memory"
    for ((p = 2; p <= n; p++)); do
        local_setup_is "$p" "${running[@]}" && continue
        local_coop_working "Getting game $p ready..."
        if ! { local_coop_profile "$main" "${dirs[p]}" "$p" "$py" && local_coop_player_files "${dirs[p]}" "$p" "$port" "$pw"; }; then
            failed+=("$p")
            [[ -n $problem ]] || problem="Player $p's files could not be written in ${dirs[p]}."
            local_coop_log "Local co-op: $problem"
            continue
        fi
        local_coop_working "Starting game $p..."
        logs[p]=$LOGS/game-output-player$p.log
        local_coop_launch "$p" "${dirs[p]}" "${logs[p]}" "$port" "$pw" "$fps" "${shapes[p]-}" "${placed[p]-}"
        pids[p]=$LOCAL_COOP_PID
        [[ -n $x11 && ${placed[p]-} == 1 ]] && local_coop_placer "$p" "${pids[p]}" "${dirs[p]}"
        # (its game shows within KIT_LOCAL_WAIT s, as Get-KitV4GameProcess: else it failed, its log named)
        g=
        for ((t = 0; t < ${KIT_LOCAL_WAIT:-120}; t++)); do
            g=$(local_coop_game_pid "${pids[p]}") && break
            g=
            kill -0 "${pids[p]}" 2>/dev/null || break
            sleep 1
            local_coop_preparing "${pids[p]}" && t=$((t - 1))
        done
        if [[ -n $g ]]; then
            started+=("$p")
            local_coop_log "Local co-op: game $p started (its log: ${logs[p]})."
        else
            failed+=("$p")
            [[ -n $problem ]] || problem="Game $p closed at its start. Its log: ${logs[p]}."
            local_coop_log "Local co-op: game $p did not start. Its log: ${logs[p]}."
        fi
    done
    [[ -n $problem ]] || problem=$memory
    local within=()
    for p in "${running[@]}"; do ((p <= n)) && within+=("$p"); done
    local_coop_answer "started=$(local_coop_join "${started[@]}")" "running=$(local_coop_join "${within[@]}")" \
        "failed=$(local_coop_join "${failed[@]}")" "problem=$problem" "restart=" "restarted=" "lost=" \
        "notrefit=$(local_coop_join "${notrefit[@]}")"
    return 0
}

# As a program: bash local-coop.sh --setup (start-squadala-local-coop.sh's questions, phase 3), --add ... (the game's
# Start, phase 4); --help: what it is.
if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    case ${1-} in
        --setup)
            . "$(dirname -- "${BASH_SOURCE[0]}")/lib.sh" || exit 1
            local_setup_main
            exit $? ;;
        --add)
            . "$(dirname -- "${BASH_SOURCE[0]}")/lib.sh" || exit 1
            shift
            LA_EXE= LA_PLAYERS=2 LA_PORT= LA_PASSWORD= LA_HOST_PID= LA_RESULT= LA_RESTART= LA_RESHAPE= LA_KEEP_HOST= LA_PLACE_ONLY=
            while (($#)); do   # (each value as it came: never run)
                case $1 in
                    --exe) LA_EXE=${2-}; shift ;;
                    --players) LA_PLAYERS=${2-}; shift ;;
                    --port) LA_PORT=${2-}; shift ;;
                    --password) LA_PASSWORD=${2-}; shift ;;
                    --host-pid) LA_HOST_PID=${2-}; shift ;;
                    --result) LA_RESULT=${2-}; shift ;;
                    --reshape) LA_RESHAPE=${2-}; shift ;;
                    --restart) LA_RESTART=1 ;;
                    --keep-host) LA_KEEP_HOST=1 ;;
                    --place-only) LA_PLACE_ONLY=1 ;;
                esac
                shift
            done
            mkdir -p -- "$LOGS" 2>/dev/null
            exec >>"$LOGS/local-coop-start.log" 2>&1   # (no terminal: started by the game; collect-logs takes logs/*.log)
            echo "== $(date '+%Y-%m-%d %H:%M:%S') local-coop.sh --add"
            local_coop_add
            exit $? ;;
    esac
    sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'
    exit 0
fi
