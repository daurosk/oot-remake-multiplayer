#!/usr/bin/env bash
# Install apt packages on a CI runner, retrying the whole update + install.
# Why (dev-speed ccache-apt-retry): on the hosted ubuntu-26.04 image "apt-get update" sometimes refreshes only the
# Microsoft repo (no Ubuntu archive lists), so "apt-get install ccache" fails with "E: Unable to locate package"
# (exit 100), and a second update in the same second reads the same sources. So: retry with backoff, and on a
# hosted runner whose apt still knows no Ubuntu archive after the first try, add it ourselves.
# Usage: tools/ci/apt-install.sh [--no-install-recommends] pkg...
set -u
opts=(-y -q)
pkgs=()
for a in "$@"; do
  case "$a" in --no-install-recommends) opts+=("$a") ;; *) pkgs+=("$a") ;; esac
done
[ "${#pkgs[@]}" -gt 0 ] || { echo "apt-install: no packages" >&2; exit 2; }
missing() { for p in "${pkgs[@]}"; do dpkg -s "$p" >/dev/null 2>&1 || return 0; done; return 1; }
missing || { echo "apt-install: already installed: ${pkgs[*]}"; exit 0; }
# Each option is one "-..." word: the self-hosted runners' sudo shim reads any other word as a package.
apt=(sudo apt-get -oDPkg::Lock::Timeout=120 -oAcquire::Retries=3)
# Hosted amd64 runners only: never edit the sources of a self-hosted machine.
add_ubuntu_archive() {
  [ "${RUNNER_ENVIRONMENT:-}" = github-hosted ] && [ "$(dpkg --print-architecture)" = amd64 ] || return 0
  # By origin, not URL: the images fetch the archive through a mirror list.
  apt-cache policy | grep -q 'o=Ubuntu,' && return 0
  codename=$(. /etc/os-release && echo "$VERSION_CODENAME")
  echo "apt-install: no Ubuntu archive in the apt sources; adding it for $codename" >&2
  printf 'Types: deb\nURIs: http://azure.archive.ubuntu.com/ubuntu\nSuites: %s %s-updates %s-security\nComponents: main universe\nSigned-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg\n' \
    "$codename" "$codename" "$codename" | sudo tee /etc/apt/sources.list.d/coop-ubuntu.sources >/dev/null
}
delay=5
for attempt in 1 2 3 4 5; do
  # A failed update still leaves usable lists; the install decides.
  "${apt[@]}" update -q || true
  "${apt[@]}" install "${opts[@]}" "${pkgs[@]}" && exit 0
  echo "apt-install: attempt $attempt/5 failed for ${pkgs[*]}" >&2
  # What apt knows, so a failed run names its own cause.
  ls /etc/apt/sources.list.d >&2
  apt-cache policy | grep -E 'http|mirror' >&2
  [ "$attempt" -lt 5 ] || break
  add_ubuntu_archive
  sleep "$delay"
  delay=$(( delay * 2 ))
done
echo "apt-install: giving up on ${pkgs[*]}" >&2
exit 100
