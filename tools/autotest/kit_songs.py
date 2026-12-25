# SPDX-License-Identifier: GPL-3.0-or-later
"""`play_song`: an Ocarina song through the play-test bridge's pad, from the ONE key table (ocarina_notes.py: KEY_NOTE,
SONGS, keys(), SONG_HOLD, SONG_GAP; the keys were read from the game, never guessed).

The client is a playtest_client.Client (or a fake with `input(stick, buttons, frames)`, `step(frames)` and `state()`)."""
import re

import ocarina_notes as ON

OUT_FRAMES = 12     # D-pad Left held to take the ocarina out (Pair.ocarina_out: the same press)
OUT_SETTLE = 30     # frames run after it, for the ocarina to come up before the first note
TAIL_FRAMES = 60    # frames run after the last note: the game judges the song then
OUT_MAX = 240       # frames given to the ocarina to come out (Pair's OCARINA_PLAYS_FRAMES)
REOPEN_FRAMES = 90  # run after D-pad Left when the last song's session is still open
BOX_FRAMES = 8      # B held to close the first-use box (Pair.ocarina_out: the same press)
# the module's lines: the ocarina's own event, a note the game played, a song the game took (that one is written the
# first time only in a session of the ocarina; the game run of 2026-12-23 named it Melody_ForestMinuet)
FREE = re.compile(r"coop: event: the running event is our free Ocarina")
NOTE = re.compile(r"coop: ocarina note \d+ \(Ocarina_(\w+)\) sent")
SESSION = re.compile(r"coop: ocarina heard: session (open|closed)")   # coop_ocarina_sound.cpp Step
SONG = re.compile(r"coop: ocarina heard: our game started '(?:Melody|Ocarina)_(\w+)'")
MAX_TICKS = 600     # a note's hold or the gap between two, at most (frames)


def _ticks(v, key, default):
    if v is None:
        return default
    if isinstance(v, bool) or not isinstance(v, int) or not 1 <= v <= MAX_TICKS:
        raise ValueError("%s: a whole number of frames, 1 to %d" % (key, MAX_TICKS))
    return v


def _in_session(state):
    players = ((state or {}).get("coop") or {}).get("players") or []
    return any(p.get("state") == "connected" for p in players)


def play_song(client, song, take_out=True, hold=None, gap=None, new_lines=None):
    """Plays `song` (a key of ocarina_notes.SONGS). `take_out`: D-pad Left first (the ocarina must be held and Link must
    be free to play). Each note is its key held `hold` frames with `gap` frames between two notes.

    `new_lines()` gives the game's co-op log lines since its last call, the first time every line so far. With it, and
    with co-op connected (the module writes these lines only then), the notes wait until the module says that our Link
    plays: its last "session open" / "session closed" line is "open". When D-pad Left started the Ocarina's event and no
    such line came in OUT_MAX frames, the game's first-use "Ocarina Audio Input" box is taken to be up: B closes it
    (Pair.ocarina_out's proven press) and the line is waited for again. B is pressed in that one case only: never once
    the session was open (it stays open 12 s after playing, so a second song soon after gets no new line), never when
    the ocarina was taken out before this call, never with Link down. Without the log or a session nothing is checked,
    and `box` says so.

    Replies with the notes, the keys pressed, the frames run, `box` (closed, none, not checked), `heard` (the notes the
    game played, None when not checked), `song_heard` and the game's state after the song."""
    if song not in ON.SONGS:
        raise ValueError("song: one of %s" % " ".join(sorted(ON.SONGS)))
    hold = _ticks(hold, "hold", ON.SONG_HOLD)
    gap = _ticks(gap, "gap", ON.SONG_GAP)
    frames, state = 0, None
    before = client.state()
    checked = new_lines is not None and _in_session(before)
    box, heard, names, seen = "none" if checked else "not checked", [], [], []

    def run(n):
        nonlocal frames, state
        state = client.step(n)
        frames += n
        if checked:
            seen.extend(new_lines())

    def press(key, n):
        nonlocal frames
        client.input(None, [key], n)
        frames += n

    def wait_for(there):
        """Runs until there() or OUT_MAX frames; True: it is there."""
        end = frames + OUT_MAX
        while not there() and frames < end:
            run(OUT_SETTLE)
        return there()

    def session():
        """The last session line of `seen`: "open", "closed" or None."""
        last = [m.group(1) for m in map(SESSION.search, seen) if m]
        return last[-1] if last else None

    if checked:
        if before.get("life") == 0:
            raise ValueError("Link is down (life 0): he cannot play")
        seen.extend(new_lines())
        was_open = session() == "open"
        if not was_open:
            seen.clear()   # an old "closed" says nothing about this song
    if take_out:
        press("LEFT", OUT_FRAMES)
        mark = len(seen)
        run(OUT_SETTLE)
        if checked and not wait_for(lambda: any(FREE.search(ln) for ln in seen[mark:])):
            raise ValueError("no ocarina came out after D-pad Left (%d frames): Link must hold it and be free to "
                             "play (hands empty, no event); `take_out` false when it is out already" % frames)
        if checked and was_open:
            run(REOPEN_FRAMES)   # no new line tells when he plays
    if checked and not wait_for(lambda: session() == "open"):
        if not take_out or session():
            raise ValueError("our Link does not play the ocarina (no \"session open\" line in the log, or it closed "
                             "again): down, an enemy form, put away, or the first-use box is up; take a `screenshot`. "
                             "B was not pressed")
        press("B", BOX_FRAMES)
        if not wait_for(lambda: session() == "open"):
            raise ValueError("our Link does not play the ocarina, also after B for the first-use box: take a "
                             "`screenshot` to see what is up (no note was pressed)")
        box = "closed"
    if checked:
        run(OUT_SETTLE)
        seen.clear()
    keys = ON.keys(song)
    for i, key in enumerate(keys):
        press(key, hold)
        run(gap if i + 1 < len(keys) else TAIL_FRAMES)
    heard.extend(m.group(1) for m in map(NOTE.search, seen) if m)
    if heard == ON.SONGS[song]:   # the song's own sound comes after the game's "correct" jingle
        wait_for(lambda: any(m and m.group(1) == song for m in map(SONG.search, seen)))
    names.extend(m.group(1) for m in map(SONG.search, seen) if m)
    if checked and not heard:
        raise ValueError("no note heard: take a `screenshot` to see what is up (the song was not played)")
    out = {"song": song, "notes": list(ON.SONGS[song]), "keys": keys, "took_out": bool(take_out), "frames": frames,
           "box": box, "heard": heard if checked else None, "song_heard": song in names if checked else None,
           "state": state}
    if song in ON.WARP_SONGS:
        out["next"] = ("a warp song: when the game asks whether to go, answer it (`screenshot`, then `press` A on yes), "
                       "then `wait_until` scene_changed")
    return out
