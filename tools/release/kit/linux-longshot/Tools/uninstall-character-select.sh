#!/usr/bin/env bash
# Takes Snail's mod (Character Select: the - menu's Characters page and its NPC characters) out of the game;
# the start that follows builds the game again without it. It stays out until reinstall-character-select.sh.
# Close the game first. Your saves, settings and character pick are kept. Then it runs start-squadala.sh.
# In a terminal, in the kit folder:  bash Tools/uninstall-character-select.sh
here=$(cd "$(dirname "$0")" && pwd)
# (in Tools/ of a clean kit; at the top of an older one)
top=$here
[[ -f $here/scripts/character-select.sh ]] || top=$(cd "$here/.." && pwd)
cs=$top/Squadala\ files/scripts/character-select.sh
[[ -f $cs ]] || cs=$top/scripts/character-select.sh
bash "$cs" uninstall || exit 1
exec bash "$top/start-squadala.sh" "$@"
