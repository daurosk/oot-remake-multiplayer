# SPDX-License-Identifier: GPL-3.0-or-later
"""`menu_row`: moves the focus of co-op's open menu to a row by its name and picks it, with the pad, as a player does."""
MOVE_FRAMES = 6   # after a press: the focus has moved and the next press is a new one


def _find(rows, name):
    want = name.strip().lower()
    names = [str(r.get("name", "")).strip().lower() for r in rows]
    hits = [i for i, n in enumerate(names) if n == want] or [i for i, n in enumerate(names) if want and want in n]
    if len(hits) != 1 or rows[hits[0]].get("kind") in ("heading", "note"):
        raise ValueError("menu_row: %s row `%s`; the rows: %s" % (
            "more than one" if len(hits) > 1 else "no", name,
            ", ".join("`%s`" % r.get("name") for r in rows if r.get("kind") not in ("heading", "note"))))
    return hits[0]


def _coop(client):
    menu = client.state().get("coop") or {}
    if not menu.get("open"):
        raise ValueError("menu_row: co-op's menu is not open (`menu open main` shows it, or press MINUS)")
    return menu


def pick(client, name, press=True):
    """{"row", "page", "picked"}; ValueError when the menu is shut, the row is not there or the focus does not reach it."""
    if not isinstance(name, str) or not name.strip():
        raise ValueError("menu_row: `row` is the row's name, as get_state's `coop.rows` has it")
    menu = _coop(client)
    rows = menu.get("rows") or []
    want = _find(rows, name)
    row, page = rows[want], menu.get("page")
    if row.get("fixed"):
        raise ValueError("menu_row: `%s` cannot be used now (greyed out)" % row.get("name"))
    for _ in range(2 * len(rows) + 2):
        at = menu.get("focused")
        if at == want:
            break
        client.input(None, ["UP" if isinstance(at, int) and at > want else "DOWN"], 2)
        client.step(MOVE_FRAMES)
        menu = _coop(client)
        rows = menu.get("rows") or []
        want = _find(rows, name)
    else:
        raise ValueError("menu_row: the focus did not reach `%s` (it is on `%s`): does the menu take the pad? "
                         "get_state's `coop.typing` true means a field is being typed into"
                         % (row.get("name"), menu.get("focused_name")))
    if press:
        client.input(None, ["A"], 2)
        client.step(MOVE_FRAMES)
    now = client.state().get("coop") or {}
    return {"row": row.get("name"), "page": page, "picked": bool(press),
            "now": {"open": bool(now.get("open")), "page": now.get("page"), "focused": now.get("focused_name")}}
