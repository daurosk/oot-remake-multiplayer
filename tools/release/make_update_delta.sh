#!/usr/bin/env bash
# The changed-files update of the Linux kit (design-build-seconds-0144 3.11, row bs-13): the bash twin of
# make_update_delta.ps1, run by make_kit_linux.sh --delta-from (and tests/linux_update_delta_test.sh).
#   bash tools/release/make_update_delta.sh TOP BASE_ZIP OUT_ZIP FROM TO
# TOP: the new kit's top folder (the whole zip's one folder); BASE_ZIP: the previous release's whole zip (FROM);
# OUT_ZIP: Squadala-<TO>-linux-from-<FROM>.zip, written with its <name>.sha256 beside it. The zip holds FILES.sha256
# ("# from FROM to TO", then "<sha256>  <path>" for every file of the whole kit, TOP-relative) and TOP's folder with every
# directory and only the files that are new, changed, or named coop-options.ini (the player's copy always differs; the
# updater merges it). scripts/update.sh of a FROM kit takes it; anything else takes the whole zip.
set -euo pipefail
(($# == 5)) || { echo 'use: make_update_delta.sh TOP BASE_ZIP OUT_ZIP FROM TO' >&2; exit 2; }
top=$(cd "$1" && pwd) base=$2 out=$3 from=$4 to=$5
name=${top##*/}
dt=$(mktemp -d)
trap 'rm -rf "$dt"' EXIT
if command -v unzip >/dev/null 2>&1; then unzip -q "$base" -d "$dt/base"; else python3 -I -m zipfile -e "$base" "$dt/base"; fi
btop=$(find "$dt/base" -mindepth 1 -maxdepth 1 -type d | head -n1)
[[ -n $btop ]] || { echo "$base holds no kit folder" >&2; exit 1; }
(cd "$top" && find . -type d) | while IFS= read -r d; do mkdir -p "$dt/stage/$name/$d"; done
echo "# from $from to $to" >"$dt/stage/FILES.sha256"
n=0 all=0
while IFS= read -r rel; do
    rel=${rel#./}
    h=$(sha256sum "$top/$rel" | cut -d' ' -f1)
    printf '%s  %s\n' "$h" "$rel" >>"$dt/stage/FILES.sha256"
    all=$((all + 1))
    if [[ ${rel##*/} != coop-options.ini && -f $btop/$rel ]] && [[ $(sha256sum "$btop/$rel" | cut -d' ' -f1) == "$h" ]]; then continue; fi
    cp -p -- "$top/$rel" "$dt/stage/$name/$rel"
    n=$((n + 1))
done < <(cd "$top" && find . -type f | LC_ALL=C sort)
mkdir -p "$(dirname "$out")"
out=$(cd "$(dirname "$out")" && pwd)/${out##*/}
rm -f "$out" "${out%.zip}.sha256"
if command -v zip >/dev/null 2>&1; then
    (cd "$dt/stage" && zip -q -r -X "$out" FILES.sha256 "$name")
else
    (cd "$dt/stage" && python3 -I -c 'import os, sys, zipfile
z = zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED)
z.write("FILES.sha256")
for d, ds, fs in os.walk(sys.argv[2]):
    z.write(d)
    for f in fs:
        z.write(os.path.join(d, f))
z.close()' "$out" "$name")
fi
printf '%s  %s\n' "$(sha256sum "$out" | cut -d' ' -f1)" "${out##*/}" >"${out%.zip}.sha256"
echo "Changed files from $from: $n of $all files, zip $out ($(du -h "$out" | cut -f1)) and ${out%.zip}.sha256"
