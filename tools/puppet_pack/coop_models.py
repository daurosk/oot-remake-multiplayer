"""Installed custom models ("coop-models", design-custom-models-0145): the player's own model folders, checked
before any build and made into skins (skin.py) on the player's own PC. Nothing here is ever sent or downloaded:
another player's model shows only when this PC has the same files (the same hash, folder_hash).

Two forms of a model folder:

- the pack form: a character model mod with its own Pack/Actor/Player_<Age>.pack (skin.py, as before);
- the model-only form: no Pack/Actor, only the game's own player model names, romfs/Model/Player_<Age>.Player_<Age>
  .bfres.zs, with textures of its own in romfs/Tex. Such a folder put into mods would replace Link for everyone; as a
  skin the builder copies the GAME's player pack with a ModelInfo of its own naming the model under a project of its
  own, CoopSkin_<id>_<Age> (FmdbName stays Player_<Age>), and takes the mod's model under that project's file name
  (synth_members, skin.load). The mod's bytes are never changed.

The checks (K1-K10) refuse a folder with a plain line before anything of it is built; a refused folder is left out
alone (write_skins), every other model and the pack are built.
"""
import hashlib
import json
import os
import re
import struct

from . import bfres, byml, zs

HASH_FORMAT = b"coop-model/1\0"
META_FILE = "coop-model.json"
MAX_TOTAL = 400 * 1000 * 1000   # K2: a folder's bytes
MAX_FILES = 2000                # K2: a folder's files
MAX_MODEL_RAW = 32 * 1024 * 1024  # K2: a model's declared unpacked size (zip-bomb guard)
MAX_TEX_RAW = 64 * 1024 * 1024    # K2: a texture's
MAX_SKIN_COUNT = 8              # K5: skin indices per vertex
ROUND = 0x1000                  # K10
TEX_MARGIN = 0x1000             # K10: a texture's entry over its unpacked size (the game's own: +280..288 bytes)
# K1: never in a model folder, anywhere (code, patches, scripts).
CODE_EXTS = (".dll", ".exe", ".nro", ".nso", ".nsp", ".ips", ".pchtxt", ".bat", ".cmd", ".ps1", ".psm1", ".vbs",
             ".js", ".jse", ".wsf", ".py", ".pyc", ".sh", ".lnk", ".scr", ".com", ".msi", ".jar", ".lua", ".so",
             ".dylib", ".elf", ".kip", ".npdm", ".reg", ".hta")
CODE_DIRS = ("exefs", "cheats")
# Beside romfs (the folder's top only): the model's own description and its maker's notes, never read as anything.
TOP_DOCS = (".md", ".txt")
# Phase 3 (r2.3): a tunic made for the model, beside its body: Model/Armor_<Age>_<name>.Armor_<Age>_<name>.bfres.zs (the
# game's own item model names). Worn on the model's puppet as the item's copy <item>_Skin_<id> (skin.gear_items), on
# your own Link as a self file; the game's item, which every other Link wears, is never changed.
ARMOR_RE = re.compile(r"^Model/(Armor_(?:Adult|Child)_[A-Za-z0-9_]+)\.\1\.bfres\.zs$")
# design-model-folder-weapons-0152 phase 1: a sword or sheath made for the model, beside its body, under the game's own
# model file name (weapon_table reads which from the game's packs). On your own Link: a self file over the sword's pack,
# as a tunic's; on puppets: copies <item>_Skin_<id>_W<k>, one per wearer in view (a sword's blade values live with its
# model resource, look_items "Wearer copies"). A sheath is an actor of its own the sword names (WeaponParam
# SheathName): <sheath>_Skin_<id>, named by the model's own sword only, so no other Link's sheath changes.
LINK_SWORDS = ("Weapon_Sword_Kokiri", "Weapon_Sword_Master", "Weapon_Sword_Biggoron", "Weapon_Sword_Giant",
               "Weapon_Sword_BrokenGiant")
# Phase 2: his shields. Their clips are bound to the game's model project, so a model's shield goes into that project
# under a FmdbName of its own (fmdb_tag), as the Look twins; it has no blade, so one copy <item>_Skin_<id> serves all.
LINK_SHIELDS = ("Weapon_Shield_Deku", "Weapon_Shield_Hylian", "Weapon_Shield_Mirror")
ITEM_FILE_RE = re.compile(r"^Model/((?:Weapon|Item)_[^/]*)$")
SWORD_COPIES = 4        # W<k>: wearers of one model in view with its swords; a further one has the game's sword
SHEATHS = True          # False: the folder's sheaths are left out (should the game refuse a sheath under a new name)
SHIELDS = True          # False: its shields are (should the game refuse the model in its own project)
SHAPE_HEAP = 0x8000     # an item's instance heap grows this much a shape or material over the game's piece (the
SHAPE_PRE_HEAP = 0x1000  # Master Sword's three take ~0x6500 each over the Kokiri Sword's one), its render info this


class ModelError(ValueError):
    """A model folder refused (the reason is the player's line)."""


def project(skin_id, variant):
    """The model-only form's project: never Player_<Age> (no hook rewrites a CoopSkin_ project) and never the
    numbered-character pattern Player_<Age>_C<nnn>."""
    return f"CoopSkin_{skin_id}_{variant}"


def player_model(variant):
    return f"Model/Player_{variant}.Player_{variant}.bfres.zs"


def skin_model(skin_id, variant):
    """The mod's player model under the skin's project (a pack path; the file is the mod's, unchanged)."""
    return f"Model/{project(skin_id, variant)}.Player_{variant}.bfres.zs"


def model_info_path(skin_id, variant):
    return f"Component/ModelInfo/{project(skin_id, variant)}.engine__component__ModelInfo.bgyml"


def armor_item(rel):
    """The item of a tunic model path (ARMOR_RE: Model/Armor_Adult_Zora.Armor_Adult_Zora.bfres.zs -> Armor_Adult_Zora),
    else None."""
    m = ARMOR_RE.match(rel)
    return m.group(1) if m else None


def armor_variant(item):
    return "Adult" if item.startswith("Armor_Adult_") else "Child"


def gear_project(skin_id, item):
    """A tunic's own project (CoopSkin_<id>_<item>): the mod's model under it, as the body's (project())."""
    return f"CoopSkin_{skin_id}_{item}"


def gear_model(skin_id, item):
    """The mod's tunic model under the skin's project (a pack path; the file is the mod's, unchanged)."""
    return f"Model/{gear_project(skin_id, item)}.{item}.bfres.zs"


def gear_info_path(skin_id, item):
    return f"Component/ModelInfo/{gear_project(skin_id, item)}.engine__component__ModelInfo.bgyml"


def weapon_info_path(skin_id, item):
    """The sword's WeaponParam naming the model's sheath: a path of its own (the game keeps a param by its path, and
    every other copy of the sword has the game's in its pack)."""
    return f"Component/WeaponParam/CoopSkin_{skin_id}_{item}.game__component__WeaponParam.bgyml"


def sword_copy(skin_id, item, k):
    """The actor of a model's sword for its k-th wearer in view (coop_skins.h CopySlots)."""
    return f"{item}_Skin_{skin_id}_W{k}"


def sword_project(skin_id, item, k):
    return f"{gear_project(skin_id, item)}_W{k}"


def fmdb_tag(index):
    """The FmdbName tag of the index-th model (0 first) for a piece that keeps the game's model project
    (look_items.keeps_project, copy_fmdb): never a Look copy's L<k> or a wearer copy's B<letter>."""
    from .look_items import COPY_CHARS
    if not 0 <= index < len(COPY_CHARS):
        raise ModelError(f"no name left for its piece (model {index + 1} of at most {len(COPY_CHARS)})")
    return f"S{COPY_CHARS[index]}"


def has_weapon_files(files):
    return any(ITEM_FILE_RE.match(f) for f in files)


def weapon_table(dicts, game_read, game_has):
    """Link's swords, their sheaths and his shields, read from the game's packs: {"swords": {item: {"members", "project", "fmdbs"
    (its model, then its sub models), "param" (its WeaponParam's path), "sheath" (the sheath's actor)}}, "sheaths":
    {actor: {"members", "project", "fmdb"}}, "shields": {item: the same}, "files": {model path: ("sword" | "sheath" |
    "shield", project, fmdb)}}. A piece not read is not in it (its file is then no model of Link's)."""
    from . import look_items, sarc

    def members_of(actor):
        rel = f"Pack/Actor/{actor}.pack.zs"
        return sarc.read(dicts.decompress(game_read(rel))) if game_has(rel) else None
    swords, sheaths, shields, files = {}, {}, {}, {}
    for item in LINK_SWORDS:
        try:
            members = members_of(item)
            if members is None:
                continue
            _, proj, _ = look_items.model_info(members, item)
            fmdbs = look_items.own_fmdbs(members, item)
            param = (look_items.actor_components(members, item) or {}).get("WeaponRef")
            param = param[1:] if isinstance(param, str) and param.startswith("?") else None
            sheath = None
            if param in members:
                m = re.match(r"^Work/Actor/([A-Za-z0-9_]+)\.engine__actor__ActorParam\.gyml$",
                             str(byml.loads(members[param]).get("SheathName")))
                sheath = m.group(1) if m else None
            if sheath is not None and sheath not in sheaths:
                sm = members_of(sheath)
                if sm is None:
                    sheath = None
                else:
                    sf, sp, _ = look_items.model_info(sm, sheath)
                    sheaths[sheath] = {"members": sm, "project": sp, "fmdb": sf}
                    files[f"Model/{sp}.{sf}.bfres.zs"] = ("sheath", sp, sf)
        except (ValueError, KeyError, AttributeError, struct.error, IndexError):   # not a pack read here
            continue
        swords[item] = {"members": members, "project": proj, "fmdbs": fmdbs, "param": param, "sheath": sheath}
        for f in fmdbs:
            files[f"Model/{proj}.{f}.bfres.zs"] = ("sword", proj, f)
    for item in LINK_SHIELDS:
        try:
            members = members_of(item)
            if members is None:
                continue
            fmdb, proj, _ = look_items.model_info(members, item)
        except (ValueError, KeyError, AttributeError, struct.error, IndexError):
            continue
        shields[item] = {"members": members, "project": proj, "fmdb": fmdb}
        files[f"Model/{proj}.{fmdb}.bfres.zs"] = ("shield", proj, fmdb)
    return {"swords": swords, "sheaths": sheaths, "shields": shields, "files": files}


def weapon_file(rel, table):
    """What a model folder's Model/Weapon_* or Item_* file is: "" when taken, else the plain line of a file left out
    alone; ModelError when it refuses the folder; None when it is no such file."""
    m = ITEM_FILE_RE.match(rel)
    if m is None:
        return None
    name = m.group(1)
    if name.endswith("_fracture.bfres.zs"):
        return f"{rel} left out: the broken pieces stay the game's"
    if table is not None and rel in table["files"]:
        kind = table["files"][rel][0]
        if (kind == "sheath" and not SHEATHS) or (kind == "shield" and not SHIELDS):
            return f"{rel} left out: the game's {kind} stays"
        return ""
    if "_Dark" in name:
        raise ModelError(f"{rel}: that piece is an enemy's, not Link's")
    if ".anim." in name or "Land_HrlCity_MasterSword" in name:
        raise ModelError(f"{rel}: the pedestal's sword and the clips stay the game's")
    raise ModelError(f"{rel}: only swords, shields and sheaths so far, under the game's own model file names ("
                     + ", ".join(sorted(p[len("Model/"):] for p in (table or {"files": {}})["files"])) + ")")


def check_weapons(romfs, files, dicts, read, game_read, game_has, game_table, table, name_taken=None):
    """design-model-folder-weapons-0152: K3, K4, K5w, K7 and K10 of the folder's swords, shields and sheaths. K5w: the skeleton is
    the game's piece's exactly (the hand's bone, the back's, a rope's and a cloth's). Returns {model path: {"kind",
    "project", "fmdb", "path" (the mod's file), "data", "size" (its table entry), "grown" (shapes or materials over the
    game's)}}; ModelError on any refusal (the whole model, as its body)."""
    name_taken = name_taken or game_has
    tex_names = {f[len("Tex/"):-len(".bntx.zs")] for f in files if f.startswith("Tex/") and f.endswith(".bntx.zs")}
    out = {}
    for rel in files:
        if weapon_file(rel, table) != "":
            continue
        kind, proj, fmdb = table["files"][rel]
        entry = game_table.get(rel[:-3])
        if not game_has(rel) or entry is None:
            raise ModelError(f"{rel}: the game has no such model (or no size for it) to measure it by")
        path = os.path.join(romfs, *rel.split("/"))
        data = unpack(rel, read(path), dicts, MAX_MODEL_RAW)   # K3
        try:
            mine = bfres.Bfres(data)   # K4
            game_data = dicts.decompress(game_read(rel))
            game = bfres.Bfres(game_data)
            ours, theirs = [[(b.name, b.parent) for b in m.skeleton()] for m in (mine, game)]
        except (ValueError, struct.error, IndexError, KeyError, OSError) as e:
            raise ModelError(f"{rel}: not a model the game reads ({e})")
        if mine.model.name != fmdb:
            raise ModelError(f"{rel}: its model is named {mine.model.name}, not {fmdb}")
        if ours != theirs:
            i = next((i for i, (a, b) in enumerate(zip(ours, theirs)) if a != b), min(len(ours), len(theirs)))
            raise ModelError(f"{rel}: its bones are not the game's {kind}'s (bone {i}: "
                             f"{ours[i][0] if i < len(ours) else '(none)'}, the game's "
                             f"{theirs[i][0] if i < len(theirs) else '(none)'}): it would not sit in the hand or on "
                             "the back")
        if any(i >= len(ours) for i in mine.model.matrix_bones):
            raise ModelError(f"{rel}: a skin index names a bone it does not have")
        if any(s.skin_count > MAX_SKIN_COUNT for s in mine.model.shapes):
            raise ModelError(f"{rel}: a shape with more than {MAX_SKIN_COUNT} skin indices per vertex")
        theirs = _textures(game.model)
        missing = sorted(t for t in _textures(mine.model)
                         if t not in tex_names and t not in theirs and not name_taken(f"Tex/{t}.bntx.zs"))
        if missing:
            raise ModelError(f"{rel}: {len(missing)} textures are in neither the model nor the game ("
                             + ", ".join(missing[:5]) + (" ..." if len(missing) > 5 else "")
                             + "): a weapon ships every texture it names, under names of its own")
        grown = max(len(mine.model.shapes) - len(game.model.shapes),
                    len(mine.model.materials) - len(game.model.materials), 0)
        out[rel] = {"kind": kind, "project": proj, "fmdb": fmdb, "path": path, "data": data, "grown": grown,
                    "size": round_up(entry + max(0, len(data) - len(game_data)))}   # K10
    return out


def drop_variations(doc, fmdbs):
    """A ModelInfo's or GameActorInfo row's ModelVariationAnims without the clips made for the models in 'fmdbs'
    (<fmdb>_Color.fmab): they put the game's textures on a material of the game's name."""
    anims = doc.get("ModelVariationAnims")
    if isinstance(anims, list):
        kept = [a for a in anims if not (isinstance(a, dict) and variation_of(str(a.get("Fmab"))) in fmdbs)]
        doc.pop("ModelVariationAnims")
        if kept:
            doc["ModelVariationAnims"] = kept
    return doc


def variation_of(fmab):
    """The model a colour clip is made for: .../Weapon_Sword_Biggoron_Color.fmab -> Weapon_Sword_Biggoron."""
    name = fmab.rsplit("/", 1)[-1]
    name = name[:-len(".fmab")] if name.endswith(".fmab") else name
    return name[:-len("_Color")] if name.endswith("_Color") else name


def sword_pack(members, item, param, actor, info_path, projects, made, sheath, skin_id):
    """(members, ActorParam bytes, ModelInfo bytes or None, WeaponParam bytes or None) of a sword of a model. 'actor':
    the copy's name, or the item's own for the wearer's self file. 'projects' {fmdb: the project its model is in}: the
    item's whole ModelInfo with those moved (none: the item's own kept). 'made': the fmdbs the model brings (their colour
    clips go). 'sheath': the sheath actor it names, or None."""
    from . import look_items
    ap_path = look_items.actor_param_path(item)
    doc = byml.loads(members[ap_path])
    comps = doc.setdefault("Components", {})
    out = {k: v for k, v in members.items() if k != ap_path}
    info = weapon = None
    if projects:
        _, project_, _ = look_items.model_info(members, item)
        new = look_items.copy_model_info(members, item, actor, project_)   # (the whole info, its $parents merged)
        new["ModelProjectName"] = projects.get(new["FmdbName"], project_)
        if isinstance(new.get("SubModels"), list):
            new["SubModels"] = [dict(m, ModelProjectName=projects[m["FmdbName"]])
                                if isinstance(m, dict) and m.get("ModelProjectName") == project_
                                and m.get("FmdbName") in projects else m for m in new["SubModels"]]
        info = byml.dumps(drop_variations(new, made))
        comps["ModelInfoRef"] = "?" + info_path
        out[info_path] = info
    if sheath is not None:
        wp = byml.loads(members[param])
        wp["SheathName"] = f"Work/Actor/{sheath}.engine__actor__ActorParam.gyml"
        weapon = byml.dumps(wp)
        comps["WeaponRef"] = "?" + weapon_info_path(skin_id, item)
        out[weapon_info_path(skin_id, item)] = weapon
    ap = byml.dumps(doc)
    out[look_items.actor_param_path(actor)] = ap
    return out, ap, info, weapon


def shield_pack(members, item, info_path, tag):
    """(members, ActorParam bytes, ModelInfo bytes) of the wearer's self file of a model's shield: the game's item under
    its own name, its ModelInfo (under a path of its own, as the other copies carry the game's) naming the model's
    FmdbName in the game's project."""
    from . import look_items
    ap_path = look_items.actor_param_path(item)
    doc = byml.loads(members[ap_path])
    doc.setdefault("Components", {})["ModelInfoRef"] = "?" + info_path
    ap, info = byml.dumps(doc), byml.dumps(look_items.copy_model_info_in_project(members, item, tag))
    return dict(members, **{ap_path: ap, info_path: info}), ap, info


def scan(mod_dir):
    """K1/K2 on the whole folder, before anything is read: [(path from the folder, size)]. ModelError for a link,
    a code file or folder, more than MAX_FILES files or MAX_TOTAL bytes."""
    out = []
    total = 0
    for root, dirs, names in os.walk(mod_dir):
        for d in list(dirs):
            p = os.path.join(root, d)
            if os.path.islink(p):
                raise ModelError(f"{os.path.relpath(p, mod_dir)} is a link: a model folder is plain files")
            if d.lower() in CODE_DIRS:
                raise ModelError(f"it has a {d} folder: code and cheat mods can't be models")
        dirs.sort()
        for n in sorted(names):
            p = os.path.join(root, n)
            rel = os.path.relpath(p, mod_dir).replace(os.sep, "/")
            if os.path.islink(p):
                raise ModelError(f"{rel} is a link: a model folder is plain files")
            if n.lower().endswith(CODE_EXTS):
                raise ModelError(f"{rel} is code or a script: a model folder holds only game data")
            size = os.path.getsize(p)
            total += size
            out.append((rel, size))
            if len(out) > MAX_FILES:
                raise ModelError(f"more than {MAX_FILES} files")
            if total > MAX_TOTAL:
                raise ModelError(f"more than {MAX_TOTAL // 1000000} MB")
    return out


def model_only_romfs(mod_dir):
    """The romfs folder of a model-only form (<folder>/romfs or the folder itself: no Pack/Actor, a player model of
    the game's name), else None."""
    for cand in (os.path.join(mod_dir, "romfs"), mod_dir):
        if os.path.isdir(os.path.join(cand, "Pack", "Actor")):
            return None
        if any(os.path.isfile(os.path.join(cand, *player_model(v).split("/"))) for v in ("Child", "Adult")):
            return cand
    return None


def check_layout(mod_dir, romfs, files, weapons=None):
    """K1 for the model-only form: only romfs/Model/Player_<Age>.Player_<Age>.bfres.zs, romfs/Tex/*.bntx.zs, and at
    the folder's top coop-model.json and notes (.md/.txt). 'files': scan()'s list; 'weapons': weapon_table() when the
    folder has a weapon's file. Returns the lines of the files left out alone (weapon_file)."""
    top = os.path.relpath(romfs, mod_dir).replace(os.sep, "/")
    head = "" if top == "." else top + "/"
    models = {player_model(v) for v in ("Child", "Adult")}

    def top_doc(name):
        return "/" not in name and (name == META_FILE or name.lower().endswith(TOP_DOCS))
    bad = []
    notes = []
    for rel, _ in files:
        if head and not rel.startswith(head):
            if not top_doc(rel):
                bad.append(rel)
            continue
        r = rel[len(head):]
        if r in models or armor_item(r) or (r.startswith("Tex/") and r.count("/") == 1 and r.endswith(".bntx.zs")):
            continue
        if not head and top_doc(r):
            continue
        note = weapon_file(r, weapons)
        if note is not None:
            if note:
                notes.append(note)
            continue
        bad.append(rel)
    if bad:
        raise ModelError(", ".join(bad[:5]) + (f" and {len(bad) - 5} more" if len(bad) > 5 else "")
                         + ": not a model's file (only romfs/Model/Player_<Age>.Player_<Age>.bfres.zs, a tunic's "
                         "romfs/Model/Armor_<Age>_<name>.Armor_<Age>_<name>.bfres.zs, a sword's, shield's or sheath's "
                         "romfs/Model/Weapon_*.bfres.zs and romfs/Tex/*.bntx.zs)")
    return notes


def romfs_files(romfs, files=None, mod_dir=None):
    """The romfs paths under 'romfs', sorted (scan() refused links already). With scan()'s 'files' of 'mod_dir', from
    that list (no second walk)."""
    if files is not None:
        top = os.path.relpath(romfs, mod_dir).replace(os.sep, "/")
        head = "" if top == "." else top + "/"
        return sorted(rel[len(head):] for rel, _ in files if rel.startswith(head) and (head or "/" in rel))
    out = []
    for root, dirs, names in os.walk(romfs):
        dirs.sort()
        for n in sorted(names):
            out.append(os.path.relpath(os.path.join(root, n), romfs).replace(os.sep, "/"))
    return out


def folder_hash(romfs, files, read):
    """The model's identity on the wire (MOD_DATA coop/skin): sha256 over "coop-model/1\0" and, for each romfs file
    sorted by its lower-case path, its path, a 0 and the sha256 of its bytes. Over the mod's own files only, so it is
    the same on every PC whatever the other installed models or the game build."""
    h = hashlib.sha256(HASH_FORMAT)
    for rel in sorted(files, key=lambda p: (p.lower(), p)):
        h.update(rel.encode("utf-8") + b"\0")
        h.update(hashlib.sha256(read(os.path.join(romfs, *rel.split("/")))).digest())
    return h.hexdigest()


def frame_content_size(raw):
    """A zstd frame's declared unpacked size (its header), None when the frame does not say."""
    try:
        return zs.frame_content_size(raw)
    except ValueError:
        raise ModelError("not a zstd file")


def unpack(rel, raw, dicts, limit):
    """K2/K3: the frame's dictionary is 0 or one of the game's, its declared size at most 'limit', and the unpacked
    bytes exactly that long. The unpacked bytes."""
    try:
        did = zs.frame_dict_id(raw)
    except ValueError as e:
        raise ModelError(f"{rel}: {e}")
    if did != 0 and did not in dicts.by_id:
        raise ModelError(f"{rel}: packed with a dictionary the game does not have ({did})")
    size = frame_content_size(raw)
    if size is None:
        raise ModelError(f"{rel}: its packed header gives no size")
    if size > limit:
        raise ModelError(f"{rel}: {size} bytes unpacked, more than {limit}")
    try:
        data = dicts.decompress(raw)
    except ValueError as e:
        raise ModelError(f"{rel}: {e}")
    if len(data) != size:
        raise ModelError(f"{rel}: unpacks to {len(data)} bytes, not the {size} its header says")
    return data


def _textures(model):
    return {t for m in model.materials for t in m.textures if t}


def check_model(rel, mine, game, variant):
    """K4/K5: 'mine', 'game': bfres.Bfres of the mod's and the game's Player_<variant>."""
    want = f"Player_{variant}"
    if mine.model.name != want:
        raise ModelError(f"{rel}: its model is named {mine.model.name}, not {want}")
    ours, theirs = mine.skeleton(), game.skeleton()
    if [(b.name, b.parent) for b in ours] != [(b.name, b.parent) for b in theirs]:
        diff = next((i for i, (a, b) in enumerate(zip(ours, theirs)) if (a.name, a.parent) != (b.name, b.parent)),
                    min(len(ours), len(theirs)))
        what = ours[diff].name if diff < len(ours) else "(none)"
        raise ModelError(f"{rel}: its skeleton is not Link's (bone {diff}: {what}): the game's animations, sword and "
                         "shield would not fit")
    n = len(ours)
    if any(i >= n for i in mine.model.matrix_bones):
        raise ModelError(f"{rel}: a skin index names a bone it does not have")
    if any(s.skin_count > MAX_SKIN_COUNT for s in mine.model.shapes):
        raise ModelError(f"{rel}: a shape with more than {MAX_SKIN_COUNT} skin indices per vertex")
    if len(mine.model.shapes) != len(game.model.shapes):
        raise ModelError(f"{rel}: {len(mine.model.shapes)} shapes, not the game's {len(game.model.shapes)} (the game "
                         "hides and shows Link's parts by them)")
    if [m.name for m in mine.model.materials] != [m.name for m in game.model.materials]:
        raise ModelError(f"{rel}: its material names are not the game's (the game hides and shows Link's parts by them)")


def round_up(n):
    return (n + ROUND - 1) // ROUND * ROUND


def check_model_only(romfs, files, dicts, read, game_read, game_has, game_table, ours=(), name_taken=None):
    """K3-K8 and K10 for a model-only folder (after check_layout). 'files': its romfs paths; 'game_read(path)' the
    game's raw file, 'game_has(path)', 'game_table.get(path without .zs)'; 'ours': paths other models of this build
    wrote (in the pack now, not the game's: K9 decides those); 'name_taken(path)': the game or the pack has that file
    (default: game_has). A name is never looked up in the size table for this: its rows are crc32s, and a new name can
    have the crc32 of another file (fix-models-size-table-clash-0144). Returns ({variant: mod model path},
    {mod tex path: size entry}, {variant: size entry of the model}). ModelError on any refusal."""
    name_taken = name_taken or game_has
    models = {v: player_model(v) for v in ("Child", "Adult") if player_model(v) in files}
    if not models:
        raise ModelError("no romfs/Model/Player_Adult.Player_Adult.bfres.zs or Player_Child")
    texes = [f for f in files if f.startswith("Tex/")]
    # K6: nothing the game has (it would change every player's look), the drop-in player models aside (renamed).
    shadow = [f for f in texes if f not in ours and name_taken(f)]
    if shadow:
        raise ModelError(", ".join(shadow[:5]) + (f" and {len(shadow) - 5} more" if len(shadow) > 5 else "")
                         + ": the game has a texture of that name (it would change every player's look); a model's "
                         "textures need names of their own")
    tex_names = set()
    tex_sizes = {}
    for f in texes:
        data = unpack(f, read(os.path.join(romfs, *f.split("/"))), dicts, MAX_TEX_RAW)
        if data[:4] != b"BNTX":   # K8
            raise ModelError(f"{f}: not a texture (BNTX)")
        tex_names.add(f[len("Tex/"):-len(".bntx.zs")])
        tex_sizes[f] = len(data) + TEX_MARGIN
    model_sizes = {}
    for v, rel in models.items():
        data = unpack(rel, read(os.path.join(romfs, *rel.split("/"))), dicts, MAX_MODEL_RAW)
        try:
            mine = bfres.Bfres(data)   # K4 (bounds-checked reads)
        except (ValueError, struct.error, IndexError) as e:
            raise ModelError(f"{rel}: not a model the game reads ({e})")
        entry = game_table.get(rel[:-3])
        if not game_has(rel) or entry is None:
            raise ModelError(f"{rel}: the game has no such model (or no size for it) to measure it by")
        game_data = dicts.decompress(game_read(rel))
        try:
            game = bfres.Bfres(game_data)
            check_model(rel, mine, game, v)   # K5
        except (ValueError, struct.error, IndexError) as e:
            if isinstance(e, ModelError):
                raise
            raise ModelError(f"{rel}: not a model the game reads ({e})")
        # K7: every texture its materials name is the mod's, the game's, or one the game's own Player names too.
        known = _textures(game.model)
        missing = sorted(t for t in _textures(mine.model)
                         if t not in tex_names and t not in known and not name_taken(f"Tex/{t}.bntx.zs"))
        if missing:
            raise ModelError(f"{rel}: {len(missing)} textures are in neither the model nor the game ("
                             + ", ".join(missing[:5]) + (" ..." if len(missing) > 5 else "")
                             + "): another mod's or co-op's own colour copies? a model ships every texture it names")
        # K10: the game's entry grown by what the model grew, rounded up (never raw + a margin: a model's entry is
        # ~320 KB over its raw size).
        model_sizes[v] = round_up(entry + max(0, len(data) - len(game_data)))
    return models, tex_sizes, model_sizes


def check_armors(romfs, files, dicts, read, game_read, game_has, game_table, name_taken=None):
    """Phase 3 (r2.3): K3-K5, K7 and K10 for the tunics of a model-only folder (ARMOR_RE), after check_model_only (K1,
    K6 and K8 checked its textures). A tunic binds to Link's bones by name (the game's tunic does), so each bone is the
    game tunic's or Link's; its textures are the mod's or the game's. Returns {item: (mod path, size entry)}; ModelError
    on any refusal (the whole model is refused, as for its body: one folder, one hash)."""
    name_taken = name_taken or game_has
    tex_names = {f[len("Tex/"):-len(".bntx.zs")] for f in files if f.startswith("Tex/") and f.endswith(".bntx.zs")}
    out = {}
    players = {}
    for rel in files:
        item = armor_item(rel)
        if item is None:
            continue
        entry = game_table.get(rel[:-3])
        if not game_has(rel) or entry is None:
            raise ModelError(f"{rel}: the game has no such tunic model (or no size for it) to measure it by")
        data = unpack(rel, read(os.path.join(romfs, *rel.split("/"))), dicts, MAX_MODEL_RAW)
        v = armor_variant(item)
        try:
            mine = bfres.Bfres(data)   # K4
            game_data = dicts.decompress(game_read(rel))
            game = bfres.Bfres(game_data)
            if v not in players:
                players[v] = bfres.Bfres(dicts.decompress(game_read(player_model(v)))).skeleton()
        except (ValueError, struct.error, IndexError, KeyError, OSError) as e:
            raise ModelError(f"{rel}: not a model the game reads ({e})")
        if mine.model.name != item:
            raise ModelError(f"{rel}: its model is named {mine.model.name}, not {item}")
        # K5: every bone one the game's tunic or Link has (it follows Link's bones by name), its skin table and weights
        known = {b.name for b in game.skeleton()} | {b.name for b in players[v]}
        ours = mine.skeleton()
        stray = [b.name for b in ours if b.name not in known]
        if stray:
            raise ModelError(f"{rel}: bone {stray[0]} is neither the game's tunic's nor Link's: it would not follow Link")
        if any(i >= len(ours) for i in mine.model.matrix_bones):
            raise ModelError(f"{rel}: a skin index names a bone it does not have")
        if any(s.skin_count > MAX_SKIN_COUNT for s in mine.model.shapes):
            raise ModelError(f"{rel}: a shape with more than {MAX_SKIN_COUNT} skin indices per vertex")
        # K7: the mod's textures, the game's, or one the game's own tunic names (not the game's own names it would
        # change for everyone: K6 refused those already)
        theirs = _textures(game.model)
        missing = sorted(t for t in _textures(mine.model)
                         if t not in tex_names and t not in theirs and not name_taken(f"Tex/{t}.bntx.zs"))
        if missing:
            raise ModelError(f"{rel}: {len(missing)} textures are in neither the model nor the game ("
                             + ", ".join(missing[:5]) + (" ..." if len(missing) > 5 else "")
                             + "): a tunic ships every texture it names, under names of its own")
        out[item] = (rel, round_up(entry + max(0, len(data) - len(game_data))))   # K10
    return out


def gear_self_pack(game_members, item, skin_id, fmdb):
    """(pack bytes, ActorParam bytes, ModelInfo bytes) of your own Link's tunic in the model: the game's item pack, its
    ActorParam naming a ModelInfo of the skin's own (gear_info_path) with the game's FmdbName and the project
    CoopSkin_<id>_<item>. Put over Pack/Actor/<item>.pack.zs for the wearer only (the kit), as the body's self pack."""
    from .build import actor_param_path
    from . import sarc
    ap = actor_param_path(item)
    if ap not in game_members:
        raise ModelError(f"the game's {item} pack has no {ap}")
    doc = byml.loads(game_members[ap])
    doc.setdefault("Components", {})["ModelInfoRef"] = "?" + gear_info_path(skin_id, item)
    info = byml.dumps({"FmdbName": fmdb, "ModelProjectName": gear_project(skin_id, item)})
    out = dict(game_members)
    out[ap] = byml.dumps(doc)
    out[gear_info_path(skin_id, item)] = info
    return sarc.write(out), out[ap], info


def pouch_actor(variant):
    """The pause menu's own Link of that age (and Character Select's page's): an actor of its own beside
    Player_<Age>, whose pack names the player's model by itself (RSDB ActorInfo's PouchPlayer rows)."""
    return f"PouchPlayer_{variant}"


def pouch_self_pack(pouch_members, player_members, variant):
    """(pack bytes, {member path: bytes} of what changed) of the pause menu's Link in the model: the game's
    PouchPlayer_<variant> pack, its ActorParam naming the ModelInfo the worn model's own Player pack names
    (player_members), that member put in as it is. Its idle clips, cloth and gear stay the game's: only for a model
    with Link's skeleton. Put over Pack/Actor/PouchPlayer_<Age> for the wearer only (the kit), as the body's."""
    from .build import actor_param_path, flatten_actor_param, ref_to_member
    from . import sarc
    ref = flatten_actor_param(player_members, f"Player_{variant}").get("ModelInfoRef")
    info = ref_to_member(ref)
    if info not in player_members:
        raise ModelError(f"the model's Player_{variant} pack names no ModelInfo")
    ap = actor_param_path(pouch_actor(variant))
    if ap not in pouch_members:
        raise ModelError(f"the game's {pouch_actor(variant)} pack has no {ap}")
    doc = byml.loads(pouch_members[ap])
    doc.setdefault("Components", {})["ModelInfoRef"] = ref
    changed = {ap: byml.dumps(doc), info: player_members[info]}
    return sarc.write(dict(pouch_members, **changed)), changed


def read_meta(mod_dir):
    """coop-model.json ({"id", "name", "version"}), {} when none or unreadable (never refused for it)."""
    try:
        with open(os.path.join(mod_dir, META_FILE), encoding="utf-8") as f:
            doc = json.load(f)
        return doc if isinstance(doc, dict) else {}
    except (OSError, ValueError):
        return {}


def synth_members(game_members, variant, skin_id):
    """The model-only form's player pack: the game's Player_<variant> pack, its ActorParam naming a ModelInfo of the
    skin's own (model_info_path) with the game's FmdbName and the project CoopSkin_<id>_<variant>, as a pack-form mod
    names its own. The game's own ModelInfo member is left byte for byte (no other actor sees a change)."""
    from .build import actor_param_path, flatten_actor_param, ref_to_member
    player = f"Player_{variant}"
    comps = flatten_actor_param(game_members, player)
    src = ref_to_member(comps.get("ModelInfoRef"))
    if src not in game_members:
        raise ModelError(f"the game's {player} pack names no ModelInfo")
    info = byml.loads(game_members[src])
    if not isinstance(info, dict):
        raise ModelError(f"the game's {player} ModelInfo is not read")
    info = {k: v for k, v in info.items() if k != "$parent"}
    info["FmdbName"] = player   # (the file is Model/<project>.Player_<Age>.bfres: the mod's model, the game's name)
    info["ModelProjectName"] = project(skin_id, variant)
    ap = actor_param_path(player)
    if ap not in game_members:
        raise ModelError(f"the game's {player} pack has no {ap}")
    doc = byml.loads(game_members[ap])
    doc.setdefault("Components", {})["ModelInfoRef"] = "?" + model_info_path(skin_id, variant)
    out = dict(game_members)
    out[ap] = byml.dumps(doc)
    out[model_info_path(skin_id, variant)] = byml.dumps(info)
    return out
