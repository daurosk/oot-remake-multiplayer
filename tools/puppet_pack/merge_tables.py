"""One merged resource size table at each start (#48: a randomizer seed from OOTRR's website).

Longshot serves ONE ResourceSizeTable: the one of the mod indexed last (host/mods.c with our patch 0011: the Mods
tab's list `coop-mods.list`, its first row last; the mods it does not name and the puppet pack under the listed ones, by name without case, the last wins; the module: coop-mods.applied). A seed
folder made on OOTRR's page has its own table, made without the puppet pack's entries, so the puppets cannot load.
This writes ONE table where the game reads it: the winner's own entries, and from every other mod that is on, each
entry it has (the larger size where both have one). The winner's original is kept in
`<winner>/_coop-size-table/` (Longshot skips folders whose name starts with '_'), with `merged.txt`, the files the
merge was made from and the file it wrote (`<path under mods> <length> <FNV-1a 64>`), so the next start merges again
only when one of them changed. Last, `<winner>/coop-merged.txt` (beside its romfs) tells the co-op module the table
it serves holds the puppets' entries (coop_rando MergedByKit): `coop-merged 1` / `table <file name> <FNV-1a 64 of
that table>` / `pack <FNV-1a 64 of the puppet pack's table of that name>` / `rule merged|contains` (which rule let
the table through); it holds the puppets again when either file changed since. `--undo` puts every original back.

A winning table that already holds every puppet pack entry, each at least the pack's size (a mod maker merged the
pack's entries in by hand, e.g. a skins mod), needs no merge: it is left as it is and marked `rule contains`.

A mod under `contents/<title id>/` (where emulators keep a title's mods, e.g. Classic Link Voices) is a mod like any
other here: merged when it wins, its original kept the same way. Until 0.11.12 such a winner was never rewritten, so
the game read its table without the sizes of the other mods' files (the merged actor tables among them) and aborted at
every boot in its RSDB loader (player report 259). The same holds for every file merged below: actor tables, menu
archives, the saved values list.

Our own seeds (`randomizer-*` with `coop-rando.txt`, built by the game) are left alone when they win: the module
builds a seed beside every other table already (coop_rando StageSizeTables). When the puppet pack wins (a mod the Mods list does not name that sorts under
`contents/` by name, e.g. "bestbuddy"), the other mods' entries go into the pack's table, our seeds' not: without
them a file that mod made larger has no size the game accepts and the game aborts at the start (player report 101).
A seed folder put in by hand (no `coop-rando.txt`: built with another OOTRR, or made on OOTRR's page) is a mod like
any other here: merged when it wins, its entries taken when the pack wins. So is a seed the kit kept as it is
(`coop-seed-kept.txt`, row 474: it could not be built again on this PC, e.g. a host's seed copied by hand).

The puppet pack's rows in RSDB tables (player report 144/145, merge_rows): before the size tables, each RSDB table the
pack ships (ActorInfo, GameActorInfo) is merged the same way into the copy of the mod that wins it, our seeds too, and
the size the merged file needs goes into the size table the game reads (fit).

The pack's menu archives where another mod ships the same file and wins it (merge_members: the Character Select mod's
Mals and Common layout archives): the pack's changed members go into that mod's copy, the same way, after the rows.

Two mods that share such a file (player report 206, SHARED_NOTE: a randomizer seed and the Character Select mod):
merge_rows and merge_members take every mod under the winner, not only the pack, and merge_gamedata does the same for
the game's list of saved values (GameData/GameDataList).

The pack's menu files (build.py --title-rows / --pause-tab: larger copies of files the game reads at boot), last
(guard_menus): kept out of the pack's romfs, in `<pack>/_coop-menus`, while the table the game reads lacks their sizes;
else the language archive fails to load and the game crashes at boot.

    python -I merge_tables.py --mods <game>/mods [--romfs <game>/romfs] [--undo] [--in-game]

One merge at a time on a mods folder (merge_lock). `--in-game`: the game runs this itself at a start the kit did not
make (the Insert menu's Restart now, longshot.exe by hand; host/mods.c, patch 0011, player report 288).

Prints what it did, one line each. Exit 0 also when there is nothing to do; 1 when a table could not be merged
(said why; the game starts anyway and the module says the puppets are off).
"""
import argparse
import contextlib
import copy
import fnmatch
import glob
import hashlib
import json
import os
import re
import shutil
import struct
import sys
import time

if __package__ in (None, ""):
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    from puppet_pack import ainb, autogen_flags, byml, charsel_names, dumpcheck, msbt, nup, party_hud, pause_menu, rstb, sarc, size_guard, snail_layout, tag_table, title_menu, tunic, tunic_extra, ui_pack, zs  # noqa: E402
else:
    from . import ainb, autogen_flags, byml, charsel_names, dumpcheck, msbt, nup, party_hud, pause_menu, rstb, sarc, size_guard, snail_layout, tag_table, title_menu, tunic, tunic_extra, ui_pack, zs

LIST_FILE = "coop-mods.list"
KEEP_DIR = "_coop-size-table"
STAMP = "merged.txt"
MARK = "coop-merged.txt"   # (the module's kMergedFile)
STAMP_HEAD = "coop-merged 1"
RESOURCE = ("romfs", "System", "Resource")
TAIL = ".rsizetable.zs"
CONTROL = "oot-remake-randomizer"
PACK_DIR = "contents/0400486024DEC000/coop-puppet"   # (the module's kPackFolder)
PACK = PACK_DIR.lower()   # (folded)
# fix-native-tabs-cs: on Longshot 4 (--profile) the pack is <profile>/mods/coop-puppet, row name "coop-puppet" (the
# module's CoopProfileMods kPackV4). Compared with v3's name alone, the v4 pack was merged as any other mod: its - menu
# strip edit (pack_edit) never made on Character Select's MenuOverlay_00 ("Both changed MenuOverlay_00.buil: ... the
# co-op part of it is missing"), its menu files not guarded, and no coop-merged.txt mark (write_mark found no pack table).
PACK_V4 = "coop-puppet"
MAX_DEPTH = 4   # mods/contents/<title>/coop-puppet is at depth 3
RSDB = ("romfs", "RSDB")
RSDB_TAIL = ".rstbl.byml.zs"
ROWS_KEEP = "_coop-rows"
ROWS_HEAD = "coop-rows 1"
ROWS_MARK = "coop-rows.txt"   # (the module's kRowsFile)
MENU_KEEP = "_coop-menus"     # the pack's menu files while the table the game reads cannot hold them (guard_menus)
# (coop_puppet.json's "menu_keys": the file lists kept aside together, ui_pack.MENU_KEYS when the pack was made; a pack
# without the field has the two old keys)
MEMBERS_KEEP = "_coop-archives"   # a mod's own copies of archives the pack's members were merged into (merge_members)
# (2: menu-customize-01113, Character Select's picker names made readable (add_snail_placeholders' tidy_picker): a
# kit merged before re-merges once from its kept copies)
# (3: row 346, the pack's pause-strip edit made on a nearer mod's copy too (a seed over Character Select): a kit merged
# before served his strip without co-op's tabs and its stamp still held, so it re-merges once from its kept copies)
# (4: row 519, an actor pack's .bgyml member both changed is merged field by field and Character Select's player-pack
# files are kept over a seed's (merge_params, PLAYER_PACKS): a kit merged before served the winner's whole member, so it
# re-merges once from its kept copies)
# (5: fix-map-tab-missing-0142, the pack's edits made on a lower mod's copy when the pack itself wins the archive
# (Longshot 4 profiles can list coop-puppet last): a kit merged before served the pack's strip without Character
# Select's header (no Map tab) and the pack's title without a seed's, so it re-merges once from its kept copies)
# (6: fix-owner-pause-tabs-invisible-softlock-0152, a layout two mods other than the pack both changed keeps the changes
# of each (carry_layouts: an OOTRR nightly seed's Flair over Character Select's strip header): a kit merged before
# served the seed's strip without his header (the - menu's tab names gone, the Characters tab soft-locked), so it
# re-merges once from its kept copies)
# (7: fix-seed-layout-boot-crash-0152, a mod's layout whose pointers share objects, which crashes the game, is repaired
# (own_layouts): a kit merged before served it as it was, so it re-merges once from its kept copies)
# (8: fix-ootrr-menu-0152, a mod that asks to load last wins (loads_last), a layout held several times is combined copy
# by copy, and the stamp says whether co-op's tabs are in the strip (STAMP_TABS): a kit merged before re-merges once)
# (9: fix-ootrr-menu-3, the menus' sequence files (SEQUENCE_DIR) are merged: a kit merged before served the seed's alone,
# without the way to the Characters page, so it merges once more)
MEMBERS_HEAD = "coop-members 9"
# Row 356: the game's layout category table (which archive holds each layout). The pack adds co-op's chat window
# (coop_talk.py: CoopTalk_00 under Common); the Character Select mod ships his own copy (his four layouts under
# Common) and wins it, so the game never loaded CoopTalk_00 and chat stayed on the banner. merge_members merges it like
# an archive: every name a lower mod or the pack added to a category (told from the game's own) goes into the winner's.
CATEGORY_FILE = "UI/LayoutArchiveCategory.Product.100.byml.zs"   # (coop_menu.CATEGORY)
# fix-puppet-voices-0144 (owner, 0.14.3: every other player still spoke with Link's voice): the game's sound list table
# (build.py BARSLIST_GLOB, character_voices). The pack ships the Character Select mod's table with each puppet's own
# list added (Player_<Age>_V<NN> naming the voice the pack made, CoopPuppet_<Age>), but the mod ships the same file and
# wins it, so the game never had those lists: every puppet's row asked for a list the served table lacked
# ('spawned ... sound list Player_Adult_V33' with 'mods: Sound/ResourceListPack/BarslistPack... <- OoT Character
# Select'). merge_members merges it like the layout category table: every list the pack changed from the game's own
# goes into the winner's copy (the pack's lists win: they are the mod's remade from the player's own game, whose own
# voice archives the kit deleted), every list another mod under the winner added where the winner has the game's.
BARSLIST_DIR = "Sound/ResourceListPack"
# fix-ootrr-menu-3: the menus' sequence files, one AI file each (ainb.py merge_sequence): MinusMenu.module.ainb says which
# page the - menu opens from which. A seed's and Character Select's each change it.
SEQUENCE_DIR, SEQUENCE_TAIL = "Sequence", ".module.ainb"
BARSLIST_RE = re.compile(r"^Sound/ResourceListPack/BarslistPack\.Product\.[0-9]+\.byml\.zs$")


class MergeError(Exception):
    pass


def pack_dir():
    """The pack's folder under the mods folder, as its row name: Longshot 4's with --profile, else v3's."""
    return PACK_V4 if _profile["dir"] is not None else PACK_DIR


def is_pack(name):
    return fold(name) == fold(pack_dir())


def fold(name):
    """Names as Hookshot compares them: ASCII letters without case, '\\' as '/'."""
    return "".join(chr(ord(c) + 32) if "A" <= c <= "Z" else c for c in name.replace("\\", "/"))


def find_mods(root):
    """Every mod folder (a folder holding romfs or exefs) under root: {name with '/': path}. The walk stops where the
    game's does (Longshot v4 code_mods::walk, the module's coop_mod_library.cpp Find): at a mod folder, and at a folder
    with a mod.toml (a manifest mod: a folder under it is no mod of its own, the game never serves it; row 1224's merge
    put the puppet rows into such a folder's table); a name starting with '.', '-' or '_' is left out."""
    out = {}

    def walk(path, rel, depth):
        try:
            entries = sorted(os.scandir(path), key=lambda e: e.name)
        except OSError:
            return
        for e in entries:
            if not e.is_dir() or e.name[:1] in ".-_":
                continue
            name = f"{rel}/{e.name}" if rel else e.name
            if os.path.isdir(os.path.join(e.path, "romfs")) or os.path.isdir(os.path.join(e.path, "exefs")):
                out[name] = e.path
            elif os.path.isfile(os.path.join(e.path, "mod.toml")):
                continue
            elif depth < MAX_DEPTH:
                walk(e.path, name, depth + 1)

    walk(root, "", 1)
    return out


DEFAULT_OFF = "default off"   # hos_coop_mods.h HOS_COOP_MODS_DEFAULT_OFF: a mod the list does not name is off too


def read_list_default(root):
    """The Mods tab's rows [(name, off)] from coop-mods.list and whether it has the "default off" line (Original game:
    a mod the list does not name is off, hos_coop_mods_rank); ([], False) with no list, or not version 1."""
    try:
        with open(os.path.join(root, LIST_FILE), "rb") as f:
            text = f.read().decode("utf-8", "replace")
    except OSError:
        return [], False
    lines = text.split("\n")
    if lines[0].rstrip("\r") != "coop-mods 1":
        return [], False
    rows, seen, default_off = [], set(), False
    for line in lines[1:]:
        line = line.rstrip("\r")
        if line == DEFAULT_OFF:
            default_off = True
            continue
        if line.startswith("on ") and len(line) > 3:
            name, off = line[3:], False
        elif line.startswith("off ") and len(line) > 4:
            name, off = line[4:], True
        else:
            continue
        if fold(name) in seen:
            continue
        seen.add(fold(name))
        rows.append((name, off))
    return rows, default_off


def read_list(root):
    """The Mods tab's rows [(name, off)] from coop-mods.list, or [] (no list, or not version 1)."""
    return read_list_default(root)[0]


# Longshot v4 (--profile, design-longshot4-p4 2.9 P-B): the profile's profile.json "mods" is the only list, its order
# and switches; mods = <profile>/mods. Set by main for the run.
PROFILE_LIST = "profile.json"
PROFILE_RECORDED = "mods_recorded"   # loader/list.rs RECORDED: a folder the list does not name was copied in since: off
STORE_ENV = "LONGSHOT_MOD_STORE"     # the builder's mod store (loader/mod.rs: a source mod's folder is its pin there)
_profile = {"dir": None, "store": set()}


def read_profile(profile_dir):
    """profile.json's list by v4's rules (game/crates/api/src/loader/list.rs head): one JSON object, "mods" an array of
    objects with one string "id" and an optional bool "on" (none: on); an id twice: its first entry counts. Returns
    ([{id, path, on, version, hash}] in array order, recorded); ([], False) when the file is missing or not a list."""
    try:
        with open(os.path.join(profile_dir, PROFILE_LIST), "rb") as f:
            text = f.read().decode("utf-8")
    except (OSError, UnicodeDecodeError):
        return [], False
    try:
        top = json.loads(text[1:] if text.startswith("\ufeff") else text)
    except ValueError:
        return [], False
    mods = top.get("mods", []) if isinstance(top, dict) else None
    if not isinstance(mods, list):
        return [], False
    out, seen = [], set()
    for e in mods:
        if not isinstance(e, dict) or not isinstance(e.get("id"), str) or not isinstance(e.get("on", True), bool):
            return [], False
        if e["id"] in seen:
            continue
        seen.add(e["id"])
        path = e.get("path")
        out.append({"id": e["id"], "path": path if isinstance(path, str) else None, "on": e.get("on", True),
                    "version": e.get("version"), "hash": e.get("hash")})
    return out, PROFILE_RECORDED in top   # (list.rs recorded(): the key is there, whatever its value)


_TOML_ID_VALUE = re.compile(r'(?:"((?:[^"\\]|\\["\\])*)"|\'([^\']*)\')')
_TOML_ID_OK = re.compile(r"[a-z0-9._-]+/[a-z0-9._-]+")


def _toml_strings(folder, key):
    """The one-line strings of the top-level `key` lines (before any [table]) of the mod.toml in `folder`."""
    try:
        with open(os.path.join(folder, "mod.toml"), encoding="utf-8-sig", errors="replace") as f:
            text = f.read()
    except OSError:
        return
    for raw in text.split("\n"):
        line = raw.strip(" \t\r")
        if line.startswith("["):
            return
        eq = line.find("=")
        if eq < 0 or line[:eq].strip(" \t") != key:
            continue
        m = _TOML_ID_VALUE.match(line[eq + 1:].strip(" \t"))
        if m:
            yield re.sub(r'\\(["\\])', r"\1", m.group(1)) if m.group(1) is not None else m.group(2)


def toml_id(folder):
    """The id of the mod.toml in `folder` when Longshot v4 takes it (loader/mod.rs find_mods :1567: a manifest row, which
    starts OFF), else None. The rule of the module (coop_mod_library.cpp ReadTomlManifest + TomlIdOk) and the kit
    (kit-paths.ps1 Get-KitModTomlId): the first top-level `id = <basic or literal string>` line before any [table], the
    first string read stands; lower-case letters, digits, . _ - with exactly one inner '/', at most 128 characters."""
    v = next(_toml_strings(folder, "id"), None)
    return v if v is not None and len(v) <= 128 and _TOML_ID_OK.fullmatch(v) else None


def loads_last(folder):
    """Whether the mod in `folder` asks to load last (its mod.toml's order = "last"; a manifest row only): Longshot 4
    keeps it below every mod that does not (loader/mod.rs put_last), so its files win wherever the list has it. The
    module's twin: coop_mods.cpp LongshotOrder."""
    return toml_id(folder) is not None and next(_toml_strings(folder, "order"), None) == "last"


def mod_id(root, name):
    """Longshot v4's row id of the manual mod folder `name` under `root`: its mod.toml id (toml_id), else local/<name>."""
    return toml_id(os.path.join(root, name)) or f"local/{name}"


def profile_switch(entries, recorded, root, name):
    """Whether the manual mod folder `name` under `root` is on by the profile list (read_profile), Longshot v4's rule
    (loader/mod.rs read_state; the module's FromList + TomlRows, kit-paths.ps1 Test-KitModListOff): the first entry whose
    id is exactly the folder's id (mod_id) switches it (:1849); an entry under another id (a stale local/<folder>, or only
    a "path" of mods/<name>) is not its switch. No such entry: a mod.toml folder is off (:1568), a plain folder is off
    once the list is recorded (:1840), else on."""
    tid = toml_id(os.path.join(root, name))
    want = tid or f"local/{name}"
    for e in entries:
        if e["id"] == want:
            return e["on"]
    return tid is None and not recorded


def _pin_dir(store, entry):
    """A source mod's folder in the mod store (game/crates/code-mods lib.rs pin_dir: @pin/<hex id>/<hex version>/<hash>)."""
    v, h = entry.get("version"), entry.get("hash")
    if not (store and isinstance(v, str) and isinstance(h, str)):
        return None
    hx = lambda s: s.encode("utf-8").hex()
    d = os.path.join(store, "@pin", hx(entry["id"]), hx(v), h.lower())
    return d if os.path.isdir(d) else None


def profile_order(root, profile_dir):
    """The mods that are on, as v4's loader orders them (loader/mod.rs read_state): the list's entries in its order, then
    the folders it does not name by name (profile_switch: an entry names a folder by the folder's exact id, mod_id; one
    it does not name is on unless the list has "mods_recorded" or the folder has a mod.toml id); the mods that ask to load last
    (loads_last) below all of these, in the same order among themselves; the last one's file wins. A source mod (an entry with no "path") is read from the mod store when LONGSHOT_MOD_STORE
    names it, and is marked read-only (_profile["store"]). [(name, path)]."""
    entries, recorded = read_profile(profile_dir)
    folders = find_mods(root)
    by_id = {}
    for name in sorted(folders):
        by_id.setdefault(mod_id(root, name), name)   # (two folders with one id: the first row has it, as :1849 finds)
    named, order = set(), []
    store = os.environ.get(STORE_ENV, "")
    _profile["store"] = set()
    for e in entries:
        folder = by_id.get(e["id"])
        if folder is not None:
            named.add(folder)
            if e["on"]:
                order.append((folder, folders[folder]))
            continue
        if e["path"] is not None:
            continue   # (a manual mod's entry whose folder is gone or has another id: no row)
        d = _pin_dir(store, e) if e["on"] else None
        if d and (os.path.isdir(os.path.join(d, "romfs")) or os.path.isdir(os.path.join(d, "exefs"))):
            order.append((e["id"], d))
            _profile["store"].add(e["id"])
    for name in sorted(folders, key=fold):   # (v4 sorts the rows by id, ASCII case folded: local/<folder>)
        if name in named or not profile_switch([], recorded, root, name):
            continue
        order.append((name, folders[name]))
    order.sort(key=lambda m: loads_last(m[1]))   # (stable: each group keeps the order above)
    return order


def store_winners(root, order):
    """Shared tables (two or more mods ship them) a source mod wins: the tool cannot merge into the mod store (read-only),
    so it says which and merges nothing. ["<table>: <mod>"]."""
    have = {}
    for n, p in order:
        for t in list(tables_of(p)) + list(gamedata_of(p)):
            have.setdefault(t, []).append(n)
    return [f"{t}: {mods[-1]}" for t, mods in sorted(have.items())
            if len(mods) > 1 and mods[-1] in _profile["store"]]


# fix-rando-old-seed-merge-0144 (rows 1240, 1260, v0.14.3): two randomizer seeds on at one start (a preset changed:
# the old preset's folder still on beside the new one; a seed put in by hand beside a built one). Both add the seed's
# saved values, so merge_gamedata refused the whole list ("room twice") and Character Select's and the seed's values
# were missing. So of each shared file only one seed's copy is merged (copies), the other seeds' are left as they are.
# fix-rando-merge-seed-not-top-0152 (row 2308, v0.15.1): that copy is the topmost seed's, the one the game reads. It
# was the copy of the seed the module keeps (coop_rando Plan::merge_seed, SEED_KEEP_FILE), on the word that the module
# had switched the others off; a switch-off not made yet (a seed with code or a busy profile: CoopStartMerge::
# BootSwitches leaves it for later) left another seed on above it, so the puppets' rows went into a table the game never
# read. The kept seed is only named in the line now; the module still switches the others off (Decide). No seed is ever
# moved or deleted here.
SEED_FILE = "coop-seed.txt"          # OOTRR writes it into every seed (coop_rando kSeedFile)
SEED_KEEP_FILE = "merge-seed.txt"    # in CONTROL (coop_rando kMergeSeedFile)
_seeds_said = set()   # (say_seeds: said once a run)


def is_seed(name, path):
    """A randomizer seed folder: ours (randomizer-<seed>), or one put in by hand (OOTRR's coop-seed.txt in it, or a
    folder named Randomizer / OoT_Randomizer_<hash> / zz_OOTRR-CUSTOM / OOTRR-<seed> as OOTRR's page and app name it).
    Not the randomizer's control folder."""
    folded = fold(name)
    if folded.split("/", 1)[0] == CONTROL:
        return False
    leaf = folded.rsplit("/", 1)[-1]
    # (review-0144-al: the names exactly, not any mod whose name starts with "randomizer" or holds "ootrr": a second
    # such mod is not a seed and must not be left out of the merge)
    return (os.path.isfile(os.path.join(path, SEED_FILE)) or leaf == "randomizer" or leaf.startswith("randomizer-")
            or leaf.startswith("oot_randomizer_") or leaf.startswith("zz_ootrr")
            # (fix-hand-ootrr-seed-merge-0152, report 2350: OOTRR's own output folder, no coop-seed.txt in it, was merged
            # as a second mod adding the seed's values; the module's rule, coop_rando.h IsOotrrFolder)
            or (leaf.startswith("ootrr-") and len(leaf) > len("ootrr-")))


def kept_seed(root):
    """The seed folder the module keeps (SEED_KEEP_FILE's first line), "" none."""
    try:
        with open(os.path.join(root, CONTROL, SEED_KEEP_FILE), encoding="utf-8") as f:
            return f.readline().strip()
    except (OSError, UnicodeDecodeError):
        return ""


def say_seeds(root, order, say=print):
    """Says once when more than one randomizer seed is on: which one the game reads (the topmost), and what to do.
    Returns the seeds [(name, path)] (copies' `seeds`)."""
    found = [m for m in order if is_seed(*m)]
    if len(found) < 2:
        return found
    seeds = [n for n, _ in found]
    top, left = seeds[-1], seeds[:-1]
    want = kept_seed(root)
    keep = next((n for n in left if want and fold(n) == fold(want)), None)
    key = (os.path.abspath(root), keep, tuple(seeds))
    if key in _seeds_said:
        return found
    _seeds_said.add(key)
    line = (f"Randomizer seeds: {len(seeds)} are on; {top} is above {', '.join(left)} in the mods list, so the game reads "
            f"its files and this merge goes into them. ")
    if keep is not None:
        line += f"The randomizer's settings ask for {keep}: switch {top} off in the Mods tab (it is not deleted)."
    else:
        line += "Switch the others off in the Mods tab (they are not deleted)."
    say(line)
    return found


def copies(order, has, seeds):
    """[(name, path)] of the mods in `order` for which has(path) holds (they ship a shared file), the one the game reads
    last, with one randomizer seed at most: the topmost that has the file. (By file, not by mod: a file only a lower seed
    ships is still read from it.)"""
    having = [(n, p) for n, p in order if has(p)]
    lower = [m for m in having if m in seeds][:-1]
    return [m for m in having if m not in lower]


def load_order(root):
    """The mods that are on, in load order (the last one's file wins). Two seeds on are said once (say_seeds)."""
    return order_and_seeds(root)[0]


def order_and_seeds(root):
    """(load_order, its seeds): is_seed asks the disk, so once a step, not at every shared file (BootSpeedTest)."""
    order = mods_on(root)
    return order, say_seeds(root, order)


def mods_on(root):
    """The mods that are on, in the order Longshot indexes them (the last one's file wins). A mod the list does not
    name keeps Longshot's own place, or is off with the list's "default off" line. With --profile (Longshot v4): the
    profile's profile.json (profile_order)."""
    if _profile["dir"] is not None:
        return profile_order(root, _profile["dir"])
    rows, default_off = read_list_default(root)
    rank = {fold(n): (-1 if off else len(rows) - i) for i, (n, off) in enumerate(rows)}
    unnamed = -1 if default_off else 0
    mods = find_mods(root)
    on = [(rank.get(fold(n), unnamed), fold(n), n) for n in mods if rank.get(fold(n), unnamed) >= 0]
    return [(n, mods[n]) for _, _, n in sorted(on)]


# fix-menus-merge-own-archive-0143 (row 883, a v0.14.2 seed player on Longshot 4): a second copy of the puppet pack in
# the mods folder (<profile>/mods/contents/0400486024DEC000/coop-puppet beside the v4 pack <profile>/mods/coop-puppet: a
# v3 mods folder copied in, an old kit's leftover) is not the pack (pack_dir names one folder), so it was merged as
# another mod. The profile lists the pack, the copy comes after it (a folder the list does not name), so the copy won
# the Title and Common archives: its layouts already held co-op's panes, the pack's edit could not be made on them
# ("the layout has Pa_Button_05 already", "Pa_Button_03 is not the layout's last pane") and the game served the copy's
# old menus (the Characters page held, the title without our button). Its tables and actor packs won the same way
# (player report 259, 0.11.5's coop-puppet.old-b26). A folder named coop-puppet* is ours (hookshot/src/hos_coop_mods.h
# hos_coop_mods_own, kit-paths.ps1 Test-KitOwnModName); the only one that may load is the pack, so every other one that
# is on is set aside with '_' (Longshot and find_mods skip those) before anything is merged, as the kit sets aside
# Character Select copies (Resolve-KitCharacterSelectCopies). Only while the pack itself is there: without it a copy is
# left as it is.
OWN_LEAF = "coop-puppet"


def own_copies(root):
    """The copies of the puppet pack that are on beside the pack itself, in load order [(name, path)]; [] without the
    pack. (A downloaded mod from the mod store is never one: read-only, not a folder of root.)"""
    folders = find_mods(root)
    if not any(is_pack(n) for n in folders):
        return []
    return [(n, p) for n, p in load_order(root)
            if n in folders and not is_pack(n) and fold(n).rsplit("/", 1)[-1].startswith(OWN_LEAF)]


def park_own_copies(root, say=print):
    """Sets every own_copies folder aside as _<folder> (_<folder>.2, ... when taken). Returns how many could not be."""
    failed = 0
    for name, path in own_copies(root):
        parent, leaf = os.path.split(path)
        dest, n = os.path.join(parent, "_" + leaf), 2
        while os.path.lexists(dest):
            dest, n = os.path.join(parent, f"_{leaf}.{n}"), n + 1
        try:
            os.rename(path, dest)
        except OSError as e:
            failed += 1
            say(f"Mods: {name} is a second copy of the co-op puppet pack (the pack is {pack_dir()}) and could not be set "
                f"aside ({e.strerror or e}): its old menus and tables can win the pack's this start; close what holds a "
                f"file in it, or delete the folder.")
            continue
        say(f"Mods: {name} is a second copy of the co-op puppet pack (the pack is {pack_dir()}): set aside as "
            f"{os.path.basename(dest)}, so the game reads the pack's menus and tables, not its old ones.")
    return failed


def tables_of(path):
    d = os.path.join(path, *RESOURCE)
    try:
        return sorted(f for f in os.listdir(d) if f.endswith(TAIL) and len(f) > len(TAIL)
                      and os.path.isfile(os.path.join(d, f)))
    except OSError:
        return []


SEED_MARK = "coop-rando.txt"  # in a seed the game built (coop_rando kPresetFile): a hand-put seed has none
# Row 474: in a seed the kit KEPT as it is because it could not build it again on this PC (kit-paths.ps1
# Update-KitRandoSeeds / build.sh: e.g. a host's tab seed copied by hand). Not built beside these tables, so it is
# merged like a hand-put seed even though it has SEED_MARK.
KEPT_MARK = "coop-seed-kept.txt"


def is_ours(name, path):
    """The randomizer's control folder, or a seed the game built (beside every other table already)."""
    top = fold(name).split("/", 1)[0]
    if top == CONTROL:
        return True
    return (top.startswith("randomizer-") and "/" not in fold(name) and os.path.isfile(os.path.join(path, SEED_MARK))
            and not os.path.isfile(os.path.join(path, KEPT_MARK)))


def fnv64_bytes(data):
    """FNV-1a 64 of bytes, 16 lower-case hex: coop_rando's Fnv64Hex."""
    h = 0xcbf29ce484222325
    for c in data:
        h = ((h ^ c) * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return f"{h:016x}"


# speed-game-boot-0144: the stamps name each file by its FNV-1a 64, which pure Python makes at about 6 MB a second; a
# later start, every file as the earlier start left it, hashed 21 MB again here (3-6 s; the menus' texture archive alone
# is some 70 MB where it is merged). A file's hash is kept with its size, write time (ns) and file id in
# <mods>/coop-file-hashes.txt (main: hashes_load / hashes_save), and a file whose three are the same is not read
# again: the trust the kit's start already gives Longshot's files (kit-paths.ps1 coop-build-checked.txt: size and
# mtime_ns). A file this tool writes is a new file (write_atomic, replace_settled: a new id and time), so its hash is
# made again.
HASHES_FILE = "coop-file-hashes.txt"
HASHES_HEAD = "coop-file-hashes 1"
_hashes = {"path": None, "known": {}, "changed": False}


def _stat_key(st):
    return (st.st_size, st.st_mtime_ns, st.st_ino)


def hashes_load(root):
    """Hashes kept by an earlier run on mods folder `root` (read once; a broken or old file is no hashes)."""
    _hashes.update(path=os.path.join(root, HASHES_FILE), known={}, changed=False)
    try:
        text = read_text(_hashes["path"])
    except ValueError:   # (not UTF-8: no hashes)
        text = None
    lines = (text or "").split("\n")
    if lines[0] != HASHES_HEAD:
        return
    for line in lines[1:]:
        parts = line.split("\t")
        if len(parts) == 5 and all(p.isdigit() for p in parts[:3]) and len(parts[3]) == 16:
            _hashes["known"][parts[4]] = ((int(parts[0]), int(parts[1]), int(parts[2])), parts[3])


def hashes_save():
    """Writes the hashes of the files that are still there (when one was made this run); no file is no harm."""
    path = _hashes["path"]
    if path is None or not _hashes["changed"]:
        return
    lines = [HASHES_HEAD]
    for key, ((size, mtime, ino), h) in sorted(_hashes["known"].items()):
        try:
            if _stat_key(os.stat(key)) != (size, mtime, ino):
                continue
        except OSError:
            continue
        lines.append(f"{size}\t{mtime}\t{ino}\t{h}\t{key}")
    try:
        write_atomic(path, ("\n".join(lines) + "\n").encode("utf-8"))
    except OSError:
        pass
    _hashes["changed"] = False


def fnv64(path):
    """(FNV-1a 64 hex of the file's bytes, its length)."""
    key = os.path.normcase(os.path.abspath(path))
    before = _stat_key(os.stat(path)) if _hashes["path"] is not None else None
    had = _hashes["known"].get(key)
    if before is not None and had is not None and had[0] == before:
        return had[1], before[0]
    with open(path, "rb") as f:
        data = f.read()
    h = fnv64_bytes(data)
    # (kept only when the file did not change while it was read)
    if before is not None and before[0] == len(data) and _stat_key(os.stat(path)) == before:
        _hashes["known"][key] = (before, h)
        _hashes["changed"] = True
    return h, len(data)


def file_line(root, path):
    """`<path under root with '/'> <length> <FNV-1a 64 hex>` (coop_rando TablesStamp's line)."""
    h, n = fnv64(path)
    rel = os.path.relpath(path, root).replace(os.sep, "/")
    return f"{rel} {n} {h}"


def missing_pack_entries(table, pack):
    """How many of the pack's entries `table` lacks or holds smaller than the pack (0: it holds them all).

    A name row of the pack may sit in the table as a crc row (no crc clash there), and the other way round."""
    missing = 0
    for c, size in pack.by_crc.items():
        if table.by_crc.get(c, -1) < size:
            missing += 1
    for n, size in pack.by_name.items():
        if max(table.by_name.get(n, -1), table.by_crc.get(rstb.Rstb.crc(n), -1)) < size:
            missing += 1
    return missing


def write_mark(root, win_path, fname, rule="merged"):
    """The module's mark (coop_rando MergedByKit), written last. None without a puppet pack table of that name."""
    pack = os.path.join(root, *pack_dir().split("/"), *RESOURCE, fname)
    mark = os.path.join(win_path, MARK)
    if not os.path.isfile(pack):
        if os.path.isfile(mark):
            os.remove(mark)
        return None
    table = fnv64(os.path.join(win_path, *RESOURCE, fname))[0]
    text = f"coop-merged 1\ntable {fname} {table}\npack {fnv64(pack)[0]}\nrule {rule}\n"
    write_atomic(mark, text.encode("utf-8"))
    return mark


def stamp_names(stamp, line):
    """Whether a stamp's file is the file `line` (a file_line) now: the stamp's `out` line names it (the file this
    tool wrote), or its `prev` line does. Every stamp is written BEFORE its file; a re-write that stopped in between
    leaves the stamp naming a file that is not there and the file as the earlier write left it, which `prev` names:
    the file the stopped write was about to replace. That file is this tool's own earlier output, so the kept copy is
    still the mod's original (taking the earlier output as the mod's own loses the shipped file for good)."""
    if stamp is None:
        return False
    lines = stamp.split("\n")
    return lines[1:2] == ["out " + line] or ("prev " + line) in lines[2:]


def without_prev(stamp):
    """A stamp as it is compared with the one about to be written: without its `prev` line (the file the last write
    replaced, which a finished write's stamp keeps but a new one is not asked to repeat)."""
    return stamp if stamp is None else "".join(l + "\n" for l in stamp.split("\n")[:-1] if not l.startswith("prev "))


def prev_line(root, path, ours):
    """The `prev` line of the stamp about to be written for `path`: the file there now, when it is this tool's own
    earlier output (`ours`: a re-write); nothing for the mod's own file (the kept copy is made from it)."""
    return f"prev {file_line(root, path)}\n" if ours else ""


def stamp_text(root, out_path, inputs, out_line=None, fit=None, prev=""):
    lines = [STAMP_HEAD, "out " + (out_line or file_line(root, out_path))]
    # (an input is another mod's table: named by the bytes it shipped with, as original_table reads them)
    lines += sorted("in " + in_line(root, p, original_table(root, mod_of_table(p), os.path.basename(p)))
                    for p in inputs)
    lines += [f"fit {k} {n}" for k, n in sorted((fit or {}).items())]
    return "\n".join(lines) + "\n" + prev


def mod_of_table(table_path):
    """The mod folder of a size table path `<mod>/romfs/System/Resource/<file>`."""
    parts = os.path.normpath(table_path).split(os.sep)
    if tuple(parts[-1 - len(RESOURCE):-1]) != RESOURCE:
        raise ValueError(f"not a size table path: {table_path}")
    return os.sep.join(parts[:-1 - len(RESOURCE)]) or os.sep


def read_text(path):
    try:
        with open(path, "r", encoding="utf-8") as f:
            return f.read()
    except OSError:
        return None


class Codec:
    """Decompresses and compresses tables; the game's dictionaries only when a frame names one."""

    def __init__(self, romfs):
        self.romfs = romfs
        self._dicts = None

    def dicts(self):
        if self._dicts is None:
            if not self.romfs or not os.path.isfile(os.path.join(self.romfs, "Pack", "ZsDic.pack.zs")):
                raise MergeError("a size table needs the game's dictionaries (romfs/Pack/ZsDic.pack.zs), not found")
            self._dicts = zs.Dicts.from_romfs(self.romfs)
        return self._dicts

    def unpack(self, raw):
        """The file's bytes, decompressed when it is a zstd frame."""
        if raw[:4] != zs.ZSTD_MAGIC:
            return raw
        if zs.frame_dict_id(raw) == 0:
            return zs.decompress_plain(raw)
        return self.dicts().decompress(raw)

    def load(self, raw):
        return rstb.Rstb.loads(self.unpack(raw))

    def save(self, table, like_raw):
        return self.pack(table.dumps(), like_raw)

    def pack(self, data, like_raw):
        """data compressed as like_raw is: the same dictionary, or none, or not at all."""
        if like_raw[:4] != zs.ZSTD_MAGIC:
            return data
        did = zs.frame_dict_id(like_raw)
        if did == 0:
            z = zs._zstd()
            return z.ZstdCompressor(level=16, write_content_size=True, write_checksum=False).compress(data)
        d = self.dicts()
        name = next((n for n, x in d.by_name.items() if x.dict_id() == did), None)
        if name is None:
            raise MergeError(f"no dictionary with id {did}")
        return d.compress(data, name)


def merge(base, others):
    """base with every entry of others (the larger size where both have one). (added, raised)"""
    added = raised = 0
    for t in others:
        for rows, theirs in ((base.by_crc, t.by_crc), (base.by_name, t.by_name)):
            for k, size in theirs.items():
                have = rows.get(k)
                if have is None:
                    rows[k] = size
                    added += 1
                elif size > have:
                    rows[k] = size
                    raised += 1
    return added, raised


SETTLE_WAITS = (0.05, 0.1, 0.2, 0.4, 0.8, 1.6)   # seconds between tries of a refused rename (~3 s in all, far inside START_MERGE_CUT)
_settle_sleep = None   # (tests: no real wait)


# speed-game-boot-0144: at every start the game runs this merge on its main thread before the title (coop_start_merge_module),
# and on a later start, with every file "merged at an earlier start", it still took 4-91 s in the players' logs (median
# about 12 s). 32 of 40 s were os.path.isfile: merge_members asks it for every archive of every mod in both its steps
# (36771 calls here, 0.3-1.4 ms each on Windows), where listing each mod's romfs once takes 0.02-0.2 s. While
# merge_members runs (tree_index) such questions are answered from one listing of each folder asked about, and every
# write this tool makes under a listed folder (write_atomic, replace_settled, remove_settled) drops that folder's listing,
# so a later question lists it again: the answers are the file system's, as before.
_TREES = None   # {normcased folder: {its files' paths under it with '/', folded as the file system compares them}}


def _fold(rel):
    return rel.lower() if os.name == "nt" else rel


def _tree_files(base):
    """The files under folder `base` (paths with '/', _fold): its listing, links followed as os.path.isfile follows them."""
    out, stack, seen = set(), [(base, "")], set()
    while stack:
        d, prefix = stack.pop()
        try:
            it = os.scandir(d)
        except OSError:
            continue
        with it:
            for e in it:
                try:
                    if e.is_dir():
                        if e.is_symlink():
                            real = os.path.realpath(e.path)
                            if real in seen:
                                continue
                            seen.add(real)
                        stack.append((e.path, prefix + e.name + "/"))
                    elif e.is_file():
                        out.add(_fold(prefix + e.name))
                except OSError:
                    pass
    return out


def tree_has(base, rel):
    """os.path.isfile(<base>/<rel>) (rel with '/'), from base's listing while tree_index is on."""
    if _TREES is None:
        return os.path.isfile(os.path.join(base, *rel.split("/")))
    key = os.path.normcase(os.path.abspath(base))
    files = _TREES.get(key)
    if files is None:
        files = _TREES[key] = _tree_files(base)
    return _fold(rel) in files


def _tree_dirty(*paths):
    """A file or folder at `paths` was written, moved or removed: the listings it is in (or under it) are listed again."""
    if not _TREES:
        return
    for path in paths:
        p = os.path.normcase(os.path.abspath(path))
        for k in [k for k in _TREES if p == k or p.startswith(k.rstrip(os.sep) + os.sep) or k.startswith(p + os.sep)]:
            del _TREES[k]


@contextlib.contextmanager
def tree_index():
    """tree_has answers from folder listings inside this block (nested blocks share the outer one's)."""
    global _TREES
    outer = _TREES
    if outer is None:
        _TREES = {}
    try:
        yield
    finally:
        if outer is None:
            _TREES = None


def replace_settled(src, dst):
    """os.replace(src, dst), tried again for a few seconds while Windows refuses it (PermissionError: WinError 5 access
    denied / 32 in use). A file or folder written moments before is often still open in a virus scanner or the search
    indexer, and Windows refuses to rename a folder while any file under it is open (row 1045: the game files' folder
    rename refused once, the start merged without them). Raises the last error when it is still refused."""
    _tree_dirty(src, dst)
    for pause in SETTLE_WAITS + (None,):
        try:
            os.replace(src, dst)
            return
        except PermissionError:
            if pause is None:
                raise
            (_settle_sleep or time.sleep)(pause)


def remove_settled(path):
    """shutil.rmtree(path), tried again like replace_settled while a file under it is held; whether it is gone."""
    _tree_dirty(path)
    for pause in SETTLE_WAITS + (None,):
        shutil.rmtree(path, ignore_errors=True)
        if not os.path.lexists(path):
            return True
        if pause is not None:
            (_settle_sleep or time.sleep)(pause)
    return False


def write_atomic(path, data):
    tmp = path + ".tmp"
    _tree_dirty(tmp, path)
    with open(tmp, "wb") as f:
        f.write(data)
    replace_settled(tmp, path)


def rsdb_tables_of(path):
    d = os.path.join(path, *RSDB)
    try:
        return sorted(f for f in os.listdir(d) if f.endswith(RSDB_TAIL) and len(f) > len(RSDB_TAIL)
                      and os.path.isfile(os.path.join(d, f)))
    except OSError:
        return []


def size_key(fname):
    """The size table's path of an RSDB table file: RSDB/<name> without .zs."""
    return "RSDB/" + fname[:-3]


def row_id(row):
    """A row's key: __RowId, or Name in the tables that have no __RowId (UIScreen: the game's screens, one row each)."""
    return row["__RowId"] if "__RowId" in row else row["Name"]


def rows_of(data):
    rows = byml.loads(data)
    ok = isinstance(rows, list) and all(isinstance(r, dict) for r in rows)
    if not ok or not (all("__RowId" in r for r in rows) or all("__RowId" not in r and "Name" in r for r in rows)):
        raise MergeError("not a table of rows with __RowId (or, with none of them, all with Name)")
    return rows


def put_back_stale(root, keep_name, target_of, touched, say, label, mark=None):
    """Review of player report 206: a merged file stayed merged when the mod it was merged with was switched off,
    taken out or moved over the winner, since only --undo put the winner's own copy back. Before each merge, every
    kept copy (under any mod's `keep_name` folder, mods that are off too) that this start does not write again
    (`touched`: the kept copies of this start's winners) goes back over the file the merge wrote (target_of(mod path,
    path under the keep)), the same check as undo: a file put there since stays. The kept copy and its stamp go."""
    for name, path in sorted(find_mods(root).items()):
        keep = os.path.join(path, keep_name)
        if not os.path.isdir(keep):
            continue
        back, gone = [], 0
        for dirpath, _, fnames in os.walk(keep):
            for f in sorted(fnames):
                kept = os.path.join(dirpath, f)
                if f.endswith((".txt", ".tmp")) or os.path.normcase(os.path.abspath(kept)) in touched:
                    continue
                rel = os.path.relpath(kept, keep)
                stamp = read_text(kept + ".txt")
                target = target_of(path, rel)
                if os.path.isfile(target) and stamp_names(stamp, file_line(root, target)):
                    shutil.copyfile(kept, target + ".tmp")
                    replace_settled(target + ".tmp", target)
                    back.append(rel.replace(os.sep, "/"))
                os.remove(kept)
                if os.path.isfile(kept + ".txt"):
                    os.remove(kept + ".txt")
                gone += 1
        for dirpath, dirnames, fnames in os.walk(keep, topdown=False):
            if not os.listdir(dirpath):
                os.rmdir(dirpath)
        if gone and mark and not os.path.isdir(keep) and os.path.isfile(os.path.join(path, mark)):
            os.remove(os.path.join(path, mark))  # (no merged table left in this mod: no mark for the module)
        if back:
            say(f"{label}: {name}'s own {', '.join(sorted(back))} back (what it was merged with is off, gone or "
                "above it now).")


# fix-merge-seed-gone-0152 (row 2143, v0.15.1): a seed folder put in by hand (OOTRR-<seed>) was deleted, moved or made
# again while the start merge read it (fnv64 takes seconds over a large table; its second os.stat found no folder:
# "could not be merged ... [WinError 3]"). merge_lock keeps the kit's own swaps out, but not the player's Explorer or
# OOTRR's own app. The steps after it read the mods list again and went on without the folder, while the table being
# merged was left without the rows of the mods that were still there. Now each step leaves such a mod's failure to
# _main, which compares the mods with those the pass began with and merges again what is there now.
_went = set()   # (this pass: the names of the mods whose folder a step found gone)


def went_away(mods):
    """Whether a step failed because a mod it was reading ([(name, path)]) is no mod folder any more (find_mods's
    rule). Kept in _went: _main says it and merges again, so the step says nothing."""
    gone = [n for n, p in mods
            if not (os.path.isdir(os.path.join(p, "romfs")) or os.path.isdir(os.path.join(p, "exefs")))]
    _went.update(gone)
    return bool(gone)


def mods_now(root):
    """What a merge pass depends on: {name: (path, folder id)} of the mods that are on, their order. The folder
    id tells a folder deleted and made again under its name (Windows only: some Linux drives, exFAT among them,
    give one folder a new number at any time, which would merge again for nothing)."""
    def folder_id(path):
        if os.name != "nt":
            return None
        try:
            return os.stat(path).st_ino
        except OSError:
            return None
    on = mods_on(root)
    return {n: (p, folder_id(p)) for n, p in on}, [n for n, _ in on]


def mods_settled(root, quiet=1.0, most=10.0):
    """Waits until the mods stayed the same for `quiet` seconds (a delete or a copy still running), `most` at most."""
    import time
    until = time.monotonic() + most
    now = mods_now(root)
    while time.monotonic() < until:
        time.sleep(quiet)
        last, now = now, mods_now(root)
        if last == now:
            break


def merge_rows(root, romfs, say=print):
    """Player report 144/145: the puppet pack adds rows to RSDB tables (ActorInfo, GameActorInfo: CoopPuppet_*,
    CoopShot_*, ...). Longshot serves each RSDB file from the mod indexed last, like the size table, so a mod that
    ships its own copy of such a table (an OOTRR seed made with settings that change actors: ActorInfo,
    GameActorInfo, PouchActorInfo, built from the game's table) hides the pack's rows, and the game refuses every
    puppet create. For each RSDB table the pack ships, the copy of the mod that wins (our seeds too: OOTRR builds
    them from the game's tables, not the pack's) gets every row of the pack's copy that it lacks, by __RowId (its
    own rows stay: the seed's changes win; a row more than one changed takes the heap sizes they add together, HEAPS_NOTE).
    Its own copy is kept in `<mod>/_coop-rows/` with `<table>.txt`
    (`coop-rows 1` / `out <the file written>` / `in <the pack's copy>` / `rule <ROWS_RULE>` / `fit <size path>
    <size>`), so the next start
    merges again only when one of them changed, from the kept copy. `<mod>/coop-rows.txt` tells the module (coop_rando
    RowsMergedByKit) the table it serves holds the pack's rows: `coop-rows 1`, then per table `table <file name>
    <FNV-1a 64 of that table> <FNV-1a 64 of the pack's copy>`.

    Returns (tables not merged, {size path: the size the merged file needs}): merge_mods raises those entries in the
    size table the game serves, as the pack did for its own copy."""
    order, seeds = order_and_seeds(root)
    pack_path = next((p for n, p in order if is_pack(n)), None)
    if pack_path is None:
        # fix-rando-rows-not-merged-0143 (rows 1029/1030): the pack's folder is there but not on in the load order (off
        # in the list, or not in it): no table can get its rows, and the game loads none of its actors. Said, where
        # the merge before went on without a word and the module's line named a missing mark.
        folder = next((p for n, p in find_mods(root).items() if is_pack(n)), None)
        for fname in rsdb_tables_of(folder) if folder else []:
            having = [n for n, p in order if fname in rsdb_tables_of(p)]
            if having:
                say(f"Actor tables: the co-op puppet pack ({pack_dir()}) is not on in the mods list, so {having[-1]}'s "
                    f"RSDB/{fname} gets none of its rows: the other players show as fairies. Switch the pack on "
                    f"(Start Squadala does it).")
                break
    codec = Codec(romfs)
    failed, fit, marks = 0, {}, {}
    touched = set()
    for step in ("plan", "merge"):
        failed, fit, marks = 0, {}, {}
        tell = say if step == "merge" else (lambda line: None)
        if step == "merge":
            put_back_stale(root, ROWS_KEEP, lambda path, rel: os.path.join(path, *RSDB, rel), touched, say,
                           "Actor tables", ROWS_MARK)
        for fname in sorted({f for _, p in order for f in rsdb_tables_of(p)}):
            having = copies(order, lambda p: fname in rsdb_tables_of(p), seeds)
            if len(having) < 2:
                continue
            win_name, win_path = having[-1]
            pack = pack_path if any(p == pack_path for _, p in having[:-1]) else None
            # Player report 206: the rows of every other mod under the winner too (SHARED_NOTE).
            game = os.path.join(romfs, "RSDB", fname) if romfs else ""
            others = [(n, p) for n, p in having[:-1] if p != pack_path]
            if others and not os.path.isfile(game):
                tell(f"Actor tables: {win_name} and {', '.join(n for n, _ in others)} both ship RSDB/{fname}; the game "
                    f"reads {win_name}'s. Not merged without the game's own copy (--romfs): the others' rows are "
                    "missing.")
                others = []
            if pack is None and not others:
                continue
            kept = os.path.join(win_path, ROWS_KEEP, fname)
            if step == "plan":
                touched.add(os.path.normcase(os.path.abspath(kept)))
                continue
            try:
                line, need = merge_rows_one(root, codec, fname, win_name, win_path, pack, say, others, game)
            except (OSError, ValueError, KeyError, IndexError, MergeError) as e:
                if went_away([(win_name, win_path)] + others):
                    failed += 1
                    continue
                if pack is not None:
                    tell(f"Actor tables: {win_name}'s RSDB/{fname} could not be merged with the puppet pack's rows ({e}): "
                        "the other players can't be shown with it on.")
                    failed += 1
                    marks.setdefault(win_path, [])
                    # fix-merge-pack-gone-0143 (row 1098): the pack's folder was taken away under the merge (the kit's
                    # pack swaps now take this merge's lock, merge_lock). Said, and the other mods' rows under the
                    # winner still merged (they were lost with the pack's before).
                    if not os.path.isdir(pack):
                        tell(f"Actor tables: the puppet pack's folder ({pack_dir()}) went away during this merge (another "
                            "window swapped it?); start Squadala again.")
                    if others:
                        try:
                            _, need = merge_rows_one(root, codec, fname, win_name, win_path, None, say, others, game)
                        except (OSError, ValueError, KeyError, IndexError, MergeError) as e2:
                            tell(f"Actor tables: {win_name}'s RSDB/{fname} could not be merged with the rows of "
                                f"{', '.join(n for n, _ in others)} either ({e2}): their rows are missing.")
                        else:
                            if need:
                                fit[size_key(fname)] = max(fit.get(size_key(fname), 0), need)
                else:
                    tell(f"Actor tables: {win_name}'s RSDB/{fname} could not be merged with the rows of "
                        f"{', '.join(n for n, _ in others)} ({e}): their rows are missing.")
                continue
            if line is not None:
                marks.setdefault(win_path, []).append(line)
            if need:
                fit[size_key(fname)] = max(fit.get(size_key(fname), 0), need)
    for win_path, lines in marks.items():
        mark = os.path.join(win_path, ROWS_MARK)
        if lines:
            write_atomic(mark, ("\n".join([ROWS_HEAD] + lines) + "\n").encode("utf-8"))
        elif os.path.isfile(mark):
            os.remove(mark)  # (an old mark must not keep the puppets on)
    return failed, fit


def rows_stamp(root, table_path, pack_table, out_line=None, more=()):
    ins = ([pack_table] if pack_table else []) + list(more)
    return f"{ROWS_HEAD}\nout {out_line or file_line(root, table_path)}\n" + "".join(
        f"in {file_line(root, t)}\n" for t in ins) + f"rule {ROWS_RULE}\n"


# In the stamp of a merged Common layout archive: co-op's own tabs are in the - menu's strip written there (tabs_line).
# The game holds its Characters page when the menu opens without them (coop_rando.cpp LayoutsWithOurs); a stamp without
# this line promises none (the pack off or made without the tab, or its strip edit failed), so the page is not held.
STAMP_TABS = "tabs co-op"


def tabs_line(rel, entries):
    """STAMP_TABS as a stamp's line when every copy of the strip in entries ([(member, bytes)]) has the tabs, or ""."""
    if rel != pause_menu.COMMON_ARCHIVE:
        return ""
    strips = [d for n, d in entries if n == pause_menu.OVERLAY_LAYOUT]
    return STAMP_TABS + "\n" if strips and all(pause_menu.has_tabs(d) for d in strips) else ""


def stamp_holds(old, head):
    """A stamp written for exactly these files: the head, then nothing but its fit and tabs lines."""
    old = without_prev(old)
    return old is not None and old.startswith(head) and (
        old == head or old[len(head):].startswith(("fit ", STAMP_TABS + "\n")))


def same(a, b):
    """Two table entries hold the same (as the bytes they are written as)."""
    return byml.dumps([a]) == byml.dumps([b])


# Player report 206 (0.11.8: a randomizer seed and the Character Select mod, both on). Longshot serves each file from
# ONE mod, the one indexed last. Two mods that each ship their own copy of a table of entries (an RSDB table's rows,
# GameDataList's saved values, the members of a message or layout archive) therefore lose the lower mod's entries
# while its other files and its code patch still load: the seed's item actors and its changed defaults, or the
# characters' saved picks and the players' own rows. The kit merged such files only for the puppet pack. Now every
# mod under the winner counts: an entry it changed or added, told from the game's own copy, goes into the winner's
# copy where the winner left that entry as the game has it. An entry both changed stays the winner's and is named.
SHARED_NOTE = "player report 206"

# Two mods that change one actor's row (HEAPS_NOTE: the Character Select mod and an OOTRR seed both change Player_Adult
# and Player_Child in ActorInfo). The row both changed stays the nearer mod's, but its heap sizes are what the actor
# may use: Character Select's characters need about twice Link's InstanceHeapSize (and a larger
# PreActorRenderInfoHeapSize), the seed adds a little for its own changes. With the seed nearer, its row kept Link's
# sizes and the characters were short of memory. Each mod's size is the game's plus what its own change needs, and the
# actor holds both changes, so each heap size of such a row is the game's plus every mod's addition to it (the
# winner's, the pack's, the other mods': design-enhanced-enemies-shared 3, point 4; the largest one alone before). The
# pack and the Character Select mod count as one, by the larger: the pack is built with that mod's rows in its own
# (build.py character_mod_rows, character_player_rows), the same change twice (Link's heaps would grow by it twice). A
# row the game does not have, or one nobody raised, takes the largest. The other fields stay the nearer mod's. The only
# such sizes in the actor tables are these two (GameActorInfo's MaxLife or PouchActorInfo's counts are not memory).
HEAPS_NOTE = "two mods that change one actor's row"
HEAP_FIELDS = ("InstanceHeapSize", "PreActorRenderInfoHeapSize")
# (in each rows stamp: a table merged before this rule is merged again once, from its kept copy)
ROWS_RULE = "heaps added"


def holds_characters(path):
    """The mod at `path` is the Character Select mod, whose rows the pack holds too (build.py character_select_mods)."""
    try:
        with open(os.path.join(path, "characters.json"), "rb") as f:
            doc = json.loads(f.read().decode("utf-8-sig"))
    except (OSError, ValueError):
        return False
    return isinstance(doc, dict) and doc.get("mod") == "OoT Character Select"


def added_heaps(row, copies, game=None):
    """HEAPS_NOTE: `row` with each HEAP_FIELDS field it has the game's own (`game`: the game's row, or None) plus what
    each of `copies` adds to it (every changed copy of that row, the row itself among them: a list of the rows that
    are one mod's change, by their largest, per mod); without a game's size, or with nothing added, the largest of
    them. Returns (the row, a new dict when one was raised; [fields raised])."""
    out, raised = row, []
    for field in HEAP_FIELDS:
        have = _whole(row.get(field))
        if have is None:
            continue
        each = [[v for v in (_whole(r.get(field)) for r in rs) if v is not None] for rs in copies]
        sizes = [max(vs) for vs in each if vs]
        most = max(sizes, default=have)
        base = _whole(game.get(field)) if game else None
        if base is not None and most > base:
            most = base + sum(v - base for v in sizes if v > base)
        if most > have:
            if out is row:
                out = dict(row)
            old = row[field]
            out[field] = type(old)(most) if isinstance(old, byml._Num) else most
            raised.append(field)
    return out, raised


def changed_entries(theirs, games, mine, skip=()):
    """theirs / games / mine: {key: entry} of a lower mod's file, the game's own and the winner's own (SHARED_NOTE).
    Returns ({key: entry} to take, [keys both changed differently: the winner's stay])."""
    take, both = {}, []
    for k, e in theirs.items():
        if k in skip or (k in games and same(e, games[k])):
            continue
        if k not in mine or (k in games and same(mine[k], games[k])):
            take[k] = e
        elif not same(mine[k], e):
            both.append(k)
    return take, both


def size_needed(root, codec, key, new_length, copies):
    """The size the game needs for a merged file: each mod's size table entry for the copy it sized (copies: [(mod
    path, that copy's length)]), plus what the merged one is longer than it. 0 when no table names the file."""
    need = 0
    for mod_path, length in copies:
        for t in tables_of(mod_path):
            try:
                entry = load_table(codec, mod_path, t, root).get(key)
            except (OSError, ValueError, MergeError):
                entry = None
            if entry is not None:
                need = max(need, entry + max(0, new_length - length))
    return need


def merge_rows_one(root, codec, fname, win_name, win_path, pack_path, say, others=(), game=""):
    """Merges one table: the pack's rows (pack_path, or None) and the changed rows of the other mods under the winner
    (others [(name, path)] in load order, told from the game's own copy `game`). Returns (the mark's line, or None
    without the pack; the size the written file needs or 0)."""
    table_path = os.path.join(win_path, *RSDB, fname)
    pack_table = os.path.join(pack_path, *RSDB, fname) if pack_path else None
    more = [os.path.join(p, *RSDB, fname) for _, p in others]
    whose = " and ".join((["the puppet pack's"] if pack_path else []) + [f"{n}'s" for n, _ in others])
    keep = os.path.join(win_path, ROWS_KEEP)
    orig_path = os.path.join(keep, fname)
    stamp_path = orig_path + ".txt"
    old = read_text(stamp_path)
    head = rows_stamp(root, table_path, pack_table, more=more)
    if stamp_holds(old, head):
        need = next((int(l.split()[2]) for l in old.split("\n") if l.startswith("fit ") and len(l.split()) == 3), 0)
        say(f"Actor tables: {win_name}'s RSDB/{fname} has {whose} rows already (merged at an earlier start).")
        return (f"table {fname} {fnv64(table_path)[0]} {fnv64(pack_table)[0]}" if pack_path else None), need
    ours = stamp_names(old, file_line(root, table_path)) and os.path.isfile(orig_path)
    if not ours:  # (the mod's own table: a new seed put there, or the first start with it)
        os.makedirs(keep, exist_ok=True)
        shutil.copyfile(table_path, orig_path + ".tmp")
        replace_settled(orig_path + ".tmp", orig_path)
    orig_raw, orig_data = read_kept(codec, root, "Actor tables", win_name, table_path, orig_path, stamp_path, ours, say)
    pack_raw = pack_data = b""
    if pack_table:
        with open(pack_table, "rb") as f:
            pack_raw = f.read()
        pack_data = unpack_named(codec, pack_raw, mod_label(root, pack_table, "the puppet pack's"))
    # pvp-cursor: the tag table (Tag.Product: the _Pvp actors' LockOnCursorAsEnemy, tag_table.py) is no list of rows;
    # as rows keyed by their full path it merges as the others, and is written back as a tag table.
    tags = tag_table.is_tag_table(fname)
    parse = tag_table.merge_rows if tags else rows_of
    tag_lists = []
    rows = parse(orig_data)
    if tags:
        tag_lists.append(tag_table.tag_list(orig_data))
    have = {row_id(r) for r in rows}
    pack_rows = parse(pack_data) if pack_table else []
    if tags and pack_table:
        tag_lists.append(tag_table.tag_list(pack_data))
    added = [r for r in pack_rows if row_id(r) not in have]
    taken, both, lengths = {}, [], []
    games = {}
    if os.path.isfile(game):
        with open(game, "rb") as f:
            games = {row_id(r): r for r in parse(unpack_named(codec, f.read(), game_label(game)))}
    # The pack's changed rows of the game's own (UIScreen's Title_00 with Common added to its archives): taken where
    # the winner's row is still the game's own, as another mod's changed row is.
    mine = {row_id(r): r for r in rows}
    # Every mod's changed copy of each row, told from the game's own (HEAPS_NOTE): {row: {whose change: [its copies]}}.
    copies = {}

    def changed_copies(theirs, whose_change, skip=()):
        for k, r in theirs.items():
            if k not in skip and (k not in games or not same(r, games[k])):
                copies.setdefault(k, {}).setdefault(whose_change, []).append(r)

    def change_of(name, path):   # ("": the pack's and Character Select's, one change)
        return "" if is_pack(name) or holds_characters(path) else path

    if games:
        changed_copies(mine, change_of(win_name, win_path))
        changed_copies({row_id(r): r for r in pack_rows}, "")
        take, b = changed_entries({row_id(r): r for r in pack_rows if row_id(r) in games}, games, mine)
        both += b
        taken.update(take)
    # The other mods' rows (SHARED_NOTE): the mod nearer the winner first, so its row is taken where two changed one.
    if others:
        for (n, p), t in reversed(list(zip(others, more))):
            their_data = read_named(codec, t, mod_label(root, t, f"{n}'s"))
            if tags:
                tag_lists.append(tag_table.tag_list(their_data))
            lengths.append((p, len(their_data)))
            theirs = {row_id(r): r for r in parse(their_data)}
            take, b = changed_entries(theirs, games, mine, skip={row_id(r) for r in added})
            changed_copies(theirs, change_of(n, p), skip={row_id(r) for r in added})
            both += [k for k in b if k not in both]
            for k, r in take.items():
                taken.setdefault(k, r)
    by_id = {row_id(r): r for r in rows + added}
    by_id.update(taken)
    raised = []
    for k, rs in copies.items():
        if sum(map(len, rs.values())) > 1 and k in by_id:
            by_id[k], fields = added_heaps(by_id[k], list(rs.values()), games.get(k))
            if fields:
                raised.append(k)
    if added or taken or raised:
        # (sorted by the key's bytes, as the game's own tables are: __RowId, or Name in UIScreen)
        merged = [by_id[k] for k in sorted(by_id, key=lambda s: s.encode("utf-8"))]
        new_data = tag_table.merge_dumps(merged, tag_lists) if tags else byml.dumps(merged)
        data = codec.pack(new_data, orig_raw)
    else:
        new_data, data = orig_data, orig_raw
    # The size the game needs for it: as the pack sized its own copy (build.py: the game's entry plus the bytes it
    # grew, plus a margin), plus the bytes this one is longer than the pack's; and as the mod sized its own.
    key = size_key(fname)
    need = size_needed(root, codec, key, len(new_data),
                       ([(pack_path, len(pack_data))] if pack_path else []) + [(win_path, len(orig_data))] + lengths)
    rel = os.path.relpath(table_path, root).replace(os.sep, "/")
    stamp = rows_stamp(root, table_path, pack_table, f"{rel} {len(data)} {fnv64_bytes(data)}", more)
    if need:
        stamp += f"fit {key} {need}\n"
    stamp += prev_line(root, table_path, ours)
    # The stamp before the table, as merge_one: stopped in between, the original is never a merged table.
    write_atomic(stamp_path, stamp.encode("utf-8"))
    write_atomic(table_path, data)
    say(f"Actor tables: the game reads {win_name}'s RSDB/{fname}; merged in {whose} rows ({len(added) + len(taken)} "
        f"added). Its own copy is kept in {win_name}/{ROWS_KEEP} (merge_tables.py --undo puts it back)."
        + (f" {win_name} changed {', '.join(sorted(both))} too: its own kept." if both else "")
        + (f" More than one changed {', '.join(sorted(raised))}: the heap sizes they add put together." if raised else ""))
    return (f"table {fname} {fnv64_bytes(data)} {fnv64_bytes(pack_raw)}" if pack_path else None), need


def merge_category(win, game, theirs):
    """Row 356: the layout category table (CATEGORY_FILE: {category: [layout name]}) the winner ships, with every name
    another copy (theirs, the nearer mod first, the pack last) added to a category the game's own lacks, placed as
    coop_talk.add_category places one (before the first greater name, case ignored). Returns (bytes, [added
    "category/name"]); the winner's bytes as they are when nothing is added."""
    w, g = byml.loads(win), byml.loads(game)
    if not isinstance(w, dict) or not isinstance(g, dict):
        raise MergeError("the layout category table is not a table of names")
    added = []
    for data in theirs:
        t = byml.loads(data)
        if not isinstance(t, dict):
            raise MergeError("the layout category table is not a table of names")
        for cat, names in t.items():
            if not isinstance(names, list):
                continue
            had = set(g.get(cat) or [])
            mine = w.setdefault(cat, [])
            if not isinstance(mine, list):
                raise MergeError(f"the winner's {cat} is not a list of names")
            for n in names:
                if n in had or n in mine:
                    continue
                at = next((i for i, m in enumerate(mine) if str(m).lower() > str(n).lower()), len(mine))
                mine.insert(at, n)
                added.append(f"{cat}/{n}")
    if not added:
        return win, []
    return byml.dumps(w, big=win[:2] == b"BY"), added


def is_barslist(rel):
    """The game's sound list table (BARSLIST_RE)."""
    return bool(BARSLIST_RE.match(rel))


def barslist_files(mod_path):
    """The sound list tables a mod ships (romfs paths with '/'), [] when none."""
    d = os.path.join(mod_path, "romfs", *BARSLIST_DIR.split("/"))
    return [f"{BARSLIST_DIR}/{n}" for n in files_in(d) if is_barslist(f"{BARSLIST_DIR}/{n}")]


def is_sequence(rel):
    """A menu's sequence file (SEQUENCE_DIR)."""
    return rel.startswith(SEQUENCE_DIR + "/") and rel.count("/") == 1 and rel.endswith(SEQUENCE_TAIL)


def sequence_files(mod_path):
    """The menus' sequence files a mod ships (romfs paths with '/'), [] when none."""
    d = os.path.join(mod_path, "romfs", SEQUENCE_DIR)
    return [f"{SEQUENCE_DIR}/{n}" for n in files_in(d) if n.endswith(SEQUENCE_TAIL)]


def files_in(d):
    """The names of the files in folder `d` (sorted; [] when it cannot be listed): one listing, where os.listdir and an
    os.path.isfile for each name asked Windows once more for every file (speed-game-boot-0144)."""
    try:
        with os.scandir(d) as it:
            return sorted(e.name for e in it if _is_file(e))
    except OSError:
        return []


def _is_file(entry):
    try:
        return entry.is_file()
    except OSError:
        return False


def merge_barslist(win, game, theirs, pack_last=False):
    """fix-puppet-voices-0144: the sound list table (BARSLIST_RE: {section: {list name: list}}, BarslistTable and
    LargeBars) the winner ships, with the lists of the other copies (theirs, the nearer mod first, the pack last when
    pack_last). A list a copy has as the game has it, or as the winner has it, is skipped. The pack's list goes in
    whatever the winner has (the puppets' own voice lists, made from the mod's); another mod's only where the winner has
    none or the game's, and the nearer mod's first. Returns (bytes, ["section/name" put in]); the winner's bytes as they
    are when nothing is put in."""
    w, g = byml.loads(win), byml.loads(game)
    if not isinstance(w, dict) or not isinstance(g, dict):
        raise MergeError("the sound list table is not a table")
    put, taken = [], set()
    for i, data in enumerate(theirs):
        pack = pack_last and i == len(theirs) - 1
        t = byml.loads(data)
        if not isinstance(t, dict):
            raise MergeError("the sound list table is not a table")
        for section, lists in t.items():
            if not isinstance(lists, dict):
                continue
            games = g.get(section) if isinstance(g.get(section), dict) else {}
            mine = w.setdefault(section, {})
            if not isinstance(mine, dict):
                raise MergeError(f"the winner's {section} is not a table")
            for name, value in lists.items():
                if (name in games and same(value, games[name])) or (name in mine and same(value, mine[name])):
                    continue
                key = f"{section}/{name}"
                if not pack and (key in taken or (name in mine and not (name in games and same(mine[name], games[name])))):
                    continue   # (a nearer mod gave it, or the winner changed it: the winner's)
                mine[name] = copy.deepcopy(value)
                taken.add(key)
                if key not in put:
                    put.append(key)
    if not put:
        return win, []
    return byml.dumps(w, big=win[:2] == b"BY"), put


def mod_original(mod_path, rel):
    """The mod's own copy of `rel` as it shipped it: the copy merge_members kept in `_coop-archives` while the file
    in the mod is the one this tool wrote there (the stamp's `out` or `prev` line has its length and hash), else
    the file itself. The pack reads the mod's sound list table through this (build.py character_voices), so the merge
    written into the mod is never taken for the mod's own."""
    path = os.path.join(mod_path, "romfs", *rel.split("/"))
    kept = os.path.join(mod_path, MEMBERS_KEEP, *rel.split("/"))
    stamp = read_text(kept + ".txt")
    if stamp is None or not os.path.isfile(kept) or not os.path.isfile(path):
        return path
    h, n = fnv64(path)
    lines = stamp.split("\n")
    if any(l.startswith(("out ", "prev ")) and l.endswith(f" {n} {h}") for l in lines[1:]):
        return kept
    return path


_GONE = object()   # (merge_params: a key a copy does not have)


def merge_params(game, winner, other):
    """Row 519 (PLAYER_PACKS note): one BYML file both mods changed (`winner`, `other`: their bytes; `game`: the game's
    own), merged field by field against the game's copy as changed_entries does for table rows: a field (a key of a
    table, an item of lists of one length, at any depth) only `other` changed is taken from it, one only the winner
    changed stays the winner's. Returns (bytes, [paths of fields both changed differently: the winner's kept]); the
    winner's bytes as they are when nothing of `other` is taken. Raises byml.BymlError (or the parser's errors) for a
    file that is not BYML."""
    g, w, o = byml.loads(game), byml.loads(winner), byml.loads(other)
    clash, took = [], []

    def eq(a, b):
        if a is _GONE or b is _GONE:
            return a is b
        return same(a, b)

    def walk(gv, wv, ov, path):
        if eq(ov, gv) or eq(wv, ov):
            return wv
        if eq(wv, gv):
            took.append(path)
            return ov
        if all(isinstance(v, dict) for v in (gv, wv, ov)) and type(wv) is type(ov):
            out = type(wv)()
            for k in list(wv) + [k for k in ov if k not in wv]:
                v = walk(gv.get(k, _GONE), wv.get(k, _GONE), ov.get(k, _GONE), f"{path}/{k}")
                if v is not _GONE:
                    out[k] = v
            return out
        if all(isinstance(v, list) for v in (gv, wv, ov)) and len(gv) == len(wv) == len(ov):
            return [walk(gv[i], wv[i], ov[i], f"{path}/{i}") for i in range(len(wv))]
        clash.append(path or "/")
        return wv

    merged = walk(g, w, o, "")
    if not took:
        return winner, clash
    big = winner[:2] == b"BY"
    version = struct.unpack_from(">H" if big else "<H", winner, 2)[0]
    return byml.dumps(merged, version=version, big=big), clash


def ships_snail_layout(root, codec, mod_path):
    """Whether this mod is Character Select (PLAYER_PACKS note): one of its own layout archives
    (romfs/UI/Layout2Archive/*.blarc.zs, read as the mod shipped it: original_of) holds his Customize layout
    (SNAIL_LAYOUT). A seed whose Common this tool gave his layout is not: its own copy is the one read."""
    folder = os.path.join(mod_path, "romfs", "UI", "Layout2Archive")
    try:
        names = sorted(os.listdir(folder))
    except OSError:
        return False
    for n in names:
        if not n.endswith(".blarc.zs"):
            continue
        try:
            with open(original_of(root, mod_path, f"UI/Layout2Archive/{n}"), "rb") as f:
                members = sarc.read_entries(codec.unpack(f.read()))
        except (OSError, ValueError, KeyError, IndexError, struct.error):   # (zs.ZsError is a ValueError)
            continue
        if any(m == SNAIL_LAYOUT for m, _ in members):
            return True
    return False


def _members(data):
    """{name: [bytes, ...]} of a SARC (a name more than once kept in order), and its entries in order."""
    entries = sarc.read_entries(data)
    out = {}
    for n, d in entries:
        out.setdefault(n, []).append(bytes(d))
    return out, entries


def menus_first(files):
    """fix-rc-menu-tabs-0141 (owner, 0.14.1 rc: the - menu opened on the Map with no Map tab, and L never reached
    Characters): the game's start merge (coop_start_merge_module.cpp) is cut at its time limit, and the layout archives
    and the layout category table came after all seventeen Mals archives, so a cut start left the pack's MenuOverlay_00
    (no Character Select header: the strip's slot 3, the Map, hidden) and no Common stamp (the Characters page held).
    The UI files (and the menus' small sequence files) go first, in their own order; then the sound list table (fix-puppet-voices-0144: one small table, the
    other players' voices); the rest keep theirs."""
    return sorted(files, key=lambda rel: 0 if rel.startswith("UI/") or is_sequence(rel) else 1 if is_barslist(rel) else 2)


def merge_members(root, romfs, say=print):
    with tree_index():   # (speed-game-boot-0144: the mods' files from one listing each)
        return _merge_members(root, romfs, say)


def _merge_members(root, romfs, say=print):
    """The pack's menu archives (build.py --title-rows / --pause-tab: each language's Mals archive, the Title and Common
    layout archives) where another mod ships the same file and wins it (the Character Select mod: Mals/USen, Mals/EUen,
    UI/Layout2Archive/Common, for its own page, picker and header). Longshot serves the winner's whole file, so the
    pack's members (its texts, MenuOverlay_00, PlusMenu_00) were lost. The winner's copy gets every member the pack
    changed from the game's own archive (romfs) where the winner left that member as the game has it; a member both
    changed gets the pack's edit made on the mod's copy (pack_edit), whichever of the two wins (fix-map-tab-missing-0142:
    the pack winning too), else stays the winner's and is named. Its own copy is kept in
    `<mod>/_coop-archives/<path>` with `<path>.txt` (`coop-members 9` / `out <the file written>` / `in <the pack's
    copy>` / `fit <size path> <size>` / STAMP_TABS), so the next start merges again only when one of them changed, from the kept
    copy; --undo puts it back. Needs the game's romfs (to tell which member changed); without it nothing is merged.
    Texture archives two mods ship go to merge_textures_one (TEXTURES_NOTE), kept and stamped in the same place.

    Returns (archives not merged, {size path: the size the merged file needs})."""
    order, seeds = order_and_seeds(root)
    pack_path = next((p for n, p in order if is_pack(n)), None)
    # (the pack's menu lists also hold RSDB/UIScreen, which merge_rows merges by row: archives and the layout
    # category table only here)
    files = [rel for rel in menu_files(pack_path)
             if (rel.endswith(ARCHIVE_TAILS) or rel == CATEGORY_FILE)
             and tree_has(os.path.join(pack_path, "romfs"), rel)] if pack_path else []
    # Row 419: the pack's liftable Player_Child pack (PACK_ARCHIVES), when the pack ships it.
    files += [rel for rel in PACK_ARCHIVES if pack_path and rel not in files
              and tree_has(os.path.join(pack_path, "romfs"), rel)]
    # The archives two other mods share too (SHARED_NOTE: a seed's and the Character Select mod's messages).
    files += sorted({rel for _, p in order for rel in archives_of(p)} - set(files))
    if CATEGORY_FILE not in files and any(tree_has(os.path.join(p, "romfs"), CATEGORY_FILE) for _, p in order):
        files.append(CATEGORY_FILE)
    # fix-puppet-voices-0144: the pack's sound list table (each puppet's own voice list), where another mod wins it.
    files += [rel for rel in (barslist_files(pack_path) if pack_path else []) if rel not in files]
    # fix-ootrr-menu-3: the menus' sequence files, the pack's (co-op's own Characters tab) and every mod's.
    files += sorted({rel for _, p in order for rel in sequence_files(p)} - set(files))
    files = menus_first(files)
    codec = Codec(romfs)
    failed, fit = 0, {}
    touched = set()
    for step in ("plan", "merge"):
        failed, fit = 0, {}
        tell = say if step == "merge" else (lambda line: None)
        if step == "merge":
            put_back_stale(root, MEMBERS_KEEP, lambda path, rel: os.path.join(path, "romfs", rel), touched,
                           say, "Menus")
        for rel in files:
            real = copies(order, lambda p: tree_has(os.path.join(p, "romfs"), rel), seeds)
            if (real and between_mods_only(rel) and pack_path is not None
                    and not (rel in MODEL_ARCHIVES and pack_ships(pack_path, rel))):
                # (ACTOR_PACKS_NOTE, TEXTURES_NOTE: between the other mods only. The puppet pack's own copies stay as
                # they were: served when it wins one, else the winner's whole)
                if real[-1][1] == pack_path:
                    continue
                real = [(n, p) for n, p in real if p != pack_path]
            if not real:
                continue
            win_name, win_path = real[-1]
            # Row 224: a mod that ships this language's messages only in English (Character Select: USen and EUen)
            # gives its English messages to every other language (stand_in), so its labels are not lost there.
            # (in load order, the winner last: a mod above it without this file is the nearest)
            having = copies([(n, p) for n, p in order if p != win_path and (
                (n, p) in real or (p != pack_path and stand_in(p, rel, romfs)))] + [(win_name, win_path)],
                            lambda p: True, seeds)
            if len(having) < 2:
                continue
            pack = pack_path if any(p == pack_path for _, p in having[:-1]) else None
            others = [(n, p) for n, p in having[:-1] if p != pack_path]
            names = ", ".join(n for n, _ in others)
            game = os.path.join(romfs, *rel.split("/")) if romfs else ""
            if not os.path.isfile(game):
                if pack is not None:
                    tell(f"{area_of(rel)}: {win_name} ships {rel} too and wins it; not merged without the game's own copy "
                        f"(--romfs): {lost_with(rel)}")
                    failed += 1
                else:
                    tell(f"{area_of(rel)}: {win_name} and {names} both ship {rel}; the game reads {win_name}'s. Not merged without "
                        "the game's own copy (--romfs): the others' changes are missing.")
                continue
            kept = os.path.join(win_path, MEMBERS_KEEP, *rel.split("/"))
            if step == "plan":
                touched.add(os.path.normcase(os.path.abspath(kept)))
                continue
            try:
                need = (merge_textures_one(root, codec, rel, win_name, win_path, game, say, others)
                        if is_texture_archive(rel) else
                        merge_members_one(root, codec, rel, win_name, win_path, pack, game, say, others,
                                          pack_wins=win_path == pack_path))
            except (OSError, ValueError, KeyError, IndexError, MergeError, sarc.SarcError) as e:
                if went_away(having):
                    failed += 1
                    continue
                if pack is not None:
                    tell(f"{area_of(rel)}: {win_name}'s {rel} could not be merged with the puppet pack's ({e}): "
                        f"{lost_with(rel)}")
                    failed += 1
                else:
                    if isinstance(e, DamagedFile):   # (fix-merge-damaged-zs-0144: the line names the damaged file)
                        tell(f"{area_of(rel)}: {win_name}'s {rel} not merged with what {names} changed: {e}. Their changes "
                            "are missing until that file is whole again (a new copy of it: the mod's or the game dump's).")
                    else:
                        tell(f"{area_of(rel)}: {win_name}'s {rel} could not be merged with what {names} changed ({e}): their "
                            "changes are missing.")
                continue
            if need:
                k = rel[:-3] if rel.endswith(".zs") else rel
                fit[k] = max(fit.get(k, 0), need)
    return failed, fit


# 0.11.9 (the owner: co-op's customization in place of Character Select's, his screen kept): the module writes co-op's
# words into his Customize screen's texts (hookshot/src/coop_snail_custom.h), each through a placeholder message of its
# own in his screen's message file, as the pack's own Coop_Live_NN in LayoutMsg/PlusMenu_00 (the text box keeps a
# pointer to its text, so each text needs storage of its own): 13 (the title, six labels, six values), 64 dots each.
SNAIL_MSG = "LayoutMsg/CharacterCustomize_00.msbt"
SNAIL_SLOTS = 13
SNAIL_PLACEHOLDER = "." * 64


def add_snail_placeholders(entries):
    """(entries with the placeholders in his Customize screen's message file and his picker's names readable,
    whether one changed)."""
    labels = {"Coop_Custom_%02d" % i: SNAIL_PLACEHOLDER for i in range(SNAIL_SLOTS)}
    out, changed = [], False
    for n, d in entries:
        if n == SNAIL_MSG:
            d2 = ui_pack.add_labels(d, labels, replace=True)
            changed = changed or d2 != d
            d = d2
        elif n == charsel_names.PICKER_MSG:
            # (menu-customize-01113: his picker's model ids, "Gerudo_GEN_002", as readable names; charsel_names.py)
            d2 = charsel_names.tidy_picker(d)
            changed = changed or d2 != d
            d = d2
        out.append((n, d))
    return out, changed


# menu-customize-01113 (lane A's ask: "keep the words out of the title once the icons show"): his Customize screen's
# keys as the game shows keys, in its footer's guide-key part (PaGuideKey_00: its words, then the button letter in the
# button-icon font External_00, docs/game-ui.md "Button letters"); button letters drawn in his title's words pane are
# empty boxes, so the title said "Y: page  A: Fine-tune" in words. Two copies of that part go into his layout
# (CharacterCustomize_00, under its RootPane: a copy is a last pane, and only the root's subtree reaches the last one;
# his N_Custom_00 ends before his overlay and message panes) on the footer's line, left of the game's own "Back"
# (its icon at x 1794, its words from x 1629; each copy has room for about twelve letters), stored hidden: the module
# shows each one while its key does something (hookshot/src/coop_snail_custom.h Driver::Keys) and hides both when his
# screen is left (they are not under his open/close panes). Their words and button
# letters are messages of his file ("<part>-<pane>", as his Pa_MarkL_00-T_Icon_00), English as his own.
SNAIL_LAYOUT = "CharacterCustomize_00.buil"
SNAIL_KEY_SOURCE = "Pa_MarkL_00"      # (his ZL key beside a value: a part, x -300 under N_Mark_00, scale 0.7)
SNAIL_KEY_PARENT = "RootPane"         # (at 0, 0)
SNAIL_KEY_LAYOUT = "PaGuideKey_00"
SNAIL_KEY_SIZE = (200.0, 200.0)       # (MenuOverlay_00's Pa_Guide_NN)
SNAIL_KEY_Y = -1018.0                 # (the footer's guide line: MenuOverlay_00 A_FirstGuide_00)
# (name, icon centre x, button letter, words)
SNAIL_KEYS = (("Pa_CoopKeyY_00", 1510.0, "\ue043", "Next page"),
              ("Pa_CoopKeyA_00", 1050.0, "\ue040", "Fine-tune"))


def add_snail_keys(entries):
    """(entries with co-op's key parts in his Customize layout and their messages in his message file, whether one
    changed). A layout or file that has them already is left as it is."""
    out, changed = [], False
    for n, d in entries:
        if n == SNAIL_LAYOUT:
            panes, _ = ui_pack.read_layout(d)
            names = {p.name for p in panes}
            if SNAIL_KEY_SOURCE in names and SNAIL_KEY_PARENT in names and SNAIL_KEYS[0][0] not in names:
                source_x, source_y = pause_menu._xy(d, SNAIL_KEY_SOURCE)
                d = ui_pack.clone_parts(d, [ui_pack.Copy(SNAIL_KEY_SOURCE, name, (x - source_x, SNAIL_KEY_Y - source_y),
                                                         parent=SNAIL_KEY_PARENT, hidden=True, part_layout=SNAIL_KEY_LAYOUT,
                                                         size=SNAIL_KEY_SIZE, scale=(1.0, 1.0))
                                            for name, x, _, _ in SNAIL_KEYS])
                changed = True
        elif n == SNAIL_MSG:
            labels = {}
            for name, _, icon, words in SNAIL_KEYS:
                labels[name + "-T_Icon_00"] = icon
                labels[name + "-T_Guide_00"] = words
            d2 = ui_pack.add_labels(d, labels, replace=True)
            changed = changed or d2 != d
            d = d2
        out.append((n, d))
    return out, changed


def pack_edit(rel, name, theirs, ours=None, pack=()):
    """The pack's own change of member `name` of archive `rel` made again on the winner's copies (theirs: {name:
    [bytes]}), when both changed it: [bytes] or None (no such edit: the winner's is kept). `ours`: the pack's own
    copies of that member ([bytes], or None). `pack`: the names of all the pack's members. 0.11.9, lane R1: Character
    Select and the pack both change MenuOverlay_00.buil (the - menu's strip); keeping his alone lost co-op's tabs. The
    pause menu's layouts get pause_menu's edits on his copy (his panes kept, ours added); a message file gets co-op's
    labels (strings/<language>) added to his. Raises ui_pack.UiPackError (or the parsers' errors) when it cannot.
    Row 511 G3 (ii): the real Player_Child pack's ActorParam (PACK_ARCHIVES) that a seed changed too (OOTRR writes Link's
    packs): the pack's Components.LiftableRef goes on the winner's ActorParam, every key of his kept, and so does the
    ModelInfoRef of the installed model you wear (MODEL_ARCHIVES too)."""
    if rel in PACK_ARCHIVES + MODEL_ARCHIVES and name == player_actor_param(rel):
        mine = (ours or [None])[0]
        refs = {"LiftableRef": liftable_ref_of(mine) if rel in PACK_ARCHIVES else None,
                "ModelInfoRef": worn_model_ref_of(mine)}
        refs = {k: v for k, v in refs.items() if v is not None}
        if not refs:
            return None   # (a pack without them: before row 419, no model worn)
        out = []
        for d in theirs[name]:
            doc = byml.loads(d)
            if not isinstance(doc, dict):
                raise ValueError(f"{name} is not a table")
            comps = doc.get("Components")
            if comps is None:
                comps = doc["Components"] = {}
            if not isinstance(comps, dict):
                raise ValueError(f"{name}'s Components is not a table")
            comps.update(refs)
            out.append(byml.dumps(doc))
        return out
    if rel == pause_menu.COMMON_ARCHIVE:
        if name == pause_menu.OVERLAY_LAYOUT:
            pages = theirs.get(pause_menu.PAGES_LAYOUT) or []
            if not pages:
                raise ui_pack.UiPackError("no %s to place the - menu's page by" % pause_menu.PAGES_LAYOUT)
            place, size = pause_menu.shown_page(pages[0])
            edit = lambda d: pause_menu.add_guide_key(pause_menu.add_minus_page(pause_menu.add_tab(d), place, size))
        elif name == pause_menu.SYSTEM_LAYOUT:
            # (P1: the same frame as the pack's own build, from the winner's pages and controller picture)
            pages = theirs.get(pause_menu.PAGES_LAYOUT) or []
            controllers = theirs.get(pause_menu.CARD_LAYOUT) or []
            if not pages or not controllers:
                raise ui_pack.UiPackError("no %s / %s to build the - page's frame from"
                                          % (pause_menu.PAGES_LAYOUT, pause_menu.CARD_LAYOUT))
            edit = lambda d: pause_menu.frame_layout(d, pages[0], controllers[0])
        elif name == party_hud.LAYOUT:
            # (a seed with panes of its own on the HUD: the other players' hearts go on its copy)
            # (the health bars show a layout of the pack's own, party_hud.RED_BAR: only with a pack that has it. A
            # party_hud without RED_BAR adds no bars)
            bar = getattr(party_hud, "RED_BAR", None)
            edit = party_hud.add_party if bar is None else (lambda d: party_hud.add_party(d, bar + ".buil" in pack))
        else:
            return None
        return [edit(d) for d in theirs[name]]
    # A randomizer seed (OOTRR 0.8: its Randomizer line in the title logo, Logo_USEU_0p, which Title_00.buil points
    # at) and the pack both change the title layout; the seed's alone lost co-op's title rows (compat-0119). The title
    # menu's rows go on the winner's copy, and its rows' texts on a Title_00.msbt the winner changed too.
    if rel == title_menu.TITLE_ARCHIVE:
        if name != title_menu.TITLE_LAYOUT:
            return None
        # (the footer keys only when the pack's own title has them: then its KEY_LAYOUT copies, a member only the pack
        # has, are carried into the winner's archive too)
        keys = title_menu.has_keys((ours or [None])[0])
        edit = (lambda d: title_menu.add_keys(title_menu.add_menu(d))) if keys else title_menu.add_menu
        return [edit(d) for d in theirs[name]]
    if rel.startswith("Mals/") and name == title_menu.MSG_FILE:
        guide = (theirs.get(title_menu.GUIDE_MSG) or [None])[0]
        return [title_menu.add_rows(d, title_menu.rows_for(rel, guide)) for d in theirs[name]]
    if rel.startswith("Mals/") and name.endswith(".msbt"):
        ours = ui_pack.load_strings(ui_pack.language_of(rel)).get(name)
        if not ours:
            return None
        if name == pause_menu.PAGES_MSG:   # (another mod's System button keeps its words: ours is the next name)
            ours = pause_menu.button_labels(ours)
            return [ui_pack.add_labels(d, {k: v for k, v in ours.items() if k not in pause_menu.BUTTON_LABELS
                                           or k not in ui_pack.read_msbt(d)[2]}, replace=True) for d in theirs[name]]
        return [ui_pack.add_labels(d, ours, replace=True) for d in theirs[name]]
    return None


ARCHIVE_DIRS = (("Mals",), ("UI", "Layout2Archive"))
ARCHIVE_TAILS = (".sarc.zs", ".blarc.zs")
# Row 419 (native carry): the pack's real Player_Child pack has Ruto's LiftableRef (build.py write_player_liftable), so
# the game's own Lifter lifts and throws a real Link. The Character Select mod ships its own Player_Child pack and wins
# it (loaded after the pack: owner rc11 hookshot_log-A 4062), so without this the game read his pack and no Link was
# liftable. merge_members gives the winner's copy the pack's changed members (the ActorParam's LiftableRef, the
# LiftableParam file) where the winner left them as the game has them (his changes are cloth, controller and
# animation params: both kept), as for the menu archives.
# build-carry-any-age-0144 (owner 2026-12-14: every age carries every age): Player_Adult's pack the same way.
PACK_ARCHIVES = ("Pack/Actor/Player_Child.pack.zs", "Pack/Actor/Player_Adult.pack.zs")
LIFT_NOTE = "other players cannot carry this Link"
# fix-custom-model-pause-preview-0152: the pause menu's Link (PouchPlayer_<Age>), in the pack only while you wear an
# installed model (kit-paths.ps1 Set-KitSelfModel). Character Select ships both packs too and wins them, so his copy gets
# the pack's ModelInfo as PACK_ARCHIVES' does for the Link in the world; else the menu showed Link and the world the model.
MODEL_ARCHIVES = ("Pack/Actor/PouchPlayer_Child.pack.zs", "Pack/Actor/PouchPlayer_Adult.pack.zs")
WORN_MODEL_INFO = "Component/ModelInfo/CoopSkin_"   # (coop_models.model_info_path)


def pack_ships(pack_path, rel):
    return pack_path is not None and tree_has(os.path.join(pack_path, "romfs"), rel)


def worn_model_ref_of(data):
    """The ActorParam's Components.ModelInfoRef when it names an installed model's ModelInfo (WORN_MODEL_INFO), or None."""
    if data is None:
        return None
    try:
        doc = byml.loads(data)
    except Exception:   # (any parse error: no ref read)
        return None
    comps = doc.get("Components") if isinstance(doc, dict) else None
    ref = comps.get("ModelInfoRef") if isinstance(comps, dict) else None
    return ref if isinstance(ref, str) and ref.lstrip("?").startswith(WORN_MODEL_INFO) else None


def pack_actor(rel):
    """The actor a PACK_ARCHIVES pack is: Pack/Actor/Player_Adult.pack.zs -> Player_Adult."""
    return rel.rsplit("/", 1)[-1][:-len(ACTOR_PACK_TAIL)]


def player_actor_param(rel):
    """The ActorParam member of a PACK_ARCHIVES pack (build.py actor_param_path)."""
    return f"Actor/{pack_actor(rel)}.engine__actor__ActorParam.bgyml"


def liftable_ref_of(data):
    """The ActorParam's Components.LiftableRef (a str), or None (none, or not a byml table)."""
    if data is None:
        return None
    try:
        doc = byml.loads(data)
    except Exception:   # (any parse error: no ref read)
        return None
    comps = doc.get("Components") if isinstance(doc, dict) else None
    ref = comps.get("LiftableRef") if isinstance(comps, dict) else None
    return ref if isinstance(ref, str) and ref else None


def liftable_member(ref):
    """`?Component/X.bgyml` or `Work/Component/X.gyml` -> the member path (build.py ref_to_member)."""
    p = ref[1:] if ref.startswith("?") else ref
    if p.startswith("Work/"):
        p = p[5:]
        if p.endswith(".gyml"):
            p = p[:-5] + ".bgyml"
    return p


def player_liftable(codec, path, rel):
    """Row 511 G3 (i): whether the served PACK_ARCHIVES pack at `path` gives Link his Liftable: True (its ActorParam has
    a LiftableRef and the member it names is in the pack), False (not), None (no ActorParam member of that name, or
    not readable: no check). husky 0.13.4: a seed's Player_Child was served without it and every carry of that Link
    failed (design-fix-511 E1 cause 2)."""
    try:
        with open(path, "rb") as f:
            members, _ = _members(codec.unpack(f.read()))
    except Exception:   # (a file another tool is writing, a format this one does not read: no check)
        return None
    ap = members.get(player_actor_param(rel))
    if not ap:
        return None
    ref = liftable_ref_of(ap[0])
    return ref is not None and liftable_member(ref) in members
def own_pack_file(pack_file, orig_path, pack_wins):
    """fix-lift-pack-wins-charsel-0143: the pack's own copy of a PACK_ARCHIVES pack: its file when another mod wins
    it, the kept copy (the pack's file as shipped) when the pack wins it, or None (not kept yet)."""
    if pack_file is not None:
        return pack_file
    return orig_path if pack_wins and os.path.isfile(orig_path) else None


def give_liftable(rel, out, own):
    """fix-lift-pack-wins-charsel-0143: the merged PACK_ARCHIVES pack's entries `out` [(name, bytes)] with the pack's own
    LiftableRef (own: the pack's members {name: [bytes]}) on its ActorParam, every other key kept (pack_edit), and
    the LiftableParam member it names (from the pack) when missing. Returns (entries, whether one changed); as they
    are when the pack has no ref (before row 419) or the merged pack has no ActorParam. Raises as pack_edit."""
    ap = player_actor_param(rel)
    ref = liftable_ref_of((own.get(ap) or [None])[0])
    if ref is None or not any(n == ap for n, _ in out):
        return out, False
    changed = False
    fixed = []
    for n, d in out:
        if n == ap and liftable_ref_of(d) != ref:
            d = pack_edit(rel, ap, {ap: [d]}, own[ap])[0]
            changed = True
        fixed.append((n, d))
    member = liftable_member(ref)
    if member not in {n for n, _ in fixed} and own.get(member):
        fixed.extend((member, d) for d in own[member])
        changed = True
    return fixed, changed


# Two mods that change the same actor's pack (an archive of the actor's files: AI, parameters, physics). Longshot
# serves the winner's whole pack, so the other mod's changed files in it were lost. With Character Select over an
# OOTRR 0.9 seed: Player_Child and Player_Adult (the seed's Bunny Hood speed and boots change in Link's walk and boots
# AI, its child ice trap freeze in Link's ConditionParam and ELinkParam, its low health colour in PlayerGameParam;
# Character Select changes their cloth, controller and animation files) and Enemy_MiddleBoss_DarkLink (the seed's
# damage in his AttackParam; Character Select's change is his ControllerSetParam). As for the message and layout
# archives, the winner's copy gets every file of the pack another mod changed from the game's own where the winner
# left that file as the game has it; a file both changed stays the winner's and is named. Only between the other
# mods: the puppet pack's own actor packs are left as before (merge_members), except PACK_ARCHIVES (row 419).
# ootrr-seed-merge (0.13.0): OOTRR >= 0.9.0 writes Pack/Actor/Player_Child AND Player_Adult into every seed (quick
# gear's boots-hop drop is always on: its qol.rs sets gear_cycle = true and stacks patch_boots_hop on both player
# packs; its Difficulty page also writes Player_Base), so these merges run in every kit with Character Select.
# Row 519 (design-fix-519 3.6, C5: proyectskye, a seed over Character Select and the pick went back to Link): a member
# of an actor pack both mods changed is merged field by field when it is BYML (merge_params: a field only one changed is
# that one's, so the seed's ConditionParam / ELinkParam / PlayerGameParam values and Character Select's controller,
# animation and cloth refs are both kept). What is left (a field both changed differently, a member that is not BYML)
# on Link's two player packs is Character Select's, whichever of the two wins: the picked model cannot be made without
# his files, while the seed's part is one gameplay tweak. On every other actor pack the winner's stays, as before.
# Character Select = the mod whose own layout archives ship his Customize layout (ships_snail_layout), never a name.
PLAYER_PACKS = ("Pack/Actor/Player_Child.pack.zs", "Pack/Actor/Player_Adult.pack.zs")
ACTOR_PACKS = ("Pack", "Actor")
ACTOR_PACK_TAIL = ".pack.zs"
ACTOR_PACKS_NOTE = "two mods that change one actor's pack"


def is_actor_pack(rel):
    """An actor's pack (romfs path with '/'): ACTOR_PACKS_NOTE."""
    return rel.startswith("/".join(ACTOR_PACKS) + "/") and rel.endswith(ACTOR_PACK_TAIL)


def area_of(rel):
    """The word a line about archive `rel` starts with."""
    return ("Actor packs" if is_actor_pack(rel) else "Textures" if is_texture_archive(rel)
            else "Voices" if is_barslist(rel) else "Menus")


def lost_with(rel):
    """What is missing when the pack's copy of `rel` is not merged into the winner's (the end of the line said)."""
    if is_barslist(rel):
        return "the other players' characters speak with Link's voice (or the viewer's pick) with it on."
    if is_sequence(rel):
        return "a menu page the pack adds cannot be opened with it on."
    if rel in MODEL_ARCHIVES:
        return "the pause menu shows Link, not the model you wear, with it on."
    return "the co-op menus' text and panes are missing with it on."


def between_mods_only(rel):
    """Archives merged between the other mods only (ACTOR_PACKS_NOTE, TEXTURES_NOTE): the puppet pack's own copy stays
    as it was, served when it wins, else the winner's whole file. PACK_ARCHIVES (row 419) are merged with the pack's
    members, as the menu archives."""
    return (is_actor_pack(rel) and rel not in PACK_ARCHIVES) or is_texture_archive(rel)


def archives_of(path):
    """A mod's message and layout archives, its actor packs and its texture archives (romfs paths with '/'): the files
    merge_members merges between mods."""
    out = []
    for parts, tails in [(parts, ARCHIVE_TAILS) for parts in ARCHIVE_DIRS] + [(ACTOR_PACKS, (ACTOR_PACK_TAIL,))]:
        d = os.path.join(path, "romfs", *parts)
        out += ["/".join(parts + (f,)) for f in files_in(d) if f.endswith(tails)]
    return out + texture_archives_of(path)


# Two mods that change one texture archive (TEXTURES_NOTE: a .bntx.zs, the textures of the menus or of a model).
# Longshot serves the winner's whole file, so the other mod's textures in it were lost. With an OOTRR 0.9 seed over the
# Character Select mod: UI/Layout2Archive/Common.Product.100.Nin_Ounce_NVN2.bntx.zs, where Character Select adds his
# picker's 117 portraits (CharacterPortrait_NNN) and the seed changes the title logo's image (Logo_USEU_00, same format
# and size as the game's): the picker showed no portraits. With Character Select over the seed, the logo was the
# game's. A texture's image sits in the file's data block at an offset its BRTI record names, so an image of the same
# size and mips can be put in place of another without moving anything, its record's fields (format, channel order: a
# seed's Flair changes one's) with it. The merged file is the copy of the
# one mod that adds, takes out or resizes textures (or changes anything else in the file), else the winner's; each
# texture another mod changed in place goes into it, the mod nearer the winner first, where that copy has the
# texture in the game's format and size. A texture two changed stays the nearer one's and is named, and so is one
# the merged copy resized or took out. Two mods that both add, take out or resize textures: the winner's file, as
# before, and said.
TEXTURES_NOTE = "two mods that change one texture archive"
TEXTURE_TAIL = ".bntx.zs"
TEXTURES_HEAD = "coop-textures 1"
BRTI_FIELDS = (0x10, 0x60)   # a texture's format, size, layout, mip count and image size (none of its pointers)


def is_texture_archive(rel):
    """A texture archive (romfs path with '/'): TEXTURES_NOTE."""
    return rel.endswith(TEXTURE_TAIL)


def texture_archives_of(path):
    """A mod's texture archives anywhere in its romfs (romfs paths with '/', sorted)."""
    root = os.path.join(path, "romfs")
    out = []
    for dirpath, dirnames, fnames in os.walk(root):
        dirnames.sort()
        rel_dir = os.path.relpath(dirpath, root).replace(os.sep, "/")
        out += [(f if rel_dir == "." else f"{rel_dir}/{f}") for f in sorted(fnames) if f.endswith(TEXTURE_TAIL)]
    return sorted(out)


def unpack_large(codec, raw):
    """codec.unpack, but a zstd frame made without a dictionary that names its size is read in one call: the menus'
    texture archive is about 250 MB, which decompressobj takes some 40 s to give and one call about 0.1 s (the same
    bytes). A frame cut short is a MergeError here (decompressobj gives what it got, even nothing)."""
    if raw[:4] == zs.ZSTD_MAGIC and zs.frame_dict_id(raw) == 0:
        z = zs._zstd()
        try:
            size = z.get_frame_parameters(raw).content_size
            if size != z.CONTENTSIZE_UNKNOWN:
                out = z.ZstdDecompressor().decompress(raw)
                if len(out) != size:
                    raise DamagedFrame(f"a zstd frame of {size} bytes gave {len(out)}")
                return out
        except z.ZstdError as e:
            raise DamagedFrame(f"a damaged zstd frame ({e})") from e
    return codec.unpack(raw)


class DamagedFrame(MergeError, zs.ZsError):
    """unpack_large: a zstd frame that does not decompress (cut short or changed on disk)."""


class DamagedFile(MergeError):
    """fix-merge-damaged-zs-0144 (row 1832): a file whose zstd frame does not decompress, named with whose it is (the
    line says which of the four or so copies a merge reads, and that it is damaged on this PC)."""

    def __init__(self, label, err):
        super().__init__(f"{label} is damaged on this PC ({err})")
        self.label = label


def is_damaged_frame(e):
    """Whether an error from codec.unpack / unpack_large is a frame that does not decompress (not a missing dictionary
    file, MemoryError or a parse error after it)."""
    if isinstance(e, zs.ZsError):
        return True
    try:
        return isinstance(e, zs._zstd().ZstdError)
    except Exception:
        return False


def unpack_named(codec, raw, label, large=False):
    """codec.unpack (unpack_large when large) of a file's bytes; a damaged frame is a DamagedFile naming `label`."""
    try:
        return unpack_large(codec, raw) if large else codec.unpack(raw)
    except DamagedFile:
        raise
    except Exception as e:
        if is_damaged_frame(e):
            raise DamagedFile(label, e) from e
        raise


def read_named(codec, path, label, large=False):
    with open(path, "rb") as f:
        return unpack_named(codec, f.read(), label, large)


def game_label(path):
    """A DamagedFile label for one of the game's own files (the player's dump): its folder and name."""
    return "the game's own " + "/".join(os.path.normpath(path).split(os.sep)[-2:]) + " (in the dumped game files)"


def mod_label(root, path, whose):
    """'<whose> <path under the mods root>' (or the full path off the root) for a DamagedFile."""
    try:
        shown = os.path.relpath(path, root).replace(os.sep, "/")
    except ValueError:
        shown = path
    return f"{whose} {shown}"


def read_kept(codec, root, area, win_name, path, orig_path, stamp_path, ours, say, large=False, raw=None):
    """fix-merge-damaged-zs-0144: (orig_raw, its data) of the winner's kept copy `orig_path` of `path`. A kept copy
    that does not decompress: when it was copied from the file in the mod at this start (not `ours`), that file is
    damaged itself: the copy and its stamp go and a DamagedFile names the mod's file. When the file in the mod is this
    tool's earlier output (`ours`), the kept copy is taken again from it, once, and said (its merge then stays in an
    --undo; the mod's own file comes back with a new copy of the mod); a damaged output too is a DamagedFile."""
    orig_raw = raw
    if orig_raw is None:
        with open(orig_path, "rb") as f:
            orig_raw = f.read()
    try:
        return orig_raw, unpack_named(codec, orig_raw, "", large)
    except DamagedFile as e:
        err = e.__cause__
    if not ours:
        for f in (orig_path, stamp_path):
            if os.path.isfile(f):
                os.remove(f)
        raise DamagedFile(mod_label(root, path, f"{win_name}'s own"), err)
    with open(path, "rb") as f:
        live_raw = f.read()
    data = unpack_named(codec, live_raw, mod_label(root, path, f"{win_name}'s") + " and its kept copy", large)
    write_atomic(orig_path, live_raw)
    say(f"{area}: {win_name}'s kept copy {mod_label(root, orig_path, '')[1:]} was damaged on this PC ({err}): taken "
        f"again from the file in the mod (an earlier start's merge: --undo leaves that merge in), merged again.")
    return live_raw, data


def bntx_layout(data):
    """{texture name: (its BRTI_FIELDS bytes, image offset, image size, its mip offsets from the first)} of a .bntx, in
    the file's order. MergeError when it is not one, or an image lies outside the file or over another."""
    def u(fmt, at):
        if at < 0 or at + struct.calcsize(fmt) > len(data):
            raise MergeError(f"a texture archive cut short at {at:#x}")
        return struct.unpack_from(fmt, data, at)
    if data[:4] != b"BNTX":
        raise MergeError("not a texture archive (.bntx)")
    count, table = u("<IQ", 0x24)
    out, spans = {}, []
    for i in range(count):
        p = u("<Q", table + 8 * i)[0]
        if data[p:p + 4] != b"BRTI":
            raise MergeError(f"texture {i} has no BRTI record")
        mips = u("<H", p + 0x16)[0]
        size = u("<I", p + 0x50)[0]
        name_at, ptrs = u("<Q", p + 0x60)[0], u("<Q", p + 0x70)[0]
        n = u("<H", name_at)[0]
        name = bytes(data[name_at + 2:name_at + 2 + n]).decode("utf-8", "replace")
        if mips < 1 or name in out:
            raise MergeError(f"texture {name}: no mip levels, or a name twice")
        offs = u(f"<{mips}Q", ptrs)
        at = offs[0]
        rel = tuple(o - at for o in offs)
        if at + size > len(data) or any(r < 0 or r >= size for r in rel[1:]):
            raise MergeError(f"texture {name}: its image lies outside the file")
        out[name] = (bytes(data[p + BRTI_FIELDS[0]:p + BRTI_FIELDS[1]]), at, size, rel)
        spans.append((at, at + size))
    spans.sort()
    if any(b[0] < a[1] for a, b in zip(spans, spans[1:])):
        raise MergeError("two textures' images overlap")
    return out


def brti_places(data):
    """{texture name: where its BRTI record is} of a .bntx bntx_layout has read."""
    count, table = struct.unpack_from("<IQ", data, 0x24)
    out = {}
    for p in struct.unpack_from(f"<{count}Q", data, table):
        at = struct.unpack_from("<Q", data, p + 0x60)[0]
        n = struct.unpack_from("<H", data, at)[0]
        out[bytes(data[at + 2:at + 2 + n]).decode("utf-8", "replace")] = p
    return out


def same_frame(layout, data, game_layout, game):
    """Whether a copy is the game's file but for its textures in place (TEXTURES_NOTE): the same textures in the same
    order, each image in the game's size, mips and place, and every byte outside the images and the textures' own
    fields (BRTI_FIELDS: a seed's Flair sets one's channel order) the game's."""
    if len(data) != len(game) or list(layout) != list(game_layout):
        return False
    if any(layout[n][1:] != game_layout[n][1:] for n in layout):
        return False
    a, b, at = memoryview(data), memoryview(game), 0
    for start, end in sorted([(e[1], e[1] + e[2]) for e in game_layout.values()]
                             + [(p + BRTI_FIELDS[0], p + BRTI_FIELDS[1]) for p in brti_places(game).values()]):
        if a[at:start] != b[at:start]:
            return False
        at = end
    return a[at:] == b[at:]


def merge_textures(game, copies):
    """TEXTURES_NOTE. game: the game's .bntx; copies: [(mod name, its .bntx)], the winner first, then the mod nearer
    it. Returns (the merged bytes, or None when they are the winner's own; the mod whose copy they are made on;
    [textures put in from another mod]; [textures two changed: the nearer one's kept]; [textures the merged copy
    resized or took out: another's change missing]; the mods that add, take out or resize textures when more than one
    does (nothing merged))."""
    g_layout = bntx_layout(game)
    layouts = [bntx_layout(d) for _, d in copies]
    reshaped = [i for i, (lay, (_, d)) in enumerate(zip(layouts, copies)) if not same_frame(lay, d, g_layout, game)]
    if len(reshaped) > 1:
        return None, copies[0][0], [], [], [], [copies[i][0] for i in reshaped]
    b = reshaped[0] if reshaped else 0
    base, base_layout = copies[b][1], layouts[b]

    def image(d, e):
        return memoryview(d)[e[1]:e[1] + e[2]]

    def version(i, name):   # (None: as the game has it, or has not; "gone": taken out; else (fields, mips, image))
        e, g = layouts[i].get(name), g_layout.get(name)
        if e is None and g is None:
            return None
        if (e is not None and g is not None and e[0] == g[0] and e[3] == g[3]
                and image(copies[i][1], e) == image(game, g)):
            return None
        return "gone" if e is None else (e[0], e[3], bytes(image(copies[i][1], e)))

    out, put, both, lost = None, [], [], []
    for name in list(g_layout) + [n for n in base_layout if n not in g_layout]:
        versions = [(i, version(i, name)) for i in range(len(copies))]
        changed = [(i, v) for i, v in versions if v is not None]
        if not changed:
            continue
        w, wanted = changed[0]   # (the nearest mod that changed it)
        if any(v != wanted for _, v in changed[1:]):
            both.append(name)
        if w == b:
            continue
        # (w's copy is the game's but for textures in place: this one's image has the game's size and mips)
        e, g = base_layout.get(name), g_layout[name]
        if e is None or e[0] != g[0] or e[3] != g[3]:
            lost.append(name)
            continue
        if out is None:
            out, places = bytearray(base), brti_places(base)
        out[e[1]:e[1] + e[2]] = wanted[2]
        out[places[name] + BRTI_FIELDS[0]:places[name] + BRTI_FIELDS[1]] = wanted[0]   # (its format and channel order)
        put.append(name)
    if out is not None:
        return bytes(out), copies[b][0], put, both, lost, []
    return (None if b == 0 else base), copies[b][0], put, both, lost, []


def merge_textures_one(root, codec, rel, win_name, win_path, game, say, others=()):
    """Merges one texture archive (TEXTURES_NOTE) between the winner and the other mods under it (others [(name,
    path)] in load order), as merge_members_one does an archive: the winner's own copy kept in `_coop-archives`, a
    stamp (`coop-textures 1` / `out` / `in` per other mod / `fit`). Returns the size the written file needs, or 0."""
    path = os.path.join(win_path, "romfs", *rel.split("/"))
    more = [os.path.join(p, "romfs", *rel.split("/")) for _, p in others]
    for t in more:
        if not os.path.isfile(t):
            raise MergeError(f"{t} is gone")
    ins = "".join(f"in {in_line(root, t, t)}\n" for t in more)
    whose = " and ".join(f"{n}'s" for n, _ in others)
    keep = os.path.join(win_path, MEMBERS_KEEP)
    orig_path = os.path.join(keep, *rel.split("/"))
    stamp_path = orig_path + ".txt"
    old = read_text(stamp_path)
    live = file_line(root, path)   # (once: the menus' texture archive is some 70 MB to hash)
    head = f"{TEXTURES_HEAD}\nout {live}\n{ins}"
    if stamp_holds(old, head):
        say(f"Textures: {win_name}'s {rel} has {whose} textures already (merged at an earlier start).")
        return next((int(l.split()[2]) for l in old.split("\n") if l.startswith("fit ") and len(l.split()) == 3), 0)
    ours = stamp_names(old, live) and os.path.isfile(orig_path)
    if not ours:  # (the mod's own archive: the first start with it, or a new copy of the mod)
        os.makedirs(os.path.dirname(orig_path), exist_ok=True)
        shutil.copyfile(path, orig_path + ".tmp")
        replace_settled(orig_path + ".tmp", orig_path)
    with open(orig_path, "rb") as f:
        orig_raw = f.read()

    def own_back(put=True):   # (nothing of this merge stays: the winner's own file, no kept copy, no stamp, as undo leaves it)
        if ours and put:   # (not a damaged kept copy over the file: fix-merge-damaged-zs-0144)
            write_atomic(path, orig_raw)
        for f in (stamp_path, orig_path):
            if os.path.isfile(f):
                os.remove(f)

    kept_bad = False
    try:
        game_data = read_named(codec, game, game_label(game), large=True)
        try:
            orig_raw, win_data = read_kept(codec, root, "Textures", win_name, path, orig_path, stamp_path, ours, say,
                                           large=True, raw=orig_raw)
        except DamagedFile:
            kept_bad = True
            raise
        copies, lengths = [(win_name, win_data)], []
        for (n, p), t in reversed(list(zip(others, more))):   # (the mod nearer the winner first)
            their_data = read_named(codec, t, mod_label(root, t, f"{n}'s"), large=True)
            copies.append((n, their_data))
            lengths.append((p, len(their_data)))
        made, on, put, both, lost, reshaped = merge_textures(game_data, copies)
        del game_data, copies
        if made is not None:
            new_length, data = len(made), codec.pack(made, orig_raw)
        else:
            new_length, data = len(win_data), orig_raw
        del made
    except Exception as e:
        own_back(put=not kept_bad)   # (an earlier start's merge must not stay)
        if isinstance(e, MemoryError):
            raise MergeError("not enough memory to read the copies") from None
        if isinstance(e, zs._zstd().ZstdError):
            raise MergeError(f"a damaged zstd frame ({e})") from e
        raise
    if reshaped:   # (nothing merged: said at every start, no stamp that would call it merged)
        own_back()
        say(f"Textures: {', '.join(reshaped)} each add, take out or resize textures in {rel}; the game reads "
            f"{win_name}'s (the others' textures are missing).")
        return 0
    # The size the game needs for it: each table's entry for the copy it sized, plus what this one is longer.
    key = rel[:-3] if rel.endswith(".zs") else rel
    need = size_needed(root, codec, key, new_length, lengths + [(win_path, len(win_data))])
    rel_out = os.path.relpath(path, root).replace(os.sep, "/")
    stamp = f"{TEXTURES_HEAD}\nout {rel_out} {len(data)} {fnv64_bytes(data)}\n{ins}"
    if need:
        stamp += f"fit {key} {need}\n"
    stamp += f"prev {live}\n" if ours else ""   # (prev_line: the file there now, hashed above)
    write_atomic(stamp_path, stamp.encode("utf-8"))   # (the stamp first, as merge_members_one)
    write_atomic(path, data)
    say(f"Textures: the game reads {win_name}'s {rel}; "
        + (f"made on {on}'s copy (it adds, takes out or resizes textures), " if on != win_name else "")
        + f"merged in {whose} textures ({len(put)}: {', '.join(sorted(put)) or 'none'}). Its own copy is kept in "
        f"{win_name}/{MEMBERS_KEEP}."
        + (f" More than one changed {', '.join(sorted(both))}: the nearer mod's kept." if both else "")
        + (f" {on} resized or took out {', '.join(sorted(lost))}: another mod's change of it is missing."
           if lost else ""))
    return need


# Row 224 (Character Select's - menu tab read 'msgnotfound', and his page crashed): two ways a mod's messages were lost.
# (1) He ships Mals only for USen and EUen; in every other language the game reads another mod's archive (the pack's,
# a seed's) or its own, without his labels and message files. stand_in / english_stand_in: such a mod gives its English
# messages for the languages it has none of, as the game itself has a text in each language.
# (2) A message file two mods change was taken whole from the nearer one, the other's labels lost (and a member a mod
# under the winner gave was not looked at again for the pack's: the - menu's co-op tab labels). merge_msbt: per label.
ENGLISH = (("US", ("USen", "EUen")), ("", ("EUen", "USen")))   # (language prefix, English archives in that order)


def stand_in(path, rel, romfs=None):
    """The English message archive ("Mals/USen..." or "Mals/EUen...") a mod gives for `rel`, a Mals archive of a language
    it ships none of; None when it ships `rel`, no English one, or the game has no English copy to tell its changes."""
    if not rel.startswith("Mals/") or not romfs or tree_has(os.path.join(path, "romfs"), rel):
        return None
    lang = ui_pack.language_of(rel)
    tail = rel.split("/", 1)[1][len(lang):]
    for prefix, names in ENGLISH:
        if lang.startswith(prefix):
            for en in names:
                cand = "Mals/" + en + tail
                if (cand != rel and tree_has(os.path.join(path, "romfs"), cand)
                        and os.path.isfile(os.path.join(romfs, *cand.split("/")))):
                    return cand
            return None
    return None


def _msbt_attrs(sects):
    """(ATR1 entry size, [entry bytes]) of read_msbt's sections; (0, None) without ATR1 or with empty entries."""
    for magic, data in sects:
        if magic == b"ATR1":
            n, size = struct.unpack_from("<II", data, 0)
            if not size:
                return 0, None
            if len(data) != 8 + n * size:   # (attribute strings after the entries: not written here)
                raise ui_pack.UiPackError("the message file's attributes have strings, which are not merged here")
            return size, [data[8 + i * size:8 + (i + 1) * size] for i in range(n)]
    return 0, None


def merge_msbt(base, game, theirs, only_new=False, gives=()):
    """A message file (MSBT bytes) `base` with another mod's labels: each label `theirs` adds or changes from the
    game's (`game`, or None when the game has no such file) is put in, unless `base` changed that label as well (then
    base's stays; named; a label in `gives` is theirs instead). only_new: only the labels the game does not have (english_stand_in). Every other label and
    text of base is kept as it is. Returns (bytes, [labels both changed]). Raises ui_pack.UiPackError when one of them
    is not a message file written here (then the caller keeps base whole)."""
    for d in (base, theirs):
        names = msbt.read(d).section_names()
        if "LBL1" not in names or "TXT2" not in names or any(s not in ui_pack._GROWN for s in names):
            raise ui_pack.UiPackError("a message file with sections not merged here")
    header, sects, have, texts = ui_pack.read_msbt(base)
    t_header, t_sects, t_have, t_texts = ui_pack.read_msbt(theirs)
    if game is not None:
        _, _, g_have, g_texts = ui_pack.read_msbt(game)
    else:
        g_have, g_texts = {}, []
    if header[0x0c] != t_header[0x0c]:
        raise ui_pack.UiPackError("the two message files are not in the same encoding")
    size, attrs = _msbt_attrs(sects)
    t_size, t_attrs = _msbt_attrs(t_sects)
    have, texts = dict(have), list(texts)
    attrs = list(attrs) if attrs is not None else None
    clash, changed = [], False
    for label, i in t_have.items():
        mine = t_texts[i]
        g = g_texts[g_have[label]] if label in g_have else None
        if mine == g or (only_new and g is not None):
            continue
        attr = t_attrs[i] if attrs is not None and t_attrs is not None and t_size == size else b"\0" * size
        if label in have:
            w = texts[have[label]]
            if w == mine:
                continue
            if w != g and label not in gives:
                clash.append(label)   # (both changed it: base's stays)
                continue
            texts[have[label]] = mine
            if attrs is not None:
                attrs[have[label]] = attr
            changed = True
        else:
            have[label] = len(texts)
            texts.append(mine)
            if attrs is not None:
                attrs.append(attr)
            changed = True
    if not changed:
        return base, clash
    if attrs is not None:
        sects = [(m, struct.pack("<II", len(attrs), size) + b"".join(attrs) if m == b"ATR1" else d) for m, d in sects]
    return ui_pack.write_msbt(header, sects, have, texts), clash


def pack_labels(base, pack, labels):
    """Which of `labels` have the same text in `base` as in the pack's own copy `pack` (MSBT bytes both)."""
    _, _, have, texts = ui_pack.read_msbt(base)
    _, _, p_have, p_texts = ui_pack.read_msbt(pack)
    return {n for n in labels if n in have and n in p_have and texts[have[n]] == p_texts[p_have[n]]}


def english_stand_in(codec, mod_file, game_en_file, game_file, root="", name="the mod"):
    """The archive (bytes) a mod with English messages only (stand_in) gives for another language: the game's own
    archive of that language, with every message file the mod adds and every label it adds to one of the game's, in
    the mod's English words (the game's labels keep their words in that language)."""
    def members(path, label):   # (fix-merge-damaged-zs-0144: a damaged frame names its file)
        return _members(read_named(codec, path, label))
    mine, _ = members(mod_file, mod_label(root, mod_file, f"{name}'s") if root else f"{name}'s {mod_file}")
    en, _ = members(game_en_file, game_label(game_en_file))
    games, entries = members(game_file, game_label(game_file))
    out, added = [], {}
    for name, datas in mine.items():
        if datas == en.get(name):
            continue
        if name not in en and name not in games:
            added[name] = datas
        elif (name.endswith(".msbt") and name in en and name in games
              and len(datas) == len(en[name]) == len(games[name]) == 1):
            try:
                added[name] = [merge_msbt(games[name][0], en[name][0], datas[0], only_new=True)[0]]
            except (ValueError, KeyError, IndexError, struct.error):
                pass   # (not a message file written here: the game's words in this language stay)
    for n, d in entries:
        out.append((n, added.pop(n)[0] if n in added else d))
    out.extend((n, x) for n in sorted(added) for x in added[n])
    return sarc.write(out, data_align=16)


def original_of(root, mod_path, rel):
    """The file to READ for a mod's archive `rel` (romfs path with '/'): the mod's own copy, kept in `_coop-archives`
    when this tool has rewritten the file in the mod (the stamp's `out` line names the file there now), else the file
    itself. A mod's English archive that stands in for another language (stand_in) is such a file when the mod wins
    that English archive too: read as written, a pass would see the English merge of this pass or of the one before
    (CNzh and EUde sort before EUen), and the next start would merge them again with other bytes."""
    path = os.path.join(mod_path, "romfs", *rel.split("/"))
    kept = os.path.join(mod_path, MEMBERS_KEEP, *rel.split("/"))
    stamp = read_text(kept + ".txt")
    if os.path.isfile(kept) and os.path.isfile(path) and stamp_names(stamp, file_line(root, path)):
        return kept
    return path


def in_line(root, path, source):
    """`file_line` of `path` as the file it was read from (`source`): its name, but the length and hash of the bytes
    read, so a stamp names the same input before and after this tool rewrote `path`."""
    h, n = fnv64(source)
    return f"{os.path.relpath(path, root).replace(os.sep, '/')} {n} {h}"


# fix-owner-pause-tabs-invisible-softlock-0152 (Velvet_Charm, 0.15.1 with an OOTRR nightly seed, Triforce Hunt and
# Character Select: the - menu's tab names gone, L onto Characters fell back to Key Items and soft-locked). Since its
# 12-17 nightly, OOTRR's Flair puts its Pause icons in MenuOverlay_00.buil as panes of their own (before: painted into
# MenuHeader_00), so a seed changes the - strip too. Character Select's strip is the game's with 10 bytes changed in
# place (his header: two animation values, which show the strip's slot 3 once his Characters fills slot 0). A member
# two mods changed was the nearer one's alone, so his header was lost under the seed's strip (as fix-rc-menu-tabs-0141's
# cut merge lost it: the game's tab names hidden, his page held). A change that keeps the file's size (his) is now
# made again on the other copy, each changed run found by the game's bytes around it, once and only once.
CARRY_GAP = 8                          # (changed bytes this close are one run)
CARRY_CONTEXT = (8, 16, 32, 64, 128)   # (the game's bytes taken each side of a run, until they are found only once)
LAYOUT_OFFSETS = 0x100                 # (a u64 below this is a count or an index, not an offset: never taken as moved)


def find_moved(game, lo, hi, data):
    """The places in data where game[lo:hi] (lo and hi multiples of 8) stands with its offsets moved: each u64 is the
    game's, or an offset into the file (LAYOUT_OFFSETS up to the file's size) grown by one distance, the same for the
    whole window. At most two are returned (more than one: not found once)."""
    words = struct.unpack_from(f"<{(hi - lo) // 8}Q", game, lo)
    theirs = struct.unpack_from(f"<{len(data) // 8}Q", data, 0)
    found = []
    for i in range(len(theirs) - len(words) + 1):
        moved = None
        for g, t in zip(words, theirs[i:i + len(words)]):
            if t == g:
                continue
            if not (LAYOUT_OFFSETS <= g < len(game) and g < t < len(data)) or moved not in (None, t - g):
                break
            moved = t - g
        else:
            found.append(8 * i)
            if len(found) == 2:
                break
    return found


def carry_in_place(game, mod, target):
    """target (bytes) with what `mod` changed in place from `game` (same size: every changed run of bytes) made again on
    it, each run where the game's bytes around it are found exactly once in target, as they are or with the offsets
    among them moved (find_moved: a layout that grew has its strings further on). Only the bytes mod changed are written: an
    offset between two of them stays as target has it. None (nothing guessed) when mod's size is not the game's, a run is
    not found exactly once, the place found belongs to another pane or part (_same_part), or mod changed an offset itself: one that moved in target, or, target another size, one now
    naming another place."""
    if len(game) != len(mod):
        return None
    runs = []
    for i in range(len(game)):
        if game[i] != mod[i]:
            if runs and i - runs[-1][1] <= CARRY_GAP:
                runs[-1][1] = i + 1
            else:
                runs.append([i, i + 1])
    src, out = bytes(target), bytearray(target)
    marks = _shared_marks(game, src) if runs else None
    for a, b in runs:
        at = _place_of(game, a, b, src)
        if at is None or not _same_part(marks, a, at):
            return None
        for w in range(a & ~7, min(b, len(game) - 7), 8):
            (was,), (now,) = struct.unpack_from("<Q", game, w), struct.unpack_from("<Q", mod, w)
            if now == was:
                continue
            if struct.unpack_from("<Q", src, at + w - a)[0] != was:
                return None   # (moved in target: where mod's own value would be there is not known)
            if len(src) != len(game) and all(LAYOUT_OFFSETS <= v < len(game) for v in (was, now)):
                return None   # (what it names now may have moved)
        for i in range(a, b):
            if game[i] != mod[i]:
                out[at + i - a] = mod[i]
    return bytes(out)


def _shared_marks(game, src):
    """[(where it is in game, where it is in src)] in game's order for what both layouts have: their start, each pane's
    and part's record by its name, the string pool. None when game is not a layout (nothing to tell by), [] when only
    src is not one."""
    def marks(d):
        panes, parts = ui_pack.read_layout(d)
        out = {("pool", ""): ui_pack.sections(d)["StringPool"][1]}
        for kind, entries in (("pane", panes), ("part", parts)):
            out.update(((kind, e.name), e.record) for e in entries)
        return out
    try:
        ours = marks(game)
    except (ui_pack.UiPackError, ValueError, KeyError, IndexError, struct.error):
        return None
    try:
        theirs = marks(src)
    except (ui_pack.UiPackError, ValueError, KeyError, IndexError, struct.error):
        return []
    return [(0, 0)] + sorted((at, theirs[k]) for k, at in ours.items() if k in theirs)


def _same_part(marks, a, at):
    """Whether place `at` of the other layout is as far behind the last thing both have (_shared_marks) as place a is in
    the game's. A mod that adds a copy of a pane and changes the pane itself leaves the game's bytes only at the copy:
    found once, but the wrong pane."""
    if marks is None:
        return True
    before = [m for m in marks if m[0] <= a]
    return bool(before) and at - before[-1][1] == a - before[-1][0]


def _place_of(game, a, b, src):
    """Where game[a:b] stands in src (carry_in_place), or None."""
    for ctx in CARRY_CONTEXT:   # (by u64, as a layout is laid out: an offset among them may have moved)
        lo, hi = max(0, a - ctx) & ~7, min(len(game) & ~7, (b + ctx + 7) & ~7)
        if hi < b or find_moved(game, lo, hi, game) != [lo]:
            continue   # (not one place in the game's own either: a wider context, never the wrong twin)
        found = find_moved(game, lo, hi, src)
        if len(found) == 1:
            return found[0] + a - lo
        if not found:
            break
    for ctx in CARRY_CONTEXT:   # (byte by byte: a file that did not grow by whole u64s)
        lo, hi = max(0, a - ctx), min(len(game), b + ctx)
        words = range(lo & ~7, min(hi, len(game) - 7), 8)
        if any(LAYOUT_OFFSETS <= struct.unpack_from("<Q", game, w)[0] < len(game) for w in words):
            return None   # (an offset in it: the same bytes elsewhere name something else)
        needle = game[lo:hi]
        if game.find(needle) != lo or game.find(needle, lo + 1) >= 0:
            continue
        at = src.find(needle)
        if at < 0:
            return None
        if src.find(needle, at + 1) < 0:
            return at + a - lo
    return None


def combine_layouts(game, copies):
    """One copy with the changes of each of `copies` ([bytes], the nearer first) from `game`: each next one's in-place
    changes made on it (carry_in_place), or its own in-place changes made on the next one; None when neither fits."""
    base = copies[0]
    for c in copies[1:]:
        made = carry_in_place(game, c, base)
        if made is None:
            made = carry_in_place(game, base, c)
        if made is None:
            return None
        base = made
    return base


def carry_layouts(games, winner, mods, is_charsel):
    """{member: ([bytes], [the mods whose changes are in it], [the mods whose changes are not])} for each layout (.buil)
    that two or more of the winner (winner: (name, members), or None when the pack wins) and `mods` ([(name, path,
    members)], the nearer first, the pack not among them) changed from the game's: their changes combined
    (combine_layouts), else Character Select's copy when he is one of the mods (not the winner: his is served then),
    else none (as before: the nearer one's, named). The bytes are a list, as an archive holds a layout: the game's Common
    has each of its layouts four times, combined copy by copy."""
    out = {}
    names = {n for _, _, m in mods for n in m if n.endswith(".buil")}
    for name in sorted(names):
        gone = games.get(name)
        if gone is None:
            continue
        copies = []   # (mod name, path or None for the winner, [bytes])
        if winner is not None:
            d = winner[1].get(name)
            if d is not None and d != gone:
                copies.append((winner[0], None, d))
        for n, p, m in mods:
            d = m.get(name)
            if d is None or d == gone or any(d == c for _, _, c in copies):
                continue
            copies.append((n, p, d))
        if len(copies) < 2:
            continue
        made = None
        if all(len(c) == len(gone) for _, _, c in copies):
            done = {}   # (the copies are mostly the same bytes: each different set combined once)
            for these in zip(gone, *(c for _, _, c in copies)):
                if these not in done:
                    done[these] = combine_layouts(these[0], these[1:])
            made = [done[these] for these in zip(gone, *(c for _, _, c in copies))]
            if any(d is None for d in made):
                made = None
        if made is not None:
            out[name] = (made, [n for n, _, _ in copies], [])
            continue
        his = next(((n, c) for n, p, c in copies if p is not None and is_charsel(p)), None)
        if his is not None:
            out[name] = (his[1], [his[0]], [n for n, _, _ in copies if n != his[0]])
    return out



def own_layouts(data, games, whose, rel, say):
    """An archive's bytes with every layout (.buil) that shares objects made whole (snail_layout.own_objects: the game
    crashes when it loads one), or the game's own (games: {name: [bytes]}) where that cannot be done; said in words.
    The same bytes when none is."""
    out, mended, dropped = [], [], []
    for name, d in sarc.read_entries(data):
        if name.endswith(".buil") and d not in games.get(name, ()):
            try:
                d, shared = snail_layout.own_objects(d)
                if shared and name not in mended:
                    mended.append(name)
            except ValueError as e:
                if name not in games:
                    say(f"Menus: {whose} {name} in {rel} is damaged ({e}) and the game has none of its own: it can "
                        "crash the game. Turn that mod off if it does.")
                else:
                    d = games[name][0]
                    if name not in dropped:
                        dropped.append(name)
        out.append((name, d))
    if mended:
        say(f"Menus: {whose} {rel} has a damaged layout that crashes the game while it loads ({', '.join(mended)}: parts "
            "that share one block); co-op repaired it in the copy the game reads.")
    if dropped:
        say(f"Menus: {whose} {rel} has a damaged layout that crashes the game while it loads ({', '.join(dropped)}) and "
            "it could not be repaired: the game's own is used, that mod's change to it is missing.")
    return sarc.write(out, data_align=16) if mended or dropped else data


def merge_members_one(root, codec, rel, win_name, win_path, pack_path, game, say, others=(), pack_wins=False):
    """Merges one archive: the pack's members (pack_path, or None) and those of the other mods under the winner
    (others [(name, path)] in load order). pack_wins: the winner is the puppet pack itself (pack_path is then None).
    Returns the size the written file needs, or 0."""
    path = os.path.join(win_path, "romfs", *rel.split("/"))
    pack_file = os.path.join(pack_path, "romfs", *rel.split("/")) if pack_path else None
    game_romfs = game
    for _ in rel.split("/"):
        game_romfs = os.path.dirname(game_romfs)
    more, english = [], {}   # (english: a mod's English archive standing in for this language -> the game's English)
    source = {}   # (the file each stand-in is read from: original_of; its English may be a file this tool wrote)
    for _, p in others:
        t = os.path.join(p, "romfs", *rel.split("/"))
        if not os.path.isfile(t):
            en = stand_in(p, rel, game_romfs)   # (row 224; merge_members took the mod for it)
            if en is None:
                raise MergeError(f"{t} is gone")
            t = os.path.join(p, "romfs", *en.split("/"))
            english[t] = os.path.join(game_romfs, *en.split("/"))
            source[t] = original_of(root, p, en)
        more.append(t)
    ins = "".join(f"in {in_line(root, t, source.get(t, t))}" + (f" for {ui_pack.language_of(rel)}" if t in english else "")
                  + "\n" for t in ([pack_file] if pack_file else []) + more)
    gave_english = [n for (n, _), t in zip(others, more) if t in english]
    whose = " and ".join((["the puppet pack's"] if pack_path else []) + [f"{n}'s" for n, _ in others])
    keep = os.path.join(win_path, MEMBERS_KEEP)
    orig_path = os.path.join(keep, *rel.split("/"))
    stamp_path = orig_path + ".txt"
    old = read_text(stamp_path)
    head = f"{MEMBERS_HEAD}\nout {file_line(root, path)}\n{ins}"
    # fix-lift-pack-wins-charsel-0143 (rows 1043 905 821 1032): the pack's own Player_Child is its file, or, when the
    # pack wins it (pack_path None), the kept copy of it (its own as shipped): before, the check needed pack_file, so
    # a served pack of our own was never checked and the stamp alone was trusted.
    own_file = own_pack_file(pack_file, orig_path, pack_wins)
    lift_check = rel in PACK_ARCHIVES and own_file is not None and player_liftable(codec, own_file, rel) is True
    if stamp_holds(old, head):
        if lift_check and player_liftable(codec, path, rel) is False:
            # Row 511 G3 (i): never the stamp alone: a pack merged before the ActorParam edit (pack_edit) left the
            # winner's without the LiftableRef; merged again from the kept copy.
            say(f"Actor packs: {win_name}'s {rel} has no LiftableRef though merged at an earlier start: merged again.")
        else:
            say(f"{area_of(rel)}: {win_name}'s {rel} has {whose} members already (merged at an earlier start)."
                + (f" Its {pack_actor(rel)} gives Link his Liftable (checked)." if lift_check else ""))
            return next((int(l.split()[2]) for l in old.split("\n") if l.startswith("fit ") and len(l.split()) == 3), 0)
    ours = stamp_names(old, file_line(root, path)) and os.path.isfile(orig_path)
    if not ours:  # (the mod's own archive: the first start with it, or a new copy of the mod)
        os.makedirs(os.path.dirname(orig_path), exist_ok=True)
        shutil.copyfile(path, orig_path + ".tmp")
        replace_settled(orig_path + ".tmp", orig_path)
    orig_raw, win_data = read_kept(codec, root, area_of(rel), win_name, path, orig_path, stamp_path, ours, say)
    game_data = read_named(codec, game, game_label(game))
    who = {p: f"{n}'s" for n, p in others}
    if pack_path:
        who[pack_path] = "the puppet pack's"
    if rel == CATEGORY_FILE:   # (row 356: a byml table of names, not an archive)
        datas, lengths = [], []
        for mod_path, file in list(reversed([(p, t) for (_, p), t in zip(others, more)])) + (
                [(pack_path, pack_file)] if pack_file else []):
            d = read_named(codec, file, mod_label(root, file, who.get(mod_path, "a mod's")))
            datas.append(d)
            lengths.append((mod_path, len(d)))
        new_data, added = merge_category(win_data, game_data, datas)
        data = codec.pack(new_data, orig_raw) if added else orig_raw
        key = rel[:-3]
        need = size_needed(root, codec, key, len(new_data), lengths + [(win_path, len(win_data))])
        stamp = f"{MEMBERS_HEAD}\nout {os.path.relpath(path, root).replace(os.sep, '/')} {len(data)} {fnv64_bytes(data)}\n{ins}"
        if need:
            stamp += f"fit {key} {need}\n"
        stamp += prev_line(root, path, ours)
        write_atomic(stamp_path, stamp.encode("utf-8"))   # (the stamp first, as merge_rows_one)
        write_atomic(path, data)
        say(f"Menus: the game reads {win_name}'s {rel}; merged in {whose} layouts ({len(added)}: "
            f"{', '.join(added) or 'none'}). Its own copy is kept in {win_name}/{MEMBERS_KEEP}.")
        return need
    if is_barslist(rel):   # (fix-puppet-voices-0144: a byml table of sound lists, not an archive)
        datas, lengths = [], []
        for mod_path, file in list(reversed([(p, t) for (_, p), t in zip(others, more)])) + (
                [(pack_path, pack_file)] if pack_file else []):
            d = read_named(codec, file, mod_label(root, file, who.get(mod_path, "a mod's")))
            datas.append(d)
            lengths.append((mod_path, len(d)))
        new_data, put = merge_barslist(win_data, game_data, datas, pack_last=bool(pack_file))
        data = codec.pack(new_data, orig_raw) if put else orig_raw
        key = rel[:-3]
        need = size_needed(root, codec, key, len(new_data), lengths + [(win_path, len(win_data))])
        stamp = f"{MEMBERS_HEAD}\nout {os.path.relpath(path, root).replace(os.sep, '/')} {len(data)} {fnv64_bytes(data)}\n{ins}"
        if need:
            stamp += f"fit {key} {need}\n"
        stamp += prev_line(root, path, ours)
        write_atomic(stamp_path, stamp.encode("utf-8"))   # (the stamp first, as merge_rows_one)
        write_atomic(path, data)
        voices = [k.split("/", 1)[1] for k in put if k.startswith("BarslistTable/")]
        shown = ", ".join(voices[:6]) + (f" and {len(voices) - 6} more" if len(voices) > 6 else "")
        say(f"Voices: the game reads {win_name}'s {rel}; merged in {whose} sound lists ({len(put)}"
            + (f": {shown}" if shown else "") + f"), so each player's character speaks with its own voice. "
            f"Its own copy is kept in {win_name}/{MEMBERS_KEEP}.")
        return need
    if is_sequence(rel):   # (fix-ootrr-menu-3: an AI file, stored as it is)
        datas, lengths = [], []
        for mod_path, file in list(reversed([(p, t) for (_, p), t in zip(others, more)])) + (
                [(pack_path, pack_file)] if pack_file else []):
            d = read_named(codec, file, mod_label(root, file, who.get(mod_path, "a mod's")))
            datas.append(d)
            lengths.append((mod_path, len(d)))
        data, put = ainb.merge_sequence(win_data, game_data, datas)
        need = size_needed(root, codec, rel, len(data), lengths + [(win_path, len(win_data))])
        stamp = f"{MEMBERS_HEAD}\nout {os.path.relpath(path, root).replace(os.sep, '/')} {len(data)} {fnv64_bytes(data)}\n{ins}"
        if need:
            stamp += f"fit {rel} {need}\n"
        stamp += prev_line(root, path, ours)
        write_atomic(stamp_path, stamp.encode("utf-8"))   # (the stamp first, as merge_rows_one)
        write_atomic(path, data)
        say(f"Menus: the game reads {win_name}'s {rel}; "
            + (f"merged in how {whose} menus go from page to page" if put else f"it has all {whose} changes already")
            + f". Its own copy is kept in {win_name}/{MEMBERS_KEEP}.")
        return need
    games, _ = _members(game_data)
    served = win_data if pack_wins else own_layouts(win_data, games, f"{win_name}'s", rel, say)
    theirs, entries = _members(served)
    # The other mods, the one nearer the winner first (SHARED_NOTE), then the pack (under the mods the list names):
    # a member two of them changed is the nearer one's, as it was when that mod won the file.
    take, both, lengths, ontop, labels_kept, labelled = {}, [], [], [], [], []
    fields_kept, charsel_kept = [], []   # (row 519: actor-pack members merged field by field; his kept on Link's packs)
    made_under = []   # (fix-map-tab-missing-0142: (member, mod) the pack's edit was made on, the pack winning)
    layouts_kept = []   # (fix-owner-pause-tabs-invisible-softlock-0152: (member, [mods kept], [mods lost]))
    names_of = {p: n for n, p in others}
    charsel = {}   # (mod path -> ships_snail_layout, asked once)

    def is_charsel(mod_path):
        if mod_path not in charsel:
            charsel[mod_path] = ships_snail_layout(root, codec, mod_path)
        return charsel[mod_path]
    loaded = []   # (mod path, its members), the nearer mod first, the pack last
    for mod_path, file in list(reversed([(p, t) for (_, p), t in zip(others, more)])) + (
            [(pack_path, pack_file)] if pack_file else []):
        if file in english:   # (its size table sized its English copy, not this one: no length of it)
            their_data = english_stand_in(codec, source[file], english[file], game, root,
                                          who.get(mod_path, "a mod's")[:-2])
        else:
            their_data = read_named(codec, file, mod_label(root, file, who.get(mod_path, "a mod's")))
            lengths.append((mod_path, len(their_data)))
        if mod_path != pack_path:
            their_data = own_layouts(their_data, games, who.get(mod_path, "a mod's"), rel, say)
        loaded.append((mod_path, _members(their_data)[0]))
    pack_has = theirs if pack_wins else next((m for p, m in loaded if p == pack_path), {})
    # fix-owner-pause-tabs-invisible-softlock-0152: a layout two mods other than the pack both changed (an OOTRR
    # nightly seed's Flair panes in MenuOverlay_00 and Character Select's header there): one copy with the changes of
    # each (combine_layouts), else Character Select's when he is one of them (his code needs his strip), else as before.
    carried = {} if is_actor_pack(rel) else carry_layouts(
        games, None if pack_wins else (win_name, theirs),
        [(names_of.get(p, "a mod"), p, m) for p, m in loaded if p != pack_path], is_charsel)
    for mod_path, members in loaded:
        for name, datas in members.items():
            if datas == games.get(name) or datas == theirs.get(name):
                continue   # (left as the game has it, or the winner has the same)
            if mod_path != pack_path and name in carried:
                if name not in take:
                    datas = carried[name][0]
                    made = None
                    if pack_wins:   # (co-op's part made on the combined copy, as on one mod's: made_under below)
                        try:
                            made = pack_edit(rel, name, {**games, **theirs, **take, name: datas}, theirs.get(name),
                                             pack_has)
                        except (ui_pack.UiPackError, OSError, ValueError, KeyError, IndexError, struct.error) as e:
                            say(f"Menus: co-op's {name} could not be made on the mods' ({e}).")
                        if made is not None:
                            made_under.append((name, " and ".join(carried[name][1])))
                    take[name] = made if made is not None else datas
                    layouts_kept.append((name, carried[name][1], carried[name][2]))
                continue
            base = take.get(name, theirs.get(name, games.get(name)))
            if (rel.startswith("Mals/") and name.endswith(".msbt") and base is not None and len(base) == 1
                    and len(datas) == 1 and len(games.get(name) or [b""]) == 1):
                # A message file: label by label (row 224), a label two changed stays the nearer one's (or the
                # winner's). Not a message file written here: the member as below.
                # System's buttons (pause_menu.BUTTON_LABELS, fix-seed-system-button-0153): the pack has our words under
                # every name our button can have, and a name another mod's button has is that mod's: its words win over
                # the pack's, whoever wins the file (ours is the next name in the layout).
                buttons = pause_menu.BUTTON_LABELS if name == pause_menu.PAGES_MSG else ()
                try:
                    gives = pack_labels(base[0], theirs[name][0], buttons) if pack_wins and buttons and name in theirs else ()
                    made, clash = merge_msbt(base[0], (games.get(name) or [None])[0], datas[0], gives=gives)
                    clash = [label for label in clash if label not in buttons]
                except (ValueError, KeyError, IndexError, struct.error):
                    made = None
                if made is not None:
                    if made != base[0]:
                        if theirs.get(name, games.get(name)) != games.get(name) or name in take:
                            labelled.append(name)   # (both kept: the labels of each)
                        take[name] = [made]
                    labels_kept.extend(f"{name} {label}" for label in clash)
                    continue
            if mod_path == pack_path and (name in take or name in both):
                # Row 346: a mod between the winner and the pack changed it too (a Mods-tab seed wins Common, the
                # Character Select mod under it changed MenuOverlay_00): the pack's change is made again on the copy
                # served (that mod's, or the winner's), as when that mod wins. Before, the nearer mod's copy alone
                # was kept: Character Select's - menu strip without co-op's tabs, even after the kit's start.
                made = None
                try:
                    made = pack_edit(rel, name, {**games, **theirs, **take}, datas, pack_has)
                except (ui_pack.UiPackError, OSError, ValueError, KeyError, IndexError, struct.error) as e:
                    say(f"Menus: co-op's {name} could not be made on {win_name}'s ({e}).")
                if made is not None:
                    take[name] = made
                    ontop.append(name)
                    if name in both:
                        both.remove(name)
                continue
            if name in take:
                continue   # (a mod before gave it)
            if theirs.get(name, games.get(name)) == games.get(name):
                take[name] = datas   # (the winner left it as the game has it, or has none)
            elif name not in both:
                made = None
                if pack_wins and not is_actor_pack(rel):
                    # fix-map-tab-missing-0142 (owner, 0.14.1 rc: no Map tab, L/R still reached the Map page): on
                    # Longshot 4 the profile can list coop-puppet last, so the pack wins Common and this mod's change
                    # was dropped: Character Select's MenuOverlay_00 (his header, which shows the strip's slot 3, the
                    # Map once his Characters tab fills slot 0) lost, the pack's strip served alone. The pack's edit is
                    # made on this mod's copy, as when the mod wins (the nearer mod's first: the loop's order).
                    try:
                        made = pack_edit(rel, name, {**games, **theirs, **take, name: datas}, theirs[name],
                                         pack_has)
                    except (ui_pack.UiPackError, OSError, ValueError, KeyError, IndexError, struct.error) as e:
                        say(f"Menus: co-op's {name} could not be made on {names_of.get(mod_path, 'the other mod')}'s "
                            f"({e}).")
                    if made is not None:
                        take[name] = made
                        made_under.append((name, names_of.get(mod_path, "the other mod")))
                        continue
                if mod_path == pack_path:   # (the pack's change made again on the winner's: both kept)
                    try:
                        made = pack_edit(rel, name, {**games, **theirs}, datas, pack_has)
                    except (ui_pack.UiPackError, OSError, ValueError, KeyError, IndexError, struct.error) as e:
                        say(f"Menus: co-op's {name} could not be made on {win_name}'s ({e}).")
                if made is not None:
                    take[name] = made
                    ontop.append(name)
                elif is_actor_pack(rel) and mod_path != pack_path:
                    # Row 519 (PLAYER_PACKS note): field by field; what is left on Link's packs is Character Select's.
                    mine, gone = theirs[name], games.get(name)
                    his = rel in PLAYER_PACKS and is_charsel(mod_path) and not is_charsel(win_path)
                    merged = None
                    if len(mine) == 1 and len(datas) == 1 and gone is not None and len(gone) == 1:
                        try:   # (his copy first when he is the other mod: his fields win where both changed one)
                            merged, clash = (merge_params(gone[0], datas[0], mine[0]) if his
                                             else merge_params(gone[0], mine[0], datas[0]))
                        except (byml.BymlError, ValueError, KeyError, IndexError, TypeError, struct.error):
                            merged = None
                    if merged is not None and not clash:
                        if merged != mine[0]:
                            take[name] = [merged]
                        fields_kept.append(name)
                    elif rel in PLAYER_PACKS and (his or is_charsel(win_path)):
                        if his:
                            take[name] = [merged] if merged is not None else datas
                        elif merged is not None and merged != mine[0]:
                            take[name] = [merged]
                        seed = names_of.get(mod_path, "the other mod") if not his else win_name
                        charsel_kept.append((name, seed))
                    elif merged is not None:   # (another actor pack: the fields of each, the winner's where both)
                        if merged != mine[0]:
                            take[name] = [merged]
                        both.append(name)
                    else:
                        both.append(name)    # (both changed it: the winner's stays)
                else:
                    both.append(name)    # (both changed it: the winner's stays)
    out, done = [], set()
    for n, d in entries:
        if n in take:
            if n not in done:
                out.extend((n, x) for x in take[n])
                done.add(n)
        else:
            out.append((n, d))
    out.extend((n, x) for n in sorted(take) if n not in done for x in take[n])
    out, placeholders = add_snail_placeholders(out)
    out, keys = add_snail_keys(out)
    placeholders = placeholders or keys
    lifted = False
    if rel in PACK_ARCHIVES:
        # fix-lift-pack-wins-charsel-0143: whoever wins and whatever path above took a member (his whole ActorParam
        # when the fields could not be merged, a seed's over both), the served pack gets the pack's own LiftableRef
        # and the LiftableParam member it names.
        own = theirs if pack_wins else None
        if own is None and pack_file is not None:
            with open(pack_file, "rb") as f:
                own = _members(codec.unpack(f.read()))[0]
        try:
            out, lifted = give_liftable(rel, out, own or {})
        except (byml.BymlError, ValueError, KeyError, IndexError, TypeError, struct.error) as e:
            say(f"Actor packs: Link's LiftableRef could not be put on {win_name}'s {rel} ({e}).")
    if take or placeholders or lifted or served is not win_data:
        new_data = sarc.write(out, data_align=16)
        data = codec.pack(new_data, orig_raw)
    else:
        new_data, data = win_data, orig_raw
    # The size the game needs for it: each table's entry for the copy it sized, plus what this one is longer.
    key = rel[:-3] if rel.endswith(".zs") else rel
    need = size_needed(root, codec, key, len(new_data), lengths + [(win_path, len(win_data))])
    rel_out = os.path.relpath(path, root).replace(os.sep, "/")
    stamp = f"{MEMBERS_HEAD}\nout {rel_out} {len(data)} {fnv64_bytes(data)}\n{ins}"
    if need:
        stamp += f"fit {key} {need}\n"
    stamp += tabs_line(rel, out) + prev_line(root, path, ours)
    write_atomic(stamp_path, stamp.encode("utf-8"))   # (the stamp first, as merge_rows_one)
    write_atomic(path, data)
    own_file = own_pack_file(pack_file, orig_path, pack_wins)   # (the kept copy exists now)
    lift_check = rel in PACK_ARCHIVES and own_file is not None and player_liftable(codec, own_file, rel) is True
    if lift_check and player_liftable(codec, path, rel) is False:
        # Row 511 G3 (iii): still none after the merge (the edit raised, or the winner's ActorParam unreadable).
        say(f"Actor packs: {win_name}'s {pack_actor(rel)} has no LiftableRef: {LIFT_NOTE} (every carry of it is "
            "refused).")
    elif lift_check:   # (said before the merge line: the hook's lift line quotes the first line of its actor)
        say(f"Actor packs: {win_name}'s {pack_actor(rel)} gives Link his Liftable (checked"
            + (", put back on it" if lifted else "") + ").")
    lost = "other mod's change" if is_actor_pack(rel) or pack_wins else "co-op part"
    say(f"{area_of(rel)}: the game reads {win_name}'s {rel}; merged in {whose} members ({len(take)}: "
        f"{', '.join(sorted(take)) or 'none'}). Its own copy is kept in {win_name}/{MEMBERS_KEEP}."
        + (f" Both changed {', '.join(sorted(ontop))}: co-op's part made on {win_name}'s (both kept)."
           if ontop else "")
        + "".join(f" Both changed {n}: co-op's part made on {m}'s (both kept)." for n, m in sorted(made_under))
        + "".join(f" Both changed {n}: the fields of each kept." for n in sorted(fields_kept))
        + "".join(f" Both changed {n}: Character Select's kept so its characters can be shown ({seed}'s change of it"
                  f" is missing)." for n, seed in sorted(charsel_kept))
        + "".join(f" {' and '.join(kept)} changed {n}: the changes of each kept." if not lost else
                  f" {' and '.join(kept + lost)} changed {n}: Character Select's kept (his - menu needs it; "
                  f"{' and '.join(lost)}'s change of it is missing)." for n, kept, lost in sorted(layouts_kept))
        + (f" Both changed {', '.join(sorted(both))}: {win_name}'s kept (the {lost} of it is missing)." if both else "")
        + (f" More than one changed {', '.join(sorted(set(labelled)))}: the labels of each kept." if labelled else "")
        + (f" A label both changed, the nearer mod's kept: {', '.join(labels_kept)}." if labels_kept else "")
        + (f" {', '.join(gave_english)}: no archive in this language, its English messages taken."
           if gave_english else "")
        + (" Character Select's screens got co-op's part (his Customize screen's placeholders and keys, his picker's"
           " names readable)." if placeholders else ""))
    return need


def fit_ok(table, fit):
    return all((table.get(k) or 0) >= n for k, n in fit.items())


def apply_fit(table, fit):
    """Raises the entries in fit (never lowers one). How many it raised."""
    raised = 0
    for k, n in sorted(fit.items()):
        if (table.get(k) or 0) < n:
            if table.get(k) is None:
                table.add_new(k, n)
            else:
                table.set(k, n)
            raised += 1
    return raised


def drop_keep(root, win_path, fname):
    """Removes the kept copy of the mod's own `fname` and, when it names that table, the stamp (the keep folder when
    that leaves it empty). Whether the kept copy is still the table's original is for the caller to say."""
    keep = os.path.join(win_path, KEEP_DIR)
    kept = os.path.join(keep, fname)
    if not os.path.isfile(kept):
        return
    os.remove(kept)
    rel = os.path.relpath(os.path.join(win_path, *RESOURCE, fname), root).replace(os.sep, "/")
    stamp = read_text(os.path.join(keep, STAMP))
    if stamp is not None and (stamp.split("\n")[1:2] or [""])[0].startswith(f"out {rel} "):
        os.remove(os.path.join(keep, STAMP))
    try:
        os.rmdir(keep)
    except OSError:
        pass   # (another table's copy or stamp is in there)


def fit_in_place(root, codec, win_name, win_path, fname, fit, say, what=None):
    """The size table the game reads, left as it is otherwise (one of our seeds, or the pack's alone), with the merged
    RSDB tables' entries raised. Raised from the table as the mod shipped it (original_table), which the first start
    that raises anything keeps in `_coop-size-table` with a stamp as merge_one does (undo puts it back): a second
    start finds nothing to do, and a table that needs less now (also none: `fit` empty) is not left with an earlier
    start's raise. A new table put in the mod that already holds the fit leaves no kept copy of the old one."""
    path = os.path.join(win_path, *RESOURCE, fname)
    source = original_table(root, win_path, fname)
    with open(source, "rb") as f:
        raw = f.read()
    table = codec.load(raw)
    keep = os.path.join(win_path, KEEP_DIR)
    if not apply_fit(table, fit):
        if source != path:   # (the original needs nothing now: an earlier start's raise goes, the mod's own table is back)
            write_atomic(path, raw)
            shown = "the puppet pack" if is_pack(win_name) else win_name
            say(f"Size tables: {shown}'s needs no raise now; its own table is back.")
        # (else a new table, which holds the fit already: the kept copy and stamp of the old one are of no use)
        drop_keep(root, win_path, fname)
        return
    data = codec.save(table, raw)
    with open(path, "rb") as f:
        if f.read() == data:
            return
    ours = source != path   # (an earlier start's raise is in the mod: the kept copy is the original)
    if not ours:   # (the mod's own table: a new seed or pack put there, or the first start with it)
        os.makedirs(keep, exist_ok=True)
        shutil.copyfile(path, os.path.join(keep, fname) + ".tmp")
        replace_settled(os.path.join(keep, fname) + ".tmp", os.path.join(keep, fname))
    rel = os.path.relpath(path, root).replace(os.sep, "/")
    # (the stamp before the table, with the replaced raise as `prev`, as merge_one)
    write_atomic(os.path.join(keep, STAMP),
                 stamp_text(root, path, [], f"{rel} {len(data)} {fnv64_bytes(data)}", fit,
                            prev_line(root, path, ours)).encode("utf-8"))
    write_atomic(path, data)
    shown = "the puppet pack" if is_pack(win_name) else win_name
    names = sorted(fit)
    listed = ", ".join(names[:3]) + (f" and {len(names) - 3} more" if len(names) > 3 else "")
    head = what or f"the game reads {shown}'s; raised the entries of the merged actor tables"
    say(f"Size tables: {head} ({listed}). Its own table is kept in {win_name}/{KEEP_DIR}.")


def has_keep(win_path, fname):
    return os.path.isfile(os.path.join(win_path, KEEP_DIR, fname))


# Row 506 (chubblex, 0.13.2: "crash every time entering Goron City"): a randomizer seed made elsewhere (ootrando.com's
# custom seeds: zz_OOTRR-CUSTOM) adds actor packs of its own (Obj_Rando_BrokenRock_A_01: the game's rock with 11
# Components for 9) with entries near the game's, short for the parse heap: the rc12 crash frame for frame. At each
# start every enabled mod's actor packs but ours (the puppet pack, our own seeds: sized beside their tables) are held to
# size_guard.other_shorts against the entry the game will read (the game's table and every enabled mod's as shipped,
# the largest: Longshot 3.2 merges them all, host/mods.c restbl_merge), and each short entry goes into `fit` of the
# table the game reads (merge_mods). The scan (zstd, SARC, byml) is kept in OTHER_ACTORS_FILE beside the mods, keyed by
# each scanned pack's and each table's length and time: a start with the same mods reads only that file. With no
# other mod's actor pack nothing is read or written (no new stamp line: nothing is merged again).
OTHER_ACTORS_FILE = "coop-other-actors.txt"
OTHER_ACTORS_HEAD = "coop-other-actors 2"   # (2: the mods' loose files too)
OTHER_ACTORS_SAY = 200   # (packs to read at a start above which a line says it is reading them)


def _stat_line(root, path):
    st = os.stat(path)
    return f"{os.path.relpath(path, root).replace(os.sep, '/')} {st.st_size} {st.st_mtime_ns}"


# fix-models-size-table-clash-0144 (a model maker, v0.14.3: a drop-in Zora tunic never shown): a loose file a mod ships
# without an entry loads, but one whose path has the crc32 of any entry in the table the game reads gets that file's
# size. The table holds some 49,000 entries of the puppet pack beside the game's, so his roughness texture (401,520
# bytes) got a 16,040 byte entry the merge had put there. The same goes for a drop-in that grew a game's file. So every
# enabled mod's loose .zs files (but ours, and what other steps size: LOOSE_SKIP) that find an entry are measured by
# their own unpacked size (the frame's header) and a short entry is raised as the actor packs' are.
LOOSE_SKIP = ("System/", "RSDB/", "GameData/", "Mals/", "UI/Layout2Archive/", BARSLIST_DIR + "/")


def _loose_files(path):
    """[(romfs path, length, time)] of a mod's .zs files outside LOOSE_SKIP, sorted."""
    out, stack = [], [(os.path.join(path, "romfs"), "")]
    while stack:
        d, prefix = stack.pop()
        try:
            with os.scandir(d) as it:
                for e in it:
                    rel = prefix + e.name
                    if e.is_dir():
                        if not (rel + "/").startswith(LOOSE_SKIP) and not e.is_symlink():
                            stack.append((e.path, rel + "/"))
                    elif rel.endswith(".zs") and rel != CATEGORY_FILE:
                        st = e.stat()
                        out.append((rel, st.st_size, st.st_mtime_ns))
        except OSError:
            continue
    return sorted(out)


class GameLengths:
    """Whether the game has a file and its unpacked length: from its RomFS folder, or from its .nup where the folder
    holds only the files the merge takes out of it (game_romfs)."""

    def __init__(self, romfs, game=""):
        self.romfs, self.game, self._nup = romfs, game, None

    def close(self):
        if self._nup:
            self._nup.close()

    def of(self, rel):
        """The unpacked length of the game's file; None when it has none of that path; -1 when that cannot be said."""
        p = os.path.join(self.romfs, *rel.split("/"))
        if os.path.isfile(p):
            return _unpacked_length(p)
        if os.path.isdir(os.path.dirname(p)) and not self.game:
            return None
        if not self.game:
            return -1
        try:
            if self._nup is None:
                self._nup = nup.Nup(self.game)
            d, _, name = rel.rpartition("/")
            if self._nup.listdir(d).get(name, ("",))[0] != "f":
                return None
            n = zs.frame_content_size(self._nup.read(rel))
            return -1 if n is None else n
        except Exception:   # (a .nup that cannot be read: measured without the game's file)
            return -1


def _unpacked_length(path):
    """A .zs file's unpacked length by its frame header; -1 when it does not say."""
    try:
        with open(path, "rb") as f:
            n = zs.frame_content_size(f.read(18))
    except (OSError, ValueError):
        return -1
    return -1 if n is None else n


def loose_shorts(root, files, path, game_table, entry_of, lengths):
    """[size_guard.Short] of a mod's loose files (_loose_files) whose entry in the table the game reads is too small."""
    out = []
    for rel, _size, _time in files:
        key = rel[:-len(".zs")]
        entry = entry_of(key)
        if not entry:   # (none: the game measures the file itself)
            continue
        length = _unpacked_length(original_of(root, path, rel))   # (a merged pack's growth is merge_members' fit)
        if length < 0:
            continue
        least = rstb.least_entry(key, length)
        need = rstb.entry_for(key, length)
        theirs = game_table.get(key)
        if theirs and key.endswith(".bfres"):
            # (a model's room over its length grows with its parts: by the game's own model, or all of it when the row
            # is another file's)
            game = lengths.of(rel)
            if game is None:
                least = need
            elif game >= 0:
                least = need = theirs + max(0, length - game)
        if entry < least:
            out.append(size_guard.Short("", key, entry, need, "a loose file"))
    return out


def _actor_packs(path):
    return [f for f in files_in(os.path.join(path, "romfs", "Pack", "Actor")) if f.endswith(".pack.zs")]


def other_actor_fit(root, romfs, order, codec, say=print, game=""):
    """{table name: {path: entry}}: the entries other mods' actor packs (row 506) and loose files (loose_shorts) need in
    the table the game reads; {} when no other enabled mod has any (nothing read, nothing written) or the game's romfs
    is not given. `game`: the .nup `romfs` was taken out of."""
    cache = os.path.join(root, OTHER_ACTORS_FILE)
    others = [(n, p) for n, p in order if not is_pack(n) and not is_ours(n, p)] if romfs else []
    loose = [(n, p, fs_) for n, p in others for fs_ in [_loose_files(p)] if fs_]
    scanned = [(n, p, fs_) for n, p in others for fs_ in [_actor_packs(p)] if fs_]
    game_tables = glob.glob(os.path.join(romfs, *size_guard.TABLE_GLOB)) if romfs else []
    if not (scanned or loose) or len(game_tables) != 1:
        if os.path.isfile(cache):
            os.remove(cache)
        return {}
    fname = os.path.basename(game_tables[0])
    tables = []   # (each enabled table as it shipped, named by its place and its bytes: a merge's rewrite is the same)
    for n, p in order:
        # fix-rando-players-0142: not our seeds. A seed made again beside the raised pack table holds the raise, so
        # the next merge found no short entry, wrote the pack's table without it, and the seed was stale again (the
        # pack's table flipped at every start). The fit depends only on the game, the pack and the other mods.
        if is_ours(n, p):
            continue
        if fname in tables_of(p):
            t = os.path.join(p, *RESOURCE, fname)
            with open(original_table(root, p, fname), "rb") as f:
                tables.append((t, f.read()))
    key = [OTHER_ACTORS_HEAD, "game " + _stat_line(romfs, game_tables[0])]
    key += [f"table {os.path.relpath(t, root).replace(os.sep, '/')} {hashlib.sha1(raw).hexdigest()}" for t, raw in tables]
    key += ["pack " + _stat_line(root, os.path.join(p, "romfs", "Pack", "Actor", f)) for _, p, fs_ in scanned for f in fs_]
    key += [f"file {n} {rel} {size} {time_ns}" for n, _, fs_ in loose for rel, size, time_ns in fs_]
    key_line = "key " + hashlib.sha1("\n".join(key).encode("utf-8")).hexdigest()
    old = (read_text(cache) or "").split("\n")
    if old[:2] == [OTHER_ACTORS_HEAD, key_line]:
        fit, mods, of_files = {}, [], []
        for line in old[2:]:
            w = line.split(" ")
            if w[0] == "fit" and len(w) == 3:
                fit[w[1]] = int(w[2])
            elif w[0] == "mod" and len(w) >= 6:
                mods.append(" ".join(w[1:-4]))
            elif w[0] == "loose" and len(w) >= 6:
                of_files.append(" ".join(w[1:-4]))
        for m in mods:
            say(f"Size tables: {m}: its actors have the room they need (given at an earlier start).")
        for m in of_files:
            say(f"Size tables: {m}: its files have the room they need (given at an earlier start).")
        return {fname: fit} if fit else {}
    count = sum(len(fs_) for _, _, fs_ in scanned)
    if count > OTHER_ACTORS_SAY:
        say(f"Size tables: reading {count} actor packs of other mods (once, until they change)...")
    loaded = [codec.load(raw) for _, raw in tables]
    with open(game_tables[0], "rb") as f:
        game_table = codec.load(f.read())

    def entry_of(path):
        return max([game_table.get(path) or 0] + [t.get(path) or 0 for t in loaded])

    def read_packs(folder, names):
        for f in names:
            try:
                with open(os.path.join(folder, f), "rb") as h:
                    members = sarc.read(codec.unpack(h.read()))
            except Exception as e:   # (a broken pack: struct.error, zstd, a cut file; left out, the start goes on)
                say(f"Size tables: {os.path.relpath(os.path.join(folder, f), root if folder.startswith(root) else romfs)}"
                    f" could not be read ({type(e).__name__}): left out of the actor check.")
                continue
            yield f[:-len(".pack.zs")], members

    game_dir = os.path.join(romfs, "Pack", "Actor")
    game_packs = read_packs(game_dir, sorted(f for f in os.listdir(game_dir) if f.endswith(".pack.zs"))) if scanned else ()
    # (fix-size-tables-memory-0144: lazy, one pack in memory at a time; other_shorts keeps a small record per member
    # with an entry, never the bytes. Every member of every pack at once ran out of memory with large mods.)
    mod_packs = ((n, read_packs(os.path.join(p, "romfs", "Pack", "Actor"), fs_)) for n, p, fs_ in scanned)
    shorts = size_guard.other_shorts(game_packs, game_table, mod_packs, entry_of) if scanned else []
    fit, per_mod = {}, {}
    for s in shorts:
        fit[s.path] = max(fit.get(s.path, 0), s.need)
        per_mod.setdefault(s.actor.split(": ", 1)[0], []).append(s)
    lines = [OTHER_ACTORS_HEAD, key_line]
    for m, ss in sorted(per_mod.items()):
        first = ss[0]
        n = len({x.path for x in ss})
        say(f"Size tables: {m}: {n} files of its actors given more room ({first.path} {first.entry} -> {first.need}).")
        lines.append(f"mod {m} {n} {first.path} {first.entry} {first.need}")
    lengths = GameLengths(romfs, game)
    try:
        for m, p, fs_ in loose:
            ss = loose_shorts(root, fs_, p, game_table, entry_of, lengths)
            if not ss:
                continue
            for s in ss:
                fit[s.path] = max(fit.get(s.path, 0), s.need)
            first = ss[0]
            say(f"Size tables: {m}: {len(ss)} of its files given more room: the entry they found is too small (another "
                f"file's, or the game's smaller one): {first.path} {first.entry} -> {first.need}.")
            lines.append(f"loose {m} {len(ss)} {first.path} {first.entry} {first.need}")
    finally:
        lengths.close()
    lines += [f"fit {k} {v}" for k, v in sorted(fit.items())]
    write_atomic(cache, ("\n".join(lines) + "\n").encode("utf-8"))
    return {fname: fit} if fit else {}


def merge_mods(root, romfs, say=print, fit=None, game=""):
    """Merges the winning table of each table name. Returns the number of tables it could not merge.
    `fit` (merge_rows): RSDB entries the table the game reads must hold at least. Other mods' actor packs add theirs
    (other_actor_fit, row 506); when one of our seeds wins, those go into the puppet pack's own table instead (kit-owned:
    Longshot merges every enabled table, the largest entry wins), never into a seed or another mod's folder."""
    base_fit = fit or {}
    codec = Codec(romfs)
    try:
        actor_fit = other_actor_fit(root, romfs, load_order(root), codec, say, game)
    except Exception as e:   # (never stops a start: the tables are merged as before)
        say(f"Size tables: other mods' actors could not be checked ({type(e).__name__}: {e}).")
        actor_fit = {}
    on, seeds = order_and_seeds(root)
    order = [(n, p, tables_of(p)) for n, p in on]
    failed = 0
    pack_path = next((p for n, p, _ in order if is_pack(n)), None)
    for fname in sorted({f for _, _, fs_ in order for f in fs_}):
        having = copies([(n, p) for n, p, fs_ in order if fname in fs_], lambda p: True, seeds)
        win_name, win_path = having[-1]
        extra = actor_fit.get(fname, {})
        if (is_ours(win_name, win_path) and pack_path and not is_pack(win_name)
                and any(is_pack(n) for n, _ in having)):
            # (our seed wins: the actors' entries in the pack's own table, which the seed's stamp names as it shipped
            # (original_table), so the seed is not made again; none now: an earlier raise goes, the pack's table back)
            if extra or has_keep(pack_path, fname):
                try:
                    fit_in_place(root, codec, pack_dir(), pack_path, fname, extra, say,
                                 "raised other mods' actor entries in the puppet pack's table (the game merges it in)")
                except (OSError, ValueError, MergeError) as e:
                    say(f"Size tables: the puppet pack's could not take other mods' actor sizes ({e}).")
                    failed += 1
            extra = {}
        fit = dict(base_fit)
        for k, n in extra.items():
            fit[k] = max(fit.get(k, 0), n)
        if is_pack(win_name):
            # The puppet pack wins (another mod sorts under it by name, e.g. "bestbuddy" < "contents/", and the Mods
            # list does not name it): that mod's entries go into the pack's table, else a file it made larger has no
            # size the game accepts and the game aborts at the start (player report 101). Our seeds are left out:
            # each is built beside every other table, and the pack's table changing makes them be built again.
            others = [(n, p) for n, p in having[:-1] if not is_ours(n, p)]
            if not others:  # (the pack's table alone, or with our seeds only)
                if fit or has_keep(win_path, fname):
                    try:
                        fit_in_place(root, codec, win_name, win_path, fname, fit, say)
                    except (OSError, ValueError, MergeError) as e:
                        say(f"Size tables: the puppet pack's could not take the merged actor tables' sizes ({e}).")
                        failed += 1
                continue
            pack_in = []
        else:
            # Our seed wins: the other mods' tables (the puppet pack's among them) are merged into it as into any mod
            # (merge_one: its `in` lines name each input as it shipped), so a pack or mod made again after the seed
            # has its entries in the table the game reads at this start. coop_rando (SeedMergedIn / BuiltCurrent)
            # takes a seed whose stamp's `in` lines are the other mods' tables now as built beside them: no
            # refresh, no hold, no restart (seed-rows-fit). Other seeds and the control folder stay out, as above.
            ours = is_ours(win_name, win_path)
            others = [(n, p) for n, p in having[:-1] if not is_ours(n, p)] if ours else having[:-1]
            if not others:  # (one table, or our seed alone: left as it is but the fit)
                if fit or has_keep(win_path, fname):
                    try:
                        fit_in_place(root, codec, win_name, win_path, fname, fit, say)
                    except (OSError, ValueError, MergeError) as e:
                        failed += 1
                        if went_away(having):
                            continue
                        say(f"Size tables: {win_name}'s could not take the merged actor tables' sizes ({e}): the "
                            "other players can't be shown with it on.")
                continue
            pack_in = [] if ours else [p for n, p in others if is_pack(n)]
        try:
            merged_before = os.path.isfile(os.path.join(win_path, KEEP_DIR, STAMP))
            if pack_in and len(others) == 1 and not merged_before:
                own = load_table(codec, win_path, fname)
                missing = missing_pack_entries(own, load_table(codec, pack_in[0], fname, root))
                if not fit_ok(own, fit):
                    missing += 1  # (the merged actor tables need larger entries: merged, never 'contains')
                if missing == 0:
                    write_mark(root, win_path, fname, "contains")
                    say(f"Size tables: the game reads {win_name}'s, which holds every puppet pack entry already "
                        "(left as it is): the other players can be shown.")
                    continue
            failed += merge_one(root, codec, fname, win_name, win_path, others, say, fit)
        except (OSError, ValueError, MergeError) as e:
            failed += 1
            if went_away(having):
                continue
            remove_mark(win_path)  # (an old mark must not keep the puppets on)
            say(f"Size tables: {win_name} could not be merged ({e}): the other players can't be shown with it on.")
    return failed


def menu_files(pack_path):
    """The pack's files that replace files the game reads at boot (build.py --title-rows / --pause-tab: each language's
    Mals archive, the Title and Common layout archives), from its coop_puppet.json: [romfs path], [] when none."""
    import json
    try:
        with open(os.path.join(pack_path, "coop_puppet.json"), "rb") as f:
            m = json.loads(f.read().decode("utf-8"))
    except (OSError, ValueError):
        return []
    keys = m.get("menu_keys")
    if not isinstance(keys, list) or not all(isinstance(k, str) for k in keys):
        keys = list(ui_pack.OLD_MENU_KEYS)
    out = []
    for key in keys:
        for rel in m.get(key) or []:
            if isinstance(rel, str) and rel and rel not in out:
                out.append(rel)
    return out


def charsel_native_parked(pack_path):
    """Whether co-op's own Characters tab's files (coop_puppet.json "charsel_native", one of the menu lists) are kept
    aside in <pack>/_coop-menus (guard_menus, park_menus, the kit's Move-KitMenuFilesAside) and not in the pack's romfs.
    The tab's code patch (charsel-native.ips in the pack's exefs) must go with them: the game built with the tab's code
    over the game's own three-tab menu files said MsgNotFound on slot 0, lost the Map tab and left L dead. So the kit's
    code-patch rule (kit-paths.ps1 Sync-KitCharselNativePatch, build.sh charsel_native_sync) leaves the code out while
    this is true, and the start parks or puts back before that rule runs."""
    import json
    try:
        with open(os.path.join(pack_path, "coop_puppet.json"), "rb") as f:
            m = json.loads(f.read().decode("utf-8"))
    except (OSError, ValueError):
        return False
    rels = m.get("charsel_native") if isinstance(m, dict) else None
    for rel in rels if isinstance(rels, list) else []:
        if not isinstance(rel, str) or not rel:
            continue
        parts = rel.split("/")
        if (os.path.isfile(os.path.join(pack_path, MENU_KEEP, *parts))
                and not os.path.isfile(os.path.join(pack_path, "romfs", *parts))):
            return True
    return False


def _menu_short(codec, order, pack_path, files):
    """(the mod whose size table the game reads, how many of the menu files it holds smaller than the pack's own table
    does), or (None, 0) when the game reads the pack's own table or one that holds every menu file's size."""
    for fname in tables_of(pack_path):
        having = [(n, p) for n, p in order if fname in tables_of(p)]
        win_name, win_path = having[-1]
        if is_pack(win_name):
            continue
        theirs, ours = load_table(codec, win_path, fname), load_table(codec, pack_path, fname)
        short = 0
        for rel in files:
            key = rel[:-3] if rel.endswith(".zs") else rel
            need = ours.get(key)
            if need is not None and (theirs.get(key) or -1) < need:
                short += 1
        if short:
            return win_name, short
    return None, 0


def guard_menus(root, romfs, say=print, put_back=True):
    """The menu files only where the game can load them. They are larger than the game's own (more labels, more panes),
    so the size table the game reads must hold the pack's sizes for them: the game loads a file larger than its entry
    as a failed resource, and the language archive failing at boot crashed the game (0xc0000005 reading guest 0x8 in
    sead::MainThread after 'prompts: switch icons': a copy of an older pack left in mods/contents as
    coop-puppet.old-b26 sorted after the pack, so its table won). When another mod's table wins and lacks them (a
    merge that failed), the menu files go to
    <pack>/_coop-menus (beside its romfs: the game never reads them there) and the game keeps its own menus (the module
    keeps the title rows and the pause tab off without their panes). They go back at the first start the table holds
    them again; a pack made since (its files in romfs again) drops the kept copies. Returns 1 when it could not move
    a file, else 0.
    put_back=False (--in-game: the game runs this merge itself, at a start the kit did not make, player report 288):
    files kept aside stay there. The game was built without the code that goes with them (charsel_native_parked), and
    the game cannot build itself; the next start with the kit puts them back and builds."""
    order = load_order(root)
    pack_path = next((p for n, p in order if is_pack(n)), None)
    if pack_path is None:
        return 0
    files = menu_files(pack_path)
    if not files:
        return 0
    keep = os.path.join(pack_path, MENU_KEEP)
    try:
        win_name, short = _menu_short(Codec(romfs), order, pack_path, files)
    except (OSError, ValueError, MergeError) as e:
        win_name, short = f"a mod's (it could not be read: {e})", len(files)
    try:
        if short:
            moved = 0
            for rel in files:
                src = os.path.join(pack_path, "romfs", *rel.split("/"))
                if os.path.isfile(src):
                    dst = os.path.join(keep, *rel.split("/"))
                    os.makedirs(os.path.dirname(dst), exist_ok=True)
                    replace_settled(src, dst)
                    moved += 1
            if moved or os.path.isdir(keep):
                say(f"Menus: the game reads {win_name}'s size table, which lacks the sizes of {short} of the puppet "
                    "pack's menu files: the title's co-op rows and the pause menu's Multiplayer tab are off this start "
                    "(the game's own menus; co-op still works from the Minus menu). Turn that mod off, or merge the "
                    "pack's entries into its table, and they come back.")
            return 0
        if not put_back:
            if os.path.isdir(keep):
                say("Menus: the puppet pack's menu files stay aside this start (the game was built without them): "
                    "start the game with Start Squadala and they come back.")
            return 0
        back = 0
        for rel in files:
            src = os.path.join(keep, *rel.split("/"))
            dst = os.path.join(pack_path, "romfs", *rel.split("/"))
            if not os.path.isfile(src):
                continue
            if os.path.isfile(dst):  # (a pack made since: its own file is the one)
                os.remove(src)
                continue
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            replace_settled(src, dst)
            back += 1
        if os.path.isdir(keep):
            shutil.rmtree(keep, ignore_errors=True)
        if back:
            say(f"Menus: the size table the game reads holds the puppet pack's menu files again: the title's co-op "
                f"rows and the pause menu's Multiplayer tab are back ({back} files).")
        return 0
    except OSError as e:
        say(f"Menus: the puppet pack's menu files could not be moved ({e}).")
        return 1


def park_menus(root, say=print):
    """Row 235's other doors: a merge that could not finish (no zstandard package, an unreadable file) cannot say whether
    the size table the game reads holds the menu files' sizes, and a pack's larger menu files over a smaller entry
    crashed the game at the title. So, unchecked, they go to <pack>/_coop-menus as in guard_menus; the next run that can
    check puts them back. Returns the number of files moved (never raises)."""
    moved = 0
    try:
        order = load_order(root)
        pack_path = next((p for n, p in order if is_pack(n)), None)
        if pack_path is None:
            return 0
        # Only where another mod that is on could win a table the pack has (the last mod in the load order having that
        # table name is the one the game reads): when the pack's own table wins, its menus are safe, no check needed.
        if all(is_pack(having[-1][0])
               for having in ([(n, p) for n, p in order if fname in tables_of(p)] for fname in tables_of(pack_path))
               if having):
            return 0
        keep = os.path.join(pack_path, MENU_KEEP)
        for rel in menu_files(pack_path):
            src = os.path.join(pack_path, "romfs", *rel.split("/"))
            if os.path.isfile(src):
                dst = os.path.join(keep, *rel.split("/"))
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                replace_settled(src, dst)
                moved += 1
    except OSError:
        pass
    if moved:
        say(f"Menus: the title's co-op rows and the pause menu's Multiplayer tab are off this start ({moved} files "
            "kept aside: the size tables could not be checked); the next start that can merge puts them back.")
    return moved


# fix-screen-rows-no-layout-0143 (row 1098: the game closed ~70 s after a start, SceneLowPriority reading guest 0x58).
# The game's SeqOneShotLoadScreenByLifetimeGroup makes every UIScreen row of a LifetimeGroup; main+0x43a0e0 asks the
# row's layout archive for '<BodyLayoutFile>.buil' and uses the answer unchecked, so a row whose layout is in no archive
# of its ArchiveCategory (the file the game reads: the last mod on that ships it, else the game's own) is a null read at
# the first load of its group. Co-op's screens (CoopTalk_00, CoopChat_00, CoopFormSwap_00, CoopMenu_00: Resident,
# Common) have their .buil only in the pack's Common archive, so every door that leaves the winning screens table with
# our rows and the winning Common without our layouts closes the game: the pack gone or half there while a seed's
# merged table keeps them, its Common set aside (guard_menus, park_menus, the kit's Move-KitMenuFilesAside) under a
# seed's merged table, a Common merge that failed in a winner (merge_members) beside rows merged in (merge_rows). So,
# last, on the files as the game will read them: such a row goes from the winning table (and its name from the layout
# category table, in step), and comes back at the next start that can make it.
SCREENS_TABLE_GLOB = "UIScreen.Product.*.rstbl.byml.zs"   # (ui_pack.SCREEN_GLOB, under RSDB)
SCREENS_KEEP = "_coop-screens"   # the pack's own copy of a file this check took rows out of (put back at each start)
SCREENS_HEAD = "coop-screens 1"
SCREENS_OFF = "off"              # (a merge stamp's line after 'out': the file lost rows, merged again at the next start)
LAYOUT_ARCHIVE = "UI/Layout2Archive/{}.Product.100.Nin_Ounce_NVN2.blarc.zs"   # (pause_menu.COMMON_ARCHIVE for Common)
COOP_LAYOUT = "Coop"             # co-op's own layouts' names start so (coop_talk, coop_chat, form_swap_ui, coop_menu)


def put_back_screens(root, say=print):
    """The pack's own files the last start's check_screen_rows took rows out of, back (only over the file that check
    wrote: a pack made since keeps its own). Run before every merge, so each start checks the pack as it shipped."""
    pack = next((p for n, p in find_mods(root).items() if is_pack(n)), None)
    keep = os.path.join(pack, SCREENS_KEEP) if pack else None
    if not keep or not os.path.isdir(keep):
        return 0
    back = 0
    for dirpath, _, fnames in os.walk(keep):
        for f in fnames:
            if f.endswith((".txt", ".tmp")):
                continue
            kept = os.path.join(dirpath, f)
            rel = os.path.relpath(kept, keep)
            target = os.path.join(pack, "romfs", rel)
            stamp = read_text(kept + ".txt")
            if os.path.isfile(target) and stamp_names(stamp, file_line(root, target)):
                replace_settled(kept, target)
                back += 1
    shutil.rmtree(keep, ignore_errors=True)
    return back


def _served(order, romfs, rel):
    """(the mod name or None for the game's own, its path) of the file `rel` the game reads; (None, None) when no copy."""
    having = [(n, p) for n, p in order if os.path.isfile(os.path.join(p, "romfs", *rel.split("/")))]
    if having:
        n, p = having[-1]
        return n, os.path.join(p, "romfs", *rel.split("/"))
    game = os.path.join(romfs, *rel.split("/")) if romfs else ""
    return (None, game) if os.path.isfile(game) else (None, None)


def _drop_in_winner(root, codec, win_name, win_path, rel, old_raw, new_plain, keep_name, what, say):
    """Writes `new_plain` (the winner's file without the rows that cannot load) over the winner's `rel`. The pack's own
    copy goes to <pack>/SCREENS_KEEP (put_back_screens); a copy a merge wrote (its kept copy under keep_name and a stamp
    naming the file there now) gets SCREENS_OFF in its stamp, so the next start merges it again from the mod's own.
    Returns True when written; False (said) for a mod's own file, never edited here."""
    path = os.path.join(win_path, "romfs", *rel.split("/"))
    data = codec.pack(new_plain, old_raw)
    out_line = f"{os.path.relpath(path, root).replace(os.sep, '/')} {len(data)} {fnv64_bytes(data)}"
    if is_pack(win_name):
        kept = os.path.join(win_path, SCREENS_KEEP, *rel.split("/"))
        os.makedirs(os.path.dirname(kept), exist_ok=True)
        if not os.path.isfile(kept):
            shutil.copyfile(path, kept + ".tmp")
            replace_settled(kept + ".tmp", kept)
        write_atomic(kept + ".txt", f"{SCREENS_HEAD}\nout {out_line}\n".encode("utf-8"))
        write_atomic(path, data)
        return True
    stamp_path = os.path.join(win_path, keep_name, *rel.split("/")[1 if keep_name == ROWS_KEEP else 0:]) + ".txt"
    old = read_text(stamp_path)
    if not (os.path.isfile(stamp_path[:-4]) and stamp_names(old, file_line(root, path))):
        say(f"Screens: {win_name}'s {rel} has {what}, which the game cannot make (their layout is in no archive it "
            f"reads): the game can close when it loads them. Not changed (that mod's own file); turn it off or move it "
            f"under the co-op puppet pack.")
        return False
    lines = old.split("\n")
    rest = [l for l in lines[2:] if not l.startswith(SCREENS_OFF + " ")]
    write_atomic(stamp_path, "\n".join(lines[:1] + ["out " + out_line, f"{SCREENS_OFF} {what}"] + rest).encode("utf-8"))
    write_atomic(path, data)
    return True


def check_screen_rows(root, romfs, say=print, union=None):
    """See the note above. Returns 1 when a row the game cannot make stays in the table it reads (or the check could
    not run), else 0. Never raises. union: the game reads an archive as every enabled copy's members together
    (Longshot 4, --profile: the lowest mod's member where two ship one), not the last mod's whole file; None: as
    this run's mods folder is."""
    if union is None:
        union = _profile["dir"] is not None
    try:
        return _check_screen_rows(root, romfs, say, union)
    except Exception as e:   # (a file it could not read: said; the merge's other steps stand)
        say(f"Screens: the co-op screens could not be checked against their layouts ({type(e).__name__}: {e}).")
        return 1


def _check_screen_rows(root, romfs, say, union):
    order = load_order(root)
    codec = Codec(romfs)
    names = {}   # (archive rel: its members' names, or None when the game reads no copy of it)

    def members(cat):
        rel = LAYOUT_ARCHIVE.format(cat)
        if rel not in names:
            if union:
                game = os.path.join(romfs, *rel.split("/")) if romfs else ""
                paths = [os.path.join(p, "romfs", *rel.split("/")) for _, p in order] + [game]
                paths = [p for p in paths if p and os.path.isfile(p)]
            else:
                paths = [p for p in [_served(order, romfs, rel)[1]] if p]
            names[rel] = None if not paths else set()
            for path in paths:
                with open(path, "rb") as f:
                    names[rel] |= set(sarc.read(codec.unpack(f.read())))
        return names[rel]

    def loads(layout, cats):
        """True / False, or None when it cannot tell (a category whose archive is nowhere to read: the game's own)."""
        found = [members(c) for c in cats if isinstance(c, str) and c]
        if any(m is not None and layout + ".buil" in m for m in found):
            return True
        return False if all(m is not None for m in found) or layout.startswith(COOP_LAYOUT) else None

    failed = 0
    off_layouts = set()
    for fname in sorted({f for _, p in order for f in rsdb_tables_of(p) if fnmatch.fnmatch(f, SCREENS_TABLE_GLOB)}):
        rel = "/".join(("RSDB", fname))
        win_name, path = _served(order, romfs, rel)
        if win_name is None:
            continue
        with open(path, "rb") as f:
            raw = f.read()
        rows = rows_of(codec.unpack(raw))
        game = os.path.join(romfs, "RSDB", fname) if romfs else ""
        games = None
        if os.path.isfile(game):
            with open(game, "rb") as f:
                games = {row_id(r) for r in rows_of(codec.unpack(f.read()))}
        off = []
        for r in rows:
            layout = r.get("BodyLayoutFile") if isinstance(r, dict) else None
            cats = r.get("ArchiveCategory") if isinstance(r, dict) else None
            if not isinstance(layout, str) or not layout or not isinstance(cats, list) or not cats:
                continue
            if not (layout.startswith(COOP_LAYOUT) or (games is not None and row_id(r) not in games)):
                continue   # (the game's own rows: their layouts are the game's)
            if loads(layout, cats) is False:
                off.append(r)
        if not off:
            continue
        win_path = dict(order)[win_name]
        what = "screens " + ", ".join(sorted(str(row_id(r)) for r in off))
        kept = [r for r in rows if not any(r is o for o in off)]
        if _drop_in_winner(root, codec, win_name, win_path, rel, raw, byml.dumps(kept), ROWS_KEEP, what, say):
            off_layouts |= {r["BodyLayoutFile"] for r in off}
            shown = "the co-op puppet pack" if is_pack(win_name) else win_name
            say(f"Screens: {', '.join(sorted(str(row_id(r)) for r in off))} off this start: their layouts are in no "
                f"archive the game reads ({shown}'s RSDB/{fname} named them; the co-op puppet pack's Common archive is "
                f"set aside, gone or not merged). Chat shows on the banner meanwhile; the next start that can load them "
                f"brings them back.")
            if not is_pack(win_name):
                _mark_table(root, win_path, fname)
        else:
            failed = 1
    # The layout category table in step: a co-op layout it lists under a category whose archive lacks it goes too.
    cat_name, cat_path = _served(order, romfs, CATEGORY_FILE)
    if cat_name is not None:
        with open(cat_path, "rb") as f:
            raw = f.read()
        cat = byml.loads(codec.unpack(raw))
        gone = []
        if isinstance(cat, dict):
            for c, listed in cat.items():
                if not isinstance(listed, list):
                    continue
                bad = [n for n in listed if isinstance(n, str) and (n in off_layouts or n.startswith(COOP_LAYOUT))
                       and loads(n, [c]) is False]
                if bad:
                    cat[c] = [n for n in listed if n not in bad]
                    gone += [f"{n} ({c})" for n in bad]
        if gone and _drop_in_winner(root, codec, cat_name, dict(order)[cat_name], CATEGORY_FILE, raw, byml.dumps(cat),
                                    MEMBERS_KEEP, "layouts " + ", ".join(gone), say):
            say(f"Screens: {', '.join(gone)} out of the layout category table this start (in no archive the game "
                f"reads).")
    return failed


def _mark_table(root, win_path, fname):
    """coop-rows.txt's line for `fname` names the table's bytes now (coop_rando RowsNotMergedWhy reads it)."""
    mark = os.path.join(win_path, ROWS_MARK)
    text = read_text(mark)
    if text is None:
        return
    h = fnv64(os.path.join(win_path, *RSDB, fname))[0]
    lines = [(" ".join(w[:2] + [h] + w[3:]) if w[:2] == ["table", fname] and len(w) >= 4 else l)
             for l in text.split("\n") for w in [l.split(" ")]]
    write_atomic(mark, "\n".join(lines).encode("utf-8"))


START_MERGE_CUT = 600.0   # the game's limit for the whole start merge (hookshot/src/hos_coop_mods.h
                          # HOS_COOP_MODS_START_MERGE_MS; 180 before fix-rc-menu-tabs-0141): then it is ended, the game starts
LOCK_WAIT = START_MERGE_CUT - 120   # seconds a start waits for another start's merge of the same mods folder: a start
                                    # that gave up before it ended went on with no one-time list (fix-start-merge-
                                    # essentials-0142, was 120 s); its own pass after the other's is short (all merged)


def merge_lock(root, wait=None):
    """One merge at a time on a mods folder (player report 288: the game runs this merge itself at a start the kit did
    not make, so two games of one folder started together, Nucleus Co-op or local co-op, would both write the merged
    files). A lock on a file in the temp folder named by the mods folder's path (nothing is put into the mods folder),
    held by the operating system for this process only, so a merge that died leaves none. Returns the open file (keep
    it until the merge is done), False when the lock cannot be made here (the merge runs as before), None when
    another merge still held it after `wait` seconds."""
    import tempfile
    try:
        key = fnv64_bytes(os.path.normcase(os.path.realpath(root)).encode("utf-8", "surrogateescape"))
        f = open(os.path.join(tempfile.gettempdir(), f"coop-merge-{key}.lock"), "a+b")
    except OSError:
        return False
    return hold_lock(f, LOCK_WAIT if wait is None else wait)


def hold_lock(f, wait):
    """Locks the open file `f` for this process (the operating system frees it when the process dies), waiting up to
    `wait` seconds for another holder. Returns f, None (still held by another after `wait`, f closed) or False (no
    lock here, f closed)."""
    import time
    until = time.monotonic() + wait
    while True:
        try:
            if os.name == "nt":
                import msvcrt
                f.seek(0)
                msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(f.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
            return f
        except OSError:
            if time.monotonic() >= until:
                f.close()
                return None
            time.sleep(0.2)
        except ImportError:
            f.close()
            return False


def original_table(root, mod_path, fname):
    """The size table file to READ for a mod's `fname`: the mod's own table, kept in `_coop-size-table` when this tool
    has rewritten the table in the mod (the stamp's `out` line names the table there now: merge_one, fit_in_place),
    else the table itself. The same rule as original_of. Read as written, the entries this tool raised before (a
    merge's growth, the fit) count as the mod's own sizes, and each later merge of the same table adds its growth
    on top of the earlier one."""
    path = os.path.join(mod_path, *RESOURCE, fname)
    keep = os.path.join(mod_path, KEEP_DIR)
    kept = os.path.join(keep, fname)
    stamp = read_text(os.path.join(keep, STAMP))
    if os.path.isfile(kept) and os.path.isfile(path) and stamp_names(stamp, file_line(root, path)):
        return kept
    return path


def load_table(codec, mod_path, fname, root=None):
    """A mod's size table as it shipped (root given: original_table), else the file as it is (the table the game reads)."""
    path = original_table(root, mod_path, fname) if root else os.path.join(mod_path, *RESOURCE, fname)
    with open(path, "rb") as f:
        return codec.load(f.read())


def remove_mark(win_path):
    try:
        os.remove(os.path.join(win_path, MARK))
    except OSError:
        pass


def merge_one(root, codec, fname, win_name, win_path, others, say, fit=None):
    table_path = os.path.join(win_path, *RESOURCE, fname)
    keep = os.path.join(win_path, KEEP_DIR)
    orig_path = os.path.join(keep, fname)
    stamp_path = os.path.join(keep, STAMP)
    inputs = [os.path.join(p, *RESOURCE, fname) for _, p in others]
    old = read_text(stamp_path)
    if old is not None and without_prev(old) == stamp_text(root, table_path, inputs, fit=fit):
        write_mark(root, win_path, fname)
        say(f"Size tables: {win_name} has the other mods' entries already (merged at an earlier start).")
        return 0
    ours = stamp_names(old, file_line(root, table_path)) and os.path.isfile(orig_path)
    if not ours:  # (the mod's own table: a new seed put there, or the first start with it)
        os.makedirs(keep, exist_ok=True)
        shutil.copyfile(table_path, orig_path + ".tmp")
        replace_settled(orig_path + ".tmp", orig_path)
    with open(orig_path, "rb") as f:
        orig_raw = f.read()
    table = codec.load(orig_raw)
    loaded = []
    for (n, mod_path), p in zip(others, inputs):
        with open(original_table(root, mod_path, fname), "rb") as f:   # (as it shipped: not what a start raised in it)
            loaded.append(codec.load(f.read()))
    added, raised = merge(table, loaded)
    raised += apply_fit(table, fit or {})
    data = codec.save(table, orig_raw) if (added or raised) else orig_raw
    # The stamp names the table about to be written BEFORE it is written (and, as `prev`, the table it replaces when
    # that is an earlier merge's): stopped in between, the next start sees the table is not the one the stamp names
    # and takes it for the mod's own only when it is no merge's output (stamp_names), never a merged table.
    rel = os.path.relpath(table_path, root).replace(os.sep, "/")
    write_atomic(stamp_path, stamp_text(root, table_path, inputs, f"{rel} {len(data)} {fnv64_bytes(data)}", fit,
                                        prev_line(root, table_path, ours)).encode("utf-8"))
    write_atomic(table_path, data)
    write_mark(root, win_path, fname)
    names = ", ".join("the puppet pack" if is_pack(n) else n for n, _ in others)
    shown = "the puppet pack" if is_pack(win_name) else win_name
    say(f"Size tables: the game reads {shown}'s; merged in the entries of {names} "
        f"({added} added, {raised} made larger). Its own table is kept in {win_name}/{KEEP_DIR}"
        " (merge_tables.py --undo puts it back).")
    return 0


# Row 202 (0.11.8: "customizing Link's colours does nothing" with Character Select on): your own Link wears the
# pack's copy of each Link model that names co-op's own tunic textures (the S copies the module finds and repaints:
# Set-KitSelfTunic, build.py's own model). Character Select ships its own Model/Player_Child and Player_Adult, which
# win that file, so your Link named the game's shared tunic textures and the module found none of yours. At every
# start each such copy of another mod gets the same names (tunic.model_for / tunic_extra.model_names, green, letter
# S): every mod that ships one, wherever it sits (the old top folder or under contents/), so whichever wins, your
# Link names yours. Its own copy is kept in <mod>/_coop-models/<path> with a stamp (`out <the file written>`);
# --undo puts it back. Only when the pack has your own tunic textures (the kit put them in).
MODELS_KEEP = "_coop-models"
MODELS_HEAD = "coop-models 1"
SELF_MODELS = {"Child": "Model/Player_Child.Player_Child.bfres.zs", "Adult": "Model/Player_Adult.Player_Adult.bfres.zs"}


def self_model(data, age):
    """A Link model with co-op's own tunic names (build.py's own copy for green)."""
    names = [n for n, ages in tunic_extra.EXTRA.items() if age in ages]
    out = tunic.model_for(data, "green", dark=True, letter=tunic.SELF_LETTER)
    return tunic_extra.model_names(out, "green", names, letter=tunic.SELF_LETTER)


# Row 606: the stamp line of a model that names neither the game's tunic texture nor co-op's own ('own <the file>').
MODELS_OWN = "own"


def model_state(data):
    """"game": the model names the game's tunic texture (renamed by self_model); "ours": it names co-op's own already
    (self_model's output, whose stamp was lost); "own": neither, the mod names tunic textures of its own (an OOTRR app
    seed's tunic colour: Angin_Tile_L_Alb, OOTRR randomizer/cosmetics/src/colors.rs LINK_TILE)."""
    if data.count(tunic.TILE.encode() + b"\0"):
        return "game"
    if data.count(tunic.tile_name("green", tunic.SELF_LETTER).encode() + b"\0"):
        return "ours"
    return "own"


def game_model(data, age):
    """self_model undone: co-op's own tunic names back to the game's (the mod's own model as it shipped)."""
    out = tunic.rename_names(data, tunic.tile_name("green", tunic.SELF_LETTER), tunic.TILE, at_least=1)
    out = tunic.rename_names(out, tunic.dark_name("green", tunic.SELF_LETTER), tunic.DARK, at_least=0)
    for n, ages in tunic_extra.EXTRA.items():
        if age in ages:
            out = tunic.rename_names(out, tunic_extra.extra_name(n, "green", tunic.SELF_LETTER), n, at_least=0)
    return out


def put_back_models(root, name, path, say=print):
    """A mod's own Link models back where merge_self_models wrote them (a file changed since, a new copy of the mod,
    keeps its own), and its kept folder gone. Returns the models put back; None when the mod keeps none."""
    models_keep = os.path.join(path, MODELS_KEEP)
    if not os.path.isdir(models_keep):
        return None
    back = []
    written = False
    for rel in SELF_MODELS.values():
        kept = os.path.join(models_keep, *rel.split("/"))
        stamp = read_text(kept + ".txt")
        target = os.path.join(path, "romfs", *rel.split("/"))
        out = next((l[4:] for l in (stamp or "").split("\n") if l.startswith("out ")), None)
        written = written or out is not None
        if os.path.isfile(kept) and out and os.path.isfile(target) and out == file_line(root, target):
            shutil.copyfile(kept, target)
            back.append(rel)
    shutil.rmtree(models_keep)
    if not written:
        return back   # (only models that name their own tunic textures, row 606: nothing was written, nothing to say)
    say(f"Your Link's colours: {name}'s own {', '.join(back)} back." if back else
        f"Your Link's colours: {name} has other Link models than the ones written: left as they are.")
    return back


def merge_self_models(root, romfs, say=print):
    """Every other mod's copy of a Link model gets co-op's own tunic names. Returns the copies not done. With the pack
    off, gone or without your own tunic textures those names would name textures no mod has, so every mod's own
    models go back (put_back_models, as --undo does) and nothing is named."""
    order = load_order(root)
    pack_path = next((p for n, p in order if is_pack(n)), None)
    own_tile = None if pack_path is None else os.path.join(
        pack_path, "romfs", "Tex", tunic.tile_name("green", tunic.SELF_LETTER) + ".bntx.zs")
    if own_tile is None or not os.path.isfile(own_tile):
        for name, path in find_mods(root).items():
            if not is_pack(name):
                put_back_models(root, name, path, say)
        if own_tile is not None:
            # Row 265 (0.11.12): the pack on, but its romfs has none of your own tunic textures, because the start that
            # puts them in (self_tunic.py, kit-paths.ps1 Set-KitSelfTunic) did not run before this merge (a lane's own
            # install). A mod's Link model then wins and names the game's shared tunic textures: belt and boots take
            # your colours but the tunic never does, in the field and in Customize's preview. Said at every start.
            for name, path in order:
                shipped = [rel for rel in SELF_MODELS.values()
                           if not is_pack(name) and os.path.isfile(os.path.join(path, "romfs", *rel.split("/")))]
                if shipped:
                    say(f"Your Link's colours: {name} has its own {', '.join(shipped)} and the puppet pack has none "
                        "of your own tunic textures (put in by the kit's start before this merge: "
                        "tools/puppet_pack/self_tunic.py): your Link's tunic keeps that model's colours.")
        return 0
    codec = Codec(romfs)
    failed = 0
    for name, path in order:
        if is_pack(name):
            continue
        own_names = []   # (this mod's models that name tunic textures of their own: said once for the mod)
        for age, rel in SELF_MODELS.items():
            target = os.path.join(path, "romfs", *rel.split("/"))
            if not os.path.isfile(target):
                continue
            kept = os.path.join(path, MODELS_KEEP, *rel.split("/"))
            stamp_path = kept + ".txt"
            stamp = read_text(stamp_path)
            line = file_line(root, target)
            stamped = (stamp or "").split("\n")
            if f"{MODELS_OWN} {line}" in stamped or (os.path.isfile(kept) and f"out {line}" in stamped):
                continue   # (done at an earlier start, and still the file written or the mod's own told of)
            try:
                with open(target, "rb") as f:   # (the mod's own, or our output whose stamp is gone: told apart below)
                    raw = f.read()
                model = codec.unpack(raw)
                state = model_state(model)
                if state == "own":
                    # (row 606: an OOTRR app seed with a tunic colour points Link's models at its own recoloured tile,
                    # Angin_Tile_L_Alb: the seed chose the tunic's look, nothing here to rename; a stamp naming the
                    # file keeps later starts silent until it changes, and no kept copy: nothing was written)
                    if os.path.isfile(kept):
                        os.remove(kept)   # (an older copy of the mod's: the file it was kept for is gone)
                    os.makedirs(os.path.dirname(kept), exist_ok=True)
                    write_atomic(stamp_path, f"{MODELS_HEAD}\n{MODELS_OWN} {line}\n".encode("utf-8"))
                    own_names.append(rel)
                    continue
                if state == "ours":
                    # (our own output from an earlier start whose stamp or kept copy was lost: the model already names
                    # your own tunic textures. Kept as the mod's own is the game's names put back, never our output, so
                    # --undo or the pack off leaves no name of textures no mod has; nothing written, nothing said)
                    os.makedirs(os.path.dirname(kept), exist_ok=True)
                    write_atomic(stamp_path, f"{MODELS_HEAD}\nout {line}\n".encode("utf-8"))
                    write_atomic(kept, codec.pack(game_model(model, age), raw))
                    continue
                data = codec.pack(self_model(model, age), raw)
                os.makedirs(os.path.dirname(kept), exist_ok=True)
                write_atomic(kept, raw)   # (the mod's own: the first start with it, or a new copy of the mod)
                # (the stamp names the model about to be written BEFORE it is written, as the tables' stamps: stopped
                # in between, the model is still the mod's own and the next start keeps it as that; written the other
                # way round, the next start found the named model with no stamp and took it for the mod's own)
                rel_out = os.path.relpath(target, root).replace(os.sep, "/")
                write_atomic(stamp_path, f"{MODELS_HEAD}\nout {rel_out} {len(data)} {fnv64_bytes(data)}\n".encode("utf-8"))
                write_atomic(target, data)
                say(f"Your Link's colours: {name}'s {rel} names co-op's own tunic textures now (its own copy kept in "
                    f"{name}/{MODELS_KEEP}).")
            except tunic.TunicError as e:
                # fix-tunic-names-count-0144 (rows 1438/1466): a model this cannot rename (tunic.rename_names) is the
                # mod's own as it ships: kept, said once (a stamp naming the file, as row 606's), not retried at every
                # start; and not counted: only your own Link's colour depends on it (_main: a miss is said, not failed)
                if os.path.isfile(kept):
                    os.remove(kept)
                os.makedirs(os.path.dirname(kept), exist_ok=True)
                write_atomic(stamp_path, f"{MODELS_HEAD}\n{MODELS_OWN} {line}\n".encode("utf-8"))
                say(f"Your Link's colours: {name}'s {rel} is kept as the mod ships it ({e}): your tunic colour from "
                    "Customize Link does not show on your own Link while it is on; the other players still see it.")
            except (OSError, ValueError, MergeError) as e:
                failed += 1
                if went_away([(name, path)]):
                    break
                say(f"Your Link's colours: {name}'s {rel} could not be given co-op's own tunic names ({e}): with it "
                    "on, your Link's tunic colour does not change.")
        if own_names:
            say(f"Your Link's colours: {name}'s Link wears its own tunic textures ({', '.join(own_names)}): your tunic "
                "colour from Customize Link does not show on your own Link while it is on; the other players still "
                "see it.")
    return failed


GAMEDATA = ("romfs", "GameData")
GAMEDATA_TAIL = ".byml.zs"
GAMEDATA_KEEP = "_coop-gamedata"   # a mod's own copy of a saved values list other mods' entries were merged into
GAMEDATA_HEAD = "coop-gamedata 1"


def gamedata_of(path):
    d = os.path.join(path, *GAMEDATA)
    try:
        return sorted(f for f in os.listdir(d) if f.endswith(GAMEDATA_TAIL) and os.path.isfile(os.path.join(d, f)))
    except OSError:
        return []


def saved_of(data):
    """A saved values list (GameDataList): (its root, {(type, hash): entry}). A type whose entries have no Hash is one
    entry as a whole, under (type, "")."""
    root = byml.loads(data)
    if not isinstance(root, dict) or not isinstance(root.get("Data"), dict):
        raise MergeError("not a list of saved values (no Data)")
    out = {}
    for kind, entries in root["Data"].items():
        if isinstance(entries, list) and entries and all(isinstance(e, dict) and "Hash" in e for e in entries):
            for e in entries:
                out[(kind, str(e["Hash"]))] = e
        else:
            out[(kind, "")] = entries
    return root, out


def merge_gamedata(root, romfs, say=print):
    """SHARED_NOTE, for the game's list of saved values (GameData/GameDataList): a seed changes the defaults of some
    values, the Character Select mod adds its own (the picked characters) and with them the save's layout (MetaData).
    The game reads one mod's list, so either the seed's defaults or the mod's values were gone. The winner's copy
    becomes: the list of the one mod that adds values (its layout with it), with every value another mod changed from
    the game's own, the winner's change first where two changed one. When two mods both add values (TWO_ADDERS_NOTE),
    the values the others add go into that list too, and its layout gets the room each of them added; where they
    cannot be put together, it is said and nothing is written. The winner's own copy is kept in
    `<mod>/_coop-gamedata/` with `<file>.txt` (`coop-gamedata 1` / `out` / `in` per other mod / `fit`), as merge_rows.

    Returns {size path: the size the merged file needs}."""
    order, seeds = order_and_seeds(root)
    codec = Codec(romfs)
    fit = {}
    touched = set()
    for step in ("plan", "merge"):
        fit = {}
        tell = say if step == "merge" else (lambda line: None)
        if step == "merge":
            put_back_stale(root, GAMEDATA_KEEP, lambda path, rel: os.path.join(path, *GAMEDATA, rel), touched,
                           say, "Saved values")
        for fname in sorted({f for _, p in order for f in gamedata_of(p)}):
            having = copies(order, lambda p: fname in gamedata_of(p), seeds)
            if len(having) < 2:
                continue
            (win_name, win_path), others = having[-1], having[:-1]
            names = ", ".join(n for n, _ in others)
            game = os.path.join(romfs, "GameData", fname) if romfs else ""
            if not os.path.isfile(game):
                tell(f"Saved values: {win_name} and {names} both ship GameData/{fname}; the game reads {win_name}'s. Not "
                    "merged without the game's own copy (--romfs): the others' values are missing.")
                continue
            kept = os.path.join(win_path, GAMEDATA_KEEP, fname)
            if step == "plan":
                touched.add(os.path.normcase(os.path.abspath(kept)))
                continue
            try:
                need = merge_gamedata_one(root, codec, fname, win_name, win_path, others, game, say)
            except (OSError, ValueError, KeyError, IndexError, TypeError, MergeError) as e:
                if went_away(having):
                    continue
                tell(f"Saved values: {win_name}'s GameData/{fname} could not be merged with what {names} changed ({e}): "
                    "their values are missing. Turn one of these mods off.")
                continue
            if need:
                key = "GameData/" + fname[:-3]
                fit[key] = max(fit.get(key, 0), need)
    write_charsel_values(root, romfs, codec, order, say)
    return fit


# Row 519 (3.5): the saved values the Character Select mod ADDS to the game's list (his pick, his Customize options) are
# each player's own in a co-op save (save_transfer.cpp set_extra_own_values). The module reads them from this file
# beside the mods (CoopPuppetConfig ModRoots; a fixed floor when it is missing): `coop-charsel-values 1` + one
# `0x<hash> <type>` line per value he adds (not in the game's list), inline types only (the save holds their value in
# its table; strings and arrays are not each player's here). Hashes, not names: the module needs nothing else.
CHARSEL_VALUES = "coop-charsel-values.txt"
CHARSEL_VALUES_HEAD = "coop-charsel-values 1"
CHARSEL_VALUE_TYPES = ("Bool", "Int", "Enum", "UInt")


def gamedata_own_copy(root, mod_path, fname):
    """The file to READ for a mod's own saved values list: its copy in GAMEDATA_KEEP when this tool merged others'
    values into its list (the stamp names the file there now), else the file itself."""
    path = os.path.join(mod_path, *GAMEDATA, fname)
    kept = os.path.join(mod_path, GAMEDATA_KEEP, fname)
    if os.path.isfile(kept) and os.path.isfile(path) and stamp_names(read_text(kept + ".txt"), file_line(root, path)):
        return kept
    return path


def charsel_added_values(codec, own_raw, game_raw):
    """[(hash, type)] of every inline value (CHARSEL_VALUE_TYPES) a mod's list adds to the game's, in list order."""
    _, games = saved_of(codec.unpack(game_raw))
    _, mine = saved_of(codec.unpack(own_raw))
    out = []
    for (kind, h), e in mine.items():
        if kind in CHARSEL_VALUE_TYPES and h and (kind, h) not in games and isinstance(e, dict):
            value = _whole(e.get("Hash"))
            if value is not None:
                out.append((value & 0xFFFFFFFF, kind))
    return out


# speed-game-boot-0144: charsel_added_values unpacks and reads both saved values lists (the game's and Character Select's,
# some 85000 nodes) at every start, 3.8 of a later start's 18 s, though the two lists are the same files as at the start
# before. Its answer is kept in <mods>/coop-charsel-memo.txt under the FNV-1a 64 of the two files (fnv64: the kept hash
# of a file unchanged since, else read again), so the same two lists are read only once; any change makes new hashes.
CHARSEL_MEMO = "coop-charsel-memo.txt"
CHARSEL_MEMO_HEAD = "coop-charsel-memo 1"
CHARSEL_MEMO_KEEP = 8   # (lines kept: the newest first)
_charsel_memo_tool = None


def charsel_memo_head():
    """The memo's first line: CHARSEL_MEMO_HEAD and the FNV-1a 64 of this file, so a release that reads the lists
    otherwise (saved_of, charsel_added_values) reads them again once instead of keeping an older one's answer."""
    global _charsel_memo_tool
    if _charsel_memo_tool is None:
        try:
            _charsel_memo_tool = fnv64(os.path.abspath(__file__))[0]
        except OSError:
            _charsel_memo_tool = "-"
    return f"{CHARSEL_MEMO_HEAD} {_charsel_memo_tool}"


def _charsel_memo_lines(root):
    try:
        text = read_text(os.path.join(root, CHARSEL_MEMO))
    except (OSError, ValueError):
        return []
    lines = (text or "").split("\n")
    return [line for line in lines[1:] if line.count("\t") == 2] if lines[0] == charsel_memo_head() else []


def charsel_memo_get(root, key):
    """The [(hash, type)] kept for the two lists of hashes `key` (own, game); None when none is kept."""
    for line in _charsel_memo_lines(root):
        own, game, values = line.split("\t")
        if (own, game) == key:
            out = []
            for item in values.split(" ") if values else []:
                h, _, kind = item.partition(":")
                if kind not in CHARSEL_VALUE_TYPES or not h.startswith("0x"):
                    return None
                try:
                    out.append((int(h, 16), kind))
                except ValueError:
                    return None
            return out
    return None


def charsel_memo_put(root, key, values):
    """Keeps `values` for `key` (newest first, CHARSEL_MEMO_KEEP lines); a file that cannot be written is no harm."""
    line = f"{key[0]}\t{key[1]}\t" + " ".join(f"0x{h:x}:{kind}" for h, kind in values)
    rest = [x for x in _charsel_memo_lines(root) if not x.startswith(f"{key[0]}\t{key[1]}\t")]
    try:
        write_atomic(os.path.join(root, CHARSEL_MEMO),
                     ("\n".join([charsel_memo_head(), line] + rest[:CHARSEL_MEMO_KEEP - 1]) + "\n").encode("utf-8"))
    except OSError:
        pass


def write_charsel_values(root, romfs, codec, order, say=print):
    """CHARSEL_VALUES for the mods that are on: written whole (tmp + rename) when Character Select (ships_snail_layout)
    has a saved values list and the game's own is there to tell his additions; removed when he is off or has none.
    Left as it is when the game's list is missing (no --romfs). Never raises: the floor in the module covers a miss."""
    path = os.path.join(root, CHARSEL_VALUES)
    found = None
    for name, p in order:
        lists = gamedata_of(p)
        if lists and ships_snail_layout(root, codec, p):
            found = (name, p, lists)
            break
    try:
        if found is None:
            if os.path.isfile(path):
                os.remove(path)
            return
        name, p, lists = found
        values = []
        for fname in lists:
            game = os.path.join(romfs, "GameData", fname) if romfs else ""
            if not os.path.isfile(game):
                return
            own = gamedata_own_copy(root, p, fname)
            key = (fnv64(own)[0], fnv64(game)[0])
            added = charsel_memo_get(root, key)
            if added is None:
                with open(own, "rb") as f:
                    own_raw = f.read()
                with open(game, "rb") as f:
                    game_raw = f.read()
                added = charsel_added_values(codec, own_raw, game_raw)
                charsel_memo_put(root, key, added)
            values += [v for v in added if v not in values]
        text = CHARSEL_VALUES_HEAD + "\n" + "".join(f"0x{h:x} {kind}\n" for h, kind in values)
        if read_text(path) == text:
            return
        with open(path + ".tmp", "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        replace_settled(path + ".tmp", path)
        say(f"Saved values: {name}'s {len(values)} added values are each player's own in a co-op save ({CHARSEL_VALUES}).")
    except (OSError, ValueError, KeyError, IndexError, TypeError, MergeError) as e:
        say(f"Saved values: {CHARSEL_VALUES} could not be written ({e}): the module keeps its fixed list.")


# Two mods that both add saved values (the Character Select mod: the picked characters; an OOTRR 0.9 seed: its ice
# trap, key tracker and spare chest flags). Before, their lists were not merged ("each add saved values of their own,
# with a save layout of their own"), so the winner's list lost every value and changed default of the other: with
# Character Select over a 0.9 seed, the seed's starting items, bags, ice traps, key tracker, shop and story changes.
# The two layouts can be put together: a mod's values go into the tables by their Hash (the game's tables are not
# sorted, and a tool that adds values appends them), and each mod grows the layout's sizes (MetaData: the save's size
# and the offsets after its values) by the room its own values need, as OOTRR's ap/saved.rs grow_meta does (8 bytes a
# saved value). So the merged list has every mod's added values and the game's sizes grown by what each mod grew them.
# Row 530: a mod whose added values are all added alike by another (same type, same entry) adds nothing of its own: it
# is left out of the adders (covered_adders), so its layout growth is not counted twice. The co-op pack made before
# Character Select came (its own Characters tab: his 143 values) next to his mod was refused as "room twice" and the
# whole merge with it (with an OOTRR seed too: the seed's values were missing). Still refused below: two mods adding
# one value differently, or each adding some of the same values and some of their own (how much room the shared ones
# took in each cannot be told from the layouts alone). Anything else is still refused, as before: a hash one mod
# adds in one table and another mod in another, a mod that took the game's own values out or shrank the layout, or
# changed any other MetaData field. (charsel-swap-0130: the owner's OOTRR 0.9.0 seed adds 1159 values and Character
# Select 144; the nearest adder to the winner is the base.)
LAYOUT_SIZES = ("AllDataSaveOffset", "AllDataSaveSize", "SaveDataOffsetPos", "SaveDataSize")
TWO_ADDERS_NOTE = "two mods that add saved values"


def _whole(v):
    """A BYML integer's value (a plain int or a byml number wrapper of an integer), else None."""
    v = _num(v)
    return v if isinstance(v, int) and not isinstance(v, bool) else None


def layout_growth(name, meta, game_meta):
    """{MetaData key: how much a mod's list grew it from the game's (a list for a list key)} for LAYOUT_SIZES. Raises
    MergeError when the mod changed any other MetaData field, or made a size smaller than the game's."""
    if not isinstance(meta, dict) or not isinstance(game_meta, dict):
        raise MergeError(f"{name}'s list or the game's has no MetaData")
    if set(meta) != set(game_meta):
        raise MergeError(f"{name}'s MetaData has other fields than the game's")
    out = {}
    for k, gv in game_meta.items():
        v = meta[k]
        if k not in LAYOUT_SIZES:
            if not same(v, gv):
                raise MergeError(f"{name} changed the save layout's {k}")
            continue
        pairs = list(zip(v, gv)) if isinstance(gv, list) and isinstance(v, list) and len(v) == len(gv) else \
            [(v, gv)] if not isinstance(gv, list) and not isinstance(v, list) else None
        if pairs is None or any(_whole(a) is None or _whole(b) is None for a, b in pairs):
            raise MergeError(f"{name}'s save layout {k} is not like the game's")
        grown = [_whole(a) - _whole(b) for a, b in pairs]
        if any(g < 0 for g in grown):
            raise MergeError(f"{name} made the save layout's {k} smaller than the game's")
        out[k] = grown if isinstance(gv, list) else grown[0]
    return out


def _grown(node, by):
    """A BYML integer `node` plus `by`, of the same kind (a plain int stays one, a byml.UInt stays a byml.UInt)."""
    value = _whole(node) + by
    return type(node)(value) if isinstance(node, byml._Num) else value


def covered_adders(adders, game_root, games):
    """Row 530: `adders` (merge_gamedata_one's loaded tuples, nearest the winner first) without each one whose added
    values (not in the game's list) another of them adds too, every one alike, with a layout grown no less (an equal
    set: the nearer one stays). Returns (the adders kept, the names of those left out)."""
    game_meta = game_root.get("MetaData") if isinstance(game_root, dict) else None
    added = [{k: e for k, e in m[4].items() if k not in games} for m in adders]
    kept, left = [], []
    for i, m in enumerate(adders):
        by = None
        for j, other in enumerate(adders):
            if j == i or other[0] in left:
                continue
            if any(k not in added[j] or not same(added[j][k], e) for k, e in added[i].items()):
                continue
            if len(added[j]) == len(added[i]) and j > i:
                continue   # (the same values: the nearer one stays, this one is the nearer)
            try:
                mine = layout_growth(m[0], m[3].get("MetaData"), game_meta)
                theirs = layout_growth(other[0], other[3].get("MetaData"), game_meta)
            except MergeError:
                continue   # (add_saved_values says why)
            if all((a <= b) if not isinstance(a, list) else all(x <= y for x, y in zip(a, b))
                   for a, b in ((mine[key], theirs[key]) for key in mine)):
                by = other
                break
        if by is None:
            kept.append(m)
        else:
            left.append(m[0])
    return kept, left


def add_saved_values(base, more, game_root, games):
    """TWO_ADDERS_NOTE: puts the values each mod of `more` adds into `base`'s list (base, more: merge_gamedata_one's
    loaded tuples (name, path, data, root, {key: entry})) and grows base's layout by what each of `more` grew the game's.
    Changes base's root and entries in place. Returns how many values were put in. Raises MergeError (nothing to use)
    when they cannot be put together."""
    game_meta = game_root.get("MetaData") if isinstance(game_root, dict) else None
    growth = {}
    for m in [base] + list(more):
        missing = [k for k in games if k not in m[4]]
        if missing:
            raise MergeError(f"{m[0]} took {len(missing)} of the game's saved values out of its list (one is "
                             f"{missing[0][0]} {missing[0][1] or 'table'}): its layout cannot be put with another's")
        growth[m[0]] = layout_growth(m[0], m[3].get("MetaData"), game_meta)
    data, saved = base[3]["Data"], base[4]
    whose = {}   # (a hash -> the table it is in: the game finds a value by its hash, so one hash, one table)
    for kind, entries in data.items():
        if kind != KEY_TABLE and isinstance(entries, list):
            for e in entries:
                if isinstance(e, dict) and "Hash" in e:
                    whose.setdefault(_num(e["Hash"]), kind)
    put = 0
    for m in more:
        for k, e in m[4].items():
            if k in games:
                continue
            kind, h = k
            if h == "":
                raise MergeError(f"{m[0]} adds a {kind} table of its own")
            if k in saved:
                if not same(saved[k], e):
                    raise MergeError(f"{base[0]} and {m[0]} both add the {kind} value {_num(e['Hash'])}, each its own")
                # (alike: each grew its layout for it, so the summed growth would give it room twice and the save's
                # sizes and offsets would not be the game's for the merged list; how much room it took in each
                # cannot be told from the layouts alone)
                raise MergeError(f"{base[0]} and {m[0]} both add the {kind} value {_num(e['Hash'])}: the save layout "
                                 "would get its room twice")
            number = _num(e["Hash"])
            if kind != KEY_TABLE and whose.get(number, kind) != kind:
                raise MergeError(f"{m[0]} adds the {kind} value {number}, a hash {whose[number]} has already")
            if not isinstance(data.get(kind), list):
                raise MergeError(f"{base[0]}'s list has no {kind} table for {m[0]}'s values")
            data[kind].append(e)
            saved[k] = e
            if kind != KEY_TABLE:
                whose[number] = kind
            put += 1
    meta = base[3]["MetaData"]
    for key in growth[base[0]]:
        if isinstance(meta[key], list):
            meta[key] = [_grown(x, sum(growth[m[0]][key][i] for m in more)) for i, x in enumerate(meta[key])]
        else:
            meta[key] = _grown(meta[key], sum(growth[m[0]][key] for m in more))
    return put


def merge_gamedata_one(root, codec, fname, win_name, win_path, others, game, say):
    """Merges one list. Returns the size the written file needs, or 0."""
    path = os.path.join(win_path, *GAMEDATA, fname)
    more = [os.path.join(p, *GAMEDATA, fname) for _, p in others]
    ins = "".join(f"in {file_line(root, t)}\n" for t in more)
    whose = " and ".join(f"{n}'s" for n, _ in others)
    keep = os.path.join(win_path, GAMEDATA_KEEP)
    orig_path = os.path.join(keep, fname)
    stamp_path = orig_path + ".txt"
    old = read_text(stamp_path)
    head = f"{GAMEDATA_HEAD}\nout {file_line(root, path)}\n{ins}"
    if stamp_holds(old, head):
        say(f"Saved values: {win_name}'s GameData/{fname} has {whose} values already (merged at an earlier start).")
        return next((int(l.split()[2]) for l in old.split("\n") if l.startswith("fit ") and len(l.split()) == 3), 0)
    ours = stamp_names(old, file_line(root, path)) and os.path.isfile(orig_path)
    if not ours:  # (the mod's own list: the first start with it, or a new copy of the mod)
        os.makedirs(keep, exist_ok=True)
        shutil.copyfile(path, orig_path + ".tmp")
        replace_settled(orig_path + ".tmp", orig_path)
    with open(orig_path, "rb") as f:
        orig_raw = f.read()
    with open(game, "rb") as f:
        game_root, games = saved_of(codec.unpack(f.read()))
    orig_data = codec.unpack(orig_raw)
    # The winner first, then the mod nearest to it: the first to change a value decides it.
    mods = [(win_name, win_path, orig_data)]
    for (n, p), t in reversed(list(zip(others, more))):
        with open(t, "rb") as f:
            mods.append((n, p, codec.unpack(f.read())))
    loaded = [(n, p, d) + saved_of(d) for n, p, d in mods]
    adders = [m for m in loaded if any(k not in games for k in m[4])]
    adders, alike = covered_adders(adders, game_root, games)   # (row 530: their values are another adder's already)
    base = adders[0] if adders else loaded[0]
    if len(adders) > 1:
        added_too = add_saved_values(base, adders[1:], game_root, games)   # (TWO_ADDERS_NOTE)
    else:
        added_too = 0
    decided, both = {}, []
    for n, _, _, _, saved in loaded:
        for k, e in saved.items():
            if k not in games or same(e, games[k]):
                continue
            if k not in decided:
                decided[k] = e
            elif not same(decided[k], e):
                if k[1] == "":   # (a kind without hashes is one block: two mods' blocks cannot be put together)
                    raise MergeError(f"two mods change the {k[0]} values, which cannot be told apart")
                if k not in both:
                    both.append(k)
    changed = base is not loaded[0] or added_too > 0
    new_root, base_saved = base[3], base[4]
    for (kind, h), e in decided.items():
        if (kind, h) in base_saved and same(base_saved[(kind, h)], e):
            continue
        changed = True
        if h == "":
            new_root["Data"][kind] = e
        else:
            entries = new_root["Data"][kind]
            i = next((i for i, x in enumerate(entries) if str(x["Hash"]) == h), None)
            if i is None:   # (the mod that adds values took this one out of its list)
                raise MergeError(f"{base[0]}'s list has no {kind} value {h} that another mod changed")
            entries[i] = e
    if changed:
        new_data = byml.dumps(new_root, big=base[2][:2] == b"BY")   # (the game's list is big-endian: kept so)
        data = codec.pack(new_data, orig_raw)
    else:
        new_data, data = orig_data, orig_raw
    key = "GameData/" + fname[:-3]
    need = size_needed(root, codec, key, len(new_data), [(p, len(d)) for _, p, d, _, _ in loaded])
    rel = os.path.relpath(path, root).replace(os.sep, "/")
    stamp = f"{GAMEDATA_HEAD}\nout {rel} {len(data)} {fnv64_bytes(data)}\n{ins}"
    if need:
        stamp += f"fit {key} {need}\n"
    stamp += prev_line(root, path, ours)
    write_atomic(stamp_path, stamp.encode("utf-8"))   # (the stamp first, as merge_rows_one)
    write_atomic(path, data)
    if len(adders) > 1:
        from_adders = (f", the values {' and '.join(m[0] for m in adders)} add ({added_too} of them put into "
                       f"{base[0]}'s) and a save layout with room for all of them")
    elif adders:
        from_adders = ", the added ones and the save layout from " + base[0]
    else:
        from_adders = ""
    if alike:
        from_adders += f" ({' and '.join(alike)} add{'s' if len(alike) == 1 else ''} only values {base[0]} adds alike: once)"
    say(f"Saved values: the game reads {win_name}'s GameData/{fname}; merged with {whose} ({len(decided)} changed "
        f"values kept{from_adders}). Its own copy is kept in {win_name}/{GAMEDATA_KEEP}."
        + (f" {len(both)} values were changed by two mods: the one nearer the top of the list decides." if both else ""))
    return need


ONE_TIME_FILE = "coop-one-time-keys.txt"   # beside the mods (the module's kOneTimeFile, coop_pickups.h)
ONE_TIME_HEAD = "coop-one-time-keys 5"   # (2: + the gold-twin lines, row 471; 3: + the heart lines, rows 514/515/520/522/527;
                                         #  4: + the heart chest/reward lines, design-fix-heart-restore phase 2;
                                         #  5: + the seed's own chests)
HEART_ANCHOR = "HeartPieceAnchor"   # a heart piece's map icon in the Banc: one per piece the game counts
HEART_ANCHOR_FLAG = "HeartPieceAnchor_GameDataPath"   # (its Dynamic) the reward's Bool, else it Links its placement
CHEST_OPENED = 0xce0c4dfe   # GameData Struct: Murmur3 of a chest's placement hash in decimal -> its opened Bool (issue 87)
KEY_TABLE = "Bool64bitKey"   # the game's one table of 64-bit-key flags, keyed by a placement's Hash
SAVED_ONCE = 24              # ResetTypeValue of a placement the save keeps done (chests, heart pieces)
RESETTING = (88, 280)        # ResetTypeValue of pots, crates, rocks (88) and enemies, flying pots (280)
BANC = "Banc"   # (under the game's romfs)
# The placed one-time pickups by actor name: CoopPickups::IsPickup's kinds (Gold Skulltulas and their tokens, heart
# containers and pieces, placed rupees and hearts, silver rupees) and the game's other placed items it saves once
# (a Deku Nut, Seed and Stick, the fire arrows).
PICKUP_PREFIXES = ("Obj_Rupee_", "Obj_RupeeToken_", "Obj_Heart", "Obj_DekuNut", "Obj_DekuSeed", "Obj_DekuStick",
                   "Obj_Arrow_")
PICKUP_NAMES = ("Enemy_Skulltula_Gold", "Obj_Token_Gold")


def _num(v):
    return v.v if isinstance(v, byml._Num) else v


def is_placed_pickup(name):
    return name in PICKUP_NAMES or name.startswith(PICKUP_PREFIXES) or (
        name.startswith("Obj_") and "Heart_Piece" in name)


def key_rows(data):
    """{Hash: (ResetTypeValue, ExtraByte)} of a saved values list's 64-bit-key table."""
    root = byml.loads(data)
    rows = root.get("Data", {}).get(KEY_TABLE) if isinstance(root, dict) else None
    if not isinstance(rows, list):
        raise MergeError(f"no {KEY_TABLE} table")
    out = {}
    for r in rows:
        if isinstance(r, dict) and "Hash" in r:
            out[int(_num(r["Hash"]))] = (_num(r.get("ResetTypeValue", -1)), _num(r.get("ExtraByte", 0)) or 0)
    return out


def saved_once(row):
    """A row the save keeps once done: type 24 and no ExtraByte (OOTRR pots.rs permanent)."""
    return row is not None and row[0] == SAVED_ONCE and row[1] == 0


def banc_actors(codec, romfs, anchors=None):
    """{Hash: actor name} of every placement in the game's own Banc (one pass over its files). `anchors` (a dict):
    also filled with each heart piece map anchor, {Hash: (its reward Bool's name or None, [the placements it
    Links])} (design-fix-heart-restore phase 2; the same anchor in a Child and an Adult file is one)."""
    out = {}

    def walk(v):
        if isinstance(v, dict):
            g, h = v.get("Gyaml"), v.get("Hash")
            if isinstance(g, str) and h is not None:
                out[int(_num(h))] = g
                if g == HEART_ANCHOR and anchors is not None:
                    dyn = v.get("Dynamic") if isinstance(v.get("Dynamic"), dict) else {}
                    path = dyn.get(HEART_ANCHOR_FLAG)
                    links = [int(_num(l["Dst"])) for l in (v.get("Links") or [])
                             if isinstance(l, dict) and l.get("Name") == "Reference" and l.get("Dst") is not None]
                    anchors[int(_num(h))] = (path if isinstance(path, str) and path else None, links)
            for x in v.values():
                walk(x)
        elif isinstance(v, list):
            for x in v:
                walk(x)

    for dirpath, _, fnames in os.walk(os.path.join(romfs, BANC)):
        for f in sorted(fnames):
            if ".bcett.byml" not in f:
                continue
            with open(os.path.join(dirpath, f), "rb") as fh:
                walk(byml.loads(codec.unpack(fh.read())))
    return out


def placed_pickups(codec, romfs, actors=None):
    """{Hash: actor name} of every placed one-time pickup in the game's own Banc (a seed keeps the placement's Hash
    when it swaps the actor for another item, OOTRR slice/pickups.rs). `actors`: banc_actors' result, if read."""
    if actors is None:
        actors = banc_actors(codec, romfs)
    return {h: g for h, g in actors.items() if is_placed_pickup(g)}


def heart_kind(name):
    """Rows 514/515 (design-fix-heart-restore): "piece" for a heart piece placement (the CoopPickups::IsPickup rule,
    coop_pickups.cpp), "container" for a heart container (Obj_Heart_Container*), else None."""
    if name.startswith("Obj_") and "Heart_Piece" in name:
        return "piece"
    if name.startswith("Obj_Heart_Container"):
        return "container"
    return None


def chest_opened_flags(data):
    """Issue 87: {Murmur3 of a chest's placement hash in decimal: its opened Bool} from a saved values list's Struct
    CHEST_OPENED (the TreasureBox AI's table; CoopChests::OpenedFlags lists the same)."""
    root = byml.loads(data)
    rows = root.get("Data", {}).get("Struct") if isinstance(root, dict) else None
    for r in rows if isinstance(rows, list) else []:
        if isinstance(r, dict) and _num(r.get("Hash")) == CHEST_OPENED and isinstance(r.get("DefaultValue"), list):
            return {int(_num(m["Hash"])): int(_num(m["Value"])) for m in r["DefaultValue"]
                    if isinstance(m, dict) and "Hash" in m and "Value" in m}
    return {}


def seed_chests(actors, game_opened, served_opened):
    """([(opened Bool, placement hash)] sorted by placement, how many match no placement): the chests a seed made, which
    are in its opened table and not in the game's own. OOTRR turns a trap chest (slice/trap_chests.rs) and a boss's
    heart container (boss_heart.rs) that hold another item into a normal chest on the same Hash, and gives each an
    unused Bool (chest_slot.rs `spares`), another one in another seed: CoopChests::OpenedFlags cannot list them."""
    new = {m: f for m, f in served_opened.items() if m not in game_opened}
    if not new:
        return [], 0
    of = {autogen_flags.murmur3(str(h)): h for h in actors}
    found = sorted((of[m], f) for m, f in new.items() if m in of)
    return [(f, h) for h, f in found], len(new) - len(found)


def heart_sources(actors, anchors, placed, rows, bools, opened):
    """Design-fix-heart-restore phase 2: every heart piece and heart container source the host's save check counts,
    [(value, kind)] sorted, and how many map anchors matched none (a source missed: the module's StockNum guard
    refuses then, never a wrong raise). The game's own heart piece map anchors (HEART_ANCHOR, one per piece) give
    the pieces: a reward's Bool (`reward`, the anchor's HEART_ANCHOR_FLAG, a Bool of the saved values list); a placed
    heart piece it Links (`piece`, its key saved once); a chest it Links (`chest`: its opened Bool from `opened`).
    A placed heart piece no anchor Links is a `piece` too, and each placed heart container saved once a
    `container`."""
    out, linked, unmatched = set(), set(), 0
    for h in sorted(anchors):
        path, links = anchors[h]
        found = None
        if path:
            flag = autogen_flags.murmur3(path)
            found = (flag, "reward") if flag in bools else None
        for d in [] if path else links:
            name = actors.get(d, "")
            if heart_kind(name) == "piece" and saved_once(rows.get(d)):
                found = (d, "piece")
            elif name.startswith("Obj_TBox") and autogen_flags.murmur3(str(d)) in opened:
                found = (opened[autogen_flags.murmur3(str(d))], "chest")
            if found:
                linked.add(d)
                break
        if found:
            out.add(found)
        else:
            unmatched += 1
    for h, name in placed.items():
        kind = heart_kind(name)
        if kind and h not in linked and saved_once(rows.get(h)):
            out.add((h, kind))
    return sorted(out, key=lambda s: (s[1], s[0])), unmatched


def heart_line(value, kind):
    """A `heart` line: a 64-bit key (piece, container) in 16 hex, a named Bool (chest, reward) in 8."""
    return f"heart {value:08x} {kind}" if kind in ("chest", "reward") else f"heart {value:016x} {kind}"


def bool_rows(data):
    """The Hashes (u32) of a saved values list's Bool table (named flags; a seed adds its own there)."""
    root = byml.loads(data)
    rows = root.get("Data", {}).get("Bool") if isinstance(root, dict) else None
    return {int(_num(r["Hash"])) for r in rows if isinstance(r, dict) and "Hash" in r} \
        if isinstance(rows, list) else set()


# Row 471: OOTRR >= 0.9.0 turns a shuffled pot, crate, beehive, rock or grass into a "gold twin" (pot_slice/twin.rs):
# the twin (no saved row), a placed pickup on a new Hash saved once, and a named Bool `RandoBrk.<16 hex>` (Murmur3
# seed 0 of the name, ap/saved.rs) the scene logic turns on when the pickup is taken; the child and adult copies
# share the flag named after the smallest Hash of the spot. Both are only in the seed's list, so co-op lists them.
TWIN_SEED = "ootrr gold twin"   # twin.rs SEED
TWIN_FLAG_HEAD = "RandoBrk."     # twin.rs FLAG_HEAD
# twin.rs KINDS: the breakables that can have a gold twin (their `from` actor).
TWIN_KINDS = frozenset(["Obj_Pot_A_0%d" % i for i in range(1, 9)] + [
    "Obj_BrokenBox_A_01", "Obj_BrokenBox_A_03", "Obj_Kokiri_Beehive_A_01", "Obj_LiftRock_A_01",
    "Obj_Plant_Grass_A_01"])


def twin_pick_hash(h):
    """twin.rs pick_hash: the placement Hash of the pickup the gold twin of the actor `h` reveals."""
    b = f"{TWIN_SEED} pickup {h}".encode("ascii")   # (h in decimal)
    t = (autogen_flags.murmur3(b, 1) << 32) | autogen_flags.murmur3(b, 2)
    return t or 1


def twin_flag_hash(h):
    """The Bool Hash of `RandoBrk.<h as 16 hex>` (twin.rs flag_of + ap/saved.rs hash)."""
    return autogen_flags.murmur3(f"{TWIN_FLAG_HEAD}{h:016x}", 0)


def gold_twins(actors, game_rows, served_rows, game_bools, served_bools):
    """(twin pick keys, twin flags, not matched): for each twin-kind placement h of the game, its pick key when the
    served list keeps it saved once and the game's own list does not have it, and its flag when the served list has
    that Bool and the game's does not (only the smallest copy's name exists: the others do not match). `not matched`
    counts the served list's own saved-once keys that are neither a pick nor a placement of the game, so a formula
    change in a later OOTRR shows in the say line instead of being silent."""
    twins, flags = set(), set()
    for h, g in actors.items():
        if g not in TWIN_KINDS:
            continue
        p = twin_pick_hash(h)
        if p not in game_rows and saved_once(served_rows.get(p)):
            twins.add(p)
        f = twin_flag_hash(h)
        if f in served_bools and f not in game_bools:
            flags.add(f)
    unmatched = sum(1 for h, r in served_rows.items()
                    if saved_once(r) and h not in game_rows and h not in actors and h not in twins)
    return sorted(twins), sorted(flags), unmatched


def game_saved_list(names):
    """The game's own saved values list among the GameDataList files of its GameData, or None for none: the newest
    version's (GameDataList.Product.<version>.byml.zs). fix-one-time-list-missing-0144 (rows 1317-1356, 9 installs):
    a RomFS taken out of a .nup that holds the base game and an update (nup.py lays the update's tree over the base's,
    as the emulator does), or dumped from both, keeps the base's Product.100 beside the update's Product.110; the game
    reads its own version's. one_time_keys asked for exactly one and wrote no list for those games (no heart check,
    no one-time pickups shared from the start)."""
    def version(name):
        m = re.fullmatch(r"GameDataList\.Product\.(\d+)" + re.escape(GAMEDATA_TAIL), name)
        return (1, int(m.group(1))) if m else (0, 0)
    return max(names, key=lambda n: (version(n), n)) if names else None


def one_time_keys(root, romfs, say=print, keep=False):
    """Row 219 (#84): the 64-bit keys of every placement the game, as it is served, gives once, written to
    `<mods>/coop-one-time-keys.txt` for the co-op module, which shares them from the session's start (the host's
    snapshot carries them to a player who joins or loads later, and a copy still loaded in another game goes):

    - `pickup <hex>`: a placed one-time pickup of the game's own Banc whose key the served list keeps saved once;
    - `holder <hex>`: a key the served list keeps saved once and the game's own list resets (88, 280): a randomizer
      seed's shuffled pot, crate, flying pot, beehive, rock or grass (OOTRR pot_slice/persist.rs), which gives its
      item once;
    - `heart <hex> piece|container` (rows 514/515) and `heart <8 hex> chest|reward` (phase 2): every heart piece's
      and heart container's source, for the host's heart check at its save load (coop_heart_restore.h,
      heart_sources);
    - `twin <hex>` / `flag <8 hex>` (row 471): a gold twin's pickup key and its spot's `RandoBrk.*` Bool, from an
      OOTRR >= 0.9.0 seed (gold_twins); the module drops them with the holders when the served list changed;
    - `chest <8 hex> <hex>`: a chest the seed made, its opened Bool and its placement (seed_chests); dropped with them.

    The served list is the winner's GameData/<the game's list> (merge_gamedata ran first), else the game's own; its
    line `served <path under mods> <FNV-1a 64>` (or `served - -`) lets the module drop the holders when that list
    changed since (a seed built or removed without a kit start). The file is written again only when the `game` or
    `served` line changed. Returns 1 when it could not be written (said why), else 0."""
    out_path = os.path.join(root, ONE_TIME_FILE)
    gd = os.path.join(romfs, *GAMEDATA[1:]) if romfs else ""
    lists = sorted(f for f in os.listdir(gd) if f.startswith("GameDataList") and f.endswith(GAMEDATA_TAIL)) \
        if gd and os.path.isdir(gd) else []
    fname = game_saved_list(lists)
    if fname is None or not os.path.isdir(os.path.join(romfs, BANC)):
        if keep and not romfs and os.path.isfile(out_path):
            # (fix-start-merge-essentials-0142: the game's files could not be read this start, said by game_romfs; the
            # list an earlier start made of the same profile's game stays: the module checks its served line)
            say("One-time pickups: kept from an earlier start (the game's own files were not read this start).")
            return 0
        if os.path.isfile(out_path):
            os.remove(out_path)   # (no game files: an old list must not stay)
        # (fix-one-time-list-missing-0144: which of the game's files is missing, so the module's refusal line says it)
        why = ("the game's own files were not read (--romfs)" if not romfs
               else f"no GameData/GameDataList in the game's files ({romfs})" if fname is None
               else f"no Banc folder in the game's files ({romfs})")
        say(f"One-time pickups: not listed: {why}: each is shared once seen in a game, as before.")
        return 0
    game_path = os.path.join(gd, fname)
    having = [p for _, p in load_order(root) if fname in gamedata_of(p)]
    served_path = os.path.join(having[-1], *GAMEDATA, fname) if having else game_path
    game_line = "game " + fnv64(game_path)[0]
    served_rel = os.path.relpath(served_path, root).replace(os.sep, "/") if having else "-"
    served_line = f"served {served_rel} {fnv64(served_path)[0] if having else '-'}"   # (the hash last: a path has spaces)
    old = (read_text(out_path) or "").split("\n")
    if old[:3] == [ONE_TIME_HEAD, game_line, served_line]:
        say("One-time pickups: listed already (the same game and saved values list as at an earlier start).")
        return 0
    try:
        codec = Codec(romfs)
        with open(game_path, "rb") as f:
            game_data = codec.unpack(f.read())
        game_rows, game_bools = key_rows(game_data), bool_rows(game_data)
        served_rows, served_bools = game_rows, game_bools
        if having:
            with open(served_path, "rb") as f:
                served_data = codec.unpack(f.read())
            served_rows, served_bools = key_rows(served_data), bool_rows(served_data)
        game_opened = chest_opened_flags(game_data)
        served_opened = chest_opened_flags(served_data) if having else game_opened
        anchors = {}
        actors = banc_actors(codec, romfs, anchors)
        placed = placed_pickups(codec, romfs, actors)
        pickups = sorted(h for h in placed if saved_once(served_rows.get(h)))
        hearts, anchors_unmatched = heart_sources(actors, anchors, placed, served_rows, served_bools,
                                                  served_opened)
        chests, chests_unmatched = seed_chests(actors, game_opened, served_opened)
        holders = sorted(h for h, r in served_rows.items()
                         if saved_once(r) and h in game_rows and game_rows[h][0] in RESETTING)
        twins, flags, unmatched = gold_twins(actors, game_rows, served_rows, game_bools, served_bools)
    except (OSError, ValueError, KeyError, TypeError, MergeError) as e:
        if os.path.isfile(out_path):
            os.remove(out_path)
        say(f"One-time pickups: not listed ({e}): each is shared once seen in a game, as before.")
        return 1
    text = "\n".join([ONE_TIME_HEAD, game_line, served_line] + [f"pickup {h:016x}" for h in pickups]
                     + [f"holder {h:016x}" for h in holders] + [heart_line(h, k) for h, k in hearts]
                     + [f"twin {h:016x}" for h in twins]
                     + [f"flag {f:08x}" for f in flags]
                     + [f"chest {f:08x} {h:016x}" for f, h in chests]) + "\n"
    write_atomic(out_path, text.encode("utf-8"))
    beside = [f for f in lists if f != fname]
    say(f"One-time pickups: {len(pickups)} placed pickups, {len(holders)} one-time holders and {len(twins)} gold-twin "
        f"pickups, {len(flags)} gold-twin flags{' of ' + served_rel if having else ''} listed for co-op "
        f"(heart sources: {sum(1 for _, k in hearts if k != 'container')} heart pieces "
        f"({sum(1 for _, k in hearts if k == 'chest')} in chests, {sum(1 for _, k in hearts if k == 'reward')} rewards), "
        f"{sum(1 for _, k in hearts if k == 'container')} heart containers; {anchors_unmatched} heart map anchors not "
        f"matched) "
        f"({ONE_TIME_FILE}); {unmatched} new saved-once rows of {served_rel if having else 'the game'} not matched."
        + (f" {len(chests)} chests the seed made listed, {chests_unmatched} not matched." if chests or chests_unmatched
           else "")
        + (f" The game's list: {fname} ({', '.join(beside)} beside it, an older version's: not read)." if beside else ""))
    return 0



# design-enhanced-enemies-shared 5 ("Mine: custom enemy names"): a seed's custom enemy (Enemy_C_...) is a copy of one of
# the game's own, and its actor file names that base as its $parent (OOTRR custom_enemies/pack.rs actor_param; a sized
# one names the custom one it was made from, size_clone.rs). The module's boss, shot and part tables name the game's own
# enemies, so it looks a custom one up by its base (lichii/hook/coop_enemy_base.h).
ENEMY_BASES_FILE = "coop-enemy-bases.txt"   # beside the mods (the module's CoopEnemyBase::kFile)
ENEMY_BASES_HEAD = "coop-enemy-bases 1"
CUSTOM_ENEMY = "Enemy_C_"
_ACTOR_PARAM = re.compile(r"(?:^|/)Actor/([^/]+)\.engine__actor__ActorParam\.b?gyml$")


def actor_parent(members, name):
    """The actor that `name`'s own actor file (in its pack's members) names as its $parent; None when it names none."""
    data = members.get(f"Actor/{name}.engine__actor__ActorParam.bgyml")
    root = byml.loads(data) if data is not None else None
    m = _ACTOR_PARAM.search(str(root.get("$parent") or "")) if isinstance(root, dict) else None
    return m.group(1) if m else None


def enemy_bases(root, romfs, say=print):
    """Writes `<mods>/coop-enemy-bases.txt`: `base <custom enemy> <the game's own enemy it is a copy of>` for every
    Enemy_C_ actor pack of the mods that are on, read from the packs (again only when one changed: the `key` line). No
    such pack: no file. A pack that cannot be read, or one with no base among the game's enemies, is left out (the
    module then goes by its own name). Never a reason to call the merge failed: nothing else needs the file."""
    out_path = os.path.join(root, ENEMY_BASES_FILE)
    packs = {}   # (custom enemy: its pack in the mod nearest the end of the load order, the one the game reads)
    for _, p in load_order(root):
        for f in _actor_packs(p):
            if f.startswith(CUSTOM_ENEMY):
                packs[f[:-len(".pack.zs")]] = os.path.join(p, "romfs", "Pack", "Actor", f)
    if not packs:
        if os.path.isfile(out_path):
            os.remove(out_path)
        return {}
    key = "key " + hashlib.sha1("\n".join(_stat_line(root, packs[n]) for n in sorted(packs)).encode("utf-8")).hexdigest()
    old = (read_text(out_path) or "").split("\n")
    if old[:2] == [ENEMY_BASES_HEAD, key]:
        say("Custom enemies: their bases are listed already (the same packs as at an earlier start).")
        return dict(line.split(" ")[1:3] for line in old[2:] if line.startswith("base "))
    codec, parents, unread = Codec(romfs), {}, []
    for name, path in sorted(packs.items()):
        try:
            with open(path, "rb") as f:
                parents[name] = actor_parent(sarc.read(codec.unpack(f.read())), name)
        except Exception as e:   # (a broken pack, or the game's dictionaries not there: this one goes by its own name)
            unread.append(f"{name} ({type(e).__name__})")
    bases = {}
    for name in parents:
        base, seen = parents[name], {name}
        while base in parents and base not in seen:   # (a sized copy of a custom enemy)
            seen.add(base)
            base = parents[base]
        if base and base.startswith("Enemy_") and not base.startswith(CUSTOM_ENEMY):
            bases[name] = base
    lines = [ENEMY_BASES_HEAD, key] if not unread else [ENEMY_BASES_HEAD, "key -"]   # (unread: tried again next start)
    write_atomic(out_path, ("\n".join(lines + [f"base {n} {b}" for n, b in sorted(bases.items())]) + "\n").encode("utf-8"))
    say(f"Custom enemies: {len(bases)} of {len(packs)} listed with the game's own enemy they are made from "
        f"({ENEMY_BASES_FILE})." + (f" Not read: {', '.join(unread[:5])}{' ...' if len(unread) > 5 else ''}." if unread else ""))
    return bases


# design-enhanced-enemies-squadala-side-0153 phase 1: what the randomizer's builder says about the enemy files it made
# (enemies-manifest.json beside the mod: fight/manifest.rs), in the module's own words (lichii/hook/coop_enemy_set.h).
# One source at most: the seed that is on, else the kit's own standalone build.
ENEMY_SET_FILE = "coop-enemies.txt"   # beside the mods (the module's CoopEnemySet::kFile)
ENEMY_SET_HEAD = "coop-enemies 1"
ENEMY_MANIFEST = "enemies-manifest.json"
ENEMY_FOUNDATION = 1                  # (the manifest's foundation_version; another may mean other keys)
OWN_ENEMIES = "squadala-enemies"      # the kit's standalone build's folder
ENEMY_SET_SHOTS = 64                  # (CoopEnemySet::kMaxShots)
_SHA256 = re.compile(r"[0-9a-f]{64}")
_ENEMY_WORD = re.compile(r"[!-~]{1,64}")


class EnemyFoundation(ValueError):
    """A manifest of a foundation_version this kit does not know (a newer randomizer's)."""


def enemy_set_lines(manifest, source):
    """coop-enemies.txt's lines for one manifest. ValueError: not a manifest this kit knows."""
    if not isinstance(manifest, dict):
        raise ValueError("not a list of names")
    version = manifest.get("foundation_version")
    if type(version) is not int or version != ENEMY_FOUNDATION:
        error = f"foundation version {version!r}, this kit knows {ENEMY_FOUNDATION}"
        raise EnemyFoundation(error) if type(version) is int and version > ENEMY_FOUNDATION else ValueError(error)

    def rows(key):
        value = manifest.get(key)
        if not isinstance(value, list) or not all(isinstance(r, dict) for r in value):
            raise ValueError(f"{key} is not a list of rows")
        return value

    def word(value):
        return value if isinstance(value, str) and _ENEMY_WORD.fullmatch(value) else None

    def digest(key, none_ok=False):
        value = manifest.get(key)
        if none_ok and key in manifest and value is None:
            return None
        if not isinstance(value, str) or not _SHA256.fullmatch(value.lower()):
            raise ValueError(f"{key} is no SHA-256")
        return value.lower()

    built, extra = digest("built_files_sha256"), digest("extra_behaviors_sha256", none_ok=True)
    bits = 0
    for key, bit in (("custom", 1), ("enhanced", 2)):
        if not isinstance(manifest.get(key), bool):
            raise ValueError(f"{key} is neither true nor false")
        bits |= bit if manifest[key] else 0
    skipped = rows("skipped")
    lines = [ENEMY_SET_HEAD, "source " + " ".join(source.split()), f"built {built}", f"extra {extra or '-'}",
             f"bits {bits | (4 if extra else 0)}", f"skipped {len(skipped)}"]
    lines += ["skip " + "".join(c if " " <= c <= "~" else "?" for c in str(r.get("file")))[:100] for r in skipped[:8]]
    lines += [f"flag {n}" for n in sorted({word(r.get("name")) for r in rows("gamedata_flags")} - {None})]
    shots, bad = set(), 0
    for r in rows("projectiles"):
        actor, maker, sync = word(r.get("actor")), word(r.get("maker")), r.get("sync")
        if actor is None or maker is None or not maker.startswith("Enemy_"):
            bad += 1
            continue
        # (a word the module does not know, or none, is still listed: it then leaves the shot to each game and says so)
        shots.add(f"shot {actor} {maker} {word(sync) or '-'}")
    bad += max(0, len(shots) - ENEMY_SET_SHOTS)
    return lines + sorted(shots)[:ENEMY_SET_SHOTS], bad


def enemy_set(root, say=print):
    """Writes <mods>/coop-enemies.txt from the manifest of the enemy source that is on. No manifest, or one this kit
    does not know: no list. True when there is one. Never a reason to call the merge failed: nothing else needs it.
    Another foundation_version leaves a file with no list in it, only the word "unknown": the game tells the player."""
    out_path = os.path.join(root, ENEMY_SET_FILE)
    on = [(n, p) for n, p in load_order(root) if os.path.isfile(os.path.join(p, ENEMY_MANIFEST))]
    source = (next(((n, p) for n, p in reversed(on) if is_seed(n, p)), None)
              or next(((n, p) for n, p in reversed(on) if fold(n).rsplit("/", 1)[-1] == OWN_ENEMIES), None))
    lines, known = None, True
    if source:
        name, path = source
        try:
            with open(os.path.join(path, ENEMY_MANIFEST), encoding="utf-8-sig") as f:
                lines, bad = enemy_set_lines(json.load(f), name)
            say(f"Enemy files: {name}'s list read ({ENEMY_SET_FILE})."
                + (f" {bad} of its projectiles left out (no usable names, or more than {ENEMY_SET_SHOTS})." if bad else ""))
        except (OSError, ValueError, RecursionError) as e:   # (ValueError: broken JSON and text too)
            say(f"Enemy files: {name}'s {ENEMY_MANIFEST} not used ({e}): the game goes on as without it.")
            if isinstance(e, EnemyFoundation):   # (no "built" line: the module takes no set from it)
                lines, known = [ENEMY_SET_HEAD, "source " + " ".join(name.split()), "unknown foundation"], False
    if lines is None:
        if os.path.isfile(out_path):
            os.remove(out_path)
        return False
    data = ("\n".join(lines) + "\n").encode("utf-8")
    try:
        with open(out_path, "rb") as f:
            if f.read() == data:
                return known
    except OSError:
        pass
    write_atomic(out_path, data)
    return known


def undo(root, say=print):
    """Puts each kept original back, but only over the table the merge wrote: a new seed put into the folder since
    keeps its own table (the kept one is the old seed's). The kept folder and the mark go either way."""
    n = 0
    put_back_screens(root, say)   # (check_screen_rows: the pack's own screens table and layout list)
    if os.path.isfile(os.path.join(root, ONE_TIME_FILE)):   # (one_time_keys: written again at the next start)
        os.remove(os.path.join(root, ONE_TIME_FILE))
    if os.path.isfile(os.path.join(root, ENEMY_BASES_FILE)):   # (enemy_bases: written again at the next start)
        os.remove(os.path.join(root, ENEMY_BASES_FILE))
    if os.path.isfile(os.path.join(root, ENEMY_SET_FILE)):   # (enemy_set: written again at the next start)
        os.remove(os.path.join(root, ENEMY_SET_FILE))
    if os.path.isfile(os.path.join(root, OTHER_ACTORS_FILE)):   # (other_actor_fit: read again at the next start)
        os.remove(os.path.join(root, OTHER_ACTORS_FILE))
    for name, path in find_mods(root).items():
        put_back_models(root, name, path, say)   # (merge_self_models: each Link model back where it was written)
        gamedata_keep = os.path.join(path, GAMEDATA_KEEP)
        if os.path.isdir(gamedata_keep):   # (merge_gamedata: each list back where the merge wrote it)
            back = []
            for f in sorted(os.listdir(gamedata_keep)):
                stamp = read_text(os.path.join(gamedata_keep, f + ".txt")) if f.endswith(GAMEDATA_TAIL) else None
                target = os.path.join(path, *GAMEDATA, f)
                if os.path.isfile(target) and stamp_names(stamp, file_line(root, target)):
                    shutil.copyfile(os.path.join(gamedata_keep, f), target)
                    back.append(f)
            shutil.rmtree(gamedata_keep)
            say(f"Saved values: {name}'s own {', '.join(back)} back." if back else
                f"Saved values: {name} has another list than the merged one now: left as it is.")
            n += 1
        members_keep = os.path.join(path, MEMBERS_KEEP)
        if os.path.isdir(members_keep):   # (merge_members: each archive back where the merge wrote it)
            back = []
            for dirpath, _, fnames in os.walk(members_keep):
                for f in fnames:
                    if f.endswith(".txt"):
                        continue
                    kept = os.path.join(dirpath, f)
                    rel = os.path.relpath(kept, members_keep).replace(os.sep, "/")
                    stamp = read_text(kept + ".txt")
                    target = os.path.join(path, "romfs", *rel.split("/"))
                    if os.path.isfile(target) and stamp_names(stamp, file_line(root, target)):
                        shutil.copyfile(kept, target)
                        back.append(rel)
            shutil.rmtree(members_keep)
            say(f"Menus: {name}'s own {', '.join(sorted(back))} back." if back else
                f"Menus: {name} has other archives than the merged ones now: left as they are.")
            n += 1
        rows_keep = os.path.join(path, ROWS_KEEP)
        if os.path.isdir(rows_keep):
            back = []
            for f in sorted(os.listdir(rows_keep)):
                stamp = read_text(os.path.join(rows_keep, f + ".txt")) if f.endswith(RSDB_TAIL) else None
                table = os.path.join(path, *RSDB, f)
                if os.path.isfile(table) and stamp_names(stamp, file_line(root, table)):
                    shutil.copyfile(os.path.join(rows_keep, f), table)
                    back.append(f)
            shutil.rmtree(rows_keep)
            if os.path.isfile(os.path.join(path, ROWS_MARK)):
                os.remove(os.path.join(path, ROWS_MARK))
            say(f"Actor tables: {name}'s own {', '.join(back)} back." if back else
                f"Actor tables: {name} has other tables than the merged ones now (a new seed?): left as they are.")
            n += 1
        keep = os.path.join(path, KEEP_DIR)
        stamp = read_text(os.path.join(keep, STAMP))
        if stamp is None:
            continue
        back = False
        for f in os.listdir(keep):
            table = os.path.join(path, *RESOURCE, f)
            if f.endswith(TAIL) and os.path.isfile(table) and stamp_names(stamp, file_line(root, table)):
                shutil.copyfile(os.path.join(keep, f), table)
                back = True
        shutil.rmtree(keep)
        if os.path.isfile(os.path.join(path, MARK)):
            os.remove(os.path.join(path, MARK))
        say(f"Size tables: {name}'s own table is back." if back else
            f"Size tables: {name} has another table than the merged one now (a new seed?): left as it is.")
        n += 1
    return n


# fix-native-tabs-cs (owner, 0.14.0-rc1 2026-12-08: "our native tabs aren't showing", the Characters page's NPC picks and
# the other co-op pages black). On Longshot 4 the game is the player's .nup (profile.json "game") and no RomFS folder
# lies beside the game, so the module's start merge (coop_start_merge_module.cpp: --romfs only for a <game>/romfs/Pack)
# ran without the game's own files and every step that tells a mod's change from the game's was skipped ("Not merged
# without the game's own copy (--romfs)", "a size table needs the game's dictionaries"). Character Select's copies then
# won over the pack's: Longshot 4 serves one archive of the mods' members, the lowest mod's member where two changed it
# (MenuOverlay_00.buil, CharacterMenu_00.buil, their .msbt in Mals), so co-op's - menu tabs were gone and its pages had
# no layout; his RSDB tables, saved values list and size table won whole the same way. The files the merge reads are
# taken out of the .nup once into <home>/coop-game-files/<key>/romfs (home: the profile's folder's parent, so every
# profile of one Squadala home shares one copy; key: the .nup's path, size and time) and read as the game's RomFS.
GAME_FILES_DIR = "coop-game-files"
GAME_FILES_STAMP = "coop-game-files.txt"
GAME_FILES_USER = "coop-game-files.user"   # (+pid, in a <key>.part a start merges from where it is: not moved while it runs)
GAME_FILES_HEAD = "coop-game-files 3"   # (2: fix-puppet-voices-0144, the sound list table; 3: fix-ootrr-menu-3, the
                                          # menus' sequence files: a copy taken before is taken again)
# (what the steps read from the game: dictionaries, RSDB tables, saved values, the size table, the menu archives, the
# layout category table and the sound list table (merge_members), the actor packs (other_actor_fit); GAME_TREES whole:
# one_time_keys' scenes)
GAME_FILES = ("Pack/ZsDic.pack.zs", "RSDB/*", "GameData/*", "System/Resource/*", "Mals/*", "UI/Layout2Archive/*",
              CATEGORY_FILE, "Pack/Actor/*.pack.zs", BARSLIST_DIR + "/BarslistPack.Product.*.byml.zs",
              SEQUENCE_DIR + "/*" + SEQUENCE_TAIL)
GAME_TREES = ("Banc",)


NO_GAME_FILES = "merged without the game's own files"


def _why(e, path=""):
    """An error's words without the path it names (the lines go into problem reports): `path` by its name only (a
    NupError starts with the .nup's full path)."""
    words = str(getattr(e, "strerror", None) or e)
    if path:
        words = words.replace(path, os.path.basename(os.path.normpath(path)))
    return f"{type(e).__name__}: {words}"


def profile_game(profile_dir, say=lambda line: None):
    """profile.json's top-level "game" (Longshot 4: the player's .nup, or the folder with romfs and exefs an earlier kit's
    game is built from; the module's CoopProfileMods game file), or '' (one line said: why)."""
    try:
        with open(os.path.join(profile_dir, PROFILE_LIST), "rb") as f:
            text = f.read().decode("utf-8")
        top = json.loads(text[1:] if text.startswith("\ufeff") else text)
    except (OSError, UnicodeDecodeError, ValueError) as e:
        say(f"Game files: not read: the profile's {PROFILE_LIST} could not be read ({_why(e)}): {NO_GAME_FILES}.")
        return ""
    game = top.get("game") if isinstance(top, dict) else None
    if not isinstance(game, str) or not game:
        say(f"Game files: not read: the profile's {PROFILE_LIST} names no game: {NO_GAME_FILES}.")
        return ""
    # (fix-start-merge-essentials-0142: a relative "game" is the profile folder's, as the builder and both kits read it:
    # longshot-install.ps1 Get-SquadalaProfileGame, longshot-install.sh)
    return game if os.path.isabs(game) else os.path.join(profile_dir, game)


def _nup_tree(n, d):
    for name, (kind, _i) in sorted(n.listdir(d).items()):
        rel = f"{d}/{name}"
        if kind == "f":
            yield rel
        else:
            yield from _nup_tree(n, rel)


def nup_game_files(n):
    """The RomFS paths of GAME_FILES and GAME_TREES in an open Nup."""
    rels = set()
    for pattern in GAME_FILES:
        rels.update(n.glob(pattern))
    for top in GAME_TREES:
        rels.update(_nup_tree(n, top))
    return sorted(rels)


GAME_FILES_LOCK = "coop-game-files.lock"
GAME_FILES_WAIT = START_MERGE_CUT * 0.4   # seconds a start waits for another start of this home taking the game files
                                          # out; then it takes out its own copy (the rest of the cut is for that and the merge)


def _pid_alive(pid):
    """Whether process `pid` still runs (True when it cannot be told). Never signals it: on Windows os.kill ends it."""
    if os.name == "nt":
        try:
            import ctypes
            k32 = ctypes.WinDLL("kernel32", use_last_error=True)
            k32.OpenProcess.restype = ctypes.c_void_p
            h = k32.OpenProcess(0x1000, False, pid)   # (PROCESS_QUERY_LIMITED_INFORMATION)
            if not h:
                return ctypes.get_last_error() == 5   # (ERROR_ACCESS_DENIED: it runs, as another user)
            try:
                code = ctypes.c_ulong()
                return not k32.GetExitCodeProcess(ctypes.c_void_p(h), ctypes.byref(code)) or code.value == 259
            finally:
                k32.CloseHandle(ctypes.c_void_p(h))
        except (OSError, AttributeError, ImportError):
            return True
    try:
        os.kill(pid, 0)
        return True
    except ProcessLookupError:
        return False
    except OSError:
        return True


def _game_files_left(base, key):
    """What in `base` is not the copy `key`: an older .nup's copy, a .part a start left behind (this
    version's <key>.part, kept for a resume of its own key only; v0.14.0's <key>.part<pid> once its process is gone)."""
    left = []
    for old in os.listdir(base):
        if old in (key, f"{key}.part"):
            continue
        m = re.fullmatch(r"[0-9a-f]+\.part(\d+)", old)
        if m and _pid_alive(int(m.group(1))):
            continue
        left.append(old)
    return left


def game_romfs(game, home, say=print, wait=None):
    """The game's RomFS folder for the merge: for a folder, the RomFS in it (dumpcheck.resolve: `game` itself, or the
    `romfs` of a dump folder with romfs and exefs, which Longshot 4 builds from too: longshot-install.ps1
    New-SquadalaV3GameDump; fix-merge-game-files-unread-0152); for a .nup, the files the merge reads
    taken out once under `home`/coop-game-files/<key>/romfs and kept while the .nup is the same (its stamp names it);
    '' (one line said) when it cannot be read: the merge then runs as without --romfs.
    fix-start-merge-essentials-0142 (rows 715/718, local co-op on a slow PC): one start of the home takes them out at a
    time (`home`/coop-game-files.lock, beside the folder); the others wait and use the copy it put in place, so N games do not each take out
    their own at once. They go into <key>.part one file at a time (each written whole, then renamed), so a start killed
    on the way (the game's START_MERGE_CUT, the game closed) leaves what it took and the next start goes on from there.
    A start that waited GAME_FILES_WAIT for the holder takes out its own copy beside (<key>.part<pid>, as v0.14.0 did)
    rather than merge without them (review round 1: '' deleted the one-time list and left Player_Child unmerged)."""
    if not game:
        return ""
    name = os.path.basename(os.path.normpath(game))
    if os.path.isdir(game):
        romfs = dumpcheck.resolve(game)
        if os.path.isfile(os.path.join(romfs, "Pack", "ZsDic.pack.zs")):
            return romfs
        say(f"Game files: not read: the game folder {name} has no romfs/Pack/ZsDic.pack.zs (the files it was made from "
            f"were moved or deleted?): {NO_GAME_FILES}.")
        return ""
    if not os.path.exists(game):
        say(f"Game files: not read: {name} is not where the profile names it (moved, renamed, or its drive is not "
            f"there): {NO_GAME_FILES}.")
        return ""
    try:
        if not nup.is_nup(game):
            say(f"Game files: not read: {name} is not a .nup or a RomFS folder: {NO_GAME_FILES}.")
            return ""
        st = os.stat(game)
        key_line = f"{GAME_FILES_HEAD}\t{os.path.normcase(os.path.abspath(game))}\t{st.st_size}\t{st.st_mtime_ns}"
        key = hashlib.sha1(key_line.encode("utf-8")).hexdigest()[:16]
        base = os.path.join(home, GAME_FILES_DIR)
        out = os.path.join(base, key)
        stamp = lambda d: (read_text(os.path.join(d, GAME_FILES_STAMP)) or "").split("\n")[0]
        if stamp(out) == key_line and not _game_files_left(base, key):
            return os.path.join(out, "romfs")   # (every later start: no lock, nothing read)
        os.makedirs(base, exist_ok=True)

        def put_in_place(part):
            """part (whole, stamped) becomes out, unless another start put the same in place meanwhile."""
            if stamp(out) != key_line:
                if not remove_settled(out):
                    say(f"Game files: the old copy {out} could not be removed (a file in it is held open).")
                try:
                    replace_settled(part, out)
                    return True
                except OSError:
                    if stamp(out) != key_line:   # (not another start's copy that came in between)
                        raise
            shutil.rmtree(part, ignore_errors=True)
            return False

        lock = hold_lock(open(os.path.join(home, GAME_FILES_LOCK), "a+b"),
                         0 if stamp(out) == key_line else GAME_FILES_WAIT if wait is None else wait)
        if lock is None and stamp(out) != key_line:
            # (the holder is slow or stuck: this start's own copy beside, never a resume of the holder's <key>.part)
            part = f"{out}.part{os.getpid()}"
            shutil.rmtree(part, ignore_errors=True)
            try:
                with nup.Nup(game) as n:
                    rels = nup_game_files(n)
                    for rel in rels:
                        nup.write_under(os.path.join(part, "romfs"), rel, n.read(rel))
                with open(os.path.join(part, GAME_FILES_STAMP), "w", encoding="utf-8", newline="\n") as f:
                    f.write(f"{key_line}\n{len(rels)} files\n")
            except BaseException:   # (its own copy could not be made: nothing of it stays; said below as not read)
                shutil.rmtree(part, ignore_errors=True)
                raise
            try:
                own = put_in_place(part)
            except OSError as e:   # (whole and stamped: used where it is; a later holder clears it once this start is gone)
                say(f"Game files: {len(rels)} of the game's files taken out of {os.path.basename(game)}, but the copy "
                    f"could not be put in place ({type(e).__name__}: {e}): this start uses it where it is ({part}).")
                return os.path.join(part, "romfs")
            say(f"Game files: another start of the game was still taking them out of {os.path.basename(game)} after "
                f"{GAME_FILES_WAIT if wait is None else wait:.0f} s: "
                + (f"this start took out its own ({len(rels)} files, kept in {out})." if own
                   else "it put them in place meanwhile."))
            return os.path.join(out, "romfs")
        try:
            if stamp(out) != key_line:   # (else another game of this home put it in place while this one waited)
                part = f"{out}.part"
                taken = 0
                whole = stamp(part) == key_line   # (an earlier start took it all out but could not put it in place)
                with nup.Nup(game) as n:
                    rels = nup_game_files(n)
                    for rel in rels:
                        if os.path.isfile(os.path.join(part, "romfs", *rel.split("/"))):
                            continue   # (taken whole by a start that was stopped)
                        nup.write_under(os.path.join(part, "taking"), rel, n.read(rel))
                        dst = os.path.join(part, "romfs", *rel.split("/"))
                        os.makedirs(os.path.dirname(dst), exist_ok=True)
                        replace_settled(os.path.join(part, "taking", *rel.split("/")), dst)
                        taken += 1
                shutil.rmtree(os.path.join(part, "taking"), ignore_errors=True)
                with open(os.path.join(part, GAME_FILES_STAMP), "w", encoding="utf-8", newline="\n") as f:
                    f.write(f"{key_line}\n{len(rels)} files\n")
                # (an earlier start that could not put it in place may still merge from it: never move it under that start)
                users = [u for u in os.listdir(part) if u.startswith(GAME_FILES_USER)]
                live = [u for u in users if u[len(GAME_FILES_USER):].isdigit()
                        and int(u[len(GAME_FILES_USER):]) != os.getpid() and _pid_alive(int(u[len(GAME_FILES_USER):]))]
                if live:
                    open(os.path.join(part, f"{GAME_FILES_USER}{os.getpid()}"), "wb").close()
                    say(f"Game files: an earlier start still merges from the copy in {part}: this start uses it where it "
                        f"is too; a later start puts it in place.")
                    return os.path.join(part, "romfs")
                for u in users:
                    os.remove(os.path.join(part, u))
                try:
                    put_in_place(part)   # (a start that gave up waiting may have put its own in place meanwhile)
                except OSError as e:   # (the copy is whole and stamped: never merge without it; the next start puts it in place)
                    open(os.path.join(part, f"{GAME_FILES_USER}{os.getpid()}"), "wb").close()
                    say(f"Game files: {len(rels)} of the game's files taken out of {os.path.basename(game)}, but the copy "
                        f"could not be put in place ({type(e).__name__}: {e}): this start uses it where it is ({part}); "
                        f"a later start puts it in place.")
                    return os.path.join(part, "romfs")
                kept = len(rels) - taken
                if whole and not taken:
                    say(f"Game files: the {len(rels)} game's files an earlier start took out of {os.path.basename(game)} "
                        f"are put in place (kept in {out}).")
                else:
                    say(f"Game files: {len(rels)} of the game's files taken out of {os.path.basename(game)} for the merge "
                        f"(once, kept in {out})" + (f"; {kept} of them by a start that was stopped." if kept else "."))
            if lock:   # (only the holder clears: no other start of this home is taking files out now)
                for old in _game_files_left(base, key):
                    p = os.path.join(base, old)
                    if os.path.isdir(p):
                        shutil.rmtree(p, ignore_errors=True)
                    else:
                        try:
                            os.remove(p)
                        except OSError:   # (in use: left for a later start; the copy in place is still used)
                            pass
        finally:
            if lock:
                lock.close()
        return os.path.join(out, "romfs")
    except (OSError, ValueError, KeyError, struct.error, ImportError, nup.NupError) as e:
        say(f"Game files: not read from {name} ({_why(e, game)}): {NO_GAME_FILES}.")
        return ""


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    ap.add_argument("--mods", default="")
    ap.add_argument("--profile", default="",
                    help="Longshot v4: the profile folder; mods = <profile>/mods, order and switches from its profile.json")
    ap.add_argument("--romfs", default="",
                    help="the game's RomFS folder, or its .nup (Longshot 4; with --profile, profile.json's \"game\" when "
                         "not given)")
    ap.add_argument("--undo", action="store_true")
    ap.add_argument("--in-game", action="store_true",
                    help="run by the game itself (host/mods.c, patch 0011): menu files kept aside stay aside")
    a = ap.parse_args(argv)
    if bool(a.mods) == bool(a.profile):
        ap.error("one of --mods or --profile")
    _profile["dir"] = a.profile or None
    if a.profile:
        a.mods = os.path.join(a.profile, "mods")
    if not os.path.isdir(a.mods):
        return 0
    lock = merge_lock(a.mods)
    if lock is None:
        print(f"Size tables: not merged (another start of the game was still merging this mods folder after "
              f"{LOCK_WAIT:.0f} s).")
        return 1
    try:
        hashes_load(a.mods)
        return _main(a)
    finally:
        hashes_save()
        _hashes.update(path=None, known={}, changed=False)
        if lock:
            lock.close()


def _main(a):
    import time
    if a.undo:
        undo(a.mods)
        return 0
    # (fix-native-tabs-cs: a .nup, given or the profile's game, read as the game's RomFS; a folder given stays as it is)
    game = a.romfs or (profile_game(_profile["dir"], print) if _profile["dir"] is not None else "")
    packed = ""   # (the .nup a.romfs was taken out of: loose_shorts measures the game's models in it)
    if game and (not a.romfs or os.path.isfile(game)):
        packed = game if os.path.isfile(game) else ""
        home = os.path.dirname(os.path.abspath(_profile["dir"] if _profile["dir"] is not None else a.mods))
        a.romfs = game_romfs(game, home)
    started, passes = time.monotonic(), 0
    while True:
        _went.clear()
        passes += 1
        before, code = _merge_pass(a, game, packed)
        now = mods_now(a.mods)
        if now == before and not _went:
            return code
        gone = sorted(n for n in _went | set(before[0]) if n not in now[0])
        made = sorted(n for n in _went | set(now[0]) if n in now[0] and (n in _went or before[0].get(n) != now[0][n]))
        what = " and ".join(([f"{', '.join(gone)} went away or was switched off"] if gone else [])
                            + ([f"{', '.join(made)} was put in, switched on or replaced"] if made else [])
                            or ["their order changed"])
        # (a pass takes up to a minute, and the game ends the whole merge at START_MERGE_CUT)
        if passes >= MERGE_PASSES or time.monotonic() - started > START_MERGE_CUT / 4:
            print(f"Mods: your mods changed again while they were merged ({what}): start Squadala again once your mods "
                  "folder is as you want it.")
            return 1
        print(f"Mods: your mods changed while they were merged ({what}): merging them again as they are now.")
        mods_settled(a.mods)


MERGE_PASSES = 3   # (_main: the merge again when the mods changed under it, at most this many in all)


def _merge_pass(a, game, packed):
    """One merge of the mods that are on. Returns (mods_now as it began, 0 or 1)."""
    # (fix-menus-merge-own-archive-0143: before every step, so no copy of the pack is taken as another mod's file)
    # (a copy it could not set aside is said; the merge runs as before and guard_menus still checks the menus' sizes)
    try:
        park_own_copies(a.mods)
    except OSError as e:   # (a folder it could not list)
        print(f"Mods: copies of the co-op puppet pack not looked for ({type(e).__name__}: {e}).")
    # (fix-screen-rows-no-layout-0143: the pack's own screens table as it shipped, before any step reads it)
    try:
        put_back_screens(a.mods)
    except OSError as e:
        print(f"Screens: the co-op puppet pack's own screens table could not be put back ({type(e).__name__}: {e}).")
    before = mods_now(a.mods)
    return before, _merge_steps(a, game, packed)


def _merge_steps(a, game, packed):
    won = []
    if _profile["dir"] is not None:
        won = store_winners(a.mods, load_order(a.mods))
        for line in won:
            t, mod = line.split(": ", 1)
            print(f"{t}: {mod} is a downloaded mod and wins it: not merged; move a mod from your mods folder below it")
    # fix-start-merge-essentials-0142 (rows 715/718/728/729): the co-op lists (one_time_keys: the one-time pickups and
    # the heart check's lines; merge_members: our Link's LiftableRef) run whatever the size-table steps do. A store mod
    # that wins a table, or one step that raised, skipped both before: no heart restore, nobody could carry Link.
    broke = []

    def step(what, run, failed):
        try:
            return run()
        except SystemExit:
            raise
        except Exception as e:  # (a file the step could not read: the others still run)
            print(f"{what} ({type(e).__name__}: {e}).")
            broke.append(what)
            return failed

    try:
        rows_failed, fit = 0, {}
        if not won:   # (they write into the tables' winners: a store mod's folder is read-only)
            rows_failed, fit = step("Size tables: not merged", lambda: merge_rows(a.mods, a.romfs), (1, {}))
            for k, n in step("Size tables: not merged", lambda: merge_gamedata(a.mods, a.romfs), {}).items():
                fit[k] = max(fit.get(k, 0), n)
        once_failed = step("One-time pickups: not listed",
                           lambda: one_time_keys(a.mods, a.romfs, keep=bool(game) and not a.romfs), 1)
        try:
            enemy_bases(a.mods, a.romfs)
        except Exception as e:   # (its own line; nothing the other steps write depends on it)
            print(f"Custom enemies: not listed ({type(e).__name__}: {e}).")
        try:
            enemy_set(a.mods)
        except Exception as e:   # (as above)
            print(f"Enemy files: not listed ({type(e).__name__}: {e}).")
        failed = 0
        if any(line.split(": ", 1)[0].endswith(TAIL) for line in won):
            # (a merged archive is larger than the winner's: with a store mod's size table nothing can make room for it,
            # and the game loads a file larger than its entry as a failed resource)
            print("Actor packs: Player_Child and the menus' archives not merged: a downloaded mod's size table wins, "
                  "which cannot hold their merged sizes.")
            failed += 1
        else:
            members_failed, members_fit = step("Actor packs: Player_Child and the menus' archives not merged",
                                               lambda: merge_members(a.mods, a.romfs), (1, {}))
            for k, n in members_fit.items():
                fit[k] = max(fit.get(k, 0), n)
            if not won:   # (row 202: your Link's colours with Character Select)
                # fix-tunic-names-count-0144 (rows 1438/1466): said, not counted. A Link model of a mod not given
                # co-op's own tunic names changes only your own Link's colour; counted, one cosmetic model read as
                # "merge: ended with 1 (failed)" beside tables that merged.
                try:
                    merge_self_models(a.mods, a.romfs)
                except Exception as e:   # (its own line; nothing the other steps write depends on it)
                    print(f"Self models: not merged ({type(e).__name__}: {e}).")
            failed += members_failed + step("Size tables: not merged", lambda: merge_mods(a.mods, a.romfs, fit=fit,
                                                                                      game=packed), 1)
        if broke:   # (a step that could not finish cannot say whether the table holds the menu files' sizes)
            park_menus(a.mods)
            check_screen_rows(a.mods, a.romfs)
            return 1
        # Last, on the tables as the game will read them: the pack's menu files only where they can load.
        menus_failed = guard_menus(a.mods, a.romfs, put_back=not a.in_game)
        # (then every screen row against the layouts the game will read: fix-screen-rows-no-layout-0143; said, not
        # counted: no table the puppets need depends on it)
        check_screen_rows(a.mods, a.romfs)
        return 1 if (won or failed or rows_failed or menus_failed or once_failed) else 0
    except SystemExit:  # (zs._zstd: no zstandard package)
        print("Size tables: not merged (this Python has no zstandard package): with a mod that has its own size "
              "table, the other players can't be shown.")
        park_menus(a.mods)
        check_screen_rows(a.mods, a.romfs)
        return 1
    except Exception as e:  # (a file the merge could not read: the menus must not be left unchecked)
        print(f"Size tables: not merged ({type(e).__name__}: {e}).")
        park_menus(a.mods)
        check_screen_rows(a.mods, a.romfs)
        return 1


if __name__ == "__main__":
    sys.exit(main())
