#!/usr/bin/env bash
# Tools/uninstall-squadala.sh (the Linux twin of the Windows kit's scripts/uninstall.ps1, "Uninstall Squadala.bat"):
# Squadala's Longshot 4 install goes from this PC: the Squadala home (lib.sh squadala_home: SQUADALA_HOME, else the
# folder <data home>/squadala-home.txt names, else ~/.local/share/squadala) with every version folder (our program,
# its game folders, the module home <version>/squadala/, the window icon), the profiles (settings, the puppet pack and
# mods in profile*/mods), install.json, tools/; and the menu entries the start wrote (oot-coop.desktop,
# oot-coop-local.desktop, oot-coop-report.desktop in ~/.local/share/applications, start.sh kit_menu_entry). It asks once whether to keep the
# saves (profile*/saves, default keep): kept, they stay where they are and a later Squadala uses them again.
# Never touched: the player's Longshot (its launcher, versions, profiles), the builder cache, Steam's files (a
# non-Steam entry is only named) and this kit folder (the player deletes it). A 0.13-layout kit (its game in
# data/game, inside the kit): only the menu entries go; the player deletes the kit folder.
# A .nup is never deleted. A home named by hand (SQUADALA_HOME) that also holds other things loses only what is surely
# Squadala's.
# Refuses while a program runs from the Squadala home (nothing removed then). Run twice: nothing to do, exit 0.
#   --saves keep|delete   no question about the saves (tests, scripts)
#   --yes                 no "Remove Squadala?" question
# Tests: tools/release/tests/linux_uninstall_test.sh.
set -u
KIT=${KIT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}
. "$KIT/scripts/lib.sh"
# (the kit folder: the parent of "Squadala files" in a clean kit, the kit itself in an old one)
UN_TOP=$KIT
[[ $(basename "$KIT") == 'Squadala files' ]] && UN_TOP=$(dirname "$KIT")
# (how the player types it: Tools/ in a clean kit, the top of an old one)
UN_CMD=uninstall-squadala.sh
[[ -f $UN_TOP/Tools/$UN_CMD ]] && UN_CMD=Tools/$UN_CMD

# Programs that run from the home (our Longshot, the game it plays): their names, '' when none. $1: the home.
squadala_running_in() {
    local full p exe names=()
    full=$(readlink -f "$1" 2>/dev/null) || full=$1
    for p in /proc/[0-9]*; do
        exe=$(readlink "$p/exe" 2>/dev/null) || continue
        [[ $exe == "$full"/* ]] || continue
        names+=("$(basename "${exe% (deleted)}")")
    done
    ((${#names[@]})) || return 0
    printf '%s\n' "${names[@]}" | LC_ALL=C sort -u | paste -sd, - | sed 's/,/, /g'
}

# Nothing left but what an uninstall keeps (the saves, a .nup)? $1: the home.
squadala_only_saves() {
    [[ -z $(cd -- "$1" 2>/dev/null && find . ! -type d ! \( -type f -iname '*.nup' \) ! -path './profile*/saves' ! -path './profile*/saves/*') ]]
}

# Squadala's own place: the default home, or a squadala-data folder the start chose (it takes only an empty one or a
# home). Every other home was named by hand (SQUADALA_HOME) and may hold the player's own things. $1: the home.
squadala_own_place() { [[ $1 == "$(squadala_default_home)" || ${1##*/} == squadala-data ]]; }

# Does $1 look like Squadala's folder? (its own place, install.json, or a version folder with the module home in it;
# never a bare longshot-<version> folder: that can be the player's Longshot)
squadala_home_looks_ours() {
    local e
    squadala_own_place "$1" && return 0
    [[ -f $1/install.json ]] && return 0
    for e in "$1"/longshot-*/squadala; do [[ -d $e ]] && return 0; done
    return 1
}

# Is $1 an entry Squadala makes in its home?
squadala_home_entry() {
    case ${1##*/} in
        install.json | install.json.new | profile | profile[B-D] | longshot-cache | downloads | tools | pack | \
            game-files | game-file-answers.txt | MOVED.txt) return 0 ;;
        longshot-[0-9]*) [[ -d $1/squadala ]] && return 0 ;;
        *.[nN][uU][pP]) return 0 ;;
    esac
    return 1
}

# A home named by hand that holds more than Squadala's entries. $1: the home.
squadala_home_mixed() {
    local e
    squadala_own_place "$1" && return 1
    for e in "$1"/* "$1"/.[!.]*; do
        [[ -e $e || -L $e ]] || continue
        squadala_home_entry "$e" || return 0
    done
    return 1
}

# Removes $1, never a .nup (the player's game file): the files and links go (a link is never followed), then the
# folders left empty.
squadala_rm() {
    [[ -e $1 || -L $1 ]] || return 0
    find "$1" ! -type d ! \( -type f -iname '*.nup' \) -delete
    [[ -d $1 && ! -L $1 ]] && find "$1" -depth -type d -empty -delete
    return 0
}

# The saves the question is about: every profile*/saves of the home, one a line.
squadala_saves_dirs() {
    local s
    for s in "$1"/profile*/saves; do [[ -d $s ]] && printf '%s\n' "$s"; done
    return 0
}

# A folder that holds more than Squadala (SQUADALA_HOME set to it by hand): /, the player's home folder or one above it,
# or the top of a disk or SD card. Nothing in one is removed: the home goes entry by entry. $1: the home.
squadala_home_shared() {
    local full me
    full=$(readlink -f "$1" 2>/dev/null) || full=$1
    me=$(readlink -f "$HOME" 2>/dev/null) || me=$HOME
    [[ $full == / || $me == "$full" || $me == "$full"/* ]] && return 0
    command -v mountpoint >/dev/null 2>&1 && mountpoint -q "$full"
}

# Removes Squadala from the home $1. $2: keep | delete (the saves). Says what it removed and kept; fails (said, nothing
# removed) when a program still runs from it or the folder is not Squadala's.
squadala_uninstall_home() {
    local sq=$1 saves=$2 running e p top mixed=0 kept=() left=()
    running=$(squadala_running_in "$sq")
    if [[ -n $running ]]; then
        say "Squadala is running ($running): close the game, then run bash $UN_CMD again. Nothing was removed."
        return 1
    fi
    if ! squadala_home_looks_ours "$sq"; then
        say "$sq does not look like Squadala's folder (no install.json, profile or longshot-<version> folder in it). Nothing was removed."
        return 1
    fi
    if squadala_home_shared "$sq"; then
        say "$sq holds more than Squadala (it is your home folder, or the top of a disk or card), so nothing was removed. Delete Squadala's folders in it yourself: install.json, profile and longshot-<version> among them."
        return 1
    fi
    top=$(readlink -f "$UN_TOP" 2>/dev/null) || top=$UN_TOP
    squadala_home_mixed "$sq" && mixed=1
    for e in "$sq"/* "$sq"/.[!.]*; do
        [[ -e $e || -L $e ]] || continue
        # (never this kit folder, should the home hold it)
        p=$(readlink -f "$e" 2>/dev/null) || p=$e
        if [[ $top == "$p" || $top == "$p"/* ]]; then left+=("$e"); continue; fi
        if ((mixed)); then
            # (other things are in this folder: only what is surely Squadala's goes)
            case ${e##*/} in
                tools | downloads)
                    for p in "$e"/ootrr "$e"/ootrr.new "$e"/ootrr.old "$e"/ootrr-setup.txt "$e"/charsel "$e"/charsel-romfs "$e"/charsel-romfs.part; do
                        squadala_rm "$p"
                    done
                    rmdir -- "$e" 2>/dev/null || left+=("$e")
                    continue
                    ;;
                pack) left+=("$e"); continue ;;
            esac
            squadala_home_entry "$e" || { left+=("$e"); continue; }
        fi
        if [[ $saves != delete && -d $e && ${e##*/} == profile* ]]; then
            # (a profile that is a link to elsewhere stays whole when it has saves: the link is how they are found)
            if [[ -L $e ]]; then
                if [[ -d $e/saves ]]; then kept+=("$e/saves"); else rm -f -- "$e"; fi
                continue
            fi
            for p in "$e"/* "$e"/.[!.]*; do
                [[ -e $p || -L $p ]] || continue
                if [[ -d $p && ${p##*/} == saves ]]; then kept+=("$p"); continue; fi
                squadala_rm "$p"
                [[ -e $p ]] && left+=("$p")
            done
            rmdir -- "$e" 2>/dev/null || true
            continue
        fi
        squadala_rm "$e"
        [[ -e $e ]] && left+=("$e")
    done
    rmdir -- "$sq" 2>/dev/null || true
    if ((${#kept[@]})); then
        local k
        k=$(printf '%s, ' "${kept[@]}")
        say "Squadala was removed. Your saves are kept in ${k%, } (a later Squadala uses them again; delete that folder to remove them)."
    elif [[ -e $sq ]]; then
        say "Squadala was removed from $sq."
    else
        say "Squadala was removed ($sq is gone)."
    fi
    ((${#left[@]})) && say "Left as it is (not Squadala's to delete: your own files, a .nup, or this kit folder): ${left[*]}"
    return 0
}

# After the home: the pointer <data home>/squadala-home.txt goes when it names this home and the home is gone (it
# stays while kept saves are there, so a later Squadala uses them); the spare copy a move left in the default home
# (MOVED.txt) is named, never removed: the player's. (uninstall.ps1 Complete-SquadalaUninstallPlace)
squadala_uninstall_place() {
    local sq=$1 def ptr named=
    def=$(squadala_default_home)
    [[ $sq == "${def%/}" ]] && return 0
    ptr=$(squadala_home_pointer)
    if [[ ! -e $sq && -f $ptr ]]; then
        IFS= read -r named <"$ptr" || true
        named=${named%$'\r'}
        [[ ${named%/} == "$sq" ]] && rm -f -- "$ptr" && say "$ptr (where Squadala was) was removed."
    fi
    [[ -f $def/MOVED.txt ]] && say "$def holds a spare copy of your saves, settings and mods from before Squadala moved; delete it yourself if you do not need it."
    return 0
}

# The menu entries start.sh kit_menu_entry wrote (a Squadala kit's start file in Exec=). Says each one removed.
squadala_uninstall_menu() {
    local apps f
    apps=${XDG_DATA_HOME:-$HOME/.local/share}/applications
    for f in "$apps/oot-coop.desktop" "$apps/oot-coop-local.desktop" "$apps/oot-coop-report.desktop"; do
        [[ -f $f ]] || continue
        grep -qE '^Exec=.*/start-(squadala|squadala-local-coop|oot-coop)\.sh' "$f" || continue
        rm -f -- "$f" && say "The menu entry ${f##*/} was removed."
    done
    return 0
}

uninstall_main() {
    local saves= yes=0 sq have_home=0 old_game=0 a ask_saves=0 args=("$@")
    while (($#)); do
        case $1 in
            --saves) case ${2-} in keep | delete) saves=$2 ;; *) say 'Use: --saves keep or --saves delete'; return 2 ;; esac; shift ;;
            --yes) yes=1 ;;
            *) say "uninstall-squadala.sh does not know $1 (it takes --saves keep|delete and --yes)."; return 2 ;;
        esac
        shift
    done
    sq=$(squadala_home)
    if [[ -d $sq ]] && ! { squadala_only_saves "$sq" && { [[ $saves != delete ]] || [[ -z $(squadala_saves_dirs "$sq") ]]; }; }; then have_home=1; fi
    # (a 0.13-layout kit: its game, saves and settings in data/game, inside this kit folder)
    [[ -e $GAME/longshot ]] && old_game=1
    if ((!have_home && !old_game)); then
        squadala_uninstall_menu
        if [[ -d $sq ]] && squadala_only_saves "$sq" && [[ -n $(squadala_saves_dirs "$sq") ]]; then
            say "Squadala is not installed on this PC; only your saves are kept, in $sq (delete that folder to remove them)."
        else
            if [[ -d $sq ]]; then say "Squadala is not installed on this PC (nothing of it in $sq)."; else say "Squadala is not installed on this PC (no $sq)."; fi
        fi
        return 0
    fi
    if ((have_home)); then
        say "This removes Squadala from this PC: $sq (its game, program and settings) and its menu entry. Your Longshot is not touched."
    else
        say "This kit holds its game itself (an older kit: $GAME). This removes only its menu entry; you delete the kit folder."
    fi
    if ((!yes)); then
        if ! kit_tty; then
            # (a double-click: the questions in a terminal window of their own)
            kit_open_terminal "$UN_TOP/$UN_CMD" ${args[@]+"${args[@]}"} && return 0
            kit_dialog "Uninstall Squadala asks first: open a terminal in the kit folder and type:  bash $UN_CMD"
            say "uninstall-squadala.sh asks first: run it in a terminal (bash $UN_CMD). Nothing changed."
            return 1
        fi
        read -r -p 'Remove Squadala? [y/N] ' a || a=
        [[ $a =~ ^[[:space:]]*([yY]|[yY][eE][sS])[[:space:]]*$ ]] || { say 'Nothing changed.'; return 0; }
    fi
    if ((have_home)); then
        [[ -n $(squadala_saves_dirs "$sq") ]] && ask_saves=1
        if [[ -z $saves ]]; then
            saves=keep
            if ((ask_saves)) && kit_tty; then
                read -r -p 'Keep your Squadala saves? [Y/n] ' a || a=
                [[ $a =~ ^[[:space:]]*([nN]|[nN][oO])[[:space:]]*$ ]] && saves=delete
            fi
        fi
        squadala_uninstall_home "$sq" "$saves" || return 1
        squadala_uninstall_place "$sq"
    fi
    squadala_uninstall_menu
    ((old_game)) && say "This kit's own game is in $GAME, your saves from it too: to remove it, delete this kit folder ($UN_TOP); copy your saves out first to keep them."
    say "Your Longshot and its launcher are not changed, nor the builder cache. You can delete this kit folder too ($UN_TOP)."
    say "Added Squadala to Steam as a non-Steam game? Remove that entry in Steam (right-click it > Manage > Remove non-Steam game from your library)."
    return 0
}

if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    uninstall_main "$@"
    exit $?
fi
