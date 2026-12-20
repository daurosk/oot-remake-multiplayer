"""The engine's .zs files: zstd frames, most with a dictionary from Pack/ZsDic.pack.zs.

The dictionary is picked by the id in each frame's header, never by a fixed number:
the ids differ between games of this engine family.
"""
import os

from . import sarc

ZSTD_MAGIC = b"\x28\xb5\x2f\xfd"


class ZsError(ValueError):
    """A .zs file that does not decompress (cut short, damaged, or its dictionary missing). A ValueError, so every
    caller that skips an unreadable file (`except ValueError`) skips this one too; zstandard's own ZstdError is not
    a ValueError and used to escape them (rc17 audit nit: write_form_names stopped the pack build)."""


def _zstd():
    try:
        import zstandard
    except ImportError as e:  # pragma: no cover - depends on the venv
        raise SystemExit("this tool needs the 'zstandard' Python package") from e
    return zstandard


def frame_dict_id(b):
    if b[:4] != ZSTD_MAGIC:
        raise ValueError("not a zstd frame")
    if len(b) < 6:
        raise ZsError(f"zstd frame cut short ({len(b)} bytes)")
    fhd = b[4]
    n = (0, 1, 2, 4)[fhd & 3]
    off = 5 + (0 if (fhd >> 5) & 1 else 1)
    return int.from_bytes(b[off:off + n], "little") if n else 0


def frame_content_size(b):
    """A zstd frame's unpacked size by its header (18 bytes hold it), None when the frame does not say."""
    if b[:4] != ZSTD_MAGIC or len(b) < 6:
        raise ZsError("not a zstd frame")
    fhd = b[4]
    single = (fhd >> 5) & 1
    n = (1 if single else 0, 2, 4, 8)[fhd >> 6]
    at = 5 + (0 if single else 1) + (0, 1, 2, 4)[fhd & 3]
    if n == 0 or len(b) < at + n:
        return None
    value = int.from_bytes(b[at:at + n], "little")
    return value + 256 if n == 2 else value


def _decompress(dctx, raw, did):
    """fix-merge-damaged-zs-0144: a frame cut short is a ZsError too (decompressobj gives what it got without one, so
    a cut file read as a shorter archive or table, the error coming later from its parser, naming nothing)."""
    obj = dctx.decompressobj()
    try:
        out = obj.decompress(raw)
    except _zstd().ZstdError as e:
        raise ZsError(f"damaged zstd frame (dictionary id {did}): {e}") from e
    if not getattr(obj, "eof", True):
        raise ZsError(f"damaged zstd frame (dictionary id {did}): cut short ({len(raw)} bytes, {len(out)} unpacked)")
    return out


def decompress_plain(raw):
    """A zstd frame made without a dictionary (id 0); no ZsDic needed. ZsError when it does not decompress."""
    return _decompress(_zstd().ZstdDecompressor(), raw, 0)


class Dicts:
    """The dictionaries from one ZsDic.pack.zs, by member name and by id."""

    def __init__(self, zsdic_pack_bytes):
        z = _zstd()
        raw = zsdic_pack_bytes
        if raw[:4] == ZSTD_MAGIC:
            raw = decompress_plain(raw)
        self.by_name = {}
        self.by_id = {}
        for name, data in sarc.read(raw).items():
            d = z.ZstdCompressionDict(data)
            self.by_name[name] = d
            self.by_id[d.dict_id()] = d

    @classmethod
    def from_romfs(cls, romfs):
        with open(os.path.join(romfs, "Pack", "ZsDic.pack.zs"), "rb") as f:
            return cls(f.read())

    def decompress(self, raw):
        did = frame_dict_id(raw)
        if did == 0:
            return decompress_plain(raw)
        if did not in self.by_id:
            raise ZsError(f"no dictionary with id {did}")
        return _decompress(_zstd().ZstdDecompressor(dict_data=self.by_id[did]), raw, did)

    def compress(self, data, dict_name=None, level=16):
        z = _zstd()
        if dict_name is None:
            c = z.ZstdCompressor(level=level, write_content_size=True, write_checksum=False)
        else:
            c = z.ZstdCompressor(level=level, dict_data=self.by_name[dict_name],
                                 write_content_size=True, write_checksum=False, write_dict_id=True)
        return c.compress(data)


def maybe_decompress(dicts, raw):
    return dicts.decompress(raw) if raw[:4] == ZSTD_MAGIC else raw
