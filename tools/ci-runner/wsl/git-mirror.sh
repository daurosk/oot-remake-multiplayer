#!/bin/bash
# git-mirror.sh [seed.bundle]: the WSL runners' git mirror of this repository (CI LOCAL, bs-10), read by
# squadala-checkout.sh at every job start. Run as root (setup.sh, install-wsl.ps1). Safe to run again.
# - creates /var/cache/squadala-git/repo.git (bare, owned by the job user, which updates it per job);
# - a seed bundle (install-wsl.ps1 makes one from the PC's own clone) fills it locally: no 20-min first fetch
#   from GitHub at ~100 KB/s;
# - then fetches what is new from GitHub, unless MIRROR_FETCH=0 (setup.sh: no network step there).
# Never garbage-collected (gc.auto 0, prune never): every runner workspace borrows its objects.
# Undo: repo variable COOP_GIT_MIRROR=off (jobs use actions/checkout), then rm -rf /var/cache/squadala-git.
set -euo pipefail
U=${MIRROR_USER:-squadala-ci}
D=${MIRROR_DIR:-/var/cache/squadala-git}
M=$D/repo.git
URL=${MIRROR_URL:-https://github.com/daurosk/oot-remake-multiplayer}
seed=${1:-}
asu() { if [ "$(id -un)" = "$U" ]; then "$@"; else runuser -u "$U" -- "$@"; fi; }

install -d -o "$U" -g "$(id -gn "$U")" -m 755 "$D"
[ -f "$M/HEAD" ] || asu git init -q --bare "$M"
asu git -C "$M" config remote.origin.url "$URL"
asu git -C "$M" config --unset-all remote.origin.fetch || true
asu git -C "$M" config --add remote.origin.fetch '+refs/heads/*:refs/heads/*'
asu git -C "$M" config --add remote.origin.fetch '+refs/tags/*:refs/tags/*'
asu git -C "$M" config gc.auto 0
asu git -C "$M" config gc.pruneExpire never
asu git -C "$M" config uploadpack.allowFilter true
if [ -n "$seed" ]; then
    chown "$U" "$seed"
    # the bundle holds the PC clone's origin/* branches and the tags (install-wsl.ps1 -MirrorSeed)
    asu git -C "$M" fetch -q "$seed" '+refs/remotes/origin/*:refs/heads/*' '+refs/tags/*:refs/tags/*'
    rm -f "$seed"
    echo "git-mirror: seeded from the bundle ($(asu git -C "$M" for-each-ref refs/heads | wc -l) branches)"
fi
if [ "${MIRROR_FETCH:-1}" != 0 ]; then
    asu timeout 3600 git -C "$M" fetch -q --prune origin \
        && echo "git-mirror: up to date with GitHub" \
        || echo "git-mirror: GitHub fetch failed; jobs fall back to actions/checkout until a job's update works"
fi
echo "git-mirror: $M ($(du -sh "$M" | cut -f1))"
