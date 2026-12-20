"""The game's ELink2 file (XLNK version 0x24): a reader and a writer that gives back the same bytes, plus key adding.

Layout (every count and position is read from the file; nothing is guessed when writing):
  header 24 u32: magic, data size, version, numResParam, numResAssetParam, numResTriggerOverwriteParam,
    u64 trigger-overwrite table pos, u64 local property name table pos, counts of local property names, local enum
    names, direct values, random tables, curve tables, curve points, u64 user region pos, user count, u64 condition
    table pos, u64 name table pos.
  user name crc32 table (u32, sorted), user positions (u64, 8-aligned), the param define table (opaque),
  asset params (u64 bit mask + one u32 ResParam per set bit; a call names one by its offset from the table start),
  trigger overwrite params (u32 mask + u32 each), local property names (u64), local enum names (u64), direct values
  (u32; a ResParam of type 0 names one by index), random tables (8 bytes), curves (24 bytes), curve points (8 bytes),
  the users (4-aligned, back to back, in name-hash order), the condition table (opaque), the name table (C strings;
  every name is a u64 offset from its start).
  A user: header 12 u32 (count fields: [1] low 16 bits local properties, [2] calls, [3] asset calls, [5..10] action
    slots, actions, action triggers, properties, property triggers, always triggers) + u64 trigger table pos (from
    the user start); local property names (u64 each); 4 user params (u32); the call order sorted by key name (u16
    each, then 0-padding to 4); calls (48 bytes: u64 name, u16 asset id (0xffff = container), u16 flag, i32
    duration, i32 parent, u32 guid, u32 crc32(name), u32 0, u64 param pos, u64 condition pos (0xffffffff = none));
    container params (from the end of the calls; a container's param pos is its offset there); the trigger table:
    slots 16, actions 16, action triggers 40, properties 24, property triggers 32, always triggers 24 bytes. A trigger
    names its call by offset from the start of the calls (index * 48).
Containers: 0 switch (32 bytes), 1 / 3 / 6 (16 bytes: type, first child, last child, 0), 5 (grid: 40-byte head
(type, first child, last child, ..., u8 counts a, b at bytes 38 / 39), a + b axis values (i32, not call indices), then
a * b cells (i32: the call each cell plays, one of the grid's children); Player_Adult's Condition_Frozen is the only one).
Asset param bit k is param define entry (user params count + k): 0 AssetName, 2 Eset, 12 Bone, 13 Scale,
14-16 PositionX..Z, 17-19 RotationX..Z. ResParam: type in the top byte (0 direct value index, 1 name offset), value
in the low 24 bits.
"""
import struct
import zlib

MAGIC = b'XLNK'
VERSION = 0x24
CALL = struct.Struct('<QHHiiIIIQQ')
NO_COND = 0xffffffff
CONTAINER = 0xffff
BLEND = 3
TRIG_SIZES = (16, 16, 40, 24, 32, 24)


class ELinkError(ValueError):
    pass


def _grid_cells(blob):
    """(first cell byte, cell count) of a grid (type 5) container's param; ELinkError when its size does not add up."""
    a, b = blob[38], blob[39]
    at = 40 + 4 * (a + b)
    if len(blob) != at + 4 * a * b:
        raise ELinkError('grid container of %d bytes, counts %d x %d' % (len(blob), a, b))
    return at, a * b


class Raw:
    """A ResParam given as its u32 (type << 24 | value), e.g. the BitFlag the game's assets carry: Raw(0x05000004)."""

    def __init__(self, value):
        self.value = value & 0xffffffff


def _cstr(b, off):
    e = b.index(b'\0', off)
    return b[off:e]


class User:
    def __init__(self, d, a, b):
        self.hdr = list(struct.unpack_from('<12I', d, a))
        trig = struct.unpack_from('<Q', d, a + 48)[0]
        nl = self.hdr[1] & 0xffff
        nc = self.hdr[2]
        p = a + 56
        self.locals = list(struct.unpack_from('<%dQ' % nl, d, p)); p += 8 * nl
        self.uparams = d[p:p + 16]; p += 16
        self.sid = list(struct.unpack_from('<%dH' % nc, d, p)); p += 2 * nc
        pad_end = a + ((p - a + 3) & ~3)
        if any(d[p:pad_end]):
            raise ELinkError('user at %#x: nonzero padding after the key order' % a)
        p = pad_end
        self.calls = [list(CALL.unpack_from(d, p + 48 * j)) for j in range(nc)]
        p += 48 * nc
        cbase = p
        offs = sorted(set(c[8] for c in self.calls if c[1] == CONTAINER))
        if offs and offs[0] != 0 or not offs and a + trig != cbase:
            raise ELinkError('user at %#x: container params do not start at the end of the calls' % a)
        bounds = offs + [a + trig - cbase]
        self.containers = {o: d[cbase + o:cbase + e] for o, e in zip(offs, bounds[1:])}
        q = a + trig
        self.trig = []
        for cnt, sz in zip(self.hdr[5:11], TRIG_SIZES):
            self.trig.append([bytearray(d[q + sz * k:q + sz * (k + 1)]) for k in range(cnt)])
            q += sz * cnt
        if q != b:
            raise ELinkError('user at %#x: %d bytes after the trigger table' % (a, b - q))

    def call_off_fields(self):
        """(record, byte offset) of every trigger field that names a call by offset from the calls' start."""
        for r in self.trig[2]:
            yield r, 8
        for r in self.trig[4]:
            yield r, 8
        for r in self.trig[5]:
            yield r, 8

    def write(self):
        nc = len(self.calls)
        self.hdr[2] = nc
        self.hdr[3] = sum(1 for c in self.calls if c[1] != CONTAINER)
        for k in range(6):
            self.hdr[5 + k] = len(self.trig[k])
        head = len(self.locals) * 8 + 16 + 2 * nc
        calls_at = (56 + head + 3) & ~3
        cblob = b''.join(self.containers[o] for o in sorted(self.containers))
        trig = calls_at + 48 * nc + len(cblob)
        out = bytearray(struct.pack('<12IQ', *self.hdr, trig))
        out += struct.pack('<%dQ' % len(self.locals), *self.locals)
        out += self.uparams
        out += struct.pack('<%dH' % nc, *self.sid)
        out += bytes(calls_at - len(out))
        for c in self.calls:
            out += CALL.pack(*c)
        out += cblob
        for recs in self.trig:
            for r in recs:
                out += r
        return bytes(out)


class ELink:
    def __init__(self, data):
        d = self.d = bytes(data)
        if d[:4] != MAGIC:
            raise ELinkError('not an XLNK file')
        h = self.h = list(struct.unpack_from('<24I', d, 0))
        if h[2] != VERSION:
            raise ELinkError('XLNK version %#x, this reader knows %#x' % (h[2], VERSION))
        if h[1] != len(d):
            raise ELinkError('data size %#x != file size %#x' % (h[1], len(d)))
        nu = h[18]
        self.hashes = list(struct.unpack_from('<%dI' % nu, d, 0x60))
        po = (0x60 + 4 * nu + 7) & ~7
        if any(d[0x60 + 4 * nu:po]):
            raise ELinkError('nonzero padding before the user positions')
        upos = struct.unpack_from('<%dQ' % nu, d, po)
        p = po + 8 * nu
        pdt_size = struct.unpack_from('<I', d, p)[0]
        self.pdt = d[p:p + pdt_size]
        self.n_user_params = struct.unpack_from('<I', d, p + 4)[0]
        p += pdt_size
        self.asset_params = []
        for _ in range(h[4]):
            m = struct.unpack_from('<Q', d, p)[0]
            n = bin(m).count('1')
            self.asset_params.append((m, list(struct.unpack_from('<%dI' % n, d, p + 8))))
            p += 8 + 4 * n
        if p != self._q(6):
            raise ELinkError('asset params end at %#x, trigger overwrite table at %#x' % (p, self._q(6)))
        self.to_params = []
        for _ in range(h[5]):
            m = struct.unpack_from('<I', d, p)[0]
            n = bin(m).count('1')
            self.to_params.append((m, list(struct.unpack_from('<%dI' % n, d, p + 4))))
            p += 4 + 4 * n
        if p != self._q(8):
            raise ELinkError('trigger overwrite params end at %#x, local property names at %#x' % (p, self._q(8)))
        n = 8 * h[10] + 8 * h[11]
        self.prop_names = d[p:p + n]; p += n
        self.direct = list(struct.unpack_from('<%dI' % h[12], d, p)); p += 4 * h[12]
        n = 8 * h[13] + 24 * h[14] + 8 * h[15]
        self.tables = d[p:p + n]; p += n
        if p != self._q(16):
            raise ELinkError('value tables end at %#x, user region at %#x' % (p, self._q(16)))
        cp, np_ = self._q(20), self._q(22)
        order = sorted(range(nu), key=lambda i: upos[i])
        if [upos[i] for i in order] != list(upos):
            raise ELinkError('users are not stored in table order')
        if nu and upos[0] != p:
            raise ELinkError('first user at %#x, user region at %#x' % (upos[0], p))
        ends = list(upos[1:]) + [cp]
        self.users = [User(d, a, b) for a, b in zip(upos, ends)]
        self.cond = d[cp:np_]
        self.names = bytearray(d[np_:])
        self._name_at = None

    def _q(self, i):
        return self.h[i] | self.h[i + 1] << 32

    # ---- names
    def name(self, off):
        return _cstr(self.names, off).decode('utf8', 'replace')

    def name_off(self, s, add=False):
        """Offset of string s in the name table; add=True appends it when missing."""
        if self._name_at is None:
            self._name_at = {}
            p = 0
            while p < len(self.names):
                e = self.names.index(b'\0', p)
                self._name_at.setdefault(bytes(self.names[p:e]), p)
                p = e + 1
        b = s.encode('utf8')
        if b in self._name_at:
            return self._name_at[b]
        if not add:
            raise KeyError(s)
        off = len(self.names)
        self.names += b + b'\0'
        self._name_at[b] = off
        return off

    def user(self, name):
        hsh = zlib.crc32(name.encode('utf8')) & 0xffffffff
        if hsh not in self.hashes:
            raise KeyError('no ELink user ' + name)
        return self.users[self.hashes.index(hsh)]

    def user_names(self):
        by = {}
        p = 0
        while p < len(self.names):
            e = self.names.index(b'\0', p)
            by.setdefault(zlib.crc32(bytes(self.names[p:e])) & 0xffffffff, bytes(self.names[p:e]).decode('utf8', 'replace'))
            p = e + 1
        return [by.get(x) for x in self.hashes]

    # ---- asset params
    def asset_param_offsets(self):
        out, p = [], 0
        for m, v in self.asset_params:
            out.append(p)
            p += 8 + 4 * len(v)
        return out

    def asset_param_at(self, off):
        n = len(self.asset_params)
        if getattr(self, '_ap_at', (None,))[0] != n:
            self._ap_at = (n, {o: i for i, o in enumerate(self.asset_param_offsets())})
        return self.asset_params[self._ap_at[1][off]]

    def define_names(self):
        sz, nup, nap, _, ntp = struct.unpack_from('<5I', self.pdt, 0)
        n = nup + nap + ntp
        strs = 0x18 + 24 * n
        out = []
        for i in range(n):
            nm, ty, dv = struct.unpack_from('<QQQ', self.pdt, 0x18 + 24 * i)
            out.append((_cstr(self.pdt, strs + nm).decode(), ty))
        return out

    def decode_asset(self, off):
        """{param name: value} of the asset param at offset off (strings and direct values decoded, others raw)."""
        m, vals = self.asset_param_at(off)
        defs = self.define_names()
        out = {}
        bits = [k for k in range(64) if m >> k & 1]
        for k, v in zip(bits, vals):
            nm, ty = defs[self.n_user_params + k]
            t, x = v >> 24, v & 0xffffff
            if t == 1:
                out[nm] = self.name(x)
            elif t == 0:
                raw = self.direct[x]
                out[nm] = struct.unpack('<f', struct.pack('<I', raw))[0] if ty == 1 else raw
            else:
                out[nm] = ('type%d' % t, x)
        return out

    def direct_index(self, raw):
        """Index of direct value raw (u32 bits), appended when the table has none."""
        if raw in self.direct:
            return self.direct.index(raw)
        self.direct.append(raw)
        return len(self.direct) - 1

    def add_asset_param(self, params):
        """params {define name: str | float | int}; returns the new param's offset from the asset table start."""
        defs = self.define_names()
        idx = {}
        for k in range(len(defs) - self.n_user_params):
            idx.setdefault(defs[self.n_user_params + k][0], k)
        entries = []
        for nm, val in params.items():
            k = idx[nm]
            ty = defs[self.n_user_params + k][1]
            if k >= 64:
                raise ELinkError('asset param %s is past the 64-bit mask' % nm)
            if isinstance(val, Raw):
                v = val.value
            elif ty == 4:
                off = self.name_off(val, add=True)
                if off >= 1 << 24:
                    raise ELinkError('name %s is past 24 bits of the name table' % val)
                v = 1 << 24 | off
            elif ty == 1:
                v = self.direct_index(struct.unpack('<I', struct.pack('<f', float(val)))[0])
            else:
                v = self.direct_index(int(val) & 0xffffffff)
            if not isinstance(val, Raw) and ty != 4 and v >= 1 << 24:
                raise ELinkError('direct value index of %s is past 24 bits' % nm)
            entries.append((k, v))
        entries.sort()
        m = 0
        for k, _ in entries:
            m |= 1 << k
        off = sum(8 + 4 * len(v) for _, v in self.asset_params)
        self.asset_params.append((m, [v for _, v in entries]))
        return off

    # ---- keys
    def keys(self, uname):
        """[(key name, asset id, flag, parent, param, cond)] of a user, in call order."""
        u = self.user(uname)
        return [(self.name(c[0]), c[1], c[2], c[4], c[8], c[9]) for c in u.calls]

    def add_blend_key(self, uname, key, leaves):
        """Adds key (a blend container: every leaf plays together) to user uname, with one leaf asset per entry of
        leaves ({define name: value}, AssetName required). The new root goes after the user's last root key, its
        leaves at the end of the calls; every call index, child range, key order entry and trigger call offset that
        moves is rewritten."""
        u = self.user(uname)
        if any(c[0] and self.name(c[0]) == key for c in u.calls):
            raise ELinkError('%s already has key %s' % (uname, key))
        for o, blob in u.containers.items():
            t = struct.unpack_from('<I', blob, 0)[0]
            if t not in (0, 1, 3, 5, 6):
                raise ELinkError('%s has a container of type %d; not edited' % (uname, t))
            if t == 5:
                _grid_cells(blob)
        if not leaves:
            raise ELinkError('a key needs at least one leaf')
        roots = [j for j, c in enumerate(u.calls) if c[4] < 0]
        r = (roots[-1] + 1) if roots else 0
        if any(c[4] < 0 for c in u.calls[r:]):
            raise ELinkError('%s: root keys are not all before the child keys' % uname)

        def mv(j):
            return j + 1 if j >= r else j
        for c in u.calls:
            if c[4] >= 0:
                c[4] = mv(c[4])
        for o, blob in list(u.containers.items()):
            b = bytearray(blob)
            s, e = struct.unpack_from('<ii', b, 4)
            if s >= 0:
                s = mv(s)
            if e >= 0:
                e = mv(e)
            struct.pack_into('<ii', b, 4, s, e)
            if b[0] == 5:   # (a grid's cells name its children by call index)
                at, n = _grid_cells(b)
                cells = struct.unpack_from('<%di' % n, b, at)
                struct.pack_into('<%di' % n, b, at, *[mv(x) if x >= 0 else x for x in cells])
            u.containers[o] = bytes(b)
        u.sid = [mv(j) for j in u.sid]
        for rec, at in u.call_off_fields():
            co = struct.unpack_from('<Q', rec, at)[0]
            if co // 48 >= r:
                struct.pack_into('<Q', rec, at, co + 48)
        nkey = self.name_off(key, add=True)
        coff = sum(len(b) for b in u.containers.values())
        root = [nkey, CONTAINER, 1, 1, -1, self._guid(uname, key), zlib.crc32(key.encode()) & 0xffffffff, 0,
                coff, NO_COND]
        u.calls.insert(r, root)
        first = len(u.calls)
        aid = sum(1 for c in u.calls if c[1] != CONTAINER)
        for i, leaf in enumerate(leaves):
            ln = '%s_%02d' % (key, i)
            leaf = dict(leaf)
            if leaf.get('AssetName') is None:
                leaf['AssetName'] = ln   # (the game's assets name their own key here)
            pos = self.add_asset_param(leaf)
            u.calls.append([self.name_off(ln, add=True), aid + i, 0, 1, r, self._guid(uname, ln),
                            zlib.crc32(ln.encode()) & 0xffffffff, 0, pos, NO_COND])
        u.containers[coff] = struct.pack('<4i', BLEND, first, len(u.calls) - 1, 0)
        # key order: by name bytes; existing order kept, new keys put after equal names
        nm = [bytes(_cstr(self.names, c[0])) for c in u.calls]
        sid = list(u.sid)
        for j in [r] + list(range(first, len(u.calls))):
            k = 0
            while k < len(sid) and nm[sid[k]] <= nm[j]:
                k += 1
            sid.insert(k, j)
        u.sid = sid

    def check(self):
        """Raises ELinkError where a user breaks a rule every user of the game's file keeps: key order is a
        permutation sorted by name, root keys come first, asset ids run 0.. in call order, a child of a random or
        blend container sits in its child range, a trigger names a call."""
        for ui, u in enumerate(self.users):
            nc = len(u.calls)
            where = 'user #%d (%#x)' % (ui, self.hashes[ui])
            if sorted(u.sid) != list(range(nc)):
                raise ELinkError(where + ': key order is not a permutation')
            nm = [bytes(_cstr(self.names, c[0])) for c in u.calls]
            if any(nm[u.sid[k]] > nm[u.sid[k + 1]] for k in range(nc - 1)):
                raise ELinkError(where + ': key order is not sorted by name')
            roots = [c[4] < 0 for c in u.calls]
            if roots != sorted(roots, reverse=True):
                raise ELinkError(where + ': a root key after a child key')
            aids = [c[1] for c in u.calls if c[1] != CONTAINER]
            if aids != list(range(len(aids))):
                raise ELinkError(where + ': asset ids out of call order')
            for j, c in enumerate(u.calls):
                if c[4] >= nc:
                    raise ELinkError(where + ': key %d has no parent %d' % (j, c[4]))
                if c[4] >= 0 and u.calls[c[4]][1] == CONTAINER:   # (2 keys of Player_Adult name an asset key)
                    p = u.calls[c[4]]
                    t, s, e = struct.unpack_from('<3i', u.containers[p[8]], 0)
                    if t in (1, 3) and not s <= j <= e:
                        raise ELinkError(where + ': key %d is outside its parent\'s child range' % j)
                if c[1] == CONTAINER and c[8] in u.containers and u.containers[c[8]][0] == 5:
                    blob = u.containers[c[8]]
                    s, e = struct.unpack_from('<2i', blob, 4)
                    at, n = _grid_cells(blob)
                    if any(x >= 0 and not s <= x <= e for x in struct.unpack_from('<%di' % n, blob, at)):
                        raise ELinkError(where + ': grid %d has a cell outside its child range' % j)
                if c[1] == CONTAINER and c[8] not in u.containers:
                    raise ELinkError(where + ': container %d has no param' % j)
                if c[6] != zlib.crc32(nm[j]) & 0xffffffff:
                    raise ELinkError(where + ': key %d name hash' % j)
            for rec, at in u.call_off_fields():
                co = struct.unpack_from('<Q', rec, at)[0]
                if co % 48 or co >= 48 * nc:
                    raise ELinkError(where + ': a trigger names no call')

    def tree(self, ui):
        """A user's keys by name, independent of where they sit: [(key, parent key, what it plays, condition)] in
        call order, and the keys its triggers name. Two files with equal trees play the same."""
        u = self.users[ui]
        nm = [self.name(c[0]) for c in u.calls]
        out = []
        for c in u.calls:
            if c[1] == CONTAINER:
                blob = u.containers[c[8]]
                t, s, e = struct.unpack_from('<3i', blob, 0)
                if t == 5:
                    at, n = _grid_cells(blob)
                    cells = struct.unpack_from('<%di' % n, blob, at)
                    what = ('grid', tuple(nm[s:e + 1]), blob[12:at], tuple(nm[x] if x >= 0 else x for x in cells))
                else:
                    what = ('container', t, tuple(nm[s:e + 1]) if s >= 0 else (s, e), blob[12:])
            else:
                what = ('asset', tuple(sorted((k, repr(v)) for k, v in self.decode_asset(c[8]).items())))
            out.append((self.name(c[0]), nm[c[4]] if c[4] >= 0 else None, what,
                        c[2], c[3], c[5], c[9]))
        trig = [nm[struct.unpack_from('<Q', r, at)[0] // 48] for r, at in u.call_off_fields()]
        return out, trig

    def _guid(self, uname, key):
        return zlib.crc32(('coop:%s:%s' % (uname, key)).encode('utf8')) & 0xffffffff

    # ---- write
    def write(self):
        nu = len(self.users)
        h = list(self.h)
        h[4] = len(self.asset_params)
        h[3] = sum(len(v) for _, v in self.asset_params)
        h[12] = len(self.direct)
        po = (0x60 + 4 * nu + 7) & ~7
        body = bytearray()
        p = po + 8 * nu
        body += self.pdt
        for m, v in self.asset_params:
            body += struct.pack('<Q%dI' % len(v), m, *v)
        to_pos = p + len(body)
        for m, v in self.to_params:
            body += struct.pack('<I%dI' % len(v), m, *v)
        lp_pos = p + len(body)
        body += self.prop_names
        body += struct.pack('<%dI' % len(self.direct), *self.direct)
        body += self.tables
        ex_pos = p + len(body)
        upos = []
        for u in self.users:
            upos.append(p + len(body))
            body += u.write()
        cp = p + len(body)
        body += self.cond
        np_ = p + len(body)
        body += self.names
        total = p + len(body)

        def put(i, v):
            h[i], h[i + 1] = v & 0xffffffff, v >> 32
        put(6, to_pos)
        put(8, lp_pos)
        put(16, ex_pos)
        put(20, cp)
        put(22, np_)
        h[1] = total
        out = bytearray(struct.pack('<24I', *h))
        out += struct.pack('<%dI' % nu, *self.hashes)
        out += bytes(po - len(out))
        out += struct.pack('<%dQ' % nu, *upos)
        out += body
        return bytes(out)
