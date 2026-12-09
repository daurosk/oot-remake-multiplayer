# SPDX-License-Identifier: GPL-3.0-or-later
"""`play_song`: an Ocarina song through the play-test bridge's pad, from the ONE key table (ocarina_notes.py: KEY_NOTE,
SONGS, keys(), SONG_HOLD, SONG_GAP; the keys were read from the game, never guessed).

The client is a playtest_client.Client (or a fake with `input(stick, buttons, frames)` and `step(frames)`)."""
import ocarina_notes as ON

OUT_FRAMES = 12     # D-pad Left held to take the ocarina out (Pair.ocarina_out: the same press)
OUT_SETTLE = 30     # frames run after it, for the ocarina to come up before the first note
TAIL_FRAMES = 60    # frames run after the last note: the game judges the song then
MAX_TICKS = 600     # a note's hold or the gap between two, at most (frames)


def _ticks(v, key, default):
    if v is None:
        return default
    if isinstance(v, bool) or not isinstance(v, int) or not 1 <= v <= MAX_TICKS:
        raise ValueError("%s: a whole number of frames, 1 to %d" % (key, MAX_TICKS))
    return v


def play_song(client, song, take_out=True, hold=None, gap=None):
    """Plays `song` (a key of ocarina_notes.SONGS). `take_out`: D-pad Left first (the ocarina must be held and Link must
    be free to play; no ocarina out is not checked here: `look` and the state's event say). Each note is its key held
    `hold` frames with `gap` frames between two notes. Replies with the notes, the keys pressed, the frames run and the
    game's state after the song."""
    if song not in ON.SONGS:
        raise ValueError("song: one of %s" % " ".join(sorted(ON.SONGS)))
    hold = _ticks(hold, "hold", ON.SONG_HOLD)
    gap = _ticks(gap, "gap", ON.SONG_GAP)
    frames = 0
    if take_out:
        client.input(None, ["LEFT"], OUT_FRAMES)
        client.step(OUT_SETTLE)
        frames += OUT_FRAMES + OUT_SETTLE
    keys = ON.keys(song)
    for i, key in enumerate(keys):
        if i:
            client.step(gap)
            frames += gap
        client.input(None, [key], hold)
        frames += hold
    state = client.step(TAIL_FRAMES)
    frames += TAIL_FRAMES
    return {"song": song, "notes": list(ON.SONGS[song]), "keys": keys, "took_out": bool(take_out), "frames": frames,
            "state": state}
