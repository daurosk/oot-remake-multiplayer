"""The two homes' puppet packs must be the same pack (tooling-live-kit-reach-0145).

ingame-proofs-0144-18 item 5: B logged 'no Pa_FormSlot_04..06 (an older pack?)' in a pair that should be identical: one
home's pack was made by an older pack tool, and the run's form proof was read on two different packs. The pack's own
manifest, coop_puppet.json (tools/puppet_pack/build.py: "tool_sha256" = the tool that made it, "models_key" = the
characters it was made with, "game_key" = the game file), says which pack it is; two homes whose manifests differ in
those are a SETUP-FAIL before any game starts (live.py start, kit_doctor.py). A deliberate mixed pair (an older guest)
starts with live.py start --allow-pack-diff.
"""
import json
import os

import hookshot

MANIFEST = "coop_puppet.json"
IDENTITY = ("tool_sha256", "models_key", "game_key")


def manifest_path(game):
    """The pack's coop_puppet.json of a game folder, or None: a Longshot 4 home's profile mod <profile>/mods/coop-puppet
    (kit-paths.ps1 design-longshot4-install I6), else the emulator layout's mods/contents/<title>/coop-puppet."""
    if not game or not os.path.isdir(game):
        return None
    places = []
    v4 = hookshot.v4_install(game)
    if v4:
        places.append(os.path.join(v4["profile"], "mods", "coop-puppet"))
    try:
        places.append(hookshot.pack_folders(game)[1])
    except OSError:
        pass
    for p in places:
        f = os.path.join(p, MANIFEST)
        if os.path.isfile(f):
            return f
    return None


def identity(game):
    """{"path", and the IDENTITY keys found} of a game folder's pack, or {"error": why}."""
    f = manifest_path(game)
    if not f:
        return {"error": "no puppet pack (%s) in %s" % (MANIFEST, game)}
    try:
        with open(f, encoding="utf-8") as h:
            j = json.load(h)
    except (OSError, ValueError) as e:
        return {"error": "%s unreadable: %s" % (f, e)}
    if not isinstance(j, dict):
        return {"error": "%s is not a JSON object" % f}
    out = {"path": f}
    for k in IDENTITY:
        if j.get(k) not in (None, ""):
            out[k] = str(j[k])
    if "tool_sha256" not in out:
        out["error"] = "%s has no tool_sha256 (a pack made by a tool older than the kit's pack check)" % f
    return out


def problem(game_a, game_b):
    """None when both homes have the same pack (or neither has one: a lane with no pack), else the reason."""
    a, b = identity(game_a), identity(game_b)
    none_a = a.get("error", "").startswith("no puppet pack")
    none_b = b.get("error", "").startswith("no puppet pack")
    if none_a and none_b:
        return None
    for tag, i in (("A", a), ("B", b)):
        if i.get("error"):
            return "game %s: %s" % (tag, i["error"])
    diff = [k for k in IDENTITY if a.get(k) != b.get(k)]
    if not diff:
        return None
    return "the two homes have different puppet packs (%s): A %s, B %s; make both from one kit (or --allow-pack-diff)" % (
        ", ".join(diff), ", ".join("%s=%s" % (k, (a.get(k) or "none")[:12]) for k in diff),
        ", ".join("%s=%s" % (k, (b.get(k) or "none")[:12]) for k in diff))
