#!/usr/bin/env bash
# What start-squadala.sh does (the Linux twin of the Windows kit's scripts/start.ps1):
#   1. checks this PC and the kit folder (each problem said in plain words, with what to do)
#   2. offers a new co-op version when there is one (data/coop-options.ini auto_update: ask, yes, no)
#   3. builds the game once from your game file (scripts/build.sh), or brings it up to date
#   4. starts the game; Host and Join are in its menu (the Multiplayer tab)
# A kit with scripts/squadala-builders.json does 3 on the player's Longshot 4 instead (scripts/longshot-install.sh):
# Squadala's own program and profile, built on their builder cache; their Longshot is only read.
#
#   bash start-squadala.sh                     all of the above
#   bash start-squadala.sh --game FILE.nup     the game file, no question (also --exefs, --rebuild, --jobs N)
#   bash start-squadala.sh --choose-game       another game file: the .nup files found on this PC in a numbered list,
#                                              or one dragged in; kept for the next starts (Longshot 4 kits)
#   bash start-squadala.sh --dlss              NVIDIA DLSS: asks for NVIDIA's license once, builds the game with it
#                                              (--no-dlss: without it again)
#   bash start-squadala.sh --fsr4              AMD FSR 4 and its native AA: builds the game with it (--no-fsr4: without
#                                              it again; AMD's Linux library is yours to put beside the game)
#   bash start-squadala.sh --no-update         no update check this time
#   bash start-squadala.sh --local 2|3|4       local co-op on this PC: a game window and a controller per player, game 1
#                                              hosts, the others join it (start-squadala-local-coop.sh; Longshot 4 kits)
#   bash start-squadala.sh --logs              collect the logs for a bug report, start nothing
#   bash start-squadala.sh --pack              make the puppet pack again (how you see the others), start nothing
#   bash start-squadala.sh --problem-reports send|nosend|on|off|note-on|note-off   send problem reports after games
#                                              (or not); local ones at each start; off: both; note-off: no "What happened?"
# Started without a terminal (Steam's Game Mode, a desktop shortcut) it asks nothing: an update is
# left for the next start from a terminal, and a game that is not built yet is said in a dialog.
set -euo pipefail
. "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
# The kit's layout: KIT_TOP is the kit folder (start-squadala.sh, collect-logs.sh, Tools/, "Squadala files"), KIT its
# "Squadala files" (an older kit: both the same folder).
. "$(dirname "${BASH_SOURCE[0]}")/kit-layout.sh"

no_update=0 pack_only=0 build_args=()
# A restart from the game's menu (rows 472 + 473, reports/design-restart-472.md; the game's host/hos_relaunch.c, patch
# 0072): the game exits with restart_code and this script starts itself again with its own arguments, without the
# one-time ones (a game file, a rebuild, the pack, logs, problem-report answers, the check, and --no-update: a restart
# looks for an update as a start does).
restart_code=75   # (hookshot/src/hos_coop_restart.h HOS_COOP_RESTART_EXIT_CODE)
restart_args=() skip_next=0
for a in "$@"; do
    if ((skip_next)); then skip_next=0; continue; fi
    case $a in
        --game | --exefs | --problem-reports) skip_next=1 ;;
        --rebuild | --pack | --logs | --check-only | --no-update | --choose-game) ;;
        *) restart_args+=("$a") ;;
    esac
done
while (($#)); do
    case $1 in
        --no-update) no_update=1 ;;
        --logs) exec bash "$KIT/scripts/collect-logs.sh" ;;
        --pack) pack_only=1 ;;
        --game | --exefs | --jobs) build_args+=("$1" "${2-}"); shift ;;
        --rebuild | --check-only | --dlss | --no-dlss | --fsr4 | --no-fsr4) build_args+=("$1") ;;
        --choose-game) build_args+=("$1") ;;   # (Longshot 4: longshot-install.sh; the 0.13 build: build.sh says so)
        --local)   # (start-squadala-local-coop.sh sets OOT_COOP_LOCAL_PLAYERS itself; exported, so an update's restart keeps it)
            case ${2-} in 2 | 3 | 4) export OOT_COOP_LOCAL_PLAYERS=$2 ;; *) fail 'Use: --local 2, 3 or 4' ;; esac
            shift ;;
        --problem-reports)
            pr_py=$DATA/builder/image/usr/python/bin/python3
            [[ -x $pr_py ]] || pr_py=$(command -v python3 || true)
            [[ -n $pr_py ]] || fail 'Problem reports need Python 3 (python3), which this PC does not have.'
            case ${2-} in send | nosend | on | off | note-on | note-off) ;; *) fail 'Use: --problem-reports send, nosend, on, off, note-on or note-off' ;; esac
            exec "$pr_py" -I -B "$KIT/scripts/problem_report.py" --kit "$KIT" "$2" ;;
        -h | --help) awk 'NR > 1 { if (!/^#/) exit; sub(/^# ?/, ""); print }' "${BASH_SOURCE[0]}"; exit 0 ;;   # (the whole header)
        *) fail "Unknown option: $1 (bash start-squadala.sh --help lists them)" ;;
    esac
    shift
done

# A new zip unzipped over an older kit, or an update that stopped half-way: the folder is tidied first (kit-layout.sh;
# the player's data/game, saves, settings and logs move into "Squadala files", nothing of theirs is deleted).
[[ $KIT == "$KIT_TOP" ]] || kit_layout_tidy_at_start "$KIT_TOP"

# Without a terminal, what is said goes to data/logs/start.log too.
mkdir -p "$LOGS" 2>/dev/null || true
if ! kit_tty && [[ -w $LOGS ]]; then
    exec > >(tee -a "$LOGS/start.log") 2>&1
    say "--- $(date '+%Y-%m-%d %H:%M:%S') start without a terminal"
fi

# --- 1: this PC and this folder -----------------------------------------------------------------
[[ $(id -u) != 0 ]] || fail 'Do not start this as root (no sudo): start it as yourself.'
[[ $(uname -s) == Linux ]] || fail 'This is the Linux kit. On Windows, take the Windows zip.'
[[ $(uname -m) == x86_64 ]] || fail "This kit is for 64-bit x86 PCs (this one is $(uname -m))."
glibc=$(getconf GNU_LIBC_VERSION 2>/dev/null | awk '{ print $2 }') || glibc=''
if [[ -n $glibc && $(kit_version_compare "v$glibc.0" v2.35.0) == -1 ]]; then
    fail "This Linux is too old (glibc $glibc; the game needs 2.35 or newer: Ubuntu 22.04, Debian 12, Fedora 36, SteamOS 3 or newer)."
fi
[[ -f $DATA/longshot/PIN && -f $KIT/scripts/build.sh ]] ||
    fail 'Files of the kit are missing. Unzip the whole zip again (not only start-squadala.sh).'
case $KIT in
    /tmp/* | /var/tmp/* | */.cache/*) [[ ! -d $DATA/game ]] &&
        fail "This kit is in a temporary folder ($KIT): it would be lost. Unzip it to a folder of your own (for example ~/Squadala) and start it there." ;;
esac
touch "$DATA/.write-test" 2>/dev/null && rm -f "$DATA/.write-test" ||
    fail "This folder is read-only for you ($KIT). Unzip the kit to a folder of your own (for example ~/Squadala)."
missing=()
command -v curl >/dev/null 2>&1 || command -v wget >/dev/null 2>&1 || missing+=('curl')
for c in sha256sum find sed awk df; do command -v "$c" >/dev/null 2>&1 || missing+=("$c"); done
((${#missing[@]} == 0)) || fail "Missing on this PC: ${missing[*]}. Install it with your system's package manager (for example: sudo apt install ${missing[*]}), then start again."
# Row 433 (Bazzite, Mesa RADV working, warned all the same): under pipefail 'ldconfig -p | grep -q' failed when grep
# stopped at its first match (ldconfig then dies of SIGPIPE), and one 'ls' of two patterns failed whenever either
# matched nothing (Fedora has /usr/lib64 alone). The whole cache read once, each place looked at on its own.
kit_has_vulkan() {
    local cache f
    cache=$(ldconfig -p 2>/dev/null || /sbin/ldconfig -p 2>/dev/null) || true
    [[ $cache == *libvulkan.so.1* ]] && return 0
    for f in /usr/lib*/libvulkan.so.1 /usr/lib/*/libvulkan.so.1 /lib*/libvulkan.so.1 /lib/*/libvulkan.so.1; do
        [[ -e $f ]] && return 0
    done
    return 1
}
if ! kit_has_vulkan; then
    warn 'no Vulkan driver found (libvulkan.so.1). The game needs Vulkan 1.3: install your graphics driver (Mesa or NVIDIA) and the Vulkan loader (Ubuntu: sudo apt install libvulkan1 mesa-vulkan-drivers).'
fi

# One start at a time for this kit.
if command -v flock >/dev/null 2>&1; then
    exec 9>"$DATA/.start.lock"
    flock -n 9 || fail 'This kit is starting already (another window). Wait for it, or close it first.'
fi
kit_game_running && fail 'The game of this kit is running already. Switch to its window (or close it first).'

v4=0
if [[ -f $KIT/scripts/squadala-builders.json && -f $KIT/scripts/longshot-install.sh ]]; then
    . "$KIT/scripts/longshot-find.sh"
    . "$KIT/scripts/longshot-install.sh"
    squadala_builders "$KIT/scripts/squadala-builders.json" && v4=1
fi

# --pack (boredhermit: "it can't build the puppet independently anymore"): the pack made again, nothing else. Its stamp
# goes, so build.sh makes it whatever it was; the game's own build steps are skipped as on any start (nothing changed).
if ((pack_only)); then
    if ((v4)); then
        export SQUADALA_PACK_FRESH=1   # (Longshot 4: made whatever its stamp says by the install below, which stops before the game)
        no_update=1   # (no update check: its restart would start again without --pack, and the game would start)
    else
        [[ -n $(kit_game_exe) ]] || fail 'The game is not built yet: start start-squadala.sh (it builds the game and makes the puppet pack).'
        rm -f "$GAME/mods/contents/0400486024DEC000/coop-puppet/.coop-stamp" "$DATA/pack-asked.txt"   # (and asks again)
        OOT_COOP_PACK_FRESH=1 bash "$KIT/scripts/build.sh" "${build_args[@]}"   # (made, never put back from data/pack-variants)
        [[ -f $GAME/mods/contents/0400486024DEC000/coop-puppet/.coop-stamp ]] || fail 'The puppet pack was not made (said why above).'
        say 'Done: the puppet pack is made. Start start-squadala.sh to play.'
        exit 0
    fi
fi

# --- 2: a new co-op version ---------------------------------------------------------------------
# The menu and Steam entries follow the kit's start file (start-oot-coop.sh, the name up to v0.11.3, is gone from
# v0.11.4 on; an updater up to v0.11.3 removes it without moving the entries): every start, the update check or not.
bash "$KIT/scripts/update.sh" --tidy || true
mode=$(kit_auto_update)
if ((!no_update)) && [[ $mode != no ]] && [[ -z ${OOT_COOP_NO_UPDATE-} ]]; then
    status=$(KIT_QUIET_FETCH=1 bash "$KIT/scripts/update.sh" --status 2>/dev/null || true)
    case $status in
        'newer '* | unfinished)
            go=0
            if [[ $status == unfinished ]]; then go=1
            elif [[ $mode == yes ]]; then go=1
            elif kit_tty; then
                say "Co-op ${status#newer } is out (this kit: $(kit_version)). Every player needs the same version."
                read -r -t 60 -p 'Update now? Your saves and settings are kept. [Y/n] (type Y or N, then Enter; no answer in 60 s: yes) ' a || a=y
                [[ $a =~ ^[nN] ]] || go=1
            else
                say "Co-op ${status#newer } is out: start start-squadala.sh from a terminal to update."
            fi
            if ((go)); then
                set +e
                bash "$KIT/scripts/update.sh" --launch
                code=$?
                set -e
                ((code == 3)) && exec bash "$KIT_TOP/start-squadala.sh" --no-update "${build_args[@]}"
                ((code == 0)) || warn 'the update did not finish (said why above); starting this version.'
            fi ;;
        'failed '*) warn "no update check this time (${status#failed })." ;;
    esac
fi

# --- shared by both ways to the game ------------------------------------------------------------
# A menu entry once (Steam Deck: Steam's "Add a Non-Steam Game" lists it), for this kit. $1: its icon.
kit_menu_entry() {
    local apps entry q
    apps=${XDG_DATA_HOME:-$HOME/.local/share}/applications
    entry=$apps/oot-coop.desktop
    # (written again when it starts another kit or still has its name up to v0.11.3, "OoT Co-op")
    if [[ -d $(dirname "$apps") && -z ${OOT_COOP_NO_SHORTCUT-} ]] &&
        { ! grep -qF -- "$KIT_TOP/start-squadala.sh" "$entry" 2>/dev/null || grep -qx 'Name=OoT Co-op' "$entry" 2>/dev/null; }; then
        mkdir -p "$apps"
        # (the desktop entry spec: inside "...", \ " ` $ are escaped with a backslash)
        q=${KIT_TOP//\\/\\\\}; q=${q//\"/\\\"}; q=${q//\`/\\\`}; q=${q//\$/\\\$}
        {
            echo '[Desktop Entry]'
            echo 'Type=Application'
            echo 'Name=Squadala'
            echo 'Comment=Ocarina of Time co-op on Longshot: host or join in the game'
            echo "Exec=bash \"$q/start-squadala.sh\""
            echo "Path=$KIT_TOP"
            [[ -f $1 ]] && echo "Icon=$1"
            echo "StartupWMClass=squadala"
            echo 'Terminal=false'
            echo 'Categories=Game;'
        } >"$entry"
        say "A menu entry 'Squadala' was added (Steam Deck: add it to Steam with 'Add a Non-Steam Game')."
    fi
    # The local co-op entry (design-linux-local-coop phase 3): its setup questions as dialogs, then a game per player.
    entry=$apps/oot-coop-local.desktop
    if [[ -f $KIT_TOP/start-squadala-local-coop.sh && -d $(dirname "$apps") && -z ${OOT_COOP_NO_SHORTCUT-} ]] &&
        ! grep -qF -- "$KIT_TOP/start-squadala-local-coop.sh" "$entry" 2>/dev/null; then
        mkdir -p "$apps"
        q=${KIT_TOP//\\/\\\\}; q=${q//\"/\\\"}; q=${q//\`/\\\`}; q=${q//\$/\\\$}
        {
            echo '[Desktop Entry]'
            echo 'Type=Application'
            echo 'Name=Squadala Local Co-op'
            echo 'Comment=Ocarina of Time co-op on one PC: a game window and a controller per player'
            echo "Exec=sh \"$q/start-squadala-local-coop.sh\""
            echo "Path=$KIT_TOP"
            [[ -f $1 ]] && echo "Icon=$1"
            echo "StartupWMClass=squadala"
            echo 'Terminal=false'
            echo 'Categories=Game;'
        } >"$entry"
        say "A menu entry 'Squadala Local Co-op' was added (Steam Deck: in Desktop Mode; start Steam first so the controllers work)."
    fi
}

# (as Longshot's own builder/linux/longshot-launch: nothing of a launcher's environment goes in; its
# own update check is off, the kit's updater brings Longshot up to date with co-op)
kit_clean_env() {
    local v
    while IFS='=' read -r v _; do
        case $v in LONGSHOT_* | PYTHON* | APPDIR | APPIMAGE | ARGV0 | OWD | LD_LIBRARY_PATH) unset "$v" ;; esac
    done < <(env)
}

# the window: title "Squadala! v<release>" (VERSION.txt's release, as the Windows module's
# coop_window_brand.cpp; letters, digits and . - + _ only, else "Squadala!" alone), its class (the menu
# entry's StartupWMClass) and our logo as the icon longshot.png (Longshot reads these)
kit_window_env() {
    local title release
    title='Squadala!'
    release=$(kit_version) || release=   # (a kit made without --release names none)
    if [[ -n $release && ${#release} -le 32 && $release =~ ^[A-Za-z0-9.+_-]+$ ]]; then
        [[ $release == [0-9]* ]] && release="v$release"
        title="Squadala! $release"
    fi
    export HOS_WINDOW_TITLE=$title HOS_WM_CLASS=squadala
}

# Not exec'd: once the game closes (a crash too), its problems are sent unless the player said no (problem_report.py
# after-game-bg starts it on its own and returns at once; nothing waits for the upload).
# 9>&-: the game and everything after it get no copy of the start lock's file (fd 9): a background report still running
# after a restart from the game's menu would hold the lock, and the start after it would say "starting already".
# kit_run_game COMMAND...: runs the game and ends this script with it.
kit_run_game() {
    local code
    code=0
    # (the game's output log, appended each start: over 20 MB it becomes game-output.1.log, so --logs stays quick)
    if [[ -f $LOGS/game-output.log ]] && (($(stat -c %s -- "$LOGS/game-output.log" 2>/dev/null || echo 0) > 20971520)); then
        mv -f -- "$LOGS/game-output.log" "$LOGS/game-output.1.log" 2>/dev/null || true
    fi
    # (fix-deck-no-mp-menu: where this game's output starts, so whether co-op was in it is read after it)
    local coop_from=0 coop_stamp=$LOGS/.game-start
    if ((${v4:-0})); then
        coop_from=$(stat -c %s -- "$LOGS/game-output.log" 2>/dev/null) || coop_from=0
        : >"$coop_stamp" 2>/dev/null || true
    fi
    if kit_tty; then
        # Row 433: from a terminal the game logs to the terminal alone (Longshot writes logs/longshot_log.txt only when its
        # stderr goes nowhere: host/hos_main.c, a tty is the console), so --logs found no game log. The same lines into
        # data/logs/game-output.log too, as without a terminal. tee -i: Ctrl+C stops the game, not the copy of its last lines;
        # warn-nopipe: a log that cannot be written (a full disk) never stops the game's own output.
        if [[ -w $LOGS ]] && tee --output-error=warn-nopipe </dev/null >/dev/null 2>&1; then
            say "--- $(date '+%Y-%m-%d %H:%M:%S') the game, from a terminal" >>"$LOGS/game-output.log"
            "$@" > >(exec 9>&-; tee -i --output-error=warn-nopipe -a "$LOGS/game-output.log") 2>&1 9>&- || code=$?
            wait "$!" 2>/dev/null || true   # (the copy's last lines before the problem report and the exit)
        else
            "$@" 9>&- || code=$?
        fi
    else
        "$@" >>"$LOGS/game-output.log" 2>&1 9>&- || code=$?
    fi
    if [[ -n $py && -f $KIT/scripts/problem_report.py ]] && grep -qs '"send": "on"' "$LOGS/problem-send.json"; then
        "$py" -I -B "$KIT/scripts/problem_report.py" --kit "$KIT" after-game-bg >/dev/null 2>&1 9>&- || true
    fi
    if ((${v4:-0} && code != restart_code)); then
        squadala_coop_after_game "$LOGS" "$coop_from" "$coop_stamp" "$(squadala_game_dir || true)"
    fi
    rm -f -- "$coop_stamp"
    if ((code == restart_code)); then
        say "The game's menu asked for a restart: start-squadala.sh starts again${restart_args[*]:+ (${restart_args[*]})}."
        # (the lock let go and its file closed, so the start below takes it anew as at any start)
        if command -v flock >/dev/null 2>&1; then flock -u 9 2>/dev/null || true; fi
        exec 9>&-
        cd "$KIT"
        export SQUADALA_RESTART=1   # (squadala_shader_retry: no shader retry on a restart from the game)
        exec bash "$KIT_TOP/start-squadala.sh" "${restart_args[@]}"
    fi
    exit "$code"
}

# --- 3 and 4 on the player's Longshot 4 ----------------------------------------------------------
if ((v4)); then
    kit_clean_env
    squadala_coop_last_say "$LOGS"
    install_args=()
    for ((i = 0; i < ${#build_args[@]}; i++)); do
        case ${build_args[i]} in
            --game) install_args+=(--game "${build_args[i + 1]}"); i=$((i + 1)) ;;
            --rebuild) install_args+=(--repair) ;;
            --choose-game) install_args+=(--choose-game) ;;
            --dlss | --no-dlss) install_args+=("${build_args[i]}") ;;   # (NVIDIA DLSS: longshot-install.sh squadala_upscaler_args)
            --exefs | --jobs) i=$((i + 1)) ;;
            --check-only) exit 0 ;;
            *) warn "${build_args[i]} does nothing on Longshot 4." ;;
        esac
    done
    squadala_install "$KIT" ${install_args[@]+"${install_args[@]}"} || fail 'The game is not ready (said why above).'
    if ((pack_only)); then
        ((${SQUADALA_PACK_MADE-0})) || fail 'The puppet pack was not made (said why above).'
        say 'Done: the puppet pack is made and the game is built with it. Start start-squadala.sh to play.'
        exit 0
    fi
    kit_menu_entry "$DATA/squadala-icon.png"
    py=$(command -v python3 || true)
    if [[ -n $py && -f $KIT/scripts/problem_report.py ]]; then
        "$py" -I -B "$KIT/scripts/problem_report.py" --kit "$KIT" at-start || true
    fi
    case ${OOT_COOP_LOCAL_PLAYERS-} in
        2 | 3 | 4) step "Starting local co-op: $OOT_COOP_LOCAL_PLAYERS games, game 1 hosts and the others join it" ;;
        *) step 'Starting the game: Host or Join in its menu (Multiplayer)' ;;
    esac
    export LONGSHOT_NO_UPDATE_CHECK=1 OOT_COOP_KIT=$DATA LONGSHOT_CACHE=$SQUADALA_CACHE
    kit_window_env
    kit_steam_input_hint
    # Your own Link's tunic files in the profile's co-op pack (as below for 0.13, and the Windows v4 start's
    # Set-SquadalaSelfTunic): without the own tile the game's start merge leaves a mod's Link models on the game's
    # shared tunic and your colour never shows on your own Link (owner5c symptom 2).
    v4_pack=$SQUADALA_PROFILE/mods/coop-puppet
    # (fix-v4-pack-missing-0141: no whole pack -> why, for the game's log: its "no puppet pack at ..." line says it)
    if [[ -f $v4_pack/coop_puppet.json ]]; then
        unset SQUADALA_PACK_WHY
    else
        export SQUADALA_PACK_WHY=${SQUADALA_PACK_WHY:-no pack in place after the pack step (none made this start)}
    fi
    v4_py=$(command -v python3 || true)
    if [[ -f $v4_pack/coop_puppet.json && -n $v4_py && -f $DATA/tools/puppet_pack/self_tunic.py ]]; then
        own=$("$v4_py" -I -B "$DATA/tools/puppet_pack/self_tunic.py" --pack "$v4_pack" --options "$DATA/coop-options.ini" \
            2>/dev/null) || own=''
        if [[ -n $own ]]; then
            export LICHII_COOP_SELF_TUNIC=$own
            say "Your Link: the $own tunic files in the co-op pack (your coop-options.ini color is painted on in the game)."
        else
            unset LICHII_COOP_SELF_TUNIC
        fi
    fi
    # Local co-op (design-linux-local-coop P1): 2 to 4 games of this build, each its own profile and controller, game 1
    # hosting (scripts/local-coop.sh). Asked for only by start-squadala-local-coop.sh / --local / OOT_COOP_LOCAL_PLAYERS:
    # a solo start never comes in here. Steam Deck's Game Mode shows one window at a time: the solo game there.
    # Memory for the games about to start (lib.sh kit_memory_problem): one line, never a stop. Game Mode: one game.
    mem_games=1
    case ${OOT_COOP_LOCAL_PLAYERS-} in 2 | 3 | 4) [[ ${XDG_CURRENT_DESKTOP-} == *[Gg]amescope* ]] || mem_games=$OOT_COOP_LOCAL_PLAYERS ;; esac
    mem_line=$(kit_memory_problem "$mem_games") || mem_line=''
    [[ -z $mem_line ]] || warn "$mem_line"
    export OOT_COOP_KIT_START=1
    if [[ -f $KIT/scripts/local-coop.sh ]]; then
        . "$KIT/scripts/local-coop.sh"
        if local_n=$(local_coop_wanted); then
            if local_coop_gamescope; then
                warn 'Local co-op on one Steam Deck needs Desktop Mode (or a docked screen in Desktop Mode): Game Mode shows one game window at a time. This start opens one game.'
            else
                code=0 LOCAL_COOP_SOLO=
                local_coop_start "$local_n" || code=$?
                if [[ -z $LOCAL_COOP_SOLO ]]; then   # (LOCAL_COOP_SOLO=1: it said why it could not start; the solo game below)
                    if [[ -n $py && -f $KIT/scripts/problem_report.py ]] && grep -qs '"send": "on"' "$LOGS/problem-send.json"; then
                        "$py" -I -B "$KIT/scripts/problem_report.py" --kit "$KIT" after-game-bg >/dev/null 2>&1 9>&- || true
                    fi
                    exit "$code"
                fi
            fi
        fi
    fi
    export OOT_COOP_RESTART_LOOP=1
    cd "${SQUADALA_PROGRAM%/*}"
    kit_run_game "$SQUADALA_PROGRAM" play --profile "$SQUADALA_PROFILE" --output user
fi

# --- 3: the game, built once --------------------------------------------------------------------
if [[ -z $(kit_game_exe) ]] && kit_tty; then
    say ''
    say 'First start: co-op builds the game on this PC from your own game file. This happens once,'
    say 'takes 15 to 60 minutes and about 60 GB free space, and needs the internet for Longshot'"'"'s tools.'
fi
bash "$KIT/scripts/build.sh" "${build_args[@]}"
for a in "${build_args[@]}"; do [[ $a == --check-only ]] && exit 0; done
exe=$(kit_game_exe) || fail 'The game is not built (said why above).'
kit_menu_entry "$GAME/longshot.png"

# --- 4: the game --------------------------------------------------------------------------------
# Your own Link's tunic files on every start, as on Windows (kit-paths.ps1 Set-KitSelfTunic -Painted;
# colour-agree): tools/puppet_pack/self_tunic.py puts green's in when the pack has coop_look/green.bin (the
# module paints your exact colour on them), else your colour's, read as the module reads it.
pack=$GAME/mods/contents/0400486024DEC000/coop-puppet
py=$DATA/builder/image/usr/python/bin/python3
[[ -x $py ]] || py=$(command -v python3 || true)
self_tunic_step() {
    if [[ -f $pack/coop_puppet.json && -n $py && -f $DATA/tools/puppet_pack/self_tunic.py ]]; then
        own=$("$py" -I -B "$DATA/tools/puppet_pack/self_tunic.py" --pack "$pack" --options "$DATA/coop-options.ini" \
            --coop-ini "$GAME/coop.ini" 2>/dev/null) || own=''
        [[ $own == green ]] && say "Your Link: the green tunic files; your coop-options.ini color is painted on in the game."
        [[ -n $own && $own != green ]] && say "Your Link: the $own tunic (coop-options.ini color)."
    fi
    return 0   # (set -e: the && test above is false for green, which must not end the start)
}
self_tunic_step
# #48: one size table for the game (a seed from OOTRR's website has its own, without the puppet pack's entries):
# tools/puppet_pack/merge_tables.py, as the Windows kit's Invoke-KitSizeTableMerge. Never stops the start.
start_merge() {
    [[ -f $DATA/tools/puppet_pack/merge_tables.py && -d $GAME/mods ]] || return 0
    if [[ -n $py ]]; then
        "$py" -I -B "$DATA/tools/puppet_pack/merge_tables.py" --mods "$GAME/mods" --romfs "$GAME/romfs" 2>&1 | sed 's/^/  /' || true
        fill_kept_seed_notes   # (row 474: seeds kept this start get the tables as merged now; lib.sh says when a note stays empty)
    else
        say "  Size tables: not merged (no Python): with a mod that has its own size table, the other players can't be shown."
    fi
}
# fix-519 3.3 item 2: the kit's folder in each v4 module home, where the game's own start merge looks first (lib.sh).
while IFS= read -r kit_file; do say "The game's start merge finds this kit: $kit_file"; done < <(kit_v4_squadala_homes | kit_write_coop_kit_file "$DATA")
start_merge
# Co-op's Characters tab's code goes with its files (build.sh charsel_native_sync, which merged first and kept what it
# saw in data/charsel-parked.txt): when this merge, after the pack step, parked them or put them back otherwise (a pack
# made in this build), the game is built again for the menus it will read (its code over the game's own menus said
# MsgNotFound on slot 0, no Map tab, L dead). Twice at most.
for _ in 1 2; do
    [[ -n $py && -f $DATA/charsel-parked.txt ]] || break
    now=$("$py" -I -B -c 'import sys; sys.path.insert(0, sys.argv[1])
from puppet_pack.merge_tables import charsel_native_parked
print(1 if charsel_native_parked(sys.argv[2]) else 0)' "$DATA/tools" "$pack" 2>/dev/null) || break
    [[ $now == "$(cat "$DATA/charsel-parked.txt")" ]] && break
    say "Co-op's Characters tab: its menu files were $( ((now)) && echo 'kept aside' || echo 'put back') just now, so the game is brought up to date with them."
    bash "$KIT/scripts/build.sh" "${build_args[@]}"
    self_tunic_step   # (a pack made again in that build: your tunic tile first, merge_self_models needs it: row 265)
    start_merge
done
# "Playing Squadala!" on Discord: the Squadala! application and this kit's release in longshot_options.ini
# (scripts/discord_status.py, as the Windows kit's Invoke-KitDiscordStatus). Never stops the start.
if [[ -n $py && -f $KIT/scripts/discord_status.py ]]; then
    "$py" -I -B "$KIT/scripts/discord_status.py" --options "$GAME/longshot_options.ini" --version-file "$KIT/VERSION.txt" 2>&1 |
        sed 's/^/  /' || true
fi
# Problem reports (scripts/problem_report.py, docs/problem-reports.md): asked once (Yes in 20 s or without a terminal; n is no):
# send the masked report of a game that had a co-op problem or a crash to the Squadala! team after it closes. With
# yes, the sessions since the last report are queued and sent in the background. Never stops the start.
if [[ -n $py && -f $KIT/scripts/problem_report.py ]]; then
    "$py" -I -B "$KIT/scripts/problem_report.py" --kit "$KIT" at-start || true
fi
step 'Starting the game: Host or Join in its menu (Multiplayer)'
[[ ${OOT_COOP_LOCAL_PLAYERS-} == [234] ]] &&
    warn 'Local co-op on Linux needs a Longshot 4 kit (the one with scripts/squadala-builders.json): this kit starts one game.'
kit_clean_env
export LONGSHOT_NO_UPDATE_CHECK=1 OOT_COOP_KIT=$DATA
kit_window_env
[[ -f $DATA/squadala-icon.png ]] && cp -f -- "$DATA/squadala-icon.png" "$GAME/longshot.png" 2>/dev/null || true
kit_steam_input_hint   # (player report 202: a Steam Controller outside Steam; a warning only)
export OOT_COOP_KIT_START=1   # the marker the co-op module looks for (a game started by hand says to use start-squadala.sh)
export OOT_COOP_RESTART_LOOP=1   # (the game's menu Restart exits with restart_code: this script starts itself again)
cd "$GAME"
kit_run_game ./longshot
