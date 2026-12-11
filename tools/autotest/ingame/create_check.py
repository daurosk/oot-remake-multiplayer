"""The rc smoke's create check (smoke-drop-check, B #203 11:35): reads one game's module log (game-out-X.txt) for the
co-op creates of the session: every Coop* create the GAME dropped or failed, every create timeout that never recovered,
and whether the other player's native copy (the game's own Player, CoopNative_<Age>) was made where the session's own
settings say it is used.

Why: the rc17d smoke (rc0121-01f02fcc0-smoke) PASSED 6/6 while no session of that build showed the native Link: the
smoke games made only CoopPuppet_Child_<Colour>_Carry_Pvp (game-out-A.txt :5282), and the rc17b shot tour's game A had
all 15 CoopNative creates dropped by the game (rc17b-hand-shots/session/game-out-A.txt :11985 .. :18651, state 4: the
pack's ModelInfo entry sized file + 4 KB, forms-pick-342 a81dea3fc). Nothing in the smoke read those lines.

Sources of every line (worker-rules "no guessed values"; all in game-out-X.txt as '[hos <thread>] <line>'):
- PUPPET_CREATE 'coop: puppet: P<n>: create <Actor> requested': lichii/hook/coop_puppet.cpp (Director, its Say adds
  'coop: puppet: ', :188); the fairy director's lines say 'fairy coop: puppet: ' (rc17d game-out-A.txt :5283).
- PUPPET_DROP 'P<n>: request <hex> dropped (state 4)': coop_puppet.cpp Pending::drop (:1006); its late twin
  'P<n>: late request <hex> dropped (state 4)' (:1022). Neither names the actor: it is the slot's last create.
- PUPPET_MADE 'P<n> <Actor> spawned after <ms> ms': coop_puppet.cpp :618.
- PUPPET_TIMEOUT 'P<n> <Actor> not spawned after <ms> ms': coop_puppet.cpp :629 (retried 5 s later: a timeout is only a
  failure while no later create of the same slot and actor was made). PUPPET_LATE '... late request <hex> (<Actor>)
  landed': :1026 (the timed-out create came after all).
- SPAWN_DROP 'coop: spawn: <Actor>: request dropped': lichii/hook/coop_spawn.cpp :1393 (Director::Say adds 'spawn: ',
  :1169; the module log adds 'coop: ', rc17b game-out-A.txt 'coop: spawn: CoopShotTrail_Seed: request dropped').
  SPAWN_FAILED '<Actor>: create failed (state <n>)': :1909. SPAWN_TIMEOUT '<Actor>: create timed out': :1915.
  SPAWN_MADE '<Actor>: copy <k> is actor <hex>': :1383.
- NATIVE_ON: the settings line of lichii/hook/coop_puppet_config.cpp :84 ('coop: puppets on, actor by age, native player:
  ...', only when the native player is on and no fixed actor) and the input wraps line of
  lichii/hook/coop_native_player_game.cpp ('coop: native player: this game has the input wraps', rc17d A :705).
- PvP (B #203 11:52, with native-pvp-0130): a PvP copy is the native copy too (CoopNative_<Age>_Pvp), so PvP on
  (the default since 024be2c80) no longer exempts a game: the native copy is expected with PvP on or off. Made =
  any CoopNative_* actor (NATIVE_ACTOR), the _Pvp one included. (Before: Planner::NativeKept, coop_puppet.cpp :4193,
  gave a PvP copy the plain _Pvp puppet and the rc17d smoke made no native copy at all.)
- NATIVE_FALLBACK: test_smoke.NATIVE_FALLBACKS' lines (the module said it uses the plain puppet): test_native_player
  FAILs on them; here the native copy is then not expected (one FAIL, one reason).
"""
import re

PUPPET = r"(?P<fairy>fairy )?coop: puppet: P(?P<n>\d+)"
PUPPET_CREATE = re.compile(PUPPET + r": create (?P<actor>\S+) requested")
PUPPET_DROP = re.compile(PUPPET + r": (?P<late>late )?request (?P<req>0x[0-9a-fA-F]+) dropped \(state 4\)")
PUPPET_MADE = re.compile(PUPPET + r" (?P<actor>\S+) spawned after \d+ ms")
PUPPET_TIMEOUT = re.compile(PUPPET + r" (?P<actor>\S+) not spawned after \d+ ms")
PUPPET_LATE = re.compile(PUPPET + r": late request 0x[0-9a-fA-F]+ \((?P<actor>\S+)\) landed")
SPAWN = r"coop: spawn: (?P<actor>Coop\S*?): "
SPAWN_DROP = re.compile(SPAWN + r"request dropped")
SPAWN_FAILED = re.compile(SPAWN + r"create failed \(state (?P<state>\d+)\)")
SPAWN_TIMEOUT = re.compile(SPAWN + r"create timed out")
# design-copy-giveup-retry-0141: a request the game is still loading is waited on (never "timed out"); one that never
# lands is pending as a timeout is (coop_spawn.cpp NewFrame, case A: '<Actor>: copy <k> still loading after <n> s').
SPAWN_LOADING = re.compile(SPAWN + r"copy \d+ still loading after")
SPAWN_MADE = re.compile(SPAWN + r"copy \d+ is actor")
NATIVE_SETTINGS = re.compile(r"coop: puppets on, actor by age, native player: ")
NATIVE_WRAPS = re.compile(r"coop: native player: this game has the input wraps")
NATIVE_FALLBACK = re.compile(r"coop: native player: (?:this game has no input wraps|P\d+'s real Player|"
                             r"the puppet pack has no CoopNative copies)")
NATIVE_ACTOR = re.compile(r"^CoopNative_")


def coop(actor):
    return actor is not None and actor.startswith("Coop")


def read(lines):
    """One game's log lines -> {'drops': [...], 'pending': [...], 'native_made': [actor, ...], 'native_expected': bool,
    'native_why': str}. drops = every Coop* create the game dropped or failed (each a text with the line); pending = Coop*
    create timeouts no later create of the same slot/actor made (each a text)."""
    last = {}            # (fairy, P) -> the actor of that slot's last create
    drops, native_made = [], []
    waiting = {}         # (kind, slot, actor) -> the timeout line not yet followed by a made line
    settings = wraps = fallback = False
    for ln in lines:
        m = PUPPET_CREATE.search(ln)
        if m:
            last[(m.group("fairy"), m.group("n"))] = m.group("actor")
            continue
        m = PUPPET_DROP.search(ln)
        if m:
            actor = last.get((m.group("fairy"), m.group("n")))
            if coop(actor):
                drops.append("P%s %s: %srequest dropped by the game (state 4): %s" % (
                    m.group("n"), actor, m.group("late") or "", ln.strip()[:160]))
            continue
        m = PUPPET_MADE.search(ln) or PUPPET_LATE.search(ln)
        if m:
            waiting.pop(("puppet", (m.group("fairy"), m.group("n")), m.group("actor")), None)
            if NATIVE_ACTOR.search(m.group("actor")):
                native_made.append("P%s %s" % (m.group("n"), m.group("actor")))
            continue
        m = PUPPET_TIMEOUT.search(ln)
        if m:
            if coop(m.group("actor")):
                waiting[("puppet", (m.group("fairy"), m.group("n")), m.group("actor"))] = ln.strip()[:160]
            continue
        m = SPAWN_DROP.search(ln)
        if m:
            drops.append("%s: request dropped by the game: %s" % (m.group("actor"), ln.strip()[:160]))
            continue
        m = SPAWN_FAILED.search(ln)
        if m:
            drops.append("%s: create failed (state %s): %s" % (m.group("actor"), m.group("state"), ln.strip()[:160]))
            continue
        m = SPAWN_TIMEOUT.search(ln) or SPAWN_LOADING.search(ln)
        if m:
            waiting[("spawn", None, m.group("actor"))] = ln.strip()[:160]
            continue
        m = SPAWN_MADE.search(ln)
        if m:
            waiting.pop(("spawn", None, m.group("actor")), None)
            continue
        if NATIVE_SETTINGS.search(ln):
            settings = True
        elif NATIVE_WRAPS.search(ln):
            wraps = True
        elif NATIVE_FALLBACK.search(ln):
            fallback = True
    if not (settings and wraps):
        expected, why = False, "the native player is not on in this game (no %s line)" % (
            "'native player: ... input wraps'" if settings else "'puppets on, actor by age, native player:'")
    elif fallback:
        expected, why = False, "the module fell back to the plain puppet (test_native_player's FAIL)"
    else:
        expected, why = True, "native player on, no fallback (PvP on or off: its copy is CoopNative_<Age>_Pvp)"
    return {"drops": drops, "pending": sorted(waiting.values()), "native_made": native_made,
            "native_expected": expected, "native_why": why}


def problems(name, r, native=True):
    """The FAIL texts of one game's read() (empty = clean). native=False: the native copy is not asked for (a wait)."""
    out = ["%s: %s" % (name, d) for d in r["drops"]]
    out += ["%s: a create timed out and was never made: %s" % (name, p) for p in r["pending"]]
    if native and r["native_expected"] and not r["native_made"]:
        out.append("%s: never made the other player's native copy (CoopNative_*) although %s" % (name, r["native_why"]))
    return out
