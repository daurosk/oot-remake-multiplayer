"""A small reader of the game's model files (BFRES version 10, `Model/*.bfres`): what the pack needs of
a model, read only, from the user's own romfs.

What it reads of the first model: its skeleton's bone names and the table from a vertex's skin index
to a bone, its materials (name, the textures they sample) and its shapes: the material, the vertex
attributes (`_p0`, `_u0`, `_i0`, `_w0` ...) and the triangles of every level of detail.

The layout (little-endian, every pointer a u64 offset from the file's start):

- header: "FRES    ", u32 version (0x000A....: 10), +0x28 the model array, +0x30 its dictionary
  (u32 0, s32 count), +0xB0 the buffer info (+0x08: where the vertex and index data start);
- model "FMDL": +0x08 name, +0x18 skeleton, +0x20 vertex buffers (0x58 each), +0x28 shapes (0x60
  each), +0x38 materials (0xB0 each), u16 counts at +0x68 (vertex buffers), +0x6A (shapes), +0x6C
  (materials);
- skeleton "FSKL": +0x10 bones (0x58 each, the name first), +0x18 the skin index -> bone table (u16),
  u16 bone count at +0x38, then the smooth and rigid skin counts (the table's length);
- material "FMAT": +0x08 name, +0x20 the texture names, u8 count at +0xA3;
- shape "FSHP": +0x08 name, +0x10 its vertex buffer, +0x18 its meshes (0x38 each, one per level of
  detail), u16 material at +0x52, u16 bone at +0x54, u8 skin count at +0x5A, u8 mesh count at +0x5B;
- mesh: u32 index data offset (+0x20, from the buffer start), u32 primitive (3: triangles), u32 index
  size (0 u8, 1 u16, 2 u32), u32 index count, u32 first vertex (added to every index);
- vertex buffer "FVTX": +0x08 attributes (16 bytes each: name, u16 format, u16 offset at +0x0C, u16
  buffer at +0x0E), +0x30 buffer sizes, +0x38 strides (16 bytes each, u32 first), u32 data offset at
  +0x48 (the buffers one after another, each 8-aligned), u8 attribute count +0x4C, u8 buffer count
  +0x4D, u32 vertex count +0x50.

A strings' entry: u16 length, then the characters.

Read on demand (P-ICONS, forms-icons-342), so the parts above need nothing more of a file:

- bone (`Bfres.skeleton`, 0x58 each): +0x20 u16 its number, u16 its parent (0xFFFF: none), +0x2C u32 flags (bit 0
  visible; bits 12-14 how the rotation is kept: 0 a quaternion, 1 Euler X, Y, Z in radians with a fourth 1.0 kept
  after them), +0x30 scale (3 floats), +0x3C rotation (4 floats), +0x4C translation (3 floats), the rest pose as its
  parent sees it (dump romfs Model/Enemy_Stalchild.Enemy_Stalchild.bfres: every bone flags 0x0F001001, Root scale
  1 1 1, rotation 0 0 0 1.0, translation 0 0 0);
- skeletal animation "FSKA" (`skeletal_anims`, 0x50 each in the array at the header's +0x58, its dictionary at +0x60;
  the file need not hold a model): +0x08 name, +0x28 its bone animations (0x38 each), +0x44 s32 frame count, +0x48
  s32 curve count, u16 bone animation count at +0x4C; bone animation: +0x00 bone name, +0x08 its curves, +0x10 its
  base values, +0x28 u32 flags (0x08 a base scale, 0x10 a base rotation, 0x20 a base translation: 3, 4 and 3 floats in
  that order). The compendium's poses (Model/EnemyDictionary.anim.bfres: 110 animations) have frame count 0 and no
  curves but one: a pose is its base values.
- material (forms-icons-342-2): +0x38 the sampler dictionary (u32 0, s32 count, then count + 1 nodes of 16 bytes, the
  root first, each node's name offset at +0x08): sampler k samples texture k (Enemy_Wolfos Mt_Hair: _a0
  Mt_Hair_Enemy_Wolfos_Alb, _a1 Mt_HairColor_Enemy_Wolfos_Alb, _n0 ..._Nrm); +0x40 up to +0x48 the render info values,
  u64 each (a string's offset for a string value). Their keys are hashes in the shader assign, so the render state is
  the one value from RENDER_STATES (dump romfs: every material of the 20 form kinds' models has exactly one, e.g.
  Enemy_TorchSlug Mt_Body opaque, Mt_Body_Alp translucent; Enemy_Wolfos Mt_Hair mask), and the blend factors are the
  two values after the first "add" (Mt_Body_Alp src_alpha one_minus_src_alpha; Enemy_MiddleBoss_BigOcto Mt_Outer one
  one);
- material animation "FMAA" (`material_anims`, 0x70 each in the array at the header's +0x68, its dictionary at +0x70):
  +0x08 name, +0x28 its material entries (0x40 each), +0x38 its texture names (u64 string offsets), u16 material count
  at +0x62, u16 texture count at +0x6C; material entry: +0x00 material name, +0x10 its texture pattern infos (0x10
  each: +0x00 sampler name, u16 curve number at +0x08 (0xFFFF: none), u16 constant number at +0x0A), +0x18 its curves
  (0x30 each), +0x20 its constants (8 bytes each: u32 target, then the value), u16 texture pattern count at +0x34;
  curve: +0x00 frames, +0x08 keys, u16 flags at +0x10 (bits 0-1 frame type 0 f32 / 1 s16 / 2 u8, bits 2-3 key type
  0 f32 / 1 s16 / 2 u8, bits 4-6 the curve kind: 4 a step of whole numbers), u16 key count at +0x12, f32 scale at
  +0x24 and offset at +0x28: a key's texture number is key x scale + offset. Checked on every material animation of
  the dump romfs (295 files): every texture pattern curve is 0x404A and every value a whole texture number in range
  (Enemy_IronKnuckle_Silver_Color Mt_Armor _a0: frames 0 1 2, u8 keys 0x00 0x40 0x80, scale 1/64, offset 0 ->
  Mt_Armor_Enemy_IronKnuckle_Silver_Alb.0 .1 .2).
"""
import struct

MAGIC = b"FRES    "
TRIANGLES = 3

# An attribute format's high byte: (components, bytes each); its low byte the kind.
_LAYOUT = {0x02: (1, 1), 0x09: (2, 1), 0x0B: (4, 1), 0x12: (2, 2), 0x15: (4, 2), 0x17: (2, 4), 0x18: (3, 4),
           0x19: (4, 4)}
UNORM, SNORM, UINT, SINT, FLOAT = 1, 2, 3, 4, 5
BONE_VISIBLE = 0x1
ROTATION_MODE = 0x7000
ROTATION_QUATERNION, ROTATION_EULER_XYZ = 0x0000, 0x1000
_PACKED_10_10_10_2_SNORM = 0x0E02  # normals (dump romfs Enemy_Stalchild _n0)
ANIM_BASE_SCALE, ANIM_BASE_ROTATE, ANIM_BASE_TRANSLATE = 0x08, 0x10, 0x20
RENDER_STATES = ("opaque", "mask", "translucent")
CURVE_STEP_INT = 4
# A material's shader parameters (Bfres.material_colours, design-trial-pictures-0145): material +0x10 its shader info,
# whose +0x00 is the shader assign: +0x20 its parameters (24 bytes each: +0x08 the u64 key, the name's hash, u16 byte
# offset at +0x10, u16 kind at +0x12), +0x28 their dictionary (u32 0, s32 count); material +0x58 the values. Keys are
# hashes, so the one read here is named by what it holds: the first float4 of the model shader (offset 432 in every
# model checked), the material's own colour constant. Dump romfs: Obj_Heart_Container Mt_Heart_Container
# (0.57, 0, 0, 1), the only red in the heart container (its textures are grey); Enemy_Stalchild all (1, 1, 1, 1);
# Obj_Heart (0.041, 0.001, 0.002, 1) over a red _Alb: not a plain albedo factor, so only a pick that asks reads it.
COLOUR_PARAM = 0x68E131E72BCD91AD
PARAM_FLOAT4 = 15
_CODE = {(1, UNORM): "B", (1, SNORM): "b", (1, UINT): "B", (1, SINT): "b", (2, UNORM): "H", (2, SNORM): "h",
         (2, UINT): "H", (2, SINT): "h", (2, FLOAT): "e", (4, UNORM): "I", (4, SNORM): "i", (4, UINT): "I",
         (4, SINT): "i", (4, FLOAT): "f"}


class BfresError(ValueError):
    pass


class Material:
    def __init__(self, name, textures, samplers=(), render_state="", blend=()):
        self.name = name
        self.textures = textures
        self.samplers = list(samplers)    # sampler k samples textures[k] ("_a0" the colour)
        self.render_state = render_state  # one of RENDER_STATES, '' when the material names none
        self.blend = tuple(blend)         # (source, destination) blend factors

    def texture_of(self, sampler):
        """The texture the sampler samples, '' for none."""
        k = self.samplers.index(sampler) if sampler in self.samplers else -1
        return self.textures[k] if 0 <= k < len(self.textures) else ""


class MaterialAnim:
    def __init__(self, name, patterns):
        self.name = name
        self.patterns = patterns  # {material: {sampler: [(frame, texture name)] in frame order}}

    def textures_at(self, frame):
        """{material: {sampler: texture}} at `frame`: each pattern's last key at or before it (the first before all)."""
        out = {}
        for mat, samplers in self.patterns.items():
            for sampler, keys in samplers.items():
                pick = keys[0][1]
                for f, name in keys:
                    if f <= frame:
                        pick = name
                out.setdefault(mat, {})[sampler] = pick
        return out


class Shape:
    def __init__(self, name, material, bone, skin_count, vertices, meshes):
        self.name = name
        self.material = material      # index in Model.materials
        self.bone = bone              # its bone (a shape with no skin index follows it)
        self.skin_count = skin_count  # skin indices per vertex (0: none)
        self.vertices = vertices      # its vertex buffer's offset in the file
        self.meshes = meshes          # [(index offset, primitive, index size, count, first vertex)]


class Bone:
    def __init__(self, name, parent, flags, scale, rotation, translation):
        self.name = name
        self.parent = parent            # its parent's number, -1 for none
        self.flags = flags
        self.scale = scale              # (x, y, z)
        self.rotation = rotation        # 4 floats: a quaternion (x, y, z, w) or Euler X, Y, Z (radians) and 1.0
        self.translation = translation  # (x, y, z)

    @property
    def visible(self):
        return bool(self.flags & BONE_VISIBLE)

    @property
    def euler(self):
        return self.flags & ROTATION_MODE == ROTATION_EULER_XYZ


class SkeletalAnim:
    def __init__(self, name, frame_count, curve_count, bones):
        self.name = name
        self.frame_count = frame_count
        self.curve_count = curve_count
        self.bones = bones  # {bone name: (scale or None, rotation or None, translation or None)}: the base values


class Model:
    def __init__(self, name, bones, matrix_bones, materials, shapes):
        self.name = name
        self.bones = bones                # bone names
        self.matrix_bones = matrix_bones  # a skin index -> its bone's number
        self.materials = materials
        self.shapes = shapes


class Bfres:
    def __init__(self, data):
        self.data = data
        if len(data) < 0xC0 or data[:8] != MAGIC:
            raise BfresError("not a model file (BFRES)")
        version = self._u32(8)
        if version >> 16 != 10:
            raise BfresError(f"model file version {version >> 16}.{version >> 8 & 0xFF} is not read (10 is)")
        self.pool = self._q(self._q(0xB0) + 8)
        if self._u32(self._q(0x30) + 4) < 1:
            raise BfresError("the model file has no model")
        self.model = self._model(self._q(0x28))

    # ---- raw reads, every one checked against the file's end ----

    def _at(self, at, size):
        if not 0 <= at <= len(self.data) - size:
            raise BfresError(f"the model file is cut short (0x{at:x})")
        return at

    def _q(self, at):
        return struct.unpack_from("<Q", self.data, self._at(at, 8))[0]

    def _u32(self, at):
        return struct.unpack_from("<I", self.data, self._at(at, 4))[0]

    def _u16(self, at):
        return struct.unpack_from("<H", self.data, self._at(at, 2))[0]

    def _u8(self, at):
        return self.data[self._at(at, 1)]

    def _str(self, at):
        n = self._u16(at)
        return self.data[self._at(at + 2, n):at + 2 + n].decode("ascii", "replace")

    def _magic(self, at, magic):
        if self.data[self._at(at, 4):at + 4] != magic:
            raise BfresError(f"no {magic.decode()} at 0x{at:x}")

    # ---- the parts ----

    def _model(self, at):
        self._magic(at, b"FMDL")
        sk = self._q(at + 0x18)
        self._magic(sk, b"FSKL")
        bones_at = self._q(sk + 0x10)
        bones = [self._str(self._q(bones_at + 0x58 * k)) for k in range(self._u16(sk + 0x38))]
        table_len = self._u16(sk + 0x3A) + self._u16(sk + 0x3C)
        table_at = self._q(sk + 0x18)
        matrix_bones = list(struct.unpack_from(f"<{table_len}H", self.data, self._at(table_at, 2 * table_len))) \
            if table_len else []
        materials = []
        mats = self._q(at + 0x38)
        for k in range(self._u16(at + 0x6C)):
            m = mats + 0xB0 * k
            self._magic(m, b"FMAT")
            names = self._q(m + 0x20)
            textures = [self._str(self._q(names + 8 * t)) for t in range(self._u8(m + 0xA3))] if names else []
            materials.append(Material(self._str(self._q(m + 8)), textures, self._samplers(m), *self._render_state(m)))
        shapes = []
        shp = self._q(at + 0x28)
        for k in range(self._u16(at + 0x6A)):
            s = shp + 0x60 * k
            self._magic(s, b"FSHP")
            meshes_at = self._q(s + 0x18)
            meshes = [struct.unpack_from("<IIIII", self.data, self._at(meshes_at + 0x38 * j + 0x20, 20))
                      for j in range(self._u8(s + 0x5B))]
            vertices = self._q(s + 0x10)
            self._magic(vertices, b"FVTX")
            shapes.append(Shape(self._str(self._q(s + 8)), self._u16(s + 0x52), self._u16(s + 0x54),
                                self._u8(s + 0x5A), vertices, meshes))
        return Model(self._str(self._q(at + 8)), bones, matrix_bones, materials, shapes)

    def _samplers(self, m):
        """A material's sampler names, in texture order (its dictionary at +0x38, see the module notes)."""
        at = self._q(m + 0x38)
        if not at:
            return []
        n = struct.unpack_from("<i", self.data, self._at(at + 4, 4))[0]
        return [self._str(self._q(at + 8 + 16 * k + 8)) for k in range(1, n + 1)]

    def _string_at(self, at):
        """The string at `at` when one is there (u16 length, the characters, a 0), else None."""
        if not 0 <= at <= len(self.data) - 3:
            return None
        n = self._u16(at)
        if n > 64 or at + 2 + n >= len(self.data) or self.data[at + 2 + n] != 0:
            return None
        return self.data[at + 2:at + 2 + n].decode("ascii", "replace")

    def _render_state(self, m):
        """(render state, blend factors) of a material from its render info values (see the module notes)."""
        start, end = self._q(m + 0x40), self._q(m + 0x48)
        if not start or end <= start or end - start > 0x1000:
            return "", ()
        vals = [self._string_at(x) for x in struct.unpack_from(f"<{(end - start) // 8}Q", self.data,
                                                                self._at(start, end - start))]
        states = [v for v in vals if v in RENDER_STATES]
        if len(states) != 1:
            return "", ()
        k = vals.index("add") if "add" in vals else len(vals)
        return states[0], tuple(vals[k + 1:k + 3]) if k + 2 < len(vals) else ()

    def material_colours(self):
        """{material name: (r, g, b, a)} of the first model's materials whose shader parameters hold COLOUR_PARAM as a
        float4 (pick icons, design-trial-pictures-0145 not-proven 1; see COLOUR_PARAM). A material laid out otherwise is
        left out: this never fails on a model it can read."""
        out = {}
        fmdl = self._q(0x28)
        mats = self._q(fmdl + 0x38)
        for k in range(self._u16(fmdl + 0x6C)):
            m = mats + 0xB0 * k
            try:
                name = self._str(self._q(m + 8))
                assign = self._q(self._q(m + 0x10))
                params, dic, values = self._q(assign + 0x20), self._q(assign + 0x28), self._q(m + 0x58)
                if not (params and dic and values):
                    continue
                count = struct.unpack_from("<i", self.data, self._at(dic + 4, 4))[0]
                for j in range(min(max(count, 0), 0x400)):
                    key, offset, kind = struct.unpack_from("<QHH", self.data, self._at(params + 24 * j + 8, 12))
                    if key == COLOUR_PARAM and kind == PARAM_FLOAT4:
                        out[name] = struct.unpack_from("<4f", self.data, self._at(values + offset, 16))
                        break
            except (BfresError, struct.error):
                continue
        return out

    def skeleton(self):
        """The first model's bones in their rest pose, in bone order ([Bone])."""
        sk = self._q(self._q(0x28) + 0x18)
        bones_at = self._q(sk + 0x10)
        out = []
        for k in range(self._u16(sk + 0x38)):
            b = bones_at + 0x58 * k
            number, parent = self._u16(b + 0x20), self._u16(b + 0x22)
            if number != k:
                raise BfresError(f"bone {k} says it is number {number}")
            if parent != 0xFFFF and parent >= k:
                raise BfresError(f"bone {k} has parent {parent}, not one before it")
            x = struct.unpack_from("<10f", self.data, self._at(b + 0x30, 40))
            out.append(Bone(self._str(self._q(b)), -1 if parent == 0xFFFF else parent, self._u32(b + 0x2C),
                            x[0:3], x[3:7], x[7:10]))
        return out

    def vertex_count(self, shape):
        return self._u32(shape.vertices + 0x50)

    def attributes(self, shape):
        """{name: (format, offset in the vertex, buffer)} of a shape's vertex buffer."""
        v = shape.vertices
        arr = self._q(v + 8)
        out = {}
        for k in range(self._u8(v + 0x4C)):
            a = arr + 16 * k
            out[self._str(self._q(a))] = (self._u16(a + 8), self._u16(a + 0x0C), self._u16(a + 0x0E))
        return out

    def attribute(self, shape, name):
        """A vertex attribute of a shape, one tuple per vertex (normalized formats as -1..1 or 0..1);
        None when the shape has no such attribute."""
        found = self.attributes(shape).get(name)
        if found is None:
            return None
        fmt, offset, buf = found
        v = shape.vertices
        count = self._u32(v + 0x50)
        nbuf = self._u8(v + 0x4D)
        if buf >= nbuf:
            raise BfresError(f"{shape.name}: attribute {name} names buffer {buf} of {nbuf}")
        sizes, strides = self._q(v + 0x30), self._q(v + 0x38)
        at = self.pool + self._u32(v + 0x48)
        for k in range(buf):
            at = (at + self._u32(sizes + 16 * k) + 7) & ~7
        stride = self._u32(strides + 16 * buf)
        if fmt == _PACKED_10_10_10_2_SNORM:
            return self._packed_10_10_10_2(shape, name, at, offset, stride, count)
        layout = _LAYOUT.get(fmt >> 8)
        code = _CODE.get((layout[1], fmt & 0xFF)) if layout else None
        if code is None:
            raise BfresError(f"{shape.name}: attribute {name} format 0x{fmt:04x} is not read")
        n, size = layout
        if offset + n * size > stride:
            raise BfresError(f"{shape.name}: attribute {name} does not fit its vertex")
        self._at(at, stride * count)
        rec = struct.Struct(f"<{offset}x{n}{code}{stride - offset - n * size}x")
        rows = rec.iter_unpack(self.data[at:at + stride * count])
        kind = fmt & 0xFF
        if kind == UNORM:
            scale = float((1 << (8 * size)) - 1)
            return [tuple(x / scale for x in r) for r in rows]
        if kind == SNORM:
            scale = float((1 << (8 * size - 1)) - 1)
            return [tuple(max(-1.0, x / scale) for x in r) for r in rows]
        return list(rows)

    def _packed_10_10_10_2(self, shape, name, at, offset, stride, count):
        """x, y, z of a 10/10/10/2 signed-normalized attribute (one u32: x in bits 0-9, y 10-19, z 20-29; the 2 top
        bits not read), each -1..1."""
        if offset + 4 > stride:
            raise BfresError(f"{shape.name}: attribute {name} does not fit its vertex")
        self._at(at, stride * count)
        rec = struct.Struct(f"<{offset}xI{stride - offset - 4}x")
        out = []
        for (v,) in rec.iter_unpack(self.data[at:at + stride * count]):
            c = [(v >> (10 * k)) & 0x3FF for k in range(3)]
            out.append(tuple(max(-1.0, (x - 0x400 if x & 0x200 else x) / 511.0) for x in c))
        return out

    def triangles(self, shape, lods=None):
        """The triangles (vertex numbers) of a shape's levels of detail (all, or those listed)."""
        out = []
        for j, (offset, prim, isize, count, first) in enumerate(shape.meshes):
            if lods is not None and j not in lods:
                continue
            if prim != TRIANGLES:
                raise BfresError(f"{shape.name}: mesh {j} is not triangles (primitive {prim})")
            code = {0: "B", 1: "H", 2: "I"}.get(isize)
            if code is None or count % 3:
                raise BfresError(f"{shape.name}: mesh {j} has index size {isize}, count {count}")
            width = struct.calcsize(code)
            at = self._at(self.pool + offset, width * count)
            idx = struct.unpack_from(f"<{count}{code}", self.data, at)
            out += [(idx[k] + first, idx[k + 1] + first, idx[k + 2] + first) for k in range(0, count, 3)]
        return out


def skeletal_anims(data):
    """{name: SkeletalAnim} of every skeletal animation in a BFRES (version 10) file; the base values only (no curve is
    read: a pose with curves is kept at its base values, see SkeletalAnim.curve_count)."""
    if len(data) < 0x68 or data[:8] != MAGIC:
        raise BfresError("not a model file (BFRES)")
    version = struct.unpack_from("<I", data, 8)[0]
    if version >> 16 != 10:
        raise BfresError(f"model file version {version >> 16}.{version >> 8 & 0xFF} is not read (10 is)")

    def at(a, size):
        if not 0 <= a <= len(data) - size:
            raise BfresError(f"the animation file is cut short (0x{a:x})")
        return a

    def q(a):
        return struct.unpack_from("<Q", data, at(a, 8))[0]

    def text(a):
        n = struct.unpack_from("<H", data, at(a, 2))[0]
        return data[at(a + 2, n):a + 2 + n].decode("ascii", "replace")

    arr, dic = q(0x58), q(0x60)
    count = struct.unpack_from("<i", data, at(dic + 4, 4))[0] if dic else 0
    out = {}
    for k in range(count):
        a = arr + 0x50 * k
        if data[at(a, 4):a + 4] != b"FSKA":
            raise BfresError(f"no FSKA at 0x{a:x}")
        frames, curves = struct.unpack_from("<ii", data, at(a + 0x44, 8))
        nbones = struct.unpack_from("<H", data, at(a + 0x4C, 2))[0]
        anims = q(a + 0x28)
        bones = {}
        for j in range(nbones):
            b = anims + 0x38 * j
            flags = struct.unpack_from("<I", data, at(b + 0x28, 4))[0]
            base = q(b + 0x10)
            vals = []
            for bit, n in ((ANIM_BASE_SCALE, 3), (ANIM_BASE_ROTATE, 4), (ANIM_BASE_TRANSLATE, 3)):
                if flags & bit:
                    vals.append(struct.unpack_from(f"<{n}f", data, at(base, 4 * n)))
                    base += 4 * n
                else:
                    vals.append(None)
            bones[text(q(b))] = tuple(vals)
        name = text(q(a + 8))
        out[name] = SkeletalAnim(name, frames, curves, bones)
    return out


def material_anims(data):
    """{name: MaterialAnim} of every material animation in a BFRES (version 10) file: its texture patterns (shader
    parameter curves are not read)."""
    if len(data) < 0x78 or data[:8] != MAGIC:
        raise BfresError("not a model file (BFRES)")
    version = struct.unpack_from("<I", data, 8)[0]
    if version >> 16 != 10:
        raise BfresError(f"model file version {version >> 16}.{version >> 8 & 0xFF} is not read (10 is)")

    def at(a, size):
        if not 0 <= a <= len(data) - size:
            raise BfresError(f"the animation file is cut short (0x{a:x})")
        return a

    def q(a):
        return struct.unpack_from("<Q", data, at(a, 8))[0]

    def u16(a):
        return struct.unpack_from("<H", data, at(a, 2))[0]

    def text(a):
        n = u16(a)
        return data[at(a + 2, n):a + 2 + n].decode("ascii", "replace")

    def values(ptr, kind, n):
        code, width = {0: ("f", 4), 1: ("h", 2), 2: ("B", 1)}.get(kind, (None, 0))
        if code is None:
            raise BfresError(f"curve value type {kind} is not read")
        return struct.unpack_from(f"<{n}{code}", data, at(ptr, width * n))

    arr, dic = q(0x68), q(0x70)
    count = struct.unpack_from("<i", data, at(dic + 4, 4))[0] if dic else 0
    out = {}
    for k in range(count):
        a = arr + 0x70 * k
        if data[at(a, 4):a + 4] != b"FMAA":
            raise BfresError(f"no FMAA at 0x{a:x}")
        names_at = q(a + 0x38)
        textures = [text(q(names_at + 8 * t)) for t in range(u16(a + 0x6C))]
        mats_at = q(a + 0x28)
        patterns = {}
        for j in range(u16(a + 0x62)):
            e = mats_at + 0x40 * j
            infos, curves, consts = q(e + 0x10), q(e + 0x18), q(e + 0x20)
            for t in range(u16(e + 0x34)):
                info = infos + 0x10 * t
                sampler, curve, const = text(q(info)), u16(info + 8), u16(info + 0x0A)
                if curve != 0xFFFF:
                    c = curves + 0x30 * curve
                    flags, n = u16(c + 0x10), u16(c + 0x12)
                    if flags >> 4 & 7 != CURVE_STEP_INT:
                        raise BfresError(f"texture pattern curve kind {flags >> 4 & 7} is not read")
                    scale, offset = struct.unpack_from("<ff", data, at(c + 0x24, 8))
                    if flags & 3 == 1:
                        raise BfresError("s16 curve frames are not read (none in the dump romfs)")
                    frames = values(q(c), flags & 3, n)
                    keys = [round(v * scale + offset) for v in values(q(c + 8), flags >> 2 & 3, n)]
                elif const != 0xFFFF:
                    frames = [0.0]
                    keys = [struct.unpack_from("<i", data, at(consts + 8 * const + 4, 4))[0]]
                else:
                    continue
                if any(not 0 <= key < len(textures) for key in keys):
                    raise BfresError(f"a texture pattern names texture {keys} of {len(textures)}")
                patterns.setdefault(text(q(e)), {})[sampler] = [(float(f), textures[key])
                                                               for f, key in zip(frames, keys)]
        name = text(q(a + 8))
        out[name] = MaterialAnim(name, patterns)
    return out
