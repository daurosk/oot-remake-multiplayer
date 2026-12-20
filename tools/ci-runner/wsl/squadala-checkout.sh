#!/bin/bash
# squadala-checkout <sha|branch|tag>: check the job's commit out into $GITHUB_WORKSPACE from the WSL runners' git
# mirror (git-mirror.sh) instead of GitHub (CI LOCAL, bs-10: a full fetch from GitHub runs at ~100 KB/s here and took
# 7-12 min per job, or died after 10 min with curl 92). Installed by setup.sh as /opt/squadala-ci/bin/squadala-checkout.
# The workspace borrows the mirror's objects (alternates), so it copies nothing: full history, branches as
# origin/*, tags, as actions/checkout with fetch-depth 0 gives. Any non-zero exit: the workflow's next step is
# actions/checkout from GitHub (the fallback; repo variable COOP_GIT_MIRROR=off skips this script altogether).
# Exit 3: no mirror. Run as the job user (squadala-ci owns the mirror).
set -euo pipefail
want=${1:?usage: squadala-checkout <sha|branch|tag>}
M=${SQUADALA_GIT_MIRROR:-/var/cache/squadala-git/repo.git}
WS=${GITHUB_WORKSPACE:?GITHUB_WORKSPACE not set}
url="${GITHUB_SERVER_URL:-https://github.com}/${GITHUB_REPOSITORY:?GITHUB_REPOSITORY not set}"
t0=$SECONDS
if [ ! -f "$M/HEAD" ] || [ -z "$(git -C "$M" for-each-ref --count=1 refs/heads)" ]; then
    echo "squadala-checkout: no git mirror at $M (tools/ci-runner/wsl/git-mirror.sh); falling back to GitHub"
    exit 3
fi
case "$WS" in /|"") echo "squadala-checkout: bad workspace '$WS'"; exit 1 ;; esac

# 1. Bring the mirror up to date: one runner at a time (flock), a small fetch (only what is new since the last job).
#    Slow-link guard: a fetch under 1 KB/s for 60 s stops; 3 tries.
update() {
    local i
    for i in 1 2 3; do
        if timeout 600 git -c http.lowSpeedLimit=1000 -c http.lowSpeedTime=60 -C "$M" fetch -q --prune origin; then
            return 0
        fi
        echo "squadala-checkout: mirror fetch try $i failed"; sleep $((i * ${SQUADALA_CHECKOUT_BACKOFF:-10}))
    done
    return 1
}
fetch_sha() {  # a commit no branch or tag holds yet (or any more): fetch it by id into the mirror (FETCH_HEAD)
    timeout 600 git -c http.lowSpeedLimit=1000 -c http.lowSpeedTime=60 -C "$M" fetch -q origin "$1"
}
is_sha() { [[ "$1" =~ ^[0-9a-f]{40}$ ]]; }
(
    if command -v flock >/dev/null 2>&1; then
        exec 9>"$M/squadala-checkout.lock"
        flock -w 900 9 || { echo "squadala-checkout: mirror lock wait over 900 s"; exit 1; }
    fi
    # GitHub out of reach: a commit the mirror already holds still checks out (branch refs may be a little old)
    # a branch or tag name must not: the mirror's ref could be an older commit, so that falls back to GitHub
    if ! update; then
        is_sha "$want" || { echo "squadala-checkout: mirror fetch failed; '$want' could be stale in the mirror"; exit 1; }
        echo "squadala-checkout: mirror fetch from GitHub failed 3 times; using the mirror as it is"
    fi
    if ! git -C "$M" rev-parse -q --verify "$want^{commit}" >/dev/null; then
        is_sha "$want" && fetch_sha "$want" || true
    fi
) || exit 1
sha=$(git -C "$M" rev-parse -q --verify "$want^{commit}" || true)
[ -n "$sha" ] || { echo "squadala-checkout: $want is not in the mirror"; exit 1; }
t1=$SECONDS

# 2. The workspace: a repository whose objects are the mirror's. Anything else in it (an earlier actions/checkout
#    clone, a stray file) is removed first, as actions/checkout's clean does.
cd "$WS"
# (a fallback actions/checkout with depth 1 in this workspace leaves it shallow: history would stay cut off)
if [ -f .git/shallow ] || ! grep -qxF "$M/objects" .git/objects/info/alternates 2>/dev/null; then
    find . -mindepth 1 -maxdepth 1 -exec rm -rf -- {} +
    git init -q .
    echo "$M/objects" > .git/objects/info/alternates
fi
git config --local gc.auto 0
git remote remove origin 2>/dev/null || true
git remote add origin "$url"
# refs from the mirror, as GitHub's would be: branches under origin/, tags as tags (local copy: nothing to download)
git fetch -q --prune --no-tags "$M" '+refs/heads/*:refs/remotes/origin/*' '+refs/tags/*:refs/tags/*'
git checkout -q --force --detach "$sha"
git clean -ffdxq
[ "$(git rev-parse HEAD)" = "$sha" ] && { ! is_sha "$want" || [ "$sha" = "$want" ]; } \
    || { echo "squadala-checkout: HEAD is not $want"; exit 1; }
echo "squadala-checkout: $sha from the mirror (update $((t1 - t0)) s, checkout $((SECONDS - t1)) s)"
