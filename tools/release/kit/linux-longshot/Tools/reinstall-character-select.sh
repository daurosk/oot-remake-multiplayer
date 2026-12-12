#!/usr/bin/env bash
# Downloads Snail's mod (Character Select: the - menu's Characters page and its NPC characters) and makes it
# again, in place of the copy there (also a broken or half-made one). It asks whether to include the NPC characters:
# this is the way to get them later.
# In a terminal, in the kit folder:  bash Tools/reinstall-character-select.sh
here=$(cd "$(dirname "$0")" && pwd)
# (in Tools/ of a clean kit; at the top of an older one)
top=$here
[[ -f $here/scripts/character-select.sh ]] || top=$(cd "$here/.." && pwd)
cs=$top/Squadala\ files/scripts/character-select.sh
[[ -f $cs ]] || cs=$top/scripts/character-select.sh
bash "$cs" reinstall || exit 1
exec bash "$top/start-squadala.sh" "$@"
