#!/usr/bin/env bash
# Tests for the Linux kit's local co-op (tools/release/kit/linux-longshot/scripts/local-coop.sh, design
# reports/design-linux-local-coop.md phase 1): the ini helpers, profile names, the run-value list, each window's shape,
# player N's profile and mods mirror and own files, and whole starts with a fake Squadala program (a script that notes
# how it was started and runs a "longshot-game" child: a copy of bash that sleeps). Linux only (/proc, cp -al, find -printf).
#   bash tools/release/tests/linux_local_coop_test.sh
set -u
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
src=$(dirname "$here")/kit/linux-longshot
failed=0
check() {  # check "what" command...
    local what=$1
    shift
    if "$@"; then echo "ok   $what"; else echo "FAIL $what"; failed=$((failed + 1)); return 1; fi   # (1: a check's || cat shows why)
}
[[ $(uname -s) == Linux ]] || { echo 'skip: Linux only'; exit 0; }
command -v python3 >/dev/null 2>&1 || { echo 'no python3'; exit 1; }
tmp=$(mktemp -d "${TMPDIR:-/tmp}/oot-coop-local-test-XXXXXX")
trap '[ -n "${KEEP_TMP-}" ] || rm -rf "$tmp"' EXIT

# A kit's data folder and Squadala's home as longshot-install.sh leaves them, and the fake program.
export KIT=$tmp/kit SQUADALA_HOME=$tmp/sq
export KIT_MEMINFO=$tmp/meminfo   # (plenty: a CI runner short of memory must not fill the problem line)
printf 'MemAvailable: 104857600 kB\nSwapFree: 0 kB\n' >"$KIT_MEMINFO"
mkdir -p "$KIT/data/logs" "$SQUADALA_HOME/profile/mods/coop-puppet/sub" "$SQUADALA_HOME/profile/settings" \
    "$SQUADALA_HOME/longshot-4.0.0" "$tmp/game" "$tmp/fake"
# A copy of bash, not of sleep: uutils coreutils (Ubuntu 25.10+, the ubuntu-26.04 runner) is one multi-call program that
# picks its tool by its own name, so a sleep copied as longshot-game exits at once ("function/utility not found").
cp "$(command -v bash)" "$tmp/game/longshot-game"
printf '{"name": "Squadala", "game": "/games/oot.nup", "mods": ["coop-puppet"]}\n' >"$SQUADALA_HOME/profile/profile.json"
printf '{"ok": 1}\n' >"$SQUADALA_HOME/profile/trust.json"
printf 'a = 1\n' >"$SQUADALA_HOME/profile/settings/settings.toml"
printf 'pack' >"$SQUADALA_HOME/profile/mods/coop-puppet/sub/model.bin"
printf 'seed' >"$SQUADALA_HOME/profile/mods/seed.lsmod"
mkdir -p "$SQUADALA_HOME/profile/mods/_coop-puppet.new"
printf '{}' >"$SQUADALA_HOME/profile/mods/coop-mods.settings.json"
prog=$SQUADALA_HOME/longshot-4.0.0/squadala-longshot
cat >"$prog" <<'EOF'
#!/usr/bin/env bash
args=("$@") prof=
for ((i = 0; i < ${#args[@]}; i++)); do [[ ${args[i]} == --profile ]] && prof=${args[i + 1]}; done
out=$FAKE_DIR/${prof##*/}
printf '%s\n' "${args[@]}" >"$out.args"
for k in OOT_COOP_LOCAL_HOST LICHII_COOP_PAD LICHII_COOP_KEYBOARD LICHII_COOP_COLOR HOS_FULLSCREEN HOS_FPS_MAX HOS_ASPECT \
    HOS_OUTPUT_RES HOS_WINDOW_SIZE HOS_WINDOW_TITLE LONGSHOT_SET LONGSHOT_CACHE OOT_COOP_RESTART_LOOP OOT_COOP_KIT_START \
    SDL_VIDEODRIVER LICHII_COOP_VOICE LICHII_COOP_MUSIC LONGSHOT_KEEP LONGSHOT_KEEP_BASE HOS_COOP_WINDOW_STATE; do
    [[ -n ${!k+x} ]] && printf '%s=%s\n' "$k" "${!k}"
done >"$out.env"
pwd >"$out.cwd"
date +%s.%N >>"$FAKE_DIR/order"; echo "${prof##*/}" >>"$FAKE_DIR/order"
echo "the game of ${prof##*/}"
# The fake game runs until the kit has looked at it, then FAKE_SECONDS (a fixed 3 s lost that race on a busy CI runner:
# the kit's /proc looks and 1 s steps ran past it, red checks by chance). Game 1 (the host, profile): until game 2's
# program has started (local_coop_start starts it only after local_coop_wait_host saw game 1's game still running
# KIT_LOCAL_SETTLE s later). A seat started by --add with FAKE_RES (its --result file): until the answer's started= line
# is written (the add has looked for every game it started). At most 30 s either way.
if [[ ${prof##*/} == profile ]]; then
    rm -f "$FAKE_DIR/seat-up"; hold=up
else
    : >"$FAKE_DIR/seat-up"; hold=${FAKE_RES:+res}
fi
[[ ${FAKE_DIE-} == "${prof##*/}" ]] && exit 3
export LONGSHOT_PROFILE=$prof   # (as the builder gives its game: local_coop_seat_pid, the module's RunningPlayers)
"$FAKE_GAME" -c 'i=0
    while [ $i -lt 300 ]; do
        case $2 in up) [ -e "$3/seat-up" ] && break ;; res) grep -q "^started=" "$4" 2>/dev/null && break ;; *) break ;; esac
        sleep 0.1; i=$((i + 1))
    done
    sleep "$1"; exit 0' longshot-game "${FAKE_SECONDS:-3}" "$hold" "$FAKE_DIR" "${FAKE_RES-}" &  # exit 0: bash stays the game, no exec
wait $!
[[ ${FAKE_EXIT-} == "${prof##*/}:"* ]] && exit "${FAKE_EXIT#*:}"
exit 0
EOF
chmod +x "$prog"
export SQUADALA_PROGRAM=$prog SQUADALA_PROFILE=$SQUADALA_HOME/profile SQUADALA_CACHE=$tmp/cache
export FAKE_DIR=$tmp/fake FAKE_GAME=$tmp/game/longshot-game
export KIT_LOCAL_WAIT=15 KIT_LOCAL_SETTLE=1 KIT_LOCAL_POLL=0.2 KIT_LOCAL_SCREEN='1920 1080'
unset DISPLAY WAYLAND_DISPLAY XDG_CURRENT_DESKTOP OOT_COOP_LOCAL_PLAYERS KIT_LOCAL_MONITORS SDL_VIDEODRIVER LICHII_COOP_VOICE LONGSHOT_KEEP LONGSHOT_KEEP_BASE
lc() {  # lc 'commands': in a shell with lib.sh and local-coop.sh loaded
    bash -c '. "$1/scripts/lib.sh"; . "$1/scripts/local-coop.sh"; eval "$2"' _ "$src" "$1"
}

# --- pieces -----------------------------------------------------------------------------------------------------------
check 'local_coop_wanted: 2-4 only (unset, 1, 5, x: solo)' lc '
    [ "$(OOT_COOP_LOCAL_PLAYERS=3 local_coop_wanted)" = 3 ] && ! local_coop_wanted && ! OOT_COOP_LOCAL_PLAYERS=1 local_coop_wanted &&
    ! OOT_COOP_LOCAL_PLAYERS=5 local_coop_wanted && ! OOT_COOP_LOCAL_PLAYERS=x local_coop_wanted'
check 'gamescope: Steam Deck Game Mode is seen, a desktop is not' lc '
    XDG_CURRENT_DESKTOP=gamescope local_coop_gamescope && ! XDG_CURRENT_DESKTOP=KDE local_coop_gamescope'
check 'profiles: 1 = profile, 2-4 = profileB..D beside it' lc '
    [ "$(local_coop_profile_dir /h/profile 1)" = /h/profile ] && [ "$(local_coop_profile_dir /h/profile 2)" = /h/profileB ] &&
    [ "$(local_coop_profile_dir /h/profile 4)" = /h/profileD ]'
printf '# c\r\nname = Old\r\n; port = 1\r\nport = 27510\r\nport=27511\r\n' >"$tmp/a.ini"
check 'ini: last active value, comments and CRLF skipped; set replaces the first and drops the rest, or adds' lc "
    [ \"\$(local_ini_get '$tmp/a.ini' port)\" = 27511 ] && [ \"\$(local_ini_get '$tmp/a.ini' name)\" = Old ] &&
    ! local_ini_get '$tmp/a.ini' none && local_ini_set '$tmp/a.ini' port 5 && local_ini_set '$tmp/a.ini' new x &&
    [ \"\$(grep -c '^port' '$tmp/a.ini')\" = 1 ] && grep -qx 'port=5' '$tmp/a.ini' && grep -qx 'new=x' '$tmp/a.ini' &&
    grep -qx '; port = 1' '$tmp/a.ini'"
check 'run values: an entry replaces its mod:key, others stay' lc '
    [ "$(local_coop_set_add "a/b:x=1,system/graphics:output_res=1x1" system/graphics:output_res=8x8)" = "a/b:x=1,system/graphics:output_res=8x8" ] &&
    [ "$(local_coop_set_add "" a:b=1)" = a:b=1 ]'
check 'shape: 2 players on 1920x1080 = halves (960 x 1000 with the title bar), the picture at that size' lc '
    s=$(local_coop_shape 1920 1080 2 1)
    grep -qx HOS_ASPECT=960:1000 <<<"$s" && grep -qx HOS_OUTPUT_RES=960x1000 <<<"$s" && grep -qx HOS_WINDOW_SIZE=960x1000 <<<"$s" &&
    grep -qx OUTPUT_SET=system/graphics:output_res=960x1000 <<<"$s"'
check 'shape: 4 players = quarters; Steam Deck 1280x800 two = 640x720; too small = none' lc '
    grep -qx HOS_OUTPUT_RES=960x456 <<<"$(local_coop_shape 1920 1080 4 4)" &&
    grep -qx HOS_ASPECT=960:460 <<<"$(local_coop_shape 1920 1080 4 4)" &&
    grep -qx HOS_WINDOW_SIZE=640x720 <<<"$(local_coop_shape 1280 800 2 2)" && [ -z "$(local_coop_shape 1280 800 4 1)" ]'
# A long xrandr (several outputs, hundreds of modes: more than one pipe write) under start.sh's set -euo pipefail.
mkdir -p "$tmp/xr"
{ echo '#!/usr/bin/env bash'; echo 'echo "Screen 0: minimum 8 x 8, current 4480 x 1440, maximum 32767 x 32767"'
  echo 'echo "DP-1 connected 1920x1080+0+0 (normal left inverted right x axis y axis) 527mm x 296mm"'
  echo 'for ((i = 0; i < 400; i++)); do echo "   $((800 + i))x600     60.00 +  59.94    50.00    30.00    29.97    25.00    24.00  "; done'
  echo 'echo "HDMI-1 connected primary 2560x1440+1920+0 (normal left inverted right x axis y axis) 597mm x 336mm"'
  echo 'for ((i = 0; i < 400; i++)); do echo "   $((800 + i))x700     60.00 +  59.94  "; done'
  echo 'echo "DP-2 disconnected (normal left inverted right x axis y axis)"'; } >"$tmp/xr/xrandr"
chmod +x "$tmp/xr/xrandr"
check 'screen: a long xrandr under set -euo pipefail: the primary output (not the first), no SIGPIPE loss' lc '
    set -euo pipefail; unset KIT_LOCAL_SCREEN; DISPLAY=:0 PATH='"$tmp/xr"':$PATH; s=$(local_coop_screen); [[ $s == "2560 1440" ]]'
sed -i 's/ primary / /' "$tmp/xr/xrandr"
check 'screen: no primary output: the first connected one' lc '
    set -euo pipefail; unset KIT_LOCAL_SCREEN; DISPLAY=:0 PATH='"$tmp/xr"':$PATH; s=$(local_coop_screen); [[ $s == "1920 1080" ]]'
check 'screen: none without X or xrandr (each game its own size)' lc 'unset KIT_LOCAL_SCREEN DISPLAY; ! local_coop_screen'

# --- player 2's profile, mods and files ---------------------------------------------------------------------------------
pB=$SQUADALA_HOME/profileB
mkdir -p "$pB/mods/old-mod" "$pB/squadala"
printf 'name = Zelda\ncolor = 255,0,0\nport = 1\n' >"$pB/squadala/coop.ini"
printf 'LICHII_COOP_PAD=3\n' >"$pB/squadala/coop-player.ini"
check 'profile 2: made (profile.json named, settings, trust, mods mirrored as hard links)' lc '
    local_coop_profile "$SQUADALA_PROFILE" "$SQUADALA_HOME/profileB" 2 python3 &&
    local_coop_player_files "$SQUADALA_HOME/profileB" 2 27561 pw &&
    grep -q "\"name\": \"Squadala player 2\"" "$SQUADALA_HOME/profileB/profile.json" &&
    grep -q oot.nup "$SQUADALA_HOME/profileB/profile.json" && [ -f "$SQUADALA_HOME/profileB/settings/settings.toml" ] &&
    [ -f "$SQUADALA_HOME/profileB/trust.json" ] &&
    [ "$(stat -c %i "$SQUADALA_HOME/profileB/mods/coop-puppet/sub/model.bin")" = "$(stat -c %i "$SQUADALA_PROFILE/mods/coop-puppet/sub/model.bin")" ] &&
    [ -f "$SQUADALA_HOME/profileB/mods/seed.lsmod" ]'
check 'profile 2: _ folders and top files not mirrored, a mod player 1 has not is gone, no sync leftovers' bash -c '
    [ ! -e "$1/mods/_coop-puppet.new" ] && [ ! -e "$1/mods/coop-mods.settings.json" ] && [ ! -e "$1/mods/old-mod" ] &&
    ! ls -d "$1"/mods/_squadala-sync-* 2>/dev/null' _ "$pB"
check 'player 2 files: coop.ini = the session with the name and colour kept; its pad kept; keyboard off; kit; key' bash -c '
    grep -qx "server = 127.0.0.1" "$1/coop.ini" && grep -qx "port = 27561" "$1/coop.ini" && grep -qx "password = pw" "$1/coop.ini" &&
    grep -qx "name = Zelda" "$1/coop.ini" && grep -qx "color = 255,0,0" "$1/coop.ini" && [ "$(grep -c ^port "$1/coop.ini")" = 1 ] &&
    grep -qx LICHII_COOP_PAD=3 "$1/coop-player.ini" && grep -qx LICHII_COOP_KEYBOARD=off "$1/coop-player.ini" &&
    [ "$(cat "$1/coop-kit.txt")" = "$2" ] && [ "$(wc -c <"$1/player-key.txt")" -ge 32 ]' _ "$pB/squadala" "$KIT/data"
key=$(cat "$pB/squadala/player-key.txt")
ino=$(stat -c %i "$pB/mods/coop-puppet/sub/model.bin")
sleep 1.1; printf 'pack2' >"$SQUADALA_HOME/profile/mods/coop-puppet/sub/new.bin"
check 'profile 2 again: the key stays; a changed pack is mirrored again; the same one is left' lc '
    local_coop_profile "$SQUADALA_PROFILE" "$SQUADALA_HOME/profileB" 2 python3 &&
    local_coop_player_files "$SQUADALA_HOME/profileB" 2 27562 pw2 && [ -f "$SQUADALA_HOME/profileB/mods/coop-puppet/sub/new.bin" ]' &&
    check 'profile 2 again: player-key.txt kept' [ "$(cat "$pB/squadala/player-key.txt")" = "$key" ]
# fix-local-coop-join-wait-0144: the host's shared mod settings (the randomizer's seed) are player 1's in player 2's
mkdir -p "$SQUADALA_PROFILE/mods/oot-remake-randomizer"
printf '{"id":"oot-remake-randomizer","settings":[{"key":"on","shared":true},{"key":"seed","shared":true},{"key":"look"}]}' >"$SQUADALA_PROFILE/mods/oot-remake-randomizer/mod.json"
printf '{"settings":{"oot-remake-randomizer":{"on":"1","seed":"P1SEED"}}}' >"$SQUADALA_PROFILE/mods/coop-mods.settings.json"
printf '{"settings":{"oot-remake-randomizer":{"seed":"OLDSEED","look":"mine"},"other":{"k":"v"}}}' >"$pB/mods/coop-mods.settings.json"
check 'profile 2: the host'"'"'s shared mod settings are player 1'"'"'s (seed, switch), player 2'"'"'s own stay' lc '
    local_coop_profile "$SQUADALA_PROFILE" "$SQUADALA_HOME/profileB" 2 python3 >/dev/null &&
    python3 -c "import json, sys; d = json.load(open(sys.argv[1]))[\"settings\"]; sys.exit(0 if d == {\"oot-remake-randomizer\": {\"on\": \"1\", \"seed\": \"P1SEED\", \"look\": \"mine\"}, \"other\": {\"k\": \"v\"}} else 1)" "$SQUADALA_HOME/profileB/mods/coop-mods.settings.json"'
printf '{"settings":{}}' >"$SQUADALA_PROFILE/mods/coop-mods.settings.json"
check 'profile 2: player 1 has none set: player 2'"'"'s shared ones go, its own stay' lc '
    local_coop_profile "$SQUADALA_PROFILE" "$SQUADALA_HOME/profileB" 2 python3 >/dev/null &&
    python3 -c "import json, sys; d = json.load(open(sys.argv[1]))[\"settings\"]; sys.exit(0 if d == {\"oot-remake-randomizer\": {\"look\": \"mine\"}, \"other\": {\"k\": \"v\"}} else 1)" "$SQUADALA_HOME/profileB/mods/coop-mods.settings.json"'
rm -rf "$SQUADALA_PROFILE/mods/oot-remake-randomizer" "$SQUADALA_PROFILE/mods/coop-mods.settings.json"
check 'a new player gets pad N' lc 'local_coop_player_files "$SQUADALA_HOME/profileC" 3 1 p && grep -qx LICHII_COOP_PAD=3 "$SQUADALA_HOME/profileC/squadala/coop-player.ini"'

# --- whole starts with the fake program -------------------------------------------------------------------------------
start() {  # start N [VAR=VALUE ...]: local_coop_start N; its output in $tmp/out, its code in $tmp/code
    rm -f "$FAKE_DIR"/*
    local n=$1; shift
    env "$@" bash -c '. "$1/scripts/lib.sh"; . "$1/scripts/local-coop.sh"; local_coop_start "$2"; echo $? >"$3/code"' \
        _ "$src" "$n" "$tmp" >"$tmp/out" 2>&1
}
start 3 LONGSHOT_SET='a/b:x=1,system/graphics:output_res=1x1' OOT_COOP_RESTART_LOOP=1 HOS_WINDOW_TITLE='Squadala! v9' LICHII_COOP_PAD=7
check 'start 3: code 0, three games, game 1 first' bash -c '[ "$(cat "$1/code")" = 0 ] && [ "$(sed -n 2p "$2/order")" = profile ] &&
    [ "$(grep -c profile "$2/order")" = 3 ] && [ "$(awk "NR==1" "$2/order")" \< "$(awk "NR==3" "$2/order")" ]' _ "$tmp" "$FAKE_DIR" ||
    { cat "$tmp/out"; }
check 'start 3: game 1 hosts on 127.0.0.1 (port:password), pad 1 + keyboard, windowed, no restart loop' bash -c '
    port=$(sed -n "s/^port = //p" "$2/profileB/squadala/coop.ini"); pw=$(sed -n "s/^password = //p" "$2/profileB/squadala/coop.ini")
    grep -qx "OOT_COOP_LOCAL_HOST=$port:$pw" "$1/profile.env" && grep -qx LICHII_COOP_PAD=1 "$1/profile.env" &&
    grep -qx LICHII_COOP_KEYBOARD=focus "$1/profile.env" && grep -qx HOS_FULLSCREEN=0 "$1/profile.env" &&
    ! grep -q OOT_COOP_RESTART_LOOP "$1/profile.env" && ! grep -q LONGSHOT_SET "$1/profile.env" &&
    [ "$port" -ge 27560 ] && [ ${#pw} -eq 24 ] && grep -qx "port = $port" "$2/profileC/squadala/coop.ini"' _ "$FAKE_DIR" "$SQUADALA_HOME"
check 'start 3: games 2-3 have no host, pad or keyboard switch (their coop-player.ini), titles per player' bash -c '
    for p in profileB profileC; do ! grep -qE "OOT_COOP_LOCAL_HOST|LICHII_COOP_PAD|LICHII_COOP_KEYBOARD|OOT_COOP_RESTART_LOOP" "$1/$p.env" || exit 1; done
    grep -qx "HOS_WINDOW_TITLE=Squadala! v9 - player 1" "$1/profile.env" && grep -qx "HOS_WINDOW_TITLE=Squadala! v9 - player 3" "$1/profileC.env"' _ "$FAKE_DIR"
check 'start 3: run values as --set (the list kept, its output_res the quarter, title waits, windowed; mouse camera off from game 2)' bash -c '
    a=$(tr "\n" " " <"$1/profile.args"); b=$(tr "\n" " " <"$1/profileB.args")
    [[ $a == "play --profile $2/profile "* && $a == *"--set a/b:x=1 "* && $a == *"--set system/graphics:output_res=960x456 "* &&
       $a != *output_res=1x1* && $a == *"--set system/skip-title:skip_title_screen=0 "* && $a == *"--set system/graphics:fullscreen=0 "* &&
       $a == *"--output user "* && $a != *mouse_camera* && $b == *"--set system/controls:mouse_camera=2 "* && $b != *frame_rate_cap* ]]' _ "$FAKE_DIR" "$SQUADALA_HOME"
check 'start 3: shape switches, the cache, the program folder; the game logs in data/logs' bash -c '
    grep -qx HOS_ASPECT=960:460 "$1/profileC.env" && grep -qx HOS_WINDOW_SIZE=960x460 "$1/profileC.env" &&
    grep -qx "LONGSHOT_CACHE=$3" "$1/profileB.env" && [ "$(cat "$1/profileB.cwd")" = "$2" ] &&
    grep -q "the game of profileB" "$4/game-output-player2.log"' _ "$FAKE_DIR" "${prog%/*}" "$SQUADALA_CACHE" "$KIT/data/logs"
check 'start 3: voice and music off in games 2-3 only; LONGSHOT_KEEP = each game'"'"'s --set list, LONGSHOT_KEEP_BASE from its settings.toml' bash -c '
    ! grep -q LICHII_COOP_VOICE "$1/profile.env" && grep -qx LICHII_COOP_VOICE=off "$1/profileB.env" && grep -qx LICHII_COOP_VOICE=off "$1/profileC.env" &&
    ! grep -q LICHII_COOP_MUSIC "$1/profile.env" && grep -qx LICHII_COOP_MUSIC=off "$1/profileB.env" && grep -qx LICHII_COOP_MUSIC=off "$1/profileC.env" &&
    for p in profile profileB profileC; do
        k=$(sed -n "s/^LONGSHOT_KEEP=//p" "$1/$p.env"); s=$(sed -n "/^--set$/{n;p}" "$1/$p.args" | paste -sd, -)
        [[ -n $k && $k == "$s" ]] || exit 1
    done || exit 1   # (the voice/music lines above end their && list here: before, only the lines below decided)
    grep -q "^LONGSHOT_KEEP=.*system/controls:mouse_camera=2" "$1/profileB.env" &&
    k=$(sed -n "s/^LONGSHOT_KEEP=//p" "$1/profile.env" | sed "s/=[^,]*//g"); b=$(sed -n "s/^LONGSHOT_KEEP_BASE=//p" "$1/profile.env")
    [[ $b == *"a/b:x=,"* && $b == *"system/graphics:output_res=,"* && "$(sed "s/=[^,]*//g" <<<"$b")" == "$k" ]]' _ "$FAKE_DIR"
check 'start 3 without X: no SDL_VIDEODRIVER (nothing placed), the reason said once, the phase 1 sizes' bash -c '
    ! grep -q SDL_VIDEODRIVER "$1"/profile*.env && [ "$(grep -c "no X display (DISPLAY is not set)" "$2/out")" = 1 ] &&
    grep -q "screen 1920x1080: each window opens at its part" "$2/out"' _ "$FAKE_DIR" "$tmp"
check 'start 3: instances.txt in the module home lists players 2-3' bash -c '
    [ "$(cat "$1/squadala/local-players/instances.txt")" = "$(printf "2=%s\n3=%s" "$2/profileB" "$2/profileC")" ]' _ "${prog%/*}" "$SQUADALA_HOME"
check 'start 3: each close said; local-coop.log kept' bash -c 'grep -q "game 1 closed (code 0): the session ended" "$1/out" &&
    grep -q "game 3 closed" "$1/out" && grep -q "3 games on this PC" "$2/local-coop.log"' _ "$tmp" "$KIT/data/logs"
start 2 FAKE_DIE=profile
check 'game 1 dies at its start: code 1, no other game started, its log named' bash -c '[ "$(cat "$1/code")" = 1 ] && [ ! -e "$2/profileB.args" ] &&
    grep -q "no other game was started" "$1/out" && grep -q "game-output-player1.log" "$1/out"' _ "$tmp" "$FAKE_DIR"
printf 'local_fps = 30\n' >"$KIT/data/coop-options.ini"
start 2 KIT_LOCAL_SCREEN= FAKE_DIE=profileB LICHII_COOP_COLOR=1,2,3
check 'local_fps 30: game 1 HOS_FPS_MAX=30, game 2 frame_rate_cap=-1; its colour to game 1 only; no screen: no shape' bash -c '
    grep -qx HOS_FPS_MAX=30 "$1/profile.env" && grep -qx -- "system/graphics:frame_rate_cap=-1" "$1/profileB.args" &&
    grep -qx LICHII_COOP_COLOR=1,2,3 "$1/profile.env" && ! grep -q LICHII_COOP_COLOR "$1/profileB.env" &&
    ! grep -q HOS_ASPECT "$1/profile.env" && ! grep -q output_res "$1/profile.args"' _ "$FAKE_DIR"
check 'a game 2 that closes at once: its code and log said, game 1 plays on (code 0)' bash -c '[ "$(cat "$1/code")" = 0 ] &&
    grep -q "game 2 closed (code 3). Its log: .*game-output-player2.log" "$1/out"' _ "$tmp"

# (design-local-coop-music-0144 P2: coop-options.ini local_music = all: every game plays the music; unknown: one)
printf 'local_music = all\n' >"$KIT/data/coop-options.ini"
start 2
check 'local_music all: no LICHII_COOP_MUSIC in games 1-2 (every game its music), game 2 still no voice' bash -c '
    [ -f "$1/profileB.env" ] && ! grep -q LICHII_COOP_MUSIC "$1/profile.env" && ! grep -q LICHII_COOP_MUSIC "$1/profileB.env" &&
    grep -qx LICHII_COOP_VOICE=off "$1/profileB.env"' _ "$FAKE_DIR"
printf 'local_music = loud\n' >"$KIT/data/coop-options.ini"
start 2
check 'local_music unknown is one: game 2 LICHII_COOP_MUSIC=off, game 1 none' bash -c '
    ! grep -q LICHII_COOP_MUSIC "$1/profile.env" && grep -qx LICHII_COOP_MUSIC=off "$1/profileB.env"' _ "$FAKE_DIR"
printf 'local_music = one\n' >"$KIT/data/coop-options.ini"
start 2
check 'local_music one: game 2 LICHII_COOP_MUSIC=off, game 1 none' bash -c '
    ! grep -q LICHII_COOP_MUSIC "$1/profile.env" && grep -qx LICHII_COOP_MUSIC=off "$1/profileB.env"' _ "$FAKE_DIR"
rm -f "$KIT/data/coop-options.ini"

start 2 FAKE_EXIT=profile:2
check 'game 1 ends with its own code 2: code 2, game 2 had started, the session end said' bash -c '[ "$(cat "$1/code")" = 2 ] &&
    grep -q "game 1 closed (code 2): the session ended" "$1/out" && [ -e "$2/profileB.args" ]' _ "$tmp" "$FAKE_DIR"
check 'game 1 code 2: LOCAL_COOP_SOLO stays empty (start.sh opens no extra solo game)' lc '
    export FAKE_EXIT=profile:2; LOCAL_COOP_SOLO=x; c=0; local_coop_start 2 >/dev/null 2>&1 || c=$?; ((c == 2)) && [[ -z $LOCAL_COOP_SOLO ]]'
check 'no python3: LOCAL_COOP_SOLO=1, no game started, the reason said' lc '
    command() { [[ ${2-} == python3 ]] && return 1; builtin command "$@"; }
    rm -f "$FAKE_DIR"/*; local_coop_start 2 >"$FAKE_DIR/out" 2>&1 || true; grep -q "needs Python 3" "$FAKE_DIR/out" &&
    [[ $LOCAL_COOP_SOLO == 1 ]] && [[ ! -e $FAKE_DIR/profile.args ]]'
# --- phase 2: layouts and monitors (a fake monitor list: KIT_LOCAL_MONITORS; no X, so no placer runs) -------------------
two='[{"name":"DP-1","x":0,"y":0,"w":1920,"h":1080,"primary":true,"work":[0,0,1920,1040]},{"name":"HDMI-1","x":1920,"y":0,"w":2560,"h":1440}]'
one='[{"name":"eDP-1","x":0,"y":0,"w":1920,"h":1080,"primary":true,"work":[0,0,1920,1040]}]'
printf 'local_layout = monitors\n' >"$KIT/data/coop-options.ini"
start 2 KIT_LOCAL_MONITORS="$two"
check 'monitors, 2 monitors: each game placed (SDL_VIDEODRIVER=x11), full screen picture of its monitor, the plan said and logged' bash -c '
    [ "$(cat "$2/code")" = 0 ] && grep -qx SDL_VIDEODRIVER=x11 "$1/profile.env" && grep -qx SDL_VIDEODRIVER=x11 "$1/profileB.env" &&
    grep -qx HOS_ASPECT=1920:1080 "$1/profile.env" && grep -qx HOS_ASPECT=2560:1440 "$1/profileB.env" &&
    grep -qx -- "system/graphics:output_res=2560x1440" "$1/profileB.args" && grep -qx HOS_WINDOW_SIZE=2544x1401 "$1/profileB.env" &&
    grep -q "player 2: monitor 2 (2560x1440, HDMI-1), full screen" "$2/out" && grep -q "Local co-op layout: monitors, 2 monitor(s)" "$3/local-coop.log" &&
    [ -f "$3/local-place-plan.json" ]' _ "$FAKE_DIR" "$tmp" "$KIT/data/logs" || cat "$tmp/out"
printf 'local_layout = quarters\n' >"$KIT/data/coop-options.ini"
start 4 KIT_LOCAL_MONITORS="$one"
check 'quarters, 1 monitor, 4 players: four quarters of the work area (less the frame), all placed' bash -c '
    for p in profile profileB profileC profileD; do grep -qx SDL_VIDEODRIVER=x11 "$1/$p.env" && grep -qx HOS_ASPECT=944:481 "$1/$p.env" || exit 1; done
    grep -q "player 4: monitor 1 (1920x1080, eDP-1), at 960,520 960x520" "$2/out"' _ "$FAKE_DIR" "$tmp"
# --- window memory (design-local-coop-remember-0143 phase 4: patch-v4 0065's window-now.txt, local_place.py's fold) ---
sq=$SQUADALA_HOME
rm -f "$sq"/profile*/squadala/window-*.txt "$sq"/profile*/squadala/run-shape.txt
printf 'local_layout = tile\n' >"$KIT/data/coop-options.ini"
start 2 KIT_LOCAL_MONITORS="$two"
check 'memory: a placed seat gets HOS_COOP_WINDOW_STATE (its profile'"'"'s window-now.txt) and run-shape.txt names its slot' bash -c '
    grep -qx "HOS_COOP_WINDOW_STATE=$3/profile/squadala/window-now.txt" "$1/profile.env" &&
    grep -qx "HOS_COOP_WINDOW_STATE=$3/profileB/squadala/window-now.txt" "$1/profileB.env" &&
    grep -qx "slot=2|tile|DP-1|960,0,960,1040|0" "$3/profileB/squadala/run-shape.txt" &&
    grep -qx "slot_rect=960,0,960,1040" "$3/profileB/squadala/run-shape.txt"' _ "$FAKE_DIR" "$tmp" "$sq" || cat "$tmp/out"
printf 'rect=2102,130,1200,700\nfull=0\nmonitor_id=sdl3:x11:Q27\nmonitor_rect=0,0,0,0\ndpi=0\narea=client\n' >"$sq/profileB/squadala/window-now.txt"
start 2 KIT_LOCAL_MONITORS="$two"
check 'memory: game 2 moved by hand comes back there (the plan says "your own place"), window-now.txt folded and removed' bash -c '
    grep -q "player 2: monitor 2 (2560x1440, HDMI-1), your own place, at 2094,99 1216x739" "$2/out" &&
    grep -qx HOS_ASPECT=1200:700 "$1/profileB.env" && [ ! -e "$3/profileB/squadala/window-now.txt" ] &&
    grep -qP "^2\\|tile\\|DP-1\\|960,0,960,1040\\|0\\t2094,99,1216,739\\t0\\t1920,0,2560,1440\\t0\\tHDMI-1\\tsdl3:x11:Q27\$" "$3/profileB/squadala/window-places.txt" &&
    grep -q "player 1: monitor 1 (1920x1080, DP-1), at 0,0 960x1040" "$2/out"' _ "$FAKE_DIR" "$tmp" "$sq" || cat "$tmp/out"
dp_only='[{"name":"DP-1","x":0,"y":0,"w":1920,"h":1080,"primary":true,"work":[0,0,1920,1040]}]'
start 2 KIT_LOCAL_MONITORS="$dp_only"
check 'memory: its monitor unplugged: the plan'"'"'s place, the reason said, the entry kept' bash -c '
    grep -q "player 2'"'"'s own window place is not used: its monitor is not connected" "$2/out" &&
    grep -q "player 2: monitor 1 (1920x1080, DP-1), at 960,0 960x1040" "$2/out" && [ -s "$3/profileB/squadala/window-places.txt" ]' _ "$FAKE_DIR" "$tmp" "$sq"
start 3
check 'memory: without X (nothing placed) no HOS_COOP_WINDOW_STATE, nothing folded' bash -c '
    ! grep -q HOS_COOP_WINDOW_STATE "$1"/profile*.env' _ "$FAKE_DIR"
rm -f "$sq"/profile*/squadala/window-*.txt "$sq"/profile*/squadala/run-shape.txt
printf 'local_layout = monitors\nlocal_monitors = DP-9, HDMI-1\nlocal_full = window\n' >"$KIT/data/coop-options.ini"
start 2 KIT_LOCAL_MONITORS="$two"
check 'a monitor unplugged since the setup: said as a Problem, player 1 on another; local_full window: a window filling it' bash -c '
    grep -q "Problem: Player 1'"'"'s monitor DP-9 (local_monitors) is not connected" "$1/out" &&
    grep -q "player 1: monitor 1 (1920x1080, DP-1), at 0,0 1920x1040" "$1/out" && grep -q "player 2: monitor 2 (2560x1440, HDMI-1), full screen" "$1/out"' _ "$tmp"
printf 'local_layout = free\n' >"$KIT/data/coop-options.ini"
start 2 KIT_LOCAL_MONITORS="$one"
check 'free: nothing placed, no shape, no SDL_VIDEODRIVER; F11 said' bash -c '
    ! grep -qE "SDL_VIDEODRIVER|HOS_ASPECT" "$1"/profile*.env && grep -q F11 "$2/out"' _ "$FAKE_DIR" "$tmp"
rm -f "$KIT/data/coop-options.ini"
start 2 KIT_LOCAL_SCREEN= WAYLAND_DISPLAY=wayland-0
check 'a Wayland session without X: one line says so (no "no xrandr" line), nothing placed, the games start' bash -c '
    [ "$(cat "$1/code")" = 0 ] && [ "$(grep -c "Wayland session without X" "$1/out")" = 1 ] && ! grep -q "no xrandr" "$1/out" &&
    ! grep -q SDL_VIDEODRIVER "$2/profileB.env"' _ "$tmp" "$FAKE_DIR"
check 'solo / Host / Join: loading local-coop.sh sets no new variable; start.sh never calls local_place.py' bash -c '
    env -i PATH="$PATH" bash -c ". \"\$1/scripts/lib.sh\" >/dev/null 2>&1; . \"\$1/scripts/local-coop.sh\"; [ -z \"\$(declare -p SDL_VIDEODRIVER LICHII_COOP_VOICE LONGSHOT_KEEP LONGSHOT_KEEP_BASE 2>/dev/null)\" ]" _ "$1" &&
    ! grep -q local_place "$1/scripts/start.sh" && [ "$(grep -cE "LOCAL_COOP_PLACE\" (plan|place) " "$1/scripts/local-coop.sh")" = 2 ]' _ "$src"
check 'python test: local_place_test.py passes (the plan math = the Windows rows)' python3 -I -B "$here/local_place_test.py"
check 'start.sh: the solo fall-back follows LOCAL_COOP_SOLO, not an exit code' bash -c '
    grep -qF "if [[ -z \$LOCAL_COOP_SOLO ]]; then" "$1" && ! grep -q "code != 2" "$1"' _ "$src/scripts/start.sh"

# --- the start files --------------------------------------------------------------------------------------------------
mkdir -p "$tmp/top"
cp "$src/start-squadala-local-coop.sh" "$tmp/top/"
printf '#!/bin/sh\necho "players=$OOT_COOP_LOCAL_PLAYERS args=$*"\n' >"$tmp/top/start-squadala.sh"
check 'start-squadala-local-coop.sh 3 --no-update: 3 players, the rest goes on' bash -c '[ "$(sh "$1/start-squadala-local-coop.sh" 3 --no-update </dev/null)" = "players=3 args=--no-update" ]' _ "$tmp/top"
check 'start-squadala-local-coop.sh without a terminal: 2 players, no question' bash -c '[ "$(sh "$1/start-squadala-local-coop.sh" </dev/null)" = "players=2 args=" ]' _ "$tmp/top"
check 'start.sh: local co-op only when asked (local_coop_wanted), Game Mode said, exported KIT_START; solo unchanged after it' bash -c '
    grep -q "if local_n=\$(local_coop_wanted); then" "$1" && grep -q "local_coop_gamescope" "$1" &&
    grep -q "export OOT_COOP_RESTART_LOOP=1" "$1" && grep -q "kit_run_game \"\$SQUADALA_PROGRAM\" play --profile \"\$SQUADALA_PROFILE\" --output user" "$1"' _ "$src/scripts/start.sh"

# --- phase 3: the setup questions (local-coop.sh --setup), the looks, the menu entry ---------------------------------
setup() {  # setup HOW [VAR=VALUE ...] < answers: bash local-coop.sh --setup; its stdout in $tmp/sout, the talk in $tmp/serr
    local how=$1; shift
    env KIT_LOCAL_ASK="$how" "$@" bash "$src/scripts/local-coop.sh" --setup >"$tmp/sout" 2>"$tmp/serr"
}
ini=$KIT/data/coop-options.ini
rm -rf "$SQUADALA_HOME/profileB" "$SQUADALA_HOME/profileC" "$SQUADALA_HOME/profileD"
mkdir -p "$SQUADALA_HOME/profile/squadala"
printf 'name = Link\n' >"$SQUADALA_HOME/profile/squadala/coop.ini"
printf '# my settings\nlocal_players = 2\nlocal_layout = side\ncolor = green\n' >"$ini"
printf 'c\n3\n5\nAda\n2\n\n\nZed O'"'"'Hara "Z"\nblue\nDesk\n' | setup term
check 'setup (terminal): players, layout by number, names (spaces and quotes kept), tunic by number and word, Save as' bash -c '
    grep -qx "OOT_COOP_LOCAL_PLAYERS=3" "$1/sout" && grep -qx "OOT_COOP_LOCAL_NAME_1=Ada" "$1/sout" && grep -qx "LICHII_COOP_COLOR=orange" "$1/sout" &&
    grep -qxF "OOT_COOP_LOCAL_NAME_3=Zed O'"'"'Hara \"Z\"" "$1/sout" && grep -qx "OOT_COOP_LOCAL_COLOR_3=blue" "$1/sout" &&
    ! grep -q "NAME_2\|COLOR_2" "$1/sout" && grep -q "Local co-op: 2 players, side by side." "$1/serr" && grep -q "\[Link\]" "$1/serr"' _ "$tmp"
check 'setup: the Windows keys saved (local_players, local_layout, local_monitors, local_share, local_fit, local_full, color, local_preset_1), comments kept' bash -c '
    grep -qx "local_players = 3" "$1" && grep -qx "local_layout = quarters" "$1" && grep -qx "local_monitors = " "$1" &&
    grep -qx "local_share = side" "$1" && grep -qx "local_fit = fill" "$1" && grep -qx "local_full = " "$1" && grep -qx "color = orange" "$1" &&
    grep -qx "local_preset_1 = Desk | players=3 | split=off | layout=quarters | monitors= | share=side | fit=fill | full=" "$1" &&
    grep -qx "# my settings" "$1" && [ "$(grep -c "^local_players" "$1")" = 1 ]' _ "$ini"
check 'setup: every key it writes is a key of the Windows kit (local-coop.ps1 Save-KitLocalSetup / presets)' bash -c '
    for k in local_players local_layout local_monitors local_share local_fit local_full color local_preset_; do
        grep -q "[\"'"'"']$k" "$2" || { echo "not in local-coop.ps1: $k"; exit 1; }
    done
    [ -z "$(sed -n "s/^\([a-z_0-9]*\) = .*/\1/p" "$1" | grep -vxE "local_(players|layout|monitors|share|fit|full|preset_[1-3])|color")" ]' _ "$ini" "$(dirname "$here")/kit/scripts/local-coop.ps1"
setup term </dev/null
check 'setup: Enter (or no answer) starts the last setup: its players, no looks changed' bash -c '
    [ "$(cat "$1/sout")" = "OOT_COOP_LOCAL_PLAYERS=3" ] && grep -q "1: saved setup '"'"'Desk'"'"'" "$1/serr"' _ "$tmp"
printf 'local_preset_2 = TV | players=2 | split=off | layout=side | monitors= | share=side | fit=16:9 | full=\nlocal_preset_3 = Bad | players=7 | layout=side\n' >>"$ini"
printf '2\nc\n4\n\n\n\n\n\n\n\n\n\n\n' | setup term
check 'setup: a saved setup chosen, then one answer changed (4 players): the rest is the saved setup' bash -c '
    grep -qx "OOT_COOP_LOCAL_PLAYERS=4" "$1/sout" && grep -qx "local_players = 4" "$2" && grep -qx "local_layout = side" "$2" &&
    grep -qx "local_fit = 16:9" "$2" && grep -q "Local co-op: 2 players, side by side." "$1/serr" && ! grep -q "saved setup '"'"'Bad" "$1/serr"' _ "$tmp" "$ini"
printf 'c\n\n2\n2\n1\n\n\n\n\n\n\n\n\n\n\nTV\n' | setup term KIT_LOCAL_MONITORS="$two"
check 'setup: own monitor each, a monitor per player by number (saved by name); Save as an old name replaces that setup' bash -c '
    grep -qx "local_monitors = HDMI-1,DP-1" "$2" && grep -q "1: DP-1 1920x1080, main" "$1/serr" && grep -q "2: HDMI-1 2560x1440" "$1/serr" &&
    grep -qx "local_preset_2 = TV | players=4 | split=off | layout=monitors | monitors=HDMI-1,DP-1 | share=side | fit=16:9 | full=" "$2" &&
    [ "$(grep -c "^local_preset_" "$2")" = 3 ]' _ "$tmp" "$ini"
printf 'c\n2\n\n$(touch pwned)\n\n%s\n\n\n' '`touch pwned2`' | (cd "$tmp" && setup term)
check 'setup: an answer is only text: a name like $(...) is kept as typed, nothing runs' bash -c '
    grep -qxF "OOT_COOP_LOCAL_NAME_1=\$(touch pwned)" "$1/sout" && grep -qxF "OOT_COOP_LOCAL_NAME_2=\`touch pwned2\`" "$1/sout" &&
    [ ! -e "$1/pwned" ] && [ ! -e "$1/pwned2" ]' _ "$tmp"
printf 'c\n2\n\nAbcdefghijklmnopq\npurple-ish\n\n\n\n' | setup term
check 'setup: a name over 16 letters and an unknown colour are kept as they were, and said' bash -c '
    ! grep -q "NAME_1\|LICHII_COOP_COLOR" "$1/sout" && grep -q "name is kept: a name is 1 to 16 letters" "$1/serr" &&
    grep -q "tunic is kept: purple-ish is not one of the colours" "$1/serr"' _ "$tmp"
setup none </dev/null
check 'setup: no terminal, no kdialog, no zenity: the saved setup as it is, nothing asked' bash -c '
    [ "$(cat "$1/sout")" = "OOT_COOP_LOCAL_PLAYERS=2" ] && [ ! -s "$1/serr" ]' _ "$tmp"
env -u KIT_LOCAL_ASK DISPLAY= WAYLAND_DISPLAY= bash "$src/scripts/local-coop.sh" --setup </dev/null >"$tmp/sout" 2>"$tmp/serr"
check 'setup: not asked for a way: no terminal and no desktop is none (the saved setup)' bash -c '[ "$(cat "$1/sout")" = "OOT_COOP_LOCAL_PLAYERS=2" ]' _ "$tmp"
# kdialog and zenity stand-ins: each call notes its arguments and answers the next line of $DLG_ANSWERS (CANCEL: exit 1)
mkdir -p "$tmp/dlg"
for t in kdialog zenity; do
    cat >"$tmp/dlg/$t" <<'EOF'
#!/usr/bin/env bash
printf '%s\n' "$*" >>"$DLG_LOG"
n=$(($(cat "$DLG_N" 2>/dev/null || echo 0) + 1)); echo "$n" >"$DLG_N"
a=$(sed -n "${n}p" "$DLG_ANSWERS")
[ "$a" = CANCEL ] && exit 1
printf '%b\n' "$a"
EOF
    chmod +x "$tmp/dlg/$t"
done
dlg() {  # dlg HOW 'answer lines': the setup by that dialog
    printf '%s\n' "$2" >"$tmp/dlg.answers"; rm -f "$tmp/dlg.n" "$tmp/dlg.log"
    setup "$1" PATH="$tmp/dlg:$PATH" DLG_ANSWERS="$tmp/dlg.answers" DLG_N="$tmp/dlg.n" DLG_LOG="$tmp/dlg.log" </dev/null
}
dlg kdialog "$(printf 'change\n3\nQuarters (one monitor)\nKay\n(keep)\nPlayer 2\nred\nJo Jo\npink\n')"
check 'setup (kdialog): menu, players, layout by its words, names and colours (the default names and (keep) change nothing)' bash -c '
    grep -qx "OOT_COOP_LOCAL_PLAYERS=3" "$1/sout" && grep -qx "OOT_COOP_LOCAL_NAME_1=Kay" "$1/sout" && ! grep -q "LICHII_COOP_COLOR" "$1/sout" &&
    ! grep -q "NAME_2" "$1/sout" && grep -qx "OOT_COOP_LOCAL_COLOR_2=red" "$1/sout" && grep -qx "OOT_COOP_LOCAL_NAME_3=Jo Jo" "$1/sout" &&
    grep -qx "local_layout = quarters" "$2" && grep -q -- "--menu Squadala local co-op start Start: 2 players, own monitor each change" "$1/dlg.log"' _ "$tmp" "$ini"
dlg kdialog CANCEL
check 'setup (kdialog): the menu closed: one game, nothing saved' bash -c '[ "$(cat "$1/sout")" = "OOT_COOP_LOCAL_PLAYERS=1" ] && grep -qx "local_players = 3" "$2"' _ "$tmp" "$ini"
dlg zenity "$(printf 'TV\t\t\tZoe\t\t\tgreen\t\t\t\t\t')"
check 'setup (zenity): one form; a saved setup picked, empty fields keep it, one name and colour changed' bash -c '
    grep -qx "OOT_COOP_LOCAL_PLAYERS=4" "$1/sout" && grep -qx "OOT_COOP_LOCAL_NAME_1=Zoe" "$1/sout" && grep -qx "OOT_COOP_LOCAL_COLOR_2=green" "$1/sout" &&
    grep -qx "local_layout = monitors" "$2" && grep -q -- "--add-combo=Saved setup --combo-values=Desk|TV" "$1/dlg.log"' _ "$tmp" "$ini"
dlg zenity CANCEL
check 'setup (zenity): the form closed: one game' bash -c '[ "$(cat "$1/sout")" = "OOT_COOP_LOCAL_PLAYERS=1" ]' _ "$tmp"
check 'monitors: local_place.py lists the monitors in the plan order (1 = leftmost); none without X' bash -c '
    [ "$(KIT_LOCAL_MONITORS="$2" python3 -I -B "$1/scripts/local_place.py" monitors | head -n 1)" = "$(printf "mon\t1\tDP-1\t1920x1080\t1")" ] &&
    ! env -u KIT_LOCAL_MONITORS DISPLAY= python3 -I -B "$1/scripts/local_place.py" monitors' _ "$src" "$two"
check 'looks: players 2-4 get the setup name and tunic in their own files (coop.ini name, coop-player.ini color)' lc '
    OOT_COOP_LOCAL_NAME_2="Bo Peep" OOT_COOP_LOCAL_COLOR_2=cyan local_coop_player_files "$SQUADALA_HOME/profileB" 2 27561 pw &&
    grep -qx "name = Bo Peep" "$SQUADALA_HOME/profileB/squadala/coop.ini" && grep -qx "color = cyan" "$SQUADALA_HOME/profileB/squadala/coop-player.ini" &&
    OOT_COOP_LOCAL_COLOR_2=nope local_coop_player_files "$SQUADALA_HOME/profileB" 2 27561 pw &&
    grep -qx "name = Bo Peep" "$SQUADALA_HOME/profileB/squadala/coop.ini" && grep -qx "color = cyan" "$SQUADALA_HOME/profileB/squadala/coop-player.ini"'
start 2 OOT_COOP_LOCAL_NAME_1='Ann Lee'
check 'looks: player 1 name from the setup goes into game 1 coop.ini' bash -c '
    grep -qx "name = Ann Lee" "$1/profile/squadala/coop.ini" && [ "$(cat "$2/code")" = 0 ]' _ "$SQUADALA_HOME" "$tmp"
# start-squadala-local-coop.sh with a setup that answers: only its known keys are taken, each as plain text
mkdir -p "$tmp/top3/Squadala files/scripts"
cp "$src/start-squadala-local-coop.sh" "$tmp/top3/"
cat >"$tmp/top3/Squadala files/scripts/local-coop.sh" <<'EOF'
printf '%s\n' 'OOT_COOP_LOCAL_PLAYERS=3' 'OOT_COOP_LOCAL_NAME_2=Al $(touch pwned3) "x"' 'OOT_COOP_LOCAL_COLOR_2=red' 'PATH=/nowhere' 'LICHII_COOP_COLOR=blue' 'OOT_COOP_LOCAL_COLOR_1=x'
EOF
printf '#!/bin/sh\necho "players=$OOT_COOP_LOCAL_PLAYERS name2=$OOT_COOP_LOCAL_NAME_2 color2=$OOT_COOP_LOCAL_COLOR_2 c1=$LICHII_COOP_COLOR x=${OOT_COOP_LOCAL_COLOR_1-unset} path=$PATH"\n' >"$tmp/top3/start-squadala.sh"
check 'start-squadala-local-coop.sh: the setup answers taken as text (known keys only, nothing run)' bash -c '
    out=$(cd "$1" && sh "$1/start-squadala-local-coop.sh" </dev/null) &&
    [ "$out" = "players=3 name2=Al \$(touch pwned3) \"x\" color2=red c1=blue x=unset path=$PATH" ] && [ ! -e "$1/pwned3" ]' _ "$tmp/top3"
check 'start-squadala-local-coop.sh 2: no setup asked' bash -c '[ "$(sh "$1/start-squadala-local-coop.sh" 2 </dev/null)" = "players=2 name2= color2= c1= x=unset path=$PATH" ]' _ "$tmp/top3"
mkdir -p "$tmp/top4" "$tmp/xdg"
: >"$tmp/top4/start-squadala.sh"; : >"$tmp/top4/start-squadala-local-coop.sh"
check 'menu: a second entry "Squadala Local Co-op" starts start-squadala-local-coop.sh (written once)' bash -c '
    eval "$(sed -n "/^kit_menu_entry() {/,/^}/p" "$1/scripts/start.sh")"
    say() { :; }
    KIT_TOP=$2 XDG_DATA_HOME=$3 kit_menu_entry /none
    e=$3/applications/oot-coop-local.desktop
    grep -qx "Name=Squadala Local Co-op" "$e" && grep -qxF "Exec=sh \"$2/start-squadala-local-coop.sh\"" "$e" &&
    grep -qx "Terminal=false" "$e" && grep -qx "Name=Squadala" "$3/applications/oot-coop.desktop" &&
    touch -d "2000-01-01" "$e" && KIT_TOP=$2 XDG_DATA_HOME=$3 kit_menu_entry /none && [ "$(stat -c %Y "$e")" = "$(date -d 2000-01-01 +%s)" ]' _ "$src" "$tmp/top4" "$tmp/xdg"

# --- phase 4: the game's Start the games / Start missing games (local-coop.sh --add) ---------------------------------
rm -f "$KIT/data/coop-options.ini"
settle() {  # the games an earlier add left running (it never waits for them) are closed; SEAT_PID's stays
    local q
    for q in $(pgrep -f -- "$FAKE_GAME" 2>/dev/null); do [[ $q == "${SEAT_PID-}" ]] || kill "$q" 2>/dev/null; done
    sleep 0.3
}
add() {  # add [VAR=VALUE ...] -- ARGS...: bash local-coop.sh --add ARGS (as game 1's module runs it), the answer in $tmp/res
    settle
    rm -f "$FAKE_DIR"/* "$tmp/res"
    local -a vars=()
    while (($#)) && [[ $1 != -- ]]; do vars+=("$1"); shift; done
    shift
    env FAKE_RES="$tmp/res" ${vars[@]+"${vars[@]}"} bash "$src/scripts/local-coop.sh" --add --exe "$tmp/game/longshot-game" --port 27570 --password 'pw"x'"'"'y' \
        --host-pid $$ --result "$tmp/res" "$@" </dev/null >"$tmp/addout" 2>&1
    echo $? >"$tmp/addcode"
}
seat() {  # seat PROFILE SECONDS: a running game of that profile (as its builder's game: LONGSHOT_PROFILE, a longshot exe)
    LONGSHOT_PROFILE=$1 "$FAKE_GAME" -c 'sleep "$1"; exit 0' longshot-game "$2" &   # (exit 0: bash stays, no exec of sleep)
    SEAT_PID=$!
}
add -- --players 2 --restart
check 'add: game 1 started alone, Start the games (2): game 2 started into its session; game 1 left (notrefit=1); code 0' bash -c '
    [ "$(cat "$1/addcode")" = 0 ] && [ -e "$2/profileB.args" ] && [ ! -e "$2/profile.args" ] &&
    grep -qx "started=2" "$1/res" && grep -qx "running=" "$1/res" && grep -qx "failed=" "$1/res" && grep -qx "notrefit=1" "$1/res" &&
    grep -qx "restart=" "$1/res" && grep -qx "port = 27570" "$3/profileB/squadala/coop.ini" && grep -qxF "password = pw\"x'"'"'y" "$3/profileB/squadala/coop.ini" &&
    ! grep -q "OOT_COOP_LOCAL_HOST" "$2/profileB.env" && grep -q "local-coop.sh --add" "$4/local-coop-start.log"' _ "$tmp" "$FAKE_DIR" "$SQUADALA_HOME" "$KIT/data/logs"
SEAT_PID=; settle
seat "$SQUADALA_HOME/profileB" 30
add -- --players 4
kill "$SEAT_PID" 2>/dev/null
SEAT_PID=
check 'add: Start missing games (game 2 runs, 3 crashed): only 3 and 4 started, 2 left running; instances.txt lists 2-4' bash -c '
    [ ! -e "$2/profileB.args" ] && [ -e "$2/profileC.args" ] && [ -e "$2/profileD.args" ] &&
    grep -qx "started=3,4" "$1/res" && grep -qx "running=2" "$1/res" && grep -qx "notrefit=" "$1/res" &&
    [ "$(grep -c . "$3/longshot-4.0.0/squadala/local-players/instances.txt")" = 3 ]' _ "$tmp" "$FAKE_DIR" "$SQUADALA_HOME"
SEAT_PID=; settle
seat "$SQUADALA_HOME/profileC/" 30
add -- --players 2
kill "$SEAT_PID" 2>/dev/null
SEAT_PID=
check 'add: 2 asked while 3 runs (its profile with a slash): game 2 started, the running 3 not counted as asked, listed in instances.txt' bash -c '
    grep -qx "started=2" "$1/res" && grep -qx "running=" "$1/res" && [ ! -e "$2/profileC.args" ] &&
    grep -qx "3=$3/profileC" "$3/longshot-4.0.0/squadala/local-players/instances.txt"' _ "$tmp" "$FAKE_DIR" "$SQUADALA_HOME"
add SDL_VIDEODRIVER=x11 LICHII_COOP_VOICE=on LONGSHOT_SET='system/graphics:output_res=1x1,a/b:x=1' HOS_WINDOW_TITLE='Squadala! v9 - player 1' \
    LONGSHOT_PROFILE="$SQUADALA_HOME/profile" KIT_LOCAL_SCREEN='1920 1080' -- --players 2
check 'add: none of game 1 seat values go on (its output_res, title, voice, video driver); game 2 its own' bash -c '
    grep -qx "HOS_WINDOW_TITLE=Squadala! v9 - player 2" "$1/profileB.env" && grep -qx "LICHII_COOP_VOICE=off" "$1/profileB.env" &&
    ! grep -q SDL_VIDEODRIVER "$1/profileB.env" && ! grep -qx -- "system/graphics:output_res=1x1" "$1/profileB.args" &&
    grep -qx -- "a/b:x=1" "$1/profileB.args" && grep -qx "HOS_ASPECT=960:1000" "$1/profileB.env"' _ "$FAKE_DIR"
printf 'local_layout = quarters\n' >"$KIT/data/coop-options.ini"
add KIT_LOCAL_MONITORS="$one" -- --players 2
rm -f "$KIT/data/coop-options.ini"
check 'add: phase 2 placement for the new seat (quarters, placed with SDL_VIDEODRIVER=x11)' bash -c '
    grep -qx SDL_VIDEODRIVER=x11 "$1/profileB.env" && grep -qx HOS_ASPECT=944:481 "$1/profileB.env" && grep -qx "started=2" "$2/res"' _ "$FAKE_DIR" "$tmp"
add FAKE_DIE=profileB KIT_LOCAL_WAIT=3 -- --players 2
check 'add: a game 2 that closes at its start: failed=2, its log named in problem=' bash -c '
    grep -qx "started=" "$1/res" && grep -qx "failed=2" "$1/res" && grep -q "^problem=Game 2 closed at its start. Its log: .*game-output-player2.log" "$1/res"' _ "$tmp"
printf 'MemAvailable: 8388608 kB\nSwapFree: 1048576 kB\n' >"$tmp/meminfo-short"
add KIT_MEMINFO="$tmp/meminfo-short" -- --players 2
check 'add: too little free memory for the one new game: it still starts, the line is the problem line' bash -c '
    grep -qx "started=2" "$1/res" && grep -q "^problem=Not enough free memory for 1 game (about 10 GB needed, 9 GB free: RAM + swap)" "$1/res"' _ "$tmp"
mem() { KIT_MEMINFO=$1 bash -c '. "$1/scripts/lib.sh"; kit_memory_warn "$2"' _ "$src" "$2" 2>&1; }
check 'memory: enough for 1 game (MemAvailable + SwapFree), nothing said' test -z "$(printf 'MemAvailable: 9437184 kB\nSwapFree: 1048576 kB\n' >"$tmp/mi"; mem "$tmp/mi" 1)"
check 'memory: short for 4 games, one line' test "$(mem "$tmp/meminfo-short" 4)" = 'Note: Not enough free memory for 4 games (about 40 GB needed, 9 GB free: RAM + swap). The game may close: close other programs, or make the swap file larger.'
check 'memory: a restart from the game says nothing' test -z "$(SQUADALA_RESTART=1 mem "$tmp/meminfo-short" 4)"
check 'memory: no meminfo, nothing said and no error' test -z "$(mem "$tmp/none" 4)"
add XDG_CURRENT_DESKTOP=gamescope -- --players 3
check 'add: Steam Deck Game Mode: nothing started, the Desktop Mode line as the problem' bash -c '
    [ ! -e "$2/profileB.args" ] && grep -qx "failed=2,3" "$1/res" && grep -q "^problem=Local co-op on one Steam Deck needs Desktop Mode" "$1/res"' _ "$tmp" "$FAKE_DIR"
add -- --players 2 --place-only
check 'add --place-only: nothing started, no answer written (Windows -PlaceOnly)' bash -c '[ ! -e "$1/res" ] && [ ! -e "$2/profileB.args" ] && [ "$(cat "$1/addcode")" = 0 ]' _ "$tmp" "$FAKE_DIR"
add -- --players 2 --port nope
check 'add: no session (a port that is not one): nothing started, said' bash -c '[ ! -e "$2/profileB.args" ] && grep -q "^problem=The game asked with no session" "$1/res"' _ "$tmp" "$FAKE_DIR"
printf '{"version_dir": "%s", "cache": "%s"}\n' "$SQUADALA_HOME/longshot-4.0.0" "$tmp/cache2" >"$SQUADALA_HOME/install.json"
mkdir -p "$KIT/scripts"
printf '{"url": "x", "platforms": {"linux-x64": {"program": "squadala-longshot"}}}\n' >"$KIT/scripts/squadala-builders.json"
add -- --players 2
settle; rm -f "$tmp/res"; rm -f "$FAKE_DIR"/*
env -u SQUADALA_PROGRAM -u SQUADALA_PROFILE -u SQUADALA_CACHE FAKE_RES="$tmp/res" LONGSHOT_PROFILE="$SQUADALA_HOME/profile" bash "$src/scripts/local-coop.sh" --add \
    --players 2 --port 27571 --password pw --result "$tmp/res" </dev/null >/dev/null 2>&1
check 'add: from the game alone (no kit variables): the program from install.json + squadala-builders.json, the cache, player 1 profile' bash -c '
    grep -qx "started=2" "$1/res" && grep -qx "LONGSHOT_CACHE=$1/cache2" "$2/profileB.env" && grep -qx -- "$3/profileB" "$2/profileB.args"' _ "$tmp" "$FAKE_DIR" "$SQUADALA_HOME"
rm -f "$SQUADALA_HOME/install.json" "$KIT/scripts/squadala-builders.json"
settle
check 'add: the running-seat rule: a longshot program with the profile in LONGSHOT_PROFILE; another program, another home: not a seat' lc '
    LONGSHOT_PROFILE=$SQUADALA_HOME/profileB bash -c "sleep 5" & a=$!
    LONGSHOT_PROFILE=/elsewhere/profileC "'"$FAKE_GAME"'" -c "sleep 5" longshot-game & b=$!
    sleep 0.3
    ! local_coop_seat_pid "$SQUADALA_HOME/profileB" && ! local_coop_seat_pid "$SQUADALA_HOME/profileC"; r=$?
    LONGSHOT_PROFILE=$SQUADALA_HOME/profileD "'"$FAKE_GAME"'" -c "sleep 5; exit 0" longshot-game & c=$!
    sleep 0.3
    [ "$(local_coop_seat_pid "$SQUADALA_HOME/profileD")" = "$c" ] || r=1
    kill $a $b $c 2>/dev/null; exit $r'

# fix-live-v420-prepare-child-0144: the game a builder started is never its shader preparation (v4.1.0: first argument
# --prepare-shaders; v4.2.0: prepare/longshot-game), which ends (exit 0) while the game goes on.
fp=$tmp/fakeproc
mkdir -p "$tmp/fakebuild/prepare"
cp "$tmp/game/longshot-game" "$tmp/fakebuild/longshot-game"; cp "$tmp/game/longshot-game" "$tmp/fakebuild/prepare/longshot-game"
fake_proc() {  # fake_proc PID PPID EXE ARG...: a /proc entry
    local pid=$1 ppid=$2 exe=$3
    shift 3
    mkdir -p "$fp/$pid"; ln -sfn "$exe" "$fp/$pid/exe"
    printf '%s (x) S %s 1 1\n' "$pid" "$ppid" >"$fp/$pid/stat"
    printf '%s\0' "$exe" "$@" >"$fp/$pid/cmdline"
}
fake_proc 500 1 "$prog"
fake_proc 501 500 "$tmp/fakebuild/prepare/longshot-game" --prepare-shaders --compile-shaders most
fake_proc 502 500 "$tmp/fakebuild/longshot-game" --prepare-shaders --compile-shaders most
check 'game pid: only the preparation runs (both forms): no game yet' lc "! KIT_LOCAL_PROC='$fp' local_coop_game_pid 500"
fake_proc 503 500 "$tmp/fakebuild/longshot-game"
check 'game pid: preparation alive + game alive: the game' lc "[ \"\$(KIT_LOCAL_PROC='$fp' local_coop_game_pid 500)\" = 503 ]"
check 'preparing: a live preparation of builder 500 (not counted in the wait)' lc "KIT_LOCAL_PROC='$fp' local_coop_preparing 500"
check 'preparing: none of another builder' lc "! KIT_LOCAL_PROC='$fp' local_coop_preparing 499"
rm -rf "$fp/501" "$fp/502"
check 'preparing: the preparation ended: no' lc "! KIT_LOCAL_PROC='$fp' local_coop_preparing 500"
check 'game pid: preparation ended + game alive: the game' lc "[ \"\$(KIT_LOCAL_PROC='$fp' local_coop_game_pid 500)\" = 503 ]"
rm -rf "$fp/503"
fake_proc 504 500 "$tmp/prepare-home/prepare.x/builds/710d/longshot-game"
check 'game pid: a home whose folder names hold prepare: the game' lc "[ \"\$(KIT_LOCAL_PROC='$fp' local_coop_game_pid 500)\" = 504 ]"
rm -rf "$fp/504"
check 'game pid: the game ended: none' lc "! KIT_LOCAL_PROC='$fp' local_coop_game_pid 500"

echo
if ((failed)); then echo "$failed FAILED"; exit 1; fi
echo 'all passed'
