#!/usr/bin/env bash
# Tests for Tools/uninstall-squadala.sh (scripts/uninstall.sh) and Tools/choose-game-file.sh of the Linux kit, on a fake
# home, a fake Squadala install, the player's own fake Longshot and stand-in programs. No network, no game.
#   bash tools/release/tests/linux_uninstall_test.sh
set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
src=$(dirname "$here")/kit/linux-longshot
tmp=$(mktemp -d "${TMPDIR:-/tmp}/oot-coop-uninstall-test-XXXXXX")
bg=
trap '[ -n "$bg" ] && kill "$bg" 2>/dev/null; [ -n "${KEEP_TMP-}" ] || rm -rf "$tmp"' EXIT
root="$tmp/a player"   # (a space in the path)
export HOME="$root/home"
unset XDG_DATA_HOME XDG_CACHE_HOME SQUADALA_HOME DISPLAY WAYLAND_DISPLAY KIT
failed=0
check() {  # check "what" command...
    local what=$1
    shift
    if "$@"; then echo "ok   $what"; else echo "FAIL $what"; failed=$((failed + 1)); fi
}
tree() { find "$1" -printf '%p|%y|%s\n' | LC_ALL=C sort; }

# --- A clean kit (Tools/, "Squadala files/") -----------------------------------------------------------------------
kit="$root/Squadala kit"
H="$kit/Squadala files"
mkdir -p "$kit/Tools" "$H/scripts" "$H/data"
cp "$src/Tools/uninstall-squadala.sh" "$src/Tools/choose-game-file.sh" "$kit/Tools/"
cp "$src/scripts/lib.sh" "$src/scripts/uninstall.sh" "$src/scripts/kit-layout.sh" "$H/scripts/"
printf '#!/bin/sh\nexit 0\n' >"$H/scripts/start.sh"
printf '#!/bin/sh\necho "start-squadala.sh $*" >>"$HOME/started.txt"\n' >"$kit/start-squadala.sh"

# --- The player's own Longshot and the builder cache: never touched ------------------------------------------------
ls_data=$HOME/.local/share/longshot
mkdir -p "$ls_data/versions/4.0.0" "$ls_data/profiles/default/saves" "$HOME/.cache/longshot/longshot-builder/x"
echo theirs >"$ls_data/versions/4.0.0/Longshot"
echo save >"$ls_data/profiles/default/saves/slot_1"
echo c >"$HOME/.cache/longshot/longshot-builder/x/c"
apps=$HOME/.local/share/applications
other() { mkdir -p "$apps"; printf '[Desktop Entry]\nName=Other\nExec=other\n' >"$apps/other.desktop"; }
theirs() { tree "$ls_data"; tree "$HOME/.cache"; tree "$kit"; cat "$apps/other.desktop"; }

# A Squadala install in $1 (a home), its menu entries for the kit.
fake_install() {
    local sq=$1
    mkdir -p "$sq/longshot-4.0.0-sq1/squadala" "$sq/longshot-4.0.0-sq1/game" "$sq/profile/saves/save" "$sq/profile/settings" \
        "$sq/profile/mods" "$sq/tools/ootrr"
    printf '{"version":"4.0.0-sq1","game_dir":"%s"}\n' "$sq/longshot-4.0.0-sq1/game" >"$sq/install.json"
    echo program >"$sq/longshot-4.0.0-sq1/Longshot"
    cp "$(command -v bash)" "$sq/longshot-4.0.0-sq1/game/longshot-game"   # (not sleep: a coreutils of one program does not run under another name)
    echo icon >"$sq/longshot-4.0.0-sq1/squadala-icon.png"
    echo my-save >"$sq/profile/saves/save/slot_1"
    echo v >"$sq/profile/settings/video.txt"
    echo m >"$sq/profile/mods/a-mod.txt"
    echo '{}' >"$sq/profile/profile.json"
    other
    printf '[Desktop Entry]\nName=Squadala\nExec=bash "%s/start-squadala.sh"\n' "$kit" >"$apps/oot-coop.desktop"
    printf '[Desktop Entry]\nName=Squadala Local Co-op\nExec=sh "%s/start-squadala-local-coop.sh"\n' "$kit" >"$apps/oot-coop-local.desktop"
    printf '[Desktop Entry]\nName=Squadala - Report a problem\nExec=bash "%s/start-squadala.sh" --report\n' "$kit" >"$apps/oot-coop-report.desktop"
}
SQ=$HOME/.local/share/squadala
un() { bash "$kit/Tools/uninstall-squadala.sh" "$@" </dev/null >"$tmp/out.txt" 2>&1; CODE=$?; }
said() { grep -qF -- "$1" "$tmp/out.txt" || { sed 's/^/     /' "$tmp/out.txt"; return 1; }; }
export tmp
export -f said

# --- 1. keep (the default answer) ------------------------------------------------------------------------------------
fake_install "$SQ"
before=$(theirs)
un --yes --saves keep
check 'keep: exit 0' [ "$CODE" = 0 ]
check 'keep: only profile/saves is left in the home' [ "$(cd "$SQ" && find . | LC_ALL=C sort | tr '\n' ' ')" = '. ./profile ./profile/saves ./profile/saves/save ./profile/saves/save/slot_1 ' ]
check 'keep: the save is unchanged' grep -qx my-save "$SQ/profile/saves/save/slot_1"
check 'keep: the three menu entries are gone, another stays' bash -c '[ ! -e "$1/oot-coop.desktop" ] && [ ! -e "$1/oot-coop-local.desktop" ] && [ ! -e "$1/oot-coop-report.desktop" ] && [ -f "$1/other.desktop" ]' _ "$apps"
check 'keep: the player'"'"'s Longshot, the builder cache and the kit are untouched' [ "$(theirs)" = "$before" ]
check 'keep: says the saves are kept, where, and what it left' bash -c 'said "Your saves are kept in $1/profile/saves" && said "Your Longshot and its launcher are not changed" && said "non-Steam"' _ "$SQ"

# --- 2. run twice: nothing to do ---------------------------------------------------------------------------------
s1=$(tree "$HOME")
un --yes --saves keep
check 'twice: exit 0, nothing changed, says only the saves are kept' bash -c '[ "$1" = 0 ] && [ "$2" = "$3" ] && said "only your saves are kept"' _ "$CODE" "$s1" "$(tree "$HOME")"
un
check 'twice, no flags and no terminal: still nothing to do (exit 0, no question)' bash -c '[ "$1" = 0 ] && said "not installed"' _ "$CODE"

# --- 3. delete -----------------------------------------------------------------------------------------------------
rm -rf "$SQ"; fake_install "$SQ"
un --yes --saves delete
check 'delete: the home is gone' bash -c '[ "$1" = 0 ] && [ ! -e "$2" ] && said "is gone"' _ "$CODE" "$SQ"
check 'delete: the player'"'"'s Longshot is untouched' [ "$(theirs)" = "$before" ]
un --yes --saves delete
check 'delete, twice: not installed, exit 0' bash -c '[ "$1" = 0 ] && said "Squadala is not installed on this PC (no"' _ "$CODE"

# --- 4. the game running: refused, nothing removed ---------------------------------------------------------------
fake_install "$SQ"
"$SQ/longshot-4.0.0-sq1/game/longshot-game" -c 'for i in {1..60}; do sleep 1; done' & bg=$!
sleep 0.3
s1=$(tree "$HOME")
un --yes --saves delete
check 'running: exit 1, names the program, nothing removed (menu entry too)' bash -c '[ "$1" = 1 ] && said "Squadala is running (longshot-game)" && said "Nothing was removed" && [ "$2" = "$3" ]' _ "$CODE" "$s1" "$(tree "$HOME")"
kill "$bg" 2>/dev/null; wait "$bg" 2>/dev/null; bg=
un --yes --saves delete
check 'closed: then it removes' bash -c '[ "$1" = 0 ] && [ ! -e "$2" ]' _ "$CODE" "$SQ"

# --- 5. no terminal and no --yes: asks for one, changes nothing ----------------------------------------------------
fake_install "$SQ"
s1=$(tree "$HOME")
un --saves keep
check 'no terminal: exit 1, says how, nothing changed' bash -c '[ "$1" = 1 ] && said "bash Tools/uninstall-squadala.sh" && [ "$2" = "$3" ]' _ "$CODE" "$s1" "$(tree "$HOME")"
if command -v script >/dev/null 2>&1; then
    printf 'n\n' | script -qec "bash '$kit/Tools/uninstall-squadala.sh'" /dev/null >"$tmp/out.txt" 2>&1
    check 'a terminal, answer n: nothing changed' bash -c 'said "Nothing changed." && [ "$1" = "$2" ]' _ "$s1" "$(tree "$HOME")"
    printf 'y\n\n' | script -qec "bash '$kit/Tools/uninstall-squadala.sh'" /dev/null >"$tmp/out.txt" 2>&1
    check 'a terminal, y then Enter: removed, the saves kept (default)' bash -c 'said "Keep your Squadala saves? [Y/n]" && grep -qx my-save "$1/profile/saves/save/slot_1" && [ ! -e "$1/install.json" ]' _ "$SQ"
fi
rm -rf "$SQ"

# --- 6. a home on another disk: SQUADALA_HOME, and the pointer the start writes --------------------------------------
disk="$root/other disk/Squadala"
fake_install "$disk"
SQUADALA_HOME=$disk un --yes --saves delete
check 'SQUADALA_HOME: that home is gone, the default never made' bash -c '[ "$1" = 0 ] && [ ! -e "$2" ] && [ ! -e "$3" ]' _ "$CODE" "$disk" "$SQ"
fake_install "$disk"
printf '%s\n' "$disk" >"$HOME/.local/share/squadala-home.txt"
mkdir -p "$SQ" && echo spare >"$SQ/MOVED.txt"
un --yes --saves delete
check 'pointer: the home it names is removed, the pointer too; the spare copy is named, kept' bash -c '[ "$1" = 0 ] && [ ! -e "$2" ] && [ ! -e "$3/.local/share/squadala-home.txt" ] && [ -f "$4/MOVED.txt" ] && said "spare copy"' _ "$CODE" "$disk" "$HOME" "$SQ"
fake_install "$disk"
printf '%s\n' "$disk" >"$HOME/.local/share/squadala-home.txt"
un --yes --saves keep
check 'pointer, saves kept: the pointer stays (a later Squadala finds them)' bash -c '[ "$1" = 0 ] && [ -f "$2/profile/saves/save/slot_1" ] && [ -f "$3/.local/share/squadala-home.txt" ]' _ "$CODE" "$disk" "$HOME"
rm -rf "$disk" "$SQ" "$HOME/.local/share/squadala-home.txt"

# --- 7. a folder that is not Squadala's: refused -----------------------------------------------------------------------
mkdir -p "$root/not ours/docs" && echo x >"$root/not ours/docs/a.txt"
SQUADALA_HOME="$root/not ours" un --yes --saves delete
check 'not Squadala'"'"'s folder: exit 1, nothing removed' bash -c '[ "$1" = 1 ] && [ -f "$2/docs/a.txt" ] && said "does not look like Squadala"' _ "$CODE" "$root/not ours"

fake_install "$HOME"
s1=$(tree "$HOME")
SQUADALA_HOME=$HOME un --yes --saves delete
check 'SQUADALA_HOME = the home folder: exit 1, nothing removed (menu entry too)' bash -c '[ "$1" = 1 ] && [ "$2" = "$3" ] && said "holds more than Squadala"' _ "$CODE" "$s1" "$(tree "$HOME")"
rm -rf "$HOME/install.json" "$HOME/profile" "$HOME/longshot-4.0.0-sq1" "$HOME/tools"

# --- 7b. a hand-set folder that holds other things too: only Squadala's entries go -----------------------------------
mix="$root/my games"
fake_install "$mix"
mkdir -p "$mix/docs" "$mix/longshot-4.0.0/data" "$mix/tools/mine"
echo x >"$mix/docs/a.txt"; echo p >"$mix/longshot-4.0.0/Longshot"; echo t >"$mix/tools/mine/t"; echo n >"$mix/my.nup"
SQUADALA_HOME=$mix un --yes --saves delete
check 'mixed folder: Squadala gone, own files, own Longshot, own tools and the .nup stay' bash -c '[ "$1" = 0 ] && [ ! -e "$2/install.json" ] && [ ! -e "$2/profile" ] && [ ! -e "$2/longshot-4.0.0-sq1" ] && [ -f "$2/docs/a.txt" ] && [ -f "$2/longshot-4.0.0/Longshot" ] && [ -f "$2/tools/mine/t" ] && [ -f "$2/my.nup" ] && said "Left as it is"' _ "$CODE" "$mix"
rm -rf "$mix"; mkdir -p "$mix/longshot-4.0.0" && echo p >"$mix/longshot-4.0.0/Longshot"
SQUADALA_HOME=$mix un --yes --saves delete
check 'only the player'"'"'s own longshot-<version> folder: refused' bash -c '[ "$1" = 1 ] && [ -f "$2/longshot-4.0.0/Longshot" ]' _ "$CODE" "$mix"
rm -rf "$mix"

# --- 7c. a .nup in the home, linked saves, a second run after delete ----------------------------------------------------
fake_install "$SQ"
echo n >"$SQ/profile/mods/Game.NUP"
un --yes --saves delete
check '.nup: kept and named' bash -c '[ "$1" = 0 ] && [ -f "$2/profile/mods/Game.NUP" ] && [ ! -e "$2/install.json" ] && said "Left as it is"' _ "$CODE" "$SQ"
un --yes --saves delete
check '.nup left, second run: not installed, exit 0' bash -c '[ "$1" = 0 ] && said "not installed"' _ "$CODE"
rm -rf "$SQ"; fake_install "$SQ"
mv "$SQ/profile/saves" "$root/saves elsewhere"; ln -s "$root/saves elsewhere" "$SQ/profile/saves"
un --yes --saves keep
check 'linked saves, keep: the link and the save stay' bash -c '[ "$1" = 0 ] && [ -L "$2/profile/saves" ] && [ -f "$2/profile/saves/save/slot_1" ]' _ "$CODE" "$SQ"
rm -rf "$SQ" "$root/saves elsewhere"; fake_install "$SQ"
mv "$SQ/profile" "$root/profile elsewhere"; ln -s "$root/profile elsewhere" "$SQ/profile"
un --yes --saves keep
check 'linked profile, keep: the link and the save stay' bash -c '[ "$1" = 0 ] && [ -L "$2/profile" ] && [ -f "$2/profile/saves/save/slot_1" ]' _ "$CODE" "$SQ"
rm -rf "$SQ" "$root/profile elsewhere"

# --- 8. a 0.13-layout kit (its game in data/game, flat top): only the menu entry goes -----------------------------------
old="$root/old kit"
mkdir -p "$old/scripts" "$old/data/game"
cp "$src/Tools/uninstall-squadala.sh" "$old/"
cp "$src/scripts/lib.sh" "$src/scripts/uninstall.sh" "$old/scripts/"
printf '#!/bin/sh\nexit 0\n' >"$old/scripts/start.sh"
echo game >"$old/data/game/longshot"; echo s >"$old/data/game/save.bin"
other
printf '[Desktop Entry]\nName=Squadala\nExec=bash "%s/start-squadala.sh"\n' "$old" >"$apps/oot-coop.desktop"
s1=$(tree "$old")
bash "$old/uninstall-squadala.sh" --yes </dev/null >"$tmp/out.txt" 2>&1; CODE=$?
check '0.13 kit: exit 0, the menu entry gone, the kit untouched, says delete this folder' bash -c '[ "$1" = 0 ] && [ ! -e "$2/oot-coop.desktop" ] && [ -f "$2/other.desktop" ] && [ "$3" = "$4" ] && said "delete this kit folder"' _ "$CODE" "$apps" "$s1" "$(tree "$old")"
check '0.13 kit: no message names Tools/ (its files are at the top)' bash -c '! grep -q "Tools/" "$1"' _ "$tmp/out.txt"

# --- 9. choose-game-file.sh ------------------------------------------------------------------------------------------
rm -f "$HOME/started.txt"
bash "$kit/Tools/choose-game-file.sh" </dev/null >"$tmp/out.txt" 2>&1; CODE=$?
check 'choose-game-file, no terminal and no desktop: exit 1, says how, the start not run' bash -c '[ "$1" = 1 ] && said "bash Tools/choose-game-file.sh" && [ ! -e "$2/started.txt" ]' _ "$CODE" "$HOME"
mkdir -p "$tmp/bin"
printf '#!/bin/sh\necho "konsole $*" >"%s/term.txt"\n' "$tmp" >"$tmp/bin/konsole"; chmod +x "$tmp/bin/konsole"
DISPLAY=:9 PATH="$tmp/bin:$PATH" bash "$kit/Tools/choose-game-file.sh" </dev/null >"$tmp/out.txt" 2>&1; CODE=$?
sleep 0.3
check 'choose-game-file, a desktop: a terminal opens running it' bash -c '[ "$1" = 0 ] && grep -qF "choose-game-file.sh" "$2/term.txt" && grep -q "^konsole -e bash -c" "$2/term.txt"' _ "$CODE" "$tmp"
if command -v script >/dev/null 2>&1; then
    script -qec "bash '$kit/Tools/choose-game-file.sh'" /dev/null </dev/null >"$tmp/out.txt" 2>&1
    check 'choose-game-file, in a terminal: start-squadala.sh --choose-game' grep -qx 'start-squadala.sh --choose-game' "$HOME/started.txt"
fi

echo
if ((failed)); then echo "$failed FAILED"; exit 1; fi
echo 'all passed'
