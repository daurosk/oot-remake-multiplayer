#!/usr/bin/env bash
# What start-squadala.sh does (the Linux twin of the Windows kit's scripts/start.ps1):
#   1. checks this PC and the kit folder (each problem said in plain words, with what to do)
#   2. offers a new co-op version when there is one (data/coop-options.ini auto_update: ask, yes, no)
#   3. installs Squadala on your Longshot 4 (scripts/longshot-install.sh, design-longshot4-install I3): Squadala's own
#      program and profile, the game built on Longshot's builder cache from your game file; your Longshot is only read
#   4. starts the game; Host and Join are in its menu (the Multiplayer tab)
# The kit is Longshot 4 only (scripts/squadala-builders.json): the 0.13 build on this PC (Longshot 3's builder, the game in
# data/game) is gone from 0.15.0 on.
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
#   bash start-squadala.sh --report            report a problem to the Squadala team (a small window; the applications menu's
#                                              "Squadala - Report a problem" too), start nothing
#   bash start-squadala.sh --pack              make the puppet pack again (how you see the others), start nothing
#   bash start-squadala.sh --problem-reports send|nosend|on|off|note-on|note-off   send problem reports after games
#                                              (or not); local ones at each start; off: both; note-off: no "What happened?"
# Started without a terminal (Steam's Game Mode, a desktop shortcut) it asks nothing: a new version updates as with no
# answer in a terminal (yes; auto_update = no in data/coop-options.ini keeps it off), and a game that is not built yet
# is said in a dialog. Each start says what its update step did in one line (update: checked|skipped|failed: why),
# kept in data/logs/update-starts.txt (the newest 10), which problem reports carry.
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
        --rebuild | --pack | --logs | --logs-window | --report | --check-only | --no-update | --choose-game) ;;
        *) restart_args+=("$a") ;;
    esac
done
while (($#)); do
    case $1 in
        --no-update) no_update=1 ;;
        --logs) exec bash "$KIT/scripts/collect-logs.sh" ;;
        --logs-window)   # (the menu entry's "Make a full log zip": a terminal of its own, what it says stays readable)
            kit_open_terminal "$KIT/scripts/collect-logs.sh" && exit 0
            fail 'No terminal program found here: open a terminal in the kit folder and type:  bash collect-logs.sh' ;;
        --pack) pack_only=1 ;;
        --game | --exefs | --jobs) build_args+=("$1" "${2-}"); shift ;;
        --rebuild | --check-only | --dlss | --no-dlss | --fsr4 | --no-fsr4) build_args+=("$1") ;;
        --choose-game) build_args+=("$1") ;;   # (longshot-install.sh)
        --local)   # (start-squadala-local-coop.sh sets OOT_COOP_LOCAL_PLAYERS itself; exported, so an update's restart keeps it)
            case ${2-} in 2 | 3 | 4) export OOT_COOP_LOCAL_PLAYERS=$2 ;; *) fail 'Use: --local 2, 3 or 4' ;; esac
            shift ;;
        --problem-reports | --report)
            pr_py=$(squadala_home)/python/usr/python/bin/python3   # (longshot-install.sh squadala_builder_python's)
            [[ -x $pr_py ]] || pr_py=$DATA/builder/image/usr/python/bin/python3   # (a 0.13 kit's)
            [[ -x $pr_py ]] && squadala_python_fit "$pr_py" || pr_py=$(command -v python3 || true)
            [[ -n $pr_py ]] || fail 'Problem reports need Python 3 (python3), which this PC does not have.'
            [[ $1 != --report ]] || exec "$pr_py" -I -B "$KIT/scripts/problem_report.py" --kit "$KIT" player-form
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

# After an update this script is started in place of the one before (exec, below), with that one's start lock (fd 9)
# still open: closed before the copy below is started, which would hold the old lock for the whole start ("This kit is
# starting already", no game, after each update with no terminal: also from a kit whose own start.sh leaves it open).
exec 9>&-

# Without a terminal, what is said goes to data/logs/start.log too.
mkdir -p "$LOGS" 2>/dev/null || true
# The copy (tee) is a process of its own that bash does not wait for: at the end of the start (kit_start_log_wait,
# EXIT) its last lines are waited for, else a start that stopped (fail) ended before its words reached the file or
# window it was started with (fix-linux-start-lock-fd-0144: a check reading them at once missed them 1 time in 20; Steam
# ending the start's processes at once would cut them from start.log). (It is started before the start lock, fd 9,
# is opened: it never holds the lock.)
kit_start_log_wait() {
    local n=0
    exec >/dev/null 2>&1   # (this start's end of the copy's pipe closed: the copy reads to its end and ends)
    # (up to 2 s: a child that kept the pipe open must not hold the start up)
    while kill -0 "$1" 2>/dev/null && ((n < 40)); do sleep 0.05; n=$((n + 1)); done
}
if ! kit_tty && [[ -w $LOGS ]]; then
    exec > >(tee -a "$LOGS/start.log") 2>&1
    trap "kit_start_log_wait $!" EXIT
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
[[ -f $KIT/scripts/squadala-builders.json && -f $KIT/scripts/longshot-install.sh && -f $KIT/scripts/longshot-find.sh ]] ||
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

. "$KIT/scripts/longshot-find.sh"
. "$KIT/scripts/longshot-install.sh"
squadala_builders "$KIT/scripts/squadala-builders.json" ||
    fail "This kit's list of Squadala's Longshot program (scripts/squadala-builders.json) has no Linux one. Unzip the whole Linux zip again."

# --pack (boredhermit: "it can't build the puppet independently anymore"): the pack made again, nothing else: made
# whatever its stamp says by the install below, which stops before the game.
if ((pack_only)); then
    export SQUADALA_PACK_FRESH=1
    no_update=1   # (no update check: its restart would start again without --pack, and the game would start)
fi

# --- 2: a new co-op version ---------------------------------------------------------------------
# The menu and Steam entries follow the kit's start file (start-oot-coop.sh, the name up to v0.11.3, is gone from
# v0.11.4 on; an updater up to v0.11.3 removes it without moving the entries): every start, the update check or not.
bash "$KIT/scripts/update.sh" --tidy || true
# One line per start about the update step (rca-old-version-installs-0152): said, and kept in data/logs/update-starts.txt
# (the newest 10, with the UTC time and this kit's release) for problem_report.py. Never stops the start.
kit_update_line() {
    say "$1"
    {
        local f="$LOGS/update-starts.txt" v
        v=$(kit_version 2>/dev/null) || v=''
        mkdir -p "$LOGS" &&
        { [[ -f $f ]] && tail -n 9 "$f"; printf '%s UTC kit %s: %s\n' "$(date -u '+%Y-%m-%d %H:%M')" "${v:-?}" "$1"; } >"$f.new" &&
        mv -f "$f.new" "$f"
    } 2>/dev/null || true
}
mode=$(kit_auto_update)
if ((no_update)) || [[ -n ${OOT_COOP_NO_UPDATE-} ]]; then
    # (right after an update this start's line is written already: OOT_COOP_UPDATED_TO)
    [[ -n ${OOT_COOP_UPDATED_TO-} ]] ||
        kit_update_line "update: skipped: started with $( ((no_update)) && echo '--no-update or --pack' || echo 'OOT_COOP_NO_UPDATE set')"
elif [[ $mode == no ]]; then
    kit_update_line 'update: skipped: auto_update = no in data/coop-options.ini'
else
    status=$(KIT_QUIET_FETCH=1 bash "$KIT/scripts/update.sh" --status 2>/dev/null) || status="failed the check stopped (update.sh --status ended $?)"
    case $status in
        'newer '* | unfinished)
            go=0 to=${status#newer }
            [[ $status == unfinished ]] && to='the unfinished update'
            if [[ $status == unfinished ]]; then go=1
            elif [[ $mode == yes ]]; then go=1
            elif kit_tty; then
                say "Co-op $to is out (this kit: $(kit_version)). Every player needs the same version."
                read -r -t 60 -p 'Update now? Your saves and settings are kept. [Y/n] (type Y or N, then Enter; no answer in 60 s: yes) ' a || a=y
                [[ $a =~ ^[nN] ]] || go=1
                ((go)) || kit_update_line "update: skipped: $to is out; the player said no"
            else
                # (no terminal, Steam's Game Mode or a desktop shortcut: as no answer in a terminal, yes. Up to 0.15.1 it
                # waited for a start from a terminal, which such a player never makes: rca-old-version-installs-0152)
                say "Co-op $to is out (this kit: $(kit_version)): updating (auto_update = no in data/coop-options.ini turns this off)."
                go=1
            fi
            if ((go)); then
                was=$(kit_version 2>/dev/null) || was=''
                set +e
                bash "$KIT/scripts/update.sh" --launch
                code=$?
                set -e
                if ((code == 3)); then
                    kit_update_line "update: checked: updated from ${was:-?} to $to"
                    export OOT_COOP_UPDATED_TO=$to
                    exec bash "$KIT_TOP/start-squadala.sh" --no-update "${build_args[@]}"
                fi
                if ((code == 0)); then kit_update_line "update: skipped: $to is out; the updater changed nothing (said why above)"
                else
                    kit_update_line "update: failed: the update to $to ended $code (said why above)"
                    warn 'the update did not finish (said why above); starting this version.'
                fi
            fi ;;
        'failed '*)
            kit_update_line "update: failed: the check: ${status#failed }"
            warn "no update check this time (${status#failed })." ;;
        '')
            left=$(sed -n 's/^left=//p' "$KIT/stay-on-version.txt" 2>/dev/null | tr -d '\r' | head -n1) || left=''
            kit_update_line "update: checked: no newer release for this kit ($(kit_version 2>/dev/null || echo '?'))${left:+ (you went back on purpose from $left: stay-on-version.txt)}" ;;
        *) kit_update_line "update: failed: the check gave no answer it knows (${status:0:80})" ;;
    esac
fi

# --- the menu entry -----------------------------------------------------------------------------
# A menu entry once (Steam Deck: Steam's "Add a Non-Steam Game" lists it), for this kit. $1: its icon.
kit_menu_entry() {
    local apps entry q pre
    apps=${XDG_DATA_HOME:-$HOME/.local/share}/applications
    # SQUADALA_LAUNCH_PREFIX: what starts an entry's command inside the Nix flake's environment, as Exec= takes it
    # (flake.nix sets it; empty everywhere else)
    pre=${SQUADALA_LAUNCH_PREFIX:+$SQUADALA_LAUNCH_PREFIX }
    entry=$apps/oot-coop.desktop
    # (written again when it starts another kit, still has its name up to v0.11.3, "OoT Co-op", or lacks the prefix)
    if [[ -d $(dirname "$apps") && -z ${OOT_COOP_NO_SHORTCUT-} ]] &&
        { ! grep -qF -- "$KIT_TOP/start-squadala.sh" "$entry" 2>/dev/null || grep -qx 'Name=OoT Co-op' "$entry" 2>/dev/null ||
            { [[ -n $pre ]] && ! grep -qF -- "Exec=$pre" "$entry" 2>/dev/null; }; }; then
        mkdir -p "$apps"
        # (the desktop entry spec: inside "...", \ " ` $ are escaped with a backslash)
        q=${KIT_TOP//\\/\\\\}; q=${q//\"/\\\"}; q=${q//\`/\\\`}; q=${q//\$/\\\$}
        {
            echo '[Desktop Entry]'
            echo 'Type=Application'
            echo 'Name=Squadala'
            echo 'Comment=Ocarina of Time co-op on Longshot: host or join in the game'
            echo "Exec=${pre}bash \"$q/start-squadala.sh\""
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
        { ! grep -qF -- "$KIT_TOP/start-squadala-local-coop.sh" "$entry" 2>/dev/null ||
            { [[ -n $pre ]] && ! grep -qF -- "Exec=$pre" "$entry" 2>/dev/null; }; }; then
        mkdir -p "$apps"
        q=${KIT_TOP//\\/\\\\}; q=${q//\"/\\\"}; q=${q//\`/\\\`}; q=${q//\$/\\\$}
        {
            echo '[Desktop Entry]'
            echo 'Type=Application'
            echo 'Name=Squadala Local Co-op'
            echo 'Comment=Ocarina of Time co-op on one PC: a game window and a controller per player'
            echo "Exec=${pre}sh \"$q/start-squadala-local-coop.sh\""
            echo "Path=$KIT_TOP"
            [[ -f $1 ]] && echo "Icon=$1"
            echo "StartupWMClass=squadala"
            echo 'Terminal=false'
            echo 'Categories=Game;'
        } >"$entry"
        say "A menu entry 'Squadala Local Co-op' was added (Steam Deck: in Desktop Mode; start Steam first so the controllers work)."
    fi
    # Report a problem (the Windows kit's Squadala.exe button): the form; its right-click action makes the full log zip.
    entry=$apps/oot-coop-report.desktop
    if [[ -d $(dirname "$apps") && -z ${OOT_COOP_NO_SHORTCUT-} ]] &&
        { ! grep -qF -- "$KIT_TOP/start-squadala.sh" "$entry" 2>/dev/null ||
            { [[ -n $pre ]] && ! grep -qF -- "Exec=$pre" "$entry" 2>/dev/null; }; }; then
        mkdir -p "$apps"
        q=${KIT_TOP//\\/\\\\}; q=${q//\"/\\\"}; q=${q//\`/\\\`}; q=${q//\$/\\\$}
        {
            echo '[Desktop Entry]'
            echo 'Type=Application'
            echo 'Name=Squadala - Report a problem'
            echo 'Comment=Tell the Squadala team what went wrong; nothing is sent before you say so'
            echo "Exec=${pre}bash \"$q/start-squadala.sh\" --report"
            echo "Path=$KIT_TOP"
            [[ -f $1 ]] && echo "Icon=$1"
            echo 'Terminal=false'
            echo 'Categories=Game;'
            echo 'Actions=logs;'
            echo
            echo '[Desktop Action logs]'
            echo 'Name=Make a full log zip'
            echo "Exec=${pre}bash \"$q/start-squadala.sh\" --logs-window"
        } >"$entry"
        say "A menu entry 'Squadala - Report a problem' was added."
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
# kit_player_watch: beside the game (this script's process, the same through a restart from the game's menu) what the player
# reports from the game's Report page is sent, whatever the automatic reports' answer is (problem_report.py player-watch,
# docs/problem-reports.md "A report from the game"). A second one ends at once; it never stops the start.
kit_player_watch() {
    [[ -n ${py-} && -f $KIT/scripts/problem_report.py ]] || return 0
    "$py" -I -B "$KIT/scripts/problem_report.py" --kit "$KIT" player-watch-bg "$$" >/dev/null 2>&1 9>&- || true
}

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
    coop_from=$(stat -c %s -- "$LOGS/game-output.log" 2>/dev/null) || coop_from=0
    : >"$coop_stamp" 2>/dev/null || true
    if kit_tty; then
        # Row 433: from a terminal the game logs to the terminal alone (Longshot writes logs/longshot_log.txt only when its
        # stderr goes nowhere: host/hos_main.c, a tty is the console), so --logs found no game log. The same lines into
        # data/logs/game-output.log too, as without a terminal. tee -i: Ctrl+C stops the game, not the copy of its last lines;
        # warn-nopipe: a log that cannot be written (a full disk) never stops the game's own output.
        if [[ -w $LOGS ]] && tee --output-error=warn-nopipe </dev/null >/dev/null 2>&1; then
            say "--- $(date '+%Y-%m-%d %H:%M:%S') the game, from a terminal" >>"$LOGS/game-output.log"
            kit_game "$@" > >(exec 9>&-; tee -i --output-error=warn-nopipe -a "$LOGS/game-output.log") 2>&1 9>&- || code=$?
            wait "$!" 2>/dev/null || true   # (the copy's last lines before the problem report and the exit)
        else
            kit_game "$@" 9>&- || code=$?
        fi
    else
        kit_game "$@" >>"$LOGS/game-output.log" 2>&1 9>&- || code=$?
    fi
    if [[ -n $py && -f $KIT/scripts/problem_report.py ]] && grep -qs '"send": "on"' "$LOGS/problem-send.json"; then
        "$py" -I -B "$KIT/scripts/problem_report.py" --kit "$KIT" after-game-bg >/dev/null 2>&1 9>&- || true
    fi
    if ((code != restart_code)); then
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
{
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
    # (build-devlost-fault-map-0144, patches-v4 0086: after a lost GPU device, the renderer's fault-address map for the next
    # starts: a loss among the newest 5 crash records, or its mark in install.json under 60 days old; a value of your own, even
    # an empty one, is kept)
    if [[ -z ${RX_VK_FAULT_MAP+x} && -n $py && -f $KIT/scripts/problem_report.py ]] &&
        "$py" -I -B "$KIT/scripts/problem_report.py" --kit "$KIT" fault-map >/dev/null 2>&1; then
        export RX_VK_FAULT_MAP=1
    fi
    kit_window_env
    kit_steam_input_hint
    # Your own Link's tunic files in the profile's co-op pack (as the 0.13 start did, and the Windows v4 start's
    # Set-SquadalaSelfTunic): without the own tile the game's start merge leaves a mod's Link models on the game's
    # shared tunic and your colour never shows on your own Link (owner5c symptom 2).
    v4_pack=$SQUADALA_PROFILE/mods/coop-puppet
    # (fix-v4-pack-missing-0141: no whole pack -> why, for the game's log: its "no puppet pack at ..." line says it;
    # fix-pack-stale-why-0144: a pack in place this start did not put in -> SQUADALA_PACK_KEPT_WHY, said by its old-pack lines)
    if [[ -f $v4_pack/coop_puppet.json ]]; then
        if [[ -n ${SQUADALA_PACK_WHY-} ]]; then export SQUADALA_PACK_KEPT_WHY=$SQUADALA_PACK_WHY; else unset SQUADALA_PACK_KEPT_WHY; fi
        unset SQUADALA_PACK_WHY
    else
        unset SQUADALA_PACK_KEPT_WHY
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
    export OOT_COOP_KIT_START=1
    if [[ -f $KIT/scripts/local-coop.sh ]]; then
        . "$KIT/scripts/local-coop.sh"
        if local_n=$(local_coop_wanted); then
            if local_coop_gamescope; then
                warn 'Local co-op on one Steam Deck needs Desktop Mode (or a docked screen in Desktop Mode): Game Mode shows one game window at a time. This start opens one game.'
            else
                code=0 LOCAL_COOP_SOLO=
                kit_memory_warn "$local_n"
                memory_said=1
                kit_player_watch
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
    [[ -n ${memory_said-} ]] || kit_memory_warn 1
    kit_player_watch
    export OOT_COOP_RESTART_LOOP=1
    cd "${SQUADALA_PROGRAM%/*}"
    kit_run_game "$SQUADALA_PROGRAM" play --profile "$SQUADALA_PROFILE" --output user
}

