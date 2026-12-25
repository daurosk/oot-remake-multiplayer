#!/usr/bin/env bash
# Tests for the Linux Longshot kit (tools/release/kit/linux-longshot): a kit is laid out as
# make_kit_linux.sh lays it out, with a stand-in for Longshot's builder AppImage (a script whose
# --appimage-extract unpacks a small tree: a python3 that is this PC's, a make_game.py and a
# linux_tools.py that note how they were run), one real patch, and a local release list for the
# updater. Then the kit's scripts run as a player would. No network, no game, no real build.
#   bash tools/release/tests/linux_longshot_kit_test.sh       (TEST_PYTHON: a Python 3 to use, default python3)
# start.sh's checks are Linux ones: those cases run only on Linux (CI's linux gcc job).
set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
release=$(dirname "$here")
repo=$(dirname "$(dirname "$release")")
src=$release/kit/linux-longshot
failed=0
check() {  # check "what" command...
    local what=$1
    shift
    if "$@"; then echo "ok   $what"; else echo "FAIL $what"; failed=$((failed + 1)); return 1; fi
}
check_out() {  # check_out FILE "what" command...: check, and on a FAIL the last lines of FILE (a start's output)
    local out=$1
    shift
    check "$@" || { echo "    its output ($out):"; tail -n 20 "$out" 2>/dev/null | sed 's/^/    | /'; }
}
has() { grep -qF -- "$2" "$1"; }
tmp=$(mktemp -d "${TMPDIR:-/tmp}/oot-coop-ls-test-XXXXXX")
trap '[ -n "${KEEP_TMP-}" ] || rm -rf "$tmp"' EXIT
[ -n "${KEEP_TMP-}" ] && echo "tmp: $tmp"
py=$(command -v "${TEST_PYTHON:-python3}")   # absolute: PATH gets $tmp/bin first later, and the shim there must not find itself
[[ -n $py ]] && "$py" -c 'import sys; sys.exit(sys.version_info < (3, 8))' 2>/dev/null || { echo "no Python 3 (${TEST_PYTHON:-python3}): set TEST_PYTHON"; exit 1; }
mkdir -p "$tmp/bin"
printf '#!/usr/bin/env bash\nexec "%s" "$@"\n' "$py" >"$tmp/bin/python3"
chmod +x "$tmp/bin/python3"
export PATH="$tmp/bin:$PATH" HOME=$tmp/home XDG_DATA_HOME=$tmp/xdg KIT_NUP_ROOTS=''   # (KIT_NUP_ROOTS: the .nup search never looks at this box's drives)
# Hermetic: no start in this test asks GitHub for main's problem-report address (docs/problem-send-address.txt); the
# test kits have none of their own, so no start asks the question or writes problem-send.json.
export OOT_COOP_PROBLEM_ADDRESS_LOOKUP=off
mkdir -p "$HOME" "$XDG_DATA_HOME"   # start.sh skips the menu entry when the XDG folder has no parent
unset DISPLAY WAYLAND_DISPLAY SQUADALA_LAUNCH_PREFIX
log=$tmp/calls.log
export FAKE_LOG=$log

# --- lib.sh ----------------------------------------------------------------------------------
lib=$src/scripts/lib.sh
check 'versions: v0.1.0 > v0.1.0-beta2 > v0.1.0-beta1; beta9 < beta10' bash -c '. "$1"
    [ "$(kit_version_compare v0.1.0 v0.1.0-beta2)" = 1 ] && [ "$(kit_version_compare v0.1.0-beta2 v0.1.0-beta1)" = 1 ] &&
    [ "$(kit_version_compare v0.1.0-beta9 v0.1.0-beta10)" = -1 ] && [ "$(kit_version_compare ci-1234 v0.1.0)" = -1 ]' _ "$lib"
check 'versions: v0.12.0 > v0.11.12 > v0.11.9; v0.13.0 > v0.12.0 (the release after 0.11.12 is 0.12.0)' bash -c '. "$1"
    [ "$(kit_version_compare v0.12.0 v0.11.12)" = 1 ] && [ "$(kit_version_compare v0.11.12 v0.12.0)" = -1 ] &&
    [ "$(kit_version_compare v0.11.12 v0.11.9)" = 1 ] && [ "$(kit_version_compare v0.13.0 v0.12.0)" = 1 ] &&
    [ "$(kit_version_compare v0.12.0-test-1234abcd v0.11.12)" = 1 ]' _ "$lib"
printf '# a comment\ntag=v3.0.0-rc.3\nurl=https://x/y=z\n' >"$tmp/pin"
check 'pin_get reads key=value lines (a value may hold =)' bash -c '. "$1"; [ "$(pin_get "$2" tag)" = v3.0.0-rc.3 ] && [ "$(pin_get "$2" url)" = https://x/y=z ] && ! pin_get "$2" nope' _ "$lib" "$tmp/pin"
mkdir -p "$tmp/sq/longshot-4.0.0/squadala" "$tmp/sq/longshot-3.2.0" "$tmp/kitA" "$tmp/kitB"
check 'fix-519 coop-kit.txt: written in each v4 squadala home, a moved kit rewrites it, the same kit writes nothing' bash -c '. "$1"
    [ "$(kit_v4_squadala_homes "$2/sq" | kit_write_coop_kit_file "$2/kitA")" = "$2/sq/longshot-4.0.0/squadala/coop-kit.txt" ] &&
    [ "$(cat "$2/sq/longshot-4.0.0/squadala/coop-kit.txt")" = "$2/kitA" ] &&
    [ -z "$(kit_v4_squadala_homes "$2/sq" | kit_write_coop_kit_file "$2/kitA")" ] &&
    [ -n "$(kit_v4_squadala_homes "$2/sq" | kit_write_coop_kit_file "$2/kitB")" ] &&
    [ "$(cat "$2/sq/longshot-4.0.0/squadala/coop-kit.txt")" = "$2/kitB" ] && [ -z "$(kit_v4_squadala_homes "$2/none")" ]' _ "$lib" "$tmp"
check 'kit_offline: 1 offline, 0 online; behind a proxy (https_proxy, ALL_PROXY) online with no probe' bash -c '. "$1"
    kit_offline 1 && ! kit_offline 0 && ! https_proxy=http://127.0.0.1:9 kit_offline "" && ! ALL_PROXY=socks5://127.0.0.1:9 kit_offline ""' _ "$lib"

# fix-linux-child-env-steam-0152 (row 2098): started from Steam, the helpers get no LD_PRELOAD / Steam runtime folders /
# PYTHON*; the game (kit_game, kit_game_preload) gets Steam's LD_PRELOAD back; a start outside Steam is unchanged
mkdir -p "$tmp/envstub"
printf '#!/bin/sh\necho "pre=${LD_PRELOAD-none} lib=${LD_LIBRARY_PATH-none} pyh=${PYTHONHOME-none}"\n' >"$tmp/envstub/helper"
chmod +x "$tmp/envstub/helper"
check 'helper env: started from Steam, a helper sees no LD_PRELOAD, Steam runtime folders or PYTHON*' bash -c '
    out=$(LD_PRELOAD=/nonexistent/x.so LD_LIBRARY_PATH=/s/.local/share/Steam/ubuntu12_32/steam-runtime/lib:/opt/mine:/v/Steam/steamrt64/lib \
        PYTHONHOME=/nonexistent bash -c ". \"\$1\"; \"\$2\"" _ "$1" "$2/envstub/helper")
    [ "$out" = "pre=none lib=/opt/mine pyh=none" ]' _ "$lib" "$tmp"
check 'helper env: only Steam folders in LD_LIBRARY_PATH: none left for a helper' bash -c '
    out=$(LD_PRELOAD=/nonexistent/x.so LD_LIBRARY_PATH=/s/.steam/root/lib:/usr/lib/pressure-vessel/x bash -c ". \"\$1\"; \"\$2\"" _ "$1" "$2/envstub/helper")
    [ "$out" = "pre=none lib=none pyh=none" ]' _ "$lib" "$tmp"
cat >"$tmp/envstub/game.sh" <<'EOF'
# lib.sh, then the game three ways: kit_run_game's, local co-op's subshell exec, and a restart's new start sourcing lib.sh again
. "$1"
"$2"
kit_game "$2"
(kit_game_preload; exec "$2")
bash -c '. "$1"; kit_game "$2"' _ "$1" "$2"
EOF
check 'helper env: the game gets Steam LD_PRELOAD back (kit_game, kit_game_preload), also after a restart sources lib.sh again' bash -c '
    out=$(LD_PRELOAD=/nonexistent/x.so bash "$2/envstub/game.sh" "$1" "$2/envstub/helper" 2>/dev/null)
    [ "$out" = "pre=none lib=none pyh=none
pre=/nonexistent/x.so lib=none pyh=none
pre=/nonexistent/x.so lib=none pyh=none
pre=/nonexistent/x.so lib=none pyh=none" ]' _ "$lib" "$tmp"
check 'helper env: a start outside Steam: LD_LIBRARY_PATH kept, no LD_PRELOAD for the game either' bash -c '
    out=$(env -u LD_PRELOAD -u KIT_GAME_LD_PRELOAD LD_LIBRARY_PATH=/opt/a:/opt/b bash -c ". \"\$1\"; \"\$2\"; kit_game \"\$2\"" _ "$1" "$2/envstub/helper")
    [ "$out" = "pre=none lib=/opt/a:/opt/b pyh=none
pre=none lib=/opt/a:/opt/b pyh=none" ]' _ "$lib" "$tmp"

check 'kit_steam_input_hint: Steam running, not started by Steam: the warning' bash -c '. "$1"
    out=$(env -u SteamGameId -u SteamAppId -u SteamClientLaunch -u SteamOverlayGameId bash -c ". \"\$1\"; kit_steam_input_hint true" _ "$1")
    [[ $out == *"Steam is open"* && $out == *"Steam Controller"* && $out == *"Steam Input off"* ]]' _ "$lib"
check 'kit_steam_input_hint: started by Steam (any of its four names), Steam not running, or a failing check: nothing, never a stop' bash -c '. "$1"
    for n in SteamGameId SteamAppId SteamClientLaunch SteamOverlayGameId; do
        [[ -z $(env "$n=1" bash -c ". \"\$1\"; kit_steam_input_hint true" _ "$1") ]] || exit 1
    done
    [[ -z $(kit_steam_input_hint false) ]] && kit_steam_input_hint false && kit_steam_input_hint true >/dev/null' _ "$lib"

# --- A kit, as make_kit_linux.sh lays it out ----------------------------------------------------
# The stand-in builder: what --appimage-extract unpacks.
payload=$tmp/payload
L=$payload/usr/share/longshot
mkdir -p "$payload/usr/python/bin" "$L/nx2" "$L/builder/linux" "$L/host"
printf '#!/usr/bin/env bash\nexec python3 "$@"\n' >"$payload/usr/python/bin/python3"
chmod +x "$payload/usr/python/bin/python3"
printf 'v3.0.0-rc.3\n' >"$L/VERSION"
printf '/* the host */\nint host;\n' >"$L/host/hos.c"
cat >"$L/nx2/make_game.py" <<'EOF'
import os, sys
a = sys.argv[1:]
env = "LONGSHOT_TOOLS=%s VK_PREBUILT=%s EMSDK=%s OOT=%s" % (os.environ.get("LONGSHOT_TOOLS", "-"), os.environ.get("LONGSHOT_VK_PREBUILT", "-"),
                                                       os.environ.get("EMSDK", "-"), ",".join(k for k in os.environ if k.startswith("OOT_COOP")) or "-")
with open(os.environ["FAKE_LOG"], "a") as f:
    f.write("make_game %s | %s | patched=%s ngx=%s\n" % (" ".join(a), env, os.path.exists("host/coop_test.c"), os.environ.get("LONGSHOT_NGX_SDK", "-")))
game = a[a.index("--nup") + 1] if "--nup" in a else ""
if "--check" in a:
    print("@@stage check Checking")
    print("@@check %s" % ("bad wrong version" if "bad" in game else "ok"))
    sys.exit(1 if "bad" in game else 0)
if os.environ.get("FAKE_BUILD_FAIL"):   # (a build that stops: Character Select's undo)
    print("@@error the build stopped (test)")
    sys.exit(2)
out = a[a.index("--out") + 1]
os.makedirs(out, exist_ok=True)
for n in ("longshot", "image.bin", "longshot_vk.so"):
    with open(os.path.join(out, n), "w") as f:
        f.write("#!/bin/sh\necho started \"$OOT_COOP_KIT\" \"$LONGSHOT_NO_UPDATE_CHECK\" \"$(pwd)\" >> \"$FAKE_LOG\"\n" if n == "longshot" else n)
os.chmod(os.path.join(out, "longshot"), 0o755)
# (as place_ngx_runtime: DLSS's runtime in <out>/ngx with the SDK, gone again without it)
ngx = os.path.join(out, "ngx", "libnvidia-ngx-dlss.so.310.1.0")
if os.environ.get("LONGSHOT_NGX_SDK") and "--fetch-ngx-sdk" in a and "--accept-nvidia-license" in a:
    os.makedirs(os.path.dirname(ngx), exist_ok=True)
    open(ngx, "w").close()
elif os.path.exists(ngx):
    os.remove(ngx)
# (as make_game.py's FSR_MARK: --fsr leaves .longshot_fsr in the game folder, a build without it removes it)
mark = os.path.join(out, ".longshot_fsr")
if "--fsr" in a:
    open(mark, "w").close()
elif os.path.exists(mark):
    os.remove(mark)
print("@@stage build Building")
print("built")
EOF
cat >"$L/builder/linux/linux_tools.py" <<'EOF'
import os
with open(os.environ["FAKE_LOG"], "a") as f:
    f.write("linux_tools home=%s tools=%s\n" % (os.environ.get("LONGSHOT_BUILDER_HOME", "-"), os.environ.get("LONGSHOT_TOOLS", "-")))
print("export EMSDK='/opt/emsdk'")
print("export RX_CPM='/opt/cpm'")
EOF
mkdir -p "$L/nx2"
cat >"$L/nx2/build.py" <<'EOF'
import os
d = os.path.join(os.environ["OOT_WORK"], "sa", "build")
os.makedirs(d, exist_ok=True)
open(os.path.join(d, "longshot_vk.so"), "w").write("vk")
with open(os.environ["FAKE_LOG"], "a") as f:
    f.write("build.py VK_ONLY=%s prebuilt=%s\n" % (os.environ.get("RX_VK_ONLY"), os.environ.get("LONGSHOT_VK_PREBUILT", "-")))
EOF
appimage=$tmp/Longshot-test.AppImage
printf '#!/usr/bin/env bash\n[ "$1" = --appimage-extract ] || exit 9\nmkdir -p squashfs-root && cp -a "%s/." squashfs-root/\n' "$payload" >"$appimage"
sha=$(sha256sum "$appimage" | cut -d' ' -f1)

kit="$tmp/OoT Coop kit"   # (a space in the path, as players' folders have)
mkdir -p "$kit/scripts" "$kit/data/longshot/patches" "$kit/data/server" "$kit/data/tools/puppet_pack"
# (the old flat layout with the new scripts: the Linux bridge, make_kit_linux.sh --layout old; the clean layout: linux_update_layout_test.sh)
cp "$src/start-squadala.sh" "$src/Tools/README.txt" "$src/Tools/revert.sh" "$src/Tools/uninstall-character-select.sh" "$src/Tools/reinstall-character-select.sh" "$kit/"
check "the kit has one start file (no start-oot-coop.sh from v0.11.4 on)" [ ! -e "$src/start-oot-coop.sh" ]
cp "$src"/scripts/*.sh "$src/scripts/problem_report.py" "$src/scripts/local_place.py" "$release/kit/scripts/apply_patch.py" "$kit/scripts/"
cp "$release/kit/coop.ini.template" "$kit/scripts/"
cp "$release/kit/scripts/game-core-files.txt" "$kit/scripts/"   # (the one core list, as make_kit_linux.sh)
cp "$release/kit/coop-options.ini" "$kit/data/coop-options.ini"
printf 'server\n' >"$kit/data/server/coop_server"
printf 'module\n' >"$kit/data/longshot/hookshot_coop.so"
printf 'tag=v3.0.0-rc.3\ncommit=0c74253d\n' >"$kit/data/longshot/PIN"
printf 'tag=v3.0.0-rc.3\nappimage=Longshot-test.AppImage\nurl=%s\nsha256=%s\n' "$appimage" "$sha" >"$kit/data/longshot/LINUX.txt"
cat >"$kit/data/longshot/patches/0001-test.patch" <<'EOF'
diff --git a/host/coop_test.c b/host/coop_test.c
new file mode 100644
--- /dev/null
+++ b/host/coop_test.c
@@ -0,0 +1 @@
+int coop_test;
EOF
cat >"$kit/data/tools/puppet_pack/build.py" <<'EOF'
import os, sys


def charsel_native_wanted(mod_dir):   # (the real rule, short: a mod with a code patch in the mods -> his tab, not ours)
    import glob
    if os.environ.get("FAKE_CHARSEL_FAIL"):
        raise RuntimeError("fake rule broke")
    mods = os.path.dirname(os.path.dirname(os.path.dirname(mod_dir)))
    return not glob.glob(os.path.join(mods, "[!-_.]*", "exefs", "*.ips"))


if __name__ == "__main__":
    d = sys.argv[sys.argv.index("--mod-dir") + 1]
    os.makedirs(d, exist_ok=True)
    open(os.path.join(d, "coop_puppet.json"), "w").write("{}")
    with open(os.environ["FAKE_LOG"], "a") as f:
        f.write("puppet_pack %s\n" % " ".join(sys.argv[1:]))
EOF
# (merge_tables.py's stand-in: the real parked rule, short (the pack's menus kept aside in _coop-menus), and a merge that
# parks from its FAKE_PARK_FROM-th run on (counted in FAKE_MERGE_COUNT's file) and puts back before it)
cat >"$kit/data/tools/puppet_pack/merge_tables.py" <<'EOF'
import os, shutil, sys


def charsel_native_parked(pack):
    return os.path.isdir(os.path.join(pack, "_coop-menus"))


if __name__ == "__main__":
    pack = os.path.join(sys.argv[sys.argv.index("--mods") + 1], "contents", "0400486024DEC000", "coop-puppet")
    n, count = 0, os.environ.get("FAKE_MERGE_COUNT")
    if count:
        n = (int(open(count).read() or 0) if os.path.exists(count) else 0) + 1
        open(count, "w").write(str(n))
    start = os.environ.get("FAKE_PARK_FROM")
    if start is not None:
        if n >= int(start):
            os.makedirs(os.path.join(pack, "_coop-menus"), exist_ok=True)
            print("Menus: fake merge %d parked" % n)
        else:
            shutil.rmtree(os.path.join(pack, "_coop-menus"), ignore_errors=True)
            print("Menus: fake merge %d put back" % n)
EOF
: >"$kit/data/tools/puppet_pack/__init__.py"
# (row 280: the real part check and what it reads with; the build.py and merge_tables.py above are stand-ins)
cp "$repo/tools/puppet_pack/part_check.py" "$repo/tools/puppet_pack/zs.py" "$repo/tools/puppet_pack/sarc.py" "$kit/data/tools/puppet_pack/"
mkdir -p "$kit/data/tools/puppet_pack/charsel/data"
printf 'PATCHcharsel' >"$kit/data/tools/puppet_pack/charsel/data/charsel-native.ips"
# (dumpcheck.py's stand-in: a file that starts with "nup" is the game; the pack's .nup search takes no other)
cat >"$kit/data/tools/puppet_pack/dumpcheck.py" <<'EOF'
import sys
p = sys.argv[sys.argv.index("--romfs") + 1]
sys.exit(0 if open(p, "rb").read(3) == b"nup" else 1)
EOF
printf 'kit: oot-coop-v0.1.0-beta2-linux (release v0.1.0-beta2)\n' >"$kit/VERSION.txt"
export OOT_COOP_FETCH_LOCAL=1
export KIT_FETCH_WAIT=0   # (kit-mirror: no waits between the retries here)
D=$kit/data

# --- build.sh ------------------------------------------------------------------------------
mkdir -p "$HOME/Downloads"
printf 'nup' >"$HOME/Downloads/OoT [04004860224DEC000].nup"
OOT_COOP_SECRET=x OOT_COOP_LANGUAGE=ja-JP bash "$kit/scripts/build.sh" </dev/null >"$tmp/build1.txt" 2>&1
code=$?
check 'build: a first build ends well' [ $code -eq 0 ]
check 'build: the builder is unpacked, its 95 MB file deleted' bash -c '[ -x "$1/builder/image/usr/python/bin/python3" ] && [ ! -e "$1/builder/Longshot-test.AppImage" ]' _ "$D"
check 'build: the patch is applied to the source copy, not to the image' bash -c '[ -f "$1/builder/source/host/coop_test.c" ] && [ ! -e "$1/builder/image/usr/share/longshot/host/coop_test.c" ]' _ "$D"
check 'build: the .nup in Downloads is found by itself' has "$tmp/build1.txt" 'Found your game file:'
check "build: the tools' downloads stay in the kit (LONGSHOT_BUILDER_HOME)" has "$log" "linux_tools home=$D/builder/home tools=-"
check 'build: make_game checks the game first, then builds into data/game' bash -c 'grep -q "^make_game --nup .* --check" "$1" && grep -q "^make_game --nup .* --out $2/game --work $2/work" "$1"' _ "$log" "$D"
check "build: make_game runs on the patched source with Longshot's tools, no LONGSHOT_TOOLS, no prebuilt renderer, no OOT_COOP_ variable" \
    bash -c 'grep "^make_game" "$1" | grep -v -- --check | grep -q "LONGSHOT_TOOLS=- VK_PREBUILT=- EMSDK=/opt/emsdk OOT=- | patched=True"' _ "$log"
check "build: the player's OOT_COOP_LANGUAGE still reaches make_game (read before the OOT_COOP_ variables are cleared)" \
    bash -c 'grep "^make_game" "$1" | grep -v -- --check | grep -q -- "--language ja-JP "' _ "$log"
check 'build: stages shown, @@ lines for the launcher left out' bash -c 'grep -q "  -- Building" "$1" && ! grep -q "@@" "$1"' _ "$tmp/build1.txt"
check 'build: the module is put beside the game' [ "$(cat "$D/game/hookshot_coop.so" 2>/dev/null)" = module ]
check 'build: coop.ini beside the game, empty server and name left as comments, port 27510' \
    bash -c 'grep -q "^# server =$" "$1" && grep -q "^# name =$" "$1" && grep -q "^port = 27510$" "$1"' _ "$D/game/coop.ini"
check 'build: the puppet pack goes in data/game/mods/contents/<title>/coop-puppet, with the title rows and the pause tab (--title-rows --pause-tab)' bash -c '[ -f "$1/game/mods/contents/0400486024DEC000/coop-puppet/coop_puppet.json" ] && grep -q "puppet_pack --romfs .*nup --mod-dir " "$2" && grep -q -- "--mod-dir .* --title-rows --pause-tab" "$2"' _ "$D" "$log"
check 'build (row 490): the pack is made with --voice-cache data/voice-cache (outside every MANIFEST: an update keeps the voices)' bash -c 'grep -q -- "^puppet_pack .* --voice-cache .*/data/voice-cache\( \|$\)" "$1"' _ "$log"
check 'build (speed-pack-install-0144): the pack is made with --parts-store data/pack-parts (its parts reused after an update)' bash -c 'grep -q -- "^puppet_pack .* --parts-store .*/data/pack-parts\( \|$\)" "$1"' _ "$log"
csn="$D/game/mods/contents/0400486024DEC000/coop-puppet/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips"
check "build: co-op's own Characters tab's code patch goes into the pack's exefs before the game's build (no Character Select)" \
    bash -c 'cmp -s "$1" "$2" && grep -q "coop-puppet/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips:" "$3"' _ \
    "$D/tools/puppet_pack/charsel/data/charsel-native.ips" "$csn" "$D/game/coop-built-from.txt"
check 'build: the game file is remembered' has "$D/game-files.txt" "Downloads/OoT [04004860224DEC000].nup"

: >"$log"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/build2.txt" 2>&1; export CODE=$?
check 'build: a second start builds nothing' bash -c '[ $CODE -eq 0 ] && grep -q "built already" "$1" && ! grep -q "^make_game" "$2" && grep -q "puppet pack: built already" "$1"' _ "$tmp/build2.txt" "$log"
# Character Select's own code in the mods (the stub's rule: a file says): his tab only, ours out, the game built again;
# then gone again: ours back in, built again
: >"$log"; mkdir -p "$D/game/mods/Fake CS/exefs"; printf 'his' >"$D/game/mods/Fake CS/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/csn1.txt" 2>&1; export CODE=$?
check "build: with Character Select's code co-op's tab's patch is taken out and the game built again" \
    bash -c '[ $CODE -eq 0 ] && [ ! -e "$1" ] && grep -q "^make_game" "$2"' _ "$csn" "$log"
: >"$log"; rm -rf "$D/game/mods/Fake CS"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/csn2.txt" 2>&1; export CODE=$?
check "build: Character Select's code gone: co-op's tab's patch back in, the game as built with it (the kept build put back)" \
    bash -c '[ $CODE -eq 0 ] && [ -f "$1" ] && grep -q "coop-puppet/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips:" "$2"' _ "$csn" "$D/game/coop-built-from.txt"
# The rule itself failing (Python's error) is said plainly and the start goes on: never read as 'his code' (patch out,
# game built again); the patch stays as it was
: >"$log"
FAKE_CHARSEL_FAIL=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/csn3.txt" 2>&1; export CODE=$?
check "build: the Characters tab's rule failing is said with its error, the start goes on (patch kept, no game build)"     bash -c '[ $CODE -eq 0 ] && grep -q "fake rule broke" "$1" && grep -q "could not tell whether its code patch" "$1" && [ -f "$2" ] && ! grep -q "^make_game" "$3"' _ "$tmp/csn3.txt" "$csn" "$log"
# MsgNotFound on slot 0 (P-parked): the merge (run first, before the rule) parks the tab's files -> its code out with
# them, the game built again; put back -> in again. Never the tab's code over the game's own menu files.
: >"$log"
FAKE_PARK_FROM=0 bash "$kit/scripts/build.sh" </dev/null >"$tmp/park1.txt" 2>&1; export CODE=$?
check "build: the tab's files parked by the merge before the rule: its code out, the game built again" \
    bash -c '[ $CODE -eq 0 ] && grep -q "fake merge 0 parked" "$1" && [ ! -e "$2" ] && grep -q "^make_game" "$3" && [ "$(cat "$4")" = 1 ]' _ \
    "$tmp/park1.txt" "$csn" "$log" "$D/charsel-parked.txt"
: >"$log"
FAKE_PARK_FROM=0 bash "$kit/scripts/build.sh" </dev/null >"$tmp/park2.txt" 2>&1; export CODE=$?
check "build: still parked: no change, nothing built (no build loop)" bash -c '[ $CODE -eq 0 ] && [ ! -e "$1" ] && ! grep -q "^make_game" "$2"' _ "$csn" "$log"
: >"$log"
FAKE_PARK_FROM=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/park3.txt" 2>&1; export CODE=$?
check "build: put back: the tab's code in again with them, the game as built with it" \
    bash -c '[ $CODE -eq 0 ] && grep -q "fake merge 0 put back" "$1" && [ -f "$2" ] && grep -q "coop-puppet/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips:" "$3" && [ "$(cat "$4")" = 0 ]' _ \
    "$tmp/park3.txt" "$csn" "$D/game/coop-built-from.txt" "$D/charsel-parked.txt"

# kit-harden: a game whose files are not the ones Longshot's note names (.longshot_installed.json: a sha1 for each file it
# copied in) is never started, kept or built on; --rebuild takes the wrong file out and builds again. A kit with
# data/hold-game.txt never builds its game for patches other than the ones it was built from. No note (the runs above:
# the stand-in builder writes none) and a note without sha1 are no refusal.
write_note() {  # the note as Longshot's finish leaves it, for the files in data/game
    "$py" - "$D/game" <<'PY'
import hashlib, json, os, sys
g = sys.argv[1]
note = {n: {"sha1": hashlib.sha1(open(os.path.join(g, n), "rb").read()).hexdigest(), "stat": [1, 2]} for n in ("longshot", "image.bin", "longshot_vk.so")}
json.dump(note, open(os.path.join(g, ".longshot_installed.json"), "w"))
PY
}
write_note
: >"$log"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/mix0.txt" 2>&1; export CODE=$?
check 'mixed: a clean set with its note: built already, nothing built' bash -c '[ $CODE -eq 0 ] && grep -q "built already" "$1" && ! grep -q "^make_game" "$2"' _ "$tmp/mix0.txt" "$log"
printf 'image.bin of another build' >"$D/game/image.bin"
# (the builds the Characters-tab tests above kept stay as they are: none added, none changed)
export VARIANTS_BEFORE=$(find "$D/game-variants" -type f 2>/dev/null -exec sha1sum {} + | sort)
bash "$kit/scripts/build.sh" </dev/null >"$tmp/mix1.txt" 2>&1; export CODE=$?
check 'mixed: image.bin swapped: the start stops, names the file, says nothing was changed and how to build again' \
    bash -c '[ $CODE -ne 0 ] && grep -q "image.bin is not the file Longshot put into this game" "$1" && grep -q "Nothing was changed" "$1" && grep -q -- "--rebuild" "$1"' _ "$tmp/mix1.txt"
check 'mixed: nothing built, the file untouched, nothing kept as a build' \
    bash -c '! grep -q "^make_game" "$1" && [ "$(cat "$2/game/image.bin")" = "image.bin of another build" ] &&
        [ "$(find "$2/game-variants" -type f 2>/dev/null -exec sha1sum {} + | sort)" = "$VARIANTS_BEFORE" ]' _ "$log" "$D"
rm -f "$D/game/longshot_vk.so"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/mix2.txt" 2>&1; export CODE=$?
check 'mixed: a file the note lists is missing: refused too' bash -c '[ $CODE -ne 0 ] && grep -q "longshot_vk.so is missing" "$1"' _ "$tmp/mix2.txt"
bash "$kit/scripts/build.sh" --check-only </dev/null >"$tmp/mix3.txt" 2>&1
check 'mixed: --check-only does not stop for it (it only checks the game file)' bash -c '! grep -q "Longshot put into this game" "$1"' _ "$tmp/mix3.txt"
: >"$log"
bash "$kit/scripts/build.sh" --rebuild </dev/null >"$tmp/mix4.txt" 2>&1; export CODE=$?
check 'mixed: --rebuild takes the wrong files out and builds the game again' \
    bash -c '[ $CODE -eq 0 ] && grep -q "taking them out" "$1" && grep -q "^make_game .* --out" "$2" && [ "$(cat "$3/game/image.bin")" = image.bin ] && [ -f "$3/game/longshot_vk.so" ]' _ "$tmp/mix4.txt" "$log" "$D"
write_note
"$py" -c 'import json, sys; json.dump({"image.bin": {}, "longshot": {"stat": [1]}}, open(sys.argv[1], "w"))' "$D/game/.longshot_installed.json"
printf 'changed' >"$D/game/image.bin"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/mix5.txt" 2>&1; export CODE=$?
check 'mixed: a note without sha1 (an older Longshot) is no refusal' bash -c '[ $CODE -eq 0 ] && ! grep -q "Longshot put into this game" "$1"' _ "$tmp/mix5.txt"
printf 'image.bin' >"$D/game/image.bin"
# C2-3 (owner, 0.12.0): only the core (longshot, longshot_vk.so, image.bin) stops a start; a swapped SDL is one warning,
# kept as <file>.yours before a build puts Longshot's back. A file whose size and mtime are the note's stat is not read.
printf 'sdl' >"$D/game/libSDL2-2.0.so.0"
"$py" - "$D/game" <<'PY'
import hashlib, json, os, sys
g = sys.argv[1]
note = {n: {"sha1": hashlib.sha1(open(os.path.join(g, n), "rb").read()).hexdigest(), "stat": [1, 2]} for n in ("longshot", "image.bin", "longshot_vk.so", "libSDL2-2.0.so.0")}
json.dump(note, open(os.path.join(g, ".longshot_installed.json"), "w"))
PY
printf "the player's own sdl" >"$D/game/libSDL2-2.0.so.0"
: >"$log"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/mix6.txt" 2>&1; export CODE=$?
check 'extras: a swapped SDL: the start goes on, one warning names it, nothing built' \
    bash -c '[ $CODE -eq 0 ] && grep -q "libSDL2-2.0.so.0 in the game folder: not the file Longshot installed" "$1" && ! grep -q "Longshot put into this game" "$1" && ! grep -q "^make_game" "$2"' _ "$tmp/mix6.txt" "$log"
check 'extras: the hash of a changed file is kept (coop-build-checked.txt)' bash -c 'grep -q "^libSDL2-2.0.so.0|" "$1/game/coop-build-checked.txt"' _ "$D"
printf 'image.bin of another build' >"$D/game/image.bin"
: >"$log"
bash "$kit/scripts/build.sh" --rebuild </dev/null >"$tmp/mix7.txt" 2>&1; export CODE=$?
check 'extras: a build keeps the player'"'"'s SDL as .yours and says so' \
    bash -c '[ $CODE -eq 0 ] && grep -q "kept as libSDL2-2.0.so.0.yours" "$1" && [ "$(cat "$2/game/libSDL2-2.0.so.0.yours")" = "the player'"'"'s own sdl" ]' _ "$tmp/mix7.txt" "$D"
rm -f "$D/game/libSDL2-2.0.so.0" "$D/game/libSDL2-2.0.so.0.yours" "$D/game/coop-build-checked.txt"
printf 'NOT THE BYTES OF THE SHA1' >"$D/game/image.bin"
"$py" - "$D/game" <<'PY'
import json, os, sys
g = sys.argv[1]
st = os.stat(os.path.join(g, "image.bin"))
json.dump({"image.bin": {"sha1": "a" * 40, "stat": [st.st_size, st.st_mtime_ns, 1, 420]}}, open(os.path.join(g, ".longshot_installed.json"), "w"))
PY
bash "$kit/scripts/build.sh" </dev/null >"$tmp/mix8.txt" 2>&1; export CODE=$?
check 'stat: size and mtime as the note says: not hashed, no refusal, nothing cached' \
    bash -c '[ $CODE -eq 0 ] && ! grep -q "Longshot put into this game" "$1" && [ ! -e "$2/game/coop-build-checked.txt" ]' _ "$tmp/mix8.txt" "$D"
printf 'image.bin' >"$D/game/image.bin"
rm -f "$D/game/.longshot_installed.json" "$D/game/coop-build-checked.txt"
# (another patch name is another stamp, and the patch itself still applies)
first=$(ls "$D/longshot/patches" | head -n 1)
mv "$D/longshot/patches/$first" "$D/longshot/patches/0000-renamed-for-test.patch"
: >"$log"
printf 'test kit\n' >"$D/hold-game.txt"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/hold1.txt" 2>&1; export CODE=$?
check 'hold: data/hold-game.txt and other patches than the game was built from: refused, nothing built, how to go on said' \
    bash -c '[ $CODE -ne 0 ] && grep -q "hold-game.txt" "$1" && grep -q "Nothing was changed" "$1" && grep -q "patches" "$1" && grep -q "delete data/hold-game.txt" "$1" && ! grep -q "^make_game" "$2"' _ "$tmp/hold1.txt" "$log"
bash "$kit/scripts/build.sh" --rebuild </dev/null >"$tmp/hold2.txt" 2>&1; export CODE=$?
check 'hold: --rebuild does not get past the marker either' bash -c '[ $CODE -ne 0 ] && grep -q "hold-game.txt" "$1" && ! grep -q "^make_game" "$2"' _ "$tmp/hold2.txt" "$log"
rm -f "$D/hold-game.txt"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/hold3.txt" 2>&1; export CODE=$?
check 'hold: without the marker the other patches build the game again, as before' bash -c '[ $CODE -eq 0 ] && grep -q "^make_game .* --out" "$1"' _ "$log"
# (the patch back under its name: one more build, so the game is as the tests below expect it)
mv "$D/longshot/patches/0000-renamed-for-test.patch" "$D/longshot/patches/$first"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/hold4.txt" 2>&1

# NVIDIA DLSS (#234): --dlss asks for NVIDIA's license once (a terminal only), data/dlss.txt keeps the answer, the game is
# built again with the SDK; --no-dlss takes it back. The game's stamp stays the release, pin and patches.
: >"$log"
bash "$kit/scripts/build.sh" --dlss </dev/null >"$tmp/dlss1.txt" 2>&1; export CODE=$?
check 'dlss: --dlss without a terminal asks nothing, builds nothing, says how' \
    bash -c '[ $CODE -ne 0 ] && grep -q "from a terminal" "$1" && [ ! -f "$2/dlss.txt" ] && ! grep -q "^make_game" "$3"' _ "$tmp/dlss1.txt" "$D" "$log"
stamp_before=$(cat "$D/game/coop-built-from.txt")
printf 'nvidia-license=accepted\n' >"$D/dlss.txt"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/dlss2.txt" 2>&1; export CODE=$?
check 'dlss: license accepted (data/dlss.txt): the game is built again with the SDK in data/work/ngx-sdk' \
    bash -c '[ $CODE -eq 0 ] && grep "^make_game" "$1" | grep -v -- --check | grep -q -- "--fetch-ngx-sdk --accept-nvidia-license .*ngx=$2/work/ngx-sdk" && compgen -G "$2/game/ngx/libnvidia-ngx-dlss.so.*" >/dev/null' _ "$log" "$D"
check 'dlss: the game stamp is still the release, pin and patches' [ "$(cat "$D/game/coop-built-from.txt")" = "$stamp_before" ]
: >"$log"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/dlss3.txt" 2>&1; export CODE=$?
check 'dlss: the next start builds nothing' bash -c '[ $CODE -eq 0 ] && grep -q "built already" "$1" && ! grep -q "^make_game" "$2"' _ "$tmp/dlss3.txt" "$log"
: >"$log"
bash "$kit/scripts/build.sh" --no-dlss </dev/null >"$tmp/dlss4.txt" 2>&1; export CODE=$?
check 'dlss: --no-dlss forgets the license, builds again without the SDK, NVIDIA'"'"'s runtime gone' \
    bash -c '[ $CODE -eq 0 ] && [ ! -f "$2/dlss.txt" ] && grep "^make_game" "$1" | grep -v -- --check | grep -q "ngx=-$" && ! grep -q -- --fetch-ngx-sdk "$1" && ! compgen -G "$2/game/ngx/libnvidia-ngx-dlss.so.*" >/dev/null' _ "$log" "$D"
: >"$log"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/dlss5.txt" 2>&1; export CODE=$?
check 'dlss: off, the next start builds nothing' bash -c '[ $CODE -eq 0 ] && grep -q "built already" "$1" && ! grep -q "^make_game" "$2"' _ "$tmp/dlss5.txt" "$log"

# AMD FSR 4 (#326): --fsr4 builds the game again with make_game.py --fsr (nothing of AMD's fetched on Linux, no license
# question), data/fsr4.txt keeps it; --no-fsr4 builds it again without. The game's stamp stays the release, pin and patches.
: >"$log"
bash "$kit/scripts/build.sh" --fsr4 </dev/null >"$tmp/fsr1.txt" 2>&1; export CODE=$?
check 'fsr4: --fsr4 builds the game again with --fsr, no runtime fetch, the mark there, data/fsr4.txt kept' \
    bash -c '[ $CODE -eq 0 ] && [ -f "$2/fsr4.txt" ] && grep "^make_game" "$1" | grep -v -- --check | grep -q -- " --fsr" && ! grep -q -- --fetch-fsr-runtime "$1" && [ -f "$2/game/.longshot_fsr" ] && grep -q "amd_fidelityfx_upscaler_vk.so" "$3"' _ "$log" "$D" "$tmp/fsr1.txt"
check 'fsr4: the game stamp is still the release, pin and patches' [ "$(cat "$D/game/coop-built-from.txt")" = "$stamp_before" ]
: >"$log"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/fsr2.txt" 2>&1; export CODE=$?
check 'fsr4: the next start builds nothing' bash -c '[ $CODE -eq 0 ] && grep -q "built already" "$1" && ! grep -q "^make_game" "$2"' _ "$tmp/fsr2.txt" "$log"
: >"$log"
bash "$kit/scripts/build.sh" --no-fsr4 </dev/null >"$tmp/fsr3.txt" 2>&1; export CODE=$?
check 'fsr4: --no-fsr4 forgets it, builds again without --fsr, the mark gone' \
    bash -c '[ $CODE -eq 0 ] && [ ! -f "$2/fsr4.txt" ] && grep "^make_game" "$1" | grep -v -- --check | grep -q -- "--out" && ! grep -q -- " --fsr" "$1" && [ ! -f "$2/game/.longshot_fsr" ]' _ "$log" "$D"
: >"$log"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/fsr4.txt" 2>&1; export CODE=$?
check 'fsr4: off, the next start builds nothing' bash -c '[ $CODE -eq 0 ] && grep -q "built already" "$1" && ! grep -q "^make_game" "$2"' _ "$tmp/fsr4.txt" "$log"

# pack-retry: the pack is made again on a start whenever it is missing, incomplete or from another tool, and the
# game file is looked for when it moved; a pack tool error is said and the start goes on.
P=$D/game/mods/contents/0400486024DEC000/coop-puppet
nup_was=$HOME/Downloads/'OoT [04004860224DEC000].nup'
printf '{"look_files": {"gear": "coop_look/gear.bin"}, "tunics": {"red": ["Tex/r.bntx.zs"]}}' >"$P/coop_puppet.json"
: >"$log"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/pack1.txt" 2>&1; export CODE=$?
check 'pack: an incomplete pack (gear.bin gone) is made again, said plainly' bash -c '[ $CODE -eq 0 ] && grep -q "incomplete (coop_look/gear.bin is missing)" "$1" && grep -q "^puppet_pack" "$2" && grep -q "Making the puppet pack" "$1"' _ "$tmp/pack1.txt" "$log"
rm -rf "$P"
mkdir -p "$HOME/Desktop/games"
mv "$nup_was" "$HOME/Desktop/games/"
printf 'manual' >"$HOME/Downloads/Manual.nup"   # (a .nup that is not the game: the check leaves it out)
: >"$log"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/pack2.txt" 2>&1; export CODE=$?
check 'pack: no pack and the .nup moved to the Desktop: found there, remembered, the pack made' bash -c '[ $CODE -eq 0 ] && grep -q "Found your game file: .*Desktop/games/OoT" "$1" && grep -q "Desktop/games/OoT" "$3" && grep -q "^puppet_pack --romfs .*Desktop/games/OoT" "$2"' _ "$tmp/pack2.txt" "$log" "$D/game-files.txt"
mkdir -p "$tmp/away/far/er" && mv "$HOME/Desktop/games/OoT [04004860224DEC000].nup" "$tmp/away/far/er/"   # (deeper than the search looks: 2 folders below a place)
# (only Manual.nup is left in the search's places: it is not the game, so it is not taken; no dumpcheck.py: nothing is)
rm -rf "$P"
: >"$log"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/pack3.txt" 2>&1; export CODE=$?
check 'pack: only a .nup that is not the game left: not taken, said, the start goes on (no prompt without a terminal)' bash -c '[ $CODE -eq 0 ] && grep -q "puppet pack was not made: your game file is not at" "$1" && ! grep -q "^puppet_pack" "$2" && ! grep -q Manual "$3"' _ "$tmp/pack3.txt" "$log" "$D/game-files.txt"
mv "$D/tools/puppet_pack/dumpcheck.py" "$tmp/dumpcheck.py"
printf 'nup' >"$HOME/Downloads/Unchecked.nup"
rm -rf "$P"; : >"$log"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/pack3b.txt" 2>&1; export CODE=$?
check 'pack: no dumpcheck.py: an unchecked .nup is never taken' bash -c '[ $CODE -eq 0 ] && ! grep -q "^puppet_pack" "$2" && ! grep -q Unchecked "$3"' _ "$tmp/pack3b.txt" "$log" "$D/game-files.txt"
mv "$tmp/dumpcheck.py" "$D/tools/puppet_pack/dumpcheck.py"
rm -f "$HOME/Downloads/Unchecked.nup" "$HOME/Downloads/Manual.nup"
mv "$tmp/away/far/er/OoT [04004860224DEC000].nup" "$nup_was"
printf '%s\n' "$nup_was" >"$D/game-files.txt"
cp "$D/tools/puppet_pack/build.py" "$tmp/build.py.good"
printf 'import sys\nprint("BuildError: Tex/x.bntx.zs: broken")\nsys.exit(1)\n' >"$D/tools/puppet_pack/build.py"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/pack4.txt" 2>&1; export CODE=$?
check 'pack: a pack tool error is said plainly and the start goes on, the next start tries again' bash -c '[ $CODE -eq 0 ] && grep -q "BuildError" "$1" && grep -q "could not be made (the lines above say why): the game starts" "$1" && [ ! -f "$2/.coop-stamp" ]' _ "$tmp/pack4.txt" "$P"
cp "$tmp/build.py.good" "$D/tools/puppet_pack/build.py"
: >"$log"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/pack5.txt" 2>&1; export CODE=$?
check 'pack: the tool fixed: the next start makes the pack' bash -c '[ $CODE -eq 0 ] && grep -q "^puppet_pack" "$2" && [ -f "$3/.coop-stamp" ]' _ "$tmp/pack5.txt" "$log" "$P"
# (review of row 210: the pack there is kept while a new one is made, so a make that fails puts it back, with its own
# stamp: the game keeps its pack, and the next start tries again)
printf 'import sys\nprint("BuildError: disk full")\nsys.exit(1)\n' >"$D/tools/puppet_pack/build.py"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/pack6.txt" 2>&1; export CODE=$?
check 'pack: a pack there and the tool fails: the pack from before stays (its own stamp), said plainly' \
    bash -c '[ $CODE -eq 0 ] && grep -q "BuildError: disk full" "$1" && grep -q "could not be made again (the lines above say why): the one from before stays" "$1" &&
        [ -f "$2/coop_puppet.json" ] && [ -f "$2/.coop-stamp" ]' _ "$tmp/pack6.txt" "$P"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/pack7.txt" 2>&1
check 'pack: still the broken tool: the next start tries again' bash -c 'grep -q "BuildError: disk full" "$1" && [ -f "$2/coop_puppet.json" ]' _ "$tmp/pack7.txt" "$P"
cp "$tmp/build.py.good" "$D/tools/puppet_pack/build.py"
: >"$log"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/pack8.txt" 2>&1; export CODE=$?
check 'pack: the tool back: the pack from before (made by this tool) is current again, not made again' \
    bash -c '[ $CODE -eq 0 ] && ! grep -q "^puppet_pack" "$2" && grep -q "puppet pack: built already" "$1"' _ "$tmp/pack8.txt" "$log"

# OoT Character Select by Snail (data/longshot/CHARACTER-SELECT.txt): fetched from his release onto the PC, never
# carried. Offline with his zip and characters.json already in data/builder/charsel (their SHA-256 match): no network.
# Owner, 0.11.9: every kit gets the Characters page (the default part); the NPC characters only on a yes (no terminal:
# no); his customizer is left out of his code patch.
CSR="$tmp/cs-rel/CS-v1/mods/OoT Character Select"
mkdir -p "$CSR/romfs/Model" "$CSR/romfs/Tex" "$CSR/romfs/UI" "$CSR/exefs" "$D/builder/charsel"
printf 'npc model' >"$CSR/romfs/Model/Player_Child_C000.Player_Child.bfres.zs"
printf 'link' >"$CSR/romfs/Model/Player_Child.Player_Child.bfres.zs"
printf 'tex' >"$CSR/romfs/Tex/Npc_A.bntx.zs"
printf 'link tex' >"$CSR/romfs/Tex/Mt_Vest_Player_Child_Ac1.bntx.zs"   # (row 242: Link's own, named by his Link model)
printf 'ui' >"$CSR/romfs/UI/LayoutArchiveCategory.Product.100.byml.zs"
# His code patch as IPS32: a kept record, one record in each customizer region his source names, a kept run record.
cs_ips() { "$py" -c '
import sys
regions = [0x804D756C, 0x8289D600, 0x832E1620, 0x832E39D0, 0x8103AE80, 0x83BCDC10, 0x83BCCE70]
skip = int(sys.argv[2])
out = bytearray(b"IPS32")
rec = lambda at, b: (at.to_bytes(4, "big") + len(b).to_bytes(2, "big") + b)
out += rec(0x14910, b"keep v1")
for i, a in enumerate(regions):
    if i != skip:
        out += rec(a - 0x8001FF00, b"\x01\x02\x03\x04")
out += bytes([0x00, 0x9B, 0x77, 0xB0, 0, 0, 0, 16, 0xAA]) + b"EEOF"
open(sys.argv[1], "wb").write(out)' "$1" "${2:--1}"; }
cs_ips "$CSR/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips"
cp "$CSR/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips" "$tmp/cs-his.ips"
printf 'install' >"$tmp/cs-rel/CS-v1/INSTALL.txt"
(cd "$tmp/cs-rel" && "$py" -c 'import os, zipfile
with zipfile.ZipFile("CS-v1.zip", "w") as z:
    for r, _, fs in os.walk("CS-v1"):
        for f in fs: z.write(os.path.join(r, f))')
cp "$tmp/cs-rel/CS-v1.zip" "$D/builder/charsel/CS-v1.zip"
printf '{"format": 1, "mod": "OoT Character Select", "characters": []}' >"$D/builder/charsel/characters.json"
cs_zsha=$(sha256sum "$D/builder/charsel/CS-v1.zip" | cut -d' ' -f1) cs_osha=$(sha256sum "$D/builder/charsel/characters.json" | cut -d' ' -f1)
cs_pin() { printf 'release=v1\nurl=https://example.invalid/cs\nzip=CS-v1.zip\nzip_sha256=%s\nzip_folder=CS-v1/mods/OoT Character Select\nfolder=OoT Character Select\noverlay_url=https://example.invalid/characters.json\noverlay_sha256=%s\nips_url=%s\nips_sha256=%s\n' \
    "$cs_zsha" "$cs_osha" "${1:-}" "${2:-}" >"$kit/data/longshot/CHARACTER-SELECT.txt"; }
cs_pin
rm -f "$D/character-select-answer.txt"
CS="$D/game/mods/OoT Character Select"
# (the kept records of an installed patch, one per line, and the whole of his own kept beside it)
cs_recs() { "$py" -c '
import sys
d = open(sys.argv[1], "rb").read(); o = 5; n = 0
assert d[:5] == b"IPS32"
while d[o:o + 4] != b"EEOF":
    k = int.from_bytes(d[o + 4:o + 6], "big"); o += 9 if k == 0 else 6 + k; n += 1
print(n)' "$1"; }
# review-geno-0118: the game build after the install fails -> the mods folder goes back to what the game was built
# with, one line says so, and the start goes on with the game as it was (not stopped).
stamp_was=$(cat "$D/game/coop-built-from.txt")
FAKE_BUILD_FAIL=1 OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs0.txt" 2>&1; export CODE=$?
check 'Character Select: a failed game build after the install takes it back out and the start goes on with the game as it was'     bash -c '[ $CODE -eq 0 ] && grep -q "NPC characters: press y to download them, n to skip: skipped for this start (no terminal); asked again next start" "$1" && grep -q "No answer: you play as Link this start, and the question comes back at the next start" "$1" && [ ! -e "$3/character-select-answer.txt" ] && grep -q "taken back out for now" "$1" && [ ! -e "$2" ] && [ ! -e "$3/game/mods/_OoT Character Select.none" ] && [ ! -e "$3/game/mods/_OoT Character Select.prev" ] &&
        [ "$(cat "$3/game/coop-built-from.txt")" = "$4" ]' _ "$tmp/build-cs0.txt" "$CS" "$D" "$stamp_was"
cp "$tmp/cs-rel/CS-v1.zip" "$D/builder/charsel/CS-v1.zip"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs1.txt" 2>&1; export CODE=$?
# (fix-snail-mod-not-downloaded-0142: the start above kept no answer (no terminal), so this one asks again and keeps none)
check 'Character Select: no answer -> the default part alone (the Characters page, Link), characters.json, stamped ui, credited, asked again, nothing kept' \
    bash -c '[ $CODE -eq 0 ] && [ -f "$2/romfs/UI/LayoutArchiveCategory.Product.100.byml.zs" ] && [ -f "$2/romfs/Model/Player_Child.Player_Child.bfres.zs" ] &&
        [ ! -e "$2/romfs/Model/Player_Child_C000.Player_Child.bfres.zs" ] && [ ! -e "$2/romfs/Tex/Npc_A.bntx.zs" ] && [ -f "$2/romfs/Tex/Mt_Vest_Player_Child_Ac1.bntx.zs" ] && [ -f "$2/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips" ] &&
        [ -f "$2/characters.json" ] && [ ! -e "$2/INSTALL.txt" ] && grep -q "^v1 .* ui cz4a$" "$2/coop-charsel.txt" && grep -q "belong to Nintendo" "$2/CREDITS-coop.txt" &&
        grep -q "NPC characters: press y to download them" "$1" && [ ! -e "$3/character-select-answer.txt" ] && [ ! -e "$3/builder/charsel/CS-v1.zip" ] && [ ! -e "$3/game/mods/coop-mods.list" ]' _ "$tmp/build-cs1.txt" "$CS" "$D"
# (the player's n, as the question keeps it: the starts below are not asked again)
printf 'no\n' >"$D/character-select-answer.txt"
export CS_RECS=$(cs_recs "$CS/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips")
check 'Character Select strip: the exefs patch keeps only the 2 records outside his customizer, his own whole beside it (outside exefs)' \
    bash -c '[ "$CS_RECS" = 2 ] && cmp -s "$1/coop-charsel-code.ips" "$2" && grep -q "keep v1" "$1/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips"' _ "$CS" "$tmp/cs-his.ips"
check 'Character Select: its code patch is in the game stamp (the build takes it in: patches 0034/0035)' grep -q 'exefs=OoT Character Select/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips:' "$D/game/coop-built-from.txt"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs2.txt" 2>&1
check 'Character Select: a built game confirms the change (no kept state left)' bash -c '[ ! -e "$1/_OoT Character Select.none" ] && [ ! -e "$1/_OoT Character Select.prev" ]' _ "$D/game/mods"
check 'Character Select: there already -> not asked again, nothing done' bash -c 'grep -q "Character Select v1 -> .*(there already)" "$1" && ! grep -q "NPC characters: press y" "$1"' _ "$tmp/build-cs2.txt"
# Turned on later: the default part cannot give the NPC part, so his release is used again.
printf 'character_select = yes\n' >>"$D/coop-options.ini"
cp "$tmp/cs-rel/CS-v1.zip" "$D/builder/charsel/CS-v1.zip"
: >"$log"; OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs3.txt" 2>&1; export CODE=$?
export CS_RECS=$(cs_recs "$CS/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips")
check 'Character Select: character_select = yes gets the NPC part too, his patch still stripped' \
    bash -c '[ $CODE -eq 0 ] && [ -f "$2/romfs/Model/Player_Child_C000.Player_Child.bfres.zs" ] && [ -f "$2/romfs/Tex/Npc_A.bntx.zs" ] && grep -q "^v1 .* full cz4a$" "$2/coop-charsel.txt" &&
        [ "$CS_RECS" = 2 ]' _ "$tmp/build-cs3.txt" "$CS"
check 'Character Select pack: UI-only -> full (NPC models put in) makes the puppet pack again' bash -c 'grep -q "^puppet_pack" "$1" && grep -q "models:" "$2/.coop-stamp"' _ "$log" "$P"
# Off again: from the copy there (no zip here, nothing downloaded): the NPC part out, the Characters page kept.
sed -i 's/^character_select = yes$/character_select = no/' "$D/coop-options.ini"
: >"$log"; OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs4.txt" 2>&1; export CODE=$?
check 'Character Select: character_select = no keeps the Characters page, takes the NPC part out, no download' \
    bash -c '[ $CODE -eq 0 ] && [ ! -e "$2/romfs/Model/Player_Child_C000.Player_Child.bfres.zs" ] && [ ! -e "$2/romfs/Tex/Npc_A.bntx.zs" ] && [ -f "$2/romfs/Tex/Mt_Vest_Player_Child_Ac1.bntx.zs" ] && [ -f "$2/romfs/UI/LayoutArchiveCategory.Product.100.byml.zs" ] &&
        grep -q "^v1 .* ui cz4a$" "$2/coop-charsel.txt" && grep -q "exefs=OoT Character Select/exefs/" "$3/game/coop-built-from.txt" && ! grep -q downloading "$1"' _ "$tmp/build-cs4.txt" "$CS" "$D"
# black-cs-01112: a hand copy beside the kit's (another name, or under contents/<title>, the emulators' place) puts a
# second code patch into the game: the start sets every such copy aside with '_' (the game and its build skip it).
for d in "$D/game/mods/contents/0400486024DEC000/OoT Character Select" "$D/game/mods/My CS"; do
    mkdir -p "$d/romfs/Sequence" "$d/exefs"; : >"$d/romfs/Sequence/CharacterMenu.module.ainb"
    printf 'IPS32EEOF' >"$d/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips"
done
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs5.txt" 2>&1; export CODE=$?
check 'Character Select copies: two hand copies beside the kit copy are set aside, said, one code patch left in the stamp' \
    bash -c '[ $CODE -eq 0 ] && [ -d "$2/contents/0400486024DEC000/_OoT Character Select/exefs" ] && [ -d "$2/_My CS/romfs" ] &&
        [ ! -e "$2/My CS" ] && [ ! -e "$2/contents/0400486024DEC000/OoT Character Select" ] && [ -d "$2/OoT Character Select/romfs" ] &&
        [ "$(grep -c "a second copy, mods/.* was set aside" "$1")" = 2 ] && ! grep -q "My CS/exefs" "$3/game/coop-built-from.txt"' _ "$tmp/build-cs5.txt" "$D/game/mods" "$D"
rm -rf "$D/game/mods/contents/0400486024DEC000/_OoT Character Select" "$D/game/mods/_My CS"
# (player report 210: the UI-only pack was kept in data/pack-variants when the full one was made: put back, not made)
check 'Character Select pack: full -> UI-only (NPC models taken out) puts the UI-only pack made before back (not made again)' \
    bash -c '! grep -q "^puppet_pack" "$1" && grep -q "puppet pack: the one made before for these characters is put back" "$2"' _ "$log" "$tmp/build-cs4.txt"
built_on=$(cat "$D/game/coop-built-from.txt")
# The mod switched off in the Mods tab, then on again: the pack and the game made the first time, put back the second.
printf 'coop-mods 1\noff OoT Character Select\n' >"$D/game/mods/coop-mods.list"; : >"$log"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs5.txt" 2>&1
check 'Character Select pack: switched off in the Mods tab makes the puppet pack again' bash -c 'grep -q "^puppet_pack" "$1" && grep -q "list:off" "$2/.coop-stamp"' _ "$log" "$P"
check 'Character Select game: switched off in the Mods tab: built without its code, the build before kept, the line says why' \
    bash -c 'grep -q "^make_game .*--out" "$1" && grep -q "Building the game: the mods. code patches changed" "$2" &&
        grep -q "is kept, so going back to these mods takes seconds" "$2" && [ -f "$(ls -1d "$3"/game-variants/*/ | head -n 1)stamp.txt" ]' _ "$log" "$tmp/build-cs5.txt" "$D"
# (on again as the Mods tab writes it: an "on" row, which the game reads as no row: the same stamp as before the switch)
printf 'coop-mods 1\non OoT Character Select\n' >"$D/game/mods/coop-mods.list"; : >"$log"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs6.txt" 2>&1
rm -f "$D/game/mods/coop-mods.list"
check 'Character Select pack: switched on again puts the pack made before back (not made again)' \
    bash -c '! grep -q "^puppet_pack" "$1" && grep -q "list:on" "$2/.coop-stamp" && grep -q "is put back (seconds" "$3"' _ "$log" "$P" "$tmp/build-cs6.txt"
check 'Character Select game: switched on again puts the build made before back (no make_game), with its stamp' \
    bash -c '! grep -q "^make_game" "$1" && grep -q "putting back the build made before with these mods" "$2" && [ "$(cat "$3/game/coop-built-from.txt")" = "$4" ] &&
        [ -x "$3/game/longshot" ] && [ -f "$3/game/image.bin" ] && ! ls "$3"/game/*.new >/dev/null 2>&1' _ "$log" "$tmp/build-cs6.txt" "$D" "$built_on"
: >"$log"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >/dev/null 2>&1
check 'Character Select pack: nothing changed -> the pack is not made again' bash -c '! grep -q "^puppet_pack" "$1"' _ "$log"
# A 0.11.8 copy (four-field stamp, his patch as it came): kept full, stripped in place, no download.
sed -i 's/^character_select = no$/character_select = yes/' "$D/coop-options.ini"
cp "$tmp/cs-rel/CS-v1.zip" "$D/builder/charsel/CS-v1.zip"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >/dev/null 2>&1
printf 'v1 %s %s -\n' "$cs_zsha" "$cs_osha" >"$CS/coop-charsel.txt"
rm -f "$CS/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips" "$CS/coop-charsel-code.ips"
cp "$tmp/cs-his.ips" "$CS/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs5.txt" 2>&1; export CODE=$?
export CS_RECS=$(cs_recs "$CS/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips")
check 'Character Select: a 0.11.8 full copy keeps its NPC part, his patch stripped, his own kept aside, no download' \
    bash -c '[ $CODE -eq 0 ] && [ -f "$2/romfs/Model/Player_Child_C000.Player_Child.bfres.zs" ] && grep -q "^v1 .* full cz4a$" "$2/coop-charsel.txt" &&
        [ "$CS_RECS" = 2 ] && cmp -s "$2/coop-charsel-code.ips" "$3" && ! grep -q downloading "$1"' _ "$tmp/build-cs5.txt" "$CS" "$tmp/cs-his.ips"
# launcher-clarity checks, in a copy of the kit (its Character Select, pack and game stamps are changed here; the checks
# below read the kit as it was).
kit_lc=$kit; rm -rf "$tmp/kit-lc"; cp -a "$kit" "$tmp/kit-lc"; kit=$tmp/kit-lc D=$tmp/kit-lc/data CS="$tmp/kit-lc/data/game/mods/OoT Character Select"
# launcher-clarity: no answer kept (a reinstalled kit) and the kit's copy there has the NPC part: kept, not asked.
sed -i '/^character_select = /d' "$D/coop-options.ini"; rm -f "$D/character-select-answer.txt"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs5k.txt" 2>&1; export CODE=$?
check 'Character Select: no answer kept, the NPC part there -> kept, not asked (a reinstall)' \
    bash -c '[ $CODE -eq 0 ] && grep -q "found in your game from before, kept" "$1" && ! grep -q "press y to download" "$1" && grep -qx yes "$3/character-select-answer.txt" &&
        grep -q "^v1 .* full cz4a$" "$2/coop-charsel.txt"' _ "$tmp/build-cs5k.txt" "$CS" "$D"
# reinstall-character-select.sh: the copy set aside, his zip fetched again (offline here: said), asked again.
printf 'character_select = yes\n' >>"$D/coop-options.ini"
bash "$kit/scripts/character-select.sh" reinstall >"$tmp/cs-re.txt" 2>&1; export CODE=$?
check 'reinstall-character-select.sh: says what the start does, the answer asked again (coop-options.ini line too)' \
    bash -c '[ $CODE -eq 0 ] && grep -q "downloaded and made again" "$1" && [ -f "$2/character-select-reinstall.txt" ] && [ ! -e "$2/character-select-answer.txt" ] &&
        grep -qx "character_select = ask" "$2/coop-options.ini"' _ "$tmp/cs-re.txt" "$D"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs5r.txt" 2>&1; export CODE=$?
check 'reinstall-character-select.sh: the start sets the copy aside, removes the zip (fetched again), asks again' \
    bash -c '[ $CODE -eq 0 ] && [ ! -e "$2/character-select-reinstall.txt" ] && [ ! -e "$2/builder/charsel/CS-v1.zip" ] && grep -q "press y to download them" "$1" &&
        ! grep -q "found in your game from before" "$1" && grep -q offline "$1"' _ "$tmp/build-cs5r.txt" "$D"
# (fix-snail-mod-not-downloaded-0142: no terminal is no answer: the ask line stays and the next start asks again; an
# ask line is never "found, kept". review-pool-b2, an answer replacing the ask line: launch_test.ps1 with a key.)
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs5r2.txt" 2>&1
check 'reinstall-character-select.sh: no answer keeps ask in coop-options.ini; the next start asks again'     bash -c 'grep -qx "character_select = ask" "$2/coop-options.ini" && grep -q "press y to download them" "$1" && ! grep -q "found in your game from before" "$1" && [ ! -e "$2/character-select-answer.txt" ]' _ "$tmp/build-cs5r2.txt" "$D"
sed -i 's/^character_select = .*/character_select = yes/' "$D/coop-options.ini"
cp "$tmp/cs-rel/CS-v1.zip" "$D/builder/charsel/CS-v1.zip"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >/dev/null 2>&1
check 'reinstall-character-select.sh: with his zip, the next start makes it again' grep -q "^v1 .* full cz4a$" "$CS/coop-charsel.txt"
sed -i 's/^character_select = .*/character_select = ask/' "$D/coop-options.ini"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs5a.txt" 2>&1
# (fix-snail-mod-not-downloaded-0142: no terminal is no answer, so the ask line stays for the next start)
check 'Character Select: an ask line by hand asks even with the NPC part there (not "found, kept"); no answer keeps the ask line'     bash -c 'grep -q "press y to download them" "$1" && ! grep -q "found in your game from before" "$1" && grep -qx "character_select = ask" "$2/coop-options.ini"' _ "$tmp/build-cs5a.txt" "$D"
sed -i 's/^character_select = .*/character_select = yes/' "$D/coop-options.ini"
cp "$tmp/cs-rel/CS-v1.zip" "$D/builder/charsel/CS-v1.zip"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >/dev/null 2>&1
# owner5b 1 (fix-owner5b-u3): the last game picked an NPC character and showed Link (the module's note): no key downloads
# them. The prompts run here with kit_tty forced on in this kit copy: no input is "no key", a piped letter is that key.
cp "$kit/scripts/lib.sh" "$tmp/lib-lc.sh"
note="$D/game/mods/coop-charsel-wanted.txt"
cs_want() { printf 'coop-charsel-wanted 1\npick 2\n' >"$note"; }
cs_no() { sed -i 's/^character_select = .*/character_select = no/' "$D/coop-options.ini"; cp "$tmp/cs-rel/CS-v1.zip" "$D/builder/charsel/CS-v1.zip"; }
cs_no; cs_want
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-w0.txt" 2>&1
check 'owner5b 1: no terminal: nothing asked, the note kept for a start that can ask' \
    bash -c '[ -f "$2" ] && grep -q "last game picked character 2" "$1" && grep -qx "character_select = no" "$3/coop-options.ini"' _ "$tmp/build-w0.txt" "$note" "$D"
printf '\nkit_tty() { true; }\n' >>"$kit/scripts/lib.sh"
printf 'n' | OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" >"$tmp/build-w1.txt" 2>&1
check 'owner5b 1: off, wanted: n starts without them, the note goes' \
    bash -c 'grep -q "n: the game starts without them" "$1" && [ ! -e "$2" ] && grep -qx "character_select = no" "$3/coop-options.ini"' _ "$tmp/build-w1.txt" "$note" "$D"
cs_no; cs_want
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-w2.txt" 2>&1
check 'owner5b 1: off, wanted: no key downloads them, the note goes' \
    bash -c 'grep -q "press n within 15 s to start without them" "$1" && [ ! -e "$2" ] && grep -qx "character_select = yes" "$3/coop-options.ini" && grep -q "^v1 .* full cz4a$" "$4/coop-charsel.txt"' _ "$tmp/build-w2.txt" "$note" "$D" "$CS"
sed -i 's/^character_select = .*/character_select = ask/' "$D/coop-options.ini"; cp "$tmp/cs-rel/CS-v1.zip" "$D/builder/charsel/CS-v1.zip"; cs_want
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-w3.txt" 2>&1
check 'owner5b 1: the question, wanted: no key is yes, the note goes' \
    bash -c 'grep -q "s: download)" "$1" && [ ! -e "$2" ] && grep -qx "character_select = yes" "$3/coop-options.ini"' _ "$tmp/build-w3.txt" "$note" "$D"
sed -i 's/^character_select = .*/character_select = ask/' "$D/coop-options.ini"; cp "$tmp/cs-rel/CS-v1.zip" "$D/builder/charsel/CS-v1.zip"; cs_want
printf 'n' | OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" >"$tmp/build-w4.txt" 2>&1
check 'owner5b 1: the question, wanted: n is still no' \
    bash -c '[ ! -e "$2" ] && grep -qx "character_select = no" "$3/coop-options.ini"' _ "$tmp/build-w4.txt" "$note" "$D"
# fix-snail-mod-not-downloaded-0142 (owner, rc-0141-3: a start whose window never got the keys kept 'no' for good): the
# question with a terminal, nothing wanted, no key in time: no answer kept, the ask line stays, asked again next start.
sed -i 's/^character_select = .*/character_select = ask/' "$D/coop-options.ini"; cp "$tmp/cs-rel/CS-v1.zip" "$D/builder/charsel/CS-v1.zip"; rm -f "$note" "$D/character-select-answer.txt"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-w4n.txt" 2>&1
check 'question, no key in time: nothing kept (ask stays), said, asked again next start' \
    bash -c 'grep -q "s: skip this start, asked again next start)" "$1" && grep -q "No answer: you play as Link this start" "$1" && grep -qx "character_select = ask" "$2/coop-options.ini" && [ ! -e "$2/character-select-answer.txt" ]' _ "$tmp/build-w4n.txt" "$D"
cs_no; printf 'something else\npick 2\n' >"$note"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-w5.txt" 2>&1
check 'owner5b 1: a note with another head is not one' \
    bash -c '! grep -q "last game picked character" "$1" && grep -qx "character_select = no" "$2/coop-options.ini"' _ "$tmp/build-w5.txt" "$D"
# fix-linux-build-ngx-sdk-0144: --dlss shows NVIDIA's license at the pinned Longshot's commit: scripts/fetch.py's
# DLSS_COMMIT (v3.2.0 and later, no ngx_sdk.py), else the older scripts/ngx_sdk.py's COMMIT, else main. n accepts nothing.
rm -f "$D/dlss.txt" "$D/builder/source/scripts/fetch.py" "$D/builder/source/scripts/ngx_sdk.py"; mkdir -p "$D/builder/source/scripts"
printf 'DLSS_COMMIT = "%s"\nFSR_COMMIT = "%s"\n' "$(printf 'cd%.0s' {1..20})" "$(printf 'ef%.0s' {1..20})" >"$D/builder/source/scripts/fetch.py"
printf 'n\n' | OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" --dlss >"$tmp/dlss-l1.txt" 2>&1
check "dlss: the license link is the pinned fetch.py's DLSS_COMMIT (Longshot v3.2.0 has no ngx_sdk.py); n keeps nothing" \
    bash -c 'grep -q "NVIDIA/DLSS/blob/$(printf "cd%.0s" {1..20})/LICENSE.txt" "$1" && grep -q "license not accepted" "$1" && [ ! -f "$2/dlss.txt" ]' _ "$tmp/dlss-l1.txt" "$D"
rm -f "$D/builder/source/scripts/fetch.py"; printf 'COMMIT = "%s"   # (v1)\n' "$(printf 'ab%.0s' {1..20})" >"$D/builder/source/scripts/ngx_sdk.py"
printf 'n\n' | OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" --dlss >"$tmp/dlss-l2.txt" 2>&1
check "dlss: an older pin's scripts/ngx_sdk.py COMMIT still names the link" bash -c 'grep -q "NVIDIA/DLSS/blob/$(printf "ab%.0s" {1..20})/LICENSE.txt" "$1"' _ "$tmp/dlss-l2.txt"
rm -f "$D/builder/source/scripts/ngx_sdk.py"
printf 'n\n' | OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" --dlss >"$tmp/dlss-l3.txt" 2>&1
check 'dlss: neither file: the license in NVIDIA'"'"'s repository (main)' grep -q 'NVIDIA/DLSS/blob/main/LICENSE.txt' "$tmp/dlss-l3.txt"
rm -f "$note"; cp "$tmp/lib-lc.sh" "$kit/scripts/lib.sh"
sed -i 's/^character_select = .*/character_select = yes/' "$D/coop-options.ini"; cp "$tmp/cs-rel/CS-v1.zip" "$D/builder/charsel/CS-v1.zip"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >/dev/null 2>&1
# uninstall-character-select.sh: off; the start takes the kit's copy out, later starts leave it out.
bash "$kit/scripts/character-select.sh" uninstall >"$tmp/cs-un.txt" 2>&1; export CODE=$?
check 'uninstall-character-select.sh: the answer is off (coop-options.ini line too), says how to put it back' \
    bash -c '[ $CODE -eq 0 ] && grep -q "reinstall-character-select.sh does that" "$1" && grep -qx off "$2/character-select-answer.txt" && grep -qx "character_select = off" "$2/coop-options.ini"' _ "$tmp/cs-un.txt" "$D"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs5u.txt" 2>&1; export CODE=$?
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs5u2.txt" 2>&1
check 'uninstall-character-select.sh: the start takes it out and builds without it; the next start does not put it back' \
    bash -c '[ $CODE -eq 0 ] && grep -q "uninstalled now" "$1" && grep -q "Character Select: uninstalled. To put it back" "$2" && [ ! -e "$3" ] &&
        ! grep -q "exefs=OoT Character Select/" "$4/game/coop-built-from.txt" && [ ! -e "$4/game/mods/_OoT Character Select.prev" ]' _ "$tmp/build-cs5u.txt" "$tmp/build-cs5u2.txt" "$CS" "$D"
sed -i 's/^character_select = off$/character_select = yes/' "$D/coop-options.ini"
cp "$tmp/cs-rel/CS-v1.zip" "$D/builder/charsel/CS-v1.zip"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >/dev/null 2>&1
check 'Character Select: back on after the uninstall checks' grep -q "^v1 .* full cz4a$" "$CS/coop-charsel.txt"
kit=$kit_lc D=$kit_lc/data CS="$kit_lc/data/game/mods/OoT Character Select"; rm -rf "$tmp/kit-lc"
# A newer patch of his laid out otherwise (no record at cz_head): refused, the copy there kept as it was.
cs_ips "$D/builder/charsel/code.ips" 0
cs_pin https://example.invalid/code.ips "$(sha256sum "$D/builder/charsel/code.ips" | cut -d' ' -f1)"
cp "$tmp/cs-rel/CS-v1.zip" "$D/builder/charsel/CS-v1.zip"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs6.txt" 2>&1; export CODE=$?
check 'Character Select strip: a patch without a customizer region is refused, the copy there kept' \
    bash -c '[ $CODE -eq 0 ] && grep -q "nothing at cz_head" "$1" && grep -q "^v1 .* - full cz4a$" "$2/coop-charsel.txt"' _ "$tmp/build-cs6.txt" "$CS"
cs_pin
# A copy the player put in by hand (no stamp) is never touched.
rm -f "$CS/coop-charsel.txt"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs7.txt" 2>&1
check 'Character Select: the player'"'"'s own copy is used as it is' bash -c 'grep -q "your own copy" "$1" && [ -f "$2/romfs/Tex/Npc_A.bntx.zs" ]' _ "$tmp/build-cs7.txt" "$CS"
rm -rf "$CS"
sed -i '/^character_select = /d' "$D/coop-options.ini"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >/dev/null 2>&1   # (the game built again without it)
rm -f "$kit/data/longshot/CHARACTER-SELECT.txt" "$D/character-select-answer.txt"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-cs8.txt" 2>&1; export CODE=$?
check 'Character Select: a kit without CHARACTER-SELECT.txt asks nothing and fetches nothing' bash -c '[ $CODE -eq 0 ] && ! grep -q "Character Select" "$1"' _ "$tmp/build-cs8.txt"

# Character Select v0.2.2 (snaildev99): the pin's tool_folder, the zip's build-from-your-game, makes the mod's game-derived
# files from data/game/romfs with the kit's Python. A fake player.py stands in: it writes Model/Made_By_Tool.bin holding
# its arguments, says a warning on stderr, and exits 1 (its last line is the reason) when FAKE_TOOL_FAIL is set.
T2="$tmp/cs-rel2/CS-v2"
mkdir -p "$T2/mods/OoT Character Select/romfs/UI" "$T2/mods/OoT Character Select/romfs/Model" "$T2/mods/OoT Character Select/exefs" "$T2/build-from-your-game"
printf 'ui' >"$T2/mods/OoT Character Select/romfs/UI/LayoutArchiveCategory.Product.100.byml.zs"
printf 'link' >"$T2/mods/OoT Character Select/romfs/Model/Player_Child.Player_Child.bfres.zs"
cp "$tmp/cs-his.ips" "$T2/mods/OoT Character Select/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips"
cat >"$T2/build-from-your-game/player.py" <<'PYEOF'
import os, sys
a = sys.argv
mod = a[a.index("--mod") + 1]
rom = a[a.index("--romfs") + 1]
sys.stderr.write("player.py:11: SyntaxWarning: invalid escape sequence\n")
if not os.path.isfile(os.path.join(rom, "Pack", "ZsDic.pack.zs")):
    sys.exit("not the game's RomFS folder")
if os.environ.get("FAKE_TOOL_FAIL"):
    print("2287 files could not be made; the mod is not complete.", flush=True)
    sys.stderr.write("lib/astc.py:40: DeprecationWarning: old call\n  x = y\n")   # (a warning AFTER the last stdout line: never the reason)
    sys.stderr.flush(); import time; time.sleep(0.5)
    sys.exit(1)
if os.environ.get("FAKE_TOOL_HANG"):
    import subprocess, time
    c = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(600)"])   # (a worker: must go with it)
    open(os.environ["FAKE_TOOL_HANG"], "w").write(str(c.pid))
    print("Making 2287 files", flush=True)
    time.sleep(600)
if os.environ.get("FAKE_TOOL_GONE"):   # (row 280: a pack naming a file its recipes list but it did not make)
    os.makedirs(os.path.join(mod, "romfs", "Pack", "Actor"), exist_ok=True)
    open(os.path.join(mod, "romfs", "Pack", "Actor", "Player_Adult.pack.zs"), "w").write("pack: Model/Gone_Skel.Skeleton.bfres")
    open(os.path.join(mod, "romfs", "Pack", "Actor", "Player_Child.pack.zs"), "w").write("pack: Model/Made_By_Tool")
    open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "recipes.json"), "w").write(
        '{"files": [{"path": "Model/Gone_Skel.Skeleton.bfres.zs"}, {"path": "Model/Made_By_Tool.bin"}]}')
os.makedirs(os.path.join(mod, "romfs", "Model"), exist_ok=True)
open(os.path.join(mod, "romfs", "Model", "Made_By_Tool.bin"), "w").write(" ".join(a[1:]))
print("Done: 1 file. The mod folder is ready.")
PYEOF
(cd "$tmp/cs-rel2" && "$py" -c 'import os, zipfile
with zipfile.ZipFile("CS-v2.zip", "w") as z:
    for r, _, fs in os.walk("CS-v2"):
        for f in fs: z.write(os.path.join(r, f))')
cs2_zsha=$(sha256sum "$tmp/cs-rel2/CS-v2.zip" | cut -d' ' -f1)
cs2_pin() { printf 'release=v2\nurl=https://example.invalid/cs\nzip=CS-v2.zip\nzip_sha256=%s\nzip_folder=CS-v2/mods/OoT Character Select\ntool_folder=%s\nfolder=OoT Character Select\noverlay_url=https://example.invalid/characters.json\noverlay_sha256=%s\n' \
    "$cs2_zsha" "${1:-CS-v2/build-from-your-game}" "$cs_osha" >"$kit/data/longshot/CHARACTER-SELECT.txt"; }
cs2_zip() { cp "$tmp/cs-rel2/CS-v2.zip" "$D/builder/charsel/CS-v2.zip"; }
rm -rf "$D/game/romfs" "$CS" "$D/builder/charsel/tool" "$D/builder/charsel/tool-pending"; rm -f "$D/character-select-answer.txt"
cs2_pin; cs2_zip
# No game RomFS yet (a first start: the game is built after this step): nothing of the mod goes in (no half mod: its code patch
# alone would build into the game without its menus, tables and models), one line says it comes at the next start.
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-t1.txt" 2>&1; export CODE=$?
check 'Character Select tool: no game RomFS yet -> nothing of the mod is put in (no half mod), one line says it comes at the next start' \
    bash -c '[ $CODE -eq 0 ] && [ ! -e "$2" ] && [ ! -e "$3/builder/charsel/tool" ] && grep -q "put in at the next start" "$1" && ! grep -q "was not installed" "$1" && ! grep -q "press y to download" "$1"' _ "$tmp/build-t1.txt" "$CS" "$D"
# The game RomFS is there (the build made it): the next start puts the mod in with its files made in the same step, ui part: --exclude given.
mkdir -p "$D/game/romfs/Pack" && : >"$D/game/romfs/Pack/ZsDic.pack.zs"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-t2.txt" 2>&1; export CODE=$?
check 'Character Select tool: the RomFS there -> the mod goes in with its files made (ui part: --exclude), the tool is cleaned up' \
    bash -c '[ $CODE -eq 0 ] && [ -f "$2/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips" ] && grep -q -- "--exclude" "$2/romfs/Model/Made_By_Tool.bin" && grep -qF -- "^Tex/(?![^/]*_Player_|Angin_Tile_)" "$2/romfs/Model/Made_By_Tool.bin" && grep -q -- "--romfs .*/game/romfs --mod" "$2/romfs/Model/Made_By_Tool.bin" &&
        [ ! -e "$3/builder/charsel/tool" ]' _ "$tmp/build-t2.txt" "$CS" "$D"
# One NPC rule: the --exclude build.sh passed (its NPC_RULE, the one npc() uses) is kit-paths.ps1's $KitCharselToolExclude.
winrule=$(sed -n "s/^\$KitCharselToolExclude = '\(.*\)'\$/\1/p" "$repo/tools/release/kit/scripts/kit-paths.ps1")
check 'Character Select tool: the Linux --exclude (NPC_RULE) is the Windows rule ($KitCharselToolExclude)' \
    bash -c 'a=$(cat "$2/romfs/Model/Made_By_Tool.bin") && [ -n "$1" ] && [ "${a##*--exclude }" = "$1" ]' _ "$winrule" "$CS"
# A tool that fails (a game of another version): the exit code decides, its last line and a clear sentence are shown, nothing of the mod put in.
rm -rf "$CS"; cs2_zip
FAKE_TOOL_FAIL=1 OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-t3.txt" 2>&1; export CODE=$?
check 'Character Select tool: a failing tool (exit 1) -> not installed, its last line and the other-version sentence shown, the start goes on' \
    bash -c '[ $CODE -eq 0 ] && [ ! -e "$2" ] && grep -q "Character Select was not installed: making its files from your game failed (2287 files could not be made" "$1" && grep -q "refused file by file" "$1"' _ "$tmp/build-t3.txt" "$CS"
# A tool that hangs (writes nothing, a worker of its own): stopped at the idle limit with its process group, not installed,
# the reason says it stopped answering, the start goes on.
# (A worker that is ended but not yet collected, state Z, counts as gone: in a container whose first process collects nobody
# it stays like that, and kill -0 still finds it.)
rm -rf "$CS"; cs2_zip
t0=$SECONDS
FAKE_TOOL_HANG="$tmp/hang-child.pid" CHARSEL_TOOL_IDLE=3 OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-t3h.txt" 2>&1; export CODE=$?
export TOOK=$((SECONDS - t0))
check 'Character Select tool: a hanging tool -> stopped at the idle limit with its worker, not installed, the reason says so, the start goes on'     bash -c '[ $CODE -eq 0 ] && [ ! -e "$2" ] && [ $TOOK -lt 120 ] && [ -s "$3" ] && { ! kill -0 "$(cat "$3")" 2>/dev/null || grep -q "^State:[[:space:]]*Z" "/proc/$(cat "$3")/status" 2>/dev/null; } &&
        grep -q "Character Select was not installed: making its files from your game was stopped (it wrote nothing for 3 s): its tool stopped answering" "$1"' _ "$tmp/build-t3h.txt" "$CS" "$tmp/hang-child.pid"
[ -s "$tmp/hang-child.pid" ] && kill "$(cat "$tmp/hang-child.pid")" 2>/dev/null || true
# The RomFS there from the start (every start after the first): made while the mod goes in, full part with a yes (no --exclude).
rm -rf "$CS"; cs2_zip; printf 'character_select = yes\n' >>"$D/coop-options.ini"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-t4.txt" 2>&1; export CODE=$?
check 'Character Select tool: the RomFS there at the install -> made at once, full part gets no --exclude' \
    bash -c '[ $CODE -eq 0 ] && [ -f "$2/romfs/Model/Made_By_Tool.bin" ] && ! grep -q -- "--exclude" "$2/romfs/Model/Made_By_Tool.bin" && grep -q "^v2 .* full cz4a$" "$2/coop-charsel.txt" && [ ! -e "$3/builder/charsel/tool" ]' _ "$tmp/build-t4.txt" "$CS" "$D"
# Row 280: a kept file naming a file of the release neither the part nor the game has (the tool's recipes list
# Model/Gone_Skel.Skeleton, which it did not make) is left out, so the game's own is used; coop-fallback.txt holds the
# module's line, the start says it, the release's files are listed.
rm -rf "$CS"; cs2_zip
FAKE_TOOL_GONE=1 OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-t4g.txt" 2>&1; export CODE=$?
check 'Character Select part check (row 280): a pack naming a released file neither the part nor the game has is left out, coop-fallback.txt + the start line say so, the release listed'     bash -c '[ $CODE -eq 0 ] && [ ! -e "$2/romfs/Pack/Actor/Player_Adult.pack.zs" ] && [ -f "$2/romfs/Pack/Actor/Player_Child.pack.zs" ] &&
        grep -q "^Character Select: the game.s own Player_Adult used" "$2/coop-fallback.txt" && grep -q "Note: Character Select: the game.s own Player_Adult used" "$1" &&
        grep -qx "Model/Gone_Skel.Skeleton.bfres.zs" "$2/coop-release-files.txt" && grep -qx "Pack/Actor/Player_Adult.pack.zs" "$2/coop-left-out.txt"' _ "$tmp/build-t4g.txt" "$CS"
# A tool_folder that leaves the zip is refused.
rm -rf "$CS"; cs2_zip; cs2_pin 'CS-v2/../x'
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-t5.txt" 2>&1
check 'Character Select tool: a tool_folder with .. is refused' bash -c 'grep -q "not a folder of the zip" "$1" && [ ! -e "$2" ]' _ "$tmp/build-t5.txt" "$CS"
rm -rf "$CS" "$D/game/romfs"; sed -i '/^character_select = /d' "$D/coop-options.ini"
cs_pin

# The randomizer the kit brings (data/longshot/OOTRR.txt): fetched and unpacked into data/game/tools/ootrr.
mkdir -p "$tmp/ootrr-rel/ootrr-0.5.0-linux-x86_64"
printf '#!/bin/sh\necho ootrr\n' >"$tmp/ootrr-rel/ootrr-0.5.0-linux-x86_64/ootrr"
printf 'GPL\n' >"$tmp/ootrr-rel/ootrr-0.5.0-linux-x86_64/LICENSE"
tar -czf "$tmp/ootrr-rel/OOTRR-test-linux.tar.gz" -C "$tmp/ootrr-rel" ootrr-0.5.0-linux-x86_64
o_sha=$(sha256sum "$tmp/ootrr-rel/OOTRR-test-linux.tar.gz" | cut -d' ' -f1)
printf 'release=v0.5.0\nurl=%s\nlinux=OOTRR-test-linux.tar.gz\nlinux_sha256=%s\n' "$tmp/ootrr-rel" "$o_sha" >"$kit/data/longshot/OOTRR.txt"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-o1.txt" 2>&1; export CODE=$?
check 'build: the kit'"'"'s OOTRR is put in data/game/tools/ootrr, runnable, with its licence' \
    bash -c '[ $CODE -eq 0 ] && [ -x "$1/game/tools/ootrr/ootrr" ] && [ -f "$1/game/tools/ootrr/LICENSE" ] && grep -q "randomizer: OOTRR v0.5.0" "$2"' _ "$D" "$tmp/build-o1.txt"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-o2.txt" 2>&1
check 'build: OOTRR there already is kept' has "$tmp/build-o2.txt" 'there already'
rm -rf "$D/game/tools/ootrr"
printf 'release=v0.5.0\nurl=%s\nlinux=OOTRR-test-linux.tar.gz\nlinux_sha256=%s\n' "$tmp/ootrr-rel" "$(printf '0%.0s' {1..64})" >"$kit/data/longshot/OOTRR.txt"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-o3.txt" 2>&1; export CODE=$?
check 'build: an OOTRR whose SHA-256 differs only warns, and is not put in' \
    bash -c '[ $CODE -eq 0 ] && grep -q "SHA-256 differs" "$1" && [ ! -e "$2/game/tools/ootrr/ootrr" ]' _ "$tmp/build-o3.txt" "$D"
# No internet (OOT_COOP_OFFLINE=1): the OOTRR tarball already downloaded and matching its SHA-256 still goes in;
# without one there is no download try, one 'offline' line, and the start goes on.
printf 'release=v0.5.0\nurl=https://example.invalid/ootrr\nlinux=OOTRR-test-linux.tar.gz\nlinux_sha256=%s\n' "$o_sha" >"$kit/data/longshot/OOTRR.txt"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-o4.txt" 2>&1; export CODE=$?
check 'build offline: the OOTRR tarball already here (its SHA-256 matched) is put in, no download' \
    bash -c '[ $CODE -eq 0 ] && [ -x "$1/game/tools/ootrr/ootrr" ] && ! grep -q downloading "$2"' _ "$D" "$tmp/build-o4.txt"
# Another OOTRR release (0.5.0 -> 0.6.0): the built seeds and their seed files go (the game makes them again with
# it); another mod, a folder with no coop-seed.txt and a seed put in by hand (no coop-rando.txt) stay. The same
# release again removes nothing.
mkdir -p "$D/game/mods/randomizer-EF" "$D/game/mods/randomizer-half" "$D/game/mods/oot-remake-randomizer" "$D/game/mods/hd/romfs" "$D/game/mods/randomizer-IJ"
echo EF >"$D/game/mods/randomizer-EF/coop-seed.txt" && echo default >"$D/game/mods/randomizer-EF/coop-rando.txt"
echo IJ >"$D/game/mods/randomizer-IJ/coop-seed.txt"
echo '{}' >"$D/game/mods/oot-remake-randomizer/randomizer-EF.ootrr"
echo chests >"$D/game/mods/oot-remake-randomizer/randomizer-EF.spoiler.txt"
# (row 474: a tab seed copied from another PC, coop-rando.txt but no seed file here: kept untouched and marked)
mkdir -p "$D/game/mods/randomizer-CP-full_open-1234" && echo CP >"$D/game/mods/randomizer-CP-full_open-1234/coop-seed.txt"
echo full_open >"$D/game/mods/randomizer-CP-full_open-1234/coop-rando.txt" && echo 'cp chests' >"$D/game/mods/randomizer-CP-full_open-1234/spoiler.txt"
printf 'release=v0.6.0\nurl=https://example.invalid/ootrr\nlinux=OOTRR-test-linux.tar.gz\nlinux_sha256=%s\n' "$o_sha" >"$kit/data/longshot/OOTRR.txt"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-o6.txt" 2>&1; export CODE=$?
check 'build: another OOTRR release removes the built seeds (the game makes them again), keeps the rest' \
    bash -c '[ $CODE -eq 0 ] && grep -q "seed randomizer-EF removed for OOTRR v0.6.0" "$1" && [ ! -e "$2/game/mods/randomizer-EF" ] && [ ! -e "$2/game/mods/oot-remake-randomizer/randomizer-EF.ootrr" ] && [ ! -e "$2/game/mods/oot-remake-randomizer/randomizer-EF.spoiler.txt" ] && [ -d "$2/game/mods/randomizer-half" ] && [ -d "$2/game/mods/hd/romfs" ] && [ -f "$2/game/mods/randomizer-IJ/coop-seed.txt" ]' _ "$tmp/build-o6.txt" "$D"
check 'build (row 474): another OOTRR release keeps a copied seed without its seed file here, untouched, marked, said' \
    bash -c 'c=$2/game/mods/randomizer-CP-full_open-1234; grep -q "seed randomizer-CP-full_open-1234 kept (made with OOTRR v0.5.0, and this PC has no seed file to make it again with v0.6.0).*type its seed CP in Mods > Randomizer" "$1" &&
        ! grep -q "randomizer-CP.*removed" "$1" && [ "$(cat "$c/spoiler.txt")" = "cp chests" ] && [ "$(cat "$c/coop-rando.txt")" = full_open ] && [ -f "$c/coop-seed-kept.txt" ] && [ ! -s "$c/coop-seed-kept.txt" ]' _ "$tmp/build-o6.txt" "$D"
rm -rf "$D/game/mods/randomizer-CP-full_open-1234"
rm -rf "$D/game/mods/randomizer-IJ"
mkdir -p "$D/game/mods/randomizer-GH" && echo GH >"$D/game/mods/randomizer-GH/coop-seed.txt"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-o7.txt" 2>&1
check 'build: the same OOTRR release again keeps the seeds' bash -c '[ -f "$1/game/mods/randomizer-GH/coop-seed.txt" ] && ! grep -q "removed for OOTRR" "$2"' _ "$D" "$tmp/build-o7.txt"
check 'build: a set-up OOTRR says ok in data/game/tools/ootrr-setup.txt' grep -qx 'ok v0.6.0' "$D/game/tools/ootrr-setup.txt"
# A new OOTRR release that does not run here (player report 2026-11-19: the old way deleted tools/ootrr first, so any
# failure after it left the game with none): unpacked beside the old one and tried; the old OOTRR, its stamp and the
# seeds stay, nothing half-made is left, and ootrr-setup.txt says why (the game's chat shows it).
mkdir -p "$tmp/ootrr-bad/ootrr-0.7.0-linux-x86_64"
printf '#!/bin/sh\nexit 3\n' >"$tmp/ootrr-bad/ootrr-0.7.0-linux-x86_64/ootrr"
tar -czf "$D/builder/OOTRR-bad-linux.tar.gz" -C "$tmp/ootrr-bad" ootrr-0.7.0-linux-x86_64
b_sha=$(sha256sum "$D/builder/OOTRR-bad-linux.tar.gz" | cut -d' ' -f1)
printf 'release=v0.7.0\nurl=https://example.invalid/ootrr\nlinux=OOTRR-bad-linux.tar.gz\nlinux_sha256=%s\n' "$b_sha" >"$kit/data/longshot/OOTRR.txt"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-o8.txt" 2>&1; export CODE=$?
check 'build: an OOTRR that does not run keeps the old one and its seeds, says why, leaves nothing half-made' \
    bash -c '[ $CODE -eq 0 ] && grep -q "did not run here" "$1" && [ -x "$2/game/tools/ootrr/ootrr" ] && grep -q "^v0.6.0 " "$2/game/tools/ootrr/coop-ootrr.txt" && [ -f "$2/game/mods/randomizer-GH/coop-seed.txt" ] && [ ! -e "$2/game/tools/ootrr.new" ] && [ ! -e "$2/game/tools/ootrr.old" ] && grep -q "^failed v0.7.0: ootrr did not run here" "$2/game/tools/ootrr-setup.txt"' _ "$tmp/build-o8.txt" "$D"
# A swap stopped between its two moves (tools/ootrr.old, no tools/ootrr): the old folder goes back first.
mv "$D/game/tools/ootrr" "$D/game/tools/ootrr.old"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-o9.txt" 2>&1
check 'build: a stopped OOTRR swap is put back' bash -c '[ -x "$1/game/tools/ootrr/ootrr" ] && [ ! -e "$1/game/tools/ootrr.old" ]' _ "$D"
rm -f "$D/builder/OOTRR-bad-linux.tar.gz"
printf 'release=v0.6.0\nurl=https://example.invalid/ootrr\nlinux=OOTRR-test-linux.tar.gz\nlinux_sha256=%s\n' "$o_sha" >"$kit/data/longshot/OOTRR.txt"
rm -rf "$D/game/mods/randomizer-GH" "$D/game/mods/randomizer-half" "$D/game/mods/hd"
rm -rf "$D/game/tools/ootrr" "$D/builder/OOTRR-test-linux.tar.gz"
OOT_COOP_OFFLINE=1 bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-o5.txt" 2>&1; export CODE=$?
check 'build offline: no OOTRR here -> no download try, one offline line, the game still ready' \
    bash -c '[ $CODE -eq 0 ] && grep -q "offline: using the tools already here" "$1" && ! grep -q -e downloading -e "not set up" "$1" && grep -q "The game is ready" "$1" && [ ! -e "$2/game/tools/ootrr" ]' _ "$tmp/build-o5.txt" "$D"
rm -f "$kit/data/longshot/OOTRR.txt"

# A randomizer seed older than the puppet pack (the pack made again): its size table lacks the pack's entries and
# the game aborts while it loads (lane1, 2026-11-14). The start builds it again beside the pack's table, or removes it.
G=$D/game R=romfs/System/Resource
mkdir -p "$G/tools/ootrr" "$G/romfs/System" "$G/mods/oot-remake-randomizer" "$G/mods/randomizer-AB/$R" "$G/mods/randomizer-CD/$R" \
    "$G/mods/_off/$R" "$G/mods/contents/0400486024DEC000/coop-puppet/$R"
cat >"$G/tools/ootrr/ootrr" <<'EOF'
#!/bin/sh
# generate <settings> <word> <seed file> --spoiler <spoiler>: "settings" = the one asked (or FAKE_GEN_SETTINGS), the
# spoiler FAKE_GEN_SPOILER (else chests); FAKE_GEN_FAIL=1: exit 1. Each call's args into gen-args.txt beside the seed file.
if [ "$1" = generate ]; then
    echo "$*" >>"$(dirname "$(dirname "$4")")/gen-args.txt"
    [ "${FAKE_GEN_FAIL:-}" = 1 ] && exit 1
    printf '{"format": "ootrr-seed", "settings": "%s", "placements": {}}' "${FAKE_GEN_SETTINGS:-$2}" >"$4"
    echo "${FAKE_GEN_SPOILER:-chests}" >"$6"
    exit 0
fi
# build <seed file> <romfs> <load dir> <name> --host hookshot: the tables beside it, then the seed as OOTRR writes it
ls "$4"/*/romfs/System/Resource/ | grep rsizetable >"$4/../staged.txt"
cat "$4"/*/romfs/System/Resource/*.rsizetable.zs >>"$4/../staged.txt"
mkdir -p "$4/$5/romfs/System/Resource" && echo new >"$4/$5/romfs/System/Resource/T.rsizetable.zs" && echo AB >"$4/$5/coop-seed.txt"
EOF
chmod +x "$G/tools/ootrr/ootrr"
for s in AB CD; do echo old >"$G/mods/randomizer-$s/$R/T.rsizetable.zs"; echo "$s" >"$G/mods/randomizer-$s/coop-seed.txt"; done
echo default >"$G/mods/randomizer-AB/coop-rando.txt" && echo default >"$G/mods/randomizer-CD/coop-rando.txt"
# (a seed put in by hand, older than the pack too: not the kit's to build again or remove; merge_tables.py merges it)
mkdir -p "$G/mods/randomizer-KL/$R" && echo hand >"$G/mods/randomizer-KL/$R/T.rsizetable.zs" && echo KL >"$G/mods/randomizer-KL/coop-seed.txt"
echo chests >"$G/mods/randomizer-AB/spoiler.txt" && echo OOTRR1-XZLA >"$G/mods/randomizer-AB/settings.txt"
echo seed >"$G/mods/oot-remake-randomizer/randomizer-AB.ootrr"   # (none kept for CD: it cannot be built again)
echo off >"$G/mods/_off/$R/T.rsizetable.zs"
touch -d '1 hour ago' "$G/mods/randomizer-AB/$R/T.rsizetable.zs" "$G/mods/randomizer-CD/$R/T.rsizetable.zs" "$G/mods/randomizer-KL/$R/T.rsizetable.zs"
echo pack >"$G/mods/contents/0400486024DEC000/coop-puppet/$R/T.rsizetable.zs"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-r1.txt" 2>&1; export CODE=$?
check 'build: a seed older than the puppet pack is built again beside the pack'"'"'s size table (no off folder'"'"'s), its preset, spoiler.txt and settings.txt kept' \
    bash -c '[ $CODE -eq 0 ] && grep -q "seed randomizer-AB built again" "$1" && [ "$(cat "$2/mods/randomizer-AB/romfs/System/Resource/T.rsizetable.zs")" = new ] &&
        grep -qx pack "$2/mods/oot-remake-randomizer/staged.txt" && ! grep -q off "$2/mods/oot-remake-randomizer/staged.txt" &&
        [ -f "$2/mods/randomizer-AB/coop-rando.txt" ] &&
        [ "$(cat "$2/mods/randomizer-AB/spoiler.txt")" = chests ] && [ "$(cat "$2/mods/randomizer-AB/settings.txt")" = OOTRR1-XZLA ] && [ ! -e "$2/mods/oot-remake-randomizer/_seed-build" ]' _ "$tmp/build-r1.txt" "$G"
check 'build (row 474): a seed older than the pack that cannot be built again (no seed file, no settings string) is kept, marked, said once' \
    bash -c '[ "$(grep -c "seed randomizer-CD kept as it is (it could not be built again here for the new puppet pack: no settings string in it). To play it alone: Mods > Randomizer on, type its seed CD with the same Settings" "$1")" = 1 ] &&
        ! grep -q "randomizer-CD removed" "$1" && [ "$(cat "$2/mods/randomizer-CD/romfs/System/Resource/T.rsizetable.zs")" = old ] && [ -f "$2/mods/randomizer-CD/coop-seed-kept.txt" ] && [ ! -s "$2/mods/randomizer-CD/coop-seed-kept.txt" ] &&
        [ ! -e "$2/mods/oot-remake-randomizer/gen-args.txt" ]' _ "$tmp/build-r1.txt" "$G"
check 'build: a hand-put seed older than the pack stays as it is' \
    bash -c '[ "$(cat "$2/mods/randomizer-KL/romfs/System/Resource/T.rsizetable.zs")" = hand ] && ! grep -q "randomizer-KL" "$1"' _ "$tmp/build-r1.txt" "$G"
rm -rf "$G/mods/randomizer-KL"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-r2.txt" 2>&1
check 'build: the next start leaves the rebuilt seed (and a kept one with an empty note) alone' bash -c '! grep -q "randomizer: seed" "$1"' _ "$tmp/build-r2.txt"
# (row 474) start.sh's merge fills the empty kept note (lib.sh fill_kept_seed_notes); filled, the seed stays alone
KIT=$kit bash -c '. "$KIT/scripts/lib.sh"; fill_kept_seed_notes'
check 'build (row 474): the merge fills an empty kept note with the tables it is kept beside' \
    grep -q '^contents/0400486024DEC000/coop-puppet/romfs/System/Resource/T.rsizetable.zs [0-9a-f]\{64\}$' "$G/mods/randomizer-CD/coop-seed-kept.txt"
echo 'tables of another PC' >"$G/mods/randomizer-CD/coop-seed-tables.txt"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-r2b.txt" 2>&1
check 'build (row 474): a filled kept note equal to the tables -> not tried again (it wins over a copied coop-seed-tables.txt)' bash -c '! grep -q "randomizer: seed" "$1"' _ "$tmp/build-r2b.txt"
rm -rf "$G/mods/randomizer-CD"
# Row 474: a host's tab seed copied by hand (coop-rando.txt, settings.txt, spoiler.txt, no seed file here): made from
# its settings string + word into the stage, used only when proven the same world, else kept byte-identical.
N=randomizer-N8B-full_open-e0f7
put_copy() {
    rm -rf "${G:?}/mods/$N" "$G/mods/oot-remake-randomizer/$N.ootrr" "$G/mods/oot-remake-randomizer/$N.spoiler.txt" "$G/mods/oot-remake-randomizer/gen-args.txt"
    mkdir -p "$G/mods/$N/$R" && echo old >"$G/mods/$N/$R/T.rsizetable.zs" && echo N8BDPA24 >"$G/mods/$N/coop-seed.txt"
    echo full_open >"$G/mods/$N/coop-rando.txt" && echo chests >"$G/mods/$N/spoiler.txt" && echo OOTRR1-FULLOPEN >"$G/mods/$N/settings.txt"
    echo "tables of the host's PC" >"$G/mods/$N/coop-seed-tables.txt"
    touch -d '1 hour ago' "$G/mods/$N/$R/T.rsizetable.zs"
}
copy_state() { (cd "$G/mods/$N" && find . -type f ! -name coop-seed-kept.txt -exec sha256sum {} + | LC_ALL=C sort); }
put_copy
bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-c1.txt" 2>&1; export CODE=$?
check 'build (row 474): a copied seed without its seed file is made from settings.txt + word, proven, built' \
    bash -c 'c=$2/mods/$3; k=$2/mods/oot-remake-randomizer; [ $CODE -eq 0 ] && grep -q "seed $3 built again" "$1" && [ "$(cat "$c/romfs/System/Resource/T.rsizetable.zs")" = new ] &&
        [ "$(cat "$k/gen-args.txt")" = "generate OOTRR1-FULLOPEN N8BDPA24 $k/_seed-build/$3.ootrr --spoiler $k/_seed-build/$3.spoiler.txt" ] &&
        [ -f "$k/$3.ootrr" ] && [ "$(cat "$k/$3.spoiler.txt")" = chests ] && [ "$(cat "$c/spoiler.txt")" = chests ] && [ "$(cat "$c/settings.txt")" = OOTRR1-FULLOPEN ] &&
        [ "$(cat "$c/coop-rando.txt")" = full_open ] && [ ! -e "$c/coop-seed-kept.txt" ] && [ ! -e "$k/_seed-old" ] && [ ! -e "$k/_seed-build" ] &&
        grep -q "^contents/0400486024DEC000/coop-puppet/romfs/System/Resource/T.rsizetable.zs [0-9a-f]\{64\}$" "$c/coop-seed-tables.txt"' _ "$tmp/build-c1.txt" "$G" "$N"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-c1b.txt" 2>&1
check 'build (row 474): the next start leaves the seed built from the copy alone' bash -c '! grep -q "randomizer: seed" "$1"' _ "$tmp/build-c1b.txt"
kept_case() {  # kept_case "what" "why" [VAR=value] [-nosettings|-nospoiler]
    local what=$1 why=$2 before; shift 2
    put_copy
    for a in "$@"; do case $a in -nosettings) rm -f "$G/mods/$N/settings.txt" ;; -nospoiler) rm -f "$G/mods/$N/spoiler.txt" ;; esac; done
    before=$(copy_state)
    env "${@/#-*/X474=}" bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-k.txt" 2>&1
    export BEFORE=$before AFTER=$(copy_state)
    check "build (row 474): $what -> kept byte-identical, marked, no seed file left" \
        bash -c '[ "$BEFORE" = "$AFTER" ] && [ -f "$2/mods/$3/coop-seed-kept.txt" ] && [ ! -s "$2/mods/$3/coop-seed-kept.txt" ] &&
            [ "$(grep -c "seed $3 kept as it is (it could not be built again here for the new puppet pack: $4). To play it alone: Mods > Randomizer on, type its seed N8BDPA24 with the same Settings" "$1")" = 1 ] &&
            ! grep -q removed "$1" && [ ! -e "$2/mods/oot-remake-randomizer/$3.ootrr" ]' _ "$tmp/build-k.txt" "$G" "$N" "$why"
}
kept_case 'the generate gives another spoiler log' 'not the same seed here' FAKE_GEN_SPOILER=other
kept_case 'the generate gives another settings string' 'not the same seed here' FAKE_GEN_SETTINGS=OOTRR1-OTHER
kept_case 'the generate fails' 'OOTRR could not make it' FAKE_GEN_FAIL=1
kept_case 'no settings.txt' 'no settings string in it' -nosettings
check 'build (row 474): no settings string -> no generate by name' bash -c '[ ! -e "$1/mods/oot-remake-randomizer/gen-args.txt" ]' _ "$G"
kept_case 'no spoiler.txt' 'no spoiler log in it' -nospoiler
rm -rf "${G:?}/mods/$N"
# (player report 210: by content, not by date) the seed keeps what it was built beside; the pack's table written again
# with the same bytes (newer date) builds nothing, the table changed with an older date (a pack put back) builds it again.
check 'build: a seed built again keeps its tables by content (coop-seed-tables.txt)' \
    grep -q '^contents/0400486024DEC000/coop-puppet/romfs/System/Resource/T.rsizetable.zs [0-9a-f]\{64\}$' "$G/mods/randomizer-AB/coop-seed-tables.txt"
touch -d '1 minute' "$G/mods/contents/0400486024DEC000/coop-puppet/$R/T.rsizetable.zs"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-r3.txt" 2>&1
check 'build: the pack table dated newer with the same bytes -> the seed is not built again' bash -c '! grep -q "randomizer: seed" "$1"' _ "$tmp/build-r3.txt"
echo pack2 >"$G/mods/contents/0400486024DEC000/coop-puppet/$R/T.rsizetable.zs"
touch -d '2 hours ago' "$G/mods/contents/0400486024DEC000/coop-puppet/$R/T.rsizetable.zs"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/build-r4.txt" 2>&1
check 'build: the pack table changed but dated older (a pack put back) -> the seed is built again' \
    bash -c 'grep -q "seed randomizer-AB built again" "$1" && grep -qx pack2 "$2/mods/oot-remake-randomizer/staged.txt"' _ "$tmp/build-r4.txt" "$G"
rm -rf "$G/tools/ootrr" "$G/romfs" "$G/mods/randomizer-AB" "$G/mods/oot-remake-randomizer" "$G/mods/_off"

# A new patch set: refreshed in place, the game built again.
cat >"$kit/data/longshot/patches/0001-test.patch" <<'EOF'
diff --git a/host/coop_test.c b/host/coop_test.c
new file mode 100644
--- /dev/null
+++ b/host/coop_test.c
@@ -0,0 +1 @@
+int coop_test2;
EOF
: >"$log"
bash "$kit/scripts/build.sh" </dev/null >"$tmp/build3.txt" 2>&1
check 'build: a changed patch is applied again and the game rebuilt' bash -c 'grep -q coop_test2 "$1/builder/source/host/coop_test.c" && grep -q "^make_game .*--out" "$2"' _ "$D" "$log"

# --renderer-only (CI): the patched renderer, no game.
: >"$log"
bash "$kit/scripts/build.sh" --renderer-only "$tmp/vk" </dev/null >"$tmp/vk.txt" 2>&1
check 'build --renderer-only: the renderer from the patched source, never the prebuilt one' bash -c '[ -f "$1/sa/build/longshot_vk.so" ] && grep -q "build.py VK_ONLY=1 prebuilt=-" "$2"' _ "$tmp/vk" "$log"

# A wrong game: Longshot's check says no, the build stops in plain words.
printf 'nup' >"$tmp/bad.nup"
bash "$kit/scripts/build.sh" --game "$tmp/bad.nup" --rebuild </dev/null >"$tmp/build4.txt" 2>&1; export CODE=$?
check 'build: a wrong game version stops with what to dump' bash -c '[ $CODE -ne 0 ] && grep -q "program 0400486024DEC000" "$1"' _ "$tmp/build4.txt"

# A damaged builder download: nothing unpacked.
kit2=$tmp/kit2
cp -a "$kit" "$kit2"
rm -rf "$kit2/data/builder" "$kit2/data/game"
sed -i "s/^sha256=.*/sha256=$(printf '0%.0s' {1..64})/" "$kit2/data/longshot/LINUX.txt"
bash "$kit2/scripts/build.sh" </dev/null >"$tmp/build5.txt" 2>&1; export CODE=$?
check 'build: a damaged builder download stops, nothing unpacked' bash -c '[ $CODE -ne 0 ] && grep -q "is damaged" "$1" && [ ! -d "$2/data/builder/image" ]' _ "$tmp/build5.txt" "$kit2"
# kit-mirror (0.11.1): Longshot's server failing (here a host blocked as in a test), the builder comes from the co-op
# mirror (here a folder), checked against the same SHA-256; a mirror with another file is not used.
rm -rf "$kit2" && cp -a "$kit" "$kit2" && rm -rf "$kit2/data/builder" "$kit2/data/game"
mkdir -p "$tmp/mirror" && cp "$appimage" "$tmp/mirror/Longshot-test.AppImage"
sed -i "s#^url=.*#url=https://git.magicbean.dev/MagicBeanDev/Longshot/releases/download/v3.0.0-rc.3/Longshot-test.AppImage#" "$kit2/data/longshot/LINUX.txt"
printf 'mirror=%s\n' "$tmp/nowhere" >>"$kit2/data/longshot/LINUX.txt"
OOT_COOP_TEST_BLOCK_HOST='magicbean\.dev$' OOT_COOP_MIRROR="$tmp/mirror" bash "$kit2/scripts/build.sh" </dev/null >"$tmp/build7.txt" 2>&1; export CODE=$?
check 'build: the Longshot server blocked: the builder from the mirror, 3 tries first' bash -c '[ $CODE -eq 0 ] && grep -q "git.magicbean.dev failed (try 2 of 3)" "$1" && grep -q "got it from this PC" "$1" && [ -d "$2/data/builder/image" ]' _ "$tmp/build7.txt" "$kit2"
rm -rf "$kit2/data/builder" "$kit2/data/game"
printf 'not the builder' >"$tmp/mirror/Longshot-test.AppImage"
OOT_COOP_TEST_BLOCK_HOST='magicbean\.dev$' OOT_COOP_MIRROR="$tmp/mirror" bash "$kit2/scripts/build.sh" </dev/null >"$tmp/build8.txt" 2>&1; export CODE=$?
check 'build: a wrong file on the mirror is not used; the text names each host, the mirror and a browser test' bash -c '[ $CODE -ne 0 ] && grep -q "git.magicbean.dev: the download failed; this PC: the file is damaged" "$1" && grep -q "co-op mirror on GitHub" "$1" && grep -q "open this in a browser" "$1" && [ ! -d "$2/data/builder/image" ] && ! ls "$2"/data/builder/*.part >/dev/null 2>&1' _ "$tmp/build8.txt" "$kit2"
# No game file and no terminal (Steam's Game Mode on a first start): said, nothing asked.
rm -rf "$kit2" && cp -a "$kit" "$kit2" && rm -rf "$kit2/data/game" "$kit2/data/game-files.txt"
mv "$HOME/Downloads" "$HOME/Downloads-away"
# (KIT_NUP_PLACES empty: no .nup anywhere on this PC; the test's other .nup files, such as $tmp/bad.nup, are left out)
KIT_NUP_PLACES='' bash "$kit2/scripts/build.sh" </dev/null >"$tmp/build6.txt" 2>&1; export CODE=$?
check 'build: no game and no terminal: says to start it from a terminal once' bash -c '[ $CODE -ne 0 ] && grep -q "needs your game file" "$1"' _ "$tmp/build6.txt"
mv "$HOME/Downloads-away" "$HOME/Downloads"
rm -rf "$kit2"

# --- start.sh (Linux only: its checks read this PC) --------------------------------------------
# (Longshot 4 only from 0.15.0 on, design-longshot4-install I3: a start installs Squadala on the player's Longshot 4,
# tested in linux_longshot_install_test.sh with a stand-in Longshot, its restart loop too. Here what a start does before
# that, on this kit with a stand-in builder list and no Longshot: it stops at the install in plain words and never runs
# the 0.13 build (build.sh). The 0.13 start's game cases went with that build.)
if [[ $(uname -s) == Linux ]]; then
    mkdir -p "$XDG_DATA_HOME/applications"   # (the menu entries below; a 0.13 start made it with its own entry)
    printf '{"v": 1, "longshot": {"tag": "v4.1.0"}, "platforms": {"linux-x64": {"full": {"name": "Longshot", "sha256": "%s", "size": 1}, "program": "Longshot"}}, "url": "%s/", "version": "0.0"}\n' \
        "$(printf 'ab%.0s' {1..32})" "$tmp/no-release" >"$kit/scripts/squadala-builders.json"
    : >"$log"
    https_proxy=http://127.0.0.1:9 HTTPS_PROXY=http://127.0.0.1:9 OOT_COOP_SECRET=1 OOT_COOP_NO_SHORTCUT=1 bash "$kit/start-squadala.sh" --no-update </dev/null >"$tmp/start1.txt" 2>&1; export CODE=$?
    check_out "$tmp/start1.txt" 'start: Longshot 4 only: no Longshot and no program to be had -> stops at the install in plain words, no 0.13 build' bash -c \
        '[ $CODE -ne 0 ] && grep -q "The game is not ready" "$1" && ! grep -q "^started \|^build.py " "$2"' _ "$tmp/start1.txt" "$log"
    check 'start: without a terminal, what it says goes to data/logs/start.log' has "$D/logs/start.log" 'start without a terminal'
    rm -f "$kit/scripts/squadala-builders.json"
    bash "$kit/start-squadala.sh" --no-update </dev/null >"$tmp/start0.txt" 2>&1; export CODE=$?
    check_out "$tmp/start0.txt" 'start: a kit without its builder list (scripts/squadala-builders.json): unzip again, nothing built' bash -c \
        '[ $CODE -ne 0 ] && grep -q "Files of the kit are missing" "$1"' _ "$tmp/start0.txt"
    printf '{"v": 1, "platforms": {"windows-x64": {"full": {"sha256": "x"}}}}\n' >"$kit/scripts/squadala-builders.json"
    bash "$kit/start-squadala.sh" --no-update </dev/null >"$tmp/start0b.txt" 2>&1; export CODE=$?
    check_out "$tmp/start0b.txt" 'start: a builder list with no Linux program: said, nothing built' bash -c \
        '[ $CODE -ne 0 ] && grep -q "has no Linux one" "$1"' _ "$tmp/start0b.txt"
    # fix-linux-start-lock-fd-0144: without a terminal the start's words go through a copy into data/logs/start.log (tee,
    # a process of its own). A slow copy (1 s here; CI under load: a few ms) still has them in the start's output when
    # the start has ended; before the fix a check reading them at once missed them (1 run in 20 on CI).
    real_tee=$(command -v tee)
    mkdir -p "$tmp/slow-tee"
    printf '#!/bin/sh\nsleep 1\nexec "%s" "$@"\n' "$real_tee" >"$tmp/slow-tee/tee"
    chmod +x "$tmp/slow-tee/tee"
    PATH=$tmp/slow-tee:$PATH bash "$kit/start-squadala.sh" --no-update </dev/null >"$tmp/start0c.txt" 2>&1; export CODE=$?
    check_out "$tmp/start0c.txt" 'start: a slow copy into start.log: the start ends after its last words are in its output' bash -c \
        '[ $CODE -ne 0 ] && grep -q "has no Linux one" "$1"' _ "$tmp/start0c.txt"
    # A child of the start left running 30 s (here one the copy leaves) holds no start lock (data/.start.lock, fd 9): a
    # second start at once is not "starting already". The copy itself never has fd 9 (opened before the lock).
    mkdir -p "$tmp/left-tee"
    printf '#!/bin/sh\n[ -e /proc/$$/fd/9 ] && echo "fd 9" >>"%s/fds"\nsleep 30 &\necho $! >>"%s/pids"\nexec "%s" "$@"\n' \
        "$tmp/left-tee" "$tmp/left-tee" "$real_tee" >"$tmp/left-tee/tee"
    chmod +x "$tmp/left-tee/tee"
    PATH=$tmp/left-tee:$PATH bash "$kit/start-squadala.sh" --no-update </dev/null >"$tmp/start0d.txt" 2>&1
    bash "$kit/start-squadala.sh" --no-update </dev/null >"$tmp/start0e.txt" 2>&1; export CODE=$?
    check_out "$tmp/start0e.txt" 'start: a child of the start before still running 30 s: the next start is not "starting already"' bash -c \
        '[ $CODE -ne 0 ] && grep -q "has no Linux one" "$1" && ! grep -q "starting already" "$1" && [ -s "$2/pids" ] && kill -0 "$(head -n 1 "$2/pids")" && [ ! -e "$2/fds" ]' \
        _ "$tmp/start0e.txt" "$tmp/left-tee"
    xargs kill <"$tmp/left-tee/pids" 2>/dev/null || true
    printf '{"v": 1, "longshot": {"tag": "v4.1.0"}, "platforms": {"linux-x64": {"full": {"name": "Longshot", "sha256": "%s", "size": 1}, "program": "Longshot"}}, "url": "%s/", "version": "0.0"}\n' \
        "$(printf 'ab%.0s' {1..32})" "$tmp/no-release" >"$kit/scripts/squadala-builders.json"
    check 'start: "sh start-squadala.sh" works too (POSIX sh start file)' sh -n "$kit/start-squadala.sh"
    bash "$kit/start-squadala.sh" --nope </dev/null >"$tmp/start2.txt" 2>&1; export CODE=$?
    check 'start: an unknown option is refused' bash -c '[ $CODE -ne 0 ] && grep -q "Unknown option" "$1"' _ "$tmp/start2.txt"
    bash "$kit/start-squadala.sh" --help </dev/null >"$tmp/start3.txt" 2>&1
    check 'start --help lists the options' has "$tmp/start3.txt" '--no-update'
    check 'start --help lists --pack' has "$tmp/start3.txt" '--pack'
    check 'start --help lists --problem-reports' has "$tmp/start3.txt" '--problem-reports'
    check 'start: no problem-report address in the kit: nothing asked, nothing sent' bash -c '! grep -q "automatic problem reports" "$1" && [ ! -e "$2/logs/problem-send.json" ]' _ "$tmp/start1.txt" "$D"
    bash "$kit/start-squadala.sh" --problem-reports nosend </dev/null >"$tmp/start4.txt" 2>&1
    check 'start --problem-reports nosend: sending off, kept' bash -c 'grep -q "\"send\": \"off\"" "$1"' _ "$D/logs/problem-send.json"
    bash "$kit/start-squadala.sh" --problem-reports maybe </dev/null >"$tmp/start5.txt" 2>&1; export CODE=$?
    check 'start --problem-reports: an unknown answer is refused' bash -c '[ $CODE -ne 0 ]'
    # A menu entry made by a kit up to v0.11.3 (Exec= start-oot-coop.sh, Name=OoT Co-op), another on the desktop and a
    # Steam entry: the start (update.sh --tidy) points them at start-squadala.sh, which the kit has alone now.
    printf '[Desktop Entry]\nName=OoT Co-op\nExec=bash "%s/start-oot-coop.sh"\n' "$kit" >"$XDG_DATA_HOME/applications/oot-coop.desktop"
    mkdir -p "$HOME/Desktop" && printf '[Desktop Entry]\nExec=bash "%s/start-oot-coop.sh"\nPath=%s\n' "$kit" "$kit" >"$HOME/Desktop/coop.desktop"
    printf '[Desktop Entry]\nExec=bash "/elsewhere/start-oot-coop.sh"\n' >"$HOME/Desktop/other.desktop"
    mkdir -p "$tmp/steam/userdata/7/config"
    { printf '\0shortcuts\0\0000\0\001Exe\0"%s/start-oot-coop.sh"\0\002\377\376\0' "$kit"; printf '\001Exe\0"/elsewhere/start-oot-coop.sh"\0\010\010'; } >"$tmp/steam/userdata/7/config/shortcuts.vdf"
    vsize=$(wc -c <"$tmp/steam/userdata/7/config/shortcuts.vdf")
    : >"$log"
    OOT_COOP_STEAM_DIR=$tmp/steam bash "$kit/start-squadala.sh" --no-update </dev/null >"$tmp/start4.txt" 2>&1
    check 'start: an old menu entry (start-oot-coop.sh) now runs start-squadala.sh' bash -c \
        'grep -qF "Exec=bash \"$2/start-squadala.sh\"" "$1"' _ "$XDG_DATA_HOME/applications/oot-coop.desktop" "$kit"
    # (its name: start.sh kit_menu_entry, after a good install, writes an entry still named "OoT Co-op" again)
    check 'start: kit_menu_entry names an entry still called "OoT Co-op" Squadala (Steam: Add a Non-Steam Game)' bash -c '
        eval "$(sed -n "/^kit_menu_entry() {/,/^}/p" "$1/scripts/start.sh")"; say() { :; }
        KIT_TOP=$2 kit_menu_entry /none && grep -qx "Name=Squadala" "$3" && grep -q "^Categories=Game;" "$3" && grep -qF "Exec=bash \"$2/start-squadala.sh\"" "$3"' \
        _ "$kit" "$kit" "$XDG_DATA_HOME/applications/oot-coop.desktop"
    # SQUADALA_LAUNCH_PREFIX (flake.nix): all entries start through it, an entry without it is written again (once), and
    # a start without it leaves the entry alone; without it from the first start: the lines as ever.
    check 'start: kit_menu_entry with SQUADALA_LAUNCH_PREFIX (the Nix flake), and without' bash -c '
        eval "$(sed -n "/^kit_menu_entry() {/,/^}/p" "$1/scripts/start.sh")"; say() { :; }
        top=$2/top; export XDG_DATA_HOME=$2/share; a=$2/share/applications; mkdir -p "$top" "$2/share"
        KIT_TOP=$top; : >"$top/start-squadala-local-coop.sh"
        one="bash \"$top/start-squadala.sh\""; two="sh \"$top/start-squadala-local-coop.sh\""
        entries() { grep -qxF "Exec=$1$one" "$a/oot-coop.desktop" && grep -qxF "Exec=$1$two" "$a/oot-coop-local.desktop" &&
            grep -qxF "Exec=$1$one --report" "$a/oot-coop-report.desktop" && grep -qxF "Exec=$1$one --logs-window" "$a/oot-coop-report.desktop"; }
        old() { touch -d 2000-01-01 "$a"/*.desktop; }
        kept() { [ "$(stat -c %Y "$a"/*.desktop | sort -u)" = "$(date -d 2000-01-01 +%s)" ]; }
        p="nix run \"github:x/y#squadala-env\" --"
        kit_menu_entry /none; entries "" || exit 1
        old; kit_menu_entry /none; kept || exit 2
        SQUADALA_LAUNCH_PREFIX=$p kit_menu_entry /none; entries "$p " || exit 3
        old; SQUADALA_LAUNCH_PREFIX=$p kit_menu_entry /none; kept || exit 4
        kit_menu_entry /none; kept || exit 5' _ "$kit" "$tmp/prefix"
    check 'start: a desktop entry for this kit runs start-squadala.sh; another one is left alone' bash -c \
        'grep -qF "$2/start-squadala.sh" "$1/coop.desktop" && grep -qF "/elsewhere/start-oot-coop.sh" "$1/other.desktop"' _ "$HOME/Desktop" "$kit"
    check 'start: the Steam entry runs start-squadala.sh, its other bytes and another entry as they were' bash -c \
        'LC_ALL=C grep -qaF "\"$2/start-squadala.sh\"" "$1" && ! LC_ALL=C grep -qaF "$2/start-oot-coop.sh" "$1" && LC_ALL=C grep -qaF "/elsewhere/start-oot-coop.sh" "$1" &&
         [ "$(wc -c <"$1")" -eq "$3" ] && [ -f "$1.before-squadala" ]' _ "$tmp/steam/userdata/7/config/shortcuts.vdf" "$kit" "$vsize"
    check 'start: it says which entries moved' bash -c 'grep -q "now starts start-squadala.sh" "$1"' _ "$tmp/start4.txt"
    chmod -w "$D"
    if [[ ! -w $D ]]; then
        bash "$kit/start-squadala.sh" --no-update </dev/null >"$tmp/start4.txt" 2>&1
        check 'start: a read-only kit folder is said' has "$tmp/start4.txt" 'read-only'
    fi
    chmod u+w "$D"
    rm -f "$kit/scripts/squadala-builders.json"
else
    echo "skip start.sh cases (not Linux: $(uname -s))"
fi

# --- update.sh -------------------------------------------------------------------------------
new=$tmp/rel/Squadala-v0.1.0-beta3-linux
mkdir -p "$new"
cp -a "$kit/start-squadala.sh" "$kit/README.txt" "$kit/revert.sh" "$kit/scripts" "$new/"
mkdir -p "$new/data/longshot/patches" "$new/data/server"
cp -a "$kit/data/longshot/." "$new/data/longshot/"
printf 'module v12\n' >"$new/data/longshot/hookshot_coop.so"
printf 'server\n' >"$new/data/server/coop_server"
{ cat "$release/kit/coop-options.ini"; printf '# A new switch.\nLICHII_COOP_NEW_THING=1\n'; } >"$new/data/coop-options.ini"
printf 'kit: Squadala-v0.1.0-beta3-linux (release v0.1.0-beta3)\n' >"$new/VERSION.txt"
(cd "$new" && { echo MANIFEST.txt; find . -type f ! -name MANIFEST.txt | sed 's|^\./||'; } | sort >MANIFEST.txt)
(cd "$tmp/rel" && "$py" -c 'import os, sys, zipfile
z = zipfile.ZipFile(sys.argv[1], "w")
for d, _, fs in os.walk(sys.argv[2]):
    for f in fs: z.write(os.path.join(d, f))
z.close()' Squadala-v0.1.0-beta3-linux.zip Squadala-v0.1.0-beta3-linux)
(cd "$tmp/rel" && sha256sum Squadala-v0.1.0-beta3-linux.zip >Squadala-v0.1.0-beta3-linux.zip.sha256)
# From v0.11.3 a release has the kit under both names (the same bytes; oot-coop-... for the older kits' update.sh).
# Here the oot-coop- one is listed first and does not match its .sha256: the update must take the Squadala- one.
mkdir -p "$tmp/rel/old-name"
cp "$tmp/rel/Squadala-v0.1.0-beta3-linux.zip" "$tmp/rel/old-name/oot-coop-v0.1.0-beta3-linux.zip"
(cd "$tmp/rel/old-name" && sha256sum oot-coop-v0.1.0-beta3-linux.zip >oot-coop-v0.1.0-beta3-linux.zip.sha256)
printf 'not the kit\n' >"$tmp/rel/oot-coop-v0.1.0-beta3-linux.zip"
printf '%064d  oot-coop-v0.1.0-beta3-linux.zip\n' 0 >"$tmp/rel/oot-coop-v0.1.0-beta3-linux.zip.sha256"
cat >"$tmp/rel/releases.json" <<EOF
[{"tag_name": "v0.1.0-beta3", "assets": [
  {"browser_download_url": "$tmp/rel/oot-coop-v0.1.0-beta3-linux.zip"},
  {"browser_download_url": "$tmp/rel/oot-coop-v0.1.0-beta3-linux.zip.sha256"},
  {"browser_download_url": "$tmp/rel/Squadala-v0.1.0-beta3-linux.zip"},
  {"browser_download_url": "$tmp/rel/Squadala-v0.1.0-beta3-linux.zip.sha256"},
  {"browser_download_url": "$tmp/rel/oot-coop-v0.1.0-beta3.zip"}]}]
EOF
# This kit as v0.11.3 had it: start-oot-coop.sh (a one-line call of start-squadala.sh) in it and in its MANIFEST.txt,
# and a menu entry that starts it; the update to the new layout removes it and moves the entry.
printf '#!/bin/sh\nhere=$(cd "$(dirname "$0")" && pwd)\nexec sh "$here/start-squadala.sh" "$@"\n' >"$kit/start-oot-coop.sh"
printf '[Desktop Entry]\nExec=bash "%s/start-oot-coop.sh"\n' "$kit" >"$XDG_DATA_HOME/applications/kit-old.desktop"
(cd "$kit" && { echo MANIFEST.txt; find . -path ./data/game -prune -o -path ./data/builder -prune -o -path ./data/work -prune -o -path ./data/logs -prune -o -type f ! -name MANIFEST.txt -print | sed 's|^\./||'; } | sort >MANIFEST.txt)
bash "$kit/scripts/update.sh" --tidy >/dev/null 2>&1
check 'update --tidy: a v0.11.3 kit keeps start-oot-coop.sh (its MANIFEST.txt lists it) and its entry' bash -c \
    '[ -f "$1/start-oot-coop.sh" ] && grep -qF "$1/start-oot-coop.sh" "$2"' _ "$kit" "$XDG_DATA_HOME/applications/kit-old.desktop"
printf 'my save\n' >"$D/game/save.bin"
sed -i 's/^auto_update = ask$/auto_update = yes/' "$D/coop-options.ini"
# 0.13.2 native on: the player's file as 0.13.0/0.13.1 left it (the native player forced off, the 0130 marker, no 0132
# marker); the update turns it on once.
sed -i -e '/^[[:space:]]*#\{0,1\}[[:space:]]*LICHII_COOP_NATIVE_PLAYER[[:space:]]*=/d' -e '/options_native_on/d' -e '/options_migrated_native/d' "$D/coop-options.ini"
printf 'LICHII_COOP_NATIVE_PLAYER=0
options_migrated_native = 0130
' >>"$D/coop-options.ini"
export OOT_COOP_UPDATE_API=$tmp/rel/releases.json
check 'update --status: the newer Linux zip is seen' [ "$(bash "$kit/scripts/update.sh" --status)" = 'newer v0.1.0-beta3' ]
bash "$kit/scripts/update.sh" --launch </dev/null >"$tmp/update.txt" 2>&1
check 'update --launch: done, exit 3 (start the new kit)' [ $? -eq 3 ]
check 'update: the new module and VERSION.txt are in' bash -c '[ "$(cat "$1/data/longshot/hookshot_coop.so")" = "module v12" ] && grep -q beta3 "$1/VERSION.txt"' _ "$kit"
check 'update: the built game and saves are kept' [ "$(cat "$D/game/save.bin")" = 'my save' ]
check "update: the player's settings stay; the new switch is added as a comment" bash -c 'grep -q "^auto_update = yes$" "$1" && grep -q "^# LICHII_COOP_NEW_THING=1$" "$1"' _ "$D/coop-options.ini"
check 'update: 0.13.2 native on: a forced =0 becomes =1 once, the 0132 marker added' bash -c     '[ "$(grep -cE "^[[:space:]]*#?[[:space:]]*LICHII_COOP_NATIVE_PLAYER" "$1")" = 1 ] && grep -qx "LICHII_COOP_NATIVE_PLAYER=1" "$1" && grep -qx "options_native_on = 0132" "$1"' _ "$D/coop-options.ini"
sed -i 's/^LICHII_COOP_NATIVE_PLAYER=1$/LICHII_COOP_NATIVE_PLAYER=0/' "$D/coop-options.ini"
bash "$kit/scripts/update.sh" --tidy >/dev/null 2>&1
check 'update --tidy: 0.13.2 native on is once only (a later 0 stays 0)' grep -qx 'LICHII_COOP_NATIVE_PLAYER=0' "$D/coop-options.ini"
check 'update: the old files are in backup-v0.1.0-beta2/' [ -f "$kit/backup-v0.1.0-beta2/data/longshot/hookshot_coop.so" ]
check 'update: the start file keeps working after a zip without exec bits' bash -n "$kit/start-squadala.sh"
check 'update: of the same release under both names, the Squadala- zip is taken' bash -c '! grep -qi "damaged\|does not match" "$1"' _ "$tmp/update.txt"
check 'update --status after it: nothing newer' [ -z "$(bash "$kit/scripts/update.sh" --status)" ]
check 'update: one start file, start-oot-coop.sh is gone (kept in previous/)' bash -c \
    '[ ! -e "$1/start-oot-coop.sh" ] && [ -f "$1/start-squadala.sh" ] && [ -f "$1/previous/v0.1.0-beta2/start-oot-coop.sh" ]' _ "$kit"
check 'update: the menu entry that started start-oot-coop.sh starts start-squadala.sh' grep -qF "$kit/start-squadala.sh" "$XDG_DATA_HOME/applications/kit-old.desktop"
# revert-b: the version replaced is kept in previous/, revert.sh puts it back, the start does not update straight back.
P=$kit/previous/v0.1.0-beta2
check 'update: the version it replaced is kept in previous/v0.1.0-beta2' bash -c '[ "$(cat "$1/data/longshot/hookshot_coop.so")" = module ] && grep -q beta2 "$1/VERSION.txt" && [ -f "$1/start-squadala.sh" ]' _ "$P"
check "update: nothing of the player's in it (game, saves, coop-options.ini)" bash -c '[ ! -e "$1/data/game" ] && [ ! -e "$1/data/coop-options.ini" ] && [ ! -e "$1/data/logs" ]' _ "$P"
check 'update: it says how to go back' grep -q 'bash revert.sh goes back to v0.1.0-beta2' "$tmp/update.txt"
bash "$kit/revert.sh" --yes </dev/null >"$tmp/revert.txt" 2>&1
check 'revert.sh: back on beta2' bash -c 'grep -q beta2 "$1/VERSION.txt" && [ "$(cat "$1/data/longshot/hookshot_coop.so")" = module ]' _ "$kit"
check 'revert.sh: its start-oot-coop.sh is back (that version had it)' bash -c 'grep -q "start-squadala.sh" "$1/start-oot-coop.sh"' _ "$kit"
check 'revert.sh: says every player needs the same version, tell your friends' bash -c 'grep -q "SAME version" "$1" && grep -q "Tell your friends" "$1"' _ "$tmp/revert.txt"
check 'revert.sh: saves and settings kept' bash -c '[ "$(cat "$1/game/save.bin")" = "my save" ] && grep -q "^auto_update = yes$" "$1/coop-options.ini"' _ "$D"
check 'revert.sh: stay on beta2, left beta3' bash -c 'grep -qx "stay=v0.1.0-beta2" "$1" && grep -qx "left=v0.1.0-beta3" "$1"' _ "$kit/stay-on-version.txt"
check 'revert.sh: beta3 is kept, to go forward again' grep -q beta3 "$kit/previous/v0.1.0-beta3/VERSION.txt"
export OOT_COOP_UPDATE_API=$tmp/rel/releases.json
check 'revert: the start check is quiet about beta3, the version left' [ -z "$(bash "$kit/scripts/update.sh" --status)" ]
bash "$kit/scripts/update.sh" --launch </dev/null >"$tmp/launch2.txt" 2>&1
check 'revert: auto_update = yes with no terminal stays (exit 0, still beta2)' bash -c '[ $2 -eq 0 ] && grep -q beta2 "$1/VERSION.txt" && grep -q Staying "$3"' _ "$kit" $? "$tmp/launch2.txt"
# (auto_update = ask, no terminal: nobody was asked, so a player who went back stays: rca-old-version-installs-0152)
sed -i 's/^auto_update = yes$/auto_update = ask/' "$D/coop-options.ini"
bash "$kit/scripts/update.sh" --launch </dev/null >"$tmp/launch3.txt" 2>&1
check 'revert: auto_update = ask with no terminal stays too (exit 0, still beta2)' bash -c '[ $2 -eq 0 ] && grep -q beta2 "$1/VERSION.txt" && grep -q Staying "$3"' _ "$kit" $? "$tmp/launch3.txt"
sed -i 's/^auto_update = ask$/auto_update = yes/' "$D/coop-options.ini"
bash "$kit/scripts/update.sh" --yes </dev/null >"$tmp/forward.txt" 2>&1
check 'revert: update.sh goes forward to beta3 and forgets the stay' bash -c 'grep -q beta3 "$1/VERSION.txt" && [ ! -e "$1/stay-on-version.txt" ] && [ "$(cat "$1/data/longshot/hookshot_coop.so")" = "module v12" ]' _ "$kit"
check 'revert: the last 2 versions are kept' [ "$(ls -1 "$kit/previous" | wc -l)" -eq 2 ]
# --version: an older release by its tag (here beta2 again, zipped from what previous/ kept).
(cd "$kit/previous" && cp -a v0.1.0-beta2 "$tmp/rel/oot-coop-v0.1.0-beta2-linux" && cd "$tmp/rel" && "$py" -c 'import os, sys, zipfile
z = zipfile.ZipFile(sys.argv[1], "w")
for d, _, fs in os.walk(sys.argv[2]):
    for f in fs: z.write(os.path.join(d, f))
z.close()' oot-coop-v0.1.0-beta2-linux.zip oot-coop-v0.1.0-beta2-linux && sha256sum oot-coop-v0.1.0-beta2-linux.zip >oot-coop-v0.1.0-beta2-linux.zip.sha256)
cat >"$tmp/rel/releases2.json" <<EOF
[{"tag_name": "v0.1.0-beta3", "assets": [
  {"browser_download_url": "$tmp/rel/Squadala-v0.1.0-beta3-linux.zip"},
  {"browser_download_url": "$tmp/rel/Squadala-v0.1.0-beta3-linux.zip.sha256"}]},
 {"tag_name": "v0.1.0-beta2", "assets": [
  {"browser_download_url": "$tmp/rel/oot-coop-v0.1.0-beta2-linux.zip"},
  {"browser_download_url": "$tmp/rel/oot-coop-v0.1.0-beta2-linux.zip.sha256"}]}]
EOF
export OOT_COOP_UPDATE_API=$tmp/rel/releases2.json
bash "$kit/scripts/update.sh" --yes --version v0.1.0-beta2 </dev/null >"$tmp/version.txt" 2>&1
check 'update --version: an older release by its tag, SHA-256 checked, stays on it' bash -c 'grep -q beta2 "$1/VERSION.txt" && grep -q "SHA-256 checked" "$2" && grep -qx "stay=v0.1.0-beta2" "$1/stay-on-version.txt"' _ "$kit" "$tmp/version.txt"
check 'update --version: no such release -> said' bash -c 'bash "$1/scripts/update.sh" --yes --version v0.0.9 </dev/null | grep -q "No release v0.0.9" && grep -q beta2 "$1/VERSION.txt"' _ "$kit"
rm -rf "$kit/previous" "$kit"/backup-*
# (a backup missing a file its MANIFEST.txt names, as an update that failed while copying leaves one: never gone back to)
mkdir -p "$kit/backup-v0.1.0-beta1"
cp "$kit/start-squadala.sh" "$kit/backup-v0.1.0-beta1/"
printf 'kit: oot-coop-v0.1.0-beta1-linux (release v0.1.0-beta1)\n' >"$kit/backup-v0.1.0-beta1/VERSION.txt"
printf 'MANIFEST.txt\nVERSION.txt\nstart-squadala.sh\nscripts/start.sh\n' >"$kit/backup-v0.1.0-beta1/MANIFEST.txt"
check 'revert.sh: nothing kept (a partial backup does not count) -> says --version' bash -c 'bash "$1/revert.sh" --yes </dev/null | grep -q -- "--version" && grep -q beta2 "$1/VERSION.txt"' _ "$kit"
rm -rf "$kit"/backup-*
# (a v0.11.2 to v0.11.4 kit's MANIFEST.txt names MANIFEST.txt.tmp, its build's temp file, which never shipped: that kit
# still counts as whole, so revert.sh finds it)
# (on a copy: the revert replaces the kit's files and must not touch the kit the later cases use)
lk=$tmp/legacy-kit
rm -rf "$lk"
cp -a "$kit" "$lk"
rm -rf "$lk"/backup-* "$lk/previous"
mkdir -p "$lk/backup-v0.1.0-beta1"
cp "$lk/start-squadala.sh" "$lk/backup-v0.1.0-beta1/"
printf 'kit: oot-coop-v0.1.0-beta1-linux (release v0.1.0-beta1)\n' >"$lk/backup-v0.1.0-beta1/VERSION.txt"
printf '# Files of x\nMANIFEST.txt\nMANIFEST.txt.tmp\nVERSION.txt\nstart-squadala.sh\n' >"$lk/backup-v0.1.0-beta1/MANIFEST.txt"
bash "$lk/revert.sh" --yes </dev/null >"$tmp/revert-legacy.txt" 2>&1
check 'revert.sh: a kept kit whose MANIFEST.txt lists MANIFEST.txt.tmp (v0.11.2 to v0.11.4) is gone back to' bash -c 'grep -q beta1 "$1/VERSION.txt" && ! grep -q "keeps no older" "$2"' _ "$lk" "$tmp/revert-legacy.txt"
rm -rf "$lk"
# A damaged or hand-edited VERSION.txt never names a folder: the update goes on, nothing outside previous/ is removed.
printf 'beside the kit\n' >"$tmp/beside-the-kit.txt"
for bad in .. ../..; do
    printf 'kit: oot-coop-x (release %s)\n' "$bad" >"$kit/VERSION.txt"
    bash "$kit/scripts/update.sh" --yes </dev/null >"$tmp/hostile.txt" 2>&1
    check "VERSION.txt '(release $bad)': the update goes on, the kit, its saves and the folder above are still there" bash -c \
        'grep -q beta3 "$1/VERSION.txt" && [ -f "$1/start-squadala.sh" ] && [ "$(cat "$1/data/game/save.bin")" = "my save" ] && [ -f "$2" ]' _ "$kit" "$tmp/beside-the-kit.txt"
    check "VERSION.txt '(release $bad)': nothing kept under that name" bash -c '[ ! -e "$1/previous" ] || [ -z "$(ls -A "$1/previous")" ]' _ "$kit"
done

# A v0.11.2 kit (its own update.sh, lib.sh and start-oot-coop.sh: tests/fixtures/linux-longshot-v0.11.2). That updater
# takes only oot-coop-<tag>-linux.zip and wants start-oot-coop.sh in the new kit: a release from v0.11.4 on (Squadala-
# names only) is not seen at all, so it updates to v0.11.3 (the last one with the old name, a kit with both start
# files: modelled here as beta3), whose update.sh then takes the newer one.
old="$tmp/old kit 0.11.2"
rm -rf "$old" && cp -a "$kit" "$old" && rm -rf "$old/previous" "$old"/backup-* "$old/start-squadala.sh" "$old/stay-on-version.txt"
fix=$release/tests/fixtures/linux-longshot-v0.11.2
cp "$fix/scripts/update.sh" "$fix/scripts/lib.sh" "$old/scripts/" && cp "$fix/start-oot-coop.sh" "$old/"
printf 'kit: oot-coop-v0.1.0-beta2-linux (release v0.1.0-beta2)\n' >"$old/VERSION.txt"
(cd "$old" && { echo MANIFEST.txt; find . -path ./data/game -prune -o -path ./data/builder -prune -o -path ./data/work -prune -o -path ./data/logs -prune -o -type f ! -name MANIFEST.txt -print | sed 's|^\./||'; } | sort >MANIFEST.txt)
cat >"$tmp/rel/releases-new-only.json" <<EOF
[{"tag_name": "v0.1.0-beta3", "assets": [
  {"browser_download_url": "$tmp/rel/Squadala-v0.1.0-beta3-linux.zip"},
  {"browser_download_url": "$tmp/rel/Squadala-v0.1.0-beta3-linux.zip.sha256"}]}]
EOF
check 'v0.11.2 updater: a release with only the Squadala- names is not seen' \
    [ -z "$(OOT_COOP_UPDATE_API=$tmp/rel/releases-new-only.json bash "$old/scripts/update.sh" --status)" ]
# The v0.11.3 layout under the old name: the new kit plus start-oot-coop.sh, a one-line call of start-squadala.sh.
v3=$tmp/rel/v3/Squadala-v0.1.0-beta3-linux
mkdir -p "$(dirname "$v3")" && cp -a "$new" "$v3"
printf '#!/bin/sh\nhere=$(cd "$(dirname "$0")" && pwd)\nexec sh "$here/start-squadala.sh" "$@"\n' >"$v3/start-oot-coop.sh"
(cd "$v3" && { echo MANIFEST.txt; find . -type f ! -name MANIFEST.txt | sed 's|^\./||'; } | sort >MANIFEST.txt)
(cd "$tmp/rel/v3" && "$py" -c 'import os, sys, zipfile
z = zipfile.ZipFile(sys.argv[1], "w")
for d, _, fs in os.walk(sys.argv[2]):
    for f in fs: z.write(os.path.join(d, f))
z.close()' oot-coop-v0.1.0-beta3-linux.zip Squadala-v0.1.0-beta3-linux && sha256sum oot-coop-v0.1.0-beta3-linux.zip >oot-coop-v0.1.0-beta3-linux.zip.sha256)
cat >"$tmp/rel/releases-old.json" <<EOF
[{"tag_name": "v0.1.0-beta3", "assets": [
  {"browser_download_url": "$tmp/rel/v3/oot-coop-v0.1.0-beta3-linux.zip"},
  {"browser_download_url": "$tmp/rel/v3/oot-coop-v0.1.0-beta3-linux.zip.sha256"}]}]
EOF
export OOT_COOP_UPDATE_API=$tmp/rel/releases-old.json
check 'v0.11.2 updater: sees the new release (its oot-coop- name)' [ "$(bash "$old/scripts/update.sh" --status)" = 'newer v0.1.0-beta3' ]
bash "$old/scripts/update.sh" --yes </dev/null >"$tmp/update-old.txt" 2>&1; export CODE=$?
check 'v0.11.2 updater: installs it' bash -c '[ $CODE -eq 0 ] && grep -q "Squadala-v0.1.0-beta3-linux (release v0.1.0-beta3)" "$1/VERSION.txt"' _ "$old"
check 'v0.11.2 updater: start-squadala.sh is in, start-oot-coop.sh is the new one-line call of it' bash -c \
    '[ -f "$1/start-squadala.sh" ] && grep -q "exec sh \"\$here/start-squadala.sh\"" "$1/start-oot-coop.sh"' _ "$old"
check 'v0.11.2 updater: the game, saves and settings are kept' bash -c \
    '[ "$(cat "$1/data/game/save.bin")" = "my save" ] && grep -q "^auto_update = yes$" "$1/data/coop-options.ini" && [ -n "$(ls "$1/data/game")" ]' _ "$old"
check 'v0.11.2 updater: the new updater is in (it knows the Squadala- name)' grep -q 'Squadala|oot-coop' "$old/scripts/update.sh"
check 'v0.11.2 updater: nothing left to update' [ -z "$(bash "$old/scripts/update.sh" --status)" ]
rm -rf "$old"
unset OOT_COOP_UPDATE_API

# --- collect-logs.sh -------------------------------------------------------------------------
printf 'coop: joined 192.168.1.20\npassword = hunter2\n' >"$D/game/longshot_log.txt"
mkdir -p "$D/game/mods/oot-remake-randomizer" && printf 'error: seed failed at 192.168.1.20\n' >"$D/game/mods/oot-remake-randomizer/last-build.txt"
mkdir -p "$D/game/bug-reports/pending" "$D/game/bug-reports/coop-stuck" "$D/game/cache"
printf 'crash at 192.168.1.20\n' >"$D/game/bug-reports/pending/crash-20261201T154110Z.txt"
printf 'stuck\n' >"$D/game/bug-reports/coop-stuck/stuck-20261201T154110Z.txt"
printf 'faults\n' >"$D/game/cache/longshot_driver_faults.txt"
printf 'not a record\n' >"$D/game/bug-reports/pending/sending-x.json"
bash "$kit/scripts/collect-logs.sh" >"$tmp/logs.txt" 2>&1
out=$(ls "$kit"/coop-logs-*.zip 2>/dev/null | head -n1)
check 'collect-logs: a .zip beside start-squadala.sh (the /bugreport bot takes a .zip only)' [ -n "$out" ]
if [[ -n $out ]]; then
    mkdir -p "$tmp/logs" && python3 -c 'import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])' "$out" "$tmp/logs"
    check 'collect-logs: the game log is in, its password and LAN address masked' bash -c 'grep -q "<lan-1>" "$1" && grep -q "(removed)" "$1" && ! grep -q hunter2 "$1"' _ "$tmp/logs/game/longshot_log.txt"
    check 'collect-logs: OOTRR'"'"'s last-build.txt is in, masked' bash -c 'grep -q "<lan-1>" "$1" && grep -q "seed failed" "$1"' _ "$tmp/logs/game/last-build.txt"
    check 'collect-logs: the crash record is in, masked (player report fabosteo 12-01)' bash -c 'grep -q "<lan-1>" "$1"' _ "$tmp/logs/game/bug-reports/pending/crash-20261201T154110Z.txt"
    check 'collect-logs: the stuck record and the driver faults are in, other bug-reports files left out' bash -c \
        '[ -f "$1/game/bug-reports/coop-stuck/stuck-20261201T154110Z.txt" ] && [ -f "$1/game/cache/longshot_driver_faults.txt" ] && [ ! -e "$1/game/bug-reports/pending/sending-x.json" ]' _ "$tmp/logs"
fi
check 'collect-logs: the last line names the file to send' bash -c '[ "$(tail -n1 "$1")" = "Send this file: $2" ]' _ "$tmp/logs.txt" "$out"
check 'collect-logs: it says to attach it to /bugreport on the Discord, no DM' bash -c 'grep -q "type /bugreport" "$1" && grep -q "discord.gg/GwtRKAqng5" "$1" && ! grep -qw "DM" "$1"' _ "$tmp/logs.txt"
check 'collect-logs: with the game log in, no help about finding it' bash -c '! grep -q "not in this file" "$1"' _ "$tmp/logs.txt"
# No game log: where to find it and how to add it; one copied into data/logs goes in.
rm -f "$D/game/longshot_log.txt" "$kit"/coop-logs-*.zip "$D"/logs/game-output*.log
bash "$kit/scripts/collect-logs.sh" >"$tmp/logs2.txt" 2>&1
check 'collect-logs, no game log: says so and how to add it' bash -c 'grep -q "longshot_log.txt) is not in this file" "$1" && grep -q "Copy longshot_log.txt into" "$1"' _ "$tmp/logs2.txt"
rm -f "$kit"/coop-logs-*.zip
printf 'coop: module loaded\n' >"$D/logs/longshot_log.txt"
bash "$kit/scripts/collect-logs.sh" >"$tmp/logs3.txt" 2>&1
out=$(ls "$kit"/coop-logs-*.zip 2>/dev/null | head -n1)
check 'collect-logs: a log copied into data/logs goes in' bash -c 'python3 -c "import sys, zipfile; print(*zipfile.ZipFile(sys.argv[1]).namelist(), sep=chr(10))" "$1" | grep -qx "game/copied/longshot_log.txt" && ! grep -q "not in this file" "$2"' _ "$out" "$tmp/logs3.txt"
rm -f "$D/logs/longshot_log.txt"
# Row 433: a game started by start-squadala.sh logs into data/logs/game-output.log (from a terminal too): that is a game log.
rm -f "$kit"/coop-logs-*.zip
printf 'coop: save: the multiplayer saves could not be made
' >"$D/logs/game-output.log"
bash "$kit/scripts/collect-logs.sh" >"$tmp/logs4.txt" 2>&1
out=$(ls "$kit"/coop-logs-*.zip 2>/dev/null | head -n1)
check 'collect-logs: game-output.log goes in and counts as the game log (row 433)' bash -c 'python3 -c "import sys, zipfile; print(*zipfile.ZipFile(sys.argv[1]).namelist(), sep=chr(10))" "$1" | grep -qx "logs/game-output.log" && ! grep -q "not in this file" "$2"' _ "$out" "$tmp/logs4.txt"
rm -f "$D/logs/game-output.log" "$kit"/coop-logs-*.zip
# fix-collect-logs-budget: the game logs' copies are thinned (Longshot's statistics: the first 3 of each and one in 30
# after, all of the last 3000 lines), cut to their caps (start and end kept, one marker), and each takes from the 48
# budget what it kept, not its cap. OOT_COOP_LOG_UNIT=1024: caps 20/6/1 KB, budget 48 KB. The newest logs are small
# (2 KB each, 4 KB of the budget), so all four runs before them get their 6 KB (charged by cap, .3 and .4 got 1 KB).
printf 'coop: joined 192.168.1.20\n%.0s' $(seq 80) >"$D/game/longshot_log.txt"
printf 'coop: module loaded\n%.0s' $(seq 100) >"$D/logs/game-output.log"
for n in 1 2 3 4; do
    { echo "coop: run $n started at 192.168.1.20"
      awk 'BEGIN { for (i = 1; i <= 5000; i++) printf "[hos host] vk: %d presents, %d.5 fps\n", i * 120, i }'
      echo "CRASH END run $n"; } >"$D/game/longshot_log.$n.txt"
    touch -d "-$n min" "$D/game/longshot_log.$n.txt"
done
OOT_COOP_LOG_UNIT=1024 bash "$kit/scripts/collect-logs.sh" >"$tmp/logs5.txt" 2>&1
out=$(ls "$kit"/coop-logs-*.zip 2>/dev/null | head -n1)
check 'collect-logs budget: a zip' [ -n "$out" ]
if [[ -n $out ]]; then
    mkdir -p "$tmp/logs5" && python3 -c 'import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])' "$out" "$tmp/logs5"
    check 'collect-logs budget: the small newest logs are whole (no header, no marker)' bash -c \
        '[ "$(wc -l <"$1")" -eq 80 ] && [ "$(wc -l <"$2")" -eq 100 ] && ! grep -q "^collect-logs:" "$1" "$2"' _ "$tmp/logs5/game/longshot_log.txt" "$tmp/logs5/logs/game-output.log"
    for n in 1 2 3 4; do
        f=$tmp/logs5/game/longshot_log.$n.txt
        check "collect-logs budget: run .$n thinned (header first), its start and end kept, one marker" bash -c \
            'head -n1 "$1" | grep -q "^collect-logs: [0-9]* lines of the emulator.s repeated statistics" && sed -n 2p "$1" | grep -q "^coop: run $2 started at <lan-1>" && [ "$(tail -n1 "$1")" = "CRASH END run $2" ] && [ "$(grep -c "^collect-logs: \.\.\. " "$1")" -eq 1 ]' _ "$f" "$n"
        check "collect-logs budget: run .$n gets its whole 6 KB cap, not the 1 KB floor ($(wc -c <"$f") bytes)" bash -c \
            's=$(wc -c <"$1"); [ "$s" -gt 5500 ] && [ "$s" -lt 6600 ]' _ "$f"
    done
fi
rm -f "$D/game/longshot_log.txt" "$D"/game/longshot_log.[1-4].txt "$D/logs/game-output.log" "$kit"/coop-logs-*.zip

# --- The real make_kit_linux.sh: its MANIFEST.txt lists only files that are in the kit (Linux only: ELF stand-ins) ---
# (KIT_TEST_NO_MAKE_KIT=1 leaves them out: making a kit needs a compiler, git and a common Linux's files, which the Nix
# environment that only starts a kit does not have; .github/workflows/nix-flake.yml)
if [[ $(uname -s) == Linux && -z ${KIT_TEST_NO_MAKE_KIT-} ]]; then
    mk=$tmp/mk
    mkdir -p "$mk/build/_deps/enet-src" "$mk/build/_deps/fmt-src" "$mk/build/_deps/speexdsp-src"
    echo MIT >"$mk/build/_deps/enet-src/LICENSE"
    echo MIT >"$mk/build/_deps/fmt-src/LICENSE"
    echo BSD >"$mk/build/_deps/speexdsp-src/COPYING"
    so=$(ls /lib/x86_64-linux-gnu/libc.so.6 /usr/lib/x86_64-linux-gnu/libm.so.6 2>/dev/null | head -n1)
    cp "$so" "$mk/hookshot_coop.so"
    cp "$(command -v ls)" "$mk/coop_server"
    # A kit with a version (all of these) stamps it in the slot of the module and the server, and stops when there is
    # none (fix-release-version-stamp-0144): the stand-ins carry one, as the built files do (tools/dev/version_slot.py).
    for f in "$mk/hookshot_coop.so" "$mk/coop_server"; do
        printf '@@COOP-VERSION-SLOT@@' >>"$f"
        head -c 107 /dev/zero >>"$f"
    done
    # Both layouts (K6): clean (LAYOUT.txt) and old (the Linux bridge); with a zip when this PC has zip.
    zarg=--no-zip
    command -v zip >/dev/null && zarg=
    # (Longshot 4 only, design-longshot4-install I3: --builders is needed; a stand-in list. The kit's static zstd is built
    # once into MK_CACHE (KIT_TEST_ZSTD_CACHE keeps it between runs), then taken from there)
    printf '{"v": 1, "platforms": {"linux-x64": {}}}\n' >"$mk/builders.json"
    mkcache=${KIT_TEST_ZSTD_CACHE:-$mk/cache}
    bash "$release/make_kit_linux.sh" --module "$mk/hookshot_coop.so" --server "$mk/coop_server" --licenses "$mk/build" \
        --release v0.0.0-test --out "$mk/out-none" --no-zip >"$tmp/mk0.txt" 2>&1; export CODE=$?
    check 'make_kit_linux.sh: no --builders -> refused (Longshot 4 only), no kit' bash -c \
        '[ $CODE -ne 0 ] && grep -q "Longshot 4 only" "$1" && [ ! -e "$2" ]' _ "$tmp/mk0.txt" "$mk/out-none/Squadala-v0.0.0-test-linux"
    # Steam's library (owner 12-17): a release kit (--release v1.2.3...) stops without the Steam link or libsteam_api.so; with
    # --steam-sdk (a stand-in SDK folder: an ELF library in linux64/) it carries the file unchanged, the notice and its SHA-256
    cp "$(command -v ls)" "$mk/squadala-steam-link"
    mkdir -p "$mk/sdk/linux64" "$mk/sdk/win64"
    cp "$so" "$mk/sdk/linux64/libsteam_api.so"; printf 'win\n' >"$mk/sdk/win64/steam_api64.dll"
    mkargs=(--module "$mk/hookshot_coop.so" --server "$mk/coop_server" --licenses "$mk/build" --builders "$mk/builders.json" --cache "$mkcache" --no-zip)
    env -u SQUADALA_STEAM_SDK bash "$release/make_kit_linux.sh" "${mkargs[@]}" --release v0.0.0 --out "$mk/out-s1" >"$tmp/mks1.txt" 2>&1; export CODE=$?
    check 'make_kit_linux.sh: a release kit without the Steam link stops, no kit' bash -c \
        '[ $CODE -ne 0 ] && grep -q "release kit v0.0.0: no --steam-link" "$1" && [ ! -e "$2" ]' _ "$tmp/mks1.txt" "$mk/out-s1/Squadala-v0.0.0-linux"
    env -u SQUADALA_STEAM_SDK bash "$release/make_kit_linux.sh" "${mkargs[@]}" --release v0.0.0 --steam-link "$mk/squadala-steam-link" --out "$mk/out-s2" >"$tmp/mks2.txt" 2>&1; export CODE=$?
    check 'make_kit_linux.sh: a release kit without libsteam_api.so stops and names --steam-sdk' bash -c \
        '[ $CODE -ne 0 ] && grep -q "no libsteam_api.so" "$1" && grep -q -- "--steam-sdk" "$1" && [ ! -e "$2" ]' _ "$tmp/mks2.txt" "$mk/out-s2/Squadala-v0.0.0-linux"
    SQUADALA_STEAM_SDK=$mk/sdk bash "$release/make_kit_linux.sh" "${mkargs[@]}" --release v0.0.0 --steam-link "$mk/squadala-steam-link" --out "$mk/out-s3" >"$tmp/mks3.txt" 2>&1 || tail -n5 "$tmp/mks3.txt"
    skit="$mk/out-s3/Squadala-v0.0.0-linux"; [[ -d $skit/Squadala\ files ]] && skit="$skit/Squadala files"
    check 'make_kit_linux.sh: a release kit takes libsteam_api.so from SQUADALA_STEAM_SDK, byte for byte, in MANIFEST.txt' bash -c \
        'cmp -s "$2" "$1/data/longshot/libsteam_api.so" && grep -q "data/longshot/libsteam_api.so$" "$1/MANIFEST.txt"' _ "$skit" "$mk/sdk/linux64/libsteam_api.so"
    check 'make_kit_linux.sh: the notice (the agreement, the MIT Steam link) and both SHA-256 values; VERSION.txt has the SHA-256' bash -c \
        'n=$1/data/licenses/Steamworks-SDK-NOTICE.txt; s=$(sha256sum "$2" | cut -d" " -f1); w=$(sha256sum "$3" | cut -d" " -f1)
         grep -q "Steamworks SDK Access Agreement" "$n" && grep -q "squadala-steam-link (MIT" "$n" && grep -q "sha256 $s" "$n" && grep -q "sha256 $w" "$n" &&
         grep -qx "libsteam_api.so: $s (sha256; Valve.s Steamworks SDK file, unchanged)" "$1/VERSION.txt"' _ "$skit" "$mk/sdk/linux64/libsteam_api.so" "$mk/sdk/win64/steam_api64.dll"
    printf 'not a library\n' >"$mk/sdk-bad.so"; mkdir -p "$mk/sdk-bad/linux64"; cp "$mk/sdk-bad.so" "$mk/sdk-bad/linux64/libsteam_api.so"
    bash "$release/make_kit_linux.sh" "${mkargs[@]}" --release v0.0.0 --steam-link "$mk/squadala-steam-link" --steam-sdk "$mk/sdk-bad" --out "$mk/out-s4" >"$tmp/mks4.txt" 2>&1; export CODE=$?
    check 'make_kit_linux.sh: a release kit with a libsteam_api.so that is no x86-64 library stops' bash -c '[ $CODE -ne 0 ] && grep -q "not an x86-64 Linux library" "$1"' _ "$tmp/mks4.txt"
    env -u SQUADALA_STEAM_SDK bash "$release/make_kit_linux.sh" "${mkargs[@]}" --release v0.0.0 --test-kit --steam-link "$mk/squadala-steam-link" --out "$mk/out-s5" >"$tmp/mks5.txt" 2>&1; export CODE=$?
    check 'make_kit_linux.sh: --test-kit without libsteam_api.so: a kit and a warning, no library, no notice' bash -c \
        '[ $CODE -eq 0 ] && grep -q "WARNING (test kit): no libsteam_api.so" "$1" && [ -z "$(find "$2" -name libsteam_api.so -o -name Steamworks-SDK-NOTICE.txt)" ]' _ "$tmp/mks5.txt" "$mk/out-s5"
    rm -rf "$mk"/out-s[1-5] "$mk/sdk" "$mk/sdk-bad" "$mk/sdk-bad.so"
    for lay in clean old; do
        bash "$release/make_kit_linux.sh" --module "$mk/hookshot_coop.so" --server "$mk/coop_server" --licenses "$mk/build" \
            --builders "$mk/builders.json" --cache "$mkcache" \
            --release v0.0.0-test --test-kit --out "$mk/out-$lay" --layout $lay $zarg >"$tmp/mk.txt" 2>&1 || tail -n5 "$tmp/mk.txt"
        mtop=$mk/out-$lay/Squadala-v0.0.0-test-linux mkit=$mtop pre=
        [[ $lay == clean ]] && { mkit="$mtop/Squadala files"; pre='Squadala files/'; }
        check "make_kit_linux.sh $lay: a kit was built" [ -f "$mkit/MANIFEST.txt" ]
        check "make_kit_linux.sh $lay: MANIFEST.txt names no MANIFEST.txt.tmp" bash -c '! grep -q "MANIFEST.txt.tmp" "$1/MANIFEST.txt"' _ "$mkit"
        check "make_kit_linux.sh $lay: MANIFEST.txt lists itself once and every file of the folder, top-relative" bash -c \
            '[ "$(grep -cxF -- "${3}MANIFEST.txt" "$1/MANIFEST.txt")" = 1 ] && diff <(grep -v "^#" "$1/MANIFEST.txt") <(cd "$2" && find . -type f | sed "s|^\./||" | LC_ALL=C sort)' _ "$mkit" "$mtop" "$pre"
        check "make_kit_linux.sh $lay: no temp file left in the kit" bash -c '[ -z "$(find "$1" -name "*.tmp")" ]' _ "$mtop"
        # row 489: every kit 0.12.0-0.13.1 had voices.py but not the voice table it reads (Character Select made no voices)
        check "make_kit_linux.sh $lay: voice_table.json is in the kit beside voices.py, byte for byte, and in MANIFEST.txt" bash -c \
            'cmp -s "$2/tools/puppet_pack/voice_table.json" "$1/data/tools/puppet_pack/voice_table.json" && [ -f "$1/data/tools/puppet_pack/voices.py" ] && grep -qxF -- "${3}data/tools/puppet_pack/voice_table.json" "$1/MANIFEST.txt"' _ "$mkit" "$repo" "$pre"
        check "make_kit_linux.sh $lay: scripts/kit-layout.sh is in it (the layout move, also in the bridge)" [ -f "$mkit/scripts/kit-layout.sh" ]
        check "make_kit_linux.sh $lay: Longshot 4 only: the builder list, the zstd, PIN-v4 and LINUX.txt (the builder Python); no Longshot 3 build" bash -c \
            '[ -f "$1/scripts/squadala-builders.json" ] && [ -x "$1/scripts/zstd" ] && [ -f "$1/data/longshot/PIN-v4" ] && [ -f "$1/data/longshot/LINUX.txt" ] &&
             for f in scripts/build.sh scripts/apply_patch.py scripts/game-core-files.txt scripts/discord_status.py data/longshot/PIN data/longshot/patches; do [ ! -e "$1/$f" ] || exit 1; done' _ "$mkit"
        check "make_kit_linux.sh $lay: SOURCE.txt names patches-v4 and PIN-v4's commit" bash -c \
            'grep -q "hookshot/patches-v4" "$1/data/licenses/SOURCE.txt" && grep -qF "$(sed -n "s/^commit=//p" "$2/hookshot/PIN-v4")" "$1/data/licenses/SOURCE.txt"' _ "$mkit" "$repo"
        if [[ $lay == clean ]]; then
            check 'make_kit_linux.sh clean: the top is start-squadala.sh, start-squadala-local-coop.sh, collect-logs.sh, Tools, "Squadala files"' \
                [ "$(cd "$mtop" && ls -A | LC_ALL=C sort | tr '\n' '|')" = 'Squadala files|Tools|collect-logs.sh|start-squadala-local-coop.sh|start-squadala.sh|' ]
            check 'make_kit_linux.sh clean: Tools holds README.txt, revert.sh, the Character Select files, choose-game-file.sh and uninstall-squadala.sh, executable' bash -c \
                '[ "$(cd "$1/Tools" && LC_ALL=C ls | tr "\n" "|")" = "README.txt|choose-game-file.sh|reinstall-character-select.sh|revert.sh|uninstall-character-select.sh|uninstall-squadala.sh|" ] && [ -x "$1/Tools/uninstall-squadala.sh" ] && [ -x "$1/Tools/choose-game-file.sh" ] && [ -f "$1/Squadala files/scripts/uninstall.sh" ] && [ -x "$1/Tools/revert.sh" ] && [ -x "$1/collect-logs.sh" ]' _ "$mtop"
        else
            check 'make_kit_linux.sh old: the flat top of 0.14.0 (revert.sh, README.txt, VERSION.txt at the top; no Tools)' bash -c \
                '[ -x "$1/revert.sh" ] && [ -f "$1/README.txt" ] && [ -f "$1/VERSION.txt" ] && [ ! -e "$1/Tools" ] && [ ! -e "$1/Squadala files" ] && ! grep -q "Tools/\|Squadala files/" "$1/README.txt"' _ "$mtop"
        fi
        if [[ -z $zarg ]]; then
            z=$mk/out-$lay/Squadala-v0.0.0-test-linux
            if [[ $lay == clean ]]; then
                check 'make_kit_linux.sh clean: the checksum is Squadala-<tag>-linux.sha256 (no .zip.sha256)' bash -c \
                    '[ -f "$1.sha256" ] && [ ! -e "$1.zip.sha256" ] && grep -qx "[0-9a-f]\{64\}  ${1##*/}.zip" "$1.sha256"' _ "$z"
            else
                check 'make_kit_linux.sh old: the checksum is Squadala-<tag>-linux.zip.sha256 (what 0.11.3-0.14.0 updaters take)' bash -c \
                    '[ -f "$1.zip.sha256" ] && [ ! -e "$1.sha256" ]' _ "$z"
            fi
        fi
    done
else
    echo "skip make_kit_linux.sh cases (not Linux, or KIT_TEST_NO_MAKE_KIT)"
fi

# --- The scripts parse ---------------------------------------------------------------------
for f in "$src/start-squadala.sh" "$src/collect-logs.sh" "$src"/Tools/*.sh "$src"/scripts/*.sh "$release/make_kit_linux.sh"; do
    check "bash -n ${f#"$repo"/}" bash -n "$f"
done

if ((failed)); then echo "$failed check(s) failed"; exit 1; fi
echo 'all checks passed'
