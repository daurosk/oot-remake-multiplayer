"""The co-op version text in a built module or server, read and re-stamped with no compile (row dev-speed-11).

cmake/coop_version.cmake writes it into one generated file, version.cpp, as a fixed slot (coop/version.hpp): the marker
"@@COOP-VERSION-SLOT@@", then the text, NUL-padded to kVersionSlotBytes. The module and the server read it at run time
(coop::version_text(): the log's "coop: build ...", HELLO's build_id whose release the server compares, coop_server
--version). tools/dev/kit.ps1 -Tag re-stamps it in the Windows outputs of build-dev and in the Linux artifact of the dev
Build, so a release kit says its tag with no second build.

    python tools/dev/version_slot.py read FILE            # prints the text
    python tools/dev/version_slot.py stamp FILE TEXT [--out OUT]
Exit: 0 ok, 1 no slot / two slots / bad text, 2 usage.
"""
import argparse
import re
import sys

MARKER = b"@@COOP-VERSION-SLOT@@"   # coop/version.hpp kVersionMarkerBytes = 21
SLOT_BYTES = 128                     # coop/version.hpp kVersionSlotBytes
ROOM = SLOT_BYTES - len(MARKER) - 1  # the text, then at least one NUL
TEXT = re.compile(r"^[A-Za-z0-9._+-]{1,%d}$" % ROOM)   # what cmake/coop_version.cmake lets through


class SlotError(Exception):
    pass


def find(data):
    """The offset of the one slot's text in data; SlotError for none or more than one."""
    at = data.find(MARKER)
    if at < 0:
        raise SlotError("no co-op version slot (built before row dev-speed-11, or not the module or the server)")
    if data.find(MARKER, at + 1) >= 0:
        raise SlotError("more than one co-op version slot")
    start = at + len(MARKER)
    if start + ROOM + 1 > len(data):
        raise SlotError("the co-op version slot runs past the end of the file")
    return start


def read_bytes(data):
    start = find(data)
    end = data.index(b"\0", start, start + ROOM + 1)
    return data[start:end].decode("ascii")


def stamp_bytes(data, text):
    if not TEXT.match(text):
        raise SlotError("version text %r: 1-%d of A-Z a-z 0-9 . _ + -" % (text, ROOM))
    start = find(data)
    out = bytearray(data)
    out[start:start + ROOM + 1] = text.encode("ascii").ljust(ROOM + 1, b"\0")
    return bytes(out)


def read(path):
    with open(path, "rb") as f:
        return read_bytes(f.read())


def stamp(path, text, out=None):
    with open(path, "rb") as f:
        data = stamp_bytes(f.read(), text)
    with open(out or path, "wb") as f:
        f.write(data)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("read"); s.add_argument("file")
    s = sub.add_parser("stamp"); s.add_argument("file"); s.add_argument("text"); s.add_argument("--out")
    a = ap.parse_args(argv)
    try:
        if a.cmd == "read":
            print(read(a.file))
        else:
            stamp(a.file, a.text, a.out)
            print(read(a.out or a.file))
    except (OSError, SlotError) as e:
        print("version_slot: %s: %s" % (a.file, e), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
