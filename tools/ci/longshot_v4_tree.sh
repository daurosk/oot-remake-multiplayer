#!/usr/bin/env bash
# longshot_v4_tree.sh <dest>: Longshot 4's source at hookshot/PIN-v4's commit with every hookshot/patches-v4/*.patch
# applied (git apply --index, in name order), the one way CI makes the patched v4 tree (design-v3-to-v4-test-move-0145
# P1-A): longshot-crates' cargo tests and linux-longshot's v4 source tests run on it. A <dest> this script already made
# for the same commit and the same patches (an Actions cache hit) is kept as it is; any other <dest> is made again.
# Last line: "v4 tree: <commit 12> + <n> patches".
set -eu
[ $# -eq 1 ] || { echo "usage: longshot_v4_tree.sh <dest>" >&2; exit 2; }
dest=$1
repo=$(cd "$(dirname "$0")/../.." && pwd)
commit=$(sed -n 's/^commit=//p' "$repo/hookshot/PIN-v4" | tr -d '\r')
url=$(sed -n 's/^repo=//p' "$repo/hookshot/PIN-v4" | tr -d '\r')
[ -n "$commit" ] && [ -n "$url" ] || { echo "longshot_v4_tree: hookshot/PIN-v4 has no commit= or repo=" >&2; exit 2; }
n=$(ls "$repo"/hookshot/patches-v4/*.patch | wc -l)
stamp="$commit $(cat "$repo"/hookshot/patches-v4/*.patch | sha256sum | cut -d' ' -f1)"
if [ -f "$dest/.git/longshot_v4_tree" ] && [ "$(cat "$dest/.git/longshot_v4_tree")" = "$stamp" ]; then
  echo "v4 tree: kept (same commit and patches)"
else
  rm -rf "$dest"
  mkdir -p "$dest"
  git init -q "$dest"
  cd "$dest"
  git remote add origin "${url%.git}.git"
  git fetch -q --filter=blob:none origin "$commit" || git fetch -q --filter=blob:none origin
  git checkout -q "$commit"
  for p in "$repo"/hookshot/patches-v4/*.patch; do
    echo "apply $(basename "$p")"
    git apply --index --whitespace=nowarn "$p"
  done
  echo "$stamp" > .git/longshot_v4_tree
fi
echo "v4 tree: ${commit:0:12} + $n patches"
