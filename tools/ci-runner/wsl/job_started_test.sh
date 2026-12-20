#!/bin/bash
# Tests for hooks/job-started.sh's memory guard (fix-ci-runner-hook-wait-0144). Runs a copy of the hook with its
# constant paths pointed at temp files (the hook itself has no switches) and MAX_WAIT_S=0, so a wait is reported at
# once as a refusal with its reason. Needs bash, awk, sed, date (Git Bash on the windows job, or any Linux).
set -u
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
sed -e "s#^STATUS=.*#STATUS=$tmp/status#" -e "s#^MEMINFO=.*#MEMINFO=$tmp/meminfo#" -e "s#^LEGACY=.*#LEGACY=$tmp/legacy#" \
    -e 's#^MAX_WAIT_S=.*#MAX_WAIT_S=0#' -e 's#^POLL_S=.*#POLL_S=0#' "$here/hooks/job-started.sh" > "$tmp/hook.sh"
for v in STATUS MEMINFO LEGACY MAX_WAIT_S POLL_S; do grep -q "^$v=" "$tmp/hook.sh" || { echo "FAIL: hook has no $v= line"; exit 1; }; done
export GITHUB_EVENT_NAME=push GITHUB_REPOSITORY=daurosk/oot-remake-multiplayer GITHUB_ACTOR=daurosk GITHUB_TRIGGERING_ACTOR=daurosk GITHUB_REF=refs/heads/dev
fails=0
# case <name> <expect exit> <expect text> <commit GB> <disk GB> <busy> <MemFree GB|none> [legacy] [age s]
case_() {
    local name=$1 want=$2 text=$3 commit=$4 disk=$5 busy=$6 vmfree=$7 legacy=${8:-0} age=${9:-0}
    echo "$(( $(date +%s) - age )) $commit $disk $busy" > "$tmp/status"
    [ "$commit" = gone ] && rm -f "$tmp/status"   # status-feed.ps1 never ran
    if [ "$vmfree" = none ]; then rm -f "$tmp/meminfo"
    else printf 'MemTotal:       49328172 kB\nMemFree:        %s kB\n' "$(( vmfree * 1048576 ))" > "$tmp/meminfo"; fi
    if [ "$legacy" = 1 ]; then : > "$tmp/legacy"; else rm -f "$tmp/legacy"; fi
    out=$(bash "$tmp/hook.sh" 2>&1); rc=$?
    if [ "$rc" = "$want" ] && [[ "$out" == *"$text"* ]]; then echo "PASS $name"
    else echo "FAIL $name: exit $rc (want $want), output: $out"; fails=$(( fails + 1 )); fi
}
case_ "M21: 60 GB free commit, idle VM (42 GB MemFree) -> runs" 0 "allowed" 60 228 0 42
case_ "VM already full (1 GB MemFree), 12 GB free commit -> runs" 0 "allowed" 12 228 0 1
case_ "exactly the reserve -> runs" 0 "allowed" 52 228 0 42
case_ "one GB under the reserve -> waits" 1 "reserve" 51 228 0 42
case_ "45 GB free commit, VM could grow 40 GB -> waits" 1 "reserve" 45 228 0 40
case_ "no meminfo counts the whole VM (48 GB) -> waits" 1 "reserve" 57 228 0 none
case_ "no meminfo, enough commit -> runs" 0 "allowed" 58 228 0 none
case_ "lane game running -> waits" 1 "test-lane game" 150 228 1 1
case_ "disk guard unchanged" 1 "disk guard" 150 59 0 1
case_ "no status file -> waits" 1 "no status file" gone 228 0 42
case_ "unreadable commit value -> waits" 1 "bad status line" "?" 228 0 42
case_ "stale status -> waits" 1 "old" 150 228 0 1 0 500
case_ "undo switch: old rule waits at 60 GB" 1 "old rule" 60 228 0 1 1
case_ "undo switch: old rule runs at 75 GB" 0 "allowed" 75 228 0 1 1
GITHUB_REF=refs/heads/feature case_ "trust check unchanged" 1 "REFUSED, this runner only takes" 150 228 0 1
if [ "$fails" != 0 ]; then echo "$fails FAILED"; exit 1; fi
echo "all passed"
