"""The Trial of Courage pick cards' pictures (design-trial-pictures-0145 phase 1 job A): four icons drawn at pack time
from the player's own romfs, the game's own models, the way form_icons draws the forms' pictures. Nothing from the
game is in this file.

The game ships no 2D picture of a heart container, a recovery heart or a magic jar (UI/Tex/Icon: 129 icons, none of
them), so 0.14.4's cards show stand-ins (a red potion for a heart container). Each pick here is one actor pack,
Pack/Actor/<actor>.pack.zs:

- Actor/<actor>.engine__actor__ActorParam.bgyml Components.ModelInfoRef -> ModelProjectName + FmdbName, the model
  Model/<project>.<fmdb>.bfres.zs (form_icons._follow reads the chain, `$parent` merged under it);
- Components.CaptureRef, when the pack has one: the game's own icon camera (CaptureParam, Target UIIcon: the game
  planned an icon of the heart container and the recovery heart, it only ships none). Its CaptureInfo[0].ActorInfo.Rot
  (degrees about X, Y, Z: Obj_Heart_Container (10, -8, -1), Obj_Heart (-5, 0, 0)) turns the model in front of a
  camera on its +Z (CameraPos (0, 0.415, 10.07), Fovy 5: a near-orthographic view down -Z). The model is turned by Rot
  and drawn from the front; render() then fits it with MARGIN like every form picture, so CameraPos and Fovy, which
  only frame it, are not needed. A pack with no CaptureRef (the magic jars) is drawn from DEFAULT_LAT / DEFAULT_LNG.

The heart container's colours are not in _a0 textures (dump romfs: its _Alb, _Emc and _Gem_Inner_Emc are grey):
Mt_Heart_Container's colour constant (bfres.COLOUR_PARAM) is (0.57, 0, 0), the frame's colour is its emission
texture _e0, the outer glass is a reflection shader and the inner glass shell only shows by refraction. Its PICKS row
says so (form_icons.Look); the other three draw as the forms do. The icon file is form_icons.icon_bntx's: a 341 x 341
ASTC 4x4 sRGB game icon with the picture and the name replaced, UI/Tex/Icon/<icon>.bntx.zs.

Needs numpy, texture2ddecoder and astc_encoder (form_icons.have_tools); without them no icon is made, the manifest
lists none ("pick_icons": []) and each card keeps its stand-in.

python -m tools.puppet_pack.pick_icons <romfs folder or .nup> <out>: the icons as .bntx and .png, and pick-sheet.png
(each made icon beside its stand-in game icon, at 341 px and at half size, and the other camera's render).
"""
import math
import os
import struct

from . import bfres, form_icons, sarc, texture

DEFAULT_LAT = 10.0   # degrees above the front: the compendium's usual (Enemy_Stalchild CameraResetLatOfs 10.0)
DEFAULT_LNG = 0.0
GLASS_ALPHA = 30     # the heart container's outer glass: a light sheen that leaves the red heart seen through it

# How a material is drawn (resolved per model by looks_for): OWN_COLOUR its colour constant over its colour,
# ("sampler", s) its colour is what s samples, GLASS drawn see-through, HIDDEN not drawn.
OWN_COLOUR = ("own colour",)
GLASS = ("glass",)
HIDDEN = ("hidden",)
# ("lift", k): its colour times k. Obj_Heart's _Alb peaks at 124 of 255 (the game's light and _em0 emission make it
# a bright red); drawn flat it reads near black at card size (review-0144-hc sheet), so it is lifted by 2 (124 -> 248).
HEART_LIFT = 2.0


class Pick:
    def __init__(self, icon, actor, stand_in, looks=None):
        self.icon = icon            # the icon's name: UI/Tex/Icon/<icon>.bntx.zs, its texture <icon>
        self.actor = actor          # Pack/Actor/<actor>.pack.zs
        self.stand_in = stand_in    # the 0.14.4 card's game icon (coop_rogue_pick_ui.cpp kStandInRows): the sheet only
        self.looks = looks or {}    # {material: OWN_COLOUR | GLASS | HIDDEN | ("sampler", name)}


PICKS = (
    Pick("CoopPick_HeartContainer", "Obj_Heart_Container", "Item_Bottle_RedPotion",
         {"Mt_Heart_Container": OWN_COLOUR, "Mt_Heart_Container_Frame": ("sampler", "_e0"),
          "Mt_Heart_Container_Glass": GLASS, "Mt_Heart_Container_Glass_Inner": HIDDEN}),
    Pick("CoopPick_Heart", "Obj_Heart", "Item_Bottle_Milk", {"Mt_Obj_Heart": ("lift", HEART_LIFT)}),
    Pick("CoopPick_MagicJar_Small", "Obj_MagicJar_Small", "Item_Bottle_GreenPotion"),
    Pick("CoopPick_MagicJar_Large", "Obj_MagicJar_Large", "Item_Bottle_GreenPotion"),
)


class PickError(form_icons.IconError):
    pass


def actor_view(actor, members):
    """(model romfs path, capture rotation (x, y, z) in degrees or None) of an actor pack's members."""
    a = form_icons._follow(members, f"Actor/{actor}.engine__actor__ActorParam.bgyml", "ActorParam")
    comps = a.get("Components") or {}
    info = form_icons._follow(members, comps.get("ModelInfoRef", ""), "ModelInfo")
    if "FmdbName" not in info or "ModelProjectName" not in info:
        raise PickError(f"{actor}: its ModelInfo names no model")
    rot = None
    if comps.get("CaptureRef"):
        cap = form_icons._follow(members, comps["CaptureRef"], "CaptureParam")
        infos = [c for c in cap.get("CaptureInfo") or [] if isinstance(c, dict)]
        r = (infos[0].get("ActorInfo") or {}).get("Rot") if infos else None
        if isinstance(r, dict):
            rot = tuple(float(r.get(k, 0.0)) for k in "XYZ")
    return f"Model/{info['ModelProjectName']}.{info['FmdbName']}.bfres.zs", rot


def looks_for(pick, model):
    """The pick's looks as form_icons.Look, for this model (OWN_COLOUR: the material's colour constant, scaled so its
    brightest channel is 1: the shading and texture give the light)."""
    out = {}
    colours = model.material_colours() if OWN_COLOUR in pick.looks.values() else {}
    for mat, how in pick.looks.items():
        if how == HIDDEN:
            out[mat] = form_icons.Look(hidden=True)
        elif how == GLASS:
            out[mat] = form_icons.Look(glass=GLASS_ALPHA)
        elif how == OWN_COLOUR:
            c = colours.get(mat)
            if c is None or max(c[:3]) <= 0:
                raise PickError(f"{pick.actor}: {mat} has no colour constant")
            out[mat] = form_icons.Look(tint=tuple(x / max(c[:3]) for x in c[:3]))
        elif isinstance(how, tuple) and len(how) == 2 and how[0] == "lift":
            out[mat] = form_icons.Look(tint=(float(how[1]),) * 3)
        elif isinstance(how, tuple) and len(how) == 2 and how[0] == "sampler":
            out[mat] = form_icons.Look(colour_sampler=how[1])
        else:
            raise PickError(f"{pick.icon}: look {how!r} of {mat} is not known")
    return out


def turned(parts, rot):
    """The parts turned by the capture's actor rotation (degrees about X, Y, Z, X first)."""
    m = form_icons._rotation([math.radians(x) for x in rot], True)
    return [(p @ m.T, n @ m.T) + tuple(rest) for p, n, *rest in parts]


def draw(pick, read, capture=True):
    """(RGBA picture, camera: "capture" or "default") of a pick; `capture` False draws from the default angle even
    when the pack has a capture camera. PickError (and the readers' errors) when it cannot be drawn."""
    pack = read(f"Pack/Actor/{pick.actor}.pack.zs")
    if pack is None:
        raise PickError(f"no actor pack {pick.actor}")
    path, rot = actor_view(pick.actor, sarc.read(pack))
    raw = read(path)
    if raw is None:
        raise PickError(f"no model {path}")
    model = bfres.Bfres(raw)

    def read_texture(name):
        b = read(f"Tex/{name}.bntx.zs")
        return form_icons.decode_texture(b)[2] if b is not None else None

    entry = form_icons.Entry(pick.actor, path, "", DEFAULT_LAT, DEFAULT_LNG, 0.0, (0.0, 0.0, 0.0), "")
    parts = form_icons.model_parts(model, entry, {}, read_texture, looks=looks_for(pick, model))
    if capture and rot is not None:
        return form_icons.render(turned(parts, rot), 0.0, 0.0), "capture"
    return form_icons.render(parts, DEFAULT_LAT, DEFAULT_LNG), "default"


def make_icons(read, log=print, picks=PICKS):
    """{romfs path: .bntx bytes (not compressed)} of each pick's icon; `read(path)` -> the romfs file's bytes (zstd
    already undone) or None. A pick that cannot be drawn is left out and said; the last line counts what was made."""
    missing = form_icons.have_tools()
    if missing:
        log(f"Pick icons: 0 of {len(picks)} made (the Python has no {missing}); the cards keep their stand-ins.")
        return {}
    np = __import__("numpy")
    template = read(form_icons.icon_path(form_icons.TEMPLATE_ICON))
    if template is None:
        log(f"Pick icons: 0 of {len(picks)} made (no game icon in the romfs); the cards keep their stand-ins.")
        return {}
    out = {}
    for pick in picks:
        try:
            rgba, _camera = draw(pick, read)
            out[form_icons.icon_path(pick.icon)] = form_icons.icon_bntx(template, rgba, pick.icon)
        except (form_icons.IconError, bfres.BfresError, texture.TextureError, sarc.SarcError, ValueError, KeyError,
                IndexError, struct.error, np.linalg.LinAlgError) as e:
            log(f"Pick icons: {pick.icon} not made ({e}); its card keeps {pick.stand_in}.")
    names = [p.icon for p in picks if form_icons.icon_path(p.icon) in out]
    log(f"Pick icons: {len(names)} of {len(picks)} made" + (f" ({', '.join(names)})" if names else ""))
    return out


# ---- the contact sheet (main) ----

def _over(rgba, backdrop=(48, 48, 48)):
    """RGB of a picture over a flat backdrop (a card's dark ground)."""
    np = __import__("numpy")
    a = rgba[..., 3:4].astype(float) / 255.0
    return (rgba[..., :3].astype(float) * a + np.array(backdrop, dtype=float) * (1 - a)).astype(np.uint8)


def _half(rgba):
    np = __import__("numpy")
    s = rgba.shape[0] // 2 * 2
    a = rgba[:s, :s].astype(float).reshape(s // 2, 2, s // 2, 2, 4)
    return a.mean(axis=(1, 3)).astype(np.uint8)


def sheet(rows, size=form_icons.ICON_SIZE):
    """RGBA of the contact sheet: one row per pick [stand-in, made, other camera, stand-in and made at half size];
    `rows` [(stand-in RGBA or None, made RGBA or None, other camera RGBA or None)]."""
    np = __import__("numpy")
    out = np.full((size * max(len(rows), 1), size * 4, 4), 255, np.uint8)
    out[..., :3] = 48
    for r, (stand_in, made, other) in enumerate(rows):
        y = r * size
        for c, pic in enumerate((stand_in, made, other)):
            if pic is not None:
                p = pic[:size, :size]
                out[y:y + p.shape[0], c * size:c * size + p.shape[1], :3] = _over(p)
        for k, pic in enumerate((stand_in, made)):
            if pic is not None:
                h = _half(pic[:size, :size])
                x, top = 3 * size + k * (size // 2), y + (size - h.shape[0]) // 2
                out[top:top + h.shape[0], x:x + h.shape[1], :3] = _over(h)
    return out


def main(argv=None):
    """pick_icons <romfs folder or .nup> <out dir>: the icons (.bntx, .png) and pick-sheet.png."""
    import argparse
    from . import nup, zs
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("romfs", help="the game's RomFS folder or its .nup file")
    ap.add_argument("out")
    args = ap.parse_args(argv)
    game = None
    if os.path.isfile(args.romfs) and nup.is_nup(args.romfs):
        game = nup.Nup(args.romfs)
        dicts = zs.Dicts(game.read("Pack/ZsDic.pack.zs"))

        def read(path):
            try:
                raw = game.read(path)
            except (nup.NupError, KeyError, FileNotFoundError):
                return None
            return zs.maybe_decompress(dicts, raw) if raw is not None else None
    else:
        dicts = zs.Dicts.from_romfs(args.romfs)

        def read(path):
            f = os.path.join(args.romfs, *path.split("/"))
            if not os.path.isfile(f):
                return None
            with open(f, "rb") as h:
                return zs.maybe_decompress(dicts, h.read())
    try:
        icons = make_icons(read)
        os.makedirs(args.out, exist_ok=True)
        rows = []
        for pick in PICKS:
            data = icons.get(form_icons.icon_path(pick.icon))
            made = form_icons.decode_texture(data)[2] if data is not None else None
            if data is not None:
                with open(os.path.join(args.out, pick.icon + ".bntx"), "wb") as h:
                    h.write(data)
                with open(os.path.join(args.out, pick.icon + ".png"), "wb") as h:
                    h.write(texture.png(made.shape[1], made.shape[0], made.tobytes()))
            other = None   # (the default angle beside a made icon drawn by the capture camera: not-proven 3)
            if data is not None and actor_view(pick.actor, sarc.read(read(f"Pack/Actor/{pick.actor}.pack.zs")))[1]:
                other = draw(pick, read, capture=False)[0]
            raw = read(form_icons.icon_path(pick.stand_in))
            stand_in = form_icons.decode_texture(raw)[2] if raw is not None else None
            rows.append((stand_in, made, other))
        pic = sheet(rows)
        path = os.path.join(args.out, "pick-sheet.png")
        with open(path, "wb") as h:
            h.write(texture.png(pic.shape[1], pic.shape[0], pic.tobytes()))
        print(f"{len(icons)} of {len(PICKS)} icons; sheet {path}")
    finally:
        if game is not None:
            game.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
