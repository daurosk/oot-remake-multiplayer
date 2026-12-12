# kit-layout.sh: the Linux kit's folder layout (design reports/design-kit-cleanup.md, phase K6; the twin of the Windows
# kit's scripts/kit-layout.ps1). Sourced by start.sh and update.sh; it makes no change by being loaded.
#
# The clean layout (0.14.1 on): the kit folder ("top") holds only start-squadala.sh, start-squadala-local-coop.sh,
# collect-logs.sh, Tools/ (files a
# player runs on purpose: revert.sh, the Character Select ones, README.txt) and "Squadala files/" (the kit's data root,
# "home": every script finds it as the parent of its scripts/ folder, so home holds what the whole kit folder held
# before: scripts/, data/, VERSION.txt, MANIFEST.txt, previous/, backup-*/ ...). MANIFEST.txt (in home) names the
# kit's files TOP-relative ("start-squadala.sh", "Tools/revert.sh", "Squadala files/scripts/start.sh"): a line that
# starts with "Squadala files/" is how the updater knows a clean kit.
# An old layout (0.11.0-0.14.0) has scripts/, data/, VERSION.txt ... at the top. kit_layout_move tidies an old or mixed
# top (a new zip unzipped over an old folder; an update to a clean kit) into the clean one:
#   - the player's items (data/game, data/logs, data/coop-options.ini, every file the kit did not ship, previous/,
#     backup-*/, stay-on-version.txt, coop-logs-*.zip) are MOVED into home (same place below it), never opened;
#   - the old version's own files (its top MANIFEST.txt) go to home/previous/<old version>/ at their old paths (start:
#     Revert material), or stay for the updater, which keeps them in previous/ and backup-*/ itself (update);
#   - downloads left at the top (release zips, .sha256) go to home/leftovers/<old version>/;
#   - anything else (the player's own files and folders) is left where it is and named once.
# Where both places have the same file, home's (the newer kit's) stays and the top's goes to home/leftovers/<old>/;
# only data/coop-options.ini is the other way round (the player's values win; the new kit's copy goes to leftovers,
# and kit_options_add appends the switches it adds). Nothing of the player's is deleted. Every move is written to
# home/layout-move.txt BEFORE it is done: a run that stopped is finished by the next one (the plan is made again from
# what is still at the top), and kit_layout_undo puts back the moves of the last run (a failed update).
# kit_layout_unmove is the way back (Revert to an old-layout version): home's player items move back to the top.
# shellcheck shell=bash

KIT_HOME_NAME='Squadala files'
KIT_TOOLS_NAME=Tools
KIT_LAYOUT_JOURNAL=layout-move.txt
KIT_LAYOUT_LEFTOVERS=leftovers
# The top of a clean kit, besides Tools/ and home (design table T, Linux row).
KIT_TOP_KEEP=(start-squadala.sh start-squadala-local-coop.sh collect-logs.sh)
# Every file a Longshot Linux kit (v0.11.0-v0.14.0, make_kit_linux.sh of each tag) put at its top: the list when the old
# MANIFEST.txt is missing.
KIT_OLD_TOP_FILES=(start-squadala.sh start-oot-coop.sh revert.sh README.txt uninstall-character-select.sh
    reinstall-character-select.sh VERSION.txt MANIFEST.txt)
# Never moved by the layout: the updater owns its marker (a stopped update is found at the top).
KIT_LAYOUT_SKIP=(update-in-progress.txt)
KIT_TAB=$'\t'

# The kit folder for a folder a kit file runs from: the top, Tools/ or home of a clean kit, or an old kit itself.
kit_resolve_top() {
    local d parent leaf
    d=$(cd "$1" 2>/dev/null && pwd) || d=$1
    parent=$(dirname "$d") leaf=$(basename "$d")
    if [[ -f $d/$KIT_HOME_NAME/scripts/start.sh ]]; then printf '%s\n' "$d"
    elif [[ $leaf == "$KIT_TOOLS_NAME" && -d $parent/$KIT_HOME_NAME ]]; then printf '%s\n' "$parent"
    elif [[ $leaf == "$KIT_HOME_NAME" && -f $d/scripts/start.sh ]]; then printf '%s\n' "$parent"
    else printf '%s\n' "$d"; fi
}
# The kit's top for this kit's own scripts ($KIT = the parent of scripts/: home in a clean kit, the top in an old one).
KIT_TOP=${KIT_TOP:-$( [[ ${KIT:-} == */"$KIT_HOME_NAME" ]] && dirname "$KIT" || printf '%s' "${KIT:-}" )}

kit_home_of() { printf '%s/%s\n' "$1" "$KIT_HOME_NAME"; }

# clean | old | mixed | none
kit_layout() {
    local h=$1/$KIT_HOME_NAME new=0 old=0
    [[ -f $h/scripts/start.sh ]] && new=1
    [[ -f $1/scripts/start.sh || -d $1/data || -f $1/MANIFEST.txt ]] && old=1
    if ((new && old)); then echo mixed
    elif ((new)); then echo clean
    elif ((old)); then echo old
    else echo none; fi
}

# The kit root of a kit folder (its own MANIFEST.txt and VERSION.txt): DIR/Squadala files or DIR itself.
kit_root_of() {
    if [[ -f $1/$KIT_HOME_NAME/MANIFEST.txt || -f $1/$KIT_HOME_NAME/VERSION.txt ]]; then printf '%s\n' "$1/$KIT_HOME_NAME"
    else printf '%s\n' "$1"; fi
}

# The release named by a kit root's VERSION.txt (nothing when it names none).
kit_layout_version() {
    local first v
    [[ -f $1/VERSION.txt ]] || return 0
    IFS= read -r first <"$1/VERSION.txt" || true
    [[ $first =~ \(release\ ([^\)]+)\) ]] || return 0
    v=${BASH_REMATCH[1]}
    [[ $v =~ ^v?[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?$ && $v != *..* ]] && printf '%s\n' "$v"
    return 0
}

# A MANIFEST line that may name a path (no absolute path, no . or ..).
kit_layout_plain() { [[ -n $1 && $1 != /* && ! $1 =~ (^|/)\.\.?(/|$) ]]; }

# Fills KL_OWN (own files, relative to the side they are on) and KL_OWNDIR (every folder above one) from a MANIFEST.
# $1 the MANIFEST.txt, $2 the prefix to strip from its lines ("" or "Squadala files/"; lines without it are skipped
# when it is set), $3 1: add the old top names and every file of scripts/ (an old top with no MANIFEST.txt).
kit_layout_own() {
    local m=$1 pfx=$2 fallback=${3:-0} rel d
    KL_OWN=() KL_OWNDIR=()
    if [[ -f $m ]]; then
        while IFS= read -r rel; do
            rel=${rel%$'\r'}
            [[ -z $rel || $rel == '#'* ]] && continue
            if [[ -n $pfx ]]; then [[ $rel == "$pfx"* ]] || continue; rel=${rel#"$pfx"}; fi
            # (the player's settings: moved as a player item, the updater merges them)
            [[ $rel == data/coop-options.ini ]] && continue
            kit_layout_plain "$rel" || continue
            KL_OWN[$rel]=1
        done <"$m"
    fi
    if ((fallback)); then
        for rel in "${KIT_OLD_TOP_FILES[@]}"; do KL_OWN[$rel]=1; done
        KL_OWN[MANIFEST.txt.tmp]=1
        [[ -f $m ]] || while IFS= read -r rel; do KL_OWN[${rel#"$KL_SRC"/}]=1; done < <(find "$KL_SRC/scripts" -type f 2>/dev/null)
    fi
    for rel in "${!KL_OWN[@]}"; do
        d=$rel
        while [[ $d == */* ]]; do d=${d%/*}; KL_OWNDIR[$d]=1; done
    done
}

# One move, journalled first: FROM and TO absolute, both inside KL_BASE (the journal names them relative to it).
kit_layout_mv() {
    local from=$1 to=$2
    printf 'move%s%s%s%s\n' "$KIT_TAB" "${from#"$KL_BASE"/}" "$KIT_TAB" "${to#"$KL_BASE"/}" >>"$KL_JOURNAL" || return 1
    mkdir -p -- "$(dirname "$to")" && mv -f -- "$from" "$to"
}

# Moves REL (relative to KL_SRC) to KL_DST/REL unless it is an own file: a folder whole when the other side has none
# and no own file is in it, else item by item. Same file on both sides: KL_DST's stays, KL_SRC's goes to
# KL_LEFT/REL; a path in KL_WIN (the player's settings) the other way round.
kit_layout_shift() {
    local rel=$1 src=$KL_SRC/$1 dst=$KL_DST/$1 c
    [[ -n ${KL_OWN[$rel]:-} ]] && return 0
    if [[ -d $src && ! -L $src ]]; then
        if [[ ! -e $dst && -z ${KL_OWNDIR[$rel]:-} ]]; then kit_layout_mv "$src" "$dst" || return 1; return 0; fi
        if [[ -e $dst && ! -d $dst ]]; then kit_layout_mv "$dst" "$KL_LEFT/$rel" || return 1; fi
        mkdir -p -- "$dst" || return 1
        for c in "$src"/* "$src"/.[!.]* "$src"/..?*; do
            [[ -e $c || -L $c ]] || continue
            kit_layout_shift "$rel/${c##*/}" || return 1
        done
        rmdir -- "$src" 2>/dev/null || true
        return 0
    fi
    if [[ -e $dst || -L $dst ]]; then
        if [[ ( -n ${KL_WIN[$rel]:-} || -n ${KL_SRCWINS:-} ) && ! -d $dst ]]; then
            kit_layout_mv "$dst" "$KL_LEFT/$rel" || return 1
        else
            kit_layout_mv "$src" "$KL_LEFT/$rel" || return 1
            return 0
        fi
    fi
    kit_layout_mv "$src" "$dst"
}

# Lines for the player from the last move or unmove.
KIT_LAYOUT_NOTES=()

# kit_layout_move TOP MODE: an old or mixed top tidied into the clean layout (MODE start: the old version's own files
# go to home/previous/<old>/; update: they stay where they are, for the updater). Returns 1 when a move failed (the
# moves of this run are put back first).
kit_layout_move() {
    local top=$1 mode=${2:-start} h old e name rel f
    h=$(kit_home_of "$top")
    case $(kit_layout "$top") in old | mixed) ;; *) return 0 ;; esac
    old=$(kit_layout_version "$top")
    # (a run that stopped after VERSION.txt went: the old version its journal named, so the rest goes to the same
    # previous/<old>/ and Revert finds it whole)
    if [[ -z $old && -f $h/$KIT_LAYOUT_JOURNAL ]]; then
        while IFS=$KIT_TAB read -r e name rel; do
            [[ $e == start && $name != old && $name =~ ^v?[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?$ && $name != *..* ]] && old=$name
        done <"$h/$KIT_LAYOUT_JOURNAL"
    fi
    old=${old:-old}
    mkdir -p -- "$h" || return 1
    declare -gA KL_OWN=() KL_OWNDIR=() KL_WIN=()
    KL_BASE=$top KL_SRC=$top KL_DST=$h KL_JOURNAL=$h/$KIT_LAYOUT_JOURNAL KL_LEFT=$h/$KIT_LAYOUT_LEFTOVERS/$old KL_SRCWINS=''
    kit_layout_own "$top/MANIFEST.txt" '' 1
    # (the top files of a clean kit are not moved; an old-layout copy of start-squadala.sh, its text without
    # "Squadala files", is kept for Revert in start mode)
    for f in "${KIT_TOP_KEEP[@]}"; do unset "KL_OWN[$f]"; done
    KL_WIN[data/coop-options.ini]=1
    KIT_LAYOUT_NOTES=()
    printf 'start%s%s%s%s\n' "$KIT_TAB" "$old" "$KIT_TAB" "$mode" >>"$KL_JOURNAL" || return 1
    for e in "$top"/* "$top"/.[!.]* "$top"/..?*; do
        [[ -e $e || -L $e ]] || continue
        name=${e##*/}
        case $name in
            "$KIT_HOME_NAME" | "$KIT_TOOLS_NAME") continue ;;
        esac
        [[ " ${KIT_LAYOUT_SKIP[*]} " == *" $name "* ]] && continue
        [[ " ${KIT_TOP_KEEP[*]} " == *" $name "* ]] && continue
        if [[ $name == scripts || $name == data || $name == previous || $name == backup-* || $name == stay-on-version.txt ||
            $name == coop-logs-* || $name == .start.lock ]]; then
            kit_layout_shift "$name" || { kit_layout_undo "$top"; return 1; }
        elif [[ -n ${KL_OWN[$name]:-} ]]; then
            :   # (an own top file: below)
        elif [[ $name =~ ^((oot-coop|Squadala)-.*\.(zip|tar\.gz)|.*\.sha256)$ ]]; then
            kit_layout_mv "$e" "$KL_LEFT/$name" || { kit_layout_undo "$top"; return 1; }
        else
            KIT_LAYOUT_NOTES+=("$name")
        fi
    done
    if [[ $mode == start ]]; then
        # The old version's own files, last (the top files last of all), to previous/<old>/ at their old paths.
        while IFS= read -r rel; do
            [[ -f $top/$rel || -L $top/$rel ]] || continue
            [[ -e $h/previous/$old/$rel ]] && { kit_layout_mv "$top/$rel" "$KL_LEFT/$rel" || { kit_layout_undo "$top"; return 1; }; continue; }
            kit_layout_mv "$top/$rel" "$h/previous/$old/$rel" || { kit_layout_undo "$top"; return 1; }
        done < <(printf '%s\n' "${!KL_OWN[@]}" | awk -F/ '{ print (NF > 1 ? 0 : 1) "\t" $0 }' | LC_ALL=C sort | cut -f2-)
        f=$top/start-squadala.sh
        if [[ -f $f ]] && ! grep -qF -- "$KIT_HOME_NAME" "$f"; then
            mkdir -p -- "$h/previous/$old" && cp -p -- "$f" "$h/previous/$old/start-squadala.sh" 2>/dev/null || true
        fi
        kit_layout_prune "$top/scripts"; kit_layout_prune "$top/data"
    fi
    printf 'end\n' >>"$KL_JOURNAL"
    return 0
}

# Removes the empty folders of DIR (and DIR when it ends up empty); never a file.
kit_layout_prune() {
    [[ -d $1 && ! -L $1 ]] || return 0
    find "$1" -depth -type d -empty -delete 2>/dev/null || true
}

# Puts back the moves of the last run in TOP's journal (home/layout-move.txt; layout-move.txt.part at the top for a way back) (newest first), as far as they can go: a move whose target is
# gone or whose source place is taken again stays (named).
kit_layout_undo() {
    local top=$1 h j line kind from to lines=() i
    h=$(kit_home_of "$top")
    j=$h/$KIT_LAYOUT_JOURNAL
    [[ -f $top/$KIT_LAYOUT_JOURNAL.part ]] && j=$top/$KIT_LAYOUT_JOURNAL.part   # (a way back that stopped)
    [[ -f $j ]] || return 0
    while IFS= read -r line; do
        [[ $line == start$'\t'* || $line == unmove$'\t'* ]] && lines=()
        lines+=("$line")
    done <"$j"
    for ((i = ${#lines[@]} - 1; i >= 0; i--)); do
        IFS=$'\t' read -r kind from to <<<"${lines[i]}"
        [[ $kind == move ]] || continue
        if [[ -e $top/$to || -L $top/$to ]] && [[ ! -e $top/$from ]]; then
            mkdir -p -- "$(dirname "$top/$from")" && mv -f -- "$top/$to" "$top/$from" || warn "not moved back: $to"
        fi
    done
    printf 'undone\n' >>"$j"
}

# kit_layout_unmove TOP MANIFEST: the way back to an old layout (Revert): every item of home that is not one of the
# clean kit's own files (MANIFEST, top-relative) moves back to the top, at the same place below it; the journal and
# leftovers/ stay in home. Same file on both sides: the top's (the old version's, just written) goes to
# home/leftovers/undo/, home's (the player's) takes its place.
kit_layout_unmove() {
    local top=$1 m=$2 h e name
    h=$(kit_home_of "$top")
    [[ -d $h ]] || return 0
    declare -gA KL_OWN=() KL_OWNDIR=() KL_WIN=()
    KL_BASE=$top KL_SRC=$h KL_DST=$top KL_LEFT=$h/$KIT_LAYOUT_LEFTOVERS/undo KL_JOURNAL=$top/$KIT_LAYOUT_JOURNAL.part KL_SRCWINS=1
    # (the journal of the way back lives at the top until home is gone or kept: then it goes into home)
    kit_layout_own "$m" "$KIT_HOME_NAME/" 0
    for name in MANIFEST.txt VERSION.txt; do KL_OWN[$name]=1; done
    printf 'unmove\n' >>"$KL_JOURNAL" || return 1
    for e in "$h"/* "$h"/.[!.]* "$h"/..?*; do
        [[ -e $e || -L $e ]] || continue
        name=${e##*/}
        [[ $name == "$KIT_LAYOUT_JOURNAL" || $name == "$KIT_LAYOUT_LEFTOVERS" ]] && continue
        kit_layout_shift "$name" || return 1
    done
    printf 'end\n' >>"$KL_JOURNAL"
    return 0
}

# After the way back: the journal into home (kept when home still holds anything), empty Tools/ and home removed.
kit_layout_unmove_done() {
    local top=$1 h
    h=$(kit_home_of "$top")
    kit_layout_prune "$top/$KIT_TOOLS_NAME"
    if [[ -d $h ]]; then
        kit_layout_prune "$h/scripts"; kit_layout_prune "$h/data"
        if [[ -f $top/$KIT_LAYOUT_JOURNAL.part ]]; then
            cat -- "$top/$KIT_LAYOUT_JOURNAL.part" >>"$h/$KIT_LAYOUT_JOURNAL" && rm -f -- "$top/$KIT_LAYOUT_JOURNAL.part"
        fi
        # (only the journal left: nothing of the player's is in home, it goes)
        if [[ -z $(find "$h" -mindepth 1 -maxdepth 1 ! -name "$KIT_LAYOUT_JOURNAL" -print -quit) ]]; then rm -rf -- "$h"; fi
    fi
    rm -f -- "$top/$KIT_LAYOUT_JOURNAL.part"
}

# kit_options_add PLAYER NEW: a switch NEW (the new kit's coop-options.ini) names and PLAYER does not is appended to
# PLAYER behind '#', with the comment above it in NEW. The player's values stay.
kit_options_add() {
    local add
    add=$(awk 'NR == FNR { if (match($0, /LICHII_COOP_[A-Z0-9_]+|auto_update/)) seen[substr($0, RSTART, RLENGTH)] = 1; next }
         /^[[:space:]]*#/ && !match($0, /LICHII_COOP_[A-Z0-9_]+[[:space:]]*=/) { note = note $0 "\n"; next }
         match($0, /LICHII_COOP_[A-Z0-9_]+|auto_update/) {
             n = substr($0, RSTART, RLENGTH)
             if (!(n in seen)) { line = $0; sub(/^[[:space:]]*#?[[:space:]]*/, "", line); add = add note "# " line "\n"; seen[n] = 1 }
         }
         { note = "" }
         END { if (add != "") printf "\n%s", add }' "$1" "$2") || return 1
    [[ -z $add ]] || printf '%s\n' "$add" >>"$1"
}

# The start's tidy-up (start.sh, every start of a clean kit): a top that still has old-layout items (a new zip unzipped
# over an old folder, an update stopped half-way) is tidied; says so once. Not while an update is unfinished: the
# updater does it then.
kit_layout_tidy_at_start() {
    local top=$1 n
    [[ -f $top/update-in-progress.txt ]] && return 0
    [[ $(kit_layout "$top") == mixed ]] || return 0
    if kit_layout_move "$top" start; then
        say "Squadala tidied this folder: the tools are in $KIT_TOOLS_NAME, everything else in $KIT_HOME_NAME. Your saves, settings and game are where they were."
        if ((${#KIT_LAYOUT_NOTES[@]})); then
            n=$(printf '%s, ' "${KIT_LAYOUT_NOTES[@]}")
            say "Not Squadala's, left as they are: ${n%, }"
        fi
    else
        warn "this folder could not be tidied (a file in use?); it stays as it was and is tidied at the next start."
    fi
    return 0
}
