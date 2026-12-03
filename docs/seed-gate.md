# Seed gate (protocol 19)

A game joins a host's game only when it plays the host's randomizer seed exactly, or none when the host plays none; a game turned away is offered to build the host's seed (or to turn its randomizer off) and restart. Protocol 19 ([protocol.md](protocol.md), "Seed gate"): games and servers of 0.12.0 (protocol 18) and of this change refuse each other at the first message (`HELLO`).

## What it fixes

Before, a guest joined the host's game whatever randomizer seed it played. The guest's game then built the host's seed in the background and asked for a restart. Until then the guest was "held" (row 281): its world messages were dropped, but it was in the session, saw the others, and could load the host's file with the base game's chests.

With the seed gate, the **server lets a game in only when it plays exactly the host's seed**, or no seed when the host plays none. Every other game is turned away at join, before it is a player, and is told what the host plays so it can switch.

## How a join is checked

1. **The joiner's game waits for its own hashes.** The game hashes its mods at start (`coop_mods_runtime.cpp`). Until that is done, the network client does not connect (`ClientConfig::seeds` returns nothing; the client asks again every 250 ms). This counts as no failed attempt. The log says "the join waits until this game's mods are hashed". At the game's start Hookshot starts the mod loader before co-op (`coop_hookshot.cpp`), as a Host or Join from the menu has it, so a join made then (Join.bat, a server in coop.ini, `rejoin_once`) names its seed; Hookshot also marks a loader as coming (`CoopModShare::ExpectProvider`), so a join would wait should the loader ever start later. Before this (0.13.0 release gate) co-op started first: such a join named no seed and a host on the same seed refused it ("lacks the host's randomizer seed"), and a seed's shops were not shared in that session.
2. **HELLO names the joiner's seeds**: each `randomizer-*` entry of its MOD_LIST, with the hash of its game files (`Hello::seeds`, at most 4).
3. **The server checks them** after the join password and before host approval (`Session::admit`), with `coop::protocol::join_check` (`coop/protocol/mod_world.hpp`):
   - the same seed ids as the host's MOD_LIST, each with the same hash, made the same way: **let in**;
   - the host's seed missing, built unlike the host's (another OOTRR or another copy), or a seed the host does not play: **refused** with `REFUSED wrong_world`, carrying the host's name, release, seeds and randomizer settings (`JoinWorld`);
   - the host's list not in yet, or its seed not hashed yet: **the joiner waits** (not a player; it gets a `JOIN_KNOCK` with the `world` flag so its game waits too) for up to 30 s (`SessionConfig::world_wait_us`). When the host's hashed list comes it is let in or refused. Otherwise it is refused with `world_not_ready` ("try again in a moment"). If the host leaves meanwhile, it is checked against the next host, or hosts itself when nobody is left.
   - The first player in hosts and is never checked.
4. **The host is never asked** about a joiner the gate turns away (approve-joins knocks come after the gate). A joiner waiting for the host's seed check when the host leaves is asked about again by the next host.

`SessionConfig::seed_gate` is on by default for every server (the dedicated `coop_server`, and the server a game starts when it hosts).

## What the refused player sees

A join refused from the Lobby tab's Public games brings Longshot's menu to the Multiplayer tab (as a private game picked there does), whose Join page shows the offer; not over the title's own pages, which show it already, and not when the menu is closed. (The Lobby tab's own "Joining ..." line is the Lobby tab's and stays as it is.)

The Join page shows the offer in place of its rows (`CoopPauseMenu::SeedOffer`, its lines from `CoopSeedGate`). On the title's own menu every line is one of the game's buttons (40 characters, a longer one is cut with "..."), so each line is kept to 40 and the text lines are notes: the pad and keys never select them, though the mouse lights any of the game's buttons it is over (as every note on these pages). The title menu's own Back is the page's No. The help line under the buttons (100 letters before it pages) is used only while the seed is built and for why a build failed.

| The host plays | Lines | Buttons |
|---|---|---|
| A seed made in the Mods tab | "HOST is playing a randomizer." / "You'll need to build the seed to join." / "This will take a minute or two." / "Then Squadala will need to restart." / "Is this okay?" | **Yes**, Back |
| The base game | "HOST is not using a randomizer." / "You'll need to turn yours off to join." / "Then Squadala will need to restart." / "Is this okay?" | **Yes**, Back |
| A seed folder put in by hand | "HOST is playing a hand-made seed." / "Ask the host for its seed folder, put it" / "in your mods folder, then restart." | Back |
| The same seed word, built unlike the joiner's | "Your copy of the host's seed differs." / "Update to the host's Squadala version," / "(RELEASE), then join again." | Back |
| A seed its current settings no longer make (changed before the host restarted) | "The host's randomizer settings changed." / "Ask the host to restart Squadala," / "then join again." | Back |

A name that would make its line longer than 40 is cut with "..." ("SixteenLette... is playing a randomizer.").

Longshot's own menu (the Multiplayer tab, F1) shows the same rows, with more room: the Yes row's box says "Build the Seed" (or "Turn Randomizer Off"), the Okay row's "Close Squadala", and the help box beside the rows says "This will begin the seed building process. Please stay on this screen for a minute or two." on the question and "The seed SEED has been built, and will be active the next time you launch Squadala." when done (the seed cut with "..." to keep it within 100 letters). The title's own buttons keep the plain rows and no help line. Which of the two shows is the menu's own title flag (`Menu::SetTitle`), as for every page: Longshot's menu opened over the title's own Multiplayer pages shows the title's version (plain rows, no help).

**Yes** does this:

1. It saves the refused game as the last game (`coop.ini` `last_invite` and `last_host`), so **Join <host> again** on the Join page leads there after the restart. It does not join by itself.
2. For a build, the host's seed, preset and settings string become **this game's own randomizer settings** (the Mods tab's), with the randomizer on. The randomizer's own check builds the seed in the background (`CoopModsRuntime::AdoptSeed`), then switches it on as the first row and every other seed folder off. They are its own settings now, so the seed stays on after the restart, alone, until the player changes it. The old seed folders stay in `mods`, switched off. A seed folder is any row whose mod id is `randomizer-...` (what the server checks) or whose folder name starts so in any case.
3. For "turn off", the randomizer is switched off and every seed folder too, including one put in by hand (`CoopModsRuntime::SeedsOff`).
4. While the seed is built the page shows "Seed: SEED" and "Settings: SETTINGS" (each cut to fit), with "Building the randomizer seed. This could take a minute or two. Please wait..." in the help line. Nothing to press: Back does nothing then.
5. Then: "The randomizer seed has been built." (or "Your randomizer has been turned off.") / "Squadala will now close." / "Relaunch 'Start Squadala.bat'" / "Then attempt to join this server again." and **Okay**. Back does the same as Okay. Okay stops co-op as the game's own exit stops it (`CoopHookshot::Stop`: its threads joined) and ends the process (`std::_Exit`, so no static destructor runs while the game's own threads still run). The settings and coop.ini were written before.
6. If the build fails (OOTRR missing, game files of another version ...), the page says so, the help line says why, the game stays open, and Back returns to the Join page.

Start the game again with **Start Squadala**, not the game's own .exe: the kit's start merges the seed's size tables and title rows for the co-op players.

## Also in this change

- **Shared setting values up to 400 characters** (`kMaxModSettingValueChars`, 256 before). A longer value was silently left out of MOD_SETTINGS, so the guests built another world. Protocol 20 (0.14.0, row 447) raised it to 30000 (all values of one message at most 49152 bytes): an OOTRR settings string with excluded locations is longer than 400 (docs/protocol.md, "Mods").
- **The held state is gone**: `Client::set_world_held`, the server's `world_held` and its message drops, and the game's "you are HELD" lines. A joined game always plays the host's seed now.
- **Other clients**: the ExeFS module (`switch/net/coop_join.cpp`, v1 cross-play) writes HELLO's seed count as 0 from protocol 19 on and sends an empty `MOD_LIST` (sealed) once welcomed: it plays the base game, and when it is the first player in on a dedicated `coop_server` (so the host) the next joiner is checked against that list instead of waiting for one. `coop_test`'s probes send an empty `MOD_LIST` when welcomed, so a server with the gate on checks the next joiner against a base-game host instead of making it wait (`tools/switch_mod/net_host.py`).
- **Auto-rejoin stops on `wrong_world`** (the Join page offers what to do) and keeps retrying on `world_not_ready`.

## Not covered (left for later)

- **A host who changes its seed or turns the randomizer on after the guests are in.** The host's own game keeps the old seed until it restarts. When the host's game runs the server (hosting from the menu), its restart ends the session and everyone is checked at their next join. On a dedicated `coop_server` the guests stay in, and the guests' chat lines ("player N runs WITHOUT the randomizer seed ...") still say so.
- **A host who hosts between turning the randomizer on and restarting.** Its game still plays the old seed (or the base game), so joiners are checked against that one.
- **Who hosts when the host's game is still hashing.** A game hosting from the menu joins its own server at once (its first player is never checked, so it waits for no hash). A game that joins a separately started server as its intended host (Host.bat, a dedicated server) waits for its hashes like any joiner, so a guest whose game hashed first would become the session's host. In practice the host's game starts well before its friends join.
- **The retired Lichii emulator build** sends no MOD_LIST, so a server it hosts would make joiners wait and refuse them with `world_not_ready`.

## Tests

- `tests/protocol/codec_test.cpp`: HELLO's seeds and REFUSED's world round-trip and are validated; a 400-character MOD_SETTINGS value goes, 401 does not.
- `tests/protocol/mod_world_test.cpp`: `join_check`.
- `tests/server/session_test.cpp` ("seed gate: ..."): let in, refused (missing, other files, extra), the wait and its timeout, a host change during the wait, before host approval, the gate off.
- `tests/net/client_test.cpp` ("client seed gate: ..."): no connection until the seeds are known; REFUSED wrong_world reaches the game with the host's world.
- `tests/lichii/mod_share_test.cpp`: HELLO's seeds from the mod list.
- `tests/hookshot/seed_gate_test.cpp`: the offer for each case above, and every page's line within a title button (a long name, seed and settings string too).
- `tests/hookshot/pause_menu_test.cpp` ("pause tab: seed gate: ..."): the Join page's offer rows (notes, Yes, Okay), Back, working, done and failed.
- `tests/hookshot/title_native_test.cpp` ("title native: the seed gate's pages ..."): each page on the title's own buttons, every line whole.

The tests that run real servers with bare clients that send no MOD_LIST (loopback, lag path, small path, host menu, session) turn the gate off.

**Not tested here, needs a game:** the page drawn on the title screen and in the - menu, the build started by a Yes, the game closing, and two kits joining each other.
