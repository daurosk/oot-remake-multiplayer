#!/usr/bin/env bash
# Builds the Linux co-op kit for Longshot: one folder and a zip of it, which a player
# unzips and starts with `bash start-squadala.sh`. The Linux twin of make_kit_hookshot.ps1, in the
# same layout and wording (docs/setup-linux.md). Nothing of the game or of Longshot is in it: the
# kit downloads Longshot's own Linux builder (data/longshot/LINUX.txt) and builds the game on the
# player's PC from their own game file.
#
#   tools/release/make_kit_linux.sh --module build/hookshot/hookshot_coop.so --server build/server/coop_server \
#       --licenses build [--release v0.1.0-beta1] [--out dist] [--no-zip]
#
# --licenses: the CMake build folder that fetched ENet and fmt (_deps/enet-src, _deps/fmt-src): their
# licence texts go in data/licenses/.
# Out: <out>/Squadala-<release>-linux/ and, unless --no-zip, <out>/Squadala-<release>-linux.zip and its .sha256 (the
# names scripts/update.sh looks for). No oot-coop-<release>-linux.zip copy from v0.11.4 on: the update.sh of the kits
# up to v0.11.2 knows only that name, so it takes v0.11.3 (the last release with it), whose update.sh takes this one. The zip keeps the scripts' executable bit;
# a player whose unzip drops it still starts the kit with `bash start-squadala.sh` (README.txt).
#
# The kit:
#   start-squadala.sh (the one start file; its old name start-oot-coop.sh is gone from v0.11.4 on: update.sh --tidy
#   points the menu and Steam entries at start-squadala.sh), revert.sh (back to the version before the last update), uninstall-character-select.sh and reinstall-character-select.sh
#   (Snail's mod out of the game, or made again: scripts/character-select.sh sets the answer, then the start runs), README.txt, VERSION.txt, MANIFEST.txt
#   scripts/      start.sh, build.sh, update.sh, collect-logs.sh, lib.sh, apply_patch.py, coop.ini.template
#   data/         coop-options.ini, server/coop_server, longshot/ (PIN, LINUX.txt, patches/, hookshot_coop.so),
#                 tools/puppet_pack/, docs/ (SETUP-LINUX.md, KNOWN-ISSUES.md), licenses/
set -euo pipefail
repo=$(cd "$(dirname "$0")/../.." && pwd)
module='' server='' licenses='' release='' out=$repo/dist zip=1
while (($#)); do
    case $1 in
        --module) module=$2; shift ;;
        --server) server=$2; shift ;;
        --licenses) licenses=$2; shift ;;
        --release) release=$2; shift ;;
        --out) out=$2; shift ;;
        --no-zip) zip=0 ;;
        *) echo "make_kit_linux: unknown option $1" >&2; exit 2 ;;
    esac
    shift
done
die() { echo "make_kit_linux: $*" >&2; exit 1; }
[[ -f $module ]] || die "--module: no hookshot_coop.so at '$module'"
[[ -f $server ]] || die "--server: no coop_server at '$server'"
[[ -d $licenses ]] || die "--licenses: no build folder at '$licenses'"
kind=$(file -b "$module" 2>/dev/null)   # ("ELF 64-bit LSB shared object, x86-64, ...")
[[ $kind == *'ELF 64-bit'* && $kind == *'shared object'* && $kind == *x86-64* ]] || die "$module is not an x86-64 Linux shared object"
file -b "$server" 2>/dev/null | grep -q 'ELF 64-bit.*x86-64' || die "$server is not an x86-64 Linux program"
# (the licences where the build's CMakeCache says the sources are: _deps/<name>-src, or a source given from outside)
. "$repo/tools/release/kit_deps.sh"
enet_licence=$(kit_dep_license enet "$licenses")
fmt_licence=$(kit_dep_license fmt "$licenses" "$(kit_build_of "$module")" "$repo/build"*)
[[ -n $enet_licence ]] || die "ENet's LICENSE not found in the ENet source of $licenses ($(kit_dep_source "$licenses" enet))"
[[ -n $fmt_licence ]] || die "fmt's LICENSE not found in the fmt source of $licenses ($(kit_dep_source "$licenses" fmt))"
src=$repo/tools/release/kit/linux-longshot
pin=$repo/hookshot/PIN
linux_pin=$repo/hookshot/LINUX.txt
[[ $(sed -n 's/^tag=//p' "$pin") == "$(sed -n 's/^tag=//p' "$linux_pin")" ]] ||
    die "hookshot/PIN and hookshot/LINUX.txt name different Longshot releases"

name=Squadala-${release:-dev}-linux
mkdir -p "$out" && out=$(cd "$out" && pwd)   # absolute: the zip step below runs inside it
kit=$out/$name
rm -rf "$kit"
mkdir -p "$kit/scripts" "$kit/data/server" "$kit/data/longshot/patches" "$kit/data/tools/puppet_pack" \
    "$kit/data/docs" "$kit/data/licenses"
text() {   # text FROM TO: LF line ends
    mkdir -p "$(dirname "$2")"
    tr -d '\r' <"$1" >"$2"
}
text "$src/start-squadala.sh" "$kit/start-squadala.sh"
text "$src/README.txt" "$kit/README.txt"
text "$src/revert.sh" "$kit/revert.sh"
for f in uninstall-character-select.sh reinstall-character-select.sh; do text "$src/$f" "$kit/$f"; done
for f in start.sh build.sh update.sh collect-logs.sh lib.sh character-select.sh; do text "$src/scripts/$f" "$kit/scripts/$f"; done
text "$repo/tools/release/kit/scripts/apply_patch.py" "$kit/scripts/apply_patch.py"
text "$repo/tools/release/kit/scripts/discord_status.py" "$kit/scripts/discord_status.py"
text "$src/scripts/problem_report.py" "$kit/scripts/problem_report.py"
text "$repo/tools/release/kit/scripts/problem-send-url.txt" "$kit/scripts/problem-send-url.txt"
text "$repo/tools/release/kit/scripts/game-core-files.txt" "$kit/scripts/game-core-files.txt"   # (C2-3: the core build, build.sh game_mismatch)
text "$repo/tools/release/kit/coop.ini.template" "$kit/scripts/coop.ini.template"
text "$repo/tools/release/kit/coop-options.ini" "$kit/data/coop-options.ini"
cp -- "$repo/tools/release/kit/assets/squadala-icon.png" "$kit/data/squadala-icon.png"   # (the window and menu icon, start.sh)
chmod 755 "$kit/start-squadala.sh" "$kit/revert.sh" "$kit"/*-character-select.sh "$kit"/scripts/*.sh
install -m 755 "$server" "$kit/data/server/coop_server"
install -m 644 "$module" "$kit/data/longshot/hookshot_coop.so"
text "$pin" "$kit/data/longshot/PIN"
text "$linux_pin" "$kit/data/longshot/LINUX.txt"
text "$repo/tools/release/kit/hookshot/OOTRR.txt" "$kit/data/longshot/OOTRR.txt"   # (the randomizer build.sh fetches)
text "$repo/tools/release/kit/hookshot/CHARACTER-SELECT.txt" "$kit/data/longshot/CHARACTER-SELECT.txt"   # (Snail's mod build.sh fetches, asked first)
# (byte for byte) Every patch. Longshot (since rc.5) has no WebGPU renderer and gpu/render holds headers only, on Windows
# and Linux alike, so a patch that changes a gpu/render .cpp has nothing to apply to: it stops the kit.
for p in "$repo"/hookshot/patches/*.patch; do
    n=${p##*/}
    if grep -qE '^diff --git a/gpu/render/[^ ]*\.cpp ' "$p"; then
        die "hookshot/patches/$n changes gpu/render (the WebGPU renderer, gone from Longshot since rc.5)"
    fi
    cp -- "$p" "$kit/data/longshot/patches/"
done
# The puppet pack tool: make_kit_hookshot.ps1's list, plus every module build.py imports.
pack=$repo/tools/puppet_pack
files=(ainb.py build.py __init__.py byml.py dumpcheck.py dungeon_rooms.py hud.py nup.py rstb.py sarc.py texture.py
    title_menu.py tunic.py tunic_extra.py zs.py self_tunic.py merge_tables.py part_check.py charsel_arms.py)   # (self_tunic.py, merge_tables.py: start.sh; part_check.py: build.sh, charsel_arms.py: build.sh row 314, row 280)
# Followed through every module they import, and theirs (title_menu.py -> ui_pack.py -> msbt.py): one missing from
# the kit stops build.py at its first import, and the pack is never made on the players' PCs.
imports_of() {   # the modules a file imports from its own package, one per line
    sed -n 's/#.*//; s/^[[:space:]]*from \.\([A-Za-z0-9_][A-Za-z0-9_]*\) import .*/\1/p; s/^[[:space:]]*from \. import //p' "$1" \
        | tr ',' '\n' | awk '{print $1}' | grep -v '^$' || true
}
declare -A seen=()
queue=("${files[@]}")
while ((${#queue[@]})); do
    f=${queue[0]}; queue=("${queue[@]:1}")
    [[ -n ${seen[$f]:-} ]] && continue
    seen[$f]=1
    [[ -f $pack/$f ]] || die "tools/puppet_pack/$f (needed by build.py) is not in the repo"
    while IFS= read -r m; do queue+=("$m.py"); done < <(imports_of "$pack/$f")
done
for f in $(printf '%s\n' "${!seen[@]}" | sort); do
    text "$pack/$f" "$kit/data/tools/puppet_pack/$f"
done
for s in "$pack"/strings/*.txt; do   # ui_pack.py's words for the game's menus, read where the module is
    text "$s" "$kit/data/tools/puppet_pack/strings/$(basename "$s")"
done
# Every data folder a kit module reads (DATA = os.path.join(HERE, "<name>", "data"): charsel_ui.py's charsel/data,
# coop_menu.py's coopmenu/data), byte for byte (deltas and code patch are checked by their hashes), never through
# text(). The import walk finds only .py files; without them build.py stops on the players' PCs (0.11.12's
# integrate-01110 db12ad12 kits: FileNotFoundError charsel/data/manifest.json), as kit_pack.ps1's Copy-KitPack.
for f in $(printf '%s\n' "${!seen[@]}" | sort); do
    while IFS= read -r sub; do
        [[ -n $sub ]] || continue
        compgen -G "$pack/$sub/data/*" >/dev/null || die "tools/puppet_pack/$sub/data (read by $f) is not in the repo"
        mkdir -p "$kit/data/tools/puppet_pack/$sub/data"
        for d in "$pack/$sub/data"/*; do [[ -f $d ]] && cp -- "$d" "$kit/data/tools/puppet_pack/$sub/data/"; done
    done < <(grep -o 'os\.path\.join(HERE, *"[A-Za-z0-9_]*", *"data")' "$pack/$f" | sed 's/.*HERE, *"\([A-Za-z0-9_]*\)".*/\1/' | sort -u)
done
# Every top-level data file (*.json) beside the modules, byte for byte: voices.py reads voice_table.json from its own
# folder and none of the rules above copies it (row 489: no released kit 0.12.0-0.13.1 had it, so Character Select
# made no voices), as kit_pack.ps1's Copy-KitPack. The same set is in the pack's stale check (build.sh pack_stamp).
for j in "$pack"/*.json; do [[ -f $j ]] && cp -- "$j" "$kit/data/tools/puppet_pack/"; done
# Self-check (as kit_pack.ps1's Test-KitPackData): every file of every pack data folder in the repo is in the kit byte
# for byte, and every strings/*.txt, or no kit is made.
miss=()
for d in "$pack"/*/data/*; do
    [[ -f $d ]] || continue
    rel=${d#"$pack"/}
    cmp -s -- "$d" "$kit/data/tools/puppet_pack/$rel" || miss+=("$rel")
done
for s in "$pack"/strings/*.txt; do [[ -f $kit/data/tools/puppet_pack/strings/$(basename "$s") ]] || miss+=("strings/$(basename "$s")"); done
for j in "$pack"/*.json; do   # voice_table.json (row 489)
    [[ -f $j ]] || continue
    cmp -s -- "$j" "$kit/data/tools/puppet_pack/$(basename "$j")" || miss+=("$(basename "$j")")
done
((${#miss[@]} == 0)) || die "the kit misses pack data (or it differs): ${miss[*]}"
echo "Pack data self-check: OK (every tools/puppet_pack/*/data file and top-level *.json in the kit, byte for byte)"
text "$repo/docs/setup-linux.md" "$kit/data/docs/SETUP-LINUX.md"
text "$repo/docs/known-issues.md" "$kit/data/docs/KNOWN-ISSUES.md"
cp -- "$repo/LICENSE" "$kit/data/licenses/oot-remake-multiplayer-GPL-3.0.txt"
text "$repo/THIRD_PARTY_NOTICES.md" "$kit/data/licenses/THIRD_PARTY_NOTICES.md"
cp -- "$enet_licence" "$kit/data/licenses/ENet-MIT.txt"
cp -- "$fmt_licence" "$kit/data/licenses/fmt-MIT.txt"

commit=$(git -C "$repo" rev-parse HEAD)
ls_commit=$(sed -n 's/^commit=//p' "$pin")
ls_tag=$(sed -n 's/^tag=//p' "$pin")
cat >"$kit/data/licenses/SOURCE.txt" <<EOF
Source code for this build${release:+ ($release)}

The co-op code (the module, the server, the puppet pack tool, these scripts), GPL-3.0:
  https://github.com/daurosk/oot-remake-multiplayer/tree/$commit
  ${release:+(tag $release) }commit $commit; data/longshot/hookshot_coop.so is its CMake target hookshot_coop.

Longshot: Team MagicBean's static recompilation, GPL-3.0. Not in this kit: start-squadala.sh
downloads Longshot $ls_tag's own Linux builder (data/longshot/LINUX.txt) and builds the game on your PC from your own game:
  https://git.magicbean.dev/MagicBeanDev/Longshot/src/commit/$ls_commit
  with the patches in data/longshot/patches (hookshot/patches in the co-op repo).

If a link stops working, open an issue on the co-op repo and the source will be sent to you.
EOF
sha16() { sha256sum "$1" | cut -c1-16; }
cat >"$kit/VERSION.txt" <<EOF
kit: $name${release:+ (release $release)}
kind: longshot-linux
built: $(date '+%Y-%m-%d %H:%M:%S %z')
co-op repo: $commit ($(git -C "$repo" rev-parse --abbrev-ref HEAD))$( [[ -n $(git -C "$repo" status --porcelain --untracked-files=no) ]] && echo ' with uncommitted changes')
longshot pin: $ls_commit ($ls_tag)
hookshot_coop.so: $(sha16 "$module") (sha256, first 16)
coop_server: $(sha16 "$server") (sha256, first 16)
EOF

# Nothing of the game, of an emulator or of anyone's data, and no compiled Python.
find "$kit" -name __pycache__ -prune -exec rm -rf {} +
bad=$(find "$kit" -type f \( -iname '*.keys' -o -iname '*.nsp' -o -iname '*.nup' -o -iname '*.xci' -o -iname '*.nca' \
    -o -iname '*.nro' -o -iname '*.nso' -o -iname '*.zs' -o -iname '*.pack' -o -iname '*.bfres' -o -iname '*.sarc' \
    -o -iname '*.AppImage' -o -iname 'lichii*' -o -iname '*.exe' -o -iname '*.dll' -o -iname '*.bat' -o -iname '*.cmd' -o -iname '*.ps1' \) | head -n5)
[[ -z $bad ]] || die "the kit holds files that must not ship: $bad"
home=${HOME%/}
if [[ -n $home && $home != / ]] && grep -rlF -- "$home/" "$kit" >/dev/null 2>&1; then
    die "the build PC's home folder appears in: $(grep -rlF -- "$home/" "$kit" | head -n3 | tr '\n' ' ')"
fi

# MANIFEST.txt: the kit's own files (the player's coop-options.ini is in it: the updater merges it).
# The temp file lives OUTSIDE the kit: inside it, it listed itself (v0.11.2 to v0.11.4 kits name MANIFEST.txt.tmp).
mtmp=$(mktemp) || die 'mktemp failed'
(cd "$kit" && { echo MANIFEST.txt; find . -type f ! -name MANIFEST.txt | sed 's|^\./||'; } | LC_ALL=C sort) >"$mtmp"
{ echo "# Files of $name, for scripts/update.sh. Do not edit."; cat "$mtmp"; } >"$kit/MANIFEST.txt"
rm -f "$mtmp"

if ((zip)); then
    command -v zip >/dev/null || die 'zip is not installed (sudo apt install zip)'
    z=$out/$name.zip
    rm -f "$z" "$z.sha256"
    (cd "$out" && zip -q -r -X "$z" "$name")
    printf '%s  %s\n' "$(sha256sum "$z" | cut -d' ' -f1)" "${z##*/}" >"$z.sha256"
    echo "Zip: $z ($(du -h "$z" | cut -f1)), SHA-256 $(cut -d' ' -f1 "$z.sha256")"
fi
echo "Kit: $kit"
