"""Paths past Windows' 260-character limit (player row 437).

Windows' file calls refuse a path of 260 characters or more unless it is written in the extended form
`\\\\?\\C:\\...` (or the PC has long paths turned on, which most do not). A kit unpacked a few folders deep
(C:\\Users\\<name>\\Downloads\\Squadala-v0.13.0-windows\\Squadala-v0.13.0\\) put the puppet pack's longest file,
native_copy.NATIVE_DEATH_TABLE, at 257 characters and its `.tmp` at 261: the pack was not made (FileNotFoundError).

- `os_path(p)`: the form to hand to open / os.makedirs / os.replace ...: `p` itself while it is short (so nothing
  changes for the usual kit), the extended form once it is near the limit. An extended path takes no `/`, `.` or
  `..`: os.path.abspath turns them into plain `\\` parts first. Elsewhere than Windows: `p` itself.
- The game cannot read past it either: Longshot's host/mods.c (v3.2.0) indexes every mod file into `char[MAX_PATH]`
  buffers with FindFirstFileA, so a pack file whose full path is longer than GAME_MAX characters is cut short and
  never served. `too_long(p)` says so (Windows only: the Linux host's MAX_PATH is 4096), and `move_hint` is the
  plain line the kit prints: move the folder somewhere shorter.
"""
import os

DIR_MAX = 247      # (a folder: CreateDirectory takes at most 248 with its 0; PowerShell 5.1 removes none past it either)
GAME_MAX = 259     # (MAX_PATH 260 with its 0: Longshot host/mods.c index_romfs `char host[MAX_PATH]`)
EXTEND_AT = 240    # (os.makedirs' folders may be at most 248; the extended form from here on, as Longshot's nn_fs.c)
PREFIX = "\\\\?\\"
UNC_PREFIX = "\\\\?\\UNC\\"
WINDOWS = os.name == "nt"


def os_path(path, windows=None, always=False):
    """`path` as Windows' file calls take it past 260 characters (module doc); unchanged when short or not Windows.
    `always`: the extended form however short (a folder walked down into longer paths: os.walk)."""
    if not (WINDOWS if windows is None else windows) or not isinstance(path, str):
        return path
    if path.startswith(PREFIX) or path.startswith("\\\\.\\"):
        return path
    full = os.path.abspath(path)
    if len(full) < EXTEND_AT and not always:
        return path
    if full.startswith("\\\\"):   # (\\server\share\... -> \\?\UNC\server\share\...)
        return UNC_PREFIX + full[2:]
    return PREFIX + full


def plain(path):
    """`path` without the extended prefix, for what a player reads."""
    if isinstance(path, str):
        if path.startswith(UNC_PREFIX):
            return "\\\\" + path[len(UNC_PREFIX):]
        if path.startswith(PREFIX):
            return path[len(PREFIX):]
    return path


def full_length(path):
    """How many characters `path` is as the game names it: its whole (absolute) path."""
    return len(os.path.abspath(plain(path)))


def too_long(path, windows=None):
    """Whether the game cannot read a mod file here (module doc: longer than GAME_MAX, on Windows)."""
    return (WINDOWS if windows is None else windows) and full_length(path) > GAME_MAX


def move_hint(path, windows=None):
    """The plain line for a pack file the game cannot read at `path`: by how much the folder is too deep, and what
    to do. "" when it fits."""
    if not too_long(path, windows):
        return ""
    over = full_length(path) - GAME_MAX
    return (f"the Squadala folder is too deep for the game: {plain(os.path.abspath(plain(path)))} is "
            f"{full_length(path)} characters, Windows games read at most {GAME_MAX}. Move the Squadala folder "
            f"somewhere shorter (at least {over} characters shorter, for example C:\\Squadala) and start it again.")


def long_files(root, windows=None):
    """Every file under `root` the game cannot read (too_long), longest first."""
    if not (WINDOWS if windows is None else windows):
        return []
    out = []
    for d, _dirs, names in os.walk(os_path(root, windows, always=True)):
        for n in names:
            p = plain(os.path.join(d, n))
            if too_long(p, windows):
                out.append(p)
    return sorted(out, key=lambda p: (-len(p), p))


def drop_long(root, windows=None):
    """Removes every file under `root` past GAME_MAX and then every folder past DIR_MAX left empty: a failed pack leaves
    nothing the kit's PowerShell 5.1 (Remove-Item, no long paths) cannot remove (review-fix-longpath-437: the partial
    pack stayed and the kept pack was moved inside it). Returns how many files went."""
    if not (WINDOWS if windows is None else windows) or not os.path.isdir(os_path(root, windows, always=True)):
        return 0
    gone = 0
    for d, _dirs, names in os.walk(os_path(root, windows, always=True), topdown=False):
        for n in names:
            if too_long(os.path.join(d, n), windows):
                try:
                    os.remove(os.path.join(d, n))
                    gone += 1
                except OSError:
                    pass
        if full_length(d) > DIR_MAX:
            try:
                os.rmdir(d)   # (only when empty)
            except OSError:
                pass
    return gone
