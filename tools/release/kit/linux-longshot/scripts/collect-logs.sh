#!/usr/bin/env bash
# Packs what is needed to see what went wrong into coop-logs-<time>.zip beside start-squadala.sh:
# the game's longshot_log.txt files, coop.ini, the kit's logs (start, build, game output),
# VERSION.txt, coop-options.ini, the puppet pack's manifest and a short note about this PC.
# bash start-squadala.sh --logs runs it. The player attaches that zip to /bugreport on the Squadala! Discord
# (the bot takes a .zip only, so a .zip it is; a .tar.gz only when this PC has no way to write a zip).
set -u
. "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
stamp=$(date +%Y%m%d-%H%M%S)
host=$(hostname 2>/dev/null || uname -n)
out=$KIT/coop-logs-$stamp.zip  # no PC name: it is masked inside too
stage=$(mktemp -d "${TMPDIR:-/tmp}/coop-logs-XXXXXX")
# Says at once that it runs, then one line per file (issue #67: a big game log takes a while to mask).
echo 'Collecting your logs (this can take a few minutes)...'
found=0
pick() {  # pick FROM TO
    if [[ -f $1 ]]; then
        mkdir -p "$stage/$(dirname "$2")"
        echo "  $2 ($(du -h -- "$1" 2>/dev/null | cut -f1))"
        cp -p -- "$1" "$stage/$2" && found=$((found + 1))   # (-p: its time, for thin_game_logs' newest first)
    else
        echo "Missing: ${1#"$KIT"/}"
    fi
}
game_logs=0
# On Longshot 4 the game is Squadala's: its folder of the last good build, its coop.ini beside our module.
sq_game= coop_ini=$GAME/coop.ini
if [[ -f $KIT/scripts/squadala-builders.json ]]; then
    sq_game=$(squadala_game_dir) || sq_game=
    sq_version=$(squadala_install_get version_dir) && [[ -n $sq_version ]] && coop_ini=$sq_version/squadala/coop.ini
fi
# Every game folder: Squadala's, data/game, and that of a game running now (one started from elsewhere), each once. A
# player's copies in data/logs are taken below (what to do when none is found, at the end).
game_dirs=(${sq_game:+"$sq_game"} "$GAME")
for p in /proc/[0-9]*; do
    e=$(readlink "$p/exe" 2>/dev/null) || continue
    [[ ${e##*/} == longshot || ${e##*/} == longshot-game ]] && game_dirs+=("${e%/*}")
done
# The first folder with anything goes in as game/, each further one as game/other-2/, ...: the same names do not
# overwrite each other. Logs: beside the program (older games), logs/ (rc.4 on) or diagnostics/logs/ (Longshot 4).
# Also its crash records (Longshot's bug-reports/pending: crash-, unclean- and report-<UTC>.txt), our stuck records
# (bug-reports/coop-stuck) and the shaders the driver crashed on (cache/longshot_driver_faults.txt): the same as the
# Windows kit's (kit-paths.ps1 Get-KitGameCrashFiles; player report fabosteo 12-01: an earlier crash's record was not in the zip)
seen_dirs=$'\n' folders=0
for d in "${game_dirs[@]}"; do
    real=$(readlink -f "$d" 2>/dev/null) || real=$d
    [[ $seen_dirs != *$'\n'"$real"$'\n'* ]] || continue
    seen_dirs+=$real$'\n'
    to=game
    ((folders)) && to=game/other-$((folders + 1))
    before=$found
    for f in "$d"/longshot_log*.txt; do [[ -f $f ]] && pick "$f" "$to/${f##*/}" && game_logs=$((game_logs + 1)); done
    for f in "$d"/logs/longshot_log*.txt "$d"/diagnostics/logs/longshot_log*.txt; do
        [[ -f $f ]] && pick "$f" "$to/logs/${f##*/}" && game_logs=$((game_logs + 1))
    done
    for f in "$d"/diagnostics/bug-reports/pending/*-*.txt "$d"/diagnostics/bug-reports/coop-stuck/stuck-*.txt \
             "$d"/bug-reports/pending/crash-*.txt "$d"/bug-reports/pending/unclean-*.txt "$d"/bug-reports/pending/report-*.txt \
             "$d"/bug-reports/coop-stuck/stuck-*.txt "$d"/cache/longshot_driver_faults.txt; do
        [[ -f $f ]] && pick "$f" "$to/${f#"$d"/}"
    done
    if ((found > before)); then folders=$((folders + 1)); fi
done
# The kit's log folder and, across the layout change (kit-layout.sh), the other one: the top's data/logs of a clean
# kit not tidied yet, or "Squadala files/data/logs" of an old-layout kit (back from a clean one); the other's go under old/.
other_logs=$KIT/Squadala\ files/data/logs
[[ ${KIT##*/} == 'Squadala files' ]] && other_logs=$(dirname "$KIT")/data/logs
for d in "$LOGS" "$other_logs"; do
    sub=
    [[ $d == "$LOGS" ]] || { [[ -d $d ]] || continue; sub=old/; }
    for f in "$d"/longshot_log*.txt; do [[ -f $f ]] && pick "$f" "game/copied/$sub${f##*/}" && game_logs=$((game_logs + 1)); done
    # (row 433: the game's own lines when started by start-squadala.sh, with or without a terminal: Longshot writes no
    # longshot_log.txt then, its output goes to game-output.log, so that is a game log too)
    for f in "$d"/*.log; do
        [[ -f $f ]] && pick "$f" "logs/$sub${f##*/}" && [[ ${f##*/} == game-output*.log && -s $f ]] && game_logs=$((game_logs + 1))
    done
done
pick "$coop_ini" game/coop.ini
pick "$KIT/VERSION.txt" VERSION.txt
pick "$DATA/coop-options.ini" coop-options.ini
# the last failed puppet pack make's own lines (longshot-install.sh squadala_pack_fail_tail, fix-pack-make-crash-0144)
[[ -f $DATA/logs/pack-make-failed.txt ]] && pick "$DATA/logs/pack-make-failed.txt" pack-make-failed.txt
pick "$GAME/mods/contents/0400486024DEC000/coop-puppet/coop_puppet.json" game/coop_puppet.json
# OOTRR's output when a randomizer seed failed (masked below like every file)
[[ -f $GAME/mods/oot-remake-randomizer/last-build.txt ]] && pick "$GAME/mods/oot-remake-randomizer/last-build.txt" game/last-build.txt
[[ -f $GAME/tools/ootrr-setup.txt ]] && pick "$GAME/tools/ootrr-setup.txt" game/ootrr-setup.txt
# (Longshot 4: OOTRR in Squadala's home, the seeds in its profile; longshot-install.sh squadala_rando_step)
if [[ -f $KIT/scripts/squadala-builders.json ]]; then
    sq_top=$(squadala_home)
    [[ -f $sq_top/tools/ootrr-setup.txt ]] && pick "$sq_top/tools/ootrr-setup.txt" squadala/ootrr-setup.txt
    [[ -f $sq_top/profile/mods/oot-remake-randomizer/last-build.txt ]] && pick "$sq_top/profile/mods/oot-remake-randomizer/last-build.txt" squadala/last-build.txt
fi
{
    echo "pc: $host"
    echo "collected: $(date '+%Y-%m-%d %H:%M:%S %z')"
    echo "system: $(uname -srm)"
    [[ -f /etc/os-release ]] && . /etc/os-release && echo "distribution: ${PRETTY_NAME:-$NAME}"
    echo "glibc: $(getconf GNU_LIBC_VERSION 2>/dev/null)"
    echo "session: ${XDG_SESSION_TYPE:-?} ${XDG_CURRENT_DESKTOP:-} ${SteamDeck:+SteamDeck=$SteamDeck}"
    command -v lspci >/dev/null && lspci 2>/dev/null | grep -Ei 'vga|3d|display' | sed 's/^/gpu: /'
    command -v vulkaninfo >/dev/null && vulkaninfo --summary 2>/dev/null | grep -E 'deviceName|driverInfo|apiVersion' | sed 's/^[[:space:]]*/vulkan: /'
    command -v ip >/dev/null && ip -4 -o addr show 2>/dev/null | awk '$4 !~ /^169\.254\./ { print "ip: " $4 " (" $2 ")" }'
    df -h "$DATA" 2>/dev/null | tail -n1 | sed 's/^/disk: /'
    # Memory now (issue 85: a host's game crashed with the commit limit nearly used up): RAM, swap,
    # the commit charge and its limit, and the 10 programs using the most memory (resident, summed
    # by name; names only, masked below like the rest).
    awk '/^(MemTotal|MemAvailable|SwapTotal|SwapFree|CommitLimit|Committed_AS):/ { v[substr($1, 1, length($1) - 1)] = $2 / 1048576 }
         END { printf "memory now: RAM %.1f GB available of %.1f GB; swap %.1f GB free of %.1f GB; commit %.1f GB used of %.1f GB limit\n",
               v["MemAvailable"], v["MemTotal"], v["SwapFree"], v["SwapTotal"], v["Committed_AS"], v["CommitLimit"] }' /proc/meminfo 2>/dev/null
    command -v ps >/dev/null && ps -eo comm=,rss= 2>/dev/null |
        awk '{ n = NF - 1; name = $1; for (i = 2; i <= n; i++) name = name " " $i; kb[name] += $NF; c[name]++ }
             END { for (k in kb) printf "%d\t%s\t%d\n", kb[k], k, c[k] }' |
        sort -rn | head -n 10 | awk -F '\t' '{ printf "top memory: %s (%d running), %.2f GB resident\n", $2, $3, $1 / 1048576 }'
    kit_game_running && echo 'running: the game'
} >"$stage/about-this-pc.txt"
# What identifies a player is masked, as the Windows kit's log-mask.ps1 does: a set password
# (password = ..., server_password = ..., relay_key = ..., --password x) and an invite code become (removed),
# MAC addresses <mac>, each IPv4 address its kind with a number (<lan-1>, <public-1>, ...; the
# same address gets the same tag in every file), a host name as the server <host>, the user
# name (in /home/<name> and on its own) <user> and the PC name <pc>. Crash dumps stay as they are.
mask_awk='
function kind(a,   o, n, i) {
    n = split(a, o, ".")
    for (i = 1; i <= 4; i++) if (length(o[i]) > 3 || o[i] + 0 > 255) return ""
    if (a == "0.0.0.0" || a == "255.255.255.255") return ""
    o[1] += 0; o[2] += 0
    if (o[1] == 127) return "loopback"
    if (o[1] == 10 || (o[1] == 172 && o[2] >= 16 && o[2] <= 31) || (o[1] == 192 && o[2] == 168) || (o[1] == 169 && o[2] == 254)) return "lan"
    if (o[1] == 100 && o[2] >= 64 && o[2] <= 127) return "tailscale"
    if (o[1] == 25) return "hamachi"
    if (o[1] == 26) return "radmin"
    return "public"
}
function tag(k, a) {
    if (!(a in tags)) { count[k]++; tags[a] = "<" k "-" count[k] ">" }
    return tags[a]
}
function words(t, w, r,   out, before, after, lw, i) {
    if (length(w) < 3) return t
    out = ""; lw = tolower(w)
    while ((i = index(tolower(t), lw)) > 0) {
        before = substr(t, i - 1, 1); after = substr(t, i + length(w), 1)
        if ((i == 1 || before !~ /[A-Za-z0-9_]/) && after !~ /[A-Za-z0-9_]/) out = out substr(t, 1, i - 1) r
        else out = out substr(t, 1, i - 1 + length(w))
        t = substr(t, i + length(w))
    }
    return out t
}
FNR == 1 { if (outfile != "") close(outfile); outfile = FILENAME ".masked" }
{
    t = $0
    if (match(t, /^[ \t]*[A-Za-z0-9_.]*([Pp][Aa][Ss][Ss][Ww][Oo][Rr][Dd]|[Ss][Ee][Cc][Rr][Ee][Tt]|[Tt][Oo][Kk][Ee][Nn]|[Kk][Ee][Yy])[A-Za-z0-9_]*[ \t]*[=:][ \t]*[^ \t]/))
        t = substr(t, 1, RLENGTH - 1) "(removed)"
    gsub(/--?[A-Za-z0-9-]*password[A-Za-z0-9-]*[ \t=]+[^ \t-][^ \t]*/, "--password (removed)", t)
    gsub(/[Ii]nvite code:?[ \t]*[A-Z2-9][A-Z2-9-][A-Z2-9-][A-Z2-9-][A-Z2-9-][A-Z2-9-][A-Z2-9-][A-Z2-9-][A-Z2-9-][A-Z2-9-]+/, "invite code: (removed)", t)
    gsub(/[0-9A-Fa-f][0-9A-Fa-f][:-][0-9A-Fa-f][0-9A-Fa-f][:-][0-9A-Fa-f][0-9A-Fa-f][:-][0-9A-Fa-f][0-9A-Fa-f][:-][0-9A-Fa-f][0-9A-Fa-f][:-][0-9A-Fa-f][0-9A-Fa-f]/, "<mac>", t)
    out = ""
    while (match(t, /[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+/)) {
        a = substr(t, RSTART, RLENGTH)
        before = substr(t, RSTART - 1, 1); after = substr(t, RSTART + RLENGTH, 2)
        k = (RSTART > 1 && before ~ /[0-9.vV]/) || after ~ /^\.[0-9]/ ? "" : kind(a)
        out = out substr(t, 1, RSTART - 1) (k == "" ? a : tag(k, a))
        t = substr(t, RSTART + RLENGTH)
    }
    t = out t
    if (match(t, /^[ \t]*server[ \t]*=[ \t]*[A-Za-z][A-Za-z0-9_.-]*/) && t !~ /=[ \t]*localhost/) {
        p = t; sub(/=[ \t]*[A-Za-z][A-Za-z0-9_.-]*/, "= <host>", p); t = p
    }
    gsub("/home/" user "(/|$)", "/home/<user>/", t)
    if (length(user) >= 5 && user !~ /^(admin|administrator|users?|owner|player|guest|link|zelda|navi|default|public|deck)$/) t = words(t, user, "<user>")
    t = words(t, pc, "<pc>")
    print t > outfile
}'
# Player report (Discord 2026-12-09, fix-discord-u16): the game logs' copies are thinned and share one budget, as the
# Windows kit's are (log-mask.ps1 Compress-KitGameLog, collect-logs.ps1), so the zip fits a /bugreport upload. Longshot's
# renderer statistics (vk:, vi:, nvn:, vcores: lines every few seconds, most of a long log) keep their first 3 lines each
# (numbers aside) and one in 30 after; all of the last 3000 lines stay. Then the newest log first gets up to 20 MB (a run
# before it, .1 to .4, 6 MB), each at least 1 MB, all of them 48 MB: its start and its end. The files on the PC keep it all.
# fix-collect-logs-budget: each copy takes from the budget what it kept (thinned, then cut to its cap), not its whole cap.
# OOT_COOP_LOG_UNIT (tests only): the bytes of one "MB" here, so a small log can run over a small budget.
thin_game_logs() {  # thin_game_logs DIR
    local f lines left cap size head unit=1048576
    [[ ${OOT_COOP_LOG_UNIT:-} =~ ^[1-9][0-9]{0,9}$ ]] && unit=$OOT_COOP_LOG_UNIT
    local budget=$((48 * unit))
    while IFS= read -r f; do
        lines=$(wc -l < "$f")
        left=$(LC_ALL=C awk -v tail_from=$((lines - 3000)) -v keep=3 -v every=30 -v out="$f.thin" '
            NR <= tail_from && /^\[hos [^]]+\] (vk|vi|nvn|vcores): / {
                s = $0; gsub(/0x[0-9a-fA-F]+|[0-9]+(\.[0-9]+)?/, "#", s)
                if (++seen[s] > keep && seen[s] % every) { left++; next }
            }
            { print > out }
            END { close(out); print left + 0 }' "$f") || { rm -f "$f.thin"; continue; }
        {
            if ((left > 0)); then
                echo "collect-logs: $left lines of the emulator's repeated statistics (vk:, vi:, nvn:, vcores:) left out of this copy: the first 3 of each and one in 30 after, and all of the last 3000 lines. The file on the PC has them all."
            fi
            cat -- "$f.thin" 2>/dev/null
        } > "$f.new" && mv -f -- "$f.new" "$f"
        rm -f -- "$f.thin"
        case ${f##*/} in *.[0-9].txt | *.[0-9].log) cap=$((6 * unit)) ;; *) cap=$((20 * unit)) ;; esac
        ((cap > budget)) && cap=$budget
        ((cap < unit)) && cap=$unit
        size=$(wc -c < "$f")
        budget=$((budget - (size < cap ? size : cap)))
        if ((size > cap)); then
            head=$((cap / 8))
            ((head > 2097152)) && head=2097152
            LC_ALL=C awk -v total="$size" -v first="$head" -v last="$((cap - head))" '
                { n = length($0) + 1; b += n }
                b <= first { print; next }
                total - b + n <= last {
                    if (!m) { printf "collect-logs: ... %.1f MB of the middle of this log left out of this copy (the zip has its start and its end; the file on the PC has it all) ...\n", cut / 1048576; m = 1 }
                    print; next
                }
                { cut += n }' "$f" > "$f.cut" && mv -f -- "$f.cut" "$f"
        fi
    done < <(find "$1" -type f \( -name 'longshot_log*.txt' -o -name 'game-output*.log' \) -printf '%T@ %p\n' | sort -rn | cut -d' ' -f2-)
}
thin_game_logs "$stage"
echo 'Masking addresses and names in the copies, then packing them...'
find "$stage" -type f ! -path '*/crash_dumps/*' | while IFS= read -r f; do
    { awk -v user="$(id -un 2>/dev/null)" -v pc="$host" "$mask_awk" "$f" && mv -f "$f.masked" "$f"; } || rm -f "$f" "$f.masked"   # never an unmasked file in the zip
done
# A zip: python3 (the system's, else the one the first start set up), else zip, else bsdtar. None of them: a .tar.gz.
# Each zip holds the files only, named with '/' and without './' or folder entries, as the Windows kit's (log-mask.ps1
# Write-LogZip; fix-log-mask-zip: zip -r . wrote folder entries and bsdtar -C . wrote './' names).
py=$(command -v python3 || true)
[[ -n $py ]] || py=$DATA/builder/image/usr/python/bin/python3
if [[ -x $py ]]; then
    "$py" - "$out" "$stage" <<'ZIP'
import os, sys, zipfile
out, root = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    for d, dirs, files in os.walk(root):
        dirs.sort()
        for f in sorted(files):
            p = os.path.join(d, f)
            z.write(p, os.path.relpath(p, root))
ZIP
elif command -v zip >/dev/null 2>&1; then
    (cd "$stage" && zip -qrD "$out" .)
elif command -v bsdtar >/dev/null 2>&1; then
    (cd "$stage" && find . -type f | sed 's|^\./||' | bsdtar -a -cf "$out" -n -T -)
else
    out=${out%.zip}.tar.gz
    tar -czf "$out" -C "$stage" .
fi
rm -rf "$stage"
echo "Wrote $out ($((found + 1)) files, $game_logs of them game logs)."
echo 'IP addresses, MAC addresses, passwords, the invite code, your user name and PC name are masked in it.'
if ((game_logs == 0)); then
    echo
    # (as in the zip: the user name masked)
    u=$(id -un 2>/dev/null)
    {
        echo "The game's log (longshot_log.txt) is not in this file: none in $GAME or $GAME/logs, no game-output.log in $LOGS."
        echo '  Started from a terminal with an older kit? The game printed its log there only: copy that text into a file and send it.'
    if [[ -x $GAME/longshot ]]; then
        echo '  Start the game once (it writes the log when it starts), close it, then run this again (bash start-squadala.sh --logs).'
    else
        echo '  The game was not found there: it is built by the first start (bash start-squadala.sh). Its log is beside the game.'
    fi
    echo "  Found it somewhere else? Copy longshot_log.txt into $LOGS and run this again, or send it with this file."
    } | sed -e "s#/home/$u/#/home/<user>/#g"
fi
echo
echo 'To report it: on the Squadala! Discord (https://discord.gg/GwtRKAqng5) type /bugreport, say what happened'
echo 'and attach this file. Do not attach it to a public issue.'
[[ $out == *.zip ]] || echo 'The bot takes a .zip only: zip this file first (no python3, zip or bsdtar here to do it).'
echo "Send this file: $out"
