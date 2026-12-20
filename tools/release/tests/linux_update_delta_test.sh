#!/usr/bin/env bash
# Row bs-13 (design-build-seconds-0144 3.11): the Linux changed-files update (tools/release/make_update_delta.sh and
# scripts/update.sh's delta_kit). The Linux twin of update_delta_test.ps1.
#   bash tools/release/tests/linux_update_delta_test.sh       (Linux; CI's linux job runs it)
# Fake clean releases (no network, no game): v0.14.3 and v0.15.0 (some files changed, one added, one dropped). Checks: the
# delta holds only what changed; a v0.14.3 kit takes it and ends with the same tree as the whole-zip update, the player's
# files kept; each fallback (opt-out in coop-options.ini or OOT_COOP_UPDATE_WHOLE, a kit file the player changed, a damaged
# delta, a delta whose content is not its list, a kit of another version) takes the whole zip and still updates; times.
set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
release=$(dirname "$here")
src=$release/kit/linux-longshot
failed=0
check() {  # check "what" command...
    local what=$1
    shift
    if "$@"; then echo "ok   $what"; else echo "FAIL $what"; failed=$((failed + 1)); fi
}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/squadala-delta-test-XXXXXX")
trap '[ -n "${KEEP_TMP-}" ] || rm -rf "$tmp"' EXIT
py=$(command -v "${TEST_PYTHON:-python3}")
[[ -n $py ]] || { echo "no Python 3 (${TEST_PYTHON:-python3}): set TEST_PYTHON"; exit 1; }
export HOME=$tmp/home XDG_DATA_HOME=$tmp/xdg OOT_COOP_SHORTCUT_DIRS=$tmp/xdg/applications OOT_COOP_NO_SHORTCUT=1
unset OOT_COOP_UPDATE_WHOLE
mkdir -p "$HOME" "$OOT_COOP_SHORTCUT_DIRS"
H='Squadala files'

manifest() {   # manifest TOP: MANIFEST.txt of a clean fake kit, top-relative, as make_kit_linux.sh writes it
    local m="$H/MANIFEST.txt"
    (cd "$1" && { echo "# Files of a test kit. Do not edit."; { echo "$m"; find . -type f ! -path "./$m" ! -path "./$m.tmp" | sed 's|^\./||'; } | LC_ALL=C sort; } >"$m.tmp" && mv "$m.tmp" "$m")
}
make_clean() {   # make_clean DIR TAG NEWER
    mkdir -p "$1/$H/scripts" "$1/Tools" "$1/$H/data/longshot" "$1/$H/data/server" "$1/$H/data/parts"
    cp "$src/start-squadala.sh" "$src/collect-logs.sh" "$1/"
    cp "$src/Tools/"* "$1/Tools/"
    cp "$src"/scripts/*.sh "$1/$H/scripts/"
    head -c 2000000 /dev/zero | tr '\0' 'm' >"$1/$H/data/longshot/hookshot_coop.so"
    head -c 1000000 /dev/zero | tr '\0' 's' >"$1/$H/data/server/coop_server"
    for i in $(seq 1 200); do printf 'part %s\n' "$i" >"$1/$H/data/parts/part$i.txt"; done
    printf 'only %s\n' "$2" >"$1/$H/data/only-$2.txt"
    if (($3)); then
        printf 'changed\n' >>"$1/$H/data/longshot/hookshot_coop.so"
        printf 'part 7 changed\n' >"$1/$H/data/parts/part7.txt"
    fi
    cp "$release/kit/coop-options.ini" "$1/$H/data/coop-options.ini"
    printf 'kit: Squadala-%s-linux (release %s)\n' "$2" "$2" >"$1/$H/VERSION.txt"
    mkdir -p "$1/$H/data/logs"
    manifest "$1"
}
zipit() {   # zipit DIR ZIP: the zip with DIR's name as its one top folder (folders too)
    (cd "$(dirname "$1")" && "$py" -c 'import os, sys, zipfile
z = zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED)
for d, _, fs in os.walk(sys.argv[2]):
    z.write(d)
    for f in fs: z.write(os.path.join(d, f))
z.close()' "$2" "$(basename "$1")")
}
tree() {   # tree DIR: every file and folder with its SHA-256, minus the update's backup and the start's own files
    (cd "$1" && find . \( -path "./$H/backup-*" -o -path './update.log' \) -prune -o -print | LC_ALL=C sort | while IFS= read -r p; do
        if [[ -f $p ]]; then printf 'F %s %s\n' "$p" "$(sha256sum "$p" | cut -c1-16)"; else printf 'D %s\n' "$p"; fi
    done)
}

# --- The releases
rel=$tmp/rel
mkdir -p "$rel/a" "$rel/b"
make_clean "$rel/a/Squadala-v0.14.3-linux" v0.14.3 0
make_clean "$rel/b/Squadala-v0.15.0-linux" v0.15.0 1
zipit "$rel/a/Squadala-v0.14.3-linux" "$rel/Squadala-v0.14.3-linux.zip"
zipit "$rel/b/Squadala-v0.15.0-linux" "$rel/Squadala-v0.15.0-linux.zip"
(cd "$rel" && sha256sum Squadala-v0.14.3-linux.zip >Squadala-v0.14.3-linux.sha256 && sha256sum Squadala-v0.15.0-linux.zip >Squadala-v0.15.0-linux.sha256)
dz=$rel/Squadala-v0.15.0-linux-from-v0.14.3.zip
check 'make_update_delta.sh makes the zip and its .sha256' \
    bash "$release/make_update_delta.sh" "$rel/b/Squadala-v0.15.0-linux" "$rel/Squadala-v0.14.3-linux.zip" "$dz" v0.14.3 v0.15.0
names=$("$py" -c 'import sys, zipfile; print("|".join(sorted(n for n in zipfile.ZipFile(sys.argv[1]).namelist() if not n.endswith("/"))))' "$dz")
want="FILES.sha256|Squadala-v0.15.0-linux/$H/MANIFEST.txt|Squadala-v0.15.0-linux/$H/VERSION.txt|Squadala-v0.15.0-linux/$H/data/coop-options.ini|Squadala-v0.15.0-linux/$H/data/longshot/hookshot_coop.so|Squadala-v0.15.0-linux/$H/data/only-v0.15.0.txt|Squadala-v0.15.0-linux/$H/data/parts/part7.txt"
check "the delta holds only the changed, new and coop-options.ini files [$names]" [ "$names" = "$want" ]
check "the delta is smaller ($(stat -c %s "$dz") vs $(stat -c %s "$rel/Squadala-v0.15.0-linux.zip") bytes)" \
    [ "$(stat -c %s "$dz")" -lt "$(($(stat -c %s "$rel/Squadala-v0.15.0-linux.zip") / 2))" ]
check 'FILES.sha256 starts "# from v0.14.3 to v0.15.0"' [ "$("$py" -c 'import sys, zipfile; print(zipfile.ZipFile(sys.argv[1]).read("FILES.sha256").decode().splitlines()[0])' "$dz")" = '# from v0.14.3 to v0.15.0' ]

list() {   # list NAME [DELTA_ZIP DELTA_SHA]: a release list with v0.14.3 and v0.15.0 (and the delta's two assets)
    {
        echo '[{"tag_name": "v0.15.0", "assets": ['
        [[ -n ${2-} ]] && printf '  {"browser_download_url": "%s"},\n  {"browser_download_url": "%s"},\n' "$2" "$3"
        printf '  {"browser_download_url": "%s"},\n  {"browser_download_url": "%s"}]},\n' "$rel/Squadala-v0.15.0-linux.zip" "$rel/Squadala-v0.15.0-linux.sha256"
        printf ' {"tag_name": "v0.14.3", "assets": [{"browser_download_url": "%s"}, {"browser_download_url": "%s"}]}]\n' "$rel/Squadala-v0.14.3-linux.zip" "$rel/Squadala-v0.14.3-linux.sha256"
    } >"$rel/$1.json"
    echo "$rel/$1.json"
}
with=$(list with "$dz" "$rel/Squadala-v0.15.0-linux-from-v0.14.3.sha256")
whole=$(list whole)

new_kit() {   # new_kit NAME: a v0.14.3 kit with a player's things; prints its top
    local k=$tmp/kits/$1
    mkdir -p "$k" && (cd "$k" && "$py" -I -m zipfile -e "$rel/Squadala-v0.14.3-linux.zip" .)
    k=$k/Squadala-v0.14.3-linux
    mkdir -p "$k/$H/data/game/saves" "$k/$H/data/logs"
    printf 'my save\n' >"$k/$H/data/game/saves/file1.sav"
    printf 'start log\n' >"$k/$H/data/logs/start.log"
    sed -i 's/^auto_update = .*/auto_update = yes/' "$k/$H/data/coop-options.ini"
    printf 'mine\n' >"$k/my notes.txt"
    echo "$k"
}
up() {   # up KIT LIST OUT [ENV=VALUE...]: update.sh --yes; its exit code
    local k=$1 l=$2 o=$3
    shift 3
    env OOT_COOP_UPDATE_API="$l" "$@" bash "$k/$H/scripts/update.sh" --yes </dev/null >"$o" 2>&1
}
updated() {   # updated KIT [PREV]: v0.15.0 with the changes, the player's things kept, PREV (v0.14.3) kept for revert, no marker
    local k=$1 p=${2:-v0.14.3}
    grep -q 'release v0.15.0' "$k/$H/VERSION.txt" && grep -q changed "$k/$H/data/longshot/hookshot_coop.so" &&
        [ -f "$k/$H/data/only-v0.15.0.txt" ] && [ ! -e "$k/$H/data/only-v0.14.3.txt" ] &&
        [ "$(cat "$k/$H/data/game/saves/file1.sav")" = 'my save' ] && grep -q '^auto_update = yes' "$k/$H/data/coop-options.ini" &&
        [ "$(cat "$k/my notes.txt")" = mine ] && grep -q "release $p" "$k/$H/previous/$p/$H/VERSION.txt" &&
        [ ! -e "$k/update-in-progress.txt" ]
}

kw=$(new_kit whole)
up "$kw" "$whole" "$tmp/whole.txt"
check 'whole zip: updated' updated "$kw"
check 'whole zip: never looked for a delta' bash -c '! grep -q "only what changed" "$1"' _ "$tmp/whole.txt"
tw=$(tree "$kw")
kd=$(new_kit delta)
up "$kd" "$with" "$tmp/delta.txt"
check "delta: taken [$(tail -n 2 "$tmp/delta.txt" | tr '\n' ' ')]" bash -c 'grep -q "only what changed since v0.14.3" "$1" && grep -q "unchanged files stay" "$1" && ! grep -q "whole kit" "$1"' _ "$tmp/delta.txt"
check 'delta: updated' updated "$kd"
check 'delta: the same tree as the whole-zip update' [ "$(tree "$kd")" = "$tw" ]
nb=$(find "$kd/$H"/backup-* -type f 2>/dev/null | wc -l)
check "delta: only the changed files went to the backup ($nb)" [ "$nb" -ge 1 -a "$nb" -le 8 ]

fallback() {   # fallback NAME LIST WHY PREP [ENV...]: the whole zip (said, when WHY is set), updated, same tree
    local name=$1 l=$2 why=$3 prep=$4 k prev=v0.14.3
    shift 4
    [[ $name == other-version ]] && prev=v0.14.2
    k=$(new_kit "$name")
    eval "$prep"
    up "$k" "$l" "$tmp/$name.txt" "$@"
    sed -i '/^update_changed_files/d' "$k/$H/data/coop-options.ini"   # (the opt-out's own line: the rest must match)
    if [[ -n $why ]]; then
        check "$name: says why and takes the whole zip" bash -c 'grep -q -- "$2" "$1" && grep -q "downloading the whole kit" "$1"' _ "$tmp/$name.txt" "$why"
    else
        check "$name: never looks for the delta" bash -c '! grep -q "only what changed" "$1"' _ "$tmp/$name.txt"
    fi
    check "$name: updated" updated "$k" "$prev"
    # (another version keeps previous/v0.14.2; a changed file is kept as the player had it in previous/v0.14.3, for Revert)
    [[ $prev == v0.14.3 && $name != changed-file ]] && check "$name: the same tree as the whole-zip update" [ "$(tree "$k")" = "$tw" ]
}
fallback opt-out "$with" '' 'printf "update_changed_files = no\n" >>"$k/$H/data/coop-options.ini"'
fallback env-whole "$with" '' ':' OOT_COOP_UPDATE_WHOLE=1
fallback changed-file "$with" 'is not its v0.14.3 file' 'printf "edited\n" >"$k/$H/data/parts/part9.txt"'
mkdir -p "$rel/bad"
printf '%064d  x.zip\n' 0 >"$rel/bad/Squadala-v0.15.0-linux-from-v0.14.3.sha256"
fallback damaged "$(list bad "$dz" "$rel/bad/Squadala-v0.15.0-linux-from-v0.14.3.sha256")" 'damaged' ':'
mkdir -p "$rel/tw" "$rel/tampered"
(cd "$rel/tw" && "$py" -I -m zipfile -e "$dz" .)
printf 'not the listed file\n' >"$rel/tw/Squadala-v0.15.0-linux/$H/data/parts/part7.txt"
(cd "$rel/tw" && "$py" -c 'import os, sys, zipfile
z = zipfile.ZipFile(sys.argv[1], "w")
z.write("FILES.sha256")
for d, _, fs in os.walk("Squadala-v0.15.0-linux"):
    z.write(d)
    for f in fs: z.write(os.path.join(d, f))
z.close()' "$rel/tampered/Squadala-v0.15.0-linux-from-v0.14.3.zip")
(cd "$rel/tampered" && sha256sum Squadala-v0.15.0-linux-from-v0.14.3.zip >Squadala-v0.15.0-linux-from-v0.14.3.sha256)
fallback tampered "$(list tampered "$rel/tampered/Squadala-v0.15.0-linux-from-v0.14.3.zip" "$rel/tampered/Squadala-v0.15.0-linux-from-v0.14.3.sha256")" 'is not the one its list names' ':'
fallback other-version "$with" '' 'sed -i "s/v0.14.3/v0.14.2/g" "$k/$H/VERSION.txt"'

# --- Time (the row's before -> after): the faster of 3 each way
best() { LC_ALL=C sort -n | head -n1; }
secs() { local s=$EPOCHREALTIME; up "$@" /dev/null; awk -v a="$s" -v b="$EPOCHREALTIME" 'BEGIN { printf "%.2f\n", b - a }'; }
tws=$(for i in 1 2 3; do secs "$(new_kit "tw$i")" "$whole"; done | best)
tds=$(for i in 1 2 3; do secs "$(new_kit "td$i")" "$with"; done | best)
echo "TIME linux update v0.14.3 -> v0.15.0 (local files): whole zip $tws s, changed files $tds s; download $(stat -c %s "$rel/Squadala-v0.15.0-linux.zip") -> $(stat -c %s "$dz") bytes"

((failed)) && { echo "$failed failed"; exit 1; }
echo 'all passed'
