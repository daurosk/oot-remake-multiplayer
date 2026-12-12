#!/bin/sh
# Packs the game's log, coop.ini, the kit's logs and VERSION.txt into coop-logs-<time>.zip (in "Squadala files"; the
# path is shown at the end). Addresses and names are masked in it: attach it to /bugreport on the Squadala! Discord,
# not to a public issue. The same as: bash start-squadala.sh --logs. In a terminal:  bash collect-logs.sh
here=$(cd "$(dirname "$0")" && pwd)
if [ -f "$here/Squadala files/scripts/collect-logs.sh" ]; then exec bash "$here/Squadala files/scripts/collect-logs.sh" "$@"; fi
if [ -f "$here/scripts/collect-logs.sh" ]; then exec bash "$here/scripts/collect-logs.sh" "$@"; fi
echo 'This kit is still inside its zip file, or its unzip did not finish. Unzip the whole zip again, then run collect-logs.sh in the folder it made.' >&2
exit 1
