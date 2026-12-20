#!/usr/bin/env bash
# Builds the Linux co-op kit for Longshot 4: one folder and a zip of it, which a player
# unzips and starts with `bash start-squadala.sh`. The Linux twin of make_kit_hookshot.ps1, in the
# same layout and wording (docs/setup-linux.md). Nothing of the game or of Longshot is in it: the
# kit installs Squadala's Longshot program (a delta from the player's own Longshot 4, or the whole file) and has it
# build the game on the player's PC from their own game file (design-longshot4-install, phase I3).
#
#   tools/release/make_kit_linux.sh --module build/hookshot/hookshot_coop.so --server build/server/coop_server \
#       --licenses build --builders squadala-builders.json [--release v0.1.0-beta1] [--out dist] [--no-zip]
#       [--delta-from Squadala-<prev>-linux.zip]   (the changed-files update beside the zip: see the step at the end)
#       [--steam-link build/steam_link/squadala-steam-link] [--steam-api libsteam_api.so | --steam-sdk DIR] [--test-kit]
#
# --steam-link: the Steam link program (design-steam-relay-0144 phase 3; steam_link/, MIT): data/longshot/ with
# steam_appid.txt, put beside the module by longshot-install.sh. None: the kit has no Steam link (the game offers no
# Steam rows). --steam-api: libsteam_api.so from the Steamworks SDK's redistributable_bin; none: the Steam link loads an
# installed Spacewar's (steam://install/480).
# --steam-sdk DIR (default: the environment variable SQUADALA_STEAM_SDK): the folder outside the repo with the
# maintainer's copy of the SDK's redistributable_bin; linux64/libsteam_api.so is taken from it unchanged (owner 12-17,
# design-direct-connection-0144 section 7 Q1; the repo holds no Valve file). A release/rc kit (--release v1.2.3...) needs
# the Steam link and that library, or it stops; any other kit, or --test-kit (a kit no player gets), only warns.
#
# --builders (needed): the squadala-builders.json of this release (CI's squadala-builder workflow) with a linux-x64
# program: the kit installs Squadala onto the player's Longshot 4 (scripts/longshot-install.sh), and carries a static
# zstd for its delta, built here from PIN-v4's zstd-pack source (needs curl, make and a C compiler). From 0.15.0 on the
# kit is Longshot 4 only: no Longshot 3 build (hookshot/PIN, hookshot/patches, build.sh) is in it.
# --licenses: the CMake build folder that fetched ENet, fmt and SpeexDSP (_deps/enet-src, _deps/fmt-src, _deps/speexdsp-src): their
# licence texts go in data/licenses/.
# --cache DIR: keep the static zstd built for --builders in DIR, keyed by its source's SHA-256 and the compiler (row bs-9).
# --layout clean|old: default linux-longshot/LAYOUT.txt (old = the Linux bridge, flat as up to 0.14.0).
# --commit: the co-op commit for VERSION.txt and SOURCE.txt (default: this checkout's HEAD; tools/dev/kit.ps1 runs this
# script from an export of the candidate, which has no .git).
# Out: <out>/Squadala-<release>-linux/ and, unless --no-zip, <out>/Squadala-<release>-linux.zip and its checksum, -linux.sha256 (clean) or .zip.sha256 (old) (the
# names scripts/update.sh looks for). No oot-coop-<release>-linux.zip copy from v0.11.4 on: the update.sh of the kits
# up to v0.11.2 knows only that name, so it takes v0.11.3 (the last release with it), whose update.sh takes this one. The zip keeps the scripts' executable bit;
# a player whose unzip drops it still starts the kit with `bash start-squadala.sh` (README.txt).
#
# The kit:
#   start-squadala.sh (the one start file; its old name start-oot-coop.sh is gone from v0.11.4 on: update.sh --tidy
#   points the menu and Steam entries at start-squadala.sh), revert.sh (back to the version before the last update), uninstall-character-select.sh and reinstall-character-select.sh
#   (Snail's mod out of the game, or made again: scripts/character-select.sh sets the answer, then the start runs),
#   uninstall-squadala.sh (Squadala off this PC: scripts/uninstall.sh), choose-game-file.sh (start-squadala.sh --choose-game),
#   README.txt, VERSION.txt, MANIFEST.txt
#   scripts/      start.sh, charsel.sh, update.sh, collect-logs.sh, lib.sh, longshot-find.sh, longshot-install.sh, local-coop.sh, uninstall.sh,
#                 local_place.py, coop.ini.template, squadala-builders.json and zstd
#   data/         coop-options.ini, server/coop_server, longshot/ (PIN-v4, LINUX.txt: the builder Python's AppImage, hookshot_coop.so),
#                 tools/puppet_pack/, docs/ (SETUP-LINUX.md, KNOWN-ISSUES.md), licenses/
set -euo pipefail
repo=$(cd "$(dirname "$0")/../.." && pwd)
module='' server='' licenses='' release='' builders='' out=$repo/dist zip=1 layout='' commit='' cache='' delta_from=''
steam_link='' steam_api='' steam_sdk='' test_kit=0
while (($#)); do
    case $1 in
        --module) module=$2; shift ;;
        --server) server=$2; shift ;;
        --licenses) licenses=$2; shift ;;
        --release) release=$2; shift ;;
        --builders) builders=$2; shift ;;
        --out) out=$2; shift ;;
        --no-zip) zip=0 ;;
        --delta-from) delta_from=$2; shift ;;
        --layout) layout=$2; shift ;;
        --commit) commit=$2; shift ;;
        --cache) cache=$2; shift ;;
        --steam-link) steam_link=$2; shift ;;
        --steam-api) steam_api=$2; shift ;;
        --steam-sdk) steam_sdk=$2; shift ;;
        --test-kit) test_kit=1 ;;
        *) echo "make_kit_linux: unknown option $1" >&2; exit 2 ;;
    esac
    shift
done
die() { echo "make_kit_linux: $*" >&2; exit 1; }
[[ -f $module ]] || die "--module: no hookshot_coop.so at '$module'"
[[ -f $server ]] || die "--server: no coop_server at '$server'"
[[ -d $licenses ]] || die "--licenses: no build folder at '$licenses'"
[[ -n $builders ]] || die '--builders: the squadala-builders.json of this release is needed (the kit is Longshot 4 only)'
grep -q '"linux-x64"' "$builders" 2>/dev/null || die "--builders: no list with a linux-x64 program at '$builders'"
kind=$(file -b "$module" 2>/dev/null)   # ("ELF 64-bit LSB shared object, x86-64, ...")
[[ $kind == *'ELF 64-bit'* && $kind == *'shared object'* && $kind == *x86-64* ]] || die "$module is not an x86-64 Linux shared object"
file -b "$server" 2>/dev/null | grep -q 'ELF 64-bit.*x86-64' || die "$server is not an x86-64 Linux program"
if [[ -n $steam_link ]]; then
    file -b "$steam_link" 2>/dev/null | grep -q 'ELF 64-bit.*x86-64' || die "--steam-link: '$steam_link' is not an x86-64 Linux program"
fi
# Steam's library (design-direct-connection-0144 section 7 Q1): from --steam-api, else the SDK folder; a release kit must have it
[[ -n $steam_sdk ]] || steam_sdk=${SQUADALA_STEAM_SDK:-}
steam_release=0
[[ $test_kit == 0 && $release =~ ^v[0-9]+\.[0-9]+\.[0-9]+ ]] && steam_release=1
if [[ $steam_release == 1 && -z $steam_link ]]; then
    die "release kit $release: no --steam-link: a release kit carries the Steam link and Steam's library (--test-kit for a kit no player gets)"
fi
if [[ -n $steam_link && -z $steam_api && -n $steam_sdk ]]; then
    for c in "$steam_sdk/linux64/libsteam_api.so" "$steam_sdk/redistributable_bin/linux64/libsteam_api.so" \
             "$steam_sdk/sdk/redistributable_bin/linux64/libsteam_api.so" "$steam_sdk/libsteam_api.so"; do
        if [[ -f $c ]]; then steam_api=$c; break; fi
    done
    [[ -n $steam_api ]] || echo "make_kit_linux: no linux64/libsteam_api.so in the Steam SDK folder '$steam_sdk'" >&2
fi
if [[ -n $steam_api ]]; then
    [[ -n $steam_link ]] || die '--steam-api without --steam-link: nothing would use it'
    [[ ${steam_api##*/} == libsteam_api.so && -f $steam_api ]] || die "--steam-api: no libsteam_api.so at '$steam_api'"
    steam_kind=$(file -b "$steam_api" 2>/dev/null)
    if [[ $steam_kind != *'ELF 64-bit'* || $steam_kind != *'shared object'* || $steam_kind != *x86-64* ]]; then
        [[ $steam_release == 0 ]] || die "release kit $release: '$steam_api' is not an x86-64 Linux library: only the Steamworks SDK's own file ships"
        echo "make_kit_linux: WARNING (test kit): '$steam_api' is not an x86-64 Linux library" >&2
    fi
elif [[ $steam_release == 1 ]]; then
    die "release kit $release: no libsteam_api.so. Give the folder with the Steamworks SDK's redistributable_bin copy (linux64/libsteam_api.so): --steam-sdk DIR or the environment variable SQUADALA_STEAM_SDK (never a file in the repo); --test-kit for a kit no player gets"
elif [[ -n $steam_link ]]; then
    echo "make_kit_linux: WARNING (test kit): no libsteam_api.so (--steam-sdk / SQUADALA_STEAM_SDK): this kit's Steam link loads an installed Spacewar's" >&2
fi
# (the licences where the build's CMakeCache says the sources are: _deps/<name>-src, or a source given from outside)
. "$repo/tools/release/kit_deps.sh"
enet_licence=$(kit_dep_license enet "$licenses")
fmt_licence=$(kit_dep_license fmt "$licenses" "$(kit_build_of "$module")" "$repo/build"*)
[[ -n $enet_licence ]] || die "ENet's LICENSE not found in the ENet source of $licenses ($(kit_dep_source "$licenses" enet))"
[[ -n $fmt_licence ]] || die "fmt's LICENSE not found in the fmt source of $licenses ($(kit_dep_source "$licenses" fmt))"
speex_licence=$(KIT_DEP_GLOB='COPYING*' kit_dep_license speexdsp "$(kit_build_of "$module")" "$licenses" "$repo/build"*)   # (the echo cancel, in the module)
[[ -n $speex_licence ]] || die "SpeexDSP's COPYING not found in the SpeexDSP source of $licenses ($(kit_dep_source "$licenses" speexdsp))"
src=$repo/tools/release/kit/linux-longshot
pin=$repo/hookshot/PIN-v4   # (the Longshot Squadala's program is made from: VERSION.txt, SOURCE.txt)
# (the AppImage whose Python the pack and Character Select's tool run on: longshot-install.sh squadala_builder_python)
linux_pin=$repo/hookshot/LINUX.txt
[[ -n $(sed -n 's/^sha256=//p' "$linux_pin") ]] || die 'hookshot/LINUX.txt has no sha256'

name=Squadala-${release:-dev}-linux
mkdir -p "$out" && out=$(cd "$out" && pwd)   # absolute: the zip step below runs inside it
# The layout (design reports/design-kit-cleanup.md, phase K6; scripts/kit-layout.sh): "clean" = top holds
# start-squadala.sh, start-squadala-local-coop.sh, collect-logs.sh, Tools/ and "Squadala files" (kit = home, every other file); "old" = the flat
# layout up to 0.14.0, built as the Linux bridge (its update.sh takes clean zips). One place says which: LAYOUT.txt.
[[ -n $layout ]] || layout=$(tr -d '\r' <"$src/LAYOUT.txt" | sed -n 's/^layout=//p')
[[ $layout == clean || $layout == old ]] || die "--layout: clean or old (linux-longshot/LAYOUT.txt), not '$layout'"
top=$out/$name
kit=$top
[[ $layout == clean ]] && kit="$top/Squadala files"
rm -rf "$top"
mkdir -p "$kit/scripts" "$kit/data/server" "$kit/data/longshot" "$kit/data/tools/puppet_pack" \
    "$kit/data/docs" "$kit/data/licenses"
text() {   # text FROM TO: LF line ends
    mkdir -p "$(dirname "$2")"
    tr -d '\r' <"$1" >"$2"
}
text "$src/start-squadala.sh" "$top/start-squadala.sh"
text "$src/start-squadala-local-coop.sh" "$top/start-squadala-local-coop.sh"   # (local co-op: design-linux-local-coop P1)
tools=$top/Tools
if [[ $layout == clean ]]; then
    text "$src/collect-logs.sh" "$top/collect-logs.sh"
    text "$src/Tools/README.txt" "$tools/README.txt"
else
    # (the bridge: the old top, README.txt worded for it; no top collect-logs.sh, as up to 0.14.0)
    tools=$top
    tr -d '\r' <"$src/Tools/README.txt" | sed -e '/^This folder: /d' -e 's#"Squadala files/\([^"]*\)"#\1#g' -e 's#Tools/##g' >"$top/README.txt"
fi
for f in revert.sh uninstall-character-select.sh reinstall-character-select.sh uninstall-squadala.sh choose-game-file.sh; do text "$src/Tools/$f" "$tools/$f"; done
for f in start.sh charsel.sh update.sh collect-logs.sh lib.sh kit-layout.sh character-select.sh longshot-find.sh longshot-install.sh local-coop.sh uninstall.sh; do
    text "$src/scripts/$f" "$kit/scripts/$f"
done
{
    text "$builders" "$kit/scripts/squadala-builders.json"
    # The zstd that applies the delta (as the Windows kit's scripts\zstd.exe): built static from PIN-v4's pinned source.
    read -r zurl _ zsha < <(sed -n 's/^zstd-pack=//p' "$repo/hookshot/PIN-v4" | tr -d '\r') || true
    [[ -n ${zsha:-} ]] || die 'hookshot/PIN-v4 has no zstd-pack=<url> sha256 <hex>'
    # --cache DIR (tools/dev/kit.ps1, row bs-9): the built zstd is kept under the source's SHA-256 and the compiler's
    # version line, and taken from there while both are the same (no download, no make).
    # (the recipe below is part of the key: a changed make line never takes a zstd built by the old one)
    zmake=(zstd-release HAVE_ZLIB=0 HAVE_LZMA=0 HAVE_LZ4=0 LDFLAGS=-static)
    zkey=''
    if [[ -n $cache ]]; then
        zkey=$cache/zstd-${zsha:0:16}-$(printf '%s\n' "$(cc --version 2>/dev/null | head -n1)" "${zmake[*]}" strip | sha256sum | cut -c1-12)
        if [[ -x $zkey/zstd && -f $zkey/LICENSE ]]; then
            install -m 755 "$zkey/zstd" "$kit/scripts/zstd"
            cp -- "$zkey/LICENSE" "$kit/data/licenses/zstd-BSD.txt"
            echo "make_kit_linux: zstd from the cache (${zkey##*/})"
        fi
    fi
    if [[ ! -x $kit/scripts/zstd ]]; then
    ztmp=$(mktemp -d) || die 'mktemp failed'
    curl -fsSL --retry 3 -o "$ztmp/zstd.tar.gz" "$zurl" || die "download of $zurl failed"
    echo "$zsha  $ztmp/zstd.tar.gz" | sha256sum -c --quiet - || die "$zurl: SHA-256 differs from PIN-v4"
    mkdir "$ztmp/src" && tar -xzf "$ztmp/zstd.tar.gz" -C "$ztmp/src" --strip-components=1
    make -s -C "$ztmp/src/programs" -j4 "${zmake[@]}" >"$ztmp/make.log" 2>&1 ||
        { tail -n 20 "$ztmp/make.log" >&2; die 'zstd did not build'; }
    install -m 755 "$ztmp/src/programs/zstd" "$kit/scripts/zstd"
    strip "$kit/scripts/zstd"
    cp -- "$ztmp/src/LICENSE" "$kit/data/licenses/zstd-BSD.txt"
    if [[ -n $zkey ]]; then   # (into the cache whole or not at all: a half-written folder is never taken)
        mkdir -p "$cache" && zt=$(mktemp -d "$cache/.zstd.XXXXXX") &&
            install -m 755 "$kit/scripts/zstd" "$zt/zstd" && cp -- "$ztmp/src/LICENSE" "$zt/LICENSE" &&
            { mv -T "$zt" "$zkey" 2>/dev/null || rm -rf "$zt"; } || echo "make_kit_linux: could not keep zstd in $cache" >&2
    fi
    rm -rf "$ztmp"
    fi
}
text "$src/scripts/problem_report.py" "$kit/scripts/problem_report.py"
text "$src/scripts/local_place.py" "$kit/scripts/local_place.py"   # (local co-op window places: design-linux-local-coop P2)
text "$repo/tools/release/kit/scripts/problem-send-url.txt" "$kit/scripts/problem-send-url.txt"
text "$repo/tools/release/kit/coop.ini.template" "$kit/scripts/coop.ini.template"
text "$repo/tools/release/kit/coop-options.ini" "$kit/data/coop-options.ini"
cp -- "$repo/tools/release/kit/assets/squadala-icon.png" "$kit/data/squadala-icon.png"   # (the window and menu icon, start.sh)
chmod 755 "$top/start-squadala.sh" "$top/start-squadala-local-coop.sh" "$tools"/*.sh "$kit"/scripts/*.sh
[[ $layout == old ]] || chmod 755 "$top/collect-logs.sh"
install -m 755 "$server" "$kit/data/server/coop_server"
install -m 644 "$module" "$kit/data/longshot/hookshot_coop.so"
# The co-op version text (coop/version.hpp's slot, tools/dev/version_slot.py): a release kit (--release v1.2.3...) says
# its name in the kit's copies of the module and the server, never in the build tree. The built files carry `git
# describe` of the build, made before the release's tag exists (v<previous>-N-g<sha>: the 0.14.3 kits said v0.14.2).
if [[ $release =~ ^v[0-9]+\.[0-9]+\.[0-9]+ ]]; then
    slot_py=$(command -v python3 || command -v python) || die "no python3 to stamp the co-op version '$release' (tools/dev/version_slot.py)"
    for f in "$kit/data/longshot/hookshot_coop.so" "$kit/data/server/coop_server"; do
        v=$("$slot_py" -B "$repo/tools/dev/version_slot.py" stamp "$f" "$release") || die "stamping the co-op version '$release' in $f failed"
        echo "make_kit_linux: ${f#"$kit/"}: co-op version '$v'"
    done
fi
if [[ -n $steam_link ]]; then   # (the Steam link: design-steam-relay-0144 phase 3)
    install -m 755 "$steam_link" "$kit/data/longshot/squadala-steam-link"
    text "$repo/steam_link/steam_appid.txt" "$kit/data/longshot/steam_appid.txt"
    if [[ -n $steam_api ]]; then install -m 644 "$steam_api" "$kit/data/longshot/libsteam_api.so"; fi
else
    echo "make_kit_linux: no --steam-link: this kit has no Steam link" >&2
fi
text "$pin" "$kit/data/longshot/PIN-v4"
text "$linux_pin" "$kit/data/longshot/LINUX.txt"
text "$repo/tools/release/kit/hookshot/OOTRR.txt" "$kit/data/longshot/OOTRR.txt"   # (the randomizer longshot-install.sh fetches)
text "$repo/tools/release/kit/hookshot/CHARACTER-SELECT.txt" "$kit/data/longshot/CHARACTER-SELECT.txt"   # (Snail's mod charsel.sh fetches, asked first)
# (build-legacy-glitches-0144: the mods the kit carries whole, byte for byte: data/longshot/mods/<folder>, Legacy Glitches
# by Layz; longshot-install.sh squadala_bundled_mods puts each into the profile, off)
if [[ -d $repo/tools/release/kit/hookshot/mods ]]; then
    rm -rf -- "$kit/data/longshot/mods"
    mkdir -p "$kit/data/longshot/mods"
    cp -R -- "$repo/tools/release/kit/hookshot/mods/." "$kit/data/longshot/mods/"
    # (the repo keeps each one's ExeFS files in code/: tools/check_content.py allows no exefs folder; the kit's is the mod's own)
    for d in "$kit"/data/longshot/mods/*/; do [[ -d ${d}code ]] && mv -- "${d}code" "${d}exefs"; done
fi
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
cp -- "$speex_licence" "$kit/data/licenses/speexdsp-BSD.txt"
if [[ -n $steam_link ]]; then text "$repo/steam_link/LICENSE" "$kit/data/licenses/squadala-steam-link-MIT.txt"; fi
steam_sha=''
if [[ -n $steam_api ]]; then   # (the notice for Steam's library: tools/release/steam_sdk.ps1 Get-SteamNoticeLines, the same words)
    steam_sha=$(sha256sum "$steam_api" | cut -d' ' -f1)
    steam_win=''
    for c in "$steam_sdk/win64/steam_api64.dll" "$steam_sdk/redistributable_bin/win64/steam_api64.dll" "$steam_sdk/sdk/redistributable_bin/win64/steam_api64.dll"; do
        if [[ -n $steam_sdk && -f $c ]]; then steam_win=$(sha256sum "$c" | cut -d' ' -f1); break; fi
    done
    {
        echo 'Steamworks API library (libsteam_api.so)'
        echo
        echo "data/longshot/libsteam_api.so is Valve Corporation's Steamworks API library, from the Steamworks SDK's redistributable files,"
        echo 'unchanged. Copyright Valve Corporation. It is shipped under the Steamworks SDK Access Agreement'
        echo '(https://partner.steamgames.com/documentation/sdk_access_agreement), not under the GPL-3.0 of the co-op code.'
        echo 'Only the separate program squadala-steam-link (MIT, squadala-steam-link-MIT.txt) loads it; the GPL co-op code'
        echo 'never does and talks to the Steam link only over 127.0.0.1. Steam is a trademark of Valve Corporation.'
        echo 'Without this file (a virus checker removed it, say) the Steam link uses the copy of an installed Spacewar'
        echo "(Steam's free App 480), as kits without it always did."
        echo
        echo "data/longshot/libsteam_api.so  sha256 $steam_sha"
        if [[ -n $steam_win ]]; then echo "win64/steam_api64.dll (the same SDK's other platform file)  sha256 $steam_win"; fi
    } >"$kit/data/licenses/Steamworks-SDK-NOTICE.txt"
fi

[[ -z $commit || $commit =~ ^[0-9a-f]{40}$ ]] || die "--commit: a full commit sha, not '$commit'"
branch=export dirty=''
if [[ -z $commit ]]; then
    commit=$(git -C "$repo" rev-parse HEAD)
    branch=$(git -C "$repo" rev-parse --abbrev-ref HEAD)
    if [[ -n $(git -C "$repo" status --porcelain --untracked-files=no) ]]; then dirty=' with uncommitted changes'; fi
fi
ls_commit=$(sed -n 's/^commit=//p' "$pin")
ls_tag=$(sed -n 's/^tag=//p' "$pin")
cat >"$kit/data/licenses/SOURCE.txt" <<EOF
Source code for this build${release:+ ($release)}

The co-op code (the module, the server, the puppet pack tool, these scripts), GPL-3.0:
  https://github.com/daurosk/oot-remake-multiplayer/tree/$commit
  ${release:+(tag $release) }commit $commit; data/longshot/hookshot_coop.so is its CMake target hookshot_coop.

Longshot: Team MagicBean's static recompilation, GPL-3.0. Not in this kit: start-squadala.sh
installs Squadala's Longshot program (Longshot $ls_tag with the co-op patches; made from your own Longshot 4 by a delta,
or downloaded whole: scripts/squadala-builders.json), which builds the game on your PC from your own game:
  https://git.magicbean.dev/MagicBeanDev/Longshot/src/commit/$ls_commit
  with the patches in hookshot/patches-v4 of the co-op repo (the commit above).

If a link stops working, open an issue on the co-op repo and the source will be sent to you.
EOF
sha16() { sha256sum "$1" | cut -c1-16; }
cat >"$kit/VERSION.txt" <<EOF
kit: $name${release:+ (release $release)}
kind: longshot-linux
built: $(date '+%Y-%m-%d %H:%M:%S %z')
co-op repo: $commit ($branch)$dirty
longshot pin: $ls_commit ($ls_tag)
hookshot_coop.so: $(sha16 "$kit/data/longshot/hookshot_coop.so") (sha256, first 16)
coop_server: $(sha16 "$kit/data/server/coop_server") (sha256, first 16)
EOF
if [[ -n $steam_sha ]]; then echo "libsteam_api.so: $steam_sha (sha256; Valve's Steamworks SDK file, unchanged)" >>"$kit/VERSION.txt"; fi

# Nothing of the game, of an emulator or of anyone's data, and no compiled Python.
find "$top" -name __pycache__ -prune -exec rm -rf {} +
bad=$(find "$top" -type f \( -iname '*.keys' -o -iname '*.nsp' -o -iname '*.nup' -o -iname '*.xci' -o -iname '*.nca' \
    -o -iname '*.nro' -o -iname '*.nso' -o -iname '*.zs' -o -iname '*.pack' -o -iname '*.bfres' -o -iname '*.sarc' \
    -o -iname '*.AppImage' -o -iname 'lichii*' -o -iname '*.exe' -o -iname '*.dll' -o -iname '*.bat' -o -iname '*.cmd' -o -iname '*.ps1' \) | head -n5)
[[ -z $bad ]] || die "the kit holds files that must not ship: $bad"
home=${HOME%/}
if [[ -n $home && $home != / ]] && grep -rlF -- "$home/" "$top" >/dev/null 2>&1; then
    die "the build PC's home folder appears in: $(grep -rlF -- "$home/" "$top" | head -n3 | tr '\n' ' ')"
fi

# MANIFEST.txt: the kit's own files (the player's coop-options.ini is in it: the updater merges it).
# The temp file lives OUTSIDE the kit: inside it, it listed itself (v0.11.2 to v0.11.4 kits name MANIFEST.txt.tmp).
# Its lines name every file TOP-relative ("Squadala files/scripts/start.sh" in a clean kit: how update.sh knows one).
mtmp=$(mktemp) || die 'mktemp failed'
mrel=${kit#"$top"}; mrel=${mrel#/}${mrel:+/}MANIFEST.txt
(cd "$top" && { echo "$mrel"; find . -type f ! -path "./$mrel" | sed 's|^\./||'; } | LC_ALL=C sort) >"$mtmp"
{ echo "# Files of $name, for scripts/update.sh. Do not edit."; cat "$mtmp"; } >"$kit/MANIFEST.txt"
rm -f "$mtmp"

if ((zip)); then
    command -v zip >/dev/null || die 'zip is not installed (sudo apt install zip)'
    z=$out/$name.zip
    # The checksum: Squadala-<tag>-linux.sha256 for a clean zip (the updaters up to 0.14.0 do not see it, so they take
    # the last old-layout zip, the bridge); Squadala-<tag>-linux.zip.sha256 for an old-layout one (design R2 item 5).
    s=$z.sha256
    [[ $layout == clean ]] && s=$out/$name.sha256
    rm -f "$z" "$z.sha256" "$out/$name.sha256"
    (cd "$out" && zip -q -r -X "$z" "$name")
    printf '%s  %s\n' "$(sha256sum "$z" | cut -d' ' -f1)" "${z##*/}" >"$s"
    echo "Zip: $z ($(du -h "$z" | cut -f1)), SHA-256 $(cut -d' ' -f1 "$s") in ${s##*/} ($layout layout)"
fi
# --delta-from <the previous release's Squadala-<prev>-linux.zip>: the changed-files update beside the whole zip,
# Squadala-<tag>-linux-from-<prev>.zip and its .sha256 (make_update_delta.sh; design-build-seconds-0144 3.11, row bs-13).
# scripts/update.sh of a <prev> kit takes it; anything else takes the whole zip. Not uploading it is the undo.
if [[ -n $delta_from ]]; then
    ((zip)) && [[ -n $release ]] || die '--delta-from needs the zip and --release'
    [[ ${delta_from##*/} =~ ^Squadala-(v[0-9][0-9A-Za-z.-]*)-linux\.zip$ ]] || die "--delta-from: not a Squadala-<tag>-linux.zip: $delta_from"
    bash "$repo/tools/release/make_update_delta.sh" "$top" "$delta_from" "$out/$name-from-${BASH_REMATCH[1]}.zip" "${BASH_REMATCH[1]}" "$release" ||
        die '--delta-from: make_update_delta.sh failed'
fi
echo "Kit: $top"
