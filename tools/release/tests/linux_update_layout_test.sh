#!/usr/bin/env bash
# K6 of design-kit-cleanup: the Linux kit across the layouts (tools/release/kit/linux-longshot: scripts/update.sh,
# scripts/kit-layout.sh, start-squadala.sh, collect-logs.sh, Tools/). The Linux twin of update_layout_test.ps1.
#   bash tools/release/tests/linux_update_layout_test.sh       (Linux; CI's linux job runs it)
# Fake releases (no network, no game): v0.14.0 = the Linux bridge (old flat layout, this branch's scripts,
# Squadala-<tag>-linux.zip.sha256) and v0.14.1 (clean: start-squadala.sh, collect-logs.sh, Tools, "Squadala files";
# Squadala-<tag>-linux.sha256 only). Chain: a real v0.13.7 kit (tests/fixtures/linux-longshot-v0.13.7: its update.sh
# and lib.sh) does not see the clean zip and takes the bridge; the bridge takes the clean zip; Tools/revert.sh goes back
# to the bridge's old layout; forward again. Player files (the built game, saves, coop-options.ini values, logs,
# Character Select, a randomizer seed, a file of their own, menu entries) survive every step. Also: a fresh unzip, a
# clean zip unzipped over an old folder (the start's tidy-up), the layout move stopped after every move (the next run
# finishes it, same tree as an unbroken run), collect-logs in both layouts. A path with spaces throughout.
set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
release=$(dirname "$here")
src=$release/kit/linux-longshot
old_fix=$here/fixtures/linux-longshot-v0.13.7
failed=0
check() {  # check "what" command...
    local what=$1
    shift
    if "$@"; then echo "ok   $what"; else echo "FAIL $what"; failed=$((failed + 1)); fi
}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/squadala-k6-test-XXXXXX")   # (no space: the release URLs; the kits below have spaces)
trap '[ -n "${KEEP_TMP-}" ] || rm -rf "$tmp"' EXIT
[ -n "${KEEP_TMP-}" ] && echo "tmp: $tmp"
py=$(command -v "${TEST_PYTHON:-python3}")
[[ -n $py ]] || { echo "no Python 3 (${TEST_PYTHON:-python3}): set TEST_PYTHON"; exit 1; }
export HOME=$tmp/home XDG_DATA_HOME=$tmp/xdg OOT_COOP_SHORTCUT_DIRS=$tmp/xdg/applications OOT_COOP_NO_SHORTCUT=1
mkdir -p "$HOME" "$OOT_COOP_SHORTCUT_DIRS"
H='Squadala files'

manifest() {   # manifest TOP [HOME-PREFIX]: MANIFEST.txt of a fake kit, top-relative, as make_kit_linux.sh writes it
    local m=${2:+$2/}MANIFEST.txt
    (cd "$1" && { echo "# Files of a test kit. Do not edit."; { echo "$m"; find . -type f ! -path "./$m" ! -path "./$m.tmp" | sed 's|^\./||'; } | LC_ALL=C sort; } >"$m.tmp" && mv "$m.tmp" "$m")
}
kit_data() {   # kit_data HOME TAG: the kit's own data files
    mkdir -p "$1/data/longshot" "$1/data/server"
    printf 'module %s\n' "$2" >"$1/data/longshot/hookshot_coop.so"
    printf 'server\n' >"$1/data/server/coop_server"
    { cat "$release/kit/coop-options.ini"; [[ $2 == v0.14.1 ]] && printf '# A new switch.\nLICHII_COOP_NEW_THING=1\n'; } >"$1/data/coop-options.ini"
    printf 'kit: Squadala-%s-linux (release %s)\n' "$2" "$2" >"$1/VERSION.txt"
}
make_old() {   # make_old DIR TAG [fixture]: an old-layout kit; with a fixture, that release's own updater
    mkdir -p "$1/scripts"
    cp "$src/start-squadala.sh" "$src/Tools/README.txt" "$src/Tools/revert.sh" "$src/Tools/"*-character-select.sh "$1/"
    cp "$src"/scripts/*.sh "$1/scripts/"
    if [[ -n ${3-} ]]; then
        rm -f "$1/scripts/kit-layout.sh"
        cp "$3/start-squadala.sh" "$3/revert.sh" "$1/" && cp "$3/scripts/update.sh" "$3/scripts/lib.sh" "$1/scripts/"
    fi
    kit_data "$1" "$2"
    manifest "$1"
}
make_clean() {   # make_clean DIR TAG: a clean kit
    mkdir -p "$1/$H/scripts" "$1/Tools"
    cp "$src/start-squadala.sh" "$src/collect-logs.sh" "$1/"
    cp "$src/Tools/"* "$1/Tools/"
    cp "$src"/scripts/*.sh "$1/$H/scripts/"
    kit_data "$1/$H" "$2"
    manifest "$1" "$H"
}
zipit() {   # zipit DIR ZIP: the zip with DIR's name as its one top folder
    (cd "$(dirname "$1")" && "$py" -c 'import os, sys, zipfile
z = zipfile.ZipFile(sys.argv[1], "w")
for d, _, fs in os.walk(sys.argv[2]):
    for f in fs: z.write(os.path.join(d, f))
z.close()' "$2" "$(basename "$1")")
}
top_list() { (cd "$1" && ls -A | LC_ALL=C sort | tr '\n' '|'); }

# --- The releases --------------------------------------------------------------------------------
rel=$tmp/rel
mkdir -p "$rel/b" "$rel/c"
make_old "$rel/b/Squadala-v0.14.0-linux" v0.14.0
zipit "$rel/b/Squadala-v0.14.0-linux" "$rel/Squadala-v0.14.0-linux.zip"
(cd "$rel" && sha256sum Squadala-v0.14.0-linux.zip >Squadala-v0.14.0-linux.zip.sha256)
make_clean "$rel/c/Squadala-v0.14.1-linux" v0.14.1
zipit "$rel/c/Squadala-v0.14.1-linux" "$rel/Squadala-v0.14.1-linux.zip"
(cd "$rel" && sha256sum Squadala-v0.14.1-linux.zip >Squadala-v0.14.1-linux.sha256)
cat >"$rel/releases.json" <<EOF
[{"tag_name": "v0.14.1", "assets": [
  {"browser_download_url": "$rel/Squadala-v0.14.1-linux.zip"},
  {"browser_download_url": "$rel/Squadala-v0.14.1-linux.sha256"}]},
 {"tag_name": "v0.14.0", "assets": [
  {"browser_download_url": "$rel/Squadala-v0.14.0-linux.zip"},
  {"browser_download_url": "$rel/Squadala-v0.14.0-linux.zip.sha256"}]}]
EOF
export OOT_COOP_UPDATE_API=$rel/releases.json

player_files() {   # player_files DATA TOP: a player's things
    mkdir -p "$1/game/saves" "$1/game/mods/OoT Character Select" "$1/game/mods/oot-remake-randomizer" "$1/logs" "$1/builder"
    printf 'my save\n' >"$1/game/saves/file1.sav"
    printf 'cs\n' >"$1/game/mods/OoT Character Select/mod.txt"
    printf 'seed\n' >"$1/game/mods/oot-remake-randomizer/seed.txt"
    printf 'start log\n' >"$1/logs/start.log"
    printf 'built\n' >"$1/builder/stamp"
    sed -i 's/^auto_update = .*/auto_update = yes/' "$1/coop-options.ini"
    printf 'mine\n' >"$2/my notes.txt"
}
player_kept() {   # player_kept DATA TOP WHAT
    check "$3: saves, Character Select, the seed, logs and the build kept" bash -c \
        '[ "$(cat "$1/game/saves/file1.sav")" = "my save" ] && [ -f "$1/game/mods/OoT Character Select/mod.txt" ] && [ -f "$1/game/mods/oot-remake-randomizer/seed.txt" ] && [ -f "$1/logs/start.log" ] && [ -f "$1/builder/stamp" ]' _ "$1"
    check "$3: the player's coop-options.ini values kept" grep -qx 'auto_update = yes' "$1/coop-options.ini"
    check "$3: the player's own file at the top is left there" [ "$(cat "$2/my notes.txt" 2>/dev/null)" = mine ]
}

# --- 1. A real v0.13.7 kit: its updater does not see the clean zip and takes the bridge ---------------
k="$tmp/My Squadala kit"
make_old "$k" v0.13.7 "$old_fix"
player_files "$k/data" "$k"
printf '[Desktop Entry]\nExec=bash "%s/revert.sh"\n' "$k" >"$OOT_COOP_SHORTCUT_DIRS/revert.desktop"
check 'v0.13.7 updater: the newer release it sees is the bridge v0.14.0 (not the clean v0.14.1)' \
    [ "$(bash "$k/scripts/update.sh" --status)" = 'newer v0.14.0' ]
bash "$k/scripts/update.sh" --yes </dev/null >"$tmp/u1.txt" 2>&1
check 'v0.13.7 -> bridge v0.14.0: done, still the old layout, the new updater and kit-layout.sh in' bash -c \
    'grep -q v0.14.0 "$1/VERSION.txt" && [ -f "$1/scripts/kit-layout.sh" ] && [ ! -e "$1/Tools" ] && [ ! -e "$1/Squadala files" ]' _ "$k"
player_kept "$k/data" "$k" 'v0.13.7 -> bridge'

# --- 2. The bridge takes the clean zip: the folder is tidy --------------------------------------------
check 'bridge updater: the newer release is v0.14.1 (the -linux.sha256 name)' [ "$(bash "$k/scripts/update.sh" --status)" = 'newer v0.14.1' ]
bash "$k/scripts/update.sh" --yes </dev/null >"$tmp/u2.txt" 2>&1
check 'bridge -> v0.14.1: the top is start-squadala.sh, collect-logs.sh, Tools, "Squadala files" (+ the player'"'"'s own file)' \
    [ "$(top_list "$k")" = "Squadala files|Tools|collect-logs.sh|my notes.txt|start-squadala.sh|" ]
check 'bridge -> v0.14.1: VERSION.txt and MANIFEST.txt in "Squadala files", the new module in' bash -c \
    'grep -q v0.14.1 "$1/Squadala files/VERSION.txt" && [ -f "$1/Squadala files/MANIFEST.txt" ] && [ "$(cat "$1/Squadala files/data/longshot/hookshot_coop.so")" = "module v0.14.1" ]' _ "$k"
check 'bridge -> v0.14.1: says the folder is tidy and names the player'"'"'s file once' bash -c \
    'grep -q "This folder is tidy now" "$1" && [ "$(grep -c "my notes.txt" "$1")" = 1 ]' _ "$tmp/u2.txt"
check 'bridge -> v0.14.1: no update marker left; the old version kept for Revert' bash -c \
    '[ ! -e "$1/update-in-progress.txt" ] && grep -q v0.14.0 "$1/Squadala files/previous/v0.14.0/VERSION.txt"' _ "$k"
player_kept "$k/$H/data" "$k" 'bridge -> v0.14.1'
check 'bridge -> v0.14.1: the new switch is added to the player'"'"'s coop-options.ini as a comment' grep -q '^# LICHII_COOP_NEW_THING=1$' "$k/$H/data/coop-options.ini"
check 'bridge -> v0.14.1: the menu entry that started revert.sh starts Tools/revert.sh' grep -qF "$k/Tools/revert.sh\"" "$OOT_COOP_SHORTCUT_DIRS/revert.desktop"
check 'bridge -> v0.14.1: nothing newer' [ -z "$(bash "$k/$H/scripts/update.sh" --status)" ]
check 'bridge -> v0.14.1: it says how to go back (Tools/revert.sh)' grep -q 'bash Tools/revert.sh goes back to v0.14.0' "$tmp/u2.txt"

# --- 3. Tools/revert.sh: back to the bridge's old layout ----------------------------------------------
bash "$k/Tools/revert.sh" --yes </dev/null >"$tmp/r.txt" 2>&1
check 'Tools/revert.sh: back on v0.14.0, the old layout (revert.sh, scripts/ at the top; no Tools, no "Squadala files")' bash -c \
    'grep -q v0.14.0 "$1/VERSION.txt" && [ -f "$1/revert.sh" ] && [ -f "$1/scripts/update.sh" ] && [ ! -e "$1/Tools" ] && [ ! -e "$1/Squadala files" ]' _ "$k"
player_kept "$k/data" "$k" 'Tools/revert.sh'
check 'Tools/revert.sh: the menu entry starts revert.sh at the top again' grep -qF "$k/revert.sh\"" "$OOT_COOP_SHORTCUT_DIRS/revert.desktop"
check 'Tools/revert.sh: the start stays on v0.14.0 (quiet about v0.14.1)' [ -z "$(bash "$k/scripts/update.sh" --status)" ]

# --- 4. Forward again ----------------------------------------------------------------------------------
bash "$k/scripts/update.sh" --yes </dev/null >"$tmp/u3.txt" 2>&1
check 'forward again: v0.14.1, clean' bash -c \
    'grep -q v0.14.1 "$1/Squadala files/VERSION.txt" && [ -f "$1/Tools/revert.sh" ] && [ ! -e "$1/scripts" ] && [ ! -e "$1/data" ] && [ ! -e "$1/revert.sh" ]' _ "$k"
player_kept "$k/$H/data" "$k" 'forward again'

# --- 5. collect-logs in both layouts -------------------------------------------------------------------
printf 'old top log\n' >"$tmp/oldlog.log"
mkdir -p "$k/data/logs" && cp "$tmp/oldlog.log" "$k/data/logs/left.log"   # (a mixed kit: an old log folder at the top)
(cd "$k" && bash collect-logs.sh </dev/null >"$tmp/cl1.txt" 2>&1)
z1=$(ls "$k/$H"/coop-logs-*.zip 2>/dev/null | head -n1)
check 'collect-logs.sh (clean): a zip in "Squadala files" with the kit log and the old top log folder' bash -c \
    '[ -f "$1" ] && unzip -l "$1" | grep -q "logs/start.log" && unzip -l "$1" | grep -q "logs/old/left.log"' _ "$z1"
rm -rf "$k/data"
o="$tmp/old kit for logs"
make_old "$o" v0.14.0
player_files "$o/data" "$o"
(cd "$o" && bash scripts/collect-logs.sh </dev/null >"$tmp/cl2.txt" 2>&1)
check 'collect-logs (old layout): a zip with the kit log' bash -c 'z=$(ls "$1"/coop-logs-*.zip | head -n1) && unzip -l "$z" | grep -q "logs/start.log"' _ "$o"

# --- 6. A fresh unzip, and a clean zip unzipped over an old folder ---------------------------------------
f="$tmp/fresh kit"
mkdir -p "$f" && (cd "$f" && unzip -q "$rel/Squadala-v0.14.1-linux.zip")
check 'fresh unzip: the clean top' [ "$(top_list "$f/Squadala-v0.14.1-linux")" = 'Squadala files|Tools|collect-logs.sh|start-squadala.sh|' ]
check 'fresh unzip: every MANIFEST line is a file there' bash -c \
    'cd "$1" && ! grep -v "^#" "Squadala files/MANIFEST.txt" | while IFS= read -r x; do [ -f "$x" ] || echo "$x"; done | grep -q .' _ "$f/Squadala-v0.14.1-linux"
m="$tmp/mixed"
mkdir -p "$m"
make_old "$m/Squadala-v0.14.1-linux" v0.14.0
player_files "$m/Squadala-v0.14.1-linux/data" "$m/Squadala-v0.14.1-linux"
(cd "$m" && unzip -q -o "$rel/Squadala-v0.14.1-linux.zip")
mt=$m/Squadala-v0.14.1-linux
(KIT="$mt/$H" bash -c '. "$1/scripts/lib.sh"; . "$1/scripts/kit-layout.sh"; kit_layout_tidy_at_start "$2"' _ "$mt/$H" "$mt") >"$tmp/tidy.txt" 2>&1
check 'unzipped over an old folder: the start tidies it (clean top + the player'"'"'s file)' \
    [ "$(top_list "$mt")" = 'Squadala files|Tools|collect-logs.sh|my notes.txt|start-squadala.sh|' ]
player_kept "$mt/$H/data" "$mt" 'unzipped over an old folder'
check 'unzipped over an old folder: the new kit'"'"'s files win (v0.14.1 module, VERSION.txt)' bash -c \
    '[ "$(cat "$1/data/longshot/hookshot_coop.so")" = "module v0.14.1" ] && grep -q v0.14.1 "$1/VERSION.txt"' _ "$mt/$H"
check 'unzipped over an old folder: the old version'"'"'s own files are kept in previous/v0.14.0' [ -f "$mt/$H/previous/v0.14.0/revert.sh" ]

# --- 7. The layout move stopped after every move: the next run finishes it, same tree --------------------
tree_of() { (cd "$1" && find . \( -type f -o -type d -empty \) ! -name layout-move.txt -printf '%y %p\n' | LC_ALL=C sort); }
mixed_kit() {   # mixed_kit DIR
    mkdir -p "$1"
    make_old "$1/k" v0.14.0
    player_files "$1/k/data" "$1/k"
    (cd "$1" && rm -rf "$1/c" && mkdir c && cd c && unzip -q "$rel/Squadala-v0.14.1-linux.zip" && cp -a Squadala-v0.14.1-linux/. "$1/k/")
}
run_move() {   # run_move TOP STOP-AFTER (0: never)
    KIT="$1/$H" bash -c '. "$1/$4/scripts/lib.sh"; . "$1/$4/scripts/kit-layout.sh"
        n=0 stop=$2; eval "orig_$(declare -f kit_layout_mv)"
        kit_layout_mv() { orig_kit_layout_mv "$@" || return 1; n=$((n + 1)); ((n == stop)) && exit 7; return 0; }
        kit_layout_move "$1" start' _ "$1" "$2" "" "$H" >/dev/null 2>&1
}
mixed_kit "$tmp/ref"
run_move "$tmp/ref/k" 0
want=$(tree_of "$tmp/ref/k")
total=$(grep -c '^move' "$tmp/ref/k/$H/layout-move.txt" 2>/dev/null || echo 0)
check "layout move: an unbroken run made moves ($total)" [ "$total" -gt 0 ]
bad=
for ((i = 1; i < total; i++)); do
    rm -rf "$tmp/stop"
    mixed_kit "$tmp/stop"
    run_move "$tmp/stop/k" "$i"
    [[ -f $tmp/stop/k/start-squadala.sh ]] || bad+=" $i:no-start-file"
    run_move "$tmp/stop/k" 0
    [[ $(tree_of "$tmp/stop/k") == "$want" ]] || bad+=" $i:tree"
done
check "layout move stopped after each of moves 1-$((total - 1)): the start file is there and a second run ends in the unbroken run's tree${bad:+ (failed:$bad)}" [ -z "$bad" ]

if ((failed)); then echo "$failed check(s) failed"; exit 1; fi
echo 'all checks passed'
