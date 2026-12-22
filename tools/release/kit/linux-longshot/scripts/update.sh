#!/usr/bin/env bash
# Updates this Linux kit to the newest co-op release, keeping everything of yours.
#   bash scripts/update.sh            update (asks first)
#   bash scripts/update.sh --check    only say whether a newer release is out
#   bash scripts/update.sh --status   one line for start.sh: "newer <version>", "unfinished",
#                                     "failed <why>", or nothing
#   bash scripts/update.sh --launch   update without asking, for start.sh (exit 3: updated)
#   bash scripts/update.sh --version v0.11.0   install that release instead of the newest (older ones too)
#   bash scripts/update.sh --revert   go back to the version this kit had before (revert.sh)
#   bash scripts/update.sh --tidy     only point the menu and Steam entries at the kit's start file (start.sh, every start)
# Going back (as update.ps1 on Windows): every update keeps the kit's own files of the version it replaces in
# previous/<version>/ (the last 2; never data/game, your saves, settings, coop-options.ini or logs); --revert puts
# the newest older one back (or a backup-<version>/ an update left). This updater (scripts/update.sh, revert.sh)
# stays the newer one, and stay-on-version.txt keeps the start from updating straight back: only a release newer
# than the one left is offered, and asked about. An update forward forgets it.
# As tools/release/kit/linux/update.sh, for the zip: it reads the kit's version from VERSION.txt,
# asks GitHub for the releases of daurosk/oot-remake-multiplayer and takes the newest with a Linux
# zip (Squadala-<version>-linux.zip and its .sha256; oot-coop-<version>-linux.zip up to v0.11.2, and the same file
# again from v0.11.3 on for the older kits' updaters, which know only that name). If that is newer, it downloads it,
# checks the SHA-256 (and the release signature when the GitHub CLI is logged in; verify_signature = no in
# data/coop-options.ini skips that, not the SHA-256), unpacks it to a temp folder and copies the kit's own files (MANIFEST.txt)
# over this kit. Every file it replaces is first copied to backup-<old version>/; if anything fails,
# those are put back. VERSION.txt is written last; update-in-progress.txt marks an update that has
# started, so a stopped one is done again by the next start.
# Never touched: data/game (the built game, your saves and settings), data/work, data/builder,
# data/logs, data/game-files.txt, backup-*/ and every file that is not part of the kit.
# data/coop-options.ini keeps your values; a switch the new kit adds is appended as a '#' line.
# The next start then builds again only what the new version changed (scripts/build.sh's stamps).
# For tests: OOT_COOP_UPDATE_API names the release list (a URL or a local .json file), and the
# download addresses in it may then be local files (OOT_COOP_FETCH_LOCAL is set for them).
set -u
. "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
# The kit's layout (kit-layout.sh, shipped beside this file since 0.14.1 and kept with it when going back): TOP is the
# kit folder, KIT the parent of scripts/ (the same folder in an old kit, TOP/"Squadala files" in a clean one).
. "$(dirname "${BASH_SOURCE[0]}")/kit-layout.sh"
TOP=$KIT_TOP
action=update yes=0 want_tag=''
while (($#)); do
    case $1 in
        --yes | -y) yes=1 ;;
        --check) action=check ;;
        --status) action=status ;;
        --launch) action=launch; yes=1 ;;
        --revert) action=revert ;;
        --tidy) action=tidy ;;
        --version)
            shift
            want_tag=${1-}
            [[ $want_tag =~ ^v?[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?$ ]] || { echo 'Use: --version v0.11.0 (a release tag)'; exit 2; }
            [[ $want_tag == v* ]] || want_tag=v$want_tag ;;
        *) echo "Unknown option: $1"; exit 2 ;;
    esac
    shift
done
API=${OOT_COOP_UPDATE_API:-https://api.github.com/repos/$REPO/releases?per_page=30}
[[ -n ${OOT_COOP_UPDATE_API-} ]] && export OOT_COOP_FETCH_LOCAL=1
MARKER=update-in-progress.txt
MARKERF=$TOP/$MARKER   # (at the top in both layouts: an update across the layouts moves everything else)
STAY=stay-on-version.txt PREV=previous KEEP_PREV=2
# Never replaced when going back: the newer updater knows stay-on-version.txt (the old one would update straight back).
UPDATER_FILES='scripts/update.sh scripts/kit-layout.sh revert.sh Tools/revert.sh'
# The changed-files update: the files of the new kit this kit has byte for byte (delta_kit), left as they are.
declare -A SAME=()
dzip_url=- dsha_url=-

# Outside tests, only this repository's own release downloads are fetched.
url_ok() {
    [[ -n ${OOT_COOP_UPDATE_API-} ]] && return 0
    [[ $1 == "https://github.com/$REPO/releases/download/"* ]]
}

# The newest release with a Linux zip: prints "tag zip_url sha_url". Exit 2: no release list.
newest_release() {
    local list
    list=$(mktemp)
    KIT_QUIET_FETCH=1 fetch "$API" "$list" 2>/dev/null || { rm -f "$list"; return 2; }
    grep -o '"browser_download_url"[[:space:]]*:[[:space:]]*"[^"]*"' "$list" | sed 's/.*:[[:space:]]*"//; s/"$//' >"$list.urls"
    rm -f "$list"
    local url name tag sha cmp new_name best='' best_zip='' best_sha='' best_new=0
    while IFS= read -r url; do
        name=${url##*/}
        [[ $name =~ ^(Squadala|oot-coop)-(.+)-linux\.zip$ ]] || continue
        tag=${BASH_REMATCH[2]}
        [[ ${BASH_REMATCH[1]} == Squadala ]] && new_name=1 || new_name=0
        [[ -z ${WANT_TAG-} || ${tag,,} == "${WANT_TAG,,}" ]] || continue
        [[ $(kit_version_compare "$tag" 0.0.0-a) == 1 ]] || continue   # a version, not a draft name
        # (Squadala-<tag>-linux.zip.sha256 up to 0.14.0; Squadala-<tag>-linux.sha256 from the first clean-layout zip on,
        # which the updaters up to 0.14.0 do not see: they take the last old-layout zip, whose updater is this one)
        sha=$(grep -F -e "/$name.sha256" -e "/${name%.zip}.sha256" "$list.urls" | head -n1)
        [[ -n $sha ]] || continue
        url_ok "$url" && url_ok "$sha" || continue
        # (the same release under both names: the Squadala- one)
        [[ -z $best ]] && cmp=1 || cmp=$(kit_version_compare "$tag" "$best")
        if [[ $cmp == 1 || ($cmp == 0 && $new_name == 1 && $best_new == 0) ]]; then
            best=$tag best_zip=$url best_sha=$sha best_new=$new_name
        fi
    done <"$list.urls"
    # The changed-files zip from this kit's version to it (update_changed, delta_kit), '-' when the release has none.
    local dz='-' ds='-'
    if [[ -n $best && -n ${current-} ]]; then
        dz=$(awk -v n="Squadala-$best-linux-from-$current.zip" '{ k = $0; sub(/.*\//, "", k) } k == n { print; exit }' "$list.urls")
        ds=$(awk -v n="Squadala-$best-linux-from-$current.sha256" '{ k = $0; sub(/.*\//, "", k) } k == n { print; exit }' "$list.urls")
        { [[ -n $dz && -n $ds ]] && url_ok "$dz" && url_ok "$ds"; } || { dz='-' ds='-'; }
    fi
    rm -f "$list.urls"
    [[ -n $best ]] && printf '%s %s %s %s %s\n' "$best" "$best_zip" "$best_sha" "$dz" "$ds"
}

# A release version, nothing else: it names folders below (previous/<version>/, backup-<version>/), so a damaged or
# hand-edited VERSION.txt ("(release ..)", "(release ../..)") must never become a path.
ver_ok() { [[ $1 =~ ^v?[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?$ && $1 != *..* ]]; }
current=$(kit_version)
# How the player types this updater and revert.sh in a terminal open in the kit folder (the layout of this kit now).
update_cmd() { if [[ -f $TOP/$KIT_HOME_NAME/scripts/update.sh ]]; then printf 'bash "%s/scripts/update.sh"\n' "$KIT_HOME_NAME"; else echo 'bash scripts/update.sh'; fi; }
revert_cmd() { if [[ -f $TOP/$KIT_TOOLS_NAME/revert.sh ]]; then printf 'bash %s/revert.sh\n' "$KIT_TOOLS_NAME"; else echo 'bash revert.sh'; fi; }
UPDATE_CMD=$(update_cmd) REVERT_CMD=$(revert_cmd)
ver_ok "$current" || current=''   # (then this kit counts as no release: the update goes on, nothing is kept)

# A path the updater never writes or removes (TOP-relative, in either layout).
player_path() {
    case ${1#"$KIT_HOME_NAME/"} in
        data/game | data/game/* | data/work | data/work/* | data/builder | data/builder/* | data/logs | data/logs/* | \
            data/game-files.txt | data/.start.lock | backup-* | coop-logs-* | "$MARKER" | "$PREV" | "$PREV"/* | "$STAY" | \
            "$KIT_LAYOUT_JOURNAL" | "$KIT_LAYOUT_LEFTOVERS" | "$KIT_LAYOUT_LEFTOVERS"/*) return 0 ;;
    esac
    return 1
}
plain_path() { [[ -n $1 && $1 != /* && ! $1 =~ (^|/)\.\.?(/|$) ]]; }
# The changed-files update (design-build-seconds-0144 3.11, row bs-13; update.ps1 does the same): a release may carry,
# beside the whole zip, Squadala-<tag>-linux-from-<prev>.zip and its .sha256 (make_kit_linux.sh --delta-from):
# FILES.sha256 (every file of the whole kit with its SHA-256) and only the files that changed since <prev>. A clean kit
# of exactly <prev>, going forward with no unfinished update, takes it: the whole new kit is made in the temp folder from
# it and this kit's identical files, every file checked against FILES.sha256, then installed as an unpacked whole zip is
# (backup, put back on failure, VERSION.txt last); the files proved identical are left as they are (SAME). Anything else
# takes the whole zip, as before. The undo: update_changed_files = no in data/coop-options.ini (or
# OOT_COOP_UPDATE_WHOLE=1): always the whole zip.
update_changed() {
    [[ ${OOT_COOP_UPDATE_WHOLE-} == 1 ]] && return 1
    ! grep -qE '^[[:space:]]*update_changed_files[[:space:]]*=[[:space:]]*no[[:space:]]*$' "$DATA/coop-options.ini" 2>/dev/null
}
# delta_kit ZIP_URL SHA_URL: sets new (the whole new kit, in $work/changed-kit) and SAME; else says why and returns 1.
delta_kit() {
    local z=$work/changed.zip d=$work/changed k=$work/changed-kit want root line rel sum n nr
    local -A list=() have=()
    fetch "$1" "$z" && KIT_QUIET_FETCH=1 fetch "$2" "$z.sha256" || { echo 'Its download failed.'; return 1; }
    want=$(grep -oE '[0-9a-fA-F]{64}' "$z.sha256" | head -n1 | tr 'A-F' 'a-f')
    [[ -n $want && $want == "$(sha256_of "$z")" ]] || { echo 'Its download is damaged (its SHA-256 does not match).'; return 1; }
    echo "SHA-256 checked: $want"
    # The release signature, as for the whole zip.
    if grep -qE '^[[:space:]]*verify_signature[[:space:]]*=[[:space:]]*no[[:space:]]*$' "$DATA/coop-options.ini" 2>/dev/null; then
        echo 'Signature check skipped (verify_signature = no).'
    elif [[ $1 != https://* ]] || ! command -v gh >/dev/null; then
        :  # a local test download, or no GitHub CLI: the SHA-256 is the check
    else
        # (gh's login is asked only after a failed check: 'gh auth status' is a request to GitHub of its own, about 10 s
        # on a loaded PC, and a good check already says gh works; row speed-updates-0144)
        cp "$z" "$work/${1##*/}"
        if gh attestation verify "$work/${1##*/}" --repo "$REPO" --signer-workflow "$REPO/.github/workflows/release-attest.yml" >"$work/verify.txt" 2>&1; then
            echo 'Signature: OK (signed by our release workflow).'
        elif [[ -z ${OOT_COOP_VERIFY_NO_AUTH_CHECK-} ]] && ! gh auth status >/dev/null 2>&1; then
            echo "Signature not checked: the GitHub CLI is not logged in ('gh auth login'). The SHA-256 is checked."
        else
            tail -n 2 "$work/verify.txt"; echo 'Its release signature does not check.'; return 1
        fi
    fi
    mkdir -p "$d" "$k" && unzip_to "$z" "$d" >/dev/null || { echo 'It does not unpack.'; return 1; }
    [[ -f $d/FILES.sha256 && $(head -n1 "$d/FILES.sha256" | tr -d '\r') == "# from $current to $tag" ]] ||
        { echo "It is not the update from $current to $tag."; return 1; }
    while IFS= read -r line; do
        [[ -z $line ]] && continue
        # (the path saved first: plain_path's own =~ replaces BASH_REMATCH)
        [[ $line =~ ^[0-9a-f]{64}\ \ (.+)$ ]] && rel=${BASH_REMATCH[1]} && plain_path "$rel" || { echo 'Its file list has a bad line.'; return 1; }
        list[$rel]=${line:0:64}
    done < <(tail -n +2 "$d/FILES.sha256" | tr -d '\r')
    n=$(find "$d" -mindepth 1 -maxdepth 1 -type d | wc -l)
    root=$(find "$d" -mindepth 1 -maxdepth 1 -type d | head -n1)
    [[ $n == 1 && -n $root ]] && mv -- "$root" "$k/" || { echo 'It holds no kit folder.'; return 1; }
    root=$k/${root##*/}
    while IFS= read -r rel; do
        rel=${rel#./}
        [[ -n ${list[$rel]-} ]] || { echo "It has a file its list does not name: $rel"; return 1; }
        [[ $(sha256_of "$root/$rel") == "${list[$rel]}" ]] || { echo "Its $rel is not the one its list names."; return 1; }
        have[$rel]=1
    done < <(cd "$root" && find . -type f)
    for rel in "${!list[@]}"; do
        [[ -n ${have[$rel]-} ]] && continue
        player_path "$rel" && continue   # (never installed: the player's own stays)
        sum=''
        [[ -f $TOP/$rel ]] && sum=$(sha256_of "$TOP/$rel")
        [[ $sum == "${list[$rel]}" ]] || { echo "This kit's $rel is not its $current file."; return 1; }
        mkdir -p "$root/$(dirname "$rel")" && cp -p -- "$TOP/$rel" "$root/$rel" || return 1
        SAME[$rel]=1
    done
    nr=$(kit_root_of "$root")
    [[ -f $nr/MANIFEST.txt && -f $nr/VERSION.txt && -f $root/start-squadala.sh ]] || { echo 'It makes no Linux co-op kit.'; return 1; }
    new=$root
}
dir_version() {   # the release of a kit folder's VERSION.txt (at its top or in its "Squadala files")
    local first r
    r=$(kit_root_of "$1")
    [[ -f $r/VERSION.txt ]] || return 0
    IFS= read -r first <"$r/VERSION.txt" || true
    [[ $first =~ \(release\ ([^\)]+)\) ]] || return 0
    local v=${BASH_REMATCH[1]}   # (ver_ok matches again, which changes BASH_REMATCH)
    if ver_ok "$v"; then printf '%s\n' "$v"; fi
}
# Removes a folder, only one directly inside a previous/ of this kit (never the kit, never above it).
prev_rm() {
    local base name p
    for p in "$KIT/$PREV" "$TOP/$PREV" "$TOP/$KIT_HOME_NAME/$PREV"; do
        [[ $1 == "$p/"* ]] && { base=$p; break; }
    done
    name=${1#"${base:-/nowhere}/"}
    name=${name%/}
    [[ -n ${base:-} && -n $name && $name != */* && $name != . && $name != .. ]] || { warn "not removed (outside $PREV/): $1"; return 1; }
    rm -rf -- "${base:?}/$name"
}
# A kept kit folder that holds its whole version: every file its own MANIFEST.txt names (a backup-*/ of an update
# that failed while copying holds only some).
kit_complete() {
    local rel r
    r=$(kit_root_of "$1")
    [[ -f $r/MANIFEST.txt && ( -f $1/start-squadala.sh || -f $1/start-oot-coop.sh ) ]] || return 1
    while IFS= read -r rel; do
        rel=${rel%$'\r'}
        # MANIFEST.txt.tmp: v0.11.2 to v0.11.4 kits list their build's temp file, which never shipped.
        [[ -z $rel || $rel == '#'* || ${rel#"$KIT_HOME_NAME/"} == data/coop-options.ini || $rel == MANIFEST.txt.tmp ]] && continue
        plain_path "$rel" && ! player_path "$rel" || continue
        [[ -f $1/$rel ]] || return 1
    done <"$r/MANIFEST.txt"
}
# The version left, when the player went back to this one on purpose (stay-on-version.txt about this version).
stay_left() {
    local f=$KIT/$STAY s l
    [[ -f $f && -n $current ]] || return 0
    s=$(sed -n 's/^stay=//p' "$f" | tr -d '\r' | head -n1)
    l=$(sed -n 's/^left=//p' "$f" | tr -d '\r' | head -n1)
    [[ -n $s && -n $l && $(kit_version_compare "$s" "$current") == 0 ]] && printf '%s\n' "$l"
}
left=$(stay_left)
# A release the start offers: newer than this kit and, after going back, newer than the version left.
wanted() {
    [[ -n $1 && -n $current && $(kit_version_compare "$1" "$current") == 1 ]] || return 1
    [[ -z $left || $(kit_version_compare "$1" "$left") == 1 ]]
}
same_version_text() {
    say "Every player in a session needs the same version: $1 does not talk to other versions (the co-op protocol differs)."
    say "Tell your friends to go back too ($REVERT_CMD, or $UPDATE_CMD --version $1), or you cannot play together."
}
# How the game changes from kit $1 to kit $2: same, patches (the next start updates it: minutes) or pin (built again).
game_change() {
    local a b x y
    x=$(kit_root_of "$1")/data y=$(kit_root_of "$2")/data
    # (PIN + LINUX.txt: a 0.13 kit's Longshot 3 build; PIN-v4: the Longshot a 0.15.0+ kit's program is made from)
    a=$(cat "$x/longshot/PIN" "$x/longshot/PIN-v4" "$x/longshot/LINUX.txt" 2>/dev/null | tr -d '\r' | grep -E '^(release|commit|tag)=' || true)
    b=$(cat "$y/longshot/PIN" "$y/longshot/PIN-v4" "$y/longshot/LINUX.txt" 2>/dev/null | tr -d '\r' | grep -E '^(release|commit|tag)=' || true)
    if [[ $a != "$b" ]]; then echo pin; return; fi
    a=$(cat "$x"/longshot/patches/*.patch 2>/dev/null | sha256sum | cut -d" " -f1)
    b=$(cat "$y"/longshot/patches/*.patch 2>/dev/null | sha256sum | cut -d" " -f1)
    if [[ $a != "$b" ]]; then echo patches; else echo same; fi
}
game_change_text() {
    case $1 in
        pin) say "The co-op game is built again for $2 on the next start (Longshot changed between these versions: 15 to 45 minutes). Your saves are kept." ;;
        patches) say "The next start updates the co-op game for $2 (a few minutes). Your saves are kept." ;;
    esac
}

# 0.13.2 (row 438, as update.ps1's Merge-KitOptions 'options_native_on = 0132'): the native player is turned on again,
# once. 0.13.0/0.13.1 updates forced 'LICHII_COOP_NATIVE_PLAYER=0'; carrying players needs it on. When the player's
# data/coop-options.ini has no 'options_native_on = 0132' line, a '=0' / '=off' line becomes '=1' and the marker is
# added, so a 0 written afterwards stays. A file without the line stays without it (the module's default is on).
# Runs on every start (start.sh: update.sh --tidy, before the game starts) and after an update: an older kit's
# updater does not know it.
native_on_once() {
    local f=${1:-$KIT/data/coop-options.ini}
    local marker='^[[:space:]]*options_native_on[[:space:]]*=[[:space:]]*0132[[:space:]]*$'
    [[ -f $f ]] || return 0
    grep -qE "$marker" "$f" && return 0
    sed -i -E 's/^[[:space:]]*LICHII_COOP_NATIVE_PLAYER[[:space:]]*=[[:space:]]*(0|off)[[:space:]]*$/LICHII_COOP_NATIVE_PLAYER=1/' "$f" || return 1
    printf '\n# Which one-time changes Update made to this file (0132: the native player turned on again once for 0.13.2;\n# a 0 you write afterwards stays). Leave it as it is.\noptions_native_on = 0132\n' >>"$f"
}

# Every way in to this kit follows its start file (update.ps1 Update-KitStartLinks on Windows). A menu or desktop entry
# (*.desktop) or a Steam entry (userdata/<id>/config/shortcuts.vdf) that starts the kit's other start file when that one
# is gone, or start-oot-coop.sh (the name up to v0.11.3) once this version's MANIFEST.txt no longer has it, now starts
# the kit's own: start-squadala.sh after an update, start-oot-coop.sh after going back to a kit up to v0.11.2. Then
# start-oot-coop.sh goes when MANIFEST.txt no longer has it. Runs on every start (start.sh: update.sh --tidy) and after
# every update or going back. OOT_COOP_SHORTCUT_DIRS (':'-separated) and OOT_COOP_STEAM_DIR replace the places (tests);
# with OOT_COOP_SHORTCUT_DIRS alone no Steam list is touched.
# A menu or desktop entry that starts revert.sh, a Character Select file or another Tools file of this kit where it was before the layout
# changed now starts it where it is (Tools/ in a clean kit, the top in an old one); update.ps1's "moved, same name" rule.
tidy_tools_links() {
    local dirs=() d f c n name a b
    if [[ -n ${OOT_COOP_SHORTCUT_DIRS-} ]]; then IFS=: read -r -a dirs <<<"$OOT_COOP_SHORTCUT_DIRS"
    else dirs=("${XDG_DATA_HOME:-$HOME/.local/share}/applications" "$(xdg-user-dir DESKTOP 2>/dev/null || echo "$HOME/Desktop")"); fi
    for name in revert.sh uninstall-character-select.sh reinstall-character-select.sh uninstall-squadala.sh choose-game-file.sh; do
        if [[ -f $TOP/$KIT_TOOLS_NAME/$name && ! -f $TOP/$name ]]; then a=$TOP/$name b=$TOP/$KIT_TOOLS_NAME/$name
        elif [[ -f $TOP/$name && ! -f $TOP/$KIT_TOOLS_NAME/$name ]]; then a=$TOP/$KIT_TOOLS_NAME/$name b=$TOP/$name
        else continue; fi
        for d in "${dirs[@]}"; do
            [[ -n $d && -d $d ]] || continue
            for f in "$d"/*.desktop; do
                [[ -f $f && -w $f ]] && grep -qF -- "$a" "$f" || continue
                c=$(cat -- "$f"; printf x) || continue
                c=${c%x}
                n=${c//"$a\""/"$b\""}; n=${n//"$a "/"$b "}; n=${n//"$a"$'\n'/"$b"$'\n'}
                [[ $n == "$c" ]] && continue
                printf '%s' "$n" >"$f.squadala-new" && mv -f -- "$f.squadala-new" "$f" && echo "The menu entry ${f##*/} now starts ${b#"$TOP"/}."
            done
        done
    done
    return 0
}

tidy_start_links() {
    tidy_tools_links
    local to from retire=0 dirs=() lists=() d f c n s q qt e et steam
    if [[ -f $TOP/start-squadala.sh ]]; then to=start-squadala.sh from=start-oot-coop.sh
    elif [[ -f $TOP/start-oot-coop.sh ]]; then to=start-oot-coop.sh from=start-squadala.sh
    else return 0; fi
    if [[ $to == start-squadala.sh && -f $TOP/$from && -f $TOP/MANIFEST.txt ]] &&
        ! tr -d '\r' <"$TOP/MANIFEST.txt" | grep -qxF -- "$from"; then retire=1; fi
    [[ -f $TOP/$from ]] && ((!retire)) && return 0
    if [[ -n ${OOT_COOP_SHORTCUT_DIRS-} ]]; then
        IFS=: read -r -a dirs <<<"$OOT_COOP_SHORTCUT_DIRS"
    else
        dirs=("${XDG_DATA_HOME:-$HOME/.local/share}/applications" "$(xdg-user-dir DESKTOP 2>/dev/null || echo "$HOME/Desktop")")
    fi
    if [[ -n ${OOT_COOP_STEAM_DIR-} ]]; then
        lists=("$OOT_COOP_STEAM_DIR"/userdata/*/config/shortcuts.vdf)
    elif [[ -z ${OOT_COOP_SHORTCUT_DIRS-} ]]; then
        for steam in "$HOME/.steam/steam" "${XDG_DATA_HOME:-$HOME/.local/share}/Steam" "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam"; do
            for f in "$steam"/userdata/*/config/shortcuts.vdf; do
                [[ -f $f ]] || continue
                f=$(readlink -f -- "$f")
                [[ " ${lists[*]-} " == *" $f "* ]] || lists+=("$f")
            done
        done
    fi
    # The path as written in a .desktop Exec= line ("...": \ " ` $ escaped, as start.sh writes it) and as plain text.
    q=${TOP//\\/\\\\}; q=${q//\"/\\\"}; q=${q//\`/\\\`}; q=${q//\$/\\\$}
    for d in "${dirs[@]}"; do
        [[ -n $d && -d $d ]] || continue
        for f in "$d"/*.desktop; do
            [[ -f $f && -w $f ]] || continue
            c=$(cat -- "$f"; printf x) || continue
            c=${c%x}
            n=${c//"$q/$from"/"$q/$to"}
            [[ $q == "$TOP" ]] || n=${n//"$TOP/$from"/"$TOP/$to"}
            [[ $n == "$c" ]] && continue
            printf '%s' "$n" >"$f.squadala-new" && mv -f -- "$f.squadala-new" "$f" &&
                echo "The menu entry ${f##*/} now starts $to."
        done
    done
    # Steam keeps each path as plain text between its binary fields (no lengths), so the path is swapped in place.
    e=$(printf '%s' "$TOP/$from" | sed 's#[]\/$*.^[]#\\&#g')
    et=$(printf '%s' "$TOP/$to" | sed 's/[\/&]/\\&/g')
    for f in "${lists[@]-}"; do
        [[ -n $f && -f $f ]] && LC_ALL=C grep -qaF -- "$TOP/$from" "$f" || continue
        cp -p -- "$f" "$f.before-squadala" &&
            LC_ALL=C sed "s/$e/$et/g" "$f" >"$f.squadala-new" && mv -f -- "$f.squadala-new" "$f" || continue
        s='.'
        pgrep -x steam >/dev/null 2>&1 && s=' (after Steam restarts; until then start it from the kit folder).'
        echo "Your Steam entry for this kit now starts $to$s"
    done
    ((retire)) && rm -f -- "$TOP/$from"
    return 0
}

if [[ $action == tidy ]]; then
    [[ -f $MARKERF ]] || { native_on_once || true; tidy_start_links; }
    exit 0
fi

if [[ $action == status ]]; then
    [[ -f $MARKERF ]] && { echo unfinished; exit 0; }
    found=$(newest_release)
    (($? == 2)) && { echo 'failed GitHub did not answer (no network, or GitHub turned the check away)'; exit 0; }
    read -r tag _ <<<"$found"
    wanted "${tag-}" && echo "newer $tag"
    exit 0
fi

back=0
if [[ $action == revert ]]; then
    [[ -f $MARKERF ]] && { echo "An update of this kit did not finish: run $UPDATE_CMD to finish it first, then $REVERT_CMD."; exit 1; }
    tag='' new=''
    for d in "$KIT/$PREV"/*/ "$KIT"/backup-*/; do
        d=${d%/}
        [[ -d $d && $d != *.part ]] && kit_complete "$d" || continue
        v=$(dir_version "$d")
        [[ -n $v ]] || continue
        [[ -n $current && $(kit_version_compare "$v" "$current") != -1 ]] && continue
        if [[ -z $tag || $(kit_version_compare "$v" "$tag") == 1 ]]; then tag=$v new=$d; fi
    done
    if [[ -z $tag ]]; then
        echo 'This kit keeps no older version (an update keeps the one it replaces, from 0.11 on). To install an older'
        echo "release: $UPDATE_CMD --version <tag>, such as --version v0.11.0 (https://github.com/$REPO/releases)."
        exit 1
    fi
    echo "This kit: ${current:-?}. Going back to $tag (kept in ${new#"$KIT"/}/)."
    same_version_text "$tag"
    game_change_text "$(game_change "$KIT" "$new")" "$tag"
    echo "Your saves, settings and coop-options.ini are kept, and so is ${current:-this version}: $UPDATE_CMD goes forward again."
    if ((!yes)); then
        read -r -p "Go back to $tag? [Y/n] " a || a=y
        [[ $a =~ ^[nN] ]] && { echo 'Nothing changed.'; exit 1; }
    fi
    kit_game_running && { echo 'Close the game of this kit first.'; exit 1; }
    back=1
    work=$(mktemp -d "${TMPDIR:-/tmp}/oot-coop-update-XXXXXX")
    trap 'rm -rf "$work"' EXIT
else
    if [[ -n $want_tag ]]; then
        found=$(WANT_TAG=$want_tag newest_release)
        if [[ -z $found && -z ${OOT_COOP_UPDATE_API-} ]]; then
            found=$(API="https://api.github.com/repos/$REPO/releases/tags/$want_tag" WANT_TAG=$want_tag newest_release)
        fi
        read -r tag zip_url sha_url dzip_url dsha_url <<<"$found"
        [[ -n ${tag-} ]] || { echo "No release $want_tag with a Linux kit was found (https://github.com/$REPO/releases)."; exit 1; }
        cmp=$(kit_version_compare "$tag" "${current:-0.0.0-a}")
        if [[ ! -f $MARKERF && $cmp == 0 ]]; then echo "This kit is $current already."; exit 0; fi
        [[ $cmp == -1 ]] && back=1
    else
        read -r tag zip_url sha_url dzip_url dsha_url < <(newest_release) || { echo 'Could not read the release list (no network, or GitHub is down).'; exit 1; }
        if [[ ! -f $MARKERF ]] && [[ -n $current && $(kit_version_compare "$tag" "$current") != 1 ]]; then
            echo "This kit is ${current:-not a release}; the newest release is $tag. Nothing to do."
            exit 0
        fi
    fi
    if [[ $action == check ]]; then
        if wanted "$tag" || [[ -n $want_tag ]]; then
            echo "Co-op $tag is out (this kit: ${current:-not a release}). Start start-squadala.sh to update."
        else
            echo "You stay on $current (you went back from $left); $tag is out. $UPDATE_CMD goes forward again."
        fi
        exit 0
    fi
    if [[ $action == launch && -n $left ]] && { [[ $(kit_auto_update) == yes ]] || ! kit_tty; }; then
        # (auto_update = ask in a terminal: start.sh asked already; with no terminal nobody was asked: it stays)
        a=n
        kit_tty && { read -r -t 20 -p "You went back to $current on purpose. Co-op $tag is out, newer than $left. Update now? [y/N] (type Y or N, then Enter; no answer in 20 s: no) " a || a=n; }
        [[ $a =~ ^[yY] ]] || { echo "Staying on $current. $UPDATE_CMD updates when you want."; exit 0; }
    fi
    if ((back)); then
        same_version_text "$tag"
        echo "This version (${current:-?}) is kept in $PREV/: $UPDATE_CMD goes forward again."
    fi
    if ((!yes)); then
        if ((back)); then q="Go back from ${current:-?} to $tag?"; else q="Update this kit from ${current:-?} to $tag?"; fi
        read -r -p "$q Your saves and settings are kept. [Y/n] " a || a=n
        [[ $a =~ ^[nN] ]] && exit 1
    fi
    kit_game_running && { echo 'Close the game of this kit first.'; exit 1; }

    work=$(mktemp -d "${TMPDIR:-/tmp}/oot-coop-update-XXXXXX")
    trap 'rm -rf "$work"' EXIT
    new=''
    # The changed-files zip when this kit is the release it was made from (delta_kit); any problem with it: the whole zip.
    if [[ -n $dzip_url && $dzip_url != - && -n $dsha_url && $dsha_url != - && $KIT != "$TOP" && -n $current && ! -f $MARKERF ]] && ((!back)) && update_changed; then
        echo "Downloading only what changed since $current ..."
        if delta_kit "$dzip_url" "$dsha_url"; then
            echo "Every file checked against the release's list: ${#SAME[@]} unchanged files stay as they are."
        else
            new='' SAME=()
            echo 'The changed-files update cannot be used: downloading the whole kit.'
        fi
    fi
    if [[ -z $new ]]; then
        echo "Downloading co-op $tag ..."
        fetch "$zip_url" "$work/kit.zip" && KIT_QUIET_FETCH=1 fetch "$sha_url" "$work/kit.sha256" || { echo 'The download failed.'; exit 1; }
        want=$(grep -oE '[0-9a-fA-F]{64}' "$work/kit.sha256" | head -n1 | tr 'A-F' 'a-f')
        [[ -n $want && $want == "$(sha256_of "$work/kit.zip")" ]] || { echo 'The download is damaged (its SHA-256 does not match); nothing was changed.'; exit 1; }
        echo "SHA-256 checked: $want"
        # The release signature, when gh can check it (as update.ps1 and the old Linux kit's update.sh do).
        verify=auto
        grep -qE '^[[:space:]]*verify_signature[[:space:]]*=[[:space:]]*no[[:space:]]*$' "$DATA/coop-options.ini" 2>/dev/null && verify=no
        if [[ $verify == no ]]; then
            echo 'Signature check skipped (verify_signature = no).'
        elif [[ $zip_url != https://* ]] || ! command -v gh >/dev/null; then
            :  # a local test download, or no GitHub CLI: the SHA-256 is the check
        else
            # (gh's login asked only after a failed check, as in delta_kit)
            cp "$work/kit.zip" "$work/${zip_url##*/}"
            if gh attestation verify "$work/${zip_url##*/}" --repo "$REPO" --signer-workflow "$REPO/.github/workflows/release-attest.yml" >"$work/verify.txt" 2>&1; then
                echo 'Signature: OK (signed by our release workflow).'
            elif [[ -z ${OOT_COOP_VERIFY_NO_AUTH_CHECK-} ]] && ! gh auth status >/dev/null 2>&1; then
                echo "Signature not checked: the GitHub CLI is not logged in ('gh auth login'). The SHA-256 is checked."
            else
                tail -n 2 "$work/verify.txt"
                echo "The download's release signature does not check. Nothing changed."
                echo 'A release only minutes old may not be signed yet: try again later. To update on the SHA-256 alone,'
                echo "put 'verify_signature = no' in data/coop-options.ini."
                exit 1
            fi
        fi
        unzip_to "$work/kit.zip" "$work/new" >/dev/null || { echo 'The download is damaged (it does not unpack); nothing was changed.'; exit 1; }
        new=$(find "$work/new" -mindepth 1 -maxdepth 1 -type d | head -n1)
        # (start-oot-coop.sh: the start file's name up to v0.11.2, when going back; MANIFEST.txt and VERSION.txt at the
        # top of an old kit, in "Squadala files" of a clean one)
        [[ -n $new ]] && nr=$(kit_root_of "$new")
        [[ -n $new && -f $nr/MANIFEST.txt && -f $nr/VERSION.txt && ( -f $new/start-squadala.sh || -f $new/start-oot-coop.sh ) ]] ||
            { echo 'The download is not a Linux co-op kit; nothing was changed.'; exit 1; }
    fi
fi
change=$(game_change "$KIT" "$new")
newroot=$(kit_root_of "$new")
# Every MANIFEST line names a file TOP-relative, in both layouts: an old kit's MANIFEST.txt is at its top, a clean
# kit's in "Squadala files/" with lines such as "Squadala files/scripts/start.sh" (kit-layout.sh).
tr -d '\r' <"$newroot/MANIFEST.txt" >"$work/new-manifest"
if [[ -f $KIT/MANIFEST.txt ]]; then tr -d '\r' <"$KIT/MANIFEST.txt" >"$work/old-manifest"; else : >"$work/old-manifest"; fi
# The layouts: this kit's (CUR_PFX) and the new one's (NEW_PFX): '' old, "Squadala files/" clean. NEWH: the new home.
CUR_PFX='' NEW_PFX=''
[[ $KIT != "$TOP" ]] && CUR_PFX="$KIT_HOME_NAME/"
grep -qF -- "$KIT_HOME_NAME/" "$work/new-manifest" && NEW_PFX="$KIT_HOME_NAME/"
NEWH=$TOP${NEW_PFX:+/$KIT_HOME_NAME}
cross=0
[[ $CUR_PFX != "$NEW_PFX" ]] && cross=1
# Left as they are: the newer updater, when going back (across the layouts it is written at the old kit's places).
# (leave REL write: across the layouts the new kit's copy is not written, this one is, below; its old place is emptied)
leave() {
    ((back)) || return 1
    local r=${1#"$KIT_HOME_NAME/"}
    [[ " $UPDATER_FILES " == *" $r "* ]] || return 1
    ((!cross)) || [[ ${2-} == write && $r == scripts/* ]]
}
# This version's own files to previous/<version>.part/ (renamed once the update went through), not from a
# half-done kit, and never the player's coop-options.ini. Kept TOP-relative, as the kit had them.
part=''
if [[ -n $current && ! -f $MARKERF ]]; then
    part=$NEWH/$PREV/$current.part
    { [[ ! -e $part ]] || prev_rm "$part"; } && mkdir -p "$part" &&
    { cat "$work/old-manifest" "$work/new-manifest"; printf '%s\n' "${CUR_PFX}MANIFEST.txt" "${CUR_PFX}VERSION.txt"; } |
        sort -u | while IFS= read -r rel; do
            [[ $rel != '#'* ]] && plain_path "$rel" && ! player_path "$rel" && [[ ${rel#"$KIT_HOME_NAME/"} != data/coop-options.ini && -f $TOP/$rel ]] || continue
            mkdir -p "$part/$(dirname "$rel")" && cp -p -- "$TOP/$rel" "$part/$rel" || exit 1
        done || { warn "could not keep $current in $PREV/; going on without it."; prev_rm "$part"; part=''; }
fi

backup=$NEWH/backup-${current:-unknown}
mkdir -p "$backup"
echo "Updating this kit from ${current:-?} to $tag (old files go to ${backup#"$TOP"/}/)." | tee "$MARKERF"
restore() {
    echo 'The update failed; putting the old files back.'
    ((cross)) && kit_layout_undo "$TOP"
    (cd "$backup" && find . -type f) | while IFS= read -r f; do
        f=${f#./}
        mkdir -p "$TOP/$(dirname "$f")" && cp -p -- "$backup/$f" "$TOP/$f"
    done
    rm -f "$MARKERF"
    [[ -n $part ]] && prev_rm "$part"
    exit 1
}
keep_old() {   # keep_old REL: this kit's file (TOP-relative) to the backup before it changes
    [[ -f $TOP/$1 && ! -f $backup/$1 ]] || return 0
    mkdir -p "$backup/$(dirname "$1")" && cp -p -- "$TOP/$1" "$backup/$1"
}
put() {   # put REL FROM: FROM written at REL beside, then renamed over (bash keeps reading a running script's old file)
    keep_old "$1" || return 1
    mkdir -p "$TOP/$(dirname "$1")" && cp -p -- "$2" "$TOP/$1.update-new" && mv -f -- "$TOP/$1.update-new" "$TOP/$1"
}

# Stop-safe order (design R2 item 2): 1 the new kit's files, home first, then Tools/, then the top's start files (the
# start file exists at every step and finds whichever scripts/start.sh is there); 2 across the layouts, the player's
# items moved (journal); 3 coop-options.ini; 4 the old files that left the kit, the top ones last; 5 MANIFEST.txt and
# VERSION.txt. A stop at any step: update-in-progress.txt (top) and the next start or update finishes it.
mapfile -t files < <(grep -v '^#' "$work/new-manifest" | grep -vxF -e "${NEW_PFX}MANIFEST.txt" -e "${NEW_PFX}VERSION.txt" |
    awk -v h="$KIT_HOME_NAME/" -v t="$KIT_TOOLS_NAME/" '{ k = (index($0, h) == 1 || (h != "" && index($0, "/") && index($0, t) != 1)) ? 0 : (index($0, t) == 1 ? 1 : 2); print k "\t" $0 }' |
    LC_ALL=C sort -s -k1,1 | cut -f2-)
for rel in "${files[@]}"; do
    plain_path "$rel" && ! player_path "$rel" && ! leave "$rel" write || continue
    [[ ${rel#"$KIT_HOME_NAME/"} == data/coop-options.ini ]] && continue   # (step 3)
    [[ -n ${SAME[$rel]-} ]] && continue   # (the changed-files update proved it the same: left as it is)
    [[ -f $new/$rel ]] || continue
    put "$rel" "$new/$rel" || restore
done
if ((back && cross)); then
    # Going back across the layouts: this newer updater at the old kit's places (scripts/), so it goes forward again.
    for r in $UPDATER_FILES; do
        [[ $r == scripts/* && -f $KIT/$r ]] || continue
        put "${NEW_PFX}$r" "$KIT/$r" || restore
    done
fi
if ((cross)); then
    if [[ -n $NEW_PFX ]]; then kit_layout_move "$TOP" update || restore
    else kit_layout_unmove "$TOP" "$work/old-manifest" || restore; fi
elif [[ -n $NEW_PFX ]]; then
    kit_layout_move "$TOP" update || restore   # (a clean kit whose top still has old items)
fi
# Going back, the version put back is in this kit's previous/: the move above took it along (home <-> top).
if [[ ! -d $new ]]; then
    case $new in
        "$TOP/$KIT_HOME_NAME/"*) moved=$TOP/${new#"$TOP/$KIT_HOME_NAME/"} ;;
        "$TOP/"*) moved=$TOP/$KIT_HOME_NAME/${new#"$TOP/"} ;;
        *) moved= ;;
    esac
    [[ -n $moved && -d $moved ]] || { echo "The version to put back is not in $PREV/ any more; nothing more was changed."; restore; }
    new=$moved newroot=$(kit_root_of "$moved")
fi
opt=$NEWH/data/coop-options.ini
if [[ -f $newroot/data/coop-options.ini ]]; then
    if [[ ! -f $opt ]]; then
        mkdir -p "$NEWH/data" && cp -p -- "$newroot/data/coop-options.ini" "$opt" || restore
    elif ((!back)); then
        # The player's values stay; a switch the new kit names and this file does not is appended behind '#'.
        # Going back: the player's file stays as it is (an older kit ignores a newer switch).
        keep_old "${NEW_PFX}data/coop-options.ini" || restore
        kit_options_add "$opt" "$newroot/data/coop-options.ini" || restore
        # The native player on again once (0.13.2): native_on_once, also run at every start.
        native_on_once "$opt" || restore
    fi
fi
# Files that left the kit: moved to the backup (the top's own files last).
while IFS= read -r rel; do
    plain_path "$rel" && ! player_path "$rel" && ! leave "$rel" || continue
    grep -qxF -- "$rel" "$work/new-manifest" && continue
    if [[ -f $TOP/$rel ]]; then keep_old "$rel" && rm -f -- "$TOP/$rel" || restore; fi
done < <(grep -v '^#' "$work/old-manifest" | awk '{ print (index($0, "/") ? 0 : 1) "\t" $0 }' | LC_ALL=C sort -s -k1,1 | cut -f2-)
if ((cross)); then
    if [[ -n $NEW_PFX ]]; then kit_layout_prune "$TOP/scripts"; kit_layout_prune "$TOP/data"
    else kit_layout_unmove_done "$TOP"; fi
fi
for rel in "${NEW_PFX}MANIFEST.txt" "${NEW_PFX}VERSION.txt"; do
    [[ -f $new/$rel ]] && { put "$rel" "$new/$rel" || restore; }
done
chmod +x "$TOP"/start-*.sh "$TOP"/collect-logs.sh "$TOP/$KIT_TOOLS_NAME"/*.sh "$TOP"/*-character-select.sh "$TOP/revert.sh" "$TOP/uninstall-squadala.sh" "$TOP/choose-game-file.sh" "$NEWH"/scripts/*.sh 2>/dev/null || true
rm -f "$MARKERF"
# previous/<version>/, the last $KEEP_PREV of them.
if [[ -n $part && -d $part ]]; then
    { [[ ! -e ${part%.part} ]] || prev_rm "${part%.part}"; } && mv -- "$part" "${part%.part}" && touch -- "${part%.part}"
    i=0
    while IFS= read -r d; do
        i=$((i + 1))
        ((i > KEEP_PREV)) && prev_rm "$d"
    done < <(ls -1dt -- "$NEWH/$PREV"/*/ 2>/dev/null)
fi
UPDATE_CMD=$(update_cmd) REVERT_CMD=$(revert_cmd)
if ((back)); then
    l=$left
    [[ -n $l && $(kit_version_compare "$l" "${current:-0.0.0-a}") == 1 ]] || l=${current:-$tag}
    printf '# You went back to %s on purpose (revert.sh or update.sh --version). Starting the kit does not update to\n# %s or older again; a newer release is asked about first. %s goes forward and removes this file.\nstay=%s\nleft=%s\n' \
        "$tag" "$l" "$UPDATE_CMD" "$tag" "$l" >"$NEWH/$STAY"
    echo "Done: this kit is co-op $tag again. The replaced files are in ${backup#"$TOP"/}/."
    game_change_text "$change" "$tag"
    echo "Starting the kit stays on $tag now; it asks only when a release newer than $l comes out. $UPDATE_CMD goes forward."
    echo 'Tell the others in your session to go back too: everyone needs the same version.'
    tidy_start_links
    exit 0
fi
rm -f -- "$NEWH/$STAY"
echo "Done: this kit is co-op $tag. Your old files are in ${backup#"$TOP"/}/."
((cross)) && [[ -n $NEW_PFX ]] && echo "This folder is tidy now: the tools are in $KIT_TOOLS_NAME, everything else in $KIT_HOME_NAME. Your saves, settings and game are where they were."
((${#KIT_LAYOUT_NOTES[@]})) && echo "Not Squadala's, left as they are: $(printf '%s, ' "${KIT_LAYOUT_NOTES[@]}" | sed 's/, $//')"
game_change_text "$change" "$tag"
[[ -n $part && -n $current ]] && echo "Changed your mind? $REVERT_CMD goes back to $current (kept in $NEW_PFX$PREV/$current/)."
tidy_start_links
[[ $action == launch ]] && exit 3
exit 0
