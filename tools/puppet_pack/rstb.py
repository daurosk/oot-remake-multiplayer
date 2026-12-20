"""The resource size table (`RESTBL`, version 1).

Layout: magic `RESTBL`, u32 version, u32 name length, u32 hash count, u32 name count,
then (u32 crc32 of the path, u32 size) rows sorted by crc, then (name, u32 size) rows
for paths whose crc collides. Paths are the romfs path without `.zs`.
"""
import struct
import zlib

MAGIC = b"RESTBL"


# What the game's own entries hold over a file's unpacked length, per kind: (the least any file of the kind has, what a
# file of the kind that has no entry to go by is given). Measured on the game's table: a texture is its length + 264 to
# 288 bytes (one under UI/ + 8,288); a model's share grows with its parts (4 KB to some 460 KB), an AS root's to 92 KB,
# so one nothing measures gets more than the most any has.
KIND_ROOM = {".bntx": (264, 0x1000), ".bfres": (4424, 0x80000), ".asb": (595, 0x20000), ".bphsc": (2688, 0x2000)}
UI_TEXTURE_ROOM = (8288, 0x3000)
OTHER_ROOM = (256, 0x2000)


def _room(path):
    if path.startswith("UI/") and path.endswith(".bntx"):
        return UI_TEXTURE_ROOM
    return KIND_ROOM.get(path[path.rfind("."):], OTHER_ROOM)


def least_entry(path, length):
    """The smallest entry a file of that kind and unpacked length can load with: under it, the entry is not the file's
    (another path with its crc32, or the file before it grew)."""
    return length + _room(path)[0]


def entry_for(path, length):
    """The entry for a file nothing else measures (no game file of its path, no entry of its own)."""
    return length + _room(path)[1]


def file_entry(path, length, own=None):
    """The entry of a mod's new file: the mod's own (`own`) where the file fits in it, else entry_for. A mod's table
    made by looking the path up may hold the size of another file with the same crc32."""
    return own if own is not None and own >= least_entry(path, length) else entry_for(path, length)


class RstbError(ValueError):
    pass


class Rstb:
    def __init__(self, version=1, name_len=160, by_crc=None, by_name=None):
        self.version = version
        self.name_len = name_len
        self.by_crc = dict(by_crc or {})
        self.by_name = dict(by_name or {})
        self._named = (None, {})   # (_names_of)

    @classmethod
    def loads(cls, data):
        if data[:6] != MAGIC:
            raise RstbError("not a RESTBL")
        version, name_len, nc, nn = struct.unpack_from("<IIII", data, 6)
        o = 0x16
        need = o + 8 * nc + (name_len + 4) * nn
        if len(data) < need:
            raise RstbError("RESTBL is truncated")
        by_crc = {}
        for _ in range(nc):
            c, s = struct.unpack_from("<II", data, o)
            by_crc[c] = s
            o += 8
        by_name = {}
        for _ in range(nn):
            n = data[o:o + name_len].split(b"\0", 1)[0].decode("utf-8")
            by_name[n], = struct.unpack_from("<I", data, o + name_len)
            o += name_len + 4
        return cls(version, name_len, by_crc, by_name)

    def dumps(self):
        out = bytearray(MAGIC + struct.pack("<IIII", self.version, self.name_len,
                                            len(self.by_crc), len(self.by_name)))
        for c in sorted(self.by_crc):
            out += struct.pack("<II", c, self.by_crc[c])
        for n in sorted(self.by_name, key=lambda s: s.encode("utf-8")):
            b = n.encode("utf-8")
            if len(b) >= self.name_len:
                raise RstbError(f"name too long for the table: {n}")
            out += b + b"\0" * (self.name_len - len(b)) + struct.pack("<I", self.by_name[n])
        return bytes(out)

    @staticmethod
    def crc(path):
        return zlib.crc32(path.encode("utf-8")) & 0xFFFFFFFF

    def _names_of(self, crc):
        """The name rows whose path has this crc32 (callers also write by_name directly: made again when it changed)."""
        state = (len(self.by_name), next(reversed(self.by_name), None))
        if self._named[0] != state:
            names = {}
            for n in self.by_name:
                names.setdefault(self.crc(n), []).append(n)
            self._named = (state, names)
        return self._named[1].get(crc, ())

    def get(self, path):
        """The entry the game finds for `path`: also another file's, when that file has the same crc32."""
        if path in self.by_name:
            return self.by_name[path]
        return self.by_crc.get(self.crc(path))

    def set(self, path, size):
        """Sets a size. A path whose crc is taken by another path goes to the name rows.

        Without a list of every romfs path we cannot tell a collision from an existing
        entry for the same path, so callers only call this for paths they own or for
        paths whose entry they read with get().
        """
        c = self.crc(path)
        if path in self.by_name:
            self.by_name[path] = size
            if c in self.by_crc:   # (as add_new: a crc row both files can be read by holds the larger)
                self.by_crc[c] = max(self.by_crc[c], size)
        else:
            self.by_crc[c] = size

    def add_new(self, path, size):
        """Adds a path the game does not have. If its crc already belongs to another file, the entry goes to the name
        rows and the crc row holds the larger of the two: the game's table has no crc row for a crc in its name rows, so
        which of the two is looked up first is not known, and either way each file then has its room (a larger entry is
        fine for a smaller file). A path too long for a name row has the crc row alone."""
        c = self.crc(path)
        named = [n for n in self._names_of(c) if n != path]
        if path not in self.by_name and c not in self.by_crc and not named:
            self.by_crc[c] = size
            return
        fits = len(path.encode("utf-8")) < self.name_len
        if fits:
            self.by_name[path] = size
        if c in self.by_crc or not fits:
            self.by_crc[c] = max([size, self.by_crc.get(c, 0)] + [self.by_name[n] for n in named])
