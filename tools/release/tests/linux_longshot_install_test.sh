#!/usr/bin/env bash
# Tests for installing Squadala onto the player's Longshot 4 on Linux (tools/release/kit/linux-longshot/scripts/
# longshot-install.sh, and start.sh's way through it), on a fake Longshot, a fake kit and stand-in programs. No network,
# no game.
#   bash tools/release/tests/linux_longshot_install_test.sh
set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
release=$(dirname "$here")
scripts=$release/kit/linux-longshot/scripts
tmp=$(mktemp -d "${TMPDIR:-/tmp}/oot-coop-install-test-XXXXXX")
trap '[ -n "${KEEP_TMP-}" ] || rm -rf "$tmp"' EXIT
root="$tmp/a player"   # (a space in the path)
kit="$root/kit"
export HOME="$root/home" KIT=$kit OOT_COOP_FETCH_LOCAL=1 KIT_FETCH_WAIT=0 OOT_COOP_TEST_FREE_KB=1 KIT_NUP_ROOTS=''
unset XDG_DATA_HOME XDG_CACHE_HOME SQUADALA_HOME
mkdir -p "$HOME" "$kit/scripts" "$kit/data/longshot" "$root/release"
. "$scripts/lib.sh"
. "$scripts/longshot-find.sh"
. "$scripts/longshot-install.sh"
failed=0
check() {  # check "what" command...
    local what=$1
    shift
    if "$@"; then echo "ok   $what"; else echo "FAIL $what"; failed=$((failed + 1)); fi
}
eq() { [[ $1 == "$2" ]] || { echo "     got:  $1"; echo "     want: $2"; return 1; }; }
has() { [[ $1 == *"$2"* ]] || { echo "     got: $1"; return 1; }; }
tree() { find "$1" -printf '%p|%y|%s|%T@\n' | LC_ALL=C sort; }

check 'JSON: a quote and a backslash come back as written' bash -c '
    . "$1/lib.sh"; t="a \"b\" c\\d"
    printf "{\"k\": \"%s\"}\n" "$(json_esc "$t")" >"$2"
    [[ $(json_flat_get "$(json_flat "$2")" k) == "$t" && $(json_str "$2" k) == "$t" ]]' _ "$scripts" "$tmp/esc.json"

# --- The player's Longshot: a launcher install with a played profile ------------------------------------------------
data=$HOME/.local/share/longshot
theirs=$data/versions/4.0.0
mkdir -p "$theirs" "$data/profiles/default/saves/save/acct" "$data/profiles/default/settings" "$data/profiles/default/mods"
cat >"$theirs/Longshot" <<'STUB'
#!/usr/bin/env bash
printf '{\n  "build": {\n    "folder": "/nowhere"\n  },\n  "platform": "linux-x64"\n}\n'
STUB
chmod +x "$theirs/Longshot"
base_sha=$(sha256_of "$theirs/Longshot")
printf '{"v":1,"version":"v4.0.0","platform":"linux-x64","full":{"name":"x","size":1,"sha256":"%s"},"program":"Longshot"}\n' \
    "$base_sha" >"$theirs/longshot_release.json"
game="$root/my games/oot.nup"
mkdir -p "$(dirname "$game")" && printf 'NUP\001nup\n' >"$game"
# (issue 435: their Longshot builds with DLSS, NVIDIA's license accepted there: Squadala's profile never copies it)
printf '{"v":1,"name":"p","last_played":"2026-12-01T00:00:00Z","language":"en","upscalers":["fsr3","dlss"],"licenses":{"nvidia":"%s"},"game":"%s"}\n' \
    "$SQUADALA_DLSS_PIN" "$game" >"$data/profiles/default/profile.json"
echo theirs >"$data/profiles/default/saves/save/acct/slot_1"
echo s >"$data/profiles/default/settings/video.txt"
echo m >"$data/profiles/default/mods/a-mod.txt"

# --- Our release and kit --------------------------------------------------------------------------------------------
ours="$root/release/squadala-builder-1.0-linux-x64"
cat >"$ours" <<'STUB'
#!/usr/bin/env bash
dir=$(cd "$(dirname "$0")" && pwd)
printf '%s | cache=%s\n' "$*" "${LONGSHOT_CACHE-}" >>"$dir/calls.txt"
case $1 in
    info) [[ -n ${FAKE_FAIL_INFO-} ]] && exit 3; printf '{\n  "build": {\n    "folder": "%s/builds/sq"\n  },\n  "platform": "linux-x64"\n}\n' "$dir" ;;
    build) [[ -f $dir/fail-build ]] && exit 7; mkdir -p "$dir/builds/sq/logs" ;;
    play) if [[ -n ${FAKE_RESTART_MARK-} && ! -e $FAKE_RESTART_MARK ]]; then : >"$FAKE_RESTART_MARK"; exit 75; fi ;;
    mod) case " $* " in
            *" installed "*) printf '{"ok": true, "command": "installed", "result": {"mods": %s}}\n' "${FAKE_INSTALLED:-[]}" ;;
            *" allow "*) [[ " $* " == *" ${FAKE_ALLOW_FAIL:-none} "* ]] && exit 1; printf '{"ok": true, "result": {"accepted": true}}\n' ;;
         esac ;;
esac
exit 0
STUB
write_list() {  # the release's list for the program at $ours
    printf '{\n "decode": ["-d", "--long=31"],\n "longshot": {"commit": "c", "tag": "v4.0.0"},\n "platforms": {"linux-x64": {"deltas": {%s}, "full": {"name": "%s", "sha256": "%s", "size": %s}, "program": "Longshot"}},\n "url": "%s/",\n "v": 1,\n "version": "1.0"\n}\n' \
        "${1-}" "${ours##*/}" "$(sha256_of "$ours")" "$(stat -c %s "$ours")" "$root/release" >"$kit/scripts/squadala-builders.json"
}
# (their program is a base of the list either way; with no zstd on this PC the whole file is downloaded)
delta=$(printf '"%s": {"base": "v4.0.0", "name": "d.zst", "sha256": "%s", "size": 1}' "$base_sha" "$base_sha")
if command -v zstd >/dev/null 2>&1; then
    zstd -q -f --long=31 --patch-from="$theirs/Longshot" "$ours" -o "$root/release/d.zst"
    delta=$(printf '"%s": {"base": "v4.0.0", "name": "d.zst", "sha256": "%s", "size": %s}' \
        "$base_sha" "$(sha256_of "$root/release/d.zst")" "$(stat -c %s "$root/release/d.zst")")
fi
write_list "$delta"
cp "$scripts"/*.sh "$scripts/problem_report.py" "$kit/scripts/"
cp "$release/kit/coop.ini.template" "$kit/scripts/"
cp "$release/kit/coop-options.ini" "$kit/data/"
echo module >"$kit/data/longshot/hookshot_coop.so"
echo tag=x >"$kit/data/longshot/PIN"
echo 1.0 >"$kit/VERSION.txt"

sq=$HOME/.local/share/squadala
ver=$sq/longshot-4.0.0
inst() { squadala_install "$kit" "$@" </dev/null 2>&1; }
before=$(tree "$data")

# --- First install --------------------------------------------------------------------------------------------------
check 'a list with a Linux program is read' squadala_builders "$kit/scripts/squadala-builders.json"
out=$(inst); code=$?
check 'install succeeds' eq "$code" 0
((code == 0)) || printf '%s\n' "$out"
check 'it says their Longshot is not changed' has "$out" 'Your Longshot is not changed.'
check 'our program is the released file' eq "$(sha256_of "$ver/Longshot")" "$(sha256_of "$ours")"
! command -v zstd >/dev/null 2>&1 || check 'made from their program by the delta' has "$out" 'made from your Longshot v4.0.0'
check 'the module, its coop.ini and the kit pointer' bash -c '
    [[ -f $1/hookshot_coop.so && -f $1/coop-options.ini && $(cat "$1/coop-kit.txt") == "$2/data" ]] &&
    grep -qx "# server =.*" "$1/coop.ini"' _ "$ver/squadala" "$kit"
check 'the build runs with their cache and our profile' has "$(cat "$ver/calls.txt")" \
    "build --profile $sq/profile --game $game --output user | cache=$HOME/.cache/longshot/longshot-builder"
check 'their saves and settings copied once, no mods' bash -c '
    [[ $(cat "$1/saves/save/acct/slot_1") == theirs && -f $1/settings/video.txt && ! -e $1/mods ]]' _ "$sq/profile"
check 'our profile: their language and upscaler' eq \
    "$(json_flat_get "$(json_flat "$sq/profile/profile.json")" language) $(json_flat_get "$(json_flat "$sq/profile/profile.json")" upscalers/0)" 'en fsr3'
check 'issue 435: their DLSS is not copied (only the builder writes it, with its license)' eq "$(squadala_profile_upscalers "$sq/profile")" fsr3
check 'issue 435: no one to ask: nothing asked, nothing recorded' eq "$(squadala_install_get upscalers_asked)" ''
check 'install.json names the game folder' eq "$(squadala_install_get game_dir)" "$ver/builds/sq"
# (row 2147: problem_report.py's lost-device mark outlives the starts that write install.json again)
mark=$(mktemp -d)
squadala_write_install "$mark" v 1 game_dir /g
check 'the lost-device mark: none without a loss' eq "$(cat "$mark/install.json")" "$(printf '{\n  "v": "1",\n  "game_dir": "/g"\n}')"
printf '{\n  "devlost_seen": "2026-12-01",\n  "v": "1"\n}\n' >"$mark/install.json"
squadala_write_install "$mark" v 2 game_dir /g
check 'the lost-device mark is kept' eq "$(json_str "$mark/install.json" v) $(json_str "$mark/install.json" devlost_seen)" '2 2026-12-01'
rm -rf -- "$mark"
check 'nothing written under their Longshot' eq "$(tree "$data")" "$before"

# --- Issue 435: a profile listing DLSS without NVIDIA's license (a 0.14.0/0.14.1 kit copied it) builds without it --------
cp "$sq/profile/profile.json" "$tmp/profile-435.json"
sed -i 's/"upscalers": \["fsr3"\]/"upscalers": ["fsr3", "dlss"]/' "$sq/profile/profile.json"
check 'issue 435: the profile lists dlss (test setup)' eq "$(squadala_profile_upscalers "$sq/profile")" fsr3,dlss
: >"$ver/calls.txt"
out=$(inst); code=$?
check 'issue 435: no terminal: the build goes on without DLSS (--upscaler fsr3), never refused' bash -c '
    [[ $1 == 0 ]] && grep -q "^build --profile .* --upscaler fsr3 --output user" "$2"' _ "$code" "$ver/calls.txt"
check 'issue 435: it says DLSS was left out and how to have it' has "$out" 'To have DLSS: bash start-squadala.sh --dlss from a terminal.'
cp "$tmp/profile-435.json" "$sq/profile/profile.json"

# squadala_upscaler_args on its own: PROFILE THEIRS ASKED MODE, a terminal faked (kit_tty) with the typed line on stdin
up_prof=$tmp/up-profile
mkdir -p "$up_prof"
up_json() {  # UPSCALERS(json list body) [NVIDIA PIN]
    printf '{"v": 1, "name": "Squadala", "upscalers": [%s]%s}\n' "$1" "${2:+, \"licenses\": {\"nvidia\": \"$2\"}}" >"$up_prof/profile.json"
}
up_run() {  # TTY(0|1) ANSWER THEIRS ASKED MODE: prints "<args>|<asked>"
    (
        if (($1)); then kit_tty() { true; }; else kit_tty() { false; }; fi
        squadala_upscaler_args "$up_prof" "$3" "$4" "$5" >/dev/null <<<"$2"
        printf '%s|%s' "${SQUADALA_UP_ARGS[*]-}" "$SQUADALA_UP_ASKED"
    )
}
up_json '"fsr3", "dlss"'
check 'up: dlss without license, no terminal -> --upscaler fsr3, not recorded as asked' eq "$(up_run 0 '' '' '' '')" '--upscaler fsr3|'
up_json '"dlss"'
check 'up: only dlss without license, no terminal -> --upscaler none' eq "$(up_run 0 '' '' '' '')" '--upscaler none|'
up_json '"dlss"' "$SQUADALA_DLSS_PIN"
check 'up: dlss with the license at the pin -> nothing' eq "$(up_run 1 y dlss '' '')" '|'
up_json '"dlss"' 0000000000000000000000000000000000000000
check 'up: dlss with an old pin, yes -> --accept-licenses nvidia, asked' eq "$(up_run 1 y '' '' '')" '--accept-licenses nvidia|dlss'
check 'up: dlss with an old pin, no -> taken off the list, asked' eq "$(up_run 1 n '' '' '')" '--upscaler none|dlss'
check 'up: dlss in the profile without license is asked even when asked before' eq "$(up_run 1 y '' dlss '')" '--accept-licenses nvidia|dlss'
up_json '"fsr3"'
check 'up: their Longshot has dlss, yes -> the whole list plus dlss, license' eq "$(up_run 1 yes fsr3,dlss '' '')" '--upscaler fsr3,dlss --accept-licenses nvidia|dlss'
check 'up: their Longshot has dlss, no -> nothing changed, asked' eq "$(up_run 1 n fsr3,dlss '' '')" '|dlss'
check 'up: their Longshot has dlss, asked before -> not asked again' eq "$(up_run 1 y fsr3,dlss dlss '')" '|dlss'
check 'up: their Longshot has dlss, no terminal -> nothing, not asked' eq "$(up_run 0 y fsr3,dlss '' '')" '|'
check 'up: their Longshot has dlss, a restart from the game -> not asked' eq "$(SQUADALA_RESTART=1 up_run 1 y fsr3,dlss '' '')" '|'
check 'up: --dlss asks even when asked before' eq "$(up_run 1 y '' dlss on)" '--upscaler fsr3,dlss --accept-licenses nvidia|dlss'
check 'up: --dlss without a terminal -> nothing' eq "$(up_run 0 y '' '' on)" '|'
up_json '"fsr3", "dlss"' "$SQUADALA_DLSS_PIN"
check 'up: --no-dlss -> --upscaler fsr3' eq "$(up_run 0 '' '' '' off)" '--upscaler fsr3|dlss'
check 'up: --dlss when it is in already -> nothing' eq "$(up_run 1 y '' '' on)" '|'
check 'up: the DLSS pin is the Windows kit'"'"'s (upscalers-v4.ps1 dlss Pin)' \
    grep -q "Repo = 'NVIDIA/DLSS'; Pin = '$SQUADALA_DLSS_PIN'" "$release/kit/scripts/upscalers-v4.ps1"
check 'start.sh passes --dlss and --no-dlss on to Longshot 4' grep -q -- '--dlss | --no-dlss) install_args+=' "$scripts/start.sh"

# --- The next start, then an update whose build fails ---------------------------------------------------------------
echo mine >"$sq/profile/saves/save/acct/slot_1"
out=$(inst); code=$?
check 'second start: succeeds, no update said, no download' bash -c '[[ $1 == 0 && $2 != *Updating* && $2 != *Downloading* ]]' _ "$code" "$out"
check 'second start: the Squadala save is kept' eq "$(cat "$sq/profile/saves/save/acct/slot_1")" mine
old_sha=$(sha256_of "$ver/Longshot")
echo '# newer' >>"$ours"
write_list
touch "$ver/fail-build"
out=$(inst); code=$?
check 'a failed build fails the install and keeps the program before' bash -c '[[ $1 == 1 && $2 == *"did not finish (code 7)"* ]]' _ "$code" "$out"
check 'the program before is kept' eq "$(sha256_of "$ver/Longshot.previous")" "$old_sha"
rm "$ver/fail-build"
out=$(inst --repair); code=$?
check 'the retry builds, removes it and checks the game folder' bash -c '[[ $1 == 0 && ! -e $2/Longshot.previous ]] && grep -q "^verify --profile .* --repair" "$2/calls.txt"' _ "$code" "$ver"

# --- A shader preparation that stopped: tried once more per failed key (squadala_shader_retry; Windows: Get-SquadalaShaderRetry) ---
gd=$ver/builds/sq
note=$gd/cache/longshot_prepare_failed_key.txt
mkdir -p "$gd/cache"
out=$(inst); code=$?
check 'shaders: nothing stopped, nothing said, no key kept' bash -c '[[ $1 == 0 && $2 != *shaders:* && $2 != *"shader preparation"* ]]' _ "$code" "$out"
echo 'key-one' >"$note"; : >"$gd/cache/longshot_prepare_skipped"
out=$(SQUADALA_RESTART=1 inst); code=$?
check 'shaders: on a restart from the game the note is kept and the next start is promised' bash -c '[[ $1 == 0 && $2 == *"not on a restart"* && -f $3 ]]' _ "$code" "$out" "$note"
out=$(inst); code=$?
check 'shaders: one retry: said before, the note removed, the key kept, said after (the stand-in build leaves the mark)' bash -c '[[ $1 == 0 && $2 == *"stopped (nothing moved"* && $2 == *"Preparing the shaders once more"* && $2 == *"stopped again"* && ! -f $3 ]]' _ "$code" "$out" "$note"
check 'shaders: the key is in install.json' eq "$(squadala_install_get shader_retry)" key-one
check 'shaders: the other install.json keys are still there' bash -c '[[ -n $1 && -n $2 ]]' _ "$(squadala_install_get game_dir)" "$(squadala_install_get program_sha256)"
echo 'key-one' >"$note"
out=$(inst); code=$?
check 'shaders: the same key again: said, left, not removed (no loop), the start goes on' bash -c '[[ $1 == 0 && $2 == *"not again"* && $2 != *"Preparing the shaders once more"* && -f $3 ]]' _ "$code" "$out" "$note"
echo 'key-two' >"$note"
out=$(inst); code=$?
check 'shaders: a new key is tried once' bash -c '[[ $1 == 0 && $2 == *"Preparing the shaders once more"* && ! -f $3 ]]' _ "$code" "$out" "$note"
check 'shaders: the new key is kept' eq "$(squadala_install_get shader_retry)" key-two
rm -f "$gd/cache/longshot_prepare_skipped"
echo 'key-three' >"$note"
out=$(inst); code=$?
check 'shaders: a run that gets to its end (no mark, no note after the build): prepared again' bash -c '[[ $1 == 0 && $2 == *"prepared again"* ]]' _ "$code" "$out"
rm -f "$note"; : >"$gd/cache/longshot_prepare_skipped"
out=$(inst); code=$?
check 'shaders: a mark with no note: the builder prepares in this build, nothing removed' bash -c '[[ $1 == 0 && $2 == *"Longshot prepares them again"* && -f $3 ]]' _ "$code" "$out" "$gd/cache/longshot_prepare_skipped"
rm -f "$gd/cache/longshot_prepare_skipped"
echo 'key-four' >"$note"; touch "$ver/fail-build"
out=$(inst); code=$?
check 'shaders: a build that fails after the retry: said it is tried at the next start, the install fails as before' bash -c '[[ $1 == 1 && $2 == *"tried once more at the next start"* ]]' _ "$code" "$out"
rm -f "$ver/fail-build" "$note"
# --- A Longshot version update: the player's own co-op files go to the new version's module home --------------------
echo 'name = Tester' >"$ver/squadala/coop.ini"
echo mine >"$ver/squadala/player-key.txt"
echo mine >"$ver/squadala/coop-options.ini"
mkdir -p "$ver/squadala/gold-race" && echo mine >"$ver/squadala/gold-race/playthroughs.txt"
ver41=$sq/longshot-4.1.0
mkdir -p "$ver41/squadala" && echo 'already there' >"$ver41/squadala/coop-options.ini"
squadala_install_module "$kit" "$ver41" "$ver"
check 'new version: the name, key and race records are carried, a file already there is kept' eq \
    "$(cat "$ver41/squadala/coop.ini" "$ver41/squadala/player-key.txt" "$ver41/squadala/gold-race/playthroughs.txt" "$ver41/squadala/coop-options.ini" 2>&1)" \
    $'name = Tester\nmine\nmine\nalready there'
rm -rf "$ver41"
# (the Steam link, design-steam-relay-0144: beside the module in its home, runnable; a kit without it puts none)
printf '#!/bin/sh\n' >"$kit/data/longshot/squadala-steam-link"; printf '480\n' >"$kit/data/longshot/steam_appid.txt"
printf 'valve\n' >"$kit/data/longshot/libsteam_api.so"   # (Steam's library, release kits)
mkdir -p "$ver41/squadala"
squadala_install_module "$kit" "$ver41" "$ver"
check 'the Steam link and steam_appid.txt go beside the module, runnable' bash -c \
    '[[ -x $1/squadala-steam-link && $(cat "$1/steam_appid.txt") == 480 ]]' _ "$ver41/squadala"
check "the kit's libsteam_api.so goes beside the Steam link (its find_dll looks there first)" bash -c \
    '[[ $(cat "$1/libsteam_api.so") == valve ]]' _ "$ver41/squadala"
rm -rf "$ver41" "$kit/data/longshot/squadala-steam-link" "$kit/data/longshot/steam_appid.txt" "$kit/data/longshot/libsteam_api.so"
mkdir -p "$ver41/squadala"
squadala_install_module "$kit" "$ver41" "$ver"
check 'a kit without the Steam link (or a virus checker took its files) puts none' bash -c '[[ ! -e $1/squadala-steam-link && ! -e $1/libsteam_api.so ]]' _ "$ver41/squadala"
rm -rf "$ver41"

# --- Saves: a 0.13 game in the kit comes first (a second PC user: a fresh Squadala home) ----------------------------
mkdir -p "$kit/data/game/user/save/acct" "$kit/data/game/user/save/acct-coop"
echo v3 >"$kit/data/game/user/save/acct/slot_1"
echo guest >"$kit/data/game/user/save/acct-coop/slot_1"
export SQUADALA_HOME="$root/second home"
out=$(inst); code=$?
check 'the 0.13 saves are taken before Longshot'\''s, not the guest folder' bash -c '
    [[ $1 == 0 && $(cat "$2/saves/save/acct/slot_1") == v3 && ! -e $2/saves/save/acct-coop ]]' _ "$code" "$SQUADALA_HOME/profile"
export SQUADALA_HOME="$root/third home"
out=$(FAKE_FAIL_INFO=1 inst); code=$?
check 'a program that does not say its game folder after the build: said, the start goes on' bash -c '[[ $1 == 0 && $2 == *"did not say where it built the game"* ]]' _ "$code" "$out"
out=$(inst); code=$?
check 'the next start gets the folder' eq "$(squadala_install_get game_dir)" "$SQUADALA_HOME/longshot-4.0.0/builds/sq"
unset SQUADALA_HOME

# --- The profile's game file gone (moved, or a reinstall that kept the profile): said, the next source asked (the kit's
# game-files.txt here; a terminal asks), the new place stored in the profile, the next start takes it ---
moved="$root/moved games/oot.nup"
mkdir -p "$(dirname "$moved")" && printf 'NUP\001nup\n' >"$moved"
mv "$game" "$game.gone"
printf '%s\n' "$moved" >"$kit/data/game-files.txt"
out=$(inst); code=$?
check 'dead game path: said, built from the new file' bash -c '[[ $1 == 0 && $2 == *"is not at $3 any more"* && $(grep "^build " "$5" | tail -n1) == *"--game $4 --output"* ]]' _ "$code" "$out" "$game" "$moved" "$ver/calls.txt"
((code == 0)) || printf '%s\n' "$out"
check 'dead game path: the new place stored in the profile' eq "$(json_str "$sq/profile/profile.json" game)" "$moved"
check 'dead game path: the rest of the profile kept' eq "$(json_flat_get "$(json_flat "$sq/profile/profile.json")" language) $(json_flat_get "$(json_flat "$sq/profile/profile.json")" name)" 'en Squadala'
rm "$kit/data/game-files.txt"
out=$(inst); code=$?
check 'dead game path: the next start takes the stored file and says nothing of it' bash -c '[[ $1 == 0 && $2 != *"any more"* && $(grep "^build " "$4" | tail -n1) == *"--game $3 --output"* ]]' _ "$code" "$out" "$moved" "$ver/calls.txt"
mv "$game.gone" "$game"

# --- A stored game file that is no .nup (report Sammy-Sama 12-10, 0.14.0: longshot.exe given and stored): said as wrong,
# dropped, the next source (their Longshot profile's .nup here) taken and stored in its place ---
exe="$root/LongshotLauncher-data/builds/v3.0.0-rc.3/longshot.exe"
mkdir -p "$(dirname "$exe")" && printf 'MZ program\n' >"$exe"
squadala_set_profile_game "$sq/profile" "$exe"
printf '%s\n' "$moved" >"$kit/data/game-files.txt"
out=$(inst); code=$?
check 'stored exe: said as wrong, built from the .nup' bash -c '[[ $1 == 0 && $2 == *"stored game file is wrong"* && $2 != *"any more"* && $(grep "^build " "$4" | tail -n1) == *"--game $3 --output"* ]]' _ "$code" "$out" "$game" "$ver/calls.txt"
((code == 0)) || printf '%s\n' "$out"
check 'stored exe: the .nup stored in its place' eq "$(json_str "$sq/profile/profile.json" game)" "$game"
rm "$kit/data/game-files.txt"
mkdir -p "$tmp/pg" && printf '{\n  "v": 1,\n  "mods": [{"id": "x"}]\n}\n' >"$tmp/pg/profile.json"
squadala_set_profile_game "$tmp/pg" '/a "b"/g.nup'
check 'set game: put first when the profile had none, every other byte kept' eq "$(cat "$tmp/pg/profile.json")" "$(printf '{"game": "/a \\"b\\"/g.nup", \n  "v": 1,\n  "mods": [{"id": "x"}]\n}')"

# --- fix-native-tabs-cs: the kit's own Character Select copy's ExeFS code accepted before the build (no trust window);
# a copy put in by hand (no coop-charsel.txt) is the player's; one accepted already is left ---
cs="$sq/profile/mods/OoT Character Select"
mkdir -p "$cs/exefs" "$sq/profile/mods/hand/exefs"
echo ips >"$cs/exefs/E0F3.ips"; echo ips >"$sq/profile/mods/hand/exefs/a.ips"
echo 'v0.2.2' >"$cs/coop-charsel.txt"
# (fix-owner5b-u3, review CHANGES 1: the pin's folder only, and only the pinned code: code_sha256=)
printf 'folder=OoT Character Select\ncode_sha256=%s\n' "$(sha256_of "$cs/exefs/E0F3.ips")" >"$kit/data/longshot/CHARACTER-SELECT.txt"
export FAKE_INSTALLED='[{"id": "local/OoT Character Select", "kind": "files", "path": "mods/OoT Character Select", "trust": {"accepted": false, "asks": true}, "sha256": "ab12"}, {"id": "local/hand", "kind": "files", "path": "mods/hand", "trust": {"accepted": false, "asks": true}, "sha256": "cd34"}]'
# (review CHANGES 2: the list of mods is read with python3; a box without it says so and skips these checks)
if { python3 -c '' || python -c ''; } >/dev/null 2>&1 </dev/null; then
: >"$ver/calls.txt"
out=$(inst); code=$?
seq=$(cut -d'|' -f1 "$ver/calls.txt" | grep -E '^(mod |build )' | tr '\n' '#')
check 'code: installed, the kit copy allowed with its hash, then the build' has "$seq" "mod --profile $sq/profile --output json installed #mod --profile $sq/profile --output json allow local/OoT Character Select --yes --sha256 ab12 #build --profile"
((code == 0)) || printf '%s\n' "$out"
check 'code: said' has "$out" 'OoT Character Select: its code patch accepted (the kit installed it)'
check 'code: a copy put in by hand is not allowed by the kit' bash -c '! grep -q "allow local/hand" "$1"' _ "$ver/calls.txt"
echo foreign >"$cs/exefs/other.ips"
: >"$ver/calls.txt"; out=$(inst)
check 'code: a foreign .ips beside the kit code: no allow, said' bash -c '! grep -q " allow " "$1" && [[ $2 == *"did not put there (other.ips"* ]]' _ "$ver/calls.txt" "$out"
rm -f "$cs/exefs/other.ips"
export FAKE_INSTALLED='[{"id": "local/OoT Character Select", "kind": "files", "path": "mods/OoT Character Select", "trust": {"accepted": true, "asks": false}, "sha256": "ab12"}]'
: >"$ver/calls.txt"; out=$(inst)
check 'code: accepted already: no allow' bash -c '! grep -q " allow " "$1" && grep -q " installed" "$1"' _ "$ver/calls.txt"
export FAKE_INSTALLED='[{"id": "local/OoT Character Select", "kind": "files", "path": "mods/OoT Character Select", "trust": {"accepted": false, "asks": true}, "sha256": "ab12"}]'
out=$(FAKE_ALLOW_FAIL=ab12 inst); code=$?
check 'code: refused: one line, the start goes on' bash -c '[[ $1 == 0 && $2 == *"OoT Character Select: its code patch was not accepted (exit 1). Accept it in the Mods tab."* ]]' _ "$code" "$out"
else
    echo "skip code: installed/said/refused (no python3 on this box: the kit says it did not check, see squadala_approve_kit_code)"
fi
rm -rf "$cs/exefs"; : >"$ver/calls.txt"; out=$(inst)
check 'code: no exefs, no call' bash -c '! grep -q "^mod " "$1"' _ "$ver/calls.txt"
rm -rf "$cs" "$sq/profile/mods/hand"; unset FAKE_INSTALLED

# --- build-legacy-glitches-0144: the mods the kit carries whole (data/longshot/mods/<folder>: Legacy Glitches by Layz) put
# into the profile stamped, never switched on, their code accepted (Longshot builds it behind its switch); again: nothing ---
mkdir -p "$kit/data/longshot/mods"
cp -R -- "${BASH_SOURCE%/*}/../kit/hookshot/mods/." "$kit/data/longshot/mods/"
mv -- "$kit/data/longshot/mods/legacy-glitches/code" "$kit/data/longshot/mods/legacy-glitches/exefs"   # (as make_kit_linux.sh does)
lgp="$sq/profile/mods/legacy-glitches"
rm -rf "$lgp"
export FAKE_INSTALLED='[{"id": "layz/legacy-glitches", "kind": "manifest", "path": "mods/legacy-glitches", "enabled": false, "trust": {"accepted": false, "asks": true}, "sha256": "ef56"}]'
if { python3 -c '' || python -c ''; } >/dev/null 2>&1 </dev/null; then
: >"$ver/calls.txt"
out=$(inst); code=$?
check 'legacy: put into the profile, stamped, said off' bash -c '[[ $1 == 0 && -f $2/exefs/legacy_native_hss.pchtxt && -s $2/coop-bundled.txt && $3 == *"Legacy Glitches: added in the Mods tab (off until you switch it on there)"* ]]' _ "$code" "$lgp" "$out"
((code == 0)) || printf '%s\n' "$out"
check 'legacy: its code accepted (its mod.toml id), never switched on' bash -c 'grep -q "allow layz/legacy-glitches --yes --sha256 ef56" "$1" && ! grep -q "enable layz/legacy-glitches" "$1" && ! grep -q "layz/legacy-glitches" "$2"' _ "$ver/calls.txt" "$sq/profile/profile.json"
stamp1=$(cat "$lgp/coop-bundled.txt")
: >"$ver/calls.txt"; out=$(inst)
check 'legacy: the same kit again: nothing said, the same stamp' bash -c '[[ $1 != *"Legacy Glitches: added"* && $1 != *"Legacy Glitches: updated"* && $(cat "$2/coop-bundled.txt") == "$3" ]]' _ "$out" "$lgp" "$stamp1"
echo '// mine' >>"$lgp/exefs/legacy_native_hss.pchtxt"
: >"$ver/calls.txt"; out=$(inst)
check 'legacy: a patch the player changed: kept, not accepted by the kit' bash -c '! grep -q "allow layz/legacy-glitches" "$1" && grep -q "// mine" "$2/exefs/legacy_native_hss.pchtxt" && [[ $3 == *"did not put there (legacy_native_hss.pchtxt"* ]]' _ "$ver/calls.txt" "$lgp" "$out"
else
    echo "skip legacy: (no python3 on this box: the kit says it did not check, see squadala_approve_kit_code)"
fi
rm -rf "$lgp" "$kit/data/longshot/mods"; unset FAKE_INSTALLED

# --- The puppet pack (phase I6): made into mods/_coop-puppet.new before the build, swapped in, switched on once -------
if { python3 -c '' || python -c ''; } >/dev/null 2>&1 </dev/null; then
# (the fake pack tool needs no zstandard: the PC's Python as it is; the choice itself is tested below)
export OOT_COOP_PACK_PY=$(command -v python3 2>/dev/null || command -v python)
tooldir="$kit/data/tools/puppet_pack"
mkdir -p "$tooldir"
cat >"$tooldir/build.py" <<'PY'
import os, sys
a = sys.argv
mod = a[a.index("--mod-dir") + 1]
os.makedirs(mod, exist_ok=True)
with open(os.environ["PACK_RUNS"], "a") as f:
    f.write("%s %s\n" % (a[a.index("--romfs") + 1], os.path.basename(mod)))
if os.environ.get("FAKE_PACK_FAIL"):
    open(os.path.join(mod, "half.txt"), "w").write("half")
    sys.exit(5)
look = {"gear": "coop_look/gear.bin"}
os.makedirs(os.path.join(mod, "coop_look"), exist_ok=True)
open(os.path.join(mod, "coop_look", "gear.bin"), "w").write("g")
os.makedirs(os.path.join(mod, "coop_self"), exist_ok=True)   # (your own green copy: fix-pack-stale-why-0144)
open(os.path.join(mod, "coop_self", "green.Angin_Tile_S_Alb.bntx.zs"), "w").write("s")
open(os.path.join(mod, "coop_puppet.json"), "w").write('{"body": "%s", "tunics": {"green": []}, "look_files": {"gear": "coop_look/gear.bin"}, "hud_icons": 0}' % os.environ.get("FAKE_PACK_BODY", ""))
PY
export PACK_RUNS="$tmp/pack-runs.txt"; : >"$PACK_RUNS"
pk=$sq/profile/mods/coop-puppet
: >"$ver/calls.txt"
out=$(FAKE_PACK_BODY=v1 inst); code=$?
check 'pack: made from the game file into the profile, stamped, no half folder left' bash -c '
    [[ $1 == 0 && $(cat "$2/coop_puppet.json") == *v1* && -s $2/.coop-stamp && ! -e $3/mods/_coop-puppet.new ]] && grep -q " _coop-puppet.new$" "$4"' _ "$code" "$pk" "$sq/profile" "$PACK_RUNS"
((code == 0)) || printf '%s\n' "$out"
check 'pack: a new one is switched on, before the build' bash -c '
    seq=$(cut -d"|" -f1 "$1" | grep -E "^(mod |build )" | tr "\n" "#"); [[ $seq == *"enable local/coop-puppet #build --profile"* ]]' _ "$ver/calls.txt"
: >"$ver/calls.txt"; : >"$PACK_RUNS"
out=$(inst)
check 'pack: the next start does not make it again' bash -c '[[ $2 == *"puppet pack: up to date"* && ! -s $1 && $(cat "$3/coop_puppet.json") == *v1* ]]' _ "$PACK_RUNS" "$out" "$pk"
echo '# tool changed' >>"$tooldir/build.py"
FAKE_PACK_FAIL=1 FAKE_PACK_BODY=v2 squadala_install "$kit" </dev/null >"$tmp/pack-fail.out" 2>&1; code=$?
check 'pack: a failed make says so for --pack (SQUADALA_PACK_MADE 0)' eq "$SQUADALA_PACK_MADE" 0
out=$(cat "$tmp/pack-fail.out")
check 'pack: a make that fails leaves the one from before, no half folder, the start goes on' bash -c '
    [[ $1 == 0 && $2 == *"the one from before stays"* && $(cat "$3/coop_puppet.json") == *v1* && ! -e $4/mods/_coop-puppet.new ]]' _ "$code" "$out" "$pk" "$sq/profile"
: >"$ver/calls.txt"
# (killed between the two renames: the pack sits in _coop-puppet.old and mods/coop-puppet is gone)
mv "$pk" "$sq/profile/mods/_coop-puppet.old"
out=$(FAKE_PACK_FAIL=1 inst)
check 'pack: killed between the renames: the pack in _coop-puppet.old is put back, not deleted' bash -c '
    [[ $(cat "$1/coop_puppet.json") == *v1* && ! -e $2/mods/_coop-puppet.old ]]' _ "$pk" "$sq/profile"
printf '{"v":1,"game":"%s","mods":[{"id":"local/coop-puppet","on":true}]}
' "$game" >"$sq/profile/profile.json"
: >"$ver/calls.txt"
out=$(FAKE_PACK_BODY=v2 inst); code=$?
check 'pack: the tool changed: made again and swapped in, not switched on again' bash -c '
    [[ $1 == 0 && $(cat "$2/coop_puppet.json") == *v2* && ! -e $3/mods/_coop-puppet.old ]] && ! grep -q " enable " "$4"' _ "$code" "$pk" "$sq/profile" "$ver/calls.txt"
: >"$PACK_RUNS"
SQUADALA_PACK_FRESH=1 FAKE_PACK_BODY=v3 squadala_install "$kit" </dev/null >"$tmp/pack-fresh.out" 2>&1
check 'pack: --pack made it (SQUADALA_PACK_MADE 1)' eq "$SQUADALA_PACK_MADE" 1
check 'pack: --pack (FRESH) makes it whatever the stamp says' bash -c '[[ $(cat "$1/coop_puppet.json") == *v3* && -s $2 ]]' _ "$pk" "$PACK_RUNS"
# (an enable that failed once: Longshot's own record is off and "copied": switched on at the next start, not made again)
printf '{"v":1,"game":"%s","mods":[{"id":"local/coop-puppet","on":false,"copied":true}]}
' "$game" >"$sq/profile/profile.json"
: >"$ver/calls.txt"; : >"$PACK_RUNS"
out=$(inst)
check 'pack: off and "copied" (a failed enable): switched on at the next start, before the build' bash -c '
    seq=$(cut -d"|" -f1 "$1" | grep -E "^(mod |build )" | tr "
" "#"); [[ $seq == *"enable local/coop-puppet #build --profile"* && ! -s $2 ]]' _ "$ver/calls.txt" "$PACK_RUNS"
printf '{"v":1,"game":"%s","mods":[{"id":"local/coop-puppet","on":false}]}
' "$game" >"$sq/profile/profile.json"
: >"$ver/calls.txt"
out=$(inst)
check 'pack: switched off by the player: left off, said' bash -c '[[ $1 == *"coop-puppet: left off (switched off in Squadala"* ]] && ! grep -q " enable " "$2"' _ "$out" "$ver/calls.txt"
# (pack_gap: a file the manifest names is gone: made again though the stamp is the same)
rm -f "$pk/coop_look/gear.bin"; : >"$PACK_RUNS"
out=$(FAKE_PACK_BODY=v4 inst)
check 'pack: a file its manifest names is gone: made again' bash -c '[[ $1 == *"coop_look/gear.bin is missing"* && -s $2 && -f $3/coop_look/gear.bin && $(cat "$3/coop_puppet.json") == *v4* ]]' _ "$out" "$PACK_RUNS" "$pk"
: >"$PACK_RUNS"
out=$(inst)
check 'pack: whole again: up to date' bash -c '[[ $1 == *"puppet pack: up to date"* && ! -s $2 ]]' _ "$out" "$PACK_RUNS"
# fix-pack-stale-why-0144 (row 1591): a pack without your own green copy (before npc-colour) is made again, same stamp
rm -f "$pk/coop_self/green.Angin_Tile_S_Alb.bntx.zs"; : >"$PACK_RUNS"
out=$(FAKE_PACK_BODY=v5 inst)
check 'pack: no own green copy: made again' bash -c '[[ $1 == *"coop_self/green.Angin_Tile_S_Alb.bntx.zs is missing"* && -s $2 && -f $3/coop_self/green.Angin_Tile_S_Alb.bntx.zs ]]' _ "$out" "$PACK_RUNS" "$pk"
# design-trial-hud-icons-0152 phase 2: a manifest without "hud_icons" (an older tool: names-only Trial HUD) is made again,
# same stamp; one with "hud_icons": 0 (no icons made) is up to date, never made on every start
printf '{"tunics": {"green": []}, "look_files": {"gear": "coop_look/gear.bin"}}' >"$pk/coop_puppet.json"; : >"$PACK_RUNS"
out=$(FAKE_PACK_BODY=v6 inst)
check 'pack: no "hud_icons" key: made again' bash -c '[[ $1 == *"Trial HUD icons"*"is missing"* && -s $2 && $(cat "$3/coop_puppet.json") == *v6*\"hud_icons\"* ]]' _ "$out" "$PACK_RUNS" "$pk"
: >"$PACK_RUNS"
out=$(inst)
check 'pack: "hud_icons": 0: up to date' bash -c '[[ $1 == *"puppet pack: up to date"* && ! -s $2 ]]' _ "$out" "$PACK_RUNS"
unset OOT_COOP_PACK_PY
else
    echo "skip pack: (no python3 on this box)"
fi

# --- fix-linux-no-coop-0141: the pack's Python must have zstandard (SteamOS's python3 has none: 0.14.0 made no pack) --
# Stand-in pythons: 'import zstandard' answers FAKE_ZSTD (1: not there); everything else runs. Only these on PATH.
pyb=$tmp/pybin; mkdir -p "$pyb"
for t in bash mkdir chmod cat rm cp mv cut sha256sum sleep dd tr dirname readlink ln sed; do   # (wrappers, not links: Git Bash copies a linked .exe away from its DLLs)
    printf '#!%s\nexec %q "$@"\n' "$BASH" "$(command -v "$t")" >"$pyb/$t"; chmod +x "$pyb/$t"
done
fakepy() {  # fakepy FILE ZSTD_RC
    mkdir -p "$(dirname "$1")"
    printf '#!%s\nfor a; do [[ $a == *"import zstandard"* ]] && exit %s; done\nexit 0\n' "$BASH" "$2" >"$1"
    chmod +x "$1"
}
pk2=$tmp/pykit; mkdir -p "$pk2/scripts" "$pk2/data/longshot"
fakepy "$pyb/python3" 1
( PATH=$pyb; squadala_pack_python "$pk2"; echo "rc=$? py=$SQUADALA_PACK_PY why=$SQUADALA_PACK_PY_WHY" ) >"$tmp/py1.out" 2>&1
check 'pack python: python3 without zstandard and no builder: none, and why names it' bash -c '
    grep -q "^rc=1 py= why=.*python3 has no zstandard package" "$1"' _ "$tmp/py1.out"
fakepy "$pyb/python3" 0
( PATH=$pyb; squadala_pack_python "$pk2"; echo "rc=$? py=$SQUADALA_PACK_PY" ) >"$tmp/py2.out" 2>&1
check 'pack python: python3 with zstandard: that one' bash -c 'grep -q "^rc=0 py=$2$" "$1"' _ "$tmp/py2.out" "$pyb/python3"
fakepy "$pk2/data/builder/image/usr/python/bin/python3" 0
( PATH=$pyb; squadala_pack_python "$pk2"; echo "rc=$? py=$SQUADALA_PACK_PY" ) >"$tmp/py3.out" 2>&1
check "pack python: Longshot's builder Python first (as the 0.13 kit)" bash -c 'grep -q "^rc=0 py=$2$" "$1"' _ "$tmp/py3.out" "$pk2/data/builder/image/usr/python/bin/python3"
# build-linux-v4-i3-0144: no build.sh (the kit is Longshot 4 only): the builder Python is got by squadala_builder_python,
# from data/longshot/LINUX.txt's AppImage (a stand-in that unpacks a python3), into Squadala home's python/, once.
rm -rf "$pk2/data/builder"; fakepy "$pyb/python3" 1
app=$tmp/Longshot-py.AppImage
printf '#!%s\n[[ $1 == --appimage-extract ]] || exit 9\nmkdir -p squashfs-root/usr/python/bin\nprintf "#!%%s\\nexit 0\\n" "%s" >squashfs-root/usr/python/bin/python3\nchmod +x squashfs-root/usr/python/bin/python3\n' "$BASH" "$BASH" >"$app"
appsha=$(sha256_of "$app")
printf 'tag=v3.2.0\nappimage=Longshot-py.AppImage\nurl=%s\nsha256=%s\n' "$app" "$appsha" >"$pk2/data/longshot/LINUX.txt"
( PATH=$pyb; SQUADALA_HOME=$tmp/pyhome; squadala_pack_python "$pk2"; echo "rc=$? py=$SQUADALA_PACK_PY" ) >"$tmp/py4.out" 2>&1
check "pack python: no zstandard on the PC: Longshot's builder Python got once into Squadala home (no build.sh), stamped, the AppImage deleted" bash -c '
    grep -q "^rc=0 py=$2/python/usr/python/bin/python3$" "$1" && grep -q "needs Python.s zstandard package" "$1" &&
    [ "$(cat "$2/python/.stamp")" = "$3" ] && [ ! -e "$2/downloads/Longshot-py.AppImage" ] && [ ! -e "$2/python.new" ]' _ "$tmp/py4.out" "$tmp/pyhome" "$appsha"
mv "$app" "$app.away"
( PATH=$pyb; SQUADALA_HOME=$tmp/pyhome; squadala_pack_python "$pk2"; echo "rc=$? py=$SQUADALA_PACK_PY" ) >"$tmp/py4b.out" 2>&1
check "pack python: the next time it is there: used, nothing downloaded" bash -c '
    grep -q "^rc=0 py=$2/python/usr/python/bin/python3$" "$1" && ! grep -q "Getting Longshot" "$1"' _ "$tmp/py4b.out" "$tmp/pyhome"
( PATH=$pyb; SQUADALA_HOME=$tmp/pyhome2; squadala_pack_python "$pk2"; echo "rc=$? py=$SQUADALA_PACK_PY why=$SQUADALA_PACK_PY_WHY" ) >"$tmp/py4c.out" 2>&1
check "pack python: its download fails: none, and why says so" bash -c '
    grep -q "^rc=1 py= why=.*builder Python could not be had (its download failed" "$1" && [ ! -e "$2/python" ]' _ "$tmp/py4c.out" "$tmp/pyhome2"
mv "$app.away" "$app"
printf 'tag=v3.2.0\nappimage=Longshot-py.AppImage\nurl=%s\nsha256=%s\n' "$app" "$(printf 'cd%.0s' {1..32})" >"$pk2/data/longshot/LINUX.txt"
( PATH=$pyb; SQUADALA_HOME=$tmp/pyhome; squadala_builder_python "$pk2"; echo "rc=$? py=$SQUADALA_BUILDER_PY" ) >"$tmp/py4d.out" 2>&1
check "builder python: one stamped for another AppImage is not taken (got again; here the download is wrong: fails, the old one kept)" bash -c '
    grep -q "^rc=1 py=$" "$1" && [ -x "$2/python/usr/python/bin/python3" ]' _ "$tmp/py4d.out" "$tmp/pyhome"
: >"$pk2/data/longshot/LINUX.txt"
( PATH=$pyb; SQUADALA_HOME=$tmp/pyhome3; squadala_builder_python "$pk2"; echo "rc=$? why=$SQUADALA_BUILDER_PY_WHY" ) >"$tmp/py4e.out" 2>&1
check "builder python: no LINUX.txt in the kit: said" grep -q "^rc=1 why=the kit has no data/longshot/LINUX.txt" "$tmp/py4e.out"
# fix-linux-appimage-python-0152 (row 2133, NixOS): a system handler for AppImages (binfmt: appimage-run) takes the file by
# the bytes "AI\x02" at offset 8 and starts the program inside. The stand-in (no '#!': bash runs it) does as the handler
# while it finds them in itself, and unpacks when they are cleared.
mkapp() {  # mkapp FILE: a stand-in AppImage with those bytes at offset 8
    { printf "#\nm='xxxAI\002'\n"
      printf '[[ $m != *AI* ]] || { echo "The Builder has no window of its own" >&2; exit 0; }\n'
      printf '[[ -z ${FAKE_FULL-} ]] || { echo "reading" >&2; printf "$HOME/x: No space left on device\\n\\n" >&2; exit 1; }\n'
      printf 'mkdir -p squashfs-root/usr/python/bin; printf "#!%%s\\nexit 0\\n" "%s" >squashfs-root/usr/python/bin/python3; chmod +x squashfs-root/usr/python/bin/python3\n' "$BASH"
    } >"$1"; chmod +x "$1"
}
app=$tmp/Longshot-py.AppImage; mkapp "$app"; appsha=$(sha256_of "$app")
mkdir -p "$tmp/un0" "$tmp/un1" "$tmp/un2"
(cd "$tmp/un0" && "$app" --appimage-extract >/dev/null 2>&1)
check 'appimage (row 2133): the stand-in run as it is unpacks nothing (the handler has it)' [ ! -e "$tmp/un0/squashfs-root" ]
squadala_appimage_unpack "$app" "$tmp/un1"
check 'appimage: unpacked past a system AppImage handler, the file as it was after it' eq "$? $(ls "$tmp/un1") $(sha256_of "$app")" "0 squashfs-root $appsha"
FAKE_FULL=1 squadala_appimage_unpack "$app" "$tmp/un2"
check "appimage: not unpacked: its own last words, the home folder masked, the file as it was" eq "$? $SQUADALA_UNPACK_WHY $(sha256_of "$app")" "1 ~/x: No space left on device $appsha"
printf 'tag=v3.2.0\nappimage=Longshot-py.AppImage\nurl=%s\nsha256=%s\n' "$app" "$appsha" >"$pk2/data/longshot/LINUX.txt"
( PATH=$pyb; SQUADALA_HOME=$tmp/pyhome4; squadala_pack_python "$pk2"; echo "rc=$? py=$SQUADALA_PACK_PY why=$SQUADALA_PACK_PY_WHY" ) >"$tmp/py6.out" 2>&1
check 'pack python: with an AppImage handler on the PC: the builder Python' grep -q "^rc=0 py=$tmp/pyhome4/python/usr/python/bin/python3 why=$" "$tmp/py6.out"
( PATH=$pyb; export FAKE_FULL=1; SQUADALA_HOME=$tmp/pyhome5; squadala_pack_python "$pk2"; echo "rc=$? why=$SQUADALA_PACK_PY_WHY" ) >"$tmp/py7.out" 2>&1
check 'pack python: a full disk is said by name' grep -q "^rc=1 why=.*its AppImage could not be unpacked: ~/x: No space left on device)$" "$tmp/py7.out"
# (a builder Python that is there but does not run: said; one unpacked by an earlier kit too)
printf '#!%s\necho "Could not start dynamically linked executable" >&2\nexit 127\n' "$BASH" >"$tmp/pyhome4/python/usr/python/bin/python3"
( PATH=$pyb; SQUADALA_HOME=$tmp/pyhome4; squadala_builder_python "$pk2"; echo "rc=$? py=$SQUADALA_BUILDER_PY why=$SQUADALA_BUILDER_PY_WHY" ) >"$tmp/py8.out" 2>&1
check 'builder python: there but does not run here: not taken, its last words said' grep -q "^rc=1 py= why=it does not run on this PC: Could not start dynamically linked executable$" "$tmp/py8.out"
# (the loader: a real Python whose loader path does not exist, as every common Linux program on NixOS)
rp=$(python3 -c 'import os, sys; print(os.path.realpath(sys.executable))' 2>/dev/null) || rp=''
fit=$tmp/fit/usr/python/bin; mkdir -p "$fit"
if [[ $(uname -s) == Linux && -n $rp ]] && LC_ALL=C sed 's|/lib64/ld-linux-x86-64\.so\.2|/nix64/ld-linux-x86-64.so.2|' "$rp" >"$fit/python3.12" &&
    ! cmp -s "$rp" "$fit/python3.12" && chmod +x "$fit/python3.12" && /lib64/ld-linux-x86-64.so.2 "$fit/python3.12" -I -c '' 2>/dev/null; then
    ln -s python3.12 "$fit/python3"
    check 'python fit: no loader: the Python as it is does not run' bash -c '! "$1" -I -c "" 2>/dev/null' _ "$fit/python3"
    squadala_python_fit "$fit/python3"
    check 'python fit: runs with the loader bash has, same path, its arguments and exit code kept, a child of it too' eq "$? $("$fit/python3" -I -c 'import subprocess, sys; print(sys.executable, sys.argv[1]); sys.exit(subprocess.call([sys.executable, "-c", "raise SystemExit(7)"]))' 'a b'; echo $?)" "0 $fit/python3 a b
7"
    before=$(sha256_of "$fit/python3"); squadala_python_fit "$fit/python3"
    check 'python fit: the next start changes nothing' eq "$? $(sha256_of "$fit/python3")" "0 $before"
else echo "skip python fit: (needs an x86-64 Linux python3 that runs from a copy)"; fi
printf 'broken' >"$fit/python9"; rm -f "$fit/python3"; ln -s python9 "$fit/python3"
squadala_python_fit "$fit/python3" 2>/dev/null
check 'python fit: a Python nothing can start: 1, the link as it was' eq "$? $(readlink "$fit/python3")" "1 python9"
rm -rf "$pk2/data/builder"
: >"$pk2/data/longshot/LINUX.txt"
mkdir -p "$pk2/data/tools/puppet_pack"; : >"$pk2/data/tools/puppet_pack/build.py"
( PATH=$pyb; squadala_pack_make "$pk2" "$tmp/pyprof" "" "$tmp/game.nup"; echo "made=$SQUADALA_PACK_MADE why=$SQUADALA_PACK_WHY" ) >"$tmp/py5.out" 2>&1
check 'pack: no Python that can make it: says the title has no Multiplayer row and what to install; the why reaches the game' bash -c '
    grep -q "the title has no Multiplayer row" "$1" && grep -q "python3-zstandard" "$1" && grep -q "^made=0 why=.*needs zstandard" "$1"' _ "$tmp/py5.out"

# fix-pack-make-crash-0144: a crashed make's last word (-X faulthandler: the fatal line and its newest frame), the signal
# named, and its own last lines kept in data/logs/pack-make-failed.txt for the problem report.
printf 'voices: 3 of 9\nFatal Python error: Aborted\n\nCurrent thread 0x00007f (most recent call first):\n  File "/k/data/tools/puppet_pack/bfres.py", line 120 in read\n  File "/k/build.py", line 9 in <module>\n' >"$tmp/pm.log"
check 'pack crash: the fatal line and its newest frame' bash -c '. "$1/lib.sh"; . "$1/longshot-install.sh"
    [[ $(squadala_pack_last_error "$2") == "Fatal Python error: Aborted @ bfres.py:120 in read" ]]' _ "$scripts" "$tmp/pm.log"
check 'pack crash: SIGABRT named' bash -c '. "$1/lib.sh"; . "$1/longshot-install.sh"; [[ $(squadala_signal_words 6) == ", SIGABRT:"* && -z $(squadala_signal_words 1) ]]' _ "$scripts"
mkdir -p "$tmp/pmk/data"; cp "$tmp/pm.log" "$tmp/pmk/data/pack-make.log"
check 'pack crash: its own last lines kept for the problem report' bash -c '. "$1/lib.sh"; . "$1/longshot-install.sh"
    squadala_pack_fail_tail "$2" "the make failed: it crashed (signal 6)"
    grep -q "^why: the make failed: it crashed (signal 6)" "$2/data/logs/pack-make-failed.txt" && grep -q "^  Fatal Python error: Aborted" "$2/data/logs/pack-make-failed.txt"' _ "$scripts" "$tmp/pmk"

# --- fix-linux-v4-charsel: Character Select on Longshot 4, the 0.13 start's own step (scripts/charsel.sh) on Squadala's
# profile mods: asked (no terminal: the Characters page alone), his release from the downloads (offline here: zip and
# characters.json already in <home>/downloads/charsel), switched on with Longshot's `mod enable` before the code
# approval and the build; undone when the build fails; off after uninstall; the NPC question again after a pick of one ---
if command -v python3 >/dev/null 2>&1 && python3 -c 'import zipfile' >/dev/null 2>&1 </dev/null; then
py3=$(command -v python3)
export OOT_COOP_CHARSEL_PY=$py3 OOT_COOP_OFFLINE=1 OOT_COOP_CHARSEL_WAIT=1
cp "$scripts/charsel.sh" "$kit/scripts/"
CSR="$tmp/cs-rel/CS-v1/mods/OoT Character Select"
mkdir -p "$CSR/romfs/Model" "$CSR/romfs/UI" "$CSR/exefs" "$sq/downloads/charsel"
printf 'npc model' >"$CSR/romfs/Model/Player_Child_C000.Player_Child.bfres.zs"
printf 'ui' >"$CSR/romfs/UI/LayoutArchiveCategory.Product.100.byml.zs"
# (his code patch as IPS32, as linux_longshot_kit_test.sh makes it: a kept record, one per customizer region, a run record)
"$py3" -c '
import sys
out = bytearray(b"IPS32")
rec = lambda at, b: (at.to_bytes(4, "big") + len(b).to_bytes(2, "big") + b)
out += rec(0x14910, b"keep v1")
for a in [0x804D756C, 0x8289D600, 0x832E1620, 0x832E39D0, 0x8103AE80, 0x83BCDC10, 0x83BCCE70]:
    out += rec(a - 0x8001FF00, b"\x01\x02\x03\x04")
out += bytes([0x00, 0x9B, 0x77, 0xB0, 0, 0, 0, 16, 0xAA]) + b"EEOF"
open(sys.argv[1], "wb").write(out)' "$CSR/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips"
(cd "$tmp/cs-rel" && "$py3" -c 'import os, zipfile
with zipfile.ZipFile("CS-v1.zip", "w") as z:
    for r, _, fs in os.walk("CS-v1"):
        for f in fs: z.write(os.path.join(r, f))')
cs_dl() { cp "$tmp/cs-rel/CS-v1.zip" "$sq/downloads/charsel/CS-v1.zip"
    printf '{"format": 1, "mod": "OoT Character Select", "characters": []}' >"$sq/downloads/charsel/characters.json"; }
cs_dl
printf 'release=v1\nurl=https://example.invalid/cs\nzip=CS-v1.zip\nzip_sha256=%s\nzip_folder=CS-v1/mods/OoT Character Select\nfolder=OoT Character Select\noverlay_url=https://example.invalid/characters.json\noverlay_sha256=%s\n' \
    "$(sha256_of "$sq/downloads/charsel/CS-v1.zip")" "$(sha256_of "$sq/downloads/charsel/characters.json")" >"$kit/data/longshot/CHARACTER-SELECT.txt"
rm -f "$kit/data/character-select-answer.txt" "$kit/data/character-select-reinstall.txt"
sed -i 's/^[[:space:]]*character_select[[:space:]]*=.*/# character_select = ask/' "$kit/data/coop-options.ini"
cs="$sq/profile/mods/OoT Character Select"
export FAKE_INSTALLED='[]'
: >"$ver/calls.txt"; out=$(inst); code=$?
seq=$(cut -d'|' -f1 "$ver/calls.txt" | grep -E '^(mod |build )' | tr '\n' '#')
check 'charsel v4: asked at the first start (no terminal: skipped), the Characters page into the profile, no answer kept (asked again next start)' bash -c '
    [[ $1 == 0 && $2 == *"NPC characters: press y to download them, n to skip"* && -f $3/coop-charsel.txt && -f $3/romfs/UI/LayoutArchiveCategory.Product.100.byml.zs ]] &&
    grep -q "^v1 .* ui " "$3/coop-charsel.txt" && [[ ! -e $3/romfs/Model/Player_Child_C000.Player_Child.bfres.zs ]] && [[ ! -e $4/character-select-answer.txt ]]' \
    _ "$code" "$out" "$cs" "$kit/data"
((code == 0)) || printf '%s\n' "$out"
check 'charsel v4: switched on with Longshot'"'"'s enable before the build' has "$seq" "mod --profile $sq/profile --output json enable local/OoT Character Select #"
check 'charsel v4: enable said' has "$out" 'OoT Character Select: switched on (it was not in Longshot'"'"'s list yet)'
check 'charsel v4: the build after the enable' bash -c '[[ $1 == *"enable local/OoT Character Select #"*"build --profile"* ]]' _ "$seq"
check 'charsel v4: built: nothing kept for an undo' bash -c '[[ ! -e $1/_OoT\ Character\ Select.none && ! -e $1/_OoT\ Character\ Select.prev ]]' _ "$sq/profile/mods"
# (the player's n, as the question keeps it: fix-snail-mod-not-downloaded-0142, no terminal keeps no answer)
printf 'no\n' >"$kit/data/character-select-answer.txt"
# (the next start: there already, not asked; on in the list: no enable)
printf '{"v":1,"game":"%s","mods":[{"id":"local/OoT Character Select","on":true}]}\n' "$game" >"$sq/profile/profile.json"
: >"$ver/calls.txt"; out=$(inst)
check 'charsel v4: next start: there already, not asked, no enable' bash -c '[[ $1 == *"(there already)"* && $1 != *"press y"* ]] && ! grep -q " enable local/OoT Character Select" "$2"' _ "$out" "$ver/calls.txt"
# (switched off by the player in the Mods tab: left off, said)
printf '{"v":1,"game":"%s","mods":[{"id":"local/OoT Character Select","on":false}]}\n' "$game" >"$sq/profile/profile.json"
: >"$ver/calls.txt"; out=$(inst)
check 'charsel v4: off by the player: left off, said' bash -c '[[ $1 == *"left off (switched off in Squadala"* ]] && ! grep -q " enable local/OoT Character Select" "$2"' _ "$out" "$ver/calls.txt"
# (owner5b 1: the last game picked an NPC character: asked again, the note goes)
printf 'coop-charsel-wanted 1\npick 7\n' >"$sq/profile/mods/coop-charsel-wanted.txt"
out=$(inst)
check 'charsel v4: a wanted NPC pick in the profile is said (no terminal: no question, the note kept for one)' bash -c '[[ $1 == *"your last game picked character 7"* ]] && [[ -f $2 ]]' _ "$out" "$sq/profile/mods/coop-charsel-wanted.txt"
rm -f "$sq/profile/mods/coop-charsel-wanted.txt"
# (reinstall-character-select.sh: set aside, his zip again, asked again; a failed build puts back what the game was built with)
cs_dl
bash "$kit/scripts/character-select.sh" reinstall >/dev/null
touch "$ver/fail-build"
out=$(inst); code=$?
check 'charsel v4: reinstall asks again; a failed build puts the copy before back' bash -c '
    [[ $1 == 1 && $2 == *"press y"* && $2 == *"taken back out for now"* && -f $3/coop-charsel.txt && ! -e $4/_OoT\ Character\ Select.prev ]]' _ "$code" "$out" "$cs" "$sq/profile/mods"
rm -f "$ver/fail-build"
# (uninstall-character-select.sh: out at the next start, kept until the build without it, then gone)
bash "$kit/scripts/character-select.sh" uninstall >/dev/null
out=$(inst); code=$?
check 'charsel v4: uninstall takes it out, the build confirms it' bash -c '
    [[ $1 == 0 && $2 == *"Character Select: uninstalled now"* && ! -e $3 && ! -e $4/_OoT\ Character\ Select.prev && ! -e $4/_OoT\ Character\ Select.none ]]' _ "$code" "$out" "$cs" "$sq/profile/mods"
out=$(inst)
check 'charsel v4: off stays off, nothing asked' bash -c '[[ $1 == *"Character Select: uninstalled. To put it back"* && $1 != *"press y"* && ! -e $2 ]]' _ "$out" "$cs"
check 'charsel v4: no RomFS left in the Squadala home' bash -c '[[ ! -e $1/downloads/charsel-romfs ]]' _ "$sq"
rm -f "$kit/data/longshot/CHARACTER-SELECT.txt" "$kit/data/character-select-answer.txt" "$kit/scripts/charsel.sh"
rm -rf "$sq/profile/mods" "$sq/downloads/charsel"
printf '{"v":1,"game":"%s"}\n' "$game" >"$sq/profile/profile.json"
unset FAKE_INSTALLED OOT_COOP_CHARSEL_PY OOT_COOP_OFFLINE OOT_COOP_CHARSEL_WAIT
else
    echo "skip charsel v4 (no python3 on this box)"
fi

# --- The kit's own zstd ----------------------------------------------------------------------------------------------
printf '#!/bin/sh\n' >"$kit/scripts/zstd"
check 'the kit'\''s zstd comes before the system'\''s, also when the unzip dropped its executable bit' eq "$(KIT=$kit squadala_zstd)" "$kit/scripts/zstd"
rm "$kit/scripts/zstd"

# --- A list with no Linux program ------------------------------------------------------------------------------------
printf '{"v": 1, "platforms": {"windows-x64": {"full": {"sha256": "x"}}}}\n' >"$tmp/win.json"
check 'a list without linux-x64 is not for this kit' bash -c '. "$1/lib.sh"; . "$1/longshot-install.sh"; ! squadala_builders "$2"' _ "$scripts" "$tmp/win.json"

# --- fix-deck-no-mp-menu: the builder run by hand, and whether co-op was in a game ------------------------------------
mkdir -p "$tmp/dl"
touch "$tmp/dl/squadala-builder-1.0-linux-x64" "$tmp/dl/squadala-builder-1.0-linux-x64-from-v4.0.0.zst" "$tmp/dl/squadala-builder-1.0-windows-x64.exe"
check 'a hand-downloaded builder is found once (not the deltas, not the Windows file, not Squadala'\''s own)' eq \
    "$(squadala_stray_builders "$tmp/dl" "$tmp/dl" "$(squadala_home)" "$tmp/none")" "$(cd "$tmp/dl" && pwd -P)/squadala-builder-1.0-linux-x64"
check 'co-op in a game: started' eq "$(printf '[hos host] coop: module found (/s/squadala/hookshot_coop.so): it starts\n' | squadala_coop_said)" started
check 'co-op in a game: failed' eq "$(printf '[hos host] coop: /s/hookshot_coop.so did not load (x): co-op off\n' | squadala_coop_said)" failed
check 'co-op in a game: failed (found, then stays off)' eq "$(printf '[hos host] coop: module found (/s/m.so): it starts\n[hos Main] coop: the module stays off\n' | squadala_coop_said)" failed
check 'co-op in a game: failed (lacks an export)' eq "$(printf '[hos host] coop: /s/m.so lacks an export: co-op off\n' | squadala_coop_said)" failed
check 'co-op in a game: none (the game ran, no co-op line)' eq "$(printf '[hos host] video: ok\n' | squadala_coop_said)" none
check 'co-op in a game: nogame (builder lines only)' eq "$(printf 'Building 40%%\n' | squadala_coop_said)" nogame
mkdir -p "$tmp/clogs"
echo '[hos host] coop: module started (old)' >"$tmp/clogs/game-output.log"
from=$(stat -c %s "$tmp/clogs/game-output.log")
echo '[hos host] video: ok' >>"$tmp/clogs/game-output.log"
said=$(squadala_coop_after_game "$tmp/clogs" "$from" "$tmp/clogs/.st" "")
export -f squadala_coop_last_say say 2>/dev/null || true
check 'after a game without co-op: said, and kept for the next start' bash -c '[[ $1 == *"had no co-op"* ]] && grep -q " none$" "$2/coop-last-game.txt"' _ "$said" "$tmp/clogs"
check 'the next start says it once' bash -c '[[ $(squadala_coop_last_say "$1") == *"last game had no co-op"* && ! -f $1/coop-last-game.txt ]]' _ "$tmp/clogs"
from=$(stat -c %s "$tmp/clogs/game-output.log")
echo '[hos host] coop: module started (/s/squadala/hookshot_coop.so)' >>"$tmp/clogs/game-output.log"
check 'after a game with co-op: nothing said' eq "$(squadala_coop_after_game "$tmp/clogs" "$from" "$tmp/clogs/.st" "")" ''

# --- start.sh and the log zip (Linux only: start.sh refuses anything else) ------------------------------------------
if [[ $(uname -s) == Linux && $(id -u) != 0 ]]; then
    : >"$ver/calls.txt"
    OOT_COOP_NO_SHORTCUT=1 OOT_COOP_PROBLEM_ADDRESS_LOOKUP=off bash "$kit/scripts/start.sh" --no-update </dev/null >"$tmp/start.out" 2>&1
    code=$?
    check 'start.sh: builds, then plays our profile' bash -c '[[ $1 == 0 ]] && grep -q "^play --profile .*/squadala/profile --output user" "$2"' _ "$code" "$ver/calls.txt"
    ((code == 0)) || cat "$tmp/start.out"
    : >"$ver/calls.txt"   # (the play line of the case above is not this one's)
    # (the fake pack tool needs no zstandard: the start.sh --pack cases use the test Python, as the pack cases above do)
    packpy=$(command -v python3 2>/dev/null || command -v python)
    OOT_COOP_NO_SHORTCUT=1 OOT_COOP_PACK_PY=$packpy FAKE_PACK_FAIL=1 bash "$kit/scripts/start.sh" --pack </dev/null >"$tmp/pack1.out" 2>&1; code=$?
    check 'start.sh --pack: a failed make fails, no game started' bash -c '[[ $1 != 0 && $(grep -c "^play " "$2") == 0 ]] && grep -q "was not made" "$3"' _ "$code" "$ver/calls.txt" "$tmp/pack1.out"
    : >"$ver/calls.txt"
    OOT_COOP_NO_SHORTCUT=1 OOT_COOP_PACK_PY=$packpy bash "$kit/scripts/start.sh" --pack </dev/null >"$tmp/pack2.out" 2>&1; code=$?
    check 'start.sh --pack: made, builds, no game started, no update check' bash -c '[[ $1 == 0 && $(grep -c "^play " "$2") == 0 ]] && grep -q "Done: the puppet pack" "$3"' _ "$code" "$ver/calls.txt" "$tmp/pack2.out"
    # Rows 472 + 473 (design-restart-472 phase 2) on Longshot 4 (moved here from the 0.13 start's cases): the game's menu
    # Restart exits with code 75 and start.sh starts itself again through the kit's start file, without the one-time
    # arguments; the second game exits 0.
    cp "$release/kit/linux-longshot/start-squadala.sh" "$kit/"
    : >"$ver/calls.txt"; rm -f "$tmp/restart-mark"
    FAKE_RESTART_MARK=$tmp/restart-mark OOT_COOP_NO_SHORTCUT=1 OOT_COOP_PROBLEM_ADDRESS_LOOKUP=off bash "$kit/scripts/start.sh" --no-update --jobs 2 \
        </dev/null >"$tmp/restart.out" 2>&1; code=$?
    check 'restart: exit code 75 -> start.sh runs again and the game is played a second time (exit 0 at the end)' bash -c \
        '[[ $1 == 0 && $(grep -c "^play --profile " "$2") == 2 ]] && grep -q "asked for a restart" "$3"' _ "$code" "$ver/calls.txt" "$tmp/restart.out"
    check 'restart: --no-update dropped (a restart looks for updates), --jobs 2 kept' grep -q 'starts again (--jobs 2)\.$' "$tmp/restart.out"
    ((code == 0)) || tail -n 20 "$tmp/restart.out"
    # rca-old-version-installs-0152: the update step of a start with no terminal, with a stand-in update.sh (its --status
    # and --launch answers in UPD_STATUS, UPD_STATUS_CODE and UPD_CODE), and its one line in data/logs/update-starts.txt.
    had_update=0; [[ -f $kit/scripts/update.sh ]] && { had_update=1; mv "$kit/scripts/update.sh" "$tmp/update.sh.kept"; }
    printf '%s\n' '#!/usr/bin/env bash' 'echo "update $*" >>"$UPD_CALLS"' 'case $1 in' \
        '--status) [[ -z $UPD_STATUS ]] || echo "$UPD_STATUS"; exit "$UPD_STATUS_CODE" ;;' '--launch) exit "$UPD_CODE" ;;' 'esac' >"$kit/scripts/update.sh"
    upd=$kit/data/logs/update-starts.txt
    upd_start() {   # STATUS STATUS_CODE LAUNCH_CODE
        : >"$ver/calls.txt"; : >"$tmp/upd.calls"; rm -f "$upd"
        UPD_CALLS=$tmp/upd.calls UPD_STATUS=$1 UPD_STATUS_CODE=$2 UPD_CODE=$3 OOT_COOP_NO_SHORTCUT=1 OOT_COOP_PROBLEM_ADDRESS_LOOKUP=off \
            bash "$kit/scripts/start.sh" </dev/null >"$tmp/upd.out" 2>&1; code=$?
        plays=$(grep -c '^play --profile ' "$ver/calls.txt")
        launches=$(grep -c '^update --launch' "$tmp/upd.calls")
    }
    upd_start 'newer v9.9.9' 0 3
    check 'start.sh, no terminal, auto_update = ask: updates, then the new kit plays once; one line' bash -c \
        '[[ "$1 $2 $3" == "0 1 1" && $(wc -l <"$4") == 1 ]] && grep -q "update: checked: updated from .* to v9\.9\.9$" "$4"' _ "$code" "$plays" "$launches" "$upd"
    ((code == 0)) || tail -n 20 "$tmp/upd.out"
    upd_start 'newer v9.9.9' 0 1
    check 'start.sh: a failed update says so and this version plays' bash -c \
        '[[ "$1 $2 $3" == "0 1 1" ]] && grep -q "update: failed: the update to v9\.9\.9 ended 1" "$4"' _ "$code" "$plays" "$launches" "$upd"
    upd_start '' 1 0
    check 'start.sh: a check that stops is "failed", not "no newer release"' bash -c \
        '[[ "$1 $2 $3" == "0 1 0" ]] && grep -q "update: failed: the check: the check stopped" "$4"' _ "$code" "$plays" "$launches" "$upd"
    upd_start '' 0 0
    check 'start.sh: nothing newer is said' bash -c \
        '[[ "$1 $2 $3" == "0 1 0" ]] && grep -q "update: checked: no newer release" "$4"' _ "$code" "$plays" "$launches" "$upd"
    rm -f "$kit/scripts/update.sh"
    ((had_update)) && mv "$tmp/update.sh.kept" "$kit/scripts/update.sh"
    rm -f "$kit/start-squadala.sh"
    echo 'coop: a line' >"$ver/builds/sq/logs/longshot_log.txt"
    mkdir -p "$kit/data/game" && echo 'coop: another game' >"$kit/data/game/longshot_log.txt"
    bash "$kit/scripts/collect-logs.sh" </dev/null >"$tmp/logs.out" 2>&1
    zip=$(ls "$kit"/coop-logs-*.zip 2>/dev/null | head -n1)
    list=$(python3 -c 'import sys, zipfile; print("\n".join(zipfile.ZipFile(sys.argv[1]).namelist()))' "$zip")
    check 'the log zip has Squadala'\''s game log and coop.ini' bash -c 'grep -qx game/logs/longshot_log.txt <<<"$1" && grep -qx game/coop.ini <<<"$1"' _ "$list"
    check 'the log zip also has the other game folder'\''s log' grep -qx game/other-2/longshot_log.txt <<<"$list"
    check 'problem reports find the same game folder (lib.sh'\''s squadala_home)' eq "$(python3 -c '
import sys; sys.path.insert(0, sys.argv[1] + "/scripts"); import problem_report as pr
print(pr.Kit(__import__("pathlib").Path(sys.argv[1])).squadala_game())' "$kit")" "$ver/builds/sq"
fi

# --- Owner 12-10 (0.14.1): the .nup found on the PC before the question (lib.sh kit_nup_places / kit_find_nups /
# kit_pick_nup / kit_find_game_answer) on a fake tree; nupchk stands in for dumpcheck.py (header: title + version) ---
nf=$tmp/nupfind
nupchk() { case $(head -c 4 "$1") in GAME) return 0 ;; V100) echo "- $1 holds game data version 100; co-op needs 111 (the updated game)."; return 1 ;; *) echo "- $1 is another game."; return 1 ;; esac; }
mkdir -p "$nf/dl/switch" "$nf/dl/a/b/c" "$nf/desk" "$nf/usb/games" "$nf/usb/.hidden" "$nf/usb/node_modules" "$nf/vonly" "$nf/loop/in"
printf 'GAME-1' >"$nf/dl/switch/OoT.nup"; printf 'OTHER' >"$nf/dl/other.nup"; printf 'GAME-deep' >"$nf/dl/a/b/c/deep.nup"
printf 'GAME-x' >"$nf/usb/.hidden/x.nup"; printf 'GAME-x' >"$nf/usb/node_modules/x.nup"
KIT_NUP_PLACES="2 $nf/none
2 $nf/dl
2 $nf/desk
2 $nf/usb"
export KIT_NUP_PLACES
out=$(kit_find_game_answer '' '' nupchk; printf 'PICK=%s' "$KIT_NUP_PICK")
check 'nup find: one good file -> used and named, nothing asked (another game, too deep, dot folders, node_modules left out)' bash -c '[[ $1 == *"Found your game file: $2"* && $1 == *"PICK=$2" ]]' _ "$out" "$nf/dl/switch/OoT.nup"
printf 'GAME-1' >"$nf/desk/copy of OoT.nup"
kit_find_nups '' '' nupchk
check 'nup find: the same game file twice counts once' eq "${#KIT_NUPS[@]}" 1
printf 'GAME-22' >"$nf/usb/games/OoT-new.nup"
kit_find_nups '' '' nupchk
check 'nup find: two different game files, in place order' eq "${KIT_NUPS[*]}" "$nf/dl/switch/OoT.nup $nf/usb/games/OoT-new.nup"
out=$(kit_pick_nup </dev/null; printf 'PICK=%s' "$KIT_NUP_PICK")
check 'nup pick: no terminal -> number 1, said' bash -c '[[ $1 == *"number 1 is used"* && $1 == *"PICK=$2" ]]' _ "$out" "$nf/dl/switch/OoT.nup"
kit_find_nups '' "$nf/gone/OoT-new.nup" nupchk
check 'nup find: the remembered name comes first' eq "${KIT_NUPS[0]}" "$nf/usb/games/OoT-new.nup"
printf 'V100' >"$nf/vonly/OoT-v100.nup"
out=$(KIT_NUP_PLACES="2 $nf/vonly"; kit_find_game_answer '' '' nupchk; printf 'PICK=%s' "$KIT_NUP_PICK")
check 'nup find: the only .nup is another version -> not taken, one line why' bash -c '[[ $1 == *"version 100; co-op needs 111"* && $1 == *"PICK=" ]]' _ "$out"
out=$(KIT_NUP_PLACES="2 $nf/none"; kit_find_game_answer '' '' nupchk; printf 'PICK=%s' "$KIT_NUP_PICK")
check 'nup find: nothing anywhere -> said, nothing picked' bash -c '[[ $1 == *"No game file found"* && $1 == *"PICK=" ]]' _ "$out"
printf 'GAME-loop' >"$nf/loop/in/OoT.nup"; ln -s "$nf/loop" "$nf/loop/in/back"
out=$(KIT_NUP_PLACES="9 $nf/loop"; kit_find_nups '' '' nupchk; printf '%s' "${#KIT_NUPS[@]}")
check 'nup find: a link loop is not followed, the file found once' eq "$out" 1
out=$(KIT_NUP_BUDGET=0; kit_find_nups '' '' nupchk; printf '%s %s' "$KIT_NUP_BUDGET_HIT" "${#KIT_NUPS[@]}")
check 'nup find: the time budget stops the search' eq "$out" '1 0'
mkdir -p "$nf/cfg/eden" "$nf/cfg/Ryujinx"
printf '[UI]\nPaths\\gamedirs\\1\\path=SDMC\nPaths\\gamedirs\\4\\path=%s/games\n' "$nf" >"$nf/cfg/eden/qt-config.ini"
printf '{"game_dirs": [\n "%s/ryu"\n], "x": 1}\n' "$nf" >"$nf/cfg/Ryujinx/Config.json"
pl=$(unset KIT_NUP_PLACES; XDG_CONFIG_HOME=$nf/cfg KIT_NUP_ROOTS="$nf/usb" kit_nup_places "$nf/kit" "$nf/gone/OoT.nup")
check 'nup places: remembered, kit, parent first; the emulator game lists (not SDMC); drives last' bash -c '
    mapfile -t l <<<"$1"
    [[ ${l[0]} == "2 $2/gone" && ${l[1]} == "2 $2/kit" && ${l[2]} == "2 $2" && $1 == *"2 $2/games"* && $1 == *"2 $2/ryu"* && $1 != *SDMC* && ${l[-1]} == "2 $2/usb" ]]' _ "$pl" "$nf"
unset KIT_NUP_PLACES

# --- 0.14.1 (player report 12-10): a new .nup beside the stored one (lib.sh kit_newer_nups / kit_ask_newer_nup) ---
nn=$tmp/newer
mkdir -p "$nn/games/sub" "$nn/top/kit"
note=$nn/home/game-file-answers.txt
printf 'GAME-old' >"$nn/games/OoT.nup"; touch -d '2026-12-01 10:00' "$nn/games/OoT.nup"
printf 'GAME-older' >"$nn/games/older.nup"; touch -d '2026-11-01 10:00' "$nn/games/older.nup"
kit_newer_nups "$nn/games/OoT.nup" "$nn/top/kit" "$note"
check 'newer nup: nothing new beside the stored file -> none (an older one is not offered)' eq "${#KIT_NEWER[@]}" 0
printf 'GAME-new' >"$nn/games/OoT-fresh.nup"; touch -d '2026-12-10 10:00' "$nn/games/OoT-fresh.nup"
printf 'OTHER' >"$nn/top/other.nup"; touch -d '2026-12-09 10:00' "$nn/top/other.nup"
printf 'GAME-deep' >"$nn/games/sub/deep.nup"
kit_newer_nups "$nn/games/OoT.nup" "$nn/top/kit" "$note"
check "newer nup: beside the stored file and the kit's parent, newest first, no subfolder" eq "${KIT_NEWER[*]}" "$nn/games/OoT-fresh.nup $nn/top/other.nup"
out=$(kit_ask_newer_nup "$nn/games/OoT.nup" "$nn/top/kit" "$note" nupchk </dev/null; printf 'PICK=%s' "$KIT_NUP_PICK")
check 'newer nup: no terminal -> not asked, nothing remembered' bash -c '[[ $1 == "PICK=" && ! -e $2 ]]' _ "$out" "$note"
out=$(kit_tty() { true; }; kit_ask_newer_nup "$nn/games/OoT.nup" "$nn/top/kit" "$note" nupchk <<<'y'; printf 'PICK=%s' "$KIT_NUP_PICK")
check 'newer nup: y -> the new one, nothing remembered' bash -c '[[ $1 == *"PICK=$2" && ! -e $3 ]]' _ "$out" "$nn/games/OoT-fresh.nup" "$note"
out=$(kit_tty() { true; }; kit_ask_newer_nup "$nn/games/OoT.nup" "$nn/top/kit" "$note" nupchk <<<''; printf 'PICK=%s' "$KIT_NUP_PICK")
check 'newer nup: Enter -> kept and remembered; another game named by the check, never offered' bash -c '[[ $1 == *"Found another game file: $2"* && $1 == *"Not asked about that file again"* && $1 == *"is another game"* && $1 != *"Found another game file: $3"* && $1 == *"PICK=" && $(wc -l <"$4") == 2 ]]' _ "$out" "$nn/games/OoT-fresh.nup" "$nn/top/other.nup" "$note"
out=$(kit_tty() { true; }; kit_ask_newer_nup "$nn/games/OoT.nup" "$nn/top/kit" "$note" nupchk <<<'y'; printf 'PICK=%s' "$KIT_NUP_PICK")
check 'newer nup: the next start asks nothing' eq "$out" 'PICK='
printf 'GAME-newer' >"$nn/games/OoT-fresh.nup"; touch -d '2026-12-11 09:00' "$nn/games/OoT-fresh.nup"
out=$(kit_tty() { true; }; KIT_NUP_ASK_SECONDS=1; sleep 3 | { kit_ask_newer_nup "$nn/games/OoT.nup" "$nn/top/kit" "$note" nupchk; printf 'PICK=%s' "$KIT_NUP_PICK"; })
check 'newer nup: a file replaced is new again; no answer in time -> kept, asked again next start' bash -c '[[ $1 == *"asked again at the next start"* && $1 == *"PICK=" && $(wc -l <"$2") == 2 ]]' _ "$out" "$note"
KIT_NUPS=("$nn/games/OoT.nup")
out=$(kit_tty() { true; }; KIT_NUP_LIST=1 kit_pick_nup <<<''; printf 'PICK=%s' "$KIT_NUP_PICK")
check 'nup pick KIT_NUP_LIST: one found is listed and asked about too' bash -c '[[ $1 == *"Game files (.nup) found on this PC"* && $1 == *"PICK=$2" ]]' _ "$out" "$nn/games/OoT.nup"

# --- fix-rando-npcmod-linux-win-0142: the randomizer on Longshot 4 (squadala_rando_step, lib.sh kit_ootrr_install) --------
rr=$tmp/rando
rsq=$rr/home rprof=$rr/home/profile
mkdir -p "$rr/kit/data/longshot" "$rr/rel/ootrr-0.5.0-linux-x86_64" "$rprof/mods/oot-remake-randomizer" "$rr/bin"
printf '#!/bin/sh\necho 1\n' >"$rr/rel/ootrr-0.5.0-linux-x86_64/ootrr"
printf 'GPL\n' >"$rr/rel/ootrr-0.5.0-linux-x86_64/LICENSE"
tar -czf "$rr/rel/OOTRR-a.tar.gz" -C "$rr/rel" ootrr-0.5.0-linux-x86_64
cat >"$rr/bin/Squadala" <<'STUB'
#!/usr/bin/env bash
printf '%s\n' "$*" >>"$(dirname "$0")/calls.txt"
# (mod --profile P --output json remove ID)
[[ ${6-} == remove ]] && rm -rf "$3/mods/${7#local/}"
exit 0
STUB
chmod +x "$rr/bin/Squadala"
rpin() { printf 'release=%s\nurl=%s\nlinux=%s\nlinux_sha256=%s\n' "$1" "$rr/rel" "$2" "$3" >"$rr/kit/data/longshot/OOTRR.txt"; }
rpin v0.5.0 OOTRR-a.tar.gz "$(sha256_of "$rr/rel/OOTRR-a.tar.gz")"
out=$(OOT_COOP_OFFLINE=0 squadala_rando_step "$rr/kit" "$rsq" "$rr/bin/Squadala" "$rprof" "$rr/cache" 2>&1)
check 'rando v4: OOTRR put in <home>/tools/ootrr, runnable, with its licence; status ok' bash -c '[[ -x $1/tools/ootrr/ootrr && -f $1/tools/ootrr/LICENSE && $(cat "$1/tools/ootrr-setup.txt") == "ok v0.5.0" && $2 == *"randomizer: OOTRR v0.5.0 -> $1/tools/ootrr"* ]]' _ "$rsq" "$out"
check 'rando v4: the module looks there (FindOotrr: <Squadala home>/tools/ootrr/ootrr)' test -f "$rsq/tools/ootrr/ootrr"
out=$(OOT_COOP_OFFLINE=0 squadala_rando_step "$rr/kit" "$rsq" "$rr/bin/Squadala" "$rprof" "$rr/cache" 2>&1)
check 'rando v4: there already -> kept, no download' has "$out" 'there already'
# a new OOTRR release: the seed this PC can make again goes with Longshot's mod remove, one without its seed file is kept
mkdir -p "$rprof/mods/randomizer-a" "$rprof/mods/randomizer-b"
for s in a b; do echo "w$s" >"$rprof/mods/randomizer-$s/coop-seed.txt"; echo p >"$rprof/mods/randomizer-$s/coop-rando.txt"; done
printf 'id = "local/randomizer-a"\n' >"$rprof/mods/randomizer-a/mod.toml"
echo seed >"$rprof/mods/oot-remake-randomizer/randomizer-a.ootrr"
printf 'notice\n' >"$rr/rel/ootrr-0.5.0-linux-x86_64/NOTICE"   # (another tarball for the next release)
tar -czf "$rr/rel/OOTRR-b.tar.gz" -C "$rr/rel" ootrr-0.5.0-linux-x86_64
rpin v0.6.0 OOTRR-b.tar.gz "$(sha256_of "$rr/rel/OOTRR-b.tar.gz")"
out=$(OOT_COOP_OFFLINE=0 squadala_rando_step "$rr/kit" "$rsq" "$rr/bin/Squadala" "$rprof" "$rr/cache" 2>&1)
check 'rando v4: another release -> in place, its seed removed with mod remove (entry and folder), its seed file gone' bash -c '[[ $(cat "$1/tools/ootrr-setup.txt") == "ok v0.6.0" && ! -e $2/mods/randomizer-a && ! -e $2/mods/oot-remake-randomizer/randomizer-a.ootrr && $(cat "$3") == *"mod --profile $2 --output json remove local/randomizer-a"* && $4 == *"seed randomizer-a removed for OOTRR v0.6.0"* ]]' _ "$rsq" "$rprof" "$rr/bin/calls.txt" "$out"
check 'rando v4: a seed without its seed file here is kept and marked (row 474)' bash -c '[[ -f $1/mods/randomizer-b/coop-seed-kept.txt && $2 == *"seed randomizer-b kept"* ]]' _ "$rprof" "$out"
rpin v0.7.0 OOTRR-b.tar.gz "$(printf '0%.0s' {1..64})"
out=$(OOT_COOP_OFFLINE=0 squadala_rando_step "$rr/kit" "$rsq" "$rr/bin/Squadala" "$rprof" "$rr/cache" 2>&1)
check 'rando v4: a download with another SHA-256 keeps the OOTRR there and says why in ootrr-setup.txt' bash -c '[[ -x $1/tools/ootrr/ootrr && $(cat "$1/tools/ootrr/coop-ootrr.txt") == "v0.6.0 "* && $(cat "$1/tools/ootrr-setup.txt") == "failed v0.7.0: the download failed"* ]]' _ "$rsq"
rm -f "$rr/kit/data/longshot/OOTRR.txt"
squadala_rando_step "$rr/kit" "$rsq" "$rr/bin/Squadala" "$rprof" "$rr/cache"
check 'rando v4: a kit without OOTRR.txt brings none and changes nothing' bash -c '[[ $(cat "$1/tools/ootrr/coop-ootrr.txt") == "v0.6.0 "* ]]' _ "$rsq"

# --- fix-rando-npcmod-linux-win-0142: Longshot 4 seeds older than the pack built again from the .nup (kit_rebuild_stale_seeds) --
rs=$tmp/rseed
rm_=$rs/profile/mods
mkdir -p "$rm_/coop-puppet/romfs/System/Resource" "$rm_/randomizer-c/romfs/System/Resource" "$rm_/oot-remake-randomizer" "$rs/tools"
cat >"$rs/tools/ootrr" <<'STUB'
#!/usr/bin/env bash
# (build SEED GAME STAGE NAME --host hookshot)
printf '%s\n' "$*" >>"$(dirname "$0")/calls.txt"
[[ $1 == build ]] || exit 1
mkdir -p "$4/$5/romfs/System/Resource" && echo new >"$4/$5/coop-seed.txt" && echo t >"$4/$5/romfs/System/Resource/a.rsizetable.zs"
STUB
chmod +x "$rs/tools/ootrr"
echo old >"$rm_/randomizer-c/romfs/System/Resource/a.rsizetable.zs"; touch -d '2026-12-01 10:00' "$rm_/randomizer-c/romfs/System/Resource/a.rsizetable.zs"
echo w >"$rm_/randomizer-c/coop-seed.txt"; echo p >"$rm_/randomizer-c/coop-rando.txt"; echo s >"$rm_/randomizer-c/spoiler.txt"
echo seed >"$rm_/oot-remake-randomizer/randomizer-c.ootrr"
echo pack >"$rm_/coop-puppet/romfs/System/Resource/a.rsizetable.zs"
printf 'NUP\001' >"$rs/game.nup"
newest=$(KIT_SEED_MODS=$rm_ rando_tables | head -n 1)
check 'rando v4: the profile'"'"'s pack table is one of the other size tables (KIT_SEED_MODS)' eq "$newest" "$rm_/coop-puppet/romfs/System/Resource/a.rsizetable.zs"
out=$(kit_rebuild_stale_seeds "$rm_" "$rs/tools/ootrr" "$rs/game.nup" "$newest" 2>&1)
check 'rando v4: a seed older than the pack is built again from the .nup, keeps its preset and spoiler, notes its tables' bash -c '[[ $1 == *"seed randomizer-c built again"* && $(cat "$2/randomizer-c/coop-seed.txt") == new && -f $2/randomizer-c/coop-rando.txt && -f $2/randomizer-c/spoiler.txt && $(cat "$2/randomizer-c/coop-seed-tables.txt") == "coop-puppet/romfs/System/Resource/a.rsizetable.zs "* && $(cat "$3") == "build $2/oot-remake-randomizer/randomizer-c.ootrr $4 "* ]]' _ "$out" "$rm_" "$rs/tools/calls.txt" "$rs/game.nup"
out=$(kit_rebuild_stale_seeds "$rm_" "$rs/tools/ootrr" "$rs/game.nup" "$newest" 2>&1)
check 'rando v4: the next start builds nothing again (same tables)' bash -c '[[ -z $1 && $(wc -l <"$2") == 1 ]]' _ "$out" "$rs/tools/calls.txt"

# --- Squadala's home follows the Longshot / kit file system (fix-disk-path-follows-longshot-0142) ------------------
# (two fake file systems: paths under $hp/E are device 2, the rest 1; ~/.local/share on 1)
hp=$tmp/place
out=$(
    export HOME=$hp/home KIT_TOP=
    unset SQUADALA_HOME XDG_DATA_HOME
    mkdir -p "$HOME/.local/share"
    squadala_fs() { [[ $1 == "$hp/E"* ]] && echo 2 || echo 1; }
    squadala_mount() { [[ $1 == "$hp/E"* ]] && echo "$hp/E" || echo "$hp"; }
    declare -A FREE=([1]=1048576 [2]=943718400)   # (KB: 1 GB on the home's, 900 GB on E)
    squadala_free_kb() { echo "${FREE[$(squadala_fs "$1")]}"; }
    t() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fi; }
    def=$HOME/.local/share/squadala
    t 'place: no pointer -> ~/.local/share/squadala' '[[ $(squadala_home) == "$def" ]]'
    lsE=$hp/E/games/Longshot/data/versions/4.1.0 cacheE=$hp/E/games/Longshot/cache/longshot-builder
    mkdir -p "$lsE" "$cacheE/work"
    p=$(squadala_home_place "$hp/C/kit" "$lsE" "$cacheE")
    t 'place: Longshot (cache) on E, kit on the home'"'"'s -> beside the Longshot folder' '[[ $p == "$hp/E/games/squadala-data"$'"'"'\t'"'"'*cache* ]]'
    p=$(squadala_home_place "$hp/E/kits/Squadala" "" "")
    t 'place: no Longshot, kit on E -> beside the kit' '[[ ${p%%$'"'"'\t'"'"'*} == "$hp/E/kits/squadala-data" ]]'
    t 'place: no Longshot, kit on the home'"'"'s -> stays' '! squadala_home_place "$hp/C/kit" "" "" >/dev/null'
    t 'place: SQUADALA_HOME -> stays' '! SQUADALA_HOME=$hp/mine squadala_home_place "$hp/E/kits/Squadala" "" "" >/dev/null'
    FREE[2]=10
    t 'place: no room on E -> stays' '! squadala_home_place "$hp/E/kits/Squadala" "" "" >/dev/null'
    FREE[2]=943718400
    t 'cache: no Longshot, home on E -> <home>/longshot-cache' '[[ $(squadala_cache_for "" "$hp/E/sq" "" "$HOME/.cache/longshot/longshot-builder") == "$hp/E/sq/longshot-cache" ]]'
    t 'cache: no Longshot, home on the default'"'"'s -> the per-user cache' '[[ $(squadala_cache_for "" "$def" "" "$HOME/.cache/x") == "$HOME/.cache/x" ]]'
    w=$(OOT_COOP_TEST_FREE_KB= squadala_room "$def" "$cacheE" 0 2>&1)
    t 'room: home on 1, cache on E -> 30 GB there, the way out said' '[[ $w == *"about 30 GB free"* && $w == *SQUADALA_HOME* ]]'
    t 'room: home and warm cache on E -> room' 'OOT_COOP_TEST_FREE_KB= squadala_room "$hp/E/sq" "$cacheE" 0'
    # (an install in ~/.local/share moved to E)
    mkdir -p "$def/longshot-4.1.0/builds/default" "$def/longshot-4.1.0/squadala" "$def/profile/saves/save" "$def/profile/mods/_coop-puppet" "$def/downloads" "$def/game-files" "$hp/C/old/romfs"
    echo romfs >"$hp/C/old/romfs/a"; ln -s "$hp/C/old/romfs" "$def/game-files/romfs"
    printf '{"version_dir": "%s"}\n' "$def/longshot-4.1.0" >"$def/install.json"
    printf '{"game": "%s"}\n' "$def/game-files" >"$def/profile/profile.json"
    echo prog >"$def/longshot-4.1.0/Longshot"; head -c 1000 /dev/zero >"$def/longshot-4.1.0/builds/default/image.bin"
    echo 'my save' >"$def/profile/saves/save/slot_01"; echo pack >"$def/profile/mods/_coop-puppet/p"
    echo nup >"$def/downloads/game.nup"; echo cs >"$def/downloads/cs.zip"
    mkdir -p "$def/profileB"; ln -s "$def/profile/mods" "$def/profileB/mods"
    to=$hp/E/games/squadala-data; mkdir -p "$to"
    said=$(squadala_move_home "$def" "$to" 2>&1)
    t 'move: the pointer names the new home' '[[ $(squadala_home) == "$to" ]]'
    t 'move: saves, mods and the program copied; the game folder and dump links not' '[[ $(cat "$to/profile/saves/save/slot_01") == "my save" && -f $to/profile/mods/_coop-puppet/p && -f $to/longshot-4.1.0/Longshot && ! -e $to/longshot-4.1.0/builds && ! -e $to/game-files ]]'
    t 'move: install.json, profile.json and links name the new home' '[[ $(json_str "$to/install.json" version_dir) == "$to/longshot-4.1.0" && $(json_str "$to/profile/profile.json" game) == "$to/game-files" && $(readlink "$to/profileB/mods") == "$to/profile/mods" ]]'
    t 'move: on the old place saves, mods, install.json and the .nup stay; the game, program, downloads go; MOVED.txt' '[[ -f $def/profile/saves/save/slot_01 && -f $def/profile/mods/_coop-puppet/p && -f $def/install.json && -f $def/downloads/game.nup && ! -e $def/longshot-4.1.0 && ! -e $def/downloads/cs.zip && ! -e $def/game-files && -f $def/MOVED.txt && $(cat "$hp/C/old/romfs/a") == romfs ]]'
    t 'move: the lines said' '[[ $said == *"moved its folder from $def to $to"* ]]'
    t 'move: the next start keeps it' '! squadala_home_place "$hp/C/kit" "$lsE" "$cacheE" >/dev/null'
    # (review: the pointer gone after a move -> the home on E is named again, never copied over by the spare copy)
    echo 'newer save' >"$to/profile/saves/save/slot_01"; rm -f "$(squadala_home_pointer)"
    p=$(squadala_home_place "$hp/C/kit" "$lsE" "$cacheE")
    t 'pointer gone: the moved home is found again (adopted, install.json there)' '[[ ${p%%$'"'"'\t'"'"'*} == "$to" && -f $to/install.json ]]'
    t 'pointer gone: the newer save on E is untouched' '[[ $(cat "$to/profile/saves/save/slot_01") == "newer save" ]]'
    # (a real home in the default place, no MOVED.txt, and a home on E: neither is copied over the other)
    rm -f "$def/MOVED.txt"
    p=$(squadala_home_place "$hp/C/kit" "$lsE" "$cacheE")
    t 'two homes: the busy E place is skipped (the drive top instead)' '[[ ${p%%$'"'"'\t'"'"'*} == "$hp/E/squadala-data" ]]'
)
printf '%s\n' "$out"
failed=$((failed + $(printf '%s\n' "$out" | grep -c '^FAIL')))

# Rows 2095-2097: Character Select one folder deep (his release zip extracted into mods, where the game finds it) is in
# the pack stamp, with the Characters tab the pack is made for (his code patch -> his tab): either change makes it again.
csk=$tmp/cs-stamp-kit csp=$tmp/cs-stamp-profile
cs_in="$csp/mods/CS-v0/mods/OoT Character Select"
mkdir -p "$csk/data/tools/puppet_pack" "$cs_in/romfs/UI" "$csp/mods/coop-puppet/romfs" "$csp/mods/_off/mods/X/romfs"
echo 'x = 1' >"$csk/data/tools/puppet_pack/build.py"
printf '{"format": 1, "mod": "OoT Character Select", "characters": []}' >"$cs_in/characters.json"
cp "$cs_in/characters.json" "$csp/mods/_off/mods/X/characters.json"
st1=$(squadala_pack_stamp "$csk" "$csp")
check 'Character Select nested in its zip folder: in the pack stamp' has "$st1" ' charsel:CS-v0/mods/OoT Character Select characters:'
check 'Character Select nested, no code patch of his: co-op tab, no models' has "$st1" ' models:none tab:own'
mkdir -p "$cs_in/exefs"; echo 'IPS32EEOF' >"$cs_in/exefs/E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348.ips"
st2=$(squadala_pack_stamp "$csk" "$csp")
check 'Character Select default part with his code patch: his tab, the stamp changes' bash -c '[[ $1 == *" tab:his" && $1 != "$2" ]]' _ "$st2" "$st1"
check 'Character Select dirs: the top folders, then mod folders deeper down (none under _)' eq "$(squadala_charsel_dirs "$csp/mods" | tr '\n' '|')" 'CS-v0|_off|coop-puppet|CS-v0/mods/OoT Character Select|'

((failed == 0)) || { echo "$failed failed"; exit 1; }
echo 'All passed.'
