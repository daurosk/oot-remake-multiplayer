"""Multiplayer > Join a game, driven the way a player drives it (tooling-live-kit-reach-0145).

ingame-proofs-0144-17/-18 joined the guest by LICHII_COOP_SERVER only ("menu Join not drivable, bridge keys lack . : -"),
so the Join page was on the owner's hand list every rc. This opens co-op's Join page (the bridge's `act menu open
join`, as its row's A does), then only presses and typing a player makes: "Type an address" with A, the room, address
or invite code typed into "Type a room or address" (the bridge's `key` `text`: the window's characters, so '.', ':'
and '-' too; Enter ends it), the port and the join password the same way when given, then "Join" with A
(hookshot/src/coop_pause_menu.cpp Menu::JoinFormLines; rows read from the bridge's state menu.coop, docs/playtest.md).

    python -I tools/autotest/live.py join --session S B 127.0.0.1:27510 --password pw

Nothing is logged with the password in it: the steps say how many characters were typed. A step that does not come
(the page, the row, the typing) raises JoinError naming what the menu showed instead.
"""
import time

import playtest_client as pc

JOIN_PAGE = "join"                  # coop_pause_menu.cpp PageWord(Page::kJoin)
ADDRESS_PAGE = "address"            # PageWord(Page::kAddress): Join a game > Type an address
ROW_TYPE_ADDRESS = "Type an address"          # the Join page's row (Act::kOpenAddress)
ROW_ADDRESS = "Type a room or address"        # the address page's field (Act::kJoinIp)
ROW_PORT = "Port"
ROW_PASSWORD = "Password"
ROW_JOIN = "Join"
PRESS_FRAMES = 8      # a press held 8 frames (test_menu_pages PRESS)
GAP_S = 0.5           # after a press: the page's next tick (kTapGapMs 400)
WAIT_TRIES = 20       # state reads (GAP_S apart) for a page, a row or the typing to come
MOST_STEPS = 16       # Up/Down presses to reach a row
MAX_TEXT = 64         # the bridge's `key` `text`: 1 to 64 printable ASCII characters


class JoinError(Exception):
    pass


def coop_menu(state):
    """state.menu.coop of a state reply (the Multiplayer tab's page, rows, focused row, typing)."""
    s = pc.game_of(state or {})
    return ((s.get("menu") or {}).get("coop") or {})


def check_text(what, text, digits=False):
    if not isinstance(text, str) or not 1 <= len(text) <= MAX_TEXT or not all("!" <= ch <= "~" for ch in text):
        raise JoinError("%s: 1 to %d printable characters, no space" % (what, MAX_TEXT))
    if digits and not text.isdigit():
        raise JoinError("%s: digits only" % what)


class Driver:
    def __init__(self, client, sleep=time.sleep):
        self.c = client
        self.sleep = sleep
        self.steps = []

    def say(self, text):
        self.steps.append(text)

    def menu(self):
        try:
            return coop_menu(self.c.state())
        finally:
            self.c.resume()   # (a state read may leave the game held: it runs again)

    def until(self, what, test):
        m = {}
        for _ in range(WAIT_TRIES):
            m = self.menu()
            if test(m):
                return m
            self.sleep(GAP_S)
        raise JoinError("%s did not come: the menu shows page %r, rows %s, focused %r, typing %r" % (
            what, m.get("page"), [r.get("name") for r in m.get("rows") or []], m.get("focused_name"), m.get("typing")))

    def press(self, button):
        self.c.input(buttons=[button], frames=PRESS_FRAMES)
        self.c.resume()
        self.sleep(GAP_S)

    def focus(self, name):
        """The page's focus on row `name` with Up and Down, as a pad does; the row must be usable (not fixed)."""
        for _ in range(MOST_STEPS + 1):
            m = self.menu()
            rows = [r.get("name") for r in m.get("rows") or []]
            if name not in rows:
                raise JoinError("no row %r on page %r (rows %s)" % (name, m.get("page"), rows))
            if m.get("focused_name") == name:
                row = (m.get("rows") or [])[rows.index(name)]
                if row.get("fixed"):
                    raise JoinError("row %r cannot be used now (fixed) on page %r" % (name, m.get("page")))
                return
            at = m.get("focused")
            self.press("DOWN" if at is None or at < rows.index(name) else "UP")
        raise JoinError("row %r not reached in %d presses" % (name, MOST_STEPS))

    def type_field(self, row, text, shown):
        """Row `row`'s field: A starts the typing, the text typed as the window hands it, Enter keeps it."""
        self.focus(row)
        self.press("A")
        self.until("typing in %r (state menu.coop.typing)" % row, lambda m: m.get("typing"))
        r = self.c.request("key", text=text)
        taken = int(r.get("taken") or 0)
        if taken != len(text):
            raise JoinError("%r took %d of the %d characters typed" % (row, taken, len(text)))
        self.c.request("key", key="Enter")
        self.until("the end of the typing in %r" % row, lambda m: not m.get("typing"))
        self.say("%s: typed %s, Enter" % (row, shown))


def drive(client, target, password=None, port=None, sleep=time.sleep):
    """Joins `target` (a room name, an address with or without :port, or an invite code) from co-op's Join page.
    Returns {"ok": True, "steps": [...], "page": the page after Join}; JoinError when a step does not come."""
    check_text("target", target)
    if password is not None:
        check_text("password", password)
    if port is not None:
        check_text("port", str(port), digits=True)
    d = Driver(client, sleep)
    d.c.act("menu open %s" % JOIN_PAGE)
    d.c.resume()
    d.until("co-op's Join page (state menu.coop.page %r)" % JOIN_PAGE, lambda m: m.get("page") == JOIN_PAGE)
    d.say("Join a game: page open")
    d.focus(ROW_TYPE_ADDRESS)
    d.press("A")
    d.until("the Type an address page (%r)" % ADDRESS_PAGE, lambda m: m.get("page") == ADDRESS_PAGE)
    d.say("%s: A" % ROW_TYPE_ADDRESS)
    d.type_field(ROW_ADDRESS, target, repr(target))
    if port is not None:
        d.type_field(ROW_PORT, str(port), repr(str(port)))
    if password is not None:
        d.type_field(ROW_PASSWORD, password, "%d characters" % len(password))
    d.focus(ROW_JOIN)
    d.press("A")
    d.say("%s: A" % ROW_JOIN)
    m = d.menu()
    return {"ok": True, "steps": d.steps, "page": m.get("page")}
