"""The swap menu's enemy pictures (row 342 P-ICONS, forms-design-342 section 4): one icon per form kind, rendered at pack
time from the player's own romfs, the game's own model, pose and textures. Nothing from the game is in this file.

The game ships no 2D enemy pictures (UI/Tex/Icon: 129 icons, none an enemy). Its enemy compendium shows every enemy
it knows as a posed 3D model: the actor `Pack/Actor/<enemy>_Dictionary.pack.zs`. From that pack:

- `GameParameter/EnemyDictionaryParam/<enemy>_Dictionary....bgyml`: `CameraResetLatOfs` (Stalchild 10.0) and
  `CameraResetFrontLngOfs` (0.0), the compendium camera's height and side angle from the enemy's front, in degrees;
  `CharacterBoundingRadius`, `CharacterBoundingSphereOfs`, `EventCameraAnimeName` (kept in the icon's record only);
- `Component/ModelInfo/<enemy>_Dictionary...`: `ModelVariationAnims[0].Fmab`, the pose
  (".../Enemy_Stalchild_EnemyDictionary.fskb": the skeletal animation of that name in Model/EnemyDictionary.anim.bfres),
  and through its `$parent` `Component/ModelInfo/<enemy>...` the model: `ModelProjectName` + `FmdbName` ->
  Model/<project>.<fmdb>.bfres.zs;
- each shape's material names its textures; the colour one is what its sampler `_a0` samples (Tex/<name>.bntx.zs;
  Enemy_IronKnuckle_Silver Mt_Armor: _a0 Mt_Armor_Enemy_IronKnuckle_Silver_Alb.0);
- the colour variant: the `.fmab` of `ModelVariationAnims` (a material animation, "Work/Model/Enemy/<file>/output/
  <name>.fmab" -> <name> in Model/<file>.anim.bfres, as the pose's EnemyDictionary -> Model/EnemyDictionary.anim.bfres)
  at the entry's `Frame` (none: 0): its texture patterns swap the colour textures (Enemy_IronKnuckle_Black:
  Enemy_IronKnuckle_Silver_Color at Frame 2.0 -> Mt_Armor _a0 ..._Alb.2; _White Frame 1.0 -> .1; _Silver none -> .0;
  Enemy_Wolfos_White: Enemy_Wolfos_Color at Frame 1.0 -> Mt_Body _a0 Mt_Body_Enemy_Wolfos_White_Alb);
- each material's render state (bfres.RENDER_STATES): opaque drawn whole, mask cut out where the colour's alpha is under
  half, translucent blended over what is behind it by its blend factors without hiding it (Enemy_TorchSlug's shell is
  Mt_Body, opaque: its colour's alpha is not a cut-out; its crack and eye glass are translucent).

The model is posed (bfres.Bfres.skeleton + bfres.skeletal_anims), skinned, drawn with its colour textures from the
compendium camera's angles and fitted to the picture, then written as the game's item icons are (UI/Tex/Icon/*.bntx:
one 341 x 341 ASTC 4x4 sRGB texture, one mip): a game icon is the template, its pixels and name replaced. The icon of
a form is UI/Tex/Icon/<form actor>.bntx.zs, its texture named <form actor> (enemy_forms.KINDS: CoopForm_Stalchild).

Needs numpy, texture2ddecoder and astc_encoder (the kit's Python has them: tools/release/kit/scripts/kit-paths.ps1,
the Character Select tool's line); without them, or when an enemy has no compendium actor, that kind has no icon and
its menu slot shows its name only (section 4: "Missing render = the slot shows its name only").
"""
import math
import os
import struct

from . import bfres, byml, sarc, texture, tunic

ICON_DIR = "UI/Tex/Icon"
ICON_SIZE = 341                        # every UI/Tex/Icon/*.bntx (dump romfs: 129 of 129, format 0x2d06, 1 mip)
ICON_FORMAT = 0x2D06                   # ASTC 4x4, sRGB
# The game icon whose texture name is the longest (39 characters): its string section holds any form actor's name.
TEMPLATE_ICON = "Land_Gerudo_HorsebackArcheryTarget_A_01"
MARGIN = 0.08                          # of the picture, kept clear around the model
SUPERSAMPLE = 2
POSES = "Model/EnemyDictionary.anim.bfres.zs"

# BNTX texture formats (high byte) read here: the block size of each (BC1/BC3/BC7 4x4; ASTC by its footprint). The
# enemy colour textures of the dump romfs use exactly these (scan of Tex/*Enemy*_Alb.bntx: 0x1a 85, 0x1c 3, 0x20 19,
# 0x2e..0x3a 196).
_BLOCKS = {0x1A: ("bc1", 4, 4, 8), 0x1C: ("bc3", 4, 4, 16), 0x20: ("bc7", 4, 4, 16),
           0x2D: ("astc", 4, 4, 16), 0x2E: ("astc", 5, 4, 16), 0x2F: ("astc", 5, 5, 16), 0x30: ("astc", 6, 5, 16),
           0x31: ("astc", 6, 6, 16), 0x32: ("astc", 8, 5, 16), 0x33: ("astc", 8, 6, 16), 0x34: ("astc", 8, 8, 16),
           0x35: ("astc", 10, 5, 16), 0x36: ("astc", 10, 6, 16), 0x37: ("astc", 10, 8, 16),
           0x38: ("astc", 10, 10, 16), 0x39: ("astc", 12, 10, 16), 0x3A: ("astc", 12, 12, 16)}


class IconError(ValueError):
    pass


def have_tools():
    """'' when numpy, texture2ddecoder and astc_encoder can be imported, else what is missing."""
    missing = []   # (each by its own name, not a loop over strings: parts.code_key reads a constant import)
    try:
        __import__("numpy")
    except ImportError:
        missing.append("numpy")
    try:
        __import__("texture2ddecoder")
    except ImportError:
        missing.append("texture2ddecoder")
    try:
        __import__("astc_encoder")
    except ImportError:
        missing.append("astc_encoder")
    return ", ".join(missing)


# ---- the compendium actor ----

class Entry:
    """What the compendium keeps of one enemy."""

    def __init__(self, enemy, model_path, pose, lat, lng, radius, sphere_ofs, camera_anim, colour=None):
        self.enemy = enemy
        self.colour = colour            # (romfs path, material animation, frame) of the colour variant, or None
        self.model_path = model_path    # romfs path of the model file
        self.pose = pose                # the skeletal animation's name, '' for none
        self.lat = lat                  # degrees above the front
        self.lng = lng                  # degrees around from the front
        self.radius = radius
        self.sphere_ofs = sphere_ofs
        self.camera_anim = camera_anim


def _ref_stem(ref):
    return ref.split("/")[-1].split(".")[0] if ref else ""


def _anim_file(ref):
    """The romfs file of an animation reference ("Work/Model/Enemy/Enemy_Wolfos/output/Enemy_Wolfos_Color.fmab" ->
    Model/Enemy_Wolfos.anim.bfres.zs), '' when the reference has no "<file>/output/" part."""
    parts = ref.split("/")
    return f"Model/{parts[-3]}.anim.bfres.zs" if len(parts) >= 3 and parts[-2] == "output" else ""


def _follow(members, ref, what):
    """The member a component reference ("?Component/ModelInfo/X.engine__component__ModelInfo.bgyml") names, read; its
    `$parent` chain merged under it (the child's keys win)."""
    if not ref:
        raise IconError(f"no {what}")
    path = ref.lstrip("?")
    doc = byml.loads(members[path]) if path in members else None
    if doc is None:
        raise IconError(f"{what} {path} is not in the pack")
    seen = {path}
    out = dict(doc)
    parent = doc.get("$parent", "")
    while parent:
        stem = parent.split("/", 1)[1] if parent.startswith("Work/") else parent
        p = stem.rsplit(".", 1)[0] + ".bgyml"
        if p in seen or p not in members:
            break   # (a parent left out of the pack adds nothing the child lacks: its keys stay unset)
        seen.add(p)
        up = byml.loads(members[p])
        out = {**up, **out}
        parent = up.get("$parent", "")
    out.pop("$parent", None)
    return out


def compendium_entry(enemy, members):
    """The Entry of `enemy` (Enemy_Stalchild) from its compendium pack's members ({path: bytes}), followed the way the
    actor names its parts: Actor/<enemy>_Dictionary ActorParam -> Components.ModelInfoRef and .GameParameterTableRef
    -> that table's Components.EnemyDictionaryParam. IconError when the pack does not say what is needed."""
    dic = enemy + "_Dictionary"
    actor = _follow(members, f"Actor/{dic}.engine__actor__ActorParam.bgyml", "ActorParam")
    comps = actor.get("Components") or {}
    info = _follow(members, comps.get("ModelInfoRef", ""), "ModelInfo")
    table = _follow(members, comps.get("GameParameterTableRef", ""), "GameParameterTable")
    param = _follow(members, (table.get("Components") or {}).get("EnemyDictionaryParam", ""), "EnemyDictionaryParam")
    if "FmdbName" not in info or "ModelProjectName" not in info:
        raise IconError(f"{dic}: its ModelInfo names no model")
    # The pose: the skeletal one (.fskb) of the variation animations; the colour: the material one (.fmab) at its
    # Frame.
    anims = [a for a in info.get("ModelVariationAnims") or [] if isinstance(a, dict)]
    pose = next((_ref_stem(a.get("Fmab", "")) for a in anims if str(a.get("Fmab", "")).endswith(".fskb")), "")
    colour = next(((_anim_file(str(a["Fmab"])), _ref_stem(str(a["Fmab"])), float(a.get("Frame", 0.0)))
                   for a in anims if str(a.get("Fmab", "")).endswith(".fmab")), None)
    if colour and not colour[0]:
        raise IconError(f"{dic}: colour animation {colour[1]} names no file")
    ofs = param.get("CharacterBoundingSphereOfs") or {}
    return Entry(enemy, f"Model/{info['ModelProjectName']}.{info['FmdbName']}.bfres.zs", pose,
                 float(param.get("CameraResetLatOfs", 0.0)), float(param.get("CameraResetFrontLngOfs", 0.0)),
                 float(param.get("CharacterBoundingRadius", 0.0)),
                 tuple(float(ofs.get(k, 0.0)) for k in "XYZ"), str(param.get("EventCameraAnimeName", "")), colour)


# ---- posing and skinning ----

def _rotation(rot, euler):
    np = __import__("numpy")
    if euler:
        x, y, z = rot[0], rot[1], rot[2]
        cx, sx, cy, sy, cz, sz = math.cos(x), math.sin(x), math.cos(y), math.sin(y), math.cos(z), math.sin(z)
        rx = np.array([[1, 0, 0], [0, cx, -sx], [0, sx, cx]])
        ry = np.array([[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]])
        rz = np.array([[cz, -sz, 0], [sz, cz, 0], [0, 0, 1]])
        return rz @ ry @ rx
    qx, qy, qz, qw = rot
    n = math.sqrt(qx * qx + qy * qy + qz * qz + qw * qw) or 1.0
    qx, qy, qz, qw = qx / n, qy / n, qz / n, qw / n
    return np.array([[1 - 2 * (qy * qy + qz * qz), 2 * (qx * qy - qz * qw), 2 * (qx * qz + qy * qw)],
                     [2 * (qx * qy + qz * qw), 1 - 2 * (qx * qx + qz * qz), 2 * (qy * qz - qx * qw)],
                     [2 * (qx * qz - qy * qw), 2 * (qy * qz + qx * qw), 1 - 2 * (qx * qx + qy * qy)]])


def world_matrices(bones, pose=None):
    """Each bone's 4x4 model-space matrix: parent x translate x rotate x scale, from the rest pose or, for the bones
    `pose` names ({bone: (scale, rotation, translation)}, None = the rest value), the pose."""
    np = __import__("numpy")
    out = []
    for b in bones:
        s, r, t = b.scale, b.rotation, b.translation
        if pose and b.name in pose:
            ps, pr, pt = pose[b.name]
            s, r, t = ps or s, pr or r, pt or t
        m = np.eye(4)
        m[:3, :3] = _rotation(r, b.euler) * np.array(s)[None, :]
        m[:3, 3] = t
        out.append(out[b.parent] @ m if b.parent >= 0 else m)
    return out


def posed_shape(model, shape, rest, posed):
    """(positions N x 3, normals N x 3) of a shape in the posed model's space. A shape with no skin index follows its
    bone; one skin index: the vertex is kept in that bone's space; more: weighted, each against the bone's rest."""
    np = __import__("numpy")
    p = np.array(model.attribute(shape, "_p0"), dtype=float)[:, :3]
    nrm = model.attribute(shape, "_n0")
    n = np.array(nrm, dtype=float)[:, :3] if nrm is not None else np.zeros_like(p)
    table = model.model.matrix_bones
    if shape.skin_count == 0:
        m = posed[shape.bone]
        return p @ m[:3, :3].T + m[:3, 3], n @ m[:3, :3].T
    idx = np.array(model.attribute(shape, "_i0"), dtype=int)[:, :shape.skin_count]
    if shape.skin_count == 1:
        mats = np.array([posed[table[i]] for i in range(len(table))])
        m = mats[idx[:, 0]]
        return (np.einsum("nij,nj->ni", m[:, :3, :3], p) + m[:, :3, 3],
                np.einsum("nij,nj->ni", m[:, :3, :3], n))
    w = np.array(model.attribute(shape, "_w0"), dtype=float)[:, :shape.skin_count]
    sums = w.sum(axis=1, keepdims=True)
    w = np.where(sums > 0, w / np.where(sums > 0, sums, 1), 0)
    skin = np.array([posed[table[i]] @ np.linalg.inv(rest[table[i]]) for i in range(len(table))])
    m = np.einsum("nk,nkij->nij", w, skin[idx])
    return (np.einsum("nij,nj->ni", m[:, :3, :3], p) + m[:, :3, 3],
            np.einsum("nij,nj->ni", m[:, :3, :3], n))


# ---- textures ----

def decode_texture(bntx_bytes):
    """(width, height, RGBA uint8 array H x W x 4) of a one-texture .bntx's first mip."""
    np = __import__("numpy")
    t2d = __import__("texture2ddecoder")
    tex = next(iter(texture.read_bntx(bntx_bytes).values()))
    kind = _BLOCKS.get(tex.format >> 8)
    if kind is None:
        raise IconError(f"{tex.name}: texture format {tex.format:#x} is not read")
    codec, bw, bh, bpb = kind
    wb, hb = (tex.width + bw - 1) // bw, (tex.height + bh - 1) // bh
    lin = texture.deswizzle(tex.data, wb * bpb, hb, tex.block_height_log2)
    if codec == "astc":
        bgra = t2d.decode_astc(lin, tex.width, tex.height, bw, bh)
    else:
        bgra = getattr(t2d, "decode_" + codec)(lin, tex.width, tex.height)
    a = np.frombuffer(bgra, dtype=np.uint8).reshape(tex.height, tex.width, 4)[:, :, [2, 1, 0, 3]]
    chans = []
    for c in tex.channels:  # the texture's own channel swizzle: 0 zero, 1 one, 2-5 r g b a
        chans.append(np.zeros(a.shape[:2], np.uint8) if c == 0 else a[:, :, c - 2] if 2 <= c <= 5
                     else np.full(a.shape[:2], 255, np.uint8))
    return tex.width, tex.height, np.stack(chans, axis=2)


COLOUR_SAMPLER = "_a0"   # the colour (albedo) sampler of every enemy material (bfres module notes: _a0 ..._Alb)


def colour_texture(material, variant=None):
    """The material's colour texture name ('' for none): what its _a0 samples, or the colour variant's texture for it
    (`variant`: MaterialAnim.textures_at's {material: {sampler: texture}})."""
    return ((variant or {}).get(material.name) or {}).get(COLOUR_SAMPLER) or material.texture_of(COLOUR_SAMPLER)


TINT_SAMPLER = "_a1"
TINT_MARK = "HairColor"
TINT_UV = "_u1"


def tint_texture(material, variant=None):
    """The hair colour map a material's _a1 samples ( for none), the colour variant's when it names one. Only a
    texture the game names a hair colour (TINT_MARK): every other _a1 of the form kinds is another layer, not a colour
    over _a0 (dump romfs: Enemy_Moblin Mt_Fur Mt_Fur_Enemy_Moblin_2_Alb, Enemy_Gibdo Mt_Eye_Inner its sclera, Enemy_Freezard
    Mt_Body_Inside_Enemy_Freezard_Alb, Enemy_MiddleBoss_BigOcto Mt_Softcheek Mt_Body_Enemy_Octorok_2_Alb). The one hair
    colour, Enemy_Wolfos Mt_Hair: _a0 Mt_Hair_Enemy_Wolfos_Alb is the strand pattern, near white (RGB 203-255, its
    alpha the cut-out), tiled on _u0 (u up to 2.29); _a1 Mt_HairColor_Enemy_Wolfos_Alb is opaque and laid out once on
    _u1 (0-1; 81.5% of the mane's vertices fall on its painted islands, 59% by _u0), so the mane's colour is the
    strand pattern times the hair colour at _u1 (Enemy_Wolfos_Color at Frame 1: the _White pair)."""
    name = ((variant or {}).get(material.name) or {}).get(TINT_SAMPLER) or material.texture_of(TINT_SAMPLER)
    return name if TINT_MARK in name else ""


# ---- drawing ----

def _view(lat, lng):
    """Rotation from model space to the camera's (x right, y up, z towards the camera): the camera on the model's
    front (+Z) turned `lng` degrees around and raised `lat` degrees."""
    np = __import__("numpy")
    a, b = math.radians(-lng), math.radians(lat)
    yaw = np.array([[math.cos(a), 0, math.sin(a)], [0, 1, 0], [-math.sin(a), 0, math.cos(a)]])
    pitch = np.array([[1, 0, 0], [0, math.cos(b), -math.sin(b)], [0, math.sin(b), math.cos(b)]])
    return pitch @ yaw


def _factor(name, a):
    """A blend factor's weight for the source alpha `a` (bfres module notes: the factors the enemy models use)."""
    np = __import__("numpy")
    weights = {"one": np.ones_like(a), "zero": np.zeros_like(a), "src_alpha": a, "one_minus_src_alpha": 1 - a}
    if name not in weights:
        raise IconError(f"blend factor {name} is not drawn")
    return weights[name]


def render(parts, lat, lng, size=ICON_SIZE):
    """RGBA uint8 (size x size x 4) of the parts [(positions, normals, uvs, triangles, texture RGBA or None, render
    state, blend factors)], seen from the compendium camera's angles, fitted with MARGIN; a clear background. Opaque
    and mask parts first (depth written), then translucent ones over them (depth tested, not written)."""
    np = __import__("numpy")
    rot = _view(lat, lng)
    full = size * SUPERSAMPLE
    parts = [tuple(x) + (("mask", ()) if len(x) == 5 else ()) + ((None,) if len(x) < 8 else ()) for x in parts]
    parts = [x for x in parts if x[5] != "translucent"] + [x for x in parts if x[5] == "translucent"]
    views = [(p @ rot.T, n @ rot.T) for p, n, *_rest in parts]
    allp = np.concatenate([v[0] for v in views]) if views else np.zeros((0, 3))
    if not len(allp):
        raise IconError("nothing to draw")
    lo, hi = allp[:, :2].min(axis=0), allp[:, :2].max(axis=0)
    span = float(max(hi - lo)) or 1.0
    scale = full * (1 - 2 * MARGIN) / span
    centre = (lo + hi) / 2
    colour = np.zeros((full, full, 4), dtype=float)
    depth = np.full((full, full), -np.inf)
    light = np.array([-0.35, 0.55, 0.75])
    light /= np.linalg.norm(light)
    for (vp, vn), (_p, _n, uv, tris, tex, state, blend, tint) in zip(views, parts):
        sx = (vp[:, 0] - centre[0]) * scale + full / 2
        sy = full / 2 - (vp[:, 1] - centre[1]) * scale
        shade = 0.55 + 0.45 * np.clip(vn @ light / np.maximum(np.linalg.norm(vn, axis=1), 1e-9), 0, 1)
        for i0, i1, i2 in tris:
            xs, ys = sx[[i0, i1, i2]], sy[[i0, i1, i2]]
            x0, x1 = max(int(xs.min()), 0), min(int(xs.max()) + 1, full - 1)
            y0, y1 = max(int(ys.min()), 0), min(int(ys.max()) + 1, full - 1)
            if x0 > x1 or y0 > y1:
                continue
            d = (xs[1] - xs[0]) * (ys[2] - ys[0]) - (xs[2] - xs[0]) * (ys[1] - ys[0])
            if abs(d) < 1e-12:
                continue
            gx, gy = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
            w1 = ((gx - xs[0]) * (ys[2] - ys[0]) - (xs[2] - xs[0]) * (gy - ys[0])) / d
            w2 = ((xs[1] - xs[0]) * (gy - ys[0]) - (gx - xs[0]) * (ys[1] - ys[0])) / d
            w0 = 1 - w1 - w2
            inside = (w0 >= 0) & (w1 >= 0) & (w2 >= 0)
            if not inside.any():
                continue
            z = w0 * vp[i0, 2] + w1 * vp[i1, 2] + w2 * vp[i2, 2]
            region = depth[y0:y1 + 1, x0:x1 + 1]
            front = inside & (z > region)
            if not front.any():
                continue
            if tex is not None and uv is not None:
                th, tw = tex.shape[:2]
                u = w0 * uv[i0, 0] + w1 * uv[i1, 0] + w2 * uv[i2, 0]
                v = w0 * uv[i0, 1] + w1 * uv[i1, 1] + w2 * uv[i2, 1]
                tx = (np.floor((u % 1.0) * tw).astype(int)) % tw
                ty = (np.floor((v % 1.0) * th).astype(int)) % th
                texel = tex[ty, tx].astype(float)
                if tint is not None:   # (tint texture, its uvs): the colour times the tint there (tint_texture)
                    ttex, tuv = tint
                    th, tw = ttex.shape[:2]
                    u = w0 * tuv[i0, 0] + w1 * tuv[i1, 0] + w2 * tuv[i2, 0]
                    v = w0 * tuv[i0, 1] + w1 * tuv[i1, 1] + w2 * tuv[i2, 1]
                    tx = (np.floor((u % 1.0) * tw).astype(int)) % tw
                    ty = (np.floor((v % 1.0) * th).astype(int)) % th
                    texel[..., :3] *= ttex[ty, tx, :3] / 255.0
            else:
                texel = np.full(gx.shape + (4,), 200.0)
                texel[..., 3] = 255.0
            if state == "mask":
                front &= texel[..., 3] >= 128   # cut-out parts: fur cards, hair, plants
            if not front.any():
                continue
            s = w0 * shade[i0] + w1 * shade[i1] + w2 * shade[i2]
            cregion = colour[y0:y1 + 1, x0:x1 + 1]
            if state == "translucent":
                a = texel[front, 3] / 255.0
                src, dst = blend if len(blend) == 2 else ("src_alpha", "one_minus_src_alpha")
                fs, fd = _factor(src, a)[:, None], _factor(dst, a)[:, None]
                cregion[front, :3] = np.minimum(texel[front, :3] * s[front, None] * fs + cregion[front, :3] * fd, 255)
                if dst != "one":   # an added light (one one) colours what is there, it covers nothing
                    cregion[front, 3] = 255.0 * a + cregion[front, 3] * (1 - a)
                continue
            region[front] = z[front]
            cregion[front, :3] = texel[front, :3] * s[front, None]
            cregion[front, 3] = 255.0
    out = colour.reshape(size, SUPERSAMPLE, size, SUPERSAMPLE, 4)
    a = out[..., 3].mean(axis=(1, 3))
    rgb = (out[..., :3] * out[..., 3:4]).sum(axis=(1, 3)) / np.maximum(out[..., 3].sum(axis=(1, 3)), 1e-9)[..., None]
    return np.clip(np.dstack([rgb, a]), 0, 255).astype(np.uint8)


class Look:
    """How one material of a pick icon is drawn other than by its _a0 and render state (pick_icons.PICKS: the heart
    container, whose colours are not in _a0 textures; model_parts `looks`). The forms' pictures use none, so they are
    drawn as before. Every field is off by default:
    - colour_sampler: the colour is what this sampler samples (Mt_Heart_Container_Frame: _e0 ..._Frame_Emc);
    - tint: (r, g, b) factors over the colour (the material's own colour constant, bfres.Bfres.material_colours);
    - glass: drawn see-through, white at this alpha (0-255) over what is behind it (a glass shell the game shades by
      reflection, which this flat renderer cannot);
    - hidden: not drawn (an inner shell that only refraction shows)."""

    def __init__(self, colour_sampler="", tint=None, glass=0, hidden=False):
        self.colour_sampler = colour_sampler
        self.tint = tuple(tint) if tint is not None else None
        self.glass = int(glass)
        self.hidden = bool(hidden)

    def apply(self, part):
        """The model_parts part (positions, normals, uvs, triangles, texture, state, blend, tint) drawn this way."""
        np = __import__("numpy")
        p, n, uv, tris, tex, state, blend, tint = part
        if self.glass or self.tint is not None:
            if uv is None:
                uv = np.zeros((len(p), 2))
            if tex is None:
                tex = np.full((1, 1, 4), 200, np.uint8)   # (render's own colour for a part with no texture)
                tex[..., 3] = 255
        if self.tint is not None:
            t = tex.astype(float)
            t[..., :3] *= np.array(self.tint[:3], dtype=float)
            tex = np.clip(t, 0, 255).astype(np.uint8)
        if self.glass:
            tex = np.full((1, 1, 4), 255, np.uint8)
            tex[..., 3] = max(0, min(self.glass, 255))
            state, blend, tint = "translucent", ("src_alpha", "one_minus_src_alpha"), None
        return p, n, uv, tris, tex, state, blend, tint


def model_parts(model, entry, poses, read_texture, variant=None, looks=None):
    """The parts render() draws for a compendium Entry: every shape of the first level of detail whose bone is
    visible, posed with the entry's pose, coloured with the colour variant (`variant`, see colour_texture) and drawn by
    its material's render state; `read_texture(name)` -> RGBA array or None. `looks` ({material name: Look}, pick
    icons only; None for the forms): how a material is drawn other than by its _a0 and render state."""
    np = __import__("numpy")
    bones = model.skeleton()
    pose = poses.get(entry.pose)
    if entry.pose and pose is None:
        raise IconError(f"{entry.enemy}: pose {entry.pose} is not in {POSES}")
    rest = world_matrices(bones)
    posed = world_matrices(bones, pose.bones if pose else None)
    table = model.model.matrix_bones
    textures = {}
    parts = []
    for shape in model.model.shapes:
        if not bones[shape.bone].visible:
            continue
        if shape.skin_count == 1 and not all(bones[table[i]].visible for i in set(
                int(r[0]) for r in model.attribute(shape, "_i0"))):
            continue
        p, n = posed_shape(model, shape, rest, posed)
        uv0 = model.attribute(shape, "_u0")
        uv = np.array(uv0, dtype=float)[:, :2] if uv0 is not None else None
        material = model.model.materials[shape.material]
        look = (looks or {}).get(material.name)
        if look is not None and look.hidden:
            continue
        name = material.texture_of(look.colour_sampler) if look is not None and look.colour_sampler \
            else colour_texture(material, variant)
        if name and name not in textures:
            textures[name] = read_texture(name)
        tint = None
        tint_name = tint_texture(material, variant)
        uv1 = model.attribute(shape, TINT_UV) if tint_name else None
        if tint_name and uv1 is not None:
            if tint_name not in textures:
                textures[tint_name] = read_texture(tint_name)
            if textures[tint_name] is not None:
                tint = (textures[tint_name], np.array(uv1, dtype=float)[:, :2])
        tris = model.triangles(shape, lods=(0,))
        part = (p, n, uv, tris, textures.get(name), material.render_state or "mask", material.blend, tint)
        parts.append(look.apply(part) if look is not None else part)
    return parts


# ---- the icon file ----

def swizzle(linear, width_bytes, rows, block_height_log2, size):
    """Linear rows to block-linear (texture.deswizzle's other way), `size` bytes long."""
    gobs_tall = 1 << block_height_log2
    gobs_wide = (width_bytes + 63) // 64
    out = bytearray(size)
    for y in range(rows):
        row_base = ((y // (8 * gobs_tall)) * 512 * gobs_tall * gobs_wide + ((y % (8 * gobs_tall)) // 8) * 512)
        o = y * width_bytes
        for x in range(0, width_bytes, 16):
            a = row_base + (x // 64) * 512 * gobs_tall + texture.gob_offset(x, y)
            n = min(16, width_bytes - x)
            if a + n > size:
                raise IconError("the picture does not fit the icon's data")
            out[a:a + n] = linear[o + x:o + x + n]
    return bytes(out)


def encode_astc(rgba):
    """ASTC 4x4 sRGB blocks (linear order) of an RGBA uint8 picture."""
    a = __import__("astc_encoder")
    h, w = rgba.shape[:2]
    ctx = a.ASTCContext(a.ASTCConfig(a.ASTCProfile.LDR_SRGB, 4, 4, 1, 85.0))
    return ctx.compress(a.ASTCImage(a.ASTCType.U8, w, h, 1, rgba.tobytes()), a.ASTCSwizzle.from_str("RGBA"))


def icon_bntx(template, rgba, name):
    """A game icon .bntx (`template`, TEMPLATE_ICON's bytes) with the picture and its texture named `name`."""
    tex = texture.read_bntx(template)
    if len(tex) != 1:
        raise IconError("the template icon has more than one texture")
    t = next(iter(tex.values()))
    if t.format != ICON_FORMAT or (t.width, t.height) != rgba.shape[1::-1]:
        raise IconError(f"the template icon is {t.format:#x} {t.width}x{t.height}, not the icon's")
    blocks = encode_astc(rgba)
    wb, hb = (t.width + 3) // 4, (t.height + 3) // 4
    if len(blocks) != wb * hb * 16:
        raise IconError("the ASTC encoder gave a picture of another size")
    j = template.find(b"BRTD")
    start = template.find(t.data, j)
    if j < 0 or start < 0:
        raise IconError("no texture data in the template icon")
    data = swizzle(blocks, wb * 16, hb, t.block_height_log2, len(t.data))
    out = template[:start] + data + template[start + len(t.data):]
    return _renamed(out, t.name, name)


def _renamed(data, old, new):
    """The one-texture BNTX under another name: its string section written again (same size, nothing after it
    moves) and its dictionary's one test bit set for the new name (tunic._dict_bit: the first set bit from the last
    byte; the dictionary at _DIC: magic, count, root entry (16 bytes), then the entry's u32 test bit at +0x18)."""
    s, e = tunic._str_section(data)
    entry = b"\0\0\0\0" + struct.pack("<H", len(old)) + old.encode() + b"\0"
    at = data.find(entry, s, e)
    if at != s + 20 or data.count(old.encode() + b"\0") != 1:
        raise IconError(f"the icon's string section does not hold '{old}' alone")
    body = data[s:at] + b"\0\0\0\0" + struct.pack("<H", len(new)) + new.encode() + b"\0"
    if len(body) > e - s:
        raise IconError(f"'{new}' does not fit the icon's string section")
    out = bytearray(data[:s] + body + b"\0" * (e - s - len(body)) + data[e:])
    if struct.unpack_from("<iI", out, e + 4) != (1, 0xFFFFFFFF):
        raise IconError("the icon's dictionary does not hold one name")
    struct.pack_into("<I", out, e + 0x18, tunic._dict_bit(new))
    return bytes(out)


def icon_path(form_actor):
    return f"{ICON_DIR}/{form_actor}.bntx.zs"


def make_icons(kinds, read, log=print):
    """{romfs path: .bntx bytes (not compressed)} of each kind's icon; kinds [(enemy actor, form actor)]; `read(path)`
    -> the romfs file's bytes (zstd already undone) or None. A kind that cannot be drawn is left out and said."""
    missing = have_tools()
    if missing:
        log(f"Form icons: not made (the Python has no {missing}); the swap menu shows names only.")
        return {}
    np = __import__("numpy")
    template = read(f"{ICON_DIR}/{TEMPLATE_ICON}.bntx.zs")
    poses_raw = read(POSES)
    if template is None or poses_raw is None:
        log("Form icons: not made (no game icon or no compendium poses in the romfs).")
        return {}
    poses = bfres.skeletal_anims(poses_raw)
    colour_files = {}
    out = {}
    for enemy, form in kinds:
        try:
            pack = read(f"Pack/Actor/{enemy}_Dictionary.pack.zs")
            if pack is None:
                raise IconError(f"no compendium actor {enemy}_Dictionary")
            entry = compendium_entry(enemy, sarc.read(pack))
            raw = read(entry.model_path)
            if raw is None:
                raise IconError(f"no model {entry.model_path}")
            model = bfres.Bfres(raw)
            variant = None
            if entry.colour:
                path, anim, frame = entry.colour
                if path not in colour_files:
                    data = read(path)
                    colour_files[path] = bfres.material_anims(data) if data is not None else {}
                if anim not in colour_files[path]:
                    raise IconError(f"colour animation {anim} is not in {path}")
                variant = colour_files[path][anim].textures_at(frame)

            def read_texture(name):
                b = read(f"Tex/{name}.bntx.zs")
                return decode_texture(b)[2] if b is not None else None

            rgba = render(model_parts(model, entry, poses, read_texture, variant), entry.lat, entry.lng)
            out[icon_path(form)] = icon_bntx(template, rgba, form)
        except (IconError, bfres.BfresError, texture.TextureError, ValueError, KeyError, IndexError,
                struct.error, np.linalg.LinAlgError) as e:
            log(f"Form icons: {form} has no picture ({e}); its menu slot shows its name only.")
    return out


def main(argv=None):
    """Draws the icons from a romfs folder into PNGs (for a look) and .bntx files: form_icons.py <romfs> <out dir>."""
    import argparse
    from . import enemy_forms, zs
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("romfs")
    ap.add_argument("out")
    ap.add_argument("--kind", action="append", help="only this enemy actor (Enemy_Stalchild); repeatable")
    args = ap.parse_args(argv)
    dicts = zs.Dicts.from_romfs(args.romfs)

    def read(path):
        f = os.path.join(args.romfs, *path.split("/"))
        if not os.path.isfile(f):
            return None
        with open(f, "rb") as h:
            return zs.maybe_decompress(dicts, h.read())

    kinds = [(k[0], k[1]) for k in enemy_forms.KINDS if not args.kind or k[0] in args.kind]
    icons = make_icons(kinds, read)
    os.makedirs(args.out, exist_ok=True)
    for path, data in icons.items():
        stem = path.split("/")[-1][:-len(".bntx.zs")]
        with open(os.path.join(args.out, stem + ".bntx"), "wb") as h:
            h.write(data)
        w, h_, rgba = decode_texture(data)
        with open(os.path.join(args.out, stem + ".png"), "wb") as h:
            h.write(texture.png(w, h_, rgba.tobytes()))
    print(f"{len(icons)} of {len(kinds)} icons")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
