#!/usr/bin/env bash
# tools/rando/real_ootrr_test.sh <coop_tests program, or the build folder>: the real OOTRR round trip through the module's RunProgram on
# Linux (design-rando-settings-menu-0143 F8, phase 1). Downloads the pinned OOTRR (tools/release/kit/hookshot/OOTRR.txt:
# url, linux file, its SHA-256), unpacks it into a temp folder and runs coop_tests' case "rando tool: the real OOTRR
# through RunProgram" with COOP_REAL_OOTRR naming it. Fails on any download, checksum or test failure, and when the case
# did not run. Never skipped. Windows: real_ootrr_test.ps1.
set -euo pipefail
exe="${1:?usage: real_ootrr_test.sh <coop_tests or the build folder>}"
if [ -d "$exe" ]; then exe="$(find "$exe" -type f -name coop_tests -perm -u+x | head -1)"; fi
[ -n "$exe" ] && [ -x "$exe" ] || { echo "real_ootrr_test: FAIL: no coop_tests program"; exit 1; }
here="$(cd "$(dirname "$0")" && pwd)"
pin="$here/../release/kit/hookshot/OOTRR.txt"
val() { grep -E "^$1=" "$pin" | head -1 | cut -d= -f2- | tr -d '\r'; }
url="$(val url)"; name="$(val linux)"; want="$(val linux_sha256)"
[ -n "$url" ] && [ -n "$name" ] && [ -n "$want" ] || { echo "real_ootrr_test: FAIL: OOTRR.txt has no url / linux / linux_sha256"; exit 1; }
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
curl -fsSL --retry 3 -o "$tmp/$name" "$url/$name" || { echo "real_ootrr_test: FAIL: download of $url/$name failed"; exit 1; }
got="$(sha256sum "$tmp/$name" | cut -d' ' -f1)"
[ "$got" = "$want" ] || { echo "real_ootrr_test: FAIL: $name SHA-256 $got, OOTRR.txt pins $want"; exit 1; }
mkdir -p "$tmp/x"
tar -xzf "$tmp/$name" -C "$tmp/x"
ootrr="$(find "$tmp/x" -type f -name ootrr | head -1)"
[ -n "$ootrr" ] || { echo "real_ootrr_test: FAIL: $name has no ootrr"; exit 1; }
chmod +x "$ootrr"
out="$(COOP_REAL_OOTRR="$ootrr" "$exe" '--test-case=rando tool: the real OOTRR*' 2>&1)" || { echo "$out"; echo "real_ootrr_test: FAIL: the case failed"; exit 1; }
echo "$out" | tail -n 8
echo "$out" | grep -Eq 'test cases: +1 \| +1 passed' || { echo "real_ootrr_test: FAIL: the case did not run"; exit 1; }
echo "real_ootrr_test: OK: $(val release) through RunProgram (schema, fixture request, kit strings round trip)"
