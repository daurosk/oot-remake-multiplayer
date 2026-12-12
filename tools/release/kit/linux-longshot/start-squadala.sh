#!/bin/sh
# Squadala (OoT co-op) for Linux and Steam Deck: start this file. The first time it builds the game from your
# own game file (once), then it starts the game; Host and Join are in the game's menu.
# If double-clicking does nothing, open a terminal here and type:  bash start-squadala.sh
# The kit's files are in "Squadala files" (the tools a player runs on purpose in Tools); an older kit had them here, in
# scripts/: this file starts whichever is there (an update or a new zip unzipped over an older kit tidies it).
here=$(cd "$(dirname "$0")" && pwd)
if ! command -v bash >/dev/null 2>&1; then
    echo "OoT Co-op needs bash (install it with your system's package manager)." >&2
    exit 1
fi
if [ -f "$here/Squadala files/scripts/start.sh" ]; then exec bash "$here/Squadala files/scripts/start.sh" "$@"; fi
if [ -f "$here/scripts/start.sh" ]; then exec bash "$here/scripts/start.sh" "$@"; fi
echo 'This kit is still inside its zip file, or its unzip did not finish. Unzip the whole zip again, then start start-squadala.sh in the folder it made.' >&2
exit 1
