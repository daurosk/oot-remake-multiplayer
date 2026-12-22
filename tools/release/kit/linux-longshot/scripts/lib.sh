# Shared by the Linux kit's scripts (sourced, not run). The kit:
#   start-squadala.sh   the one file players start
#   README.txt
#   scripts/            these scripts (players never open it)
#   data/               the server, Longshot's pin and our patches, the co-op module, docs, licences;
#                       and what the first start makes: builder/ (Longshot's builder and its tools),
#                       work/ (the build's work folder, kept for quick rebuilds), game/ (the built
#                       game), logs/, game-files.txt, coop-options.ini (your settings)
# shellcheck shell=bash

KIT=${KIT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}
DATA=$KIT/data
LOGS=$DATA/logs
GAME=$DATA/game
REPO=daurosk/oot-remake-multiplayer

# A terminal to talk to? (Steam's Game Mode and a desktop shortcut start the kit without one.)
kit_tty() { [[ -t 0 && -t 1 ]]; }

say() { printf '%s\n' "$*"; }
step() { printf '\n== %s\n' "$*"; }
warn() { printf 'Note: %s\n' "$*" >&2; }

# --- Helper programs' environment (fix-linux-child-env-steam-0152, row 2098) ---------------------------------------
# Started from Steam (a non-Steam game shortcut, Game Mode) the kit gets Steam's LD_PRELOAD (its 32- and 64-bit overlay:
# each 64-bit helper's ld.so logged "ERROR: ld.so: object '.../steamrt32/gameoverlayrenderer.so' from LD_PRELOAD cannot
# be preloaded (wrong ELF class: ELFCLASS32): ignored."), Steam runtime folders in LD_LIBRARY_PATH (its libssl, libcurl,
# libpython for programs that are not Steam's) and PYTHON* values. kit_helper_env (run below, so by every script that
# sources lib.sh, before any helper): the scripts' python3, curl/wget, tar, zstd, unzip, xdg-open... get none of it.
# Steam's LD_PRELOAD is kept in KIT_GAME_LD_PRELOAD for the game alone (kit_game, kit_game_preload): the overlay and
# Steam Input in the game are wanted. A start outside Steam has none of these: nothing changes. The module's helpers
# get the same rules from hookshot/src/coop_child_env.h (the same Steam folder words).
kit_steam_runtime_dir() {   # DIR: a folder of Steam's runtime or client
    case $1 in *steamrt* | *steam-runtime* | *ubuntu12_32* | *ubuntu12_64* | *pressure-vessel* | */.steam/* | */Steam/*) return 0 ;; esac
    return 1
}
kit_helper_env() {
    if [[ -n ${LD_PRELOAD+x} ]]; then
        [[ -n ${KIT_GAME_LD_PRELOAD+x} ]] || export KIT_GAME_LD_PRELOAD=$LD_PRELOAD
        unset LD_PRELOAD
    fi
    if [[ -n ${LD_LIBRARY_PATH+x} ]]; then
        local d kept='' parts=()
        IFS=: read -r -a parts <<<"$LD_LIBRARY_PATH" || true
        for d in ${parts[@]+"${parts[@]}"}; do
            [[ -z $d ]] || kit_steam_runtime_dir "$d" || kept+=${kept:+:}$d
        done
        if [[ -n $kept ]]; then export LD_LIBRARY_PATH=$kept; else unset LD_LIBRARY_PATH; fi
    fi
    local v
    for v in $(compgen -v PYTHON); do unset "$v"; done
    return 0
}
# kit_game COMMAND...: runs the game with Steam's LD_PRELOAD back (none kept: as it is). kit_game_preload: the same in a
# subshell that execs the game (local co-op's games).
kit_game() {
    if [[ -n ${KIT_GAME_LD_PRELOAD-} ]]; then LD_PRELOAD=$KIT_GAME_LD_PRELOAD "$@"; else "$@"; fi
}
kit_game_preload() {
    if [[ -n ${KIT_GAME_LD_PRELOAD-} ]]; then export LD_PRELOAD=$KIT_GAME_LD_PRELOAD; fi
    return 0
}
kit_helper_env

# --- Free memory --------------------------------------------------------------------------------
# What one game takes (docs/play-lan.md: "Each copy takes about 10 GB of RAM"; start-checks.ps1 on Windows).
KIT_GAME_GB=10
# Nothing, or one line: less free now (RAM + swap) than N games need. Never fails. KIT_MEMINFO: tests.
kit_memory_problem() {   # N
    local n=$1 free games
    free=$(awk '$1 == "MemAvailable:" { a = $2 } $1 == "SwapFree:" { s = $2 } END { if (a == "") exit 1; printf "%d", int((a + s) / 1048576) }' \
        "${KIT_MEMINFO:-/proc/meminfo}" 2>/dev/null) || return 0
    ((n >= 1 && free < n * KIT_GAME_GB)) || return 0
    games="$n games"
    ((n > 1)) || games='1 game'
    say "Not enough free memory for $games (about $((n * KIT_GAME_GB)) GB needed, $free GB free: RAM + swap). The game may close: close other programs, or make the swap file larger."
}
kit_memory_warn() {   # N; not at a restart from the game's menu (as play.ps1)
    [[ -z ${SQUADALA_RESTART-} ]] || return 0
    local line
    line=$(kit_memory_problem "$1")
    [[ -z $line ]] || warn "$line"
    return 0
}

# --- The game file (.nup) found on this PC before anyone is asked (owner 12-10, 0.14.1; on Windows kit-paths.ps1
# Get-KitNupPlaces / Find-KitGameNups / Select-KitGameNup). Every .nup question of the kit (build.sh's game and pack
# retry, longshot-install.sh's start) calls kit_find_game_answer first; the question only when nothing good is found.
# kit_nup_places KIT REMEMBERED: "DEPTH DIR" lines, in the order looked in: the remembered file's folder; the kit and its
# parent; Downloads, Desktop, Documents (xdg-user-dir, else ~/<name>); the game-list folders of the emulators whose
# config this PC has (qt-config.ini Paths\gamedirs under ~/.config, ~/.local/share and Flatpak's ~/.var/app; Config.json
# game_dirs, as Ryujinx writes); then drives and SD cards: /run/media/*, /run/media/*/*, /media/*/*, /mnt/*.
kit_nup_places() {
    local kit=$1 rem=$2 x d f cfg=${XDG_CONFIG_HOME:-$HOME/.config}
    [[ -n $rem ]] && printf '2 %s\n' "$(dirname -- "$rem")"
    [[ -n $kit ]] && printf '2 %s\n2 %s\n' "$kit" "$(dirname -- "$kit")"
    for x in DOWNLOAD:Downloads DESKTOP:Desktop DOCUMENTS:Documents; do
        d=$(xdg-user-dir "${x%%:*}" 2>/dev/null) || d=
        [[ -n $d && ${d%/} != "${HOME%/}" ]] || d=$HOME/${x#*:}
        printf '2 %s\n' "$d"
    done
    printf '2 %s\n' "$HOME"
    for f in "$cfg"/*/qt-config.ini "$HOME"/.local/share/*/config/qt-config.ini "$HOME"/.var/app/*/config/*/qt-config.ini; do
        [[ -f $f ]] || continue
        sed -n 's/^Paths\\gamedirs\\[0-9]*\\path=//p' "$f" 2>/dev/null | tr -d '\r' | while IFS= read -r d; do
            [[ -n $d && $d != SDMC && $d != UserNAND && $d != SysNAND ]] && printf '2 %s\n' "$d"
        done
    done
    for f in "$cfg"/*/Config.json "$HOME"/.var/app/*/config/*/Config.json; do
        [[ -f $f ]] && grep -q '"game_dirs"' "$f" 2>/dev/null || continue
        tr -d '\n\r' <"$f" | grep -o '"game_dirs"[^]]*' | grep -o '"[^"]*"' | sed '1d; s/^"//; s/"$//' | while IFS= read -r d; do
            [[ -n $d ]] && printf '2 %s\n' "$d"
        done
    done
    # (KIT_NUP_ROOTS: tests, the drive places replaced: never the test box's own drives)
    if [[ -n ${KIT_NUP_ROOTS+x} ]]; then
        for d in $KIT_NUP_ROOTS; do [[ -d $d ]] && printf '2 %s\n' "$d"; done
    else
        for d in /run/media/* /run/media/*/* /media/*/* /mnt/*; do [[ -d $d ]] && printf '2 %s\n' "$d"; done
    fi
    return 0
}
# kit_find_nups KIT REMEMBERED CHECK...: KIT_NUPS (array): the good game files, in place order. CHECK (a command; the
# file is added at its end) says whether one is the game (dumpcheck.py: title and version from its header). Names only;
# dot folders, node_modules and lost+found never entered; links never followed (find -P); every error skipped; the
# whole look stops after KIT_NUP_BUDGET seconds (10; KIT_NUP_BUDGET_HIT=1 then) and keeps what it found. The same file
# twice (same size) counts once; the remembered file's name first. KIT_NUP_WHY: dumpcheck's words when the only .nup
# found is not the game. KIT_NUP_PLACES: tests (the places as kit_nup_places prints them). Read only.
kit_find_nups() {
    local kit=$1 rem=$2; shift 2
    local end=$((SECONDS + ${KIT_NUP_BUDGET:-10})) depth dir left f out size n=0 sizes=' '
    local -a whys=() good=() first=() rest=() to=()
    local -A seen=()
    KIT_NUPS=() KIT_NUP_WHY='' KIT_NUP_BUDGET_HIT=0
    command -v timeout >/dev/null 2>&1 && to=(timeout)
    while read -r depth dir; do
        left=$((end - SECONDS))
        ((left > 0)) || { KIT_NUP_BUDGET_HIT=1; break; }
        [[ -n $dir && -d $dir ]] || continue
        while IFS= read -r f; do
            [[ -n $f && -z ${seen[$f]-} ]] || continue
            seen[$f]=1
            ((SECONDS < end)) || { KIT_NUP_BUDGET_HIT=1; break; }
            n=$((n + 1))
            if out=$("$@" "$f" 2>&1); then good+=("$f")
            else whys+=("$(printf '%s\n' "$out" | sed -n 's/^ *- //p' | head -n 1)"); fi
        done < <(if ((${#to[@]})); then timeout "$left" find "$dir" -mindepth 1 -maxdepth $((depth + 1)) \
                \( -type d \( -name '.*' -o -name node_modules -o -name lost+found \) -prune \) -o \( -type f -iname '*.nup' -print \) 2>/dev/null
            else find "$dir" -mindepth 1 -maxdepth $((depth + 1)) \
                \( -type d \( -name '.*' -o -name node_modules -o -name lost+found \) -prune \) -o \( -type f -iname '*.nup' -print \) 2>/dev/null; fi)
        ((KIT_NUP_BUDGET_HIT)) && break
    done < <(if [[ -n ${KIT_NUP_PLACES+x} ]]; then printf '%s\n' "$KIT_NUP_PLACES"; else kit_nup_places "$kit" "$rem"; fi)
    ((n == 1 && ${#good[@]} == 0)) && KIT_NUP_WHY=${whys[0]-}
    for f in "${good[@]}"; do
        if [[ -n $rem && ${f##*/} == "${rem##*/}" ]]; then first+=("$f"); else rest+=("$f"); fi
    done
    for f in "${first[@]}" "${rest[@]}"; do
        size=$(stat -c %s -- "$f" 2>/dev/null || wc -c <"$f")
        [[ $sizes == *" $size "* ]] && continue
        sizes+="$size "
        KIT_NUPS+=("$f")
    done
    return 0
}
# kit_pick_nup: KIT_NUP_PICK = one of KIT_NUPS: one -> it, said ("Found your game file: ..."); several -> a numbered list
# (path, size, date), Enter = 1, a number, or another file dragged in; no terminal (Game Mode, a shortcut) -> number 1,
# said. '' when KIT_NUPS is empty.
kit_pick_nup() {
    local i a f
    KIT_NUP_PICK=''
    ((${#KIT_NUPS[@]})) || return 0
    if ((${#KIT_NUPS[@]} == 1)) && [[ -z ${KIT_NUP_LIST-} ]]; then KIT_NUP_PICK=${KIT_NUPS[0]}; say "Found your game file: $KIT_NUP_PICK"; return 0; fi
    # (KIT_NUP_LIST=1: --choose-game, one found is listed and asked about too)
    if [[ -n ${KIT_NUP_LIST-} ]]; then say 'Game files (.nup) found on this PC:'; else say 'Found more than one copy of your game file (.nup):'; fi
    for i in "${!KIT_NUPS[@]}"; do
        f=${KIT_NUPS[$i]}
        say "  $((i + 1)). $f  ($(du -h -- "$f" 2>/dev/null | cut -f1), $(date -r "$f" +%F 2>/dev/null))"
    done
    if ! kit_tty; then KIT_NUP_PICK=${KIT_NUPS[0]}; say "No one to ask in this window: number 1 is used ($KIT_NUP_PICK)."; return 0; fi
    for i in 1 2 3 4 5 6 7 8 9 10; do
        a=''
        read -r -p 'Type the number of the one to use and press Enter (Enter alone = 1), or drag another .nup into this window: ' a || a=''
        a=${a#\'} a=${a%\'} a=${a#\"} a=${a%\"} a=${a#file://}
        a=${a%"${a##*[![:space:]]}"}
        if [[ -z $a ]]; then KIT_NUP_PICK=${KIT_NUPS[0]}; return 0; fi
        if [[ $a =~ ^[0-9]+$ ]] && ((a >= 1 && a <= ${#KIT_NUPS[@]})); then KIT_NUP_PICK=${KIT_NUPS[$((a - 1))]}; return 0; fi
        [[ -f $a && ${a,,} == *.nup ]] && { KIT_NUP_PICK=$a; return 0; }
        if [[ -f $a ]]; then say "  $a is not a .nup game file."; else say "  Not one of the numbers 1 to ${#KIT_NUPS[@]}, and no file at $a."; fi
    done
    KIT_NUP_PICK=${KIT_NUPS[0]}
}
# kit_find_game_answer KIT REMEMBERED CHECK...: "Looking for your game file..." then kit_find_nups and kit_pick_nup.
# KIT_NUP_PICK '' when nothing good was found (said in one line; the caller asks as before).
kit_find_game_answer() {
    say 'Looking for your game file (.nup) on this PC...'
    kit_find_nups "$@"
    if ((${#KIT_NUPS[@]} == 0)); then
        KIT_NUP_PICK=''
        if [[ -n $KIT_NUP_WHY ]]; then say "  The only .nup found is not the one co-op needs: $KIT_NUP_WHY"; else say '  No game file found on this PC.'; fi
        return 0
    fi
    kit_pick_nup
}
# --- A new game file beside the stored one (0.14.1; player report 12-10: a fresh .nup put on the PC was ignored while the
# old one was still there; Windows kit-paths.ps1 Find-KitNewerNups / Request-KitNewerNup). At each start with a good
# stored .nup only three folders are looked at, names and dates, no subfolders and no check program: the stored file's
# own folder, the kit folder and its parent. A .nup there that is not the stored one, is newer than it and was not
# answered before is checked and asked about once. The answers (NOTE, beside the stored answer, never in it): one line
# per file, "<path><TAB><size><TAB><write time>", so a file replaced later is new again.
kit_nup_answer_key() { printf '%s\t%s\t%s' "$1" "$(stat -c %s -- "$1" 2>/dev/null)" "$(stat -c %Y -- "$1" 2>/dev/null)"; }
kit_nup_answered() { mkdir -p -- "$(dirname -- "$1")" 2>/dev/null; printf '%s\n' "$(kit_nup_answer_key "$2")" >>"$1" 2>/dev/null || true; }
# kit_newer_nups STORED KIT NOTE: KIT_NEWER (array): the new .nup files beside STORED, newest first (see above). Links
# are never taken (a file only); () when STORED is no file. Read only.
kit_newer_nups() {
    local stored=$1 kit=$2 note=$3 d f key
    local -a dirs=() rows=()
    local -A seen=() answered=()
    KIT_NEWER=()
    [[ -n $stored && -f $stored ]] || return 0
    if [[ -f $note ]]; then while IFS= read -r key; do [[ -n $key ]] && answered[$key]=1; done <"$note"; fi
    dirs=("$(dirname -- "$stored")")
    [[ -n $kit ]] && dirs+=("$kit" "$(dirname -- "$kit")")
    for d in "${dirs[@]}"; do
        d=$(cd -- "$d" 2>/dev/null && pwd -P) || continue
        [[ -z ${seen[$d]-} ]] || continue
        seen[$d]=1
        for f in "$d"/*; do
            [[ -f $f && ! -L $f && ${f,,} == *.nup ]] || continue
            [[ $f -ef $stored ]] && continue
            [[ $f -nt $stored ]] || continue
            key=$(kit_nup_answer_key "$f")
            [[ -n ${answered[$key]-} ]] && continue
            rows+=("$(stat -c %Y -- "$f" 2>/dev/null || echo 0)"$'\t'"$f")
        done
    done
    ((${#rows[@]})) || return 0
    while IFS=$'\t' read -r _ f; do KIT_NEWER+=("$f"); done < <(printf '%s\n' "${rows[@]}" | sort -t $'\t' -k1,1nr)
    return 0
}
# kit_ask_newer_nup STORED KIT NOTE CHECK...: the one question per new file: "Found another game file: <path> (<size>,
# <date>). Use it?" y -> KIT_NUP_PICK is it (the caller stores it as every answer is stored); Enter or anything else ->
# kept, remembered in NOTE, never asked again; no answer in KIT_NUP_ASK_SECONDS (60) -> kept, asked again next start. A
# file CHECK names as another game or version is said in its own words and remembered, never offered. No terminal (Game
# Mode, a shortcut): nothing checked, asked or remembered. KIT_NUP_PICK '' when the stored file stays.
kit_ask_newer_nup() {
    local stored=$1 kit=$2 note=$3 f out why a
    shift 3
    KIT_NUP_PICK=''
    kit_tty || return 0
    kit_newer_nups "$stored" "$kit" "$note"
    for f in ${KIT_NEWER[@]+"${KIT_NEWER[@]}"}; do
        if ! out=$("$@" "$f" 2>&1); then
            why=$(printf '%s\n' "$out" | sed -n 's/^ *- //p' | head -n 1)
            # (only the check's own reason is remembered: a check that could not run asks again next start)
            [[ -n $why ]] && { say "Another .nup beside your game file is not the one co-op needs: $why"; kit_nup_answered "$note" "$f"; }
            continue
        fi
        say "Found another game file: $f ($(du -h -- "$f" 2>/dev/null | cut -f1), $(date -r "$f" '+%F %R' 2>/dev/null))."
        say "  The one you use now: $stored"
        a=''
        if ! read -r -t "${KIT_NUP_ASK_SECONDS:-60}" -p 'Use the new one? Type y and press Enter to use it (Enter alone = keep the one you have): ' a; then
            say ''
            say '  Kept the one you have (asked again at the next start).'
            return 0
        fi
        case ${a,,} in
            y | yes) KIT_NUP_PICK=$f; say "  Using $f from now on."; return 0 ;;
        esac
        kit_nup_answered "$note" "$f"
        say '  Kept the one you have. Not asked about that file again (start-squadala.sh --choose-game picks another one any time).'
    done
    return 0
}

# kit_nup_check PY TOOLS USERDIR: KIT_NUP_CHECK (array): the check kit_find_nups runs on each file: dumpcheck.py --romfs
# with PY (else the PC's python3). No Python or no dumpcheck.py: names only (as before 0.14.1; the build checks the
# file itself and says why it cannot use it).
kit_nup_check() {
    local py=$1 dc=$2/dumpcheck.py x
    if [[ ! -x $py ]]; then py=''; for x in python3 python; do command -v "$x" >/dev/null 2>&1 && "$x" -c '' >/dev/null 2>&1 </dev/null && { py=$(command -v "$x"); break; }; done; fi
    if [[ -n $py && -f $dc ]]; then KIT_NUP_CHECK=("$py" -I -B "$dc" --user-dir "$3" --romfs); else KIT_NUP_CHECK=(true); fi
}

# A message for a player who has no terminal open: a desktop dialog when there is one.
kit_dialog() {
    kit_tty && return 0
    [[ -n ${DISPLAY:-}${WAYLAND_DISPLAY:-} ]] || return 0
    if command -v zenity >/dev/null 2>&1; then
        zenity --info --title="OoT Co-op" --text="$1" >/dev/null 2>&1 || true
    elif command -v kdialog >/dev/null 2>&1; then
        kdialog --title "OoT Co-op" --msgbox "$1" >/dev/null 2>&1 || true
    elif command -v notify-send >/dev/null 2>&1; then
        notify-send "OoT Co-op" "$1" >/dev/null 2>&1 || true
    fi
}

# A terminal window for a Tools file started without one (a file manager's double-click; Steam Deck Desktop Mode:
# Konsole): runs bash FILE ARGS in the first terminal program found; the window stays open until Enter. Fails when
# there is no desktop or no terminal program (the caller then says how).
kit_open_terminal() {
    local t run
    [[ -n ${DISPLAY:-}${WAYLAND_DISPLAY:-} ]] || return 1
    run=(bash -c 'bash "$@"; echo; read -r -p "Press Enter to close this window. " _' _ "$@")
    for t in konsole gnome-terminal kgx xfce4-terminal x-terminal-emulator xterm; do
        command -v "$t" >/dev/null 2>&1 || continue
        case $t in
            gnome-terminal | kgx) "$t" -- "${run[@]}" ;;
            xfce4-terminal) "$t" -x "${run[@]}" ;;
            *) "$t" -e "${run[@]}" ;;
        esac >/dev/null 2>&1 &
        return 0
    done
    return 1
}

fail() {
    printf '\nOoT Co-op: %s\n' "$*" >&2
    kit_dialog "$*"
    exit 1
}

# pin_get FILE KEY: the value of 'KEY=value' in a pin file (hookshot/PIN, LINUX.txt).
pin_get() {
    local line
    while IFS= read -r line || [[ -n $line ]]; do
        line=${line%$'\r'}
        [[ $line == "$2="* ]] && { printf '%s\n' "${line#*=}"; return 0; }
    done <"$1"
    return 1
}

# fetch URL OUT: a download with curl or wget (OOT_COOP_FETCH_LOCAL=1, for tests: URL may be a local file).
# KIT_FETCH_ONCE=1: one try only (fetch_verified's own 3 tries and waits; curl's --retry inside each made 12 tries
# and 21 s per host that cannot be reached, a dead DNS name included: ci-speed-parallel).
fetch() {
    # (OOT_COOP_TEST_BLOCK_HOST, tests only: a host matching that regex fails as if blocked)
    if [[ -n ${OOT_COOP_TEST_BLOCK_HOST-} ]]; then
        local h=${1#*://}; h=${h%%/*}
        [[ $h =~ $OOT_COOP_TEST_BLOCK_HOST ]] && return 1
    fi
    case $1 in
        http://* | https://*)
            if command -v curl >/dev/null 2>&1; then
                curl -fL --retry "$( [[ -n ${KIT_FETCH_ONCE-} ]] && echo 0 || echo 3 )" --connect-timeout 30 ${KIT_QUIET_FETCH:+-s} -o "$2" "$1"
            else
                wget ${KIT_QUIET_FETCH:+-q} -t "$( [[ -n ${KIT_FETCH_ONCE-} ]] && echo 1 || echo 3 )" -T 60 -O "$2" "$1"
            fi ;;
        *) [[ -n ${OOT_COOP_FETCH_LOCAL-} ]] && cp -- "${1#file://}" "$2" ;;
    esac
}

sha256_of() { sha256sum "$1" | cut -d' ' -f1; }

# Randomizer seeds and the size tables they are built beside (build.sh's seed step, start.sh's merge; KIT_SEED_MODS:
# another mods folder than data/game/mods, Longshot 4's profile, kit_rebuild_stale_seeds).
rando_tables() {   # the size tables of the mods the game loads besides the seeds
    local t rel m=${KIT_SEED_MODS:-$GAME/mods}
    while IFS= read -r t; do
        rel=${t#"$m/"}
        [[ $rel =~ ^(randomizer-[^/]*|oot-remake-randomizer)/ || /$rel =~ /[-_] ]] || printf '%s\n' "$t"
    done < <(find "$m" -mindepth 4 -maxdepth 7 -path '*/romfs/System/Resource/*.rsizetable.zs' -type f 2>/dev/null)
}
# What a seed is built beside, by content (data/game/mods/randomizer-*/coop-seed-tables.txt, written by build.sh; the
# Windows kit's Get-KitSeedTablesText): a seed with it is built again only when one of those tables changed (player
# report 210: a pack put back with an older date, or a table written again with the same entries). One without it: the
# date rule.
# Row 522: each hash is of the table as its mod shipped it (the kept copy in <mod>/_coop-size-table/ when
# merge_tables.py raised entries in it, row 506): hashing the raised file built the seeds again at every start, without
# end (kit-paths.ps1 Get-KitSeedTableHashFile).
seed_tables_text() {
    local t m h top=${KIT_SEED_MODS:-$GAME/mods}
    while IFS= read -r t; do
        [[ -n $t ]] || continue
        m=${t%/romfs/System/Resource/*}; h=$t
        [[ -f $m/_coop-size-table/${t##*/} && -f $m/_coop-size-table/merged.txt ]] && h=$m/_coop-size-table/${t##*/}
        printf '%s %s\n' "${t#"$top/"}" "$(sha256_of "$h")"
    done < <(rando_tables) | LC_ALL=C sort
}
# Row 474: coop-seed-kept.txt in a seed folder build.sh KEPT as it is (it could not build it again here, e.g. a host's
# tab seed copied by hand; merge_tables.py merges such a seed like a hand-put mod). build.sh writes it empty;
# fill_kept_seed_notes, right after start.sh's size-table merge, writes the tables it is now kept beside into every
# empty one, so the next start does not try it again until one of them changes (kit-paths.ps1
# Complete-KitSeedKeptNotes). Without Python no merge runs and the note stays empty: that seed stays kept and is never
# tried again (accepted, design-fix-474 review note), never removed. A filled note is only written again by a new keep.
fill_kept_seed_notes() {
    local d tables='' have=''
    for d in "$GAME"/mods/randomizer-*/; do
        [[ -f ${d}coop-seed-kept.txt && ! -s ${d}coop-seed-kept.txt ]] || continue
        [[ -n $have ]] || { tables=$(seed_tables_text); have=1; }
        printf '%s\n' "$tables" >"${d}coop-seed-kept.txt" || true
    done
    return 0
}

# fetch_verified OUT SHA256 URL...: OUT from the first URL (Longshot's own, then the co-op mirror) whose file has
# that SHA-256 (kit-mirror, 0.11.1: players' downloads from git.magicbean.dev fail now and then). Each URL gets 3
# tries, waiting KIT_FETCH_WAIT (2) seconds and then twice as long; a file that differs is deleted, never used.
# On failure KIT_FETCH_WHY says, host by host, what went wrong.
fetch_verified() {
    local out=$1 want=$2 url h i ok wait part
    local -a why=()
    # (fix-kit-download-part-race-0151, the twin of kit-paths.ps1 Get-KitDownload: a .part of this process's own, so two
    # kits on one Squadala home that fetch the same file never delete or move each other's; a file another window put in
    # place with the pinned SHA-256 is taken)
    part=$out.${BASHPID:-$$}.part
    shift 2
    KIT_FETCH_WHY=
    for url; do
        [[ -n $url ]] || continue
        h=${url#*://}; h=${h%%/*}; [[ -n $h ]] || h='this PC'
        ok= wait=${KIT_FETCH_WAIT:-2}
        for i in 1 2 3; do
            rm -f "$part"
            if KIT_FETCH_ONCE=1 fetch "$url" "$part"; then ok=1; break; fi
            if ((i < 3)); then say "  $h failed (try $i of 3), trying again in ${wait} s ..."; sleep "$wait"; wait=$((wait * 2)); fi
        done
        if [[ -z $ok ]]; then rm -f "$part"; [[ -f $out && $(sha256_of "$out") == "$want" ]] && return 0; why+=("$h: the download failed"); continue; fi
        if [[ ! -f $part || $(sha256_of "$part") != "$want" ]]; then
            rm -f "$part"; [[ -f $out && $(sha256_of "$out") == "$want" ]] && return 0; why+=("$h: the file is damaged (its SHA-256 differs from the one this kit pins)"); continue
        fi
        if ! mv -f "$part" "$out"; then
            rm -f "$part"; [[ -f $out && $(sha256_of "$out") == "$want" ]] && return 0
            why+=("$h: it could not be put in place"); continue
        fi
        ((${#why[@]})) && say "  got it from $h"
        return 0
    done
    rm -f "$part" "$out.part"
    [[ -f $out && $(sha256_of "$out") == "$want" ]] && return 0
    KIT_FETCH_WHY=$(IFS=';'; printf '%s' "${why[*]}")
    KIT_FETCH_WHY=${KIT_FETCH_WHY//;/; }
    return 1
}

# squadala_last_line TEXT: a tool's last word for a "why" line: its last line that is not empty, no control characters,
# the home folder as ~, 120 characters at most.
squadala_last_line() {
    local l last=''
    while IFS= read -r l || [[ -n $l ]]; do
        l=${l//[[:cntrl:]]/ }
        [[ $l == *[![:space:]]* ]] && last=$l
    done <<<"${1//$'\r'/$'\n'}"
    [[ -z ${HOME-} || $HOME == / ]] || last=${last//"$HOME"/\~}
    printf '%s' "${last:0:120}"
}

# squadala_appimage_unpack FILE DIR (fix-linux-appimage-python-0152, row 2133): FILE, an AppImage, unpacked into
# DIR/squashfs-root by its own runtime (--appimage-extract: no FUSE, no root). Fails with SQUADALA_UNPACK_WHY.
# The runtime is a static program, so it runs on every x86-64 Linux, NixOS too; but where the system has a handler for
# AppImages (binfmt_misc: NixOS's programs.appimage.binfmt = appimage-run, AppImageLauncher), the kernel gives the FILE to
# that handler by the three bytes "AI\x02" at offset 8, and appimage-run starts the program inside with
# --appimage-extract as ITS argument: exit 0 or not, nothing unpacked. So those bytes are 0 while it runs (the runtime does
# not read them) and put back after it: a file kept for a retry has its pinned SHA-256 again.
SQUADALA_UNPACK_WHY=''
squadala_appimage_unpack() {
    local f=$1 dir=$2 err rc=0 magic=''
    SQUADALA_UNPACK_WHY=''
    f=$(cd "$(dirname "$f")" && pwd)/${f##*/}
    if [[ $(dd if="$f" bs=1 skip=8 count=3 2>/dev/null | tr -d '\0') == $'AI\x02' ]]; then
        magic=1
        printf '\0\0\0' | dd of="$f" bs=1 seek=8 conv=notrunc 2>/dev/null || true
    fi
    err=$( { cd "$dir" && "$f" --appimage-extract 2>&1 >/dev/null </dev/null; } 2>&1 ) || rc=$?
    [[ -z $magic ]] || printf 'AI\002' | dd of="$f" bs=1 seek=8 conv=notrunc 2>/dev/null || true
    ((rc != 0)) || [[ ! -d $dir/squashfs-root ]] || return 0
    err=$(squadala_last_line "$err")
    SQUADALA_UNPACK_WHY=${err:-it said nothing, code $rc}
    return 1
}

# squadala_python_fit PY (row 2133): the unpacked builder Python (.../usr/python/bin/python3) made to run on this PC, or 1
# with SQUADALA_FIT_WHY. It is a common Linux program: it asks for /lib64/ld-linux-x86-64.so.2, which NixOS without nix-ld
# does not have (or has as a stub that only prints a message). There python3 (a link to python3.12) becomes a small script
# that starts the same program with the loader and C library this PC's bash runs on, found anew at each start (a system
# update moves them). The path stays, so everything that runs it is served: the pack, Character Select's tool, the
# module's merge, problem reports. Where the Python runs as it is, nothing is changed.
SQUADALA_FIT_WHY=''
squadala_python_fit() {
    local py=$1 real err
    SQUADALA_FIT_WHY=''
    err=$("$py" -I -c '' 2>&1 </dev/null) && return 0
    if [[ -L $py ]] && real=$(readlink -f -- "$py") && [[ -f $real ]]; then
        real=${real##*/}
        sed "s|@REAL@|$real|" >"$py.new" <<'WRAP' && chmod +x "$py.new" && mv -fT -- "$py.new" "$py"
#!/usr/bin/env bash
# Made by Squadala's start (lib.sh squadala_python_fit): this PC has no /lib64/ld-linux-x86-64.so.2 that runs common Linux
# programs (NixOS), so Longshot's builder Python is started with the loader this bash runs on. The gcc and zlib folders:
# numpy and Character Select's tool need libstdc++ and libz (32-bit ones are passed over by the loader).
ld=''
while read -r _ _ _ _ _ f; do
    if [[ $f == */ld-linux-x86-64.so.2 ]]; then ld=$f; break; fi
done </proc/$$/maps
if [[ -z $ld ]]; then echo "no glibc loader found for Longshot's builder Python" >&2; exit 127; fi
libs=${ld%/*}
for f in /nix/store/*-gcc-*-lib/lib/libstdc++.so.6 /nix/store/*-zlib-*/lib/libz.so.1; do
    [[ ! -e $f ]] || libs+=:${f%/*}
done
exec "$ld" --library-path "$libs" --argv0 "$0" "${0%/*}/@REAL@" "$@"
WRAP
        err=$("$py" -I -c '' 2>&1 </dev/null) && return 0
        rm -f "$py.new"; ln -sfn -- "$real" "$py" || true   # (no use here: the link back as it was)
    fi
    err=$(squadala_last_line "$err")
    SQUADALA_FIT_WHY="it does not run on this PC${err:+: $err}"
    return 1
}

# fetch_fail_text FILE TEST_URL HAD_MIRROR: what a player reads when fetch_verified failed everywhere.
fetch_fail_text() {
    local tried="Longshot's servers"
    [[ $3 == 1 ]] && tried="Longshot's servers and the co-op mirror on GitHub"
    printf '%s\n' "The download of $1 failed. The kit tried $tried, each 3 times: $KIT_FETCH_WHY." \
        'This is nearly always this PC or network: a VPN or proxy, a firewall, or a filtering DNS. Test: open this in a browser:' \
        "  $2" \
        'Start again to retry: what was downloaded is kept.'
}

# kit_offline [FORCE]: no internet here (github.com, where the kit's downloads are, cannot be reached in a few
# seconds). FORCE is OOT_COOP_OFFLINE as read before build.sh clears it: 1 says offline, 0 online, no probe (tests).
# Behind a proxy (curl and wget use https_proxy/all_proxy, a direct connect is often blocked there) and when it
# can't tell (no timeout tool: the connect could hang for minutes) it says online, and the download is tried.
kit_offline() {
    case ${1-} in 1) return 0 ;; 0) return 1 ;; esac
    [[ -n ${https_proxy-}${HTTPS_PROXY-}${all_proxy-}${ALL_PROXY-} ]] && return 1
    command -v timeout >/dev/null 2>&1 || return 1
    timeout 4 bash -c '</dev/tcp/github.com/443' 2>/dev/null && return 1
    return 0
}

# kit_rebuild_stale_seeds MODS OOTRR SRC NEWEST: randomizer seeds built before the newest other size table (NEWEST: the
# puppet pack's on 0.13, the newest of rando_tables on Longshot 4): the game uses one size table, the seed's, and without
# the pack's entries it aborts while it loads. Built again with every other mod's table beside it (as the module does,
# coop_rando StageSizeTables), from the seed file the game kept (kit-paths.ps1 Update-KitRandoSeeds on Windows).
# MODS: the mods folder (data/game/mods on 0.13, the profile's on Longshot 4); OOTRR: the program; SRC: the game's files
# OOTRR's build reads (data/game/romfs on 0.13, the profile's .nup on Longshot 4: OOTRR 0.9.0+ reads it itself).
# Row 474: coop-rando.txt alone does not mean this PC can build it again (a host's tab seed copied by hand has no
# seed file here). Without it the seed file is made from the seed's settings.txt OOTRR1- string + word into the stage
# and used only when proven the same world (its "settings" == settings.txt's line AND its spoiler log byte-identical
# to spoiler.txt). A seed that cannot be built again is KEPT untouched (coop-seed-kept.txt, fill_kept_seed_notes;
# merge_tables.py merges it so it cannot abort the game), never removed.
kit_rebuild_stale_seeds() {
    local mods=$1 ootrr=$2 src=$3 pack_table=$4 KIT_SEED_MODS=$1
    local seed_tables_now seed_dir seed_name seed_table control stage old ootrr_bin ok why had_file seed_word seed_settings n t keep
    seed_tables_now=''
    for seed_dir in "$mods"/randomizer-*/; do
        # (only seeds the game built, coop-rando.txt: one put in by hand gets the pack's entries from merge_tables.py)
        [[ -n $pack_table && -f ${seed_dir}coop-seed.txt && -f ${seed_dir}coop-rando.txt ]] || continue
        seed_name=$(basename "$seed_dir")
        seed_table=$(ls "${seed_dir}"romfs/System/Resource/*.rsizetable.zs 2>/dev/null | head -n 1 || true)
        if [[ -f ${seed_dir}coop-seed-kept.txt ]]; then
            # (kept: an empty note, kept this start, is not stale until start.sh's merge fills it; a filled one only when
            # a table changed. It wins over a coop-seed-tables.txt a copy may carry from another PC.)
            [[ -s ${seed_dir}coop-seed-kept.txt ]] || continue
            [[ -n $seed_tables_now ]] || seed_tables_now=$(seed_tables_text)
            [[ $(cat "${seed_dir}coop-seed-kept.txt") == "$seed_tables_now" ]] && continue
        elif [[ -f ${seed_dir}coop-seed-tables.txt ]]; then
            [[ -n $seed_tables_now ]] || seed_tables_now=$(seed_tables_text)
            [[ $(cat "${seed_dir}coop-seed-tables.txt") == "$seed_tables_now" ]] && continue
        elif [[ -n $seed_table && ! $pack_table -nt $seed_table ]]; then
            continue
        fi
        control=$mods/oot-remake-randomizer stage=$mods/oot-remake-randomizer/_seed-build
        old=$mods/oot-remake-randomizer/_seed-old
        seed_dir=${seed_dir%/}
        ootrr_bin=$ootrr
        rm -rf "$stage"
        ok='' why='' had_file='' seed_word=$(head -n 1 "$seed_dir/coop-seed.txt" | tr -d '\r')
        [[ -n $seed_word ]] || seed_word=$seed_name
        [[ -f $control/$seed_name.ootrr ]] && had_file=1
        if [[ ! -x $ootrr_bin ]]; then why='no OOTRR here'
        elif [[ ! -d $src/System && ! -f $src ]]; then why='no game files here'
        else
            mkdir -p "$stage"
            if [[ -z $had_file ]]; then
                # (the same world first: generated into the stage, never into the control folder; only from an OOTRR1-
                # string, never by a preset name, coop_rando IsSettingsString)
                seed_settings=$(head -n 1 "$seed_dir/settings.txt" 2>/dev/null | tr -d '\r' | sed 's/^[[:space:]]*//;s/[[:space:]]*$//' || true)
                if ! [[ $seed_settings =~ ^OOTRR[A-Za-z0-9_-]+$ && ${#seed_settings} -gt 5 && ${#seed_settings} -le 30000 ]]; then
                    why='no settings string in it'
                elif [[ ! -f $seed_dir/spoiler.txt ]]; then why='no spoiler log in it'
                elif ! "$ootrr_bin" generate "$seed_settings" "$seed_word" "$stage/$seed_name.ootrr" --spoiler "$stage/$seed_name.spoiler.txt" \
                        >"$control/last-build.txt" 2>&1 || [[ ! -f $stage/$seed_name.ootrr || ! -f $stage/$seed_name.spoiler.txt ]]; then
                    why='OOTRR could not make it'
                elif [[ $(grep -o '"settings"[[:space:]]*:[[:space:]]*"[^"]*"' "$stage/$seed_name.ootrr" | head -n 1 | sed 's/.*"\([^"]*\)"$/\1/') != "$seed_settings" ]] ||
                        ! cmp -s "$stage/$seed_name.spoiler.txt" "$seed_dir/spoiler.txt"; then
                    why='not the same seed here'
                elif ! { mv -f "$stage/$seed_name.ootrr" "$control/$seed_name.ootrr" && mv -f "$stage/$seed_name.spoiler.txt" "$control/$seed_name.spoiler.txt"; }; then
                    why='it could not be put in place'
                fi
            fi
            if [[ -z $why ]]; then
                n=0
                while IFS= read -r t; do
                    [[ -n $t ]] || continue
                    mkdir -p "$stage/$n/romfs/System/Resource" && cp "$t" "$stage/$n/romfs/System/Resource/" && n=$((n + 1))
                done < <(rando_tables)
                if "$ootrr_bin" build "$control/$seed_name.ootrr" "$src" "$stage" "$seed_name" --host hookshot \
                    >"$control/last-build.txt" 2>&1 && [[ -f $stage/$seed_name/coop-seed.txt ]]; then
                    # the game's own files OOTRR's build does not write: the preset, and the spoiler log and settings
                    # string the players share. A seed made here just now takes them from that generate (proven the same
                    # as the folder's); one whose seed file was here keeps its own.
                    if [[ -n $had_file ]]; then
                        for keep in coop-rando.txt spoiler.txt settings.txt; do
                            [[ -f $seed_dir/$keep ]] && cp "$seed_dir/$keep" "$stage/$seed_name/"
                        done
                    else
                        cp "$seed_dir/coop-rando.txt" "$stage/$seed_name/"
                        cp "$control/$seed_name.spoiler.txt" "$stage/$seed_name/spoiler.txt"
                        printf '%s\n' "$seed_settings" >"$stage/$seed_name/settings.txt"
                    fi
                    [[ -n $seed_tables_now ]] || seed_tables_now=$(seed_tables_text)
                    printf '%s\n' "$seed_tables_now" >"$stage/$seed_name/coop-seed-tables.txt"
                    # Swapped safely (row 474 case C: the old folder was removed before the move, a failed move lost
                    # both): the old one aside, the new one in, the old one gone; a failure puts the old one back.
                    rm -rf "$old"
                    if mv "$seed_dir" "$old"; then
                        if mv "$stage/$seed_name" "$seed_dir"; then rm -rf "$old"; ok=1
                        else rm -rf "$seed_dir"; mv "$old" "$seed_dir" || true; why='it could not be put in place'
                        fi
                    else why='it could not be put in place'
                    fi
                else why='OOTRR could not build it'
                fi
            fi
        fi
        rm -rf "$stage"
        if [[ -n $ok ]]; then say "  randomizer: seed $seed_name built again for the new puppet pack"
        else
            [[ -d $seed_dir ]] && { : >"$seed_dir/coop-seed-kept.txt" || true; }
            say "  randomizer: seed $seed_name kept as it is (it could not be built again here for the new puppet pack: ${why:-it could not be built}). To play it alone: Mods > Randomizer on, type its seed $seed_word with the same Settings. With others: the host turns Mods > Randomizer on with this seed and everyone joins."
        fi
    done
}

# kit_ootrr_install PIN HOME DOWNLOADS [OFFLINE] [FETCH_LOCAL]: the randomizer the kit pins (PIN, data/longshot/OOTRR.txt:
# its release and SHA-256) into HOME/tools/ootrr, where the co-op module finds it with no setting (coop_rando.cpp
# FindOotrr): HOME is the game folder on 0.13 (build.sh), the Squadala home on Longshot 4 (longshot-install.sh
# squadala_rando_step; the Windows twin is kit-paths.ps1 Install-KitOotrr). The tarball is downloaded into DOWNLOADS (or
# taken from there when its SHA-256 is the pinned one). All or nothing: unpacked beside the old one, tried, then swapped,
# so a failure keeps the OOTRR that was there (the old way deleted it first, player report 2026-11-19). How it went goes
# into HOME/tools/ootrr-setup.txt (the game's chat and collect-logs read it). A failed download only warns: co-op plays
# without it, and the next start tries again. OFFLINE: OOT_COOP_OFFLINE as kit_offline reads it; FETCH_LOCAL: tests.
# Leaves KIT_OOTRR_REL (the pinned release), KIT_OOTRR_HAD (the stamp there before, "<release> <sha>", '' for none) and
# KIT_OOTRR_WHY ('' when the pinned OOTRR is in place, 'offline', else why not). 0 when it is in place (or no PIN).
kit_ootrr_install() {
    local pin=$1 home=$2 dl=$3 offline=${4-} fetch_local=${5-} url file sha dir want tgz get=0 new old why=''
    KIT_OOTRR_REL='' KIT_OOTRR_HAD='' KIT_OOTRR_WHY=''
    [[ -f $pin ]] || return 0
    KIT_OOTRR_REL=$(pin_get "$pin" release || true) url=$(pin_get "$pin" url || true)
    file=$(pin_get "$pin" linux || true) sha=$(pin_get "$pin" linux_sha256 || true)
    dir=$home/tools/ootrr want="$KIT_OOTRR_REL $sha"
    if [[ ! $file =~ ^[A-Za-z0-9._-]+$ || ! $sha =~ ^[0-9a-f]{64}$ || -z $url || -z $KIT_OOTRR_REL ]]; then
        KIT_OOTRR_WHY='its pin file is incomplete'
        warn 'data/longshot/OOTRR.txt is incomplete: the randomizer is left out.'
        return 1
    fi
    new=$home/tools/ootrr.new old=$home/tools/ootrr.old
    # (a swap stopped between its two moves: the old folder goes back first)
    [[ ! -d $dir && -f $old/ootrr ]] && mv "$old" "$dir"
    KIT_OOTRR_HAD=$(cat "$dir/coop-ootrr.txt" 2>/dev/null || true)
    mkdir -p "$home/tools"
    if [[ -x $dir/ootrr && $KIT_OOTRR_HAD == "$want" ]]; then
        printf 'ok %s\n' "$KIT_OOTRR_REL" >"$home/tools/ootrr-setup.txt"
        say "  randomizer: OOTRR $KIT_OOTRR_REL -> $dir (there already)"
        return 0
    fi
    mkdir -p "$dl"
    tgz=$dl/$file
    [[ ! -f $tgz || $(sha256_of "$tgz") != "$sha" ]] && get=1
    if ((get)) && { [[ $offline == 1 || $url =~ ^https?:// ]] && kit_offline "$offline"; }; then
        # (no internet: no download try, which would only wait for its timeout, on every start)
        why=offline
    elif ((get)); then
        say "  downloading $file ..."
        # (kit-mirror: with retries; a file with another SHA-256 is deleted)
        OOT_COOP_FETCH_LOCAL=$fetch_local fetch_verified "$tgz" "$sha" "$url/$file" || why="the download failed ($KIT_FETCH_WHY)"
    fi
    if [[ -z $why ]]; then
        rm -rf "$new" && mkdir -p "$new"
        # (one folder, ootrr-<version>-linux-x86_64/: ootrr, LICENSE, NOTICE, README.md, install.sh, ootrr.desktop)
        if ! tar -xzf "$tgz" -C "$new" --strip-components=1 || [[ ! -f $new/ootrr ]]; then
            why="unpacking $file failed"
        else
            chmod +x "$new/ootrr"
            # ('shuffle 1 1' prints one number at once and touches no file: the program runs on this system)
            if ! timeout 30 "$new/ootrr" shuffle 1 1 >/dev/null 2>&1; then
                why="ootrr did not run here (a 1-second test failed)"
            else
                printf '%s\n' "$want" >"$new/coop-ootrr.txt"
                rm -rf "$old"
                if { [[ ! -e $dir ]] || mv "$dir" "$old"; } && mv "$new" "$dir"; then
                    rm -rf "$old"
                else
                    [[ ! -e $dir && -d $old ]] && mv "$old" "$dir"
                    why="it could not be put in place: close the game and start again"
                fi
            fi
        fi
        rm -rf "$new"
    fi
    KIT_OOTRR_WHY=$why
    if [[ $why == offline ]]; then
        printf 'failed %s: this PC had no internet at the last start\n' "$KIT_OOTRR_REL" >"$home/tools/ootrr-setup.txt"
        say "  offline: using the tools already here (the randomizer, OOTRR $KIT_OOTRR_REL, is set up at the next start with internet)"
        return 1
    elif [[ -n $why ]]; then
        printf 'failed %s: %s\n' "$KIT_OOTRR_REL" "$why" >"$home/tools/ootrr-setup.txt"
        warn "the randomizer (OOTRR $KIT_OOTRR_REL) was not set up: $why. Co-op works without it; start again to retry."
        return 1
    fi
    printf 'ok %s\n' "$KIT_OOTRR_REL" >"$home/tools/ootrr-setup.txt"
    say "  randomizer: OOTRR $KIT_OOTRR_REL -> $dir"
    return 0
}

# unzip_to ZIP DIR: unzip, bsdtar, or a Python (the system's, else the builder's).
unzip_to() {
    mkdir -p "$2"
    if command -v unzip >/dev/null 2>&1; then
        unzip -q -o "$1" -d "$2"
    elif command -v bsdtar >/dev/null 2>&1; then
        bsdtar -xf "$1" -C "$2"
    else
        local py
        py=$(command -v python3 || true)
        [[ -n $py ]] || py=$DATA/builder/image/usr/python/bin/python3
        [[ -x $py ]] || { warn 'no unzip, bsdtar or python3 to unpack a zip with'; return 1; }
        "$py" -I -m zipfile -e "$1" "$2"
    fi
}

# kit_version_compare A B: prints -1, 0 or 1. v0.1.0 > v0.1.0-beta2; beta2 < beta10.
# Something that is not a version counts as the oldest. A test-build part may hold - ("v0.12.0-test-1234abcd"), as
# update.ps1 ConvertTo-KitVersion and update.sh --version take it.
kit_version_compare() {
    local a=$1 b=$2 re='^v?([0-9]+)\.([0-9]+)\.([0-9]+)(-([A-Za-z0-9.-]+))?$'
    local ok_a=0 ok_b=0 ca=() cb=() pa='' pb=''
    if [[ $a =~ $re ]]; then ok_a=1; ca=("${BASH_REMATCH[1]}" "${BASH_REMATCH[2]}" "${BASH_REMATCH[3]}"); pa=${BASH_REMATCH[5]}; fi
    if [[ $b =~ $re ]]; then ok_b=1; cb=("${BASH_REMATCH[1]}" "${BASH_REMATCH[2]}" "${BASH_REMATCH[3]}"); pb=${BASH_REMATCH[5]}; fi
    if ((!ok_a || !ok_b)); then echo $((ok_a - ok_b)); return; fi
    local i
    for i in 0 1 2; do
        if ((10#${ca[$i]} != 10#${cb[$i]})); then
            ((10#${ca[$i]} < 10#${cb[$i]})) && echo -1 || echo 1
            return
        fi
    done
    [[ -z $pa && -z $pb ]] && { echo 0; return; }
    [[ -z $pa ]] && { echo 1; return; }
    [[ -z $pb ]] && { echo -1; return; }
    awk -v a="$pa" -v b="$pb" '
        function run(s, i,   c) { c = substr(s, i, 1); return c ~ /[0-9]/ }
        BEGIN {
            i = 1; j = 1
            while (i <= length(a) && j <= length(b)) {
                if (run(a, i) && run(b, j)) {
                    x = ""; while (i <= length(a) && run(a, i)) x = x substr(a, i++, 1)
                    y = ""; while (j <= length(b) && run(b, j)) y = y substr(b, j++, 1)
                    if (x + 0 != y + 0) { print (x + 0 < y + 0) ? -1 : 1; exit }
                } else {
                    x = substr(a, i++, 1); y = substr(b, j++, 1)
                    if (x != y) { print (x < y) ? -1 : 1; exit }
                }
            }
            if (i <= length(a)) print 1; else if (j <= length(b)) print -1; else print 0
        }'
}

# The release this kit was made from: VERSION.txt's first line "kit: ... (release <tag>)".
kit_version() {
    local first
    [[ -f $KIT/VERSION.txt ]] || return 0
    IFS= read -r first <"$KIT/VERSION.txt" || true
    [[ $first =~ \(release\ ([^\)]+)\) ]] && printf '%s\n' "${BASH_REMATCH[1]}"
}

# The kit's auto_update setting (data/coop-options.ini): ask (default), yes or no.
kit_auto_update() {
    local v
    v=$(sed -n 's/^[[:space:]]*auto_update[[:space:]]*=[[:space:]]*\([A-Za-z]*\).*/\1/p' "$DATA/coop-options.ini" 2>/dev/null | tail -n1)
    case ${v,,} in yes | no) printf '%s\n' "${v,,}" ;; *) echo ask ;; esac
}

# The built game: data/game/longshot. The kit builds without Longshot's packaged-builder layout (no
# bin/ and launcher script), so the game, its renderer (longshot_vk.so), SDL, our module, coop.ini and
# mods/ are in one folder that Longshot (host/hos_paths.h) and the module (its GameDir) both read.
kit_game_exe() { [[ -x $GAME/longshot && -f $GAME/image.bin ]] && printf '%s\n' "$GAME/longshot"; }

# Steam Input outside Steam (player report 202; the Windows kit's Get-KitSteamInputHint): with Steam open and the game
# not started by Steam, Steam gives a Steam Controller (or a pad Steam Input runs) its desktop layout, a mouse and
# keyboard. Steam sets SteamGameId, SteamAppId, SteamClientLaunch or SteamOverlayGameId for what it starts (a non-Steam
# game too). Says the warning, never stops. $1: the "Steam is running" check (tests), else kit_steam_running.
kit_steam_running() {
    local p c
    for p in /proc/[0-9]*/comm; do
        read -r c <"$p" 2>/dev/null && [[ $c == steam ]] && return 0
    done
    return 1
}
kit_steam_input_hint() {
    local n v
    for n in SteamGameId SteamAppId SteamClientLaunch SteamOverlayGameId; do
        v=${!n-}
        [[ -n ${v//[[:space:]]/} ]] && return 0
    done
    "${1:-kit_steam_running}" 2>/dev/null || return 0
    say 'Steam is open, but this game was not started from Steam. A Steam Controller (or a pad Steam Input runs) then works as a mouse and keyboard, not as a controller.'
    say '  To play with it: start start-squadala.sh from Steam (add it as a non-Steam game) with a gamepad controller layout, or turn Steam Input off for that pad.'
    return 0
}

# Is this kit's game running? (a process whose program is data/game/longshot, or Squadala's game on Longshot 4:
# longshot-game in the folder install.json names)
kit_game_running() {
    local exe= v4= p now
    [[ -e $GAME/longshot ]] && exe=$(readlink -f "$GAME/longshot")
    v4=$(squadala_game_dir) && v4=$(readlink -f "$v4/longshot-game" 2>/dev/null) || v4=
    [[ -n $exe$v4 ]] || return 1
    for p in /proc/[0-9]*; do
        now=$(readlink "$p/exe" 2>/dev/null) || continue
        [[ -n $now && ($now == "$exe" || $now == "$v4") ]] && return 0
    done
    return 1
}

# fix-519 3.3 item 2 (design-longshot4-p4 2.9 P-B "Kit writer"), the twin of the Windows kit's scripts/kit-v4-home.ps1:
# on Longshot v4 the module's one home is <version>/squadala/ and the game's own start merge looks there FIRST for
# coop-kit.txt (one line: the kit's folder, the one with tools/puppet_pack/merge_tables.py, here data/). Written at
# every start, only when it says another folder, so a moved kit is found at the next start. Never fails the start.
kit_v4_squadala_homes() {   # every <Squadala home>/longshot-*/squadala/ that exists; $1: the home (default squadala_home)
    local home=${1:-$(squadala_home)} d
    [[ -d $home ]] || return 0
    for d in "$home"/longshot-*/squadala; do
        [[ -d $d ]] && printf '%s\n' "$d"
    done
    return 0
}
kit_write_coop_kit_file() {   # $1: the kit folder; the homes on stdin (one a line). Prints each file written.
    local kit h f line
    kit=$(cd "$1" 2>/dev/null && pwd) || return 0
    line=$kit
    while IFS= read -r h; do
        [[ -n $h ]] || continue
        f=$h/coop-kit.txt
        [[ -f $f && $(cat "$f" 2>/dev/null) == "$line" ]] && continue
        if printf '%s\n' "$line" > "$f.tmp" 2>/dev/null && mv -f "$f.tmp" "$f" 2>/dev/null; then
            printf '%s\n' "$f"
        else
            rm -f "$f.tmp" 2>/dev/null
        fi
    done
    return 0
}

# --- The player's Longshot 4 (design-longshot4-install, phase I3) --------------------------------------------------
# The Linux twin of kit-paths.ps1: every Linux kit script asks these functions where Longshot's things are, and no
# script spells a path of Longshot's itself. Everything here only READS the player's Longshot.

# json_str FILE KEY: the first string value of "KEY" in a JSON file (one key, no python3 needed). Fails when the file
# or the key is not there.
json_str() {
    local v
    [[ -f $1 ]] || return 1
    v=$(tr '\r\n' '  ' <"$1" | grep -oE "\"$2\"[[:space:]]*:[[:space:]]*\"([^\"\\\\]|\\\\.)*\"" | head -n1)
    [[ -n $v ]] || return 1
    v=${v#*:}
    v=${v#*\"}
    printf '%s\n' "${v%\"}" | sed 's/\\\(["\\/]\)/\1/g'
}

# longshot_data_home: where a launcher installed for this user keeps versions/ and profiles/.
longshot_data_home() {
    local d=${XDG_DATA_HOME-}
    [[ $d == /* ]] || d=$HOME/.local/share   # (the XDG rule: a relative or empty value is ignored)
    printf '%s\n' "$d/longshot"
}

# longshot_program DIR: the program in a version folder or a standalone folder: the one longshot_release.json names,
# else Longshot. Fails when there is none.
longshot_program() {
    local name
    name=$(json_str "$1/longshot_release.json" program) && [[ $name != */* ]] || name=Longshot
    [[ -f $1/$name ]] && printf '%s\n' "$1/$name"
}

# longshot_info PROGRAM: what the program says about itself ('info --output text': JSON, indented by two spaces a
# level). Fails when it cannot be run or does not answer. The file is theirs: never made executable here.
longshot_info() {
    local out
    local -a limit=()
    [[ -x $1 ]] || return 1
    command -v timeout >/dev/null 2>&1 && limit=(timeout 60)
    out=$(${limit[@]+"${limit[@]}"} "$1" info --output text </dev/null 2>/dev/null) || return 1
    [[ $out == *'"platform"'* ]] && printf '%s\n' "$out"
}

# longshot_info_get INFO KEY [OBJECT]: the string KEY of longshot_info's answer, at the top or inside OBJECT.
longshot_info_get() {
    printf '%s\n' "$1" | KEY=$2 OBJECT=${3-} awk '
        BEGIN { key = ENVIRON["KEY"]; object = ENVIRON["OBJECT"]; pad = object == "" ? "  " : "    "; inside = object == "" }
        { sub(/\r$/, "") }
        object != "" && index($0, "  \"" object "\": {") == 1 { inside = 1; next }
        object != "" && inside && /^  }/ { inside = 0 }
        inside && index($0, pad "\"" key "\": \"") == 1 {
            v = substr($0, length(pad key) + 6); sub(/",?$/, "", v); print v; found = 1; exit
        }
        END { exit !found }' | sed 's/\\\(["\\/]\)/\1/g'
    return "${PIPESTATUS[1]}"
}

# longshot_instance DIR: the launcher-instance.json beside the program, when it is a format this kit reads (1).
longshot_instance() {
    local f=$1/launcher-instance.json format
    [[ -f $f ]] || return 1
    format=$(tr '\r\n' '  ' <"$f" | sed -n 's/.*"format"[[:space:]]*:[[:space:]]*\([0-9]*\).*/\1/p')
    [[ -z $format || $format == 1 ]] && printf '%s\n' "$f"
}

# longshot_cache DIR: the folder LONGSHOT_CACHE must name for the program in DIR (a wrong one builds from cold and
# says nothing). In Longshot's order: launcher-instance.json's cache as written; a portable launcher's
# Longshot/cache; a standalone folder's own cache/ with something in it; the per-user cache.
longshot_cache() {
    local dir=${1%/} f v x
    if f=$(longshot_instance "$dir") && v=$(json_str "$f" cache) && [[ -n $v ]]; then
        printf '%s\n' "$v"
    elif [[ $dir == */Longshot/data/versions/* ]]; then
        printf '%s\n' "${dir%/data/versions/*}/cache/longshot-builder"
    elif [[ -d $dir/cache && -n $(ls -A "$dir/cache" 2>/dev/null) ]]; then
        printf '%s\n' "$dir/cache"
    else
        x=${XDG_CACHE_HOME-}
        [[ $x == /* ]] || x=$HOME/.cache
        printf '%s\n' "$x/longshot/longshot-builder"
    fi
}

# --- Squadala's own places on Longshot 4 (the Linux twin of kit-paths.ps1 Get-KitV4Home / Get-KitV4Layout) -----------

# SQUADALA_HOME, else the folder <data home>/squadala-home.txt names (a home the start put on the file system of the
# player's Longshot or kit: longshot-install.sh squadala_home_place, fix-disk-path-follows-longshot-0142), else
# <data home>/squadala (~/.local/share/squadala)
squadala_default_home() { local d; d=$(longshot_data_home); printf '%s\n' "${d%/longshot}/squadala"; }
squadala_home_pointer() { local d; d=$(longshot_data_home); printf '%s\n' "${d%/longshot}/squadala-home.txt"; }
squadala_home() {
    local h=${SQUADALA_HOME-} p
    if [[ $h != /* ]]; then
        h=
        p=$(squadala_home_pointer)
        if [[ -f $p ]]; then IFS= read -r h <"$p" || true; h=${h%$'\r'}; fi
        [[ $h == /* ]] || h=$(squadala_default_home)
    fi
    printf '%s\n' "${h%/}"
}

squadala_install_get() { json_str "$(squadala_home)/install.json" "$1"; }   # KEY: of install.json (longshot-install.sh)

squadala_profile_dir() { printf '%s\n' "$(squadala_home)/profile"; }

# squadala_game_dir: the game folder of the last good build. Fails when there is none.
squadala_game_dir() {
    local d
    d=$(squadala_install_get game_dir) && [[ -n $d && -d $d ]] && printf '%s\n' "$d"
}

# squadala_info PROGRAM PROFILE CACHE: the program's 'info' for one profile (its build folder).
squadala_info() {
    local out
    local -a limit=()
    command -v timeout >/dev/null 2>&1 && limit=(timeout 60)
    out=$(LONGSHOT_CACHE=$3 ${limit[@]+"${limit[@]}"} "$1" info --profile "$2" --output text </dev/null 2>/dev/null) || return 1
    [[ $out == *'"platform"'* ]] && printf '%s\n' "$out"
}

# squadala_log_dir GAMEDIR, squadala_crash_dir GAMEDIR: where a v4 game folder keeps its logs and crash records.
squadala_log_dir() {
    if [[ -f $1/data/image.bin ]]; then printf '%s\n' "$1/diagnostics/logs"; else printf '%s\n' "$1/logs"; fi
}
squadala_crash_dir() {
    if [[ -d $1/diagnostics ]]; then printf '%s\n' "$1/diagnostics/bug-reports/pending"; else printf '%s\n' "$1/bug-reports/pending"; fi
}

# --- JSON without python3 -------------------------------------------------------------------------------------------

# json_flat FILE: every string, number and word of a JSON file as 'a/b/0<TAB>value' lines. Fails with no file.
json_flat() {
    [[ -f $1 ]] || return 1
    tr '\r\n\t' '   ' <"$1" | grep -oE '"([^"\\]|\\.)*"|[][{}:,]|[^][{}:," ]+' | awk '
        $0 == "{" { d++; list[d] = 0; want = 1; next }
        $0 == "[" { d++; list[d] = 1; key[d] = 0; want = 0; next }
        $0 == "}" || $0 == "]" { d--; want = 0; next }
        $0 == ":" { want = 0; next }
        $0 == "," { if (list[d]) key[d]++; else want = 1; next }
        {
            v = $0
            if (substr(v, 1, 1) == "\"") v = substr(v, 2, length(v) - 2)
            if (want) { key[d] = v; next }
            p = key[1]
            for (i = 2; i <= d; i++) p = p "/" key[i]
            print p "\t" v
        }' | sed 's/\\\(["\\/]\)/\1/g'
}

# json_flat_get FLAT PATH: the value at PATH in json_flat's lines; nothing when it is not there.
json_flat_get() {
    printf '%s\n' "$1" | P=$2 awk -F '\t' '$1 == ENVIRON["P"] { print $2; exit }'
}

json_esc() {   # TEXT: as the inside of a JSON string
    local s=${1//\\/\\\\}
    printf '%s' "${s//\"/\\\"}"
}
