# Problem reports

The kit can put the co-op problems it finds in a player's game logs into a small zip, masked as collect-logs masks its
zip, for the player to send with the `/bugreport` bot command. From 0.11.9 the kit can also **send** that report itself,
after a game that had a problem closes, to our own report bot (below, "Sending"): asked once at the first launch with
Yes as the default (owner, 2026-12-08); N, or `problem-report.cmd off` at any time, says no. Nothing ever goes to Longshot (no telemetry, crash reports or statistics to them; owner rule 2026-11-17).

Windows: `scripts\problem-report.ps1` (the reports) and `scripts\problem-send.ps1` (sending). Linux:
`scripts/problem_report.py` (both, the same rules; `start.sh` runs it). Tests: `tools/release/tests/problem_report_test.ps1`,
`problem_send_test.ps1` and `test_problem_report_py.py`; the bot's side: `tools/discord-bot/tests/test_intake_core.py`.

collect-logs (`collect-logs.cmd`) stays the way to send whole logs for one report. Problem reports are the small, regular
side: a few lines a session, and only problems not reported before.

## How a player meets it

- **Asked once.** A start (`start.ps1`, step 5b) asks `Send automatic problem reports to the Squadala team? (Y/n)`
  (below, "Sending"; Yes is the default) when the kit has the bot's address; a kit without it asks the older
  `Make problem reports? [y/N]` (local zips only; No is its default). The answers are kept in `logs\problem-reports.json` and
  `logs\problem-send.json`.
- **With yes:** each start looks at the game's logs of the sessions since the last report. When they hold a problem never
  reported before, it writes `logs\coop-report-<date>.zip` and says: send it with `/bugreport` in the Discord. Nothing is
  written when there is nothing new; the newest 10 zips are kept. Nothing here can stop the start (any error skips this
  step).
- **At any time:** `scripts\problem-report.cmd` (in the 0.14.0 kit, `scripts\` and `logs\` are inside `Squadala files\`) makes a report at once, whatever the answer.
- **Changing the answer:** `scripts\problem-report.cmd on` or `scripts\problem-report.cmd off` (off turns sending off
  too), `scripts\problem-report.cmd send` or `nosend` (the kit's README says so too). Linux:
  `bash start-squadala.sh --problem-reports on|off|send|nosend`.
- **What happened?** After a sent report with a crash or a stuck load (one with problem lines only: once a day), a small
  kit window asks what happened (optional; "Sending", "The note"). `scripts\problem-report.cmd note off` (or the
  window's "Don't ask again") stops it; `note on` asks again.

## What is in the zip

`problem-report.txt`: `Kit at send:` (the kit's version when the report was made, which is not the version that played the
game), up to three `Update at start:` lines (the update step of the newest starts, from `logs/update-starts.txt`:
`<UTC time> kit <release>: update: checked|skipped|failed: <why>`; why an old kit was not updated), then one
`Session N: module vX (protocol P)` line for each session read (the module's own start line, `coop: build vX,
protocol P`; `module version not in the log` when a log has none), then one line per new problem with how many times it came
(`2x [hos Presentation Thread] coop: boss: could not move into the boss room ... giving up`). When a session ended in a crash (a
`CRASH:` line in its log), a last part under the one heading `Before the crash (the last 30 coop: lines of each crashed run,
with every boss brain line before them (the newest 60), not counted):` gives, as `Session N:`, the last 30 `coop:` lines written
before the first `CRASH:` line, in their order, so the report says what led up to it (scene loads, menus, events), and with them
every `coop: bosses:` brain line of that run before it (a copy's brain verb against its owner's, its own AI started again, a
put-back refused, a copy held from its owner's first state, ours held in a brain verb; and the `coop: boss aim:` lines of whom a boss was set at, its refills and a target that was gone; the newest 60), each once, in the log's
order (row 1313: the crash record's own `coop_note:` lines name every boss entry's brain verb at the crash). They are masked as every line is (a line that still holds an
address is replaced by a note), cut at 300 characters, not counted as problems, and given for the newest 3 crashed sessions.
A crash seen before makes no report by itself; when its new crash record is sent, the same lines go in that zip's
`problem-report.txt`. The bot's Version column shows
the modules' releases when the report names them, else the kit's. `VERSION.txt`'s write time (the filter-10 install time)
is the update's own (`update.ps1` Copy-KitFile stamps it now; before 0.14.2 it kept the release zip's pack time, hours
before the install, so games of the old kit played in between were read as the new kit's). The report also takes the time of
the newest `previous\<version>\` folder when that is later: every updater stamps it at the update.

On Linux, when the C library stopped the game (`free(): invalid pointer`, `double free or corruption (...)`, `malloc(): ...`, `corrupted ...`), that line is a problem line, and the crashed run's part also has it with the 5 lines before it (at most 3 such lines), masked as every other line. It is read from the run's `longshot_log.txt`, or else from the same run (by its `run_id`) in the start scripts' `game-output*.log`.

A crash at boot (the crash record's `uptime_s` under 60, or a `sead::MainThread` `hos_fatal` in the boot's model scene)
also puts in `problem-report.txt` what a mod that failed its load needs: the Mods tab's folders (name, on or off, which
serve `romfs/System/GameGraphics` or `Model/Player_*`) and the crashed run's `Size tables:` lines, masked as every line.

The problems are the module's own warnings and errors, lines saying something failed, could not be done, was refused,
gave up, timed out or was lost, faults the guard caught, and crashes. The words are matched as whole words and as the
module writes them (lower case), so a scene's name (`Lost Woods`) or a note that only mentions a crash is not a problem.
Routine status lines that only contain such words (the pose and actor counters, `camera lost, markers off`, the invite
note) are left out. Since 0.14.1 also left out: the flag traffic, relay and boss-shot summaries, the normal ends of a
session (`server full`, `the host ended the session`), the copy and PvP notes, a load window while a player sits on the
title menu, a crash's register and stack dump lines (the `CRASH: exception` and backtrace lines stay), a UPnP forward the router drops by itself, the router refusing to forward the UDP port (its own answer; the Host page tells the player), a break of ours not sent because the other player's break of the same object came first, a teleport ask this game refused as busy, declined, off or a place nobody may warp into (reasons 1, 2, 3 and (off); any other reason number stays), a launcher answer with 0 not started and nothing lost, a lift copy left to our Link's lift (asked already), a drop lost with its actor deleted, the repeat `create refused N times` line, the heart save check refusing for a randomizer seed or a mod's saved values list (`refused: no one-time list with heart lines` stays), a pasted answer code not taken (the page's note tells the player), and a lift our Link's lift would take that the game is known to refuse (placed again) (the first `create refused (most often ...)` line per player stays), a puppet taken out from under our thrown Link (by design, once a throw), a drop lost to another game's roll with the actor kept, the Ocarina module look-up description (other Ocarina lines stay), gear worn again (`gear-refused-0130`), and a sign word not written because it holds a pointer or two floats (every other sign reason stays), and the two frame-time lines (`coop: frame: N of M calls of our frame work took over ...` and `<boss kill|event start> frame: ... ours=... top=...`), whose part name can hold a problem word such as `stuck`. The
multiplayer tab's lock lines make one line, the largest wait or hold, and only from 500 ms. Crash records are sent only
when made by the installed game (their `version:` is in the kit's version, or they were made after the install); older
ones are counted in one line of the zip's report and never read again. Session logs follow the same rule: a log last
written before the kit's install time (`VERSION.txt`'s last write; none known: all are read) is an earlier kit's game, not
read for problems, known from now on, and counted in the report's header (`N older session(s) of an earlier kit not sent`); a
report of only older sessions is not made. Also left out since filter-10: a pickup or reward another player had taken put back
(`not sent`), a scrub hit echo not sent back, a boss's `Dm_*_BossOut` asked again once its death cutscene played here
(`one per game`), a boss that left its pre-battle phase, a copy's PreAbyss left to its player's game (`its player's game judges
its fall`), a host refusing flag changes just after its save load, a seed-gate refusal, a wrong join password (reason 6), a
duplicate drop deleted. Left out since filter-12: the client's bare `coop: refused` state line (the reason is in `server refused: ...`), a story cutscene our game started (`not sent`), a Resync pressed outside a session, the host's `refused a connection, reason 4` with no text (a joiner's name-taken retries), and a hearts save check whose two MaxLife numbers are equal (`no one-time list`). Carried since filter-10: `boss end: ...: missing` and a `boss watch: ... end ...: drifts` line with a drift,
and `coop: seen:` lines as a tally (the first line of each kind with its count, 40 kinds a session).

Filter-14 (0142) quiets five more by-design lines: the lift probe's `the manager refused our Link's request` dump, a boss copy key line with `0 refused` (above 0 stays a problem), `another game's life 0 not written: our Link moves it`, the autosave gate's cooldown refusal info line (the two save warnings stay), and `server refused: the host restarted its server` (a turn-away with its advice).

Filter-19 (0142) quiets the three lines of a join turned away for `wrong protocol version` (the host runs another
release; the Multiplayer page says to update), the same three lines for a join turned away because the host plays another
randomizer seed (`docs/seed-gate.md`), and fixes the quiet autosave-cooldown line, which the game writes with
`step 3, ` in it. A start merge that failed or timed out now brings the last 5 `coop: merge: ` lines before it (the
merge tool's own reason) into the report's text, not counted.

Filter-17 (0142) quiets `server refused: the host took you out of the game` (the host removed this player with the menu's row; the player saw the same words in chat). Any other `server refused: <reason>` (version) stays a problem (the wrong password is context since filter-22) (`host: player N left: ... (timed out: ...)` is context since filter-20).

Filter-20 (0143) quiets a replayed ocarina sound not sent (`a replay (its cell is in a puppet block)`; `not sent (limiter)` stays), `the mover put it down whole: ours not sent`, `pvp: our Link's life N -> M (the game's hit was not taken)` and the autosave gate taking the ask after any number of refusals. It makes these context: `memory: low`, the network thread running late, `no packets from the server`, `connection lost; reconnecting` and `host: player N left: ... (timed out`.

Filter-30 (0144) makes these context: the look wardrobes' `step failed (bad allocation)` and the look worker's `pass failed (bad allocation)` (the PC ran out of memory; the next step or pass paints again). Any other reason in those lines stays a problem.

Filter-33 (0144) keeps Longshot's own commit-limit lines, which have no `coop:` in them: `mem: commit of ... failed (error N)`, `mem: Windows is out of memory` and `still refused after N s at the commit limit`. They are problem lines (the user and PC name masked as in every line), and the newest 10 go with a crash's last lines, so a crash at the PC's commit limit reads as out of memory in triage.

Filter-31 (0144) makes the host's own stall `host: the server's thread ran N ms late` context, as the game's `network thread ran N ms late` (same cause: a long load or a busy PC).

Filter-32 (0144) quiets two designed notes (routine): our held Link's own `PreAbyss ... not taken` (`N times in this hold`, or `it is in PN's hands`: the void-out is skipped on purpose while another player holds us) and a puppet actor `made ... but not run by the game after N ms: kept and waited for (not a failed create)`. A stray deleted after its create timed out and a real Player made but not run stay problems.

Filter-34 (0144) quiets the designed note of a start, story end or pickup share of ours `not sent (not in a room: <state>)` (routine: no session is up, co-op idle, stopped or refused, so nobody is there to tell). The other reasons of fix-event-start-not-kept-0144 (`joining`, `reconnecting`, `our own check refused it`, `link error`) stay problems.

Filter-22 (0143) makes these context (the text of a report sent for other lines keeps them; alone they make none): a join turned away for a wrong join password (the client's `server refused`, `join was turned away` and Multiplayer page lines, also the same-network password ask), the host's `refused a connection, reason 6` and `too many wrong join passwords from one address` (the relay variant stays a problem), and the router not removing a UPnP forward at exit (`remove it in the router's page`).

Filter-24 (0143) makes two more UPnP router answers context: `could not forward UDP port <n>: the router already forwards it to another device` (the Host page already says so) and `could not renew the forward; trying again in 60 seconds` (one missed renew, asked again).

Filter-23 (0143) makes the two map change events the module refuses on purpose context: `pause world: the map change event ... is refused while the world runs under a menu` (it goes only if its asker asks again) and `scene flow: the map change event ... is refused: the way back to the title has pressed Title Screen`. So is `cutscene: our game started <name>: not sent (<reason>)` for the reasons a story scene is never shared by rule (a part of a gift scene, no event setting of that name, it turns a room of each game's own; since filter-28 `it changes the player's own things` is routine); any other reason still counts.

Filter-25 (0144) quiets the self-heal note `enemy form: form gauge: the containers are stuck (...): the game's refresh asked` (routine; `STILL FOUGHT` stays a problem) and makes `host: refused a connection, reason 9: <name>'s knock was replaced by a new one from the same address` context (the joiner pressed Join again). Also in 0144 (rows 1220, 1224, 1229): `host: relay: a guest asked for the direct way: not taken, they come through the relay` is context, and the local co-op launcher's `did not start` line is routine when its whole reason is the video-memory refusal (`games need about 4 GB of video memory each`) and no game was lost.

Filter-27 (0144) makes four designed notes context: the host's ban as the joiner sees it (`server refused: the host banned you from this game`, also the Multiplayer page and `join was turned away` forms; the host's own choice), a boss's `ours held '<anim>' (...) N s with no hit: stuck, its AI chooses again (k of m)`, with or without `, moved N.N m` before `: stuck` (the designed re-choice; any other `stuck` line still counts), the save fallbacks that still send our last save on disk (`our game is in its autosave cooldown for longer than the wait ...`, `did not save within N s of the ask (...)`, `autosave is off (its own setting)`, `own gate refused the autosave the whole window: the guests get our last save on disk`, the gate's step 4 retry `refused the autosave ask (step 4, a player state it does not save in ...): asked again every` and its step 2 `... after N refusals: the guests get our last save on disk at once`), a microphone that is `not connected; silence until it is back`, a local co-op launcher line whose only trouble is `Not enough free memory for N game(s) ...` (no game lost or failed), and the host's `refused a connection, reason 3` (server full: the game had no free seat, or too many joins wait for the host's answer).

Filter-35 (0144) quiets the local co-op launcher's designed refusal in Steam's Game Mode: `did not start` with the reason `Local co-op on one Steam Deck needs Desktop Mode (or a docked screen in Desktop Mode): Game Mode shows one game window at a time.` (routine; the player reads it in the multiplayer tab). With a lost game (`lost [2]`) or any other reason it still counts.

Filter-33 (0144) quiets the boss aim proof note `bosses: <member>: aim slot N: owner (...), ours before (...): ours: no place: not written (it aims as its own)` (routine; our copy had no place to write, so it aims as its own; `write failed` stays a problem).

A relay refusing the host because `another host has this room name` is routine (a host that just stopped keeps the name for 30 seconds; asked again every 30 seconds); every other reason of `the relay refused this host` still counts.

Filter-28 (0144) quiets four designed notes (routine): `horse hit: horse copy hit (...): not sent: not ours (an enemy's or another player's)`, a copy's `own PreDie (...) not taken: its player's game judges its death` (as its PreAbyss twin), `cutscene: ... not sent (it changes the player's own things)` and a boss's `its move started over as ours was not taken by the game (3: its slot had taken a request this frame)` (another request runs in its slot; `its own move made late` is asked again 3 times first and still counts). It makes two context: the save list's slow-disk watch `title: save list: not read again after N s (...): still watched` (`the game's re-read never ran` still counts) and the server's `messages the server could not send: reliable N, unreliable M (...); players dropped to rejoin 0` (with a player dropped it still counts). A report with `OOTRR could not make the seed` also carries the last 40 lines of OOTRR's own output (`last-build.txt`, the file the line names, else the game's mods folder), masked, under `OOTRR's output (last-build.txt): its last N of M line(s):` in problem-report.txt.

The direct way's outcome lines (design-room-direct-way-0144: the host's `host: direct way: guest let through, after N ms` and `host: direct way: no, <why>`, the guest's `join: direct way: result ...` and `join: direct way: silent ...`) are never a problem and never counted; beside a problem they are their own section, `Ways to the host (how room guests reached the host; not problems):`, one `way Nx <line>` each. The old `not taken` line of older kits stays context (filter-25).

Filter-29 (0144) makes four more designed notes context: `server refused: the host did not let you in` (the host's choice, shown in game), `host: refused a connection, reason N: the game speaks protocol N, older than this server's N` (the other player's old kit, shown to them), `look: no puppet pack at ...` only with the reason `a whole new pack waits in _coop-puppet.new` or `made while a Squadala game was running` (the next start puts it in; a plain `no puppet pack` stays a problem), and `voice: microphone ... (only silence): the others hear nothing` (a device setting), and `voice: microphone (Off in Longshot): the others hear nothing` (the player's own Longshot Insert-menu setting; the other microphone forms stay problems). The relay's `too many wrong codes or room names` line stays a problem.

Since filter-13 there is a third class beside the problem and routine patterns, **context** (`PROBLEM_CONTEXT` in `problem_report.py`, `$ProblemContext` in `problem-report.ps1`): the notice `the game was not started with Start Squadala` (the title and the chat already tell the player). It never makes a report by itself and is not counted as a problem; when a report is sent for other lines it stays in the text (it explains stale-pack lines), and it is not marked as sent (nor hidden by a mark left from when its line was still a problem). Since filter-21 the `coop: seen:` tally is context too: the header says `N seen kind(s)` beside the problem count, the tally comes last as `seen Nx <line>` (so the bot does not count it as problem lines), and a new crash record takes the context lines with it even with no problem line. A fourth, **pair** lines (`PROBLEM_PAIR`): `request 0x.. in handle slot 0x.. timed out before it gave an actor` is a problem only when the same report also has a `its create timed out` line (the abandon line); alone it is routine and left out. Routine too: `player N asked for our save again within 10 s: ignored` (the host answers the first ask). Also routine: `the host's save not written: this game uses its own saves (<path>)` (a local co-op game 2 or a guest keeps its own saves; any other reason still counts). Routine too: the info note `pvp stun: our Link plays '<anim>' 0.5 s in (<rule> held|not taken yet)`.

Every line is masked with collect-logs' own `Protect-LogText` (`scripts\log-mask.ps1`): IP addresses become their kind
(`<lan-1>`, `<public-1>`, ...), MAC addresses `<mac>`, the Windows user name `<user>`, the PC name `<pc>`, invite codes and
passwords `(removed)`. Players' names become `<name>`: the ones the module writes where a name goes (`player 2 joined: X`,
`player 2 left: X (...)`, `player 2 'X' joined`, `Mods: player 2 (X)`, our own `name 'X'`), and those names anywhere
in the same log (also in a line before the one that names them: names are masked once the whole session is read) and
in the other logs read at the same time. After that, a last gate drops any line in which anything is still an address by the masking's
own rules (`Get-MaskKind4`, `Get-MaskKind6`), a host name (`myhost.duckdns.org`; file names such as `hookshot_coop.dll`
pass) or a host with a port (`myhost:27510`): nothing that may be one goes into the zip.
A graphics card's or controller's vendor:device id is not one where a log writes it as such (`id 10de:25a2`,
`vk: policy: facts 10de:25a2 (arch`, `vid:pid=054c:09cc`).

## A problem in one report only

Each masked line becomes a fingerprint: its thread tag, the masks' numbers (`<lan-1>`, `<lan-2>`), addresses and numbers
blanked, and names already `<name>`, so the same problem at another address, frame, count or with another player is one
fingerprint. `logs\problem-reports.json` keeps the sessions read (each log's `run_id` line, else its size and first
64 KB) and the fingerprints reported, oldest first (the newest 5000 are kept): a session is read once, and a problem
reported once is never in a later report, from any session. The log of a game still running is left for the next start.

A crash is not known by its lines' fingerprints (two crashes differ only in their numbers) but by where it stopped: the
module and offset of its first `CRASH:` line, and, when that is in another module (libc, a driver, `abort()`), our first
four frames of its host backtrace. A crash not reported before brings all its `CRASH:` lines (not the register and stack
dumps). One reported before makes no report by itself; its lines go, not counted, with a report made for something else
(a new problem or its new crash record). No routine or context rule is asked about a `CRASH:` line. On Linux
`CRASH: host registers:` gives the fault address and the stopped thread's registers. A new version moves the offsets, so a
crash can be reported once per version.

## Reading the logs

A session's key comes from the start of its log only, so a session read before is not read again (a start with nothing
new reads 64 KB a log). A new session is read a line at a time. Logs are opened as collect-logs opens them (shared for
reading, writing and deleting), so a log another program still has open is read; one that cannot be opened at all is
skipped, and tried again at the next start, while the others are still read.

## The net line

Every joined game writes one `coop: net:` line every 30 s, and one last line for the part played when its connection
ends (a solo session has none). It is how a "laggy" report is read: what the game's line carried, and how late the
others came.

    coop: net: 30 s: out 14.2 KB/s (PLAYER_POSE 11.0, PLAYER_SAMPLE 1.9, NAVI_SAMPLE 0.6, other 0.7), in 27.9 KB/s (...),
    refused 0, skipped 0, waiting 0 B, queued 0 B, round trip 48 ms, late P2 112 ms P3 240 ms

- **out / in**: KB (1000 bytes) a second over the time named, messages as the protocol writes them (header included,
  before encryption; docs/protocol.md names the kinds). The three biggest kinds each way by name, the rest as
  `other`. A kind this build has no name for shows as `type N`. The first line covers the join (save transfer, flags).
- **refused**: messages that came and were dropped (did not decode or check). **skipped**: our unreliable messages not
  queued because ENet still held a backlog to the server (`queued` over its limit).
- **waiting / queued**: what ENet holds for us / to send to the server, in bytes, at the time of the line.
- **round trip**: ENet's estimate to the server. **late P2 112 ms**: how old player 2's newest sample was at the time of
  the line (the Lobby tab's number); `-`: none came yet.

A line or more with `queued` and `skipped` growing means our upload does not keep up; a big `late` with a small round
trip points at the other player's path to the server.

Beside it goes one `coop: smooth:` line for the same time (`lichii/hook/coop_smooth_stats.h`), how evenly the others moved:

    coop: smooth: 30 s: clock moved 3 (max 41 ms, held 52 ms); copies draws 5400: run-on 4.1 %, starved 1.2 %,
    blends 0 (max 0.00 m), jumps 6 (max 0.72 m); first sample after seen 9 avg 250 max 380 ms (over 10 s 0);
    platforms writes 1, glided 24 frames (max drift 0.140 s)

- **clock**: how often and how far our estimate of the server's clock moved, and how long it was held still after a
  drop. Everything remote is shown by that clock, so a big move or hold is seen as one hitch of everything.
- **copies**: enemy and object places drawn. **run-on**: past the newest sample. **starved**: the same while it moves.
  **jumps**: a step longer than its own speed allows. **blends**: jumps of the owner's place taken up
  smoothly instead.
- **first sample after seen**: from our game seeing a shared object to its owner's first sample of it (not
  counted for one that was ours before).
- **platforms**: writes in one go to follow the shared clock (the platform steps), frames one was nudged toward it
  instead (it glides), and the largest drift either was fixing.

`tools/net_hop.py P1=a.log P2=b.log ...` reads these lines from the logs of one session's players: per pair, the
server path one way as (both round trips) / 2, the median over the lines after the first, upload backlog lines left out.

## A report from the game

From 0.15.2 a player can report a problem from inside the game (its **Report a problem** page): what it was about, a few
words and a small picture. The page and its picture are the module's; the kit sends them. **Only a pressed Send makes a
report**, so it goes whatever the answer about automatic reports is (that answer, and the question, stay as they were), and it
never carries a crash record or the whole log. Formats and golden files: `tests/fixtures/player-report` (its README).

- **The request.** The module writes `<bug-reports>/coop-player/<id>/` (`<id>`: 32 hex, also the upload's report id):
  `picture.png` first, `report.json` last (a folder without it is not looked at), and one line into the game's log,
  `coop: player report <id> sent to the kit`. The kit answers in `result.txt` there, one line: `sent <number>`,
  `kept offline`, `kept dev`, `limit` or `held <why>`. A folder goes 24 hours after its result (`kept offline`: once its zip left
  the queue). The page shows the answer in the Send row and its help, whichever row the cursor is on when it comes; in play one
  short line says it too, for a page that was shut meanwhile.
- **Who takes it.** A small process beside every game: Windows `problem-send.ps1 -PlayerWatch` (a hidden window
  `Start-KitV4Play` opens, ending with the game), Linux `problem_report.py player-watch` (`start.sh`). It lists that one folder every
  3 seconds. A game with no kit beside it: the next start takes it.
- **What is sent.** `problem-report.txt`: the kit's and module's version, what it was about, the place and position, how many
  players, whether a randomizer seed is on, the words as `Said:` lines, and the last 400 lines before the marker line that hold
  `coop:` or are a problem (each cut at 300 characters; the whole text at most 96 KB). Words and lines are masked as a
  note's and a log's are: of the player's words only the one holding an address goes (`<address>`), the others stay. The kit does
  that; the bot files what it gets. With it `picture.png`, when the player left it on.
- **The gate** ("Sending", The gate) lets a picture through only beside a player report's text, and only an 8-bit RGB PNG of at most
  640x360 and 800 KB with no other chunk than IHDR, IDAT and IEND. The zip is at most 900 KB (the bot's limit), else it goes without the picture.
- **The queue** is the one below. A player's report goes only through its own look (`<zip>.player` beside it names the request's
  folder): at Send, and what was kept again when a game closes and at each start. At most 10 a day; the bot's own limit is said
  as `limit`. A bot that does not know these reports yet refuses them: `held bot too old`, and the kit's result line names collect-logs.
- A dev or test kit (no release tag) keeps the zip in `logs/problem-send/held` and sends nothing, unless
  `OOT_COOP_PROBLEM_SEND_URL` is set.

- **The others' side of it.** Once a report sent from a session was taken, the other players' chat boxes say so, their
  menu's Report a problem row reads **Add your report**, and the page gets the row **Together with** (that player, or Nobody) for half an hour. A report sent with it on
  names the first one in `About:` (`about` in `report.json`), and the bot files both under one number. Only the first report's
  random id goes to the other games ([protocol.md](protocol.md#problem-reports-together-report_offer)), and each player's report still needs their own Send.

- **Testing the key without the window in front** (a commands file only, `LICHII_COOP_TEST_COMMANDS`; never in a player's game): the step
  `menu report` calls what the window's report key calls in the module. A PNG put at
  `<game>/screenshots/system/squadala/report.png` first is taken as its picture (and deleted, as the key's is). It does not prove the
  key or pad chord, Longshot's own screenshot, or the window's message.

Tests: `tools/release/tests/player_report_test.ps1` and `test_problem_report_py.py` (PlayerReport).

### From the Squadala window

The same report with no game running, for a game that does not start or was closed already. Windows: **Report a problem** in
`Squadala.exe` (`scripts\player-report.cmd`, `player-report.ps1 -PlayerForm`); its old log zip is the button beside it, **Make a full log
zip** (`collect-logs.cmd`). Linux: the menu entry **Squadala - Report a problem** or `bash start-squadala.sh --report`
(`problem_report.py player-form`: zenity, else kdialog, else the terminal); the entry's right-click action makes the full log zip.

- The form asks what it is about and what happened (500 characters, no picture). Nothing is written or sent before **Send**
  (zenity and kdialog: OK; the terminal: `y`).
- Send writes a request like the game's to `logs/player-form/bug-reports/coop-player/<id>/` (Linux `data/logs/...`), with `"from":"window"` and no
  place, position or session, and the kit takes it as any other: the same masking, gate, queue, day limit and `result.txt`.
  Only the player's own reports go then, never an automatic one.
- No game writes a marker line for it, so its log lines are the end of the newest game log. In the report the place reads
  `Squadala window` and what only a game knows is `?`. Golden files: `request-window-v1.json`, `upload-window-v1.txt`.
- Closed before it was sent, or no internet: the next start sends it.

## Sending

**Only release kits send by themselves.** The after-game and at-start sending (and the queue's retry) happen only when
the first line of the kit's `VERSION.txt` holds a release tag (`v<digits>.<digits>.<digits>`: `v0.14.1`, and an
rc such as `v0.14.1-rc2` too). Any other kit (a dev or test build, `lane-0141`, no version) writes its local report as
before and sends nothing by itself, so its reports do not land in the player tracker as if a player sent them. Sending
by hand (`problem-report.cmd -Now`; Linux the same command) stays possible.

**The question.** On screen it is one short question and one line under it (the full text below is what it stands for):

> Send automatic problem reports to the Squadala team? (Y/n)
>   Masked, only after a game with a problem. Turn off any time: scripts\problem-report.cmd off

Yes is the default (owner, 2026-12-08). It is asked once, at the first launch: the first setup (`hookshot-build.ps1`) or a
start (`start.ps1` step 5b, also on the Longshot 4 launcher; Linux `start-squadala.sh`). `n` is no; `y`, Enter, no key in
20 seconds, or no console/terminal (Linux's menu entry starts the kit without one) is yes. The answer is kept with the
question's version (`"ask": 2` in `logs/problem-send.json`); a kit that never answered or answered the older default-no
question (up to 0.14.0's first builds, no `ask`) is asked this one once, after a fresh install and after an in-place
update alike. An answer by hand (`problem-report.cmd send`, `nosend` or `off`; Linux `--problem-reports`) counts as one.
The full meaning of the question:

> Problem reports: when a game you played had a co-op problem or a crash, the kit sends the team a small report after
> the game closes: the problem lines from the game's log and the crash record, masked first (IP and MAC addresses, your
> user and PC names, players' names, invite codes and passwords are taken out; lines that may still hold an address are
> left out). Nothing is sent after a game without problems. It goes to the Squadala! report bot, never to Longshot; a
> copy stays in logs\problem-send. Press N to say no, or turn it off at any time: scripts\problem-report.cmd off.

Kits v0.11.9 to 0.14.0's first builds never asked and never sent (fix-auto-reports): `problem-send.ps1` dot-sources
`problem-report.ps1`, whose own `-AtStart`/`-Turn` parameters replaced the script's, so `-AtStart` and `send`/`off` did
nothing; and on Linux a start without a terminal kept a silent No. A kit whose `scripts/problem-send-url.txt` has no
address does not ask and sends nothing. Yes makes a random install id (32 hex digits: nothing about the PC or the
player; the bot's rate limit counts uploads by it) and turns the local reports on.

**The address.** The kit ships with the bot's address on the first line of `scripts/problem-send-url.txt` (a Tailscale
Funnel address, `https://squadala-reports.<tailnet>.ts.net/v1/problem-report`; it holds no PC or personal name). So an
address change needs no release, each start (`-AtStart`, Linux `at-start`) first looks the address up in
`docs/problem-send-address.txt` on `main` (raw.githubusercontent.com, the same GitHub access the updater has; 4 seconds at
most; HTTPS only; the first line that is not a `#` comment) and caches a valid answer in `logs/problem-send-address.txt`.
Order used: `OOT_COOP_PROBLEM_SEND_URL` (tests), the cache, the kit's file. A failed or invalid lookup keeps the cache.
The lookup only reads; nothing is sent without the player's yes. When the address changes, edit
`docs/problem-send-address.txt` on main (and the kit file at the next release). The coordinator watchdog checks the
intake (`POST` answers 411 or 415) and the bot's heartbeat; see `tools/discord-bot/README.md`.

**When.** The kit's start does not wait for the game (play.ps1 returns once it started; the Linux `start.sh` only sees
it close). Right after the game starts, with sending on, a hidden window (`problem-send.ps1 -AfterGame`; Linux:
`problem_report.py after-game`, in its own session) waits for that process to end, a crash too, then 20 s for
Longshot's crash record, then makes the report of the finished sessions exactly as a start does. Each start also makes
it for sessions whose end was not seen (the PC shut down) and sends the queue in a hidden window. Nothing here waits
for the network: a start waits at most 5 s for a report another window is making, and never for an upload.

**What.** Only when there is something new: a problem line never reported before (the fingerprints above) or a new
Longshot crash record (`<game>\bug-reports\pending\crash-<UTC>.txt`, not the `unclean-` ones). The zip holds
`problem-report.txt` (as in the local zip) and up to three `crash-record-<n>.txt`, each masked line by line as the
problem lines are, players' names too (every name the game's logs give, also those of sessions reported before, and
any the record itself gives where the module writes one); a line the address gate stops becomes `(a line with an
address was left out)`; 64 KB at most. A graphics `device lost` (or `Vulkan fatal`) record also comes with the
last 60 lines of that run's log before the `device lost` line and up to 25 GPU lines (same masking): the log's GPU
name, driver version and VRAM lines, the first line of each start line that names the card's path, and the last line
before the loss of each memory kind (the video-memory allowance, `mem: commit_free=`, `vk: sparse mirrors:`,
`vk: imports:`, `vk: write-backs left out`, `vk: drawn parts` and the device-lost report's own
`vk: device lost: memory:` line, 0.15.0; its second line, `... late recordings ...`, counts recordings replayed late and the frees their fence held; and the renderer's `vk: fault map:` start line, on after a lost device, 0.15.0, patches-v4 0086; and the device-lost report's `heaps:`, `give-backs:` and `sparse:` lines, 0.15.2, patches-v4 0094: the video memory per heap and what was given back last; and the mesh fallback's last `vk: fallback:` and `vk: mesh fallback cuts so far` lines, 0.15.2: its records area grown or refused, what it cut), so the team can see what the game was doing and on which card. On
Windows (0.15.0) it also holds the System log's display events of the 10 minutes before the record (id 4101, the
display driver was reset, and any event of NVIDIA's driver `nvlddmkm`): each only as its UTC time, id and source,
never the event's text. On Linux (0.15.0) it holds the kernel's GPU lines from 10 minutes before the record to 1 minute
after (`journalctl -k`, else `dmesg`; only amdgpu, drm, ring timeout, page fault, GPU reset, i915, xe, nouveau and
NVIDIA's NVRM/Xid lines, at most 20, the nearest the record's time), each as its seconds from the record and its text,
masked as the rest with its hex and PCI addresses as `<addr>`, under `The kernel's GPU lines: n`; when neither can be
read (a user outside the systemd-journal group), `kernel log: not readable (journalctl/dmesg)`. The run's log is the one
with the record's own `run_id:` line, looked for in every log there is (0.15.2: also a game still running, Longshot 4's
own rotated logs, and a game started again in the same log, of which only that run's lines go); another run's lines are
never sent in its place (of a huge run only its first 5000 and last 100000 lines are looked at). When no log has it, the record says `The crashed run's log was not found (looked in n log
file(s))` and the display events or kernel lines still go. Each such record also holds this PC's graphics cards (0.15.2,
at most 4: name and driver version only). Longshot's own
device-lost report is written whole (0.15.0, patch v4 0080: the log quiet stops at its first line) and names the present
copy's steps (`present copy`, `present overlays`, `present copy end`).
Quiet sessions send nothing. Whole logs are never sent (collect-logs stays the way to send those, by hand).

**The gate.** Right before each upload the zip is checked again: only those file names, small, UTF-8, and every line
exactly as the masking leaves it (masking it again changes nothing, no address or host name is left, neither the user
nor the PC name is in it). A zip that fails is moved to `logs\problem-send\held\` and never sent.

**The upload.** HTTPS only (TLS 1.2 or newer; plain http only to 127.0.0.1, for tests), POST to the address in
`scripts/problem-send-url.txt`, body the zip (`application/zip`), headers `X-Squadala-Install` and `X-Squadala-Report`
(a random id per report), 15 s at most, no redirects. Sent, or answered "already received": moved to `sent\` (the newest
10 kept). No network or the bot busy: tried again after the next game or start (the rest waits with it), up to 30 tries
or 30 days, then kept in `held\`. Refused by the bot (400, 404, 405, 411, 413, 415, 422): `held\`, never again. The last
result is one line in `logs\problem-send\result.txt`, and the next start shows it (`Last: Problem report sent to the
Squadala! team (report #N): ...`). The queue: `logs\problem-send\<date>-<report id>.zip`.

**The note.** (owner, 2026-12-10: "an option for players to type a description of what happened"; design
`design-auto-report-description-0141`.) When the report this game end queued holds a crash or stuck-load record
(always), or only problem lines (once a day, `"note_day"` in `logs/problem-send.json`), the report's upload starts
first in its own hidden window; then a small window, "Squadala! problem report", asks: "A problem report from your last
game was sent to the Squadala team. What happened? (optional)", with "Please leave out names. Names, addresses and codes
from the logs are masked. 500 characters at most." Send queues the line; Skip, Esc, closing it, an empty box, or 120 s
with nothing typed (15 min at most once typing started) sends nothing. A game started again meanwhile: the window waits
until it closes (no window over a game; 6 h at most). "Don't ask again", or `scripts\problem-report.cmd note off`, sets
`"note": "off"`; `note on` asks again; with sending off it never asks. The line is masked as the logs are (each sentence
with `Protect-LogText` and the players' names of the logs; a sentence that still holds an address becomes `(a part
with an address was left out)`), then sent as a second upload in the same queue: a zip holding only
`problem-report.txt`, first line `Squadala! problem report: player note for report <report id>`, the `Kit:` line, the
masking line, then `Note: ` lines of at most 200 characters. It has its own report id and its name sorts after the
report's, so the queue always sends the report first; it passes the same gate. The bot adds the note to that report's
row (`Player note (untrusted)`) and its `description.txt`. A friend's real name typed in it cannot be masked: the window
asks to leave names out. Linux: the same with zenity or kdialog on a desktop (no window in Steam Deck Game Mode or
without a display).

**The crash ask on the title.** After a crash the game's title asks the player once to send it with `/bugreport`
(`hookshot/src/coop_problem_ask.h`). A crash record the kit has sent (the bot took the zip that held it) is listed in
`<game>\bug-reports\coop-sent.txt`, and the title does not ask about it: the team has it already. With sending off that
file is never written and the ask is as before. A game started again before the upload finished (about 20 s after the
crash, longer without network) still asks.

**The note (Linux kit).** After a game whose report holds a crash record (a crash or a load that never ended), and
after a warnings-only report at most once a day, `problem_report.py after-game` starts that report's upload first (in
its own process) and then, on a desktop, shows a small box (`zenity`, else `kdialog`): "What happened? (optional)".
It never shows over a running game (it waits for the game to close, 6 h at most), nor without a display or in Steam's
Game Mode (gamescope), nor without one of those two tools. An untouched zenity box closes itself after 2 minutes;
Cancel or an empty box sends nothing. The text is made one line, 500 characters at most, and masked sentence by
sentence as the logs are (addresses, invite codes, the user and PC names, players' names from the logs; a word
that is or holds a link, a host name, a host with a port, `\\pc\share` or an e-mail address becomes `<address>`, and a sentence still holding an address after that `(a part with an address was left out)`); names the logs never gave cannot be
masked, so the box asks to leave names out. It is queued as its own zip after the report: `problem-report.txt` only,
first line `Squadala! problem report: player note for report <report id>`, the kit line, the masking line, then the
text as `Note: ` lines of 200 characters at most; the gate checks it as any zip. Turn the box off or on:
`bash start-squadala.sh --problem-reports note-off` (`note-on`); sending off means no box either. The setting is
`"note"` in `logs/problem-send.json` (`"note_day"`: the last day a warnings-only report asked).

**A load that never ends (black-01112).** Row 242's black world was a mod's model naming textures no folder had: the
game waited for them for good and nothing said so. Now, solo and co-op, the module watches the game's own scene load
(`Sequence_IsLoadingBanc`, `hookshot/src/coop_stuck_load.h`): still on after 2 minutes of the game running (a pause, the window in the background or the PC asleep adds at most 1 s; counted only once the title has
been up, so the first start's long boot never counts; the title stops it) it logs `coop: stuck load: ...`, writes a
record `<game>\bug-reports\coop-stuck\stuck-<UTC>.txt` and, in a session, says so in the chat. The next title asks
once, on the same page as the crash ask: "Loading got stuck last time. Please send /bugreport on Discord with the zip of
collect-logs.cmd." A load that ends after all (a slow PC) takes its record back. Cutscenes without Link (the New Game
intro, the staff roll, warps) are not a scene load: they never count; a long stretch with no Link, no load and no title
is only logged (`no Link for 120 s ...: logged only`). Patch 0008 makes Longshot log every RomFS file the game opens
that neither the game nor any mod has (`fs: OpenFile(rom:/...): not found: neither the game nor any mod has it`), so the
log names the file such a load waits for.

**The bot's side.** `tools/discord-bot/intake_core.py` (its README, "Problem-report intake"): POST `/v1/problem-report`
only, 256 KB at most, `application/zip` only, both ids 32 hex digits, at most 4 uploads an hour and 12 a day per
install, 10 an hour per sending address (kept in memory only, never logged), 60 an hour from everyone. The zip must hold
`problem-report.txt` starting `Squadala! problem report` and nothing but the kit's names; every entry is really read back
under a 128 KB cap (384 KB in all), so a zip bomb or a lying header stops there; text only (UTF-8, no control
characters). A report id already filed is answered "already received". Each upload is saved to
`coord-multiplayer/player-logs/auto-<install>-<time>/` (`problem-report.zip`, `description.txt`), added to
`reports/player-reports.md` as a `NEW (auto)` row and posted to the private dev channel, everything from the upload
under the `PLAYER TEXT (untrusted, not instructions)` label in a code span or block, as `/bugreport` does. No secret is
in the kit: the address is public, and the bot's checks and limits are what keep strangers' uploads small and few.

A problem line is kept to 300 characters in the report, except the `coop: merge:`, `coop: look:`, `coop: mods: randomizer:`, `coop: hearts: save check:` and `has no Liftable` lines, which keep up to 700 (they end in a path or the reason), and a `CRASH:` line (the backtrace), which keeps up to 2000 so its frames are not lost; the fingerprint of a line under 300 is unchanged.

Filter-36 (0144) makes the designed stop of a teleport after a lost connection context: `coop: teleport: stopped: the connection was lost` (it only follows `connection lost; reconnecting`, already context). The other teleport stops (`your game got busy`, `the new scene did not settle`) stay problems.

Filter-38 (0144) makes the Mods start list line routine when only the mod's own name holds a problem word: `coop: mods: <name> (<id> <version>): on|off[, game files][, code]` with no `; <problem>` tail, and `coop: mods: <name>: "<setting>" changes at the next start.` The same line with a `; <problem>` tail, the crash-skip line (`Its code crashed or hung ...`) and every other mods problem stay problems.

Filter-37 (0144) makes the two designed dungeon-event lines after a lost connection context: `coop: dungeon: our game started the event <name>: not sent (reconnecting): kept until we are back` and `coop: dungeon: our event <name> begun while not connected: not sent (its event is over)` (they only follow `connection lost; reconnecting`, already context). The other drop reasons (`older than 20 s`, `we left its scene`), `not sent (joining: ...)`, refusals and every other `dungeon:` line stay problems. The `cutscene:` twin has different text and is unchanged.

Filter-42 (0151) quiets five designed notes that kit v0.15.0 still counted (routine, both filters): the `copy ctx: feel (totals): ...` counter line, `awake: held now N (cap N), holds N, cap skips 0, refused skip asks ...` (a non-zero `cap skips` stays a problem), a copy's refused feel ask `copy ctx: feel: ... (refused: skipped with its own nothing answer)`, `objects: ...: its own play '...' was refused in the frame it became ours: played now`, and `world: ... moved here with no Link of ours at it: not a push of ours, not sent`. `host: spawn guard: refused player ...` stays a problem (a real signal).

Row 2224 (0152): a refused Steam lobby join, `Steam: Steam did not let this game into that lobby (a wrong code, the host left, or not friends)` from the host or the multiplayer tab, is context (shown to the player, like the other join refusals). Other `Steam: ...` failures stay problems.

Filter-43 (0152) quiets routine lines of v0.15.1 reports: the setup page's `hv preflight: <player> <check> fail`; `copy ctx: ... (seen, not refused)`; a carried puppet's `AS variables (row 307) are not written while carried`; the `boss aim guess:`, `objects: look guess:` and `enemy form: form shot|water|wall|root guess:` notes; `navi: ... is not out / not on the actor list ... (not sent)`, `drops: asked for the drops of ... (not sent)` and `objects: rolled ... (not sent)` (each is sent again once the game is back in the room); an ocarina `note, not sent (our command is not playing the Ocarina)`; `boss copy anim` lines with `gave up 0` and either no refused own ask or `extrapolated 0%, starved 0%` (then any refused own-ask count: the copy's one-writer gate at work); and `boss aim: ... not steered (N4 failed: ...)`. The `net: ways:` lines are way lines, listed under `Ways to the host` and never counted. Refused writes, non-zero counts and a lost Steam way stay problems. A code mod's own `coop: mod <name>: label_set refused: ... (said once)` is quiet too (a note for the mod's author); its other refusals (for example of data_set) stay problems.

Also quiet (0152, rows 2534 and 2541): a `boss door guess:` note (the lines that overturn it, such as a refused door ask, are lines of their own) and `scrubs: brother ... stunned in its owner P<n>'s game: shown here, not sent` (the owner's game sends the hit). Other scrub `not sent` lines stay problems.

Filter for row 2196 (0152): `coop: bosses: a boss copy's CCT move state has one writer, ...` says the gate is on, so it is routine (both filters).

Rows 2232 and 2110 (0152): a puppet's refused gear put that is asked again (`... (returned 0): refused, ...; not worn, asked again in N ms (try i of K)`) is routine (both filters); `... not worn, given up after K tries` stays a problem.

Row 2233 (0152): `host: refused a connection, reason 9: the host did not let <name> in` (the host's own choice, with or without ` (and keeps them out)`) is routine; `puppet: live use: P<n> family <f> off until the scene changes (...): their donor shows it` (a designed fallback) is context. Both filters.

Row 2244 (0152): `save: asked our game for its own autosave (an event's end request), for the test commands' autosave: the game's own gate may refuse it` is the ask itself, so it is routine (both filters); a failed or refused save stays a problem.

Row 2267 (0153): routine (both filters) are the link-down navi notes `navi state: ... sending NAVI_STATE (not sent)` and `navi: our Npc_Navi is out at ..., sending NAVI_SAMPLE (not sent)`; `unstuck: you kept falling: refused: unstuck: not while you are down` and the same refusal of a pressed Unstuck, `unstuck: refused: unstuck: not while you are down` (every other reason stays a problem); `boss aim: <actor> lost its target: ...: its own AI picks again` (still in the crash tail); and a boss's watched `copy key` count line with `0 uncancelled, 0 refused` (any other number in either stays a problem).

Row 2305: routine (both filters) are the test script's `test hit <name> <addr>: refused, out of reach: ...` and a boss intro asked late, `boss: <scene event>: our game asked it again N s after it ended here, not taken (refused at the request): one intro per fight`. Every other refusal stays counted.

Filter-45 (0152, rows 2511-2514): routine (both filters) are a fall rescue's `unstuck: you kept falling: ... place move to ...: asked (...)` (`NOT asked` stays counted) and the Trial of Courage's two save waits, `rogue: kit: our game's gate refuses for its cooldown after a save: waited for (...)` and `rogue: kit: our autosave asked again (its window ended refused)`. The Trial's `the menu stayed open, so your game could not save: no run. ...` message to the player is context.
