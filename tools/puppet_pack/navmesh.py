"""Reads a scene's own walk mesh (romfs Phive/NavMesh/<scene>.*.bphnm.zs): the floor the game lets its enemies walk on.

fix-trial-torch-burns-shield-0153: rogue_spots.py takes floor points of a Trial arena from it where the scene has too
few placed floor markers. The file is a Havok tag file ("TAG0": big endian section sizes, top two bits flags): ITEM
lists every array (type, place in DATA, count), TST1 + TNA1 name the types. An hkaiNavMesh is its Face array (first
edge s32, first user edge s32, edges s16, user edges s16), its Edge array (first and second vertex, ..., 24 bytes) and
the hkVector4 array after them, in the scene's own coordinates.
"""
import glob
import os
import struct

from . import zs


class NavMeshError(ValueError):
    pass


def _varint(b, o):
    x = b[o]
    if x < 0x80:
        return x, o + 1
    if x < 0xC0:
        return (x & 0x3F) << 8 | b[o + 1], o + 2
    if x < 0xE0:
        return (x & 0x1F) << 16 | b[o + 1] << 8 | b[o + 2], o + 3
    raise NavMeshError("a type number of an unknown size")


def _sections(b):
    out = {}

    def walk(o, end):
        while o + 8 <= end:
            size = struct.unpack_from(">I", b, o)[0]
            leaf, size = size >> 30 & 1, size & 0x3FFFFFFF
            if size < 8 or o + size > end:
                break  # (what follows the tag file in its container)
            out[b[o + 4:o + 8]] = (o + 8, o + size)
            if not leaf:
                walk(o + 8, o + size)
            o += size

    start = b.find(b"TAG0")
    if start < 4:
        raise NavMeshError("not a navmesh (no TAG0)")
    walk(start - 4, len(b))
    return out


def _type_names(b, sections):
    texts = b[slice(*sections[b"TST1"])].split(b"\0")
    o = sections[b"TNA1"][0]
    count, o = _varint(b, o)
    names = [""]
    for _ in range(count - 1):
        name, o = _varint(b, o)
        parameters, o = _varint(b, o)
        for _ in range(2 * parameters):
            _, o = _varint(b, o)
        names.append(texts[name].decode("ascii"))
    return names


def polygons(b):
    """[[(x, y, z), ...]]: the walk mesh's faces of a decompressed .bphnm."""
    try:
        sections = _sections(b)
        names = _type_names(b, sections)
        data = sections[b"DATA"][0]
        arrays = []
        for o in range(*sections[b"ITEM"], 12):
            kind, at, count = struct.unpack_from("<III", b, o)
            arrays.append((names[kind & 0xFFFFFF], data + at, count))
        kinds = [a[0] for a in arrays]
        faces, edges = arrays[kinds.index("hkaiNavMesh::Face")], arrays[kinds.index("hkaiNavMesh::Edge")]
        points = arrays[kinds.index("hkVector4", kinds.index("hkaiNavMesh::Edge"))]
        out = []
        for i in range(faces[2]):
            first, _, n, _ = struct.unpack_from("<iihh", b, faces[1] + 12 * i)
            corners = [struct.unpack_from("<i", b, edges[1] + 24 * e)[0] for e in range(first, first + n)]
            if first < 0 or first + n > edges[2] or not all(0 <= c < points[2] for c in corners):
                raise NavMeshError("a face outside the mesh's arrays")
            out.append([struct.unpack_from("<3f", b, points[1] + 16 * c) for c in corners])
        return out
    except (KeyError, IndexError, ValueError, struct.error) as e:
        raise NavMeshError(f"not a navmesh this reads: {e}") from e


def load(romfs, scene):
    """The scene's faces, [] when the game has no walk mesh for it."""
    found = glob.glob(os.path.join(romfs, "Phive", "NavMesh", scene + ".*.bphnm.zs"))
    if not found:
        return []
    with open(found[0], "rb") as f:
        return polygons(zs.Dicts.from_romfs(romfs).decompress(f.read()))


def height(faces, x, z, near_y):
    """The mesh's height at (x, z), of the face closest to near_y; None off the mesh."""
    best = None
    for face in faces:
        a = face[0]
        for b, c in zip(face[1:], face[2:]):
            d = (b[2] - c[2]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[2] - c[2])
            if abs(d) < 1e-9:
                continue
            u = ((b[2] - c[2]) * (x - c[0]) + (c[0] - b[0]) * (z - c[2])) / d
            v = ((c[2] - a[2]) * (x - c[0]) + (a[0] - c[0]) * (z - c[2])) / d
            if min(u, v, 1.0 - u - v) < -1e-6:
                continue
            y = u * a[1] + v * b[1] + (1.0 - u - v) * c[1]
            if best is None or abs(y - near_y) < abs(best - near_y):
                best = y
    return best
