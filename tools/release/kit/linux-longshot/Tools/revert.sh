#!/usr/bin/env bash
# Goes back to the version this kit had before its last update (Squadala files/data/docs/SETUP-LINUX.md, "Going back to
# an older version"): bash Tools/revert.sh. It runs the kit's update.sh --revert; update.sh --version v0.11.0 installs
# any older release instead.
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# (in Tools/ of a clean kit; at the top of an older one, where going back to an older version puts it)
upd=
for u in "$here/../Squadala files/scripts/update.sh" "$here/scripts/update.sh" "$here/../scripts/update.sh"; do
    [[ -f $u ]] && { upd=$u; break; }
done
[[ -n $upd ]] || { echo 'The kit files are missing: unzip the whole zip again.' >&2; exit 1; }
echo 'revert.sh puts back the version this kit had before its last update.'
echo
echo '  Every player in a session needs the SAME version: the versions do not talk to each other.'
echo '  Tell your friends to go back too (their own revert.sh or Revert.bat), or you cannot play together.'
echo
echo '  Your saves, settings and coop-options.ini are kept, and so is this version:'
echo '  the update goes forward again. Starting the kit does not update back by itself.'
echo
exec bash "$upd" --revert "$@"
