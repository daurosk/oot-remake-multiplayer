# SPDX-License-Identifier: GPL-3.0-or-later
"""The game's own screens through the play-test bridge (docs/playtest.md, "screen"): `boot` takes a game from the title
to play by reading the state's `screen` member before each press (no sleeps, no blind presses), and `type_text` types
into the co-op field that has the keys (a name, a room, a password) through the bridge's `key` text.

The client is a playtest_client.Client (or a fake with `state()` and `input(stick, buttons, frames)` and `request`)."""
import time

# The screens boot presses A on, in the order the game shows them: the title (its first button: Continue), the save
# list (the focused save), the load question (its focused answer: Load), and a system question (the title's notices).
PRESS_ON = ("title", "load_list", "load_question", "system_window")
STEP_FRAMES = 10        # frames run between two looks when nothing is to be pressed (a screen opening, a load)
SAME_SCREEN_TRIES = 6   # A pressed this often on the same screen and focus with no change: stuck
SLOT_MOVE_TRIES = 3     # DOWN or UP pressed this often with the focus on the same button: the slot cannot be reached
BOOT_TIMEOUT_S = 100   # (under the 2 minutes a shell call often gets; `boot` again goes on from the screen it is on)


def screen_of(state):
    """The state's `screen` member ({} for a module without it)."""
    s = state.get("state") if isinstance(state.get("state"), dict) else state
    return s.get("screen") or {}


def in_play(state):
    """Link is in the game: the screen is the HUD's ("game") and the state has a position."""
    s = state.get("state") if isinstance(state.get("state"), dict) else state
    return screen_of(s).get("name") == "game" and s.get("pos") is not None


def boot(client, slot=None, timeout_s=BOOT_TIMEOUT_S, clock=time.monotonic):
    """From the title to play. On each look: in play, done; on a screen of PRESS_ON with its focus ready, A (on the save
    list, `slot` first); otherwise let STEP_FRAMES frames run. Stops with
    `stuck` when A on one screen and focus changes nothing SAME_SCREEN_TRIES times, and with `timeout`.
    Returns {"ok", "why", "steps": [[screen, focused, did], ...] (the last 30), "state"}."""
    if slot is not None and (not isinstance(slot, int) or slot < 0 or slot > 99):
        raise ValueError("slot: the save list's place counted from the newest save, 0 the newest (0 to 99)")
    end = clock() + float(timeout_s)
    steps, same, last = [], 0, None
    top = want = None   # the list's focus when it first showed (the newest save), and the focused_index `slot` means
    st = client.state()
    while True:
        scr = screen_of(st)
        name, focused = scr.get("name"), scr.get("focused")
        if in_play(st):
            return {"ok": True, "why": "in play", "steps": steps[-30:], "state": st}
        if not scr and "screen" not in (st.get("state") if isinstance(st.get("state"), dict) else st):
            return {"ok": False, "why": "this module's state has no `screen` member (an older build)", "steps": steps,
                    "state": st}
        if clock() > end:
            return {"ok": False, "why": "timeout on screen %s (focused %s): `boot` again goes on from here (a longer "
                    "`timeout_s` needs a longer limit on the calling shell too)%s" % (name, focused, "; with a `slot`, "
                    "first B back to the title" if slot is not None and name == "load_list" else ""),
                    "steps": steps[-30:], "state": st}
        did = "wait"
        if name in PRESS_ON and scr.get("ready"):
            index = scr.get("focused_index")
            if name == "load_list" and slot is not None and index is not None and top is None:
                # The list opens on the newest save and focused_index counts DOWN from it (NEXT89: DOWN lowers it, the
                # newest save is the highest index), so slot k is the index k below where the list opened.
                top, want = index, index - slot
            if name == "load_list" and slot is not None and index is None:
                did = "wait"   # (the focus is not in the list yet: never A on a save other than `slot`)
            elif name == "load_list" and want is not None and index is not None and index != want:
                if want < 0 or (last and len(last) == 4 and last[3] == "DOWN" and index > last[2]):
                    return {"ok": False, "why": "slot %d is past the end of the save list (the focus wrapped round at index "
                            "%s; the newest save was index %s)" % (slot, index, top), "steps": steps[-30:], "state": st}
                did = "DOWN" if index > want else "UP"
                key = (name, focused, index, did)   # the same focus after a DOWN or UP: the list does not take it
                same = same + 1 if key == last else 1
                last = key
                if same > SLOT_MOVE_TRIES:
                    return {"ok": False, "why": "the save list's focus does not follow %s (focused %s, index %s, index %s "
                            "wanted): the slot cannot be picked from here; boot with no slot (the focused save) or "
                            "choose it by hand" % (did, focused, index, want), "steps": steps[-30:], "state": st}
            else:
                did = "A"
                key = (name, focused, index)
                same = same + 1 if key == last else 1
                last = key
                if same > SAME_SCREEN_TRIES:
                    return {"ok": False, "why": "stuck: A on %s (focused %s) changed nothing %d times"
                            % (name, focused, SAME_SCREEN_TRIES), "steps": steps[-30:], "state": st}
        steps.append([name, focused, did])
        if did == "wait":
            client.step(STEP_FRAMES)
            st = client.state()
        else:
            # a press of 2 frames, then a few frames for the screen to take it (the reply's state is from before)
            client.input(None, [did], 2)
            client.step(STEP_FRAMES)
            st = client.state()


def type_text(client, text, enter=False):
    """Types `text` (1 to 64 printable ASCII characters) into the co-op field that has the keys, then Enter when asked.
    Refused when no field took it (`taken` 0: open the field first, e.g. Settings > Your name > A)."""
    if not isinstance(text, str) or not 1 <= len(text) <= 64 or not all(" " <= ch <= "~" for ch in text):
        raise ValueError("text: 1 to 64 printable ASCII characters")
    r = client.request("key", text=text)
    out = {"text": text, "taken": r.get("taken", 0)}
    if not out["taken"]:
        raise ValueError("no co-op field took the text (taken 0): open a field first (its row, then A)")
    if enter:
        out["enter"] = client.request("key", key="Enter").get("taken")
    st = client.state()
    s = st.get("state") if isinstance(st.get("state"), dict) else st
    menu = (s.get("menu") or {}).get("minus") or {}
    out["typed_chars"] = menu.get("typed_chars")
    out["screen"] = screen_of(s)
    return out
