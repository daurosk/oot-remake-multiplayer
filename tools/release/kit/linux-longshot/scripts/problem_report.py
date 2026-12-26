#!/usr/bin/env python3
"""Problem reports for the Linux kit (docs/problem-reports.md): the twin of the Windows kit's problem-report.ps1 and
problem-send.ps1, in one file. Standard library only.

The co-op module's problems from the finished game sessions (its warnings and errors, lines saying something failed,
was refused, gave up, timed out or was lost, faults the guard caught, crashes), masked as collect-logs masks its zip
(addresses, MAC addresses, the user and PC names, invite codes, passwords) and players' names, each problem in one
report only. With sending on (asked at the first start, Yes by default), the report of a game that had a problem or a crash
(and Longshot's new crash records, masked the same way) goes to the Squadala! report bot after the game closes, never
to Longshot. A quiet session sends nothing.

  problem_report.py at-start      start.sh: asks once (Yes in 20 s), then the local report or the queue (sent in the
                                  background)
  problem_report.py after-game-bg start.sh, once the game closed (a crash too): after-game in the background
  problem_report.py after-game    the report of those sessions, queued and sent
  problem_report.py send-pending  send what is queued
  problem_report.py now           a report at once, whatever the answer
  problem_report.py on|off|send|nosend   the answers (start-squadala.sh --problem-reports ...): off turns sending off too
  problem_report.py player-watch-bg PID  start.sh, right before the game: player-watch in the background
  problem_report.py player-watch PID     beside the game: sends what the player reports from the game's Report page, whatever
                                  the automatic reports' answer is (only a pressed Send makes a report)
  problem_report.py player-form   start-squadala.sh --report (the menu entry "Squadala - Report a problem"): asks what went
                                  wrong in a small dialog (else in the terminal) and sends it when the player says so
  problem_report.py note-on|note-off     the "What happened?" box after a sent crash report (on unless turned off)
  problem_report.py fault-map     start.sh: exit 0 when a recent crash record says the GPU device was lost (RX_VK_FAULT_MAP=1)

Files (data/logs): problem-reports.json (local reports' answer, sessions read, problems reported), problem-send.json
(sending's answer, a random install id, crash records sent, the note box's answer), coop-report-<date>.zip (the newest 10), problem-send/
(the queue; sent/ and held/ keep copies; result.txt the last result).
"""

import calendar
import threading
import collections
import hashlib
import io
import ipaddress
import itertools
import json
import os
import re
import secrets
import select
import ssl
import subprocess
import sys
import shutil
import tempfile
import textwrap
import time
import unicodedata
import urllib.error
import urllib.request
import zipfile
from pathlib import Path

try:
    import fcntl
except ImportError:  # (not Linux: the unit tests on Windows; nothing runs at the same time there)
    fcntl = None

# The module's problems, as problem-report.ps1's (case-sensitive; the (?i:...) parts are not)
PROBLEM_LINE = re.compile(
    r"(?i:warning|error): coop|coop: (?:link ended|rejoin try \d+ failed): |coop: .*\b(?:fail\w*|could not|couldn't|refus\w*|not taken|gave up|"
    r"giving up|stuck|lost|timed out|not written|not sent|damaged|mismatch\w*|wrong)\b|coop: guard: a fault|\brow 502 guard\b|"
    r"\brow (?:1149|2367) guard\b|\bnvn: (?:BeginRecording while recording|command buffer 0x[0-9a-f]+ names slot \d+|pool class \d+ link \S+ is not a block)|"
    r"\bCRASH\b|\bcrash record\b|\b(?i:fatal error|unhandled exception)\b|"
    r"\bmem: commit of .* failed \(error \d+\)|\bmem: Windows is out of memory|\bstill refused after \d+ s at the commit limit"
    r"|\bboss end: .*: missing |\bboss watch: .* end .*: drifts (?!anim=0 verb=0 life=0 parts=0)")
PROBLEM_ROUTINE = re.compile(
    # filter-38 (0144): the Mods start list line and the "changes at the next start" line carry a mod's own name
    r'coop: mods: .+ \([^()\s]+ [^()]*\): (?:on|off)(?:, game files)?(?:, code)?\s*$|coop: mods: .+: "[^"]*" changes at the next start\.\s*$|'
    r"coop: enemy form: form gauge: the containers are stuck \([^)]*\): the game's refresh asked|"
    r"coop: host: boss fight: .* owner changes \d+ \(|coop: pose: |coop: actors: in \d+ s|invite code is made|camera lost, markers off|"
    r"coop: flags: (by the game's events|native)|so far; |coop: objects: list head|[\w)]/s\b.*[\w)]/s\b|"
    r"local co-op: launcher: \d+ started, \d+ ran already, [1-9]\d* did not start; [^:]*\blost \[\], [^:]*: Local co-op: \d+ games need about 4 GB of video memory each; this PC's .* has [\d.,]+ GB\. Play with fewer players on this PC, or online with a second PC\.\s*$|"
    r"local co-op: launcher: \d+ started, \d+ ran already, [1-9]\d* did not start; [^:]*\blost \[\], [^:]*: Local co-op on one Steam Deck needs Desktop Mode \(or a docked screen in Desktop Mode\): Game Mode shows one game window at a time\.\s*$|"
    r"coop: save: asked our game for its own autosave \(an event's end request\), for the test commands' autosave: the game's own gate may refuse it\s*$|coop: flags: traffic:|coop: host: (stopping; relayed|flags relayed)|coop: event run: .*non-member pauses? refused|the first non-member pause refused|coop: bosses: (boss )?shots?:|coop: objects: copies: \d+ own plays refused|coop: pvp native: (?!the client refused)|coop: pvp stun: (?:ended|our Link plays )|coop: drops: .*unloaded here, not taken|server refused: server full|server the host ended the session|coop: actors: '.*' not made: a copy enemy's own shot|coop: save: our game's gate took the autosave ask( \(an earlier ask was still marked\))? after \d+ refusals|coop: ocarina heard: .*: a replay \(its cell is in a puppet block\): not sent|coop: world: .*: the mover put it down whole: ours not sent|coop: pvp: our Link's life -?\d+ -> -?\d+ \(the game's hit was not taken\)|coop: stuck load: it ended after all|coop: title: a load never ended last time|coop: puppet: P\d+ real Player's poses, last \d+ frames: .*\b0 refused\b|coop: host: refused a connection, reason 11\b|coop: host: refused a connection, reason \d+: the host left before answering|a load window open for \d+ s(?=.*title menu up: (?!no))|CRASH:\s+(?:x\d+\b|\[x\d+)|coop: host: relay: the relay refused this host: another host has this room name|coop: host: UPnP: could not remove the forward of UDP port \d+: the router drops it by itself|local co-op: launcher: \d+ started, \d+ ran already, 0 did not start; [^:]*\blost \[\], [^:]*$|coop: lift: P\d+'s copy is left to our Link's lift \(.*\), not asked: asked already in this lift|coop: drops: .* lost, actor deleted|coop: puppet: P\d+: create refused \d+ times; trying again every 5 s|coop: hearts: save check: .*-> refused: a (?:randomizer seed|mod's saved values list) is served|coop: multiplayer tab: host: a pasted answer code was not taken: (?!.*could not be used)|coop: puppet: P\d+ lift: our Link's lift would take it, but its game is known to refuse \(.*\): not left to the game, placed again|coop: puppet: P\d+.s real Player is taken out from under our thrown Link|coop: drops: .*, actor kept|coop: puppet: P\d+: Ocarina module 0x|worn again \(gear-refused-0130\)|coop: world: .*sign word .* not written: holds .*\(a pointer or two floats\)|coop: frame: \d+ of \d+ calls of our frame work took over| frame: [\d.]+ ms ours=[\d.]+ ms top=|coop: world: .*: the mover's break came: ours not sent|coop: teleport: .* asked to come here: refused(?: \(off\)|, reason [123]\b)|coop: host: UPnP: the router refused to forward UDP port \d+|coop: flags: count 0x[0-9a-f]+ \+\d+ here was a pickup another player had taken|coop: scrubs: .* hit by another game's hit given here: not sent back|coop: boss: Dm_\w+_BossOut: our game asked it again, not taken .*\(one per game\)|coop: boss: our boss left its pre-battle phase or lost life here|coop: native player: P\d+'s copy's own PreAbyss .*its player's game judges its fall|coop: host: player \d+: \d+ flag change\(s\) refused just after the host's save load|coop: seed gate: the host's game refused this one for the randomizer seed|coop: flags: reward .* got here while another player's copy of the same reward had come: put back, not sent|coop: drops: .* listed again but taken or lost meanwhile: deleted|coop: save: player \d+ asked for our save again within 10 s: ignored|coop: lift probe: the manager refused our Link's request|coop: bosses: .*: copy key .* \(0x[0-9a-f]+\): \d+ put back(?:, \d+ lag pairs, \d+ catch-ups, 0 uncancelled)?, 0 refused|coop: world: .*: another game's life 0 not written: our Link moves it|coop: save: our game's gate refused the autosave ask \((?:step 3, )?its cooldown after a save, \+0x15c = [\d.]+\): asked again every|server refused: the host restarted its server \(it has a new join password now\)|coop: server refused: the host took you out of the game|coop: save: the host's save not written: this game uses its own saves \(|coop: refused\s*$|coop: cutscene: our game started the story cutscene .*: not sent|coop: save: resync from host: refused \(not a guest in a session|coop: host: refused a connection, reason 4\s*$|coop: hearts: save check: MaxLife (?P<ml>\d+) expected (?P=ml)\b.*refused: no one-time list|coop: sound count |the owner's move was not taken by the game \(3: its slot had taken a request this frame\)|Multiplayer page says: Turned away: wrong protocol version|the join was turned away \(wrong protocol version\)|server refused: wrong protocol version|(?:server refused: |Multiplayer page says: Turned away: |the join was turned away \()the host plays another randomizer seed than this game|"
    r"coop: host: messages the server could not send: reliable 0, unreliable \d+(?: \([^)]*\))?; players dropped to rejoin 0\s*$|"
    r"coop: horse hit: horse copy hit \(P\d+'s Epona, counted \d+\): not sent: not ours \(an enemy's or another player's\)|coop: native player: P\d+'s copy's own PreDie \(.*\) not taken: its player's game judges its death|"
    r"coop: cutscene: our game started \S+: not sent \(it changes the player's own things\)|coop: bosses: .*: its move started over as ours was not taken by the game \(3: its slot had taken a request this frame\)|"
    # filter-32 (0144): a held Link's own void-out not taken, a made actor the game has not run yet
    r"coop: lift: our held Link's own PreAbyss \(the game's void-out reaction\) not taken(?:: it is in P\d+'s hands| \d+ times in this hold)|: kept and waited for \(not a failed create\)\s*$|coop: bosses: .*: aim slot \d+: owner \(.*\), ours before \(.*\): ours: no place: not written \(it aims as its own\)\s*$|"
    # filter-34 (0144): our start, story end or pickup share not sent as no session is up (co-op idle, stopped, refused)
    r"coop: (?:dungeon|cutscene|pickup share): .*not sent \(not in a room: [^)]*\)|"
    # filter-40 (0144): the designed Solo chat note (the box says Host or Join first)
    r"coop: chat not sent \((?:no session: Solo|co-op off: a code mod)\)|"
    # filter-39 (0144): v0.15.0 diagnostics: lift probe, copy ctx 60 s counters and start-up config, live use, all-zero host summaries, awake hold
    r"coop: puppet: P\d+ lift probe(?: \(changed\))?: held (?!.*\brefus)|"
    r"lift probe: \S+ no longer held|"
    r"coop: copy ctx: 60 s: .*; refused copy 0 seat 0(?: \(refuse off\))?; .*leaks 0, stale 0, full 0, |"
    r"coop: live use: copy shot guard (?:on|off) |"
    r"coop: copy ctx: refuse (?:on|off) \(LICHII_COOP_COPY_CTX_REFUSE=0 turns it off\)|"
    r"coop: copy ctx guess: |"
    r"coop: copy ctx: feel requests \([^)]*\) wrapped: refused inside another player's copy's update \(counted\)|"
    r"coop: puppet: live use: P\d+ given \d+ edges \(.*copy feel refused 0 \(family off: |"
    r"spawns refused \(fix-spawn-grief-0144\): (?!.*\b[1-9]\d*\b)|"
    r"save load fence: refused 0, acks \d+, acks refused 0, timed out 0\s*$|"
    # filter-42 (0151): designed notes still counted in kit v0.15.0 (row 1912): feel totals, awake counter, refused feel ask, own play played now, pusher-owned block moved
    r"coop: copy ctx: feel \(totals\): |"
    r"coop: awake: held now \d+ \(cap \d+\), holds \d+, cap skips 0(?:, refused skip asks \d+ calc, \d+ level, \d+ tier)?\s*$|"
    r"coop: copy ctx: feel: .* asked .* \(refused: skipped with its own nothing answer\)\s*$|"
    r"coop: objects: \S+: its own play .* was refused in the frame it became ours: played now|"
    r"coop: world: \S+ \S+ moved here with no Link of ours at it: not a push of ours, not sent \(the pusher.s game owns it\)|"
    r"coop: awake: held \S+ of player \d+: its game's far-skip is refused \(requests |"
    # filter-43 (0152): routine lines of kit v0.15.1 rows 2014-2130 (red setup checks, watched copy writes, guess notes, lines not sent while the link is down, unsteered boss)
    r"coop: hv preflight: .+ fail\s*$|"
    r"coop: copy ctx: .*\(seen, not refused\)\s*$|"
    r"coop: puppet: P\d+ \S+: carried: its player's AS variables \(row 307\) are not written while carried|"
    r"coop: boss aim guess: |coop: objects: look guess: |coop: enemy form: form (?:shot|water|wall|root) guess: |"
    r"coop: navi: our Npc_Navi (?:is not on the actor list|is not out), sending NAVI_SAMPLE \(not sent\)\s*$|coop: drops: asked for the drops of .+ \(not sent\)\s*$|coop: objects: rolled \S+ shared as made \d+ \(not sent\)\s*$|"
    r"coop: ocarina heard: .*: note, not sent \(our command is not playing the Ocarina\)\s*$|"
    r"coop: objects: boss copy anim .*\bgave up 0, own asks refused (?:0\b|\d+;.*: extrapolated 0%, starved 0%;)|"
    r"coop: boss aim: \S+ not steered \(N4 failed: .*\): one owner, it goes at the owner's Link\s*$|"
    # quiet-mod-label-refused-0152 (row 2194): a code mod's own bad label call, a note for the mod's author
    r"coop: mod [a-z0-9][a-z0-9._-]{0,47}: label_set refused: .*\(said once\)\s*$|"
    # quiet-cct-writer-line-0152 (row 2196): the gate is on; the rule does not cover "not wrapped" / "off by LICHII_COOP_CCT_GATE"
    r"coop: bosses: a boss copy's CCT move state has one writer, |"
    # tooling-problem-filter-gear-retry-0152 (rows 2232, 2110): a refused gear put that is asked again; the give-up counts
    r"coop: (?:puppet: )?P\d+ wears [a-z ]+ '[^']*' \(returned 0\): refused, .*; not worn, asked again in \d+ ms \(try \d+ of \d+\)\s*$|"
    # tooling-problem-filter-denied-liveuse-0152 (row 2233): the host said no to a player; the host's own choice
    r"coop: host: refused a connection, reason 9: the host did not let .* in(?: \(and keeps them out\))?\s*$|"
    # tooling-problem-filter-run-teleport-0152 (row 2316): /teleport is off while a run is on, by design
    r"coop: rogue: /teleport refused: a run is on\s*$|"
    # tool-problem-filter-refusals-0152 (row 2305): the test script's hit out of a boss's reach; one intro per fight
    r"coop: test hit \S+ 0x[0-9a-f]+: refused, out of reach: |"
    r"coop: boss: \S+: our game asked it again \d+ s after it ended here, not taken \(refused at the request\): one intro per fight(?: \(asked as [^)]*\))?\s*$|"
    # fix-problem-filter-boss-asked-0152 (row 2368): a note of each event the game asks for, not a failure
    r"coop: boss: the game asked the event '[^']*' \(not taken\)(?:: refused by co-op)?\s*$|"
    # fix-problem-filter-variation-put-0152 (rows 2376-2378): the feint test log's line of a copy's move, not a failure
    r"coop: bosses: \S+: variation put in, not taken yet: verb \d+ (?:plain|'[^']*') \(seq \d+\)(?: after \d+ more plain)?\s*$|"
    # fix-problem-filter-boss-cct-0152 (row 2386): a boss copy's own move-state ask, refused by design (one writer)
    r"coop: bosses: boss copy CCT: \S+: its own ask for move state \d+ refused \(its owner's \d+\): one writer, the body stays in its owner's state \(design-boss-rally-0151 P-B\)\s*$|"
    r"coop: bosses: boss copy CCT: \S+: own asks refused \d+ while a copy \(design-boss-rally-0151 P-B\)\s*$|"
    # tooling-problem-filter-zzl-0152 (row 2267): link-down navi notes, a fall rescue refused while down, the boss aim's own fallback
    r"coop: navi state: ours type \d+ lock \d+ hidden \d+ target (?:none|P\d+ \([^)]*\)), sending NAVI_STATE \(not sent\)\s*$|"
    r"coop: navi: our Npc_Navi is out at [-\d. ]+ from our Link, sending NAVI_SAMPLE \(not sent\)\s*$|"
    r"coop: unstuck: (?:you kept falling: refused: unstuck: not while you are down \(|refused: unstuck: not while you are down\s*$)|"
    r"coop: boss aim: \S+ lost its target: slot 0 holds no actor for \d+ ms \(kind [^)]*\): its own AI picks again|"
    # fix-linux-child-env-steam-0152 (row 2098): the loader's notice of Steam's 32-bit overlay in a helper's LD_PRELOAD (a
    # v0.15.0 module said it as the merge's "ERROR: ld.so: ..."; later ones as "ld.so note (not an error): ...")
    r"coop: merge: (?:ERROR: ld\.so|ld\.so note \(not an error\)): object .* from LD_PRELOAD cannot be preloaded .*: ignored\.?\s*$|"
    # filter-45 (0152): a fall rescue that was asked, the Trial's cooldown wait and second autosave ask (rows 2511, 2512, 2514)
    r"coop: unstuck: you kept falling: (?:fight arrival|entrance) .+ of .+: place move to -?[\d.]+ -?[\d.]+ -?[\d.]+: asked \([^)]*\)\s*$|"
    r"coop: rogue: kit: our game's gate refuses for its cooldown after a save: waited for \((?:not measured yet|about \d+ s)\)\s*$|coop: rogue: kit: our autosave asked again \(its window ended refused\)\s*$", re.I)
# CONTEXT lines (filter-13): a notice the player already reads in the game. Never a report by itself and not counted, but
# kept in the text of a report sent for other lines (it explains stale-pack lines). PAIR lines: a problem only when the
# same report also has PAIR_NEEDS (the create's abandon line); alone they are routine.
PROBLEM_CONTEXT = re.compile(
    # fix-client-disconnect-why-0152: why each link to the host ended, and each failed rejoin try: kept with a report
    # (its "link keeps ending" warning, the same cause again and again, is the problem)
    # filter-45 (0152): the Trial's "menu stayed open" message to the player
    r"coop: rogue: the menu stayed open, so your game could not save: no run\. Press Start run again and close the menu\.\s*$|"
    r"coop: link ended: |coop: rejoin try \d+ failed: |"
    r"coop: look: the \S+ wardrobe's step failed \(bad allocation\): tried again at the next step|coop: look: the look worker's pass failed \(bad allocation\): tried again at the next one|"
    r"warning: coop: the game was not started with Start Squadala|warning: coop: memory: low: |warning: coop: this game's network thread ran \d+ ms late|warning: coop: host: the server's thread ran \d+ ms late|"
    r"warning: coop: no packets from the server for \d+ ms|warning: coop: connection lost; reconnecting|coop: host: player \d+ left: .*\(timed out|"
    r"(?:server refused: |Multiplayer page says: Turned away: |the join was turned away \()(?:wrong join password|this host asks for its join password on its own network too)|"
    r"coop: host: refused a connection, reason 6\b|too many wrong join passwords from one (?:address|Steam player|relayed player): it is turned away for \d+ s\s*$|"
    r"a new join password typed: not taken: the join password is shorter than \d+ characters\s*$|"
    r"coop: host: refused a connection, reason 9: .*'s knock was replaced by a new one from the same address\s*$|"
    r"coop: host: UPnP: could not remove the forward of UDP port \d+: remove it in the router's page|"
    r"coop: host: UPnP: could not forward UDP port \d+: the router already forwards it to another device|"
    r"coop: host: UPnP: could not renew the forward; trying again in 60 seconds|"
    r"coop: pause world: the map change event \S+ is refused while the world runs under a menu|"
    r"coop: scene flow: the map change event \S+ is refused: the way back to the title has pressed Title Screen|"
    r"coop: cutscene: our game started \S+: not sent \((?:a part of a gift scene|the game has no event setting of that name|it changes the player's own things|it turns a room of each game's own)|"
    r"coop: host: relay: a guest asked for the direct way: not taken, they come through the relay\s*$|"
    r"coop: enemy form: not taken again: |coop: pvp stun: P\d+'s copy never showed the stun pose in \d+ ms \(last |coop: objects: share a hit for our enemy that was not here was lost \(\d+ from player \d+\)|"
    r"(?:server refused: |Multiplayer page says: Turned away: |the join was turned away \()the host banned you from this game|coop: bosses: .*: ours held '.*' \(brain -?\d+, action (?:-?\d+|none), life -?\d+\) \d+ s with no hit(?:, moved [\d.]+ m)?: stuck, its AI chooses again \(\d+ of \d+\)\s*$|"
    r"coop: save: our game(?: is in its autosave cooldown for longer than the wait and its last save is more than \d+ s old| did not save within \d+ s of the ask \([^)]*\)|'s autosave is off \(its own setting\)): sending our last save on disk|coop: save: our game's own gate refused the autosave the whole window: the guests get our last save on disk\s*$|coop: save: our game's gate (?:refused the autosave ask|refuses the autosave ask for its player state alone) \((?:step 4, a player state it does not save in \(a talk or a cutscene\), [^)]*\): asked again every|step 2, [^)]*\) after \d+ refusals: the guests get our last save on disk at once)|"
    r"coop: host: refused a connection, reason 3\b|coop: voice: microphone .* is not connected; silence until it is back\s*$|local co-op: launcher: \d+ started, \d+ ran already, 0 did not start; [^:]*\blost \[\], [^:]*: Not enough free memory for \d+ games? \(about [\d.]+ GB needed, \d+ GB free: RAM \+ page file\)\. The game may close: close other programs(?:, or [^.]*)?\.\s*$|"
    r"warning: coop: title: save list: not read again after \d+ s \(.*\): still watched\s*$|coop: host: messages the server could not send: reliable \d+, unreliable \d+(?: \([^)]*\))?; players dropped to rejoin 0\s*$|"
    r"coop: server refused: the host did not let you in|coop: host: refused a connection, reason \d+: the game speaks protocol \d+, older than this server's \d+|coop: look: no puppet pack at [^\n]*(?:a whole new pack waits in _coop-puppet\.new|the kit's start said: made while a Squadala game was running)|coop: voice: microphone .*\((?:only silence|Off in Longshot)\): the others hear nothing\s*$|"
    # filter-36 (0144): the designed stop of a teleport after 'connection lost; reconnecting' (that line is context too)
    r"coop: teleport: stopped: the connection was lost\s*$|"
    # filter-37 (0144): the designed keep of a dungeon event start after 'connection lost; reconnecting' (that line is context too)
    r"coop: dungeon: our game started the event \S+: not sent \(reconnecting\): kept until we are back\s*$|coop: dungeon: our event \S+ begun while not connected: not sent \(its event is over\)\s*$|"
    # quiet-cutscene-theirs-0152: the designed keep of a cutscene another player started here first (row 176)
    r"coop: cutscene: our game started the story cutscene \S+, which player \d+ started here earlier \(held for us\): theirs, not sent\s*$|"
    # fix-darklink-takeover-restart-0152 (row 2471): our Dark Link's body ended with no session up: nobody to tell
    r"coop: dark link bodies: our Dark Link's body ended \(no session or switched off\): off said \(epoch \d+\) \(no session: not sent\)\s*$|"
    # tooling-problem-filter-steam-lobby-0152 (row 2224): a refused Steam lobby join is shown to the player
    r"coop: (?:host|multiplayer tab): Steam: Steam did not let this game into that lobby \(a wrong code, the host left, or not friends\)\s*$|"
    # tooling-problem-filter-denied-liveuse-0152 (row 2233): a puppet's designed fallback to its donor's live use
    r"coop: puppet: live use: P\d+ family .* off until the scene changes \(\d+ mismatches in \d+ s\): their donor shows it\s*$")
PROBLEM_PAIR = re.compile(r"coop: puppet: P\d+: request 0x\w+ in handle slot 0x\w+ timed out before it gave an actor")
PROBLEM_PAIR_NEEDS = "its create timed out"
# CENSUS lines (flag census, design-flag-census-0142): the flags the game wrote that no list of ours has. Never a problem
# and not counted; in a report sent for other lines they are its last section, "Flags no list has", uncut to 1000.
PROBLEM_CENSUS = "coop: flags: census: "
PROBLEM_CENSUS_CUT = 1000
# WAY lines (design-room-direct-way-0144 E): how each room guest reached the host (the host's "direct way: guest let
# through" / "direct way: no, <why>", the guest's "direct way: result" / "direct way: silent"). Never a problem and not
# counted; in a report sent for other lines they are their own section, "Ways to the host". (as problem-report.ps1)
PROBLEM_WAY = re.compile(r"coop: (?:host: direct way: (?:guest let through|no, )|join: direct way: (?:result |silent )|net: ways: )")
# A start merge that failed or timed out: the report keeps the last PROBLEM_MERGE_KEPT lines of the tool's own output
# before it (context: in the text, not counted).
PROBLEM_MERGE_END = re.compile(r"coop: merge: (?:ended with \d+ after|did not end in \d+ ms|could not be started)")
PROBLEM_MERGE_FAILED = re.compile(r"coop: merge: (?:ended with [1-9]\d* after|did not end in \d+ ms \(timed out\))")
PROBLEM_MERGE_KEPT = 5
# (fix-merge-game-files-unread-0152: its first lines, why it ran without the game's files, kept beside those)
PROBLEM_MERGE_GAME = "coop: merge: Game files:"
# The multiplayer tab's lock line: not a line of its own, one line with the largest N from 500 ms
# The module's own start line ("coop: build v0.14.1, protocol 25"): which module made a session (player text: untrusted).
PROBLEM_MODULE = re.compile(r"coop: build (?:[A-Za-z]+ )?([A-Za-z0-9._+-]{1,40}), protocol (\d{1,4})\b")
SESSIONS_LISTED = 20
# (crash-context: a run that ended in a CRASH record brings its last coop: lines before the CRASH line, not counted: the
# newest CRASH_TAIL_RUNS crashed runs of one report)
CRASH_TAIL_LINES = 30
CRASH_TAIL_RUNS = 3
# (tooling-crash-record-boss-brains-0144, row 1313: every boss brain line of the run before the crash goes with them, the
# newest CRASH_BRAIN_LINES, in the log's order: the 523 discriminator "a copy's brain verb is N, the owner's M", "its own
# AI started again (brain 0)", "put back ... refused", "held from the owner's first state", "ours held ... (brain N";
# fix-crash-gohma-fight-update-0152: and whom a boss was set at, its refills and a target that was gone ("boss aim: ...")
CRASH_BRAIN_LINES = 60
CRASH_BRAIN = re.compile(r"coop: bosses: .*(?:brain verb|\(brain \d|started again|put back|owner's first state)"
                         r"|coop: boss aim: .*(?: refill|refill: | is gone| goes at |lost its target)")
# fix-crash-record-fatal-text-0144 (rca-crash-hos-fatal-ai-0144): Longshot's own start lines of the mods' switched ExeFS
# patches ('mods: <mod>: its ExeFS patches are on/off at this start (built in behind a switch)', then 'mods: ExeFS patches:
# N of M switched mods on; ...') go with them too: which code mods were on in the run that crashed. The run's first
# CRASH_EXEFS_LINES, in the log's order.
CRASH_EXEFS_LINES = 40
CRASH_EXEFS = re.compile(r"mods: .+: its ExeFS patches are (?:on|off) at this start|mods: ExeFS patches: \d+ of \d+ switched mods on")
# (tooling-problem-mem-lines-0144: Longshot's own commit-limit lines have no "coop:": problem lines, and the newest
# CRASH_MEM_LINES of them go with a crash's lines too)
CRASH_MEM_LINES = 10
CRASH_MEM = re.compile(r"\bmem: commit of .* failed \(error \d+\)|\bmem: Windows is out of memory|\bstill refused after \d+ s at the commit limit")
# fix-linux-report-abort-line-0152: glibc's own last words before abort() ("free(): invalid pointer"), the only thing that
# tells an overrun from a double free. Plain stderr lines, no prefix: in the run's longshot_log.txt, and in the start
# scripts' game-output*.log (start.sh and local-coop.sh: stdout and stderr), where a run is found by its run_id.
ABORT_LINE = re.compile(r"^(?:(?:free|malloc|realloc|calloc|memalign|malloc_consolidate|munmap_chunk|mremap_chunk|"
                        r"tcache_thread_shutdown|int_free|unlink_chunk)\(\): |double free or corruption|corrupted (?:size vs|double-linked)|"
                        r"invalid fastbin entry|break adjusted to free malloc space|Fatal glibc error: |(?:[^\s:]+: )?malloc\.c:\d+: |"
                        r"\*\*\* (?:stack smashing|buffer overflow) detected)")
ABORT_BEFORE = 5
ABORT_LINES = 3
ABORT_HEADING = "The C library stopped the game; its line(s), with the lines just before:"
CRASH_TAIL_HEADING = (f"Before the crash (the last {CRASH_TAIL_LINES} coop: lines of each crashed run, with every boss brain "
                      f"line before them (the newest {CRASH_BRAIN_LINES}) and the start's switched ExeFS patch lines, not "
                      f"counted):")
PROBLEM_LOCK = re.compile(r"multiplayer tab: the menu's lock (?:held|waited) (\d+) ms")
PROBLEM_LOCK_MIN = 500
NAME_AT = re.compile(r"player \d+ (?:joined|left): (?P<a>[^(]+?)(?= \(|$)|player \d+ '(?P<b>[^']+)'|"
                     r"Mods: player \d+ \((?P<c>[^)]+)\)|name '(?P<d>[^']+)'|"
                     r"join_lan: joining (?P<e>.+?)'s game on this network")
FILE_EXT = re.compile(r"^(?i:exe|dll|txt|log|ini|json|zip|cpp|hpp|h|ps1|cmd|bat|pak|sav|bin|png|dds|cfg|toml|md|nup|pdb|so|sh|py|buil|bfres|bflyt|blarc|bfarc|bfsha|bntx|bflim|bars|ainb|asb|pack|sarc|byml|bgyml|zs)$")
ZIPS_KEPT = 10
SEND_ASK_SECONDS = 20
# The question's version kept with the answer ("ask" in problem-send.json): 2 = the default-yes question (owner
# 2026-12-08). A kit whose answer is older (none, or the default-no question's) is asked once again.
SEND_ASK_VERSION = 2
RELEASE_TAG = re.compile(r"(?<![\w.])v\d+\.\d+\.\d+(?!\.\d)")


def is_release_version(version):
    """A kit sends by itself only when its VERSION.txt line holds a release tag (v0.14.1, v0.14.1-rc2); a dev/test
    build ('lane-0141', none) writes its local report and sends nothing (the 'now' command by hand still can)."""
    return bool(RELEASE_TAG.search(version or ""))
SEND_TIMEOUT = 15
# The address can change without a release: docs/problem-send-address.txt on main (first line not a # comment).
ADDRESS_LOOKUP = "https://raw.githubusercontent.com/daurosk/oot-remake-multiplayer/main/docs/problem-send-address.txt"
ADDRESS_LOOKUP_TIMEOUT = 4


def address_from_text(text):
    """The first line that is not a # comment, when it is an allowed https address ('' otherwise)."""
    lines = (text or "").splitlines()[:20]
    u = next((l.strip() for l in lines if l.strip() and not l.strip().startswith("#")), "")
    return u if re.fullmatch(r"https://[A-Za-z0-9.-]+(:\d+)?/[\w./-]*", u) else ""
SEND_MAX_TRIES = 30
SEND_MAX_DAYS = 30
SEND_KEPT = 10
SEND_NAMES = re.compile(r"^(?:problem-report\.txt|crash-record-[1-3]\.txt)$")
MAX_CRASH_BYTES = 64 * 1024
MAX_ZIP_BYTES = 200 * 1024
# A report the player sent from the game (player_reports): its first line, and the picture that may go with it alone.
PLAYER_HEADER = "Squadala! problem report: player report "
PLAYER_ZIP_BYTES = 900 * 1024   # (the bot's own limit for these)
PLAYER_TIMEOUT = 60             # (seconds: a picture on a slow line)
PLAYER_PICTURE_BYTES = 800 * 1024
COMMON_USERS = {"admin", "administrator", "user", "users", "owner", "player", "guest", "link", "zelda", "navi",
                "default", "public", "deck"}


# --- masking (log-mask.ps1's Protect-LogText) ------------------------------------------------------------------------

def mask_kind4(address):
    m = re.fullmatch(r"(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})", address)
    if not m:
        return ""
    o = [int(x) for x in m.groups()]
    if any(x > 255 for x in o) or address in ("0.0.0.0", "255.255.255.255"):
        return ""
    if o[0] == 127:
        return "loopback"
    if o[0] == 10 or (o[0] == 172 and 16 <= o[1] <= 31) or (o[0] == 192 and o[1] == 168) or (o[0] == 169 and o[1] == 254):
        return "lan"
    if o[0] == 100 and 64 <= o[1] <= 127:
        return "tailscale"
    if o[0] == 25:
        return "hamachi"
    if o[0] == 26:
        return "radmin"
    return "public"


def _ip6(address):
    a = re.sub(r"%.*$", "", address)
    if ":" not in a:
        return None
    try:
        ip = ipaddress.IPv6Address(a)
    except ValueError:
        return None
    return ip


def mask_kind6(address):
    ip = _ip6(address)
    if ip is None or int(ip) == 0:
        return ""
    b = ip.packed
    if ip.is_loopback:
        return "loopback"
    if b[0] == 0xFE and (b[1] & 0xC0) == 0x80:
        return "lan"
    if b[:6] == bytes([0xFD, 0x7A, 0x11, 0x5C, 0xA1, 0xE0]):
        return "tailscale"
    if (b[0] & 0xFE) == 0xFC:
        return "lan"
    if b[:4] == bytes([0x26, 0x20, 0x00, 0x9B]) and not any(b[4:12]):
        return "hamachi"
    return "public"


class Mask:
    """One per zip: the same address gets the same tag in every file."""

    def __init__(self):
        self.tags = {}
        self.counts = {}

    def tag(self, kind, key):
        key = key.lower()
        if key not in self.tags:
            self.counts[kind] = self.counts.get(kind, 0) + 1
            self.tags[key] = f"<{kind}-{self.counts[kind]}>"
        return self.tags[key]


RX_V6 = re.compile(r"(?<![\w:.])(?:[0-9A-Fa-f]{0,4}:){2,7}(?:\d{1,3}(?:\.\d{1,3}){3}|[0-9A-Fa-f]{0,4})(?:%[\w.-]+)?(?![\w:]|\.\d)")
RX_V4 = re.compile(r"(?<![\d.vV])\d{1,3}(?:\.\d{1,3}){3}(?![\d]|\.\d)")


def protect(text, mask, user, pc):
    if not text:
        return text
    t = re.sub(r"(?im)^([ \t]*[\w.]*(?:password|secret|token)\w*[ \t]*[=:])[ \t]*[^\s][^\r\n]*", r"\1 (removed)", text)
    t = re.sub(r"(?i)(?<![\w-])(--?[\w-]*(?:password|secret|token)[\w-]*)(?:[ \t]+|=)(?!-)\S+", r"\1 (removed)", t)
    t = re.sub(r"(?i)(invite code:?)[ \t]*[A-Z2-9][A-Z2-9-]{9,}", r"\1 (removed)", t)
    t = re.sub(r"(?<![0-9A-Fa-f:-])(?:[0-9A-Fa-f]{2}([:-]))(?:[0-9A-Fa-f]{2}\1){4}[0-9A-Fa-f]{2}(?![0-9A-Fa-f:-])", "<mac>", t)
    t = re.sub(r"(?<![\w.])[0-9A-Fa-f]{4}\.[0-9A-Fa-f]{4}\.[0-9A-Fa-f]{4}(?![\w.])", "<mac>", t)

    def v6(m):
        kind = mask_kind6(m.group(0))
        if not kind:
            return m.group(0)
        ip = _ip6(m.group(0))
        if ip.ipv4_mapped is not None:
            k4 = mask_kind4(str(ip.ipv4_mapped))
            if k4:
                return mask.tag(k4, str(ip.ipv4_mapped))
        return mask.tag(kind, ip.compressed)

    t = RX_V6.sub(v6, t)
    t = RX_V4.sub(lambda m: mask.tag(mask_kind4(m.group(0)), m.group(0)) if mask_kind4(m.group(0)) else m.group(0), t)
    t = re.sub(r"(?im)^([ \t]*server[ \t]*=[ \t]*)(?!localhost\b)([A-Za-z][\w.-]*)", r"\1<host>", t)
    t = re.sub(r"(?i)([A-Z]:[\\/]+Users[\\/]+)[^\\/\r\n\"'<>|:*?]+", r"\1<user>", t)
    if user:
        t = re.sub(r"(/home/)" + re.escape(user) + r"(?=/|$|[^\w])", r"\1<user>", t)
    for name, rep, least in ((user, "<user>", 5), (pc, "<pc>", 3)):
        if name and len(name) >= least and name.lower() not in COMMON_USERS:
            t = re.sub(r"(?i)(?<![\w])" + re.escape(name) + r"(?![\w])", rep, t)
    return t


def line_cut(line):
    """How much of a line a report keeps: the merge's and the look's lines end in a file's path (row 1098 lost it at 300);
    the randomizer's, the heart check's and the 'has no Liftable' lines end in their why (rows 1224, 1229); the flags' load
    window line ends in its reader misses, step and scene (row 2422)."""
    return 700 if re.search(r"coop: (merge|look|mods: randomizer|hearts: save check):|has no Liftable|a load window open for", line, re.I) else 300


def has_address(masked):
    """problem-report.ps1's last gate: anything still an address, a host name or a host with a port."""
    for m in re.finditer(r"(?<![\d.])\d{1,3}(?:\.\d{1,3}){3}(?![\d])", masked):
        if mask_kind4(m.group(0)):
            return True
    for m in re.finditer(r"(?<![\w:.])(?:[0-9A-Fa-f]{0,4}:){2,7}(?:\d{1,3}(?:\.\d{1,3}){3}|[0-9A-Fa-f]{0,4})(?:%[\w.-]+)?", masked):
        if mask_kind6(m.group(0)):
            return True
    # A PCI or USB vendor:device id (10de:25a2) reads like a host with a port. It passes only where a log writes it as
    # one: 'id vvvv:dddd' (the device lines; Mesa's software device has the vendor 10005), 'vk: policy: facts vvvv:dddd' before ' (arch' or ', driver id' (older
    # builds), 'vid:pid=vvvv:dddd' and '(vvvv:dddd) is the Steam Input pad' (controller lines). Anywhere else
    # 'abcd:2751' stays a host.
    ports = re.sub(r"(?i)(\bid |\bvid:pid=|\bvk: policy: facts (?=\S+ \(arch |\S+, driver id )|\((?=\S+\) is the Steam Input pad))(?:10005|[0-9a-f]{4}):[0-9a-f]{4}(?![\w:]|\.\w)", r"\1<pci>", masked)
    # (glibc's assert lines name their source: "malloc.c:2617" is no host with a port)
    ports = re.sub(r"(?<![\w.-])malloc\.c:(?=\d)", "<src>:", ports)
    if re.search(r"(?<![\w.<>-])[A-Za-z0-9][\w-]*(?:\.[\w-]+)*:\d{2,5}(?!\d)", ports):
        return True
    for m in re.finditer(r"(?<![\w.\\/-])(?:[A-Za-z0-9-]+\.)+(?P<tld>[A-Za-z]{2,63})(?![\w-]|\.\w)", masked):
        if not FILE_EXT.match(m.group("tld")):
            return True
    return False


def protect_names(text, names):
    for m in NAME_AT.finditer(text):
        n = next(g for g in m.groups() if g is not None).strip()
        if len(n) >= 2 and not re.fullmatch(r"<[a-z]+(-\d+)?>", n):
            names.add(n)
    for n in sorted(names, key=len, reverse=True):
        text = re.sub(r"(?<!\w)" + re.escape(n) + r"(?!\w)", "<name>", text)
    return text


def fingerprint(masked, exact=False):
    # exact (a census line): its hashes and counts are its content, so only the prefix goes; masked as a problem's,
    # two census lines naming other flags would share one print and the report would keep only the first.
    s = re.sub(r"^\[[^\]]*\]\s*", "", masked)
    if not exact:
        # design-boss-takeover-stuck-0153 P0: a stuck take-over's own state ("; plan ...") is no kind of its own
        s = re.sub(r"(take-over stuck: restarted \([^)]*?); plan [^)]*\)", r"\1)", s)
        s = re.sub(r"<([a-z]+)-\d+>", r"<\1>", s)
        s = re.sub(r"0x[0-9a-fA-F]+|\b[0-9a-f]{8,}\b", "#", s)
        s = re.sub(r"\d+(\.\d+)?", "#", s)
    return hashlib.sha1(s.encode("utf-8")).hexdigest()[:16]


# fix-crash-line-never-deduped-0152 (report 2197): a crash's own lines ("[hos <thread>] CRASH: ..."), the register and stack
# dumps left out. No routine or context rule is asked about them: a module's path in one (/home/x/.local/share/squadala/)
# matched a rule for rates.
CRASH_LINE = re.compile(r"^\s*(?:\[[^\]]*\]\s*)+CRASH:")
CRASH_DUMP = re.compile(r"CRASH:\s+(?:x\d+\b|\[x\d+)")
CRASH_PATH = re.compile(r"( at )/[^\n]*/(?=[^/\n]+\+0x[0-9a-f]+)")   # (Linux: the faulting module with its folders)
CRASH_PART = re.compile(r"CRASH: (?:host backtrace|guest backtrace|host registers|thread )")   # (what follows a crash's first line)
CRASH_FRAME = re.compile(r"([^\s/\\]+)\+(0x[0-9a-fA-F]+)")
CRASH_OWN = re.compile(r"(?i)longshot|hookshot")


def crash_groups(lines):
    """The CRASH lines of a run (masked, in order) as one list per crash: a new one starts at each first line."""
    groups, headed = [], False
    for t in lines:
        head = not CRASH_PART.search(t)
        if not groups or (head and headed):
            groups.append([])
            headed = False
        groups[-1].append(t)
        headed = headed or head
    return groups


def crash_key(group):
    """Which crash it is: its first line with the module+offset it stopped at, every other number blanked. Stopped in
    another module (libc, a driver: memcpy or abort() is one place for many crashes) or nowhere known: our first four
    frames of the host backtrace too."""
    head = next((t for t in group if not CRASH_PART.search(t)), group[0])
    s = re.sub(r"^\s*(?:\[[^\]]*\]\s*)+", "", head)
    at = CRASH_FRAME.search(s)
    s = re.sub(r"on thread .*? at ", "on thread # at ", s)
    s = re.sub(r"(?<![\w.])\?\+0x[0-9a-fA-F]+", "?+#", s)
    s = re.sub(r"(?<!\+)(?<!exception )\b(?:0x[0-9a-fA-F]+|[0-9a-f]{8,}|\d+(?:\.\d+)?)\b", "#", s)
    if not at or not CRASH_OWN.match(at.group(1)):
        frames = CRASH_FRAME.findall(next((t for t in group if "CRASH: host backtrace" in t), ""))
        if at and at.groups() in frames:
            frames = frames[frames.index(at.groups()) + 1:]
        s += "".join(" %s+%s" % f for f in [f for f in frames if CRASH_OWN.match(f[0])][:4])
    return "crash-" + hashlib.sha1(s.encode("utf-8")).hexdigest()[:16]


def line_kind(line):
    """"" (not a problem), "problem", "context", "pair" (see PROBLEM_CONTEXT), "census" (PROBLEM_CENSUS) or "way"
    (PROBLEM_WAY)."""
    if ABORT_LINE.match(line):
        return "problem"
    if CRASH_LINE.match(line):
        return "" if CRASH_DUMP.search(line) else "problem"
    if PROBLEM_CENSUS in line:
        return "census"
    if PROBLEM_WAY.search(line):
        return "way"
    if not PROBLEM_LINE.search(line) or PROBLEM_ROUTINE.search(line):
        return ""
    if PROBLEM_CONTEXT.search(line):
        return "context"
    if PROBLEM_PAIR.search(line):
        return "pair"
    return "problem"


def is_problem(line):
    return line_kind(line) == "problem"


# --- state ------------------------------------------------------------------------------------------------------------

def _read_json(path):
    try:
        j = json.loads(Path(path).read_text(encoding="utf-8-sig"))
        return j if isinstance(j, dict) else {}
    except (OSError, ValueError):
        return {}


def _write_json(path, obj):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + ".new")
    tmp.write_text(json.dumps(obj, indent=2), encoding="utf-8")
    os.replace(tmp, path)


def read_report_state(path):
    j = _read_json(path)
    sent = j.get("sent") if isinstance(j.get("sent"), dict) else {}
    return {"choice": j.get("choice") if j.get("choice") in ("on", "off") else "",
            "runs": [str(r) for r in j.get("runs") or []], "sent": {str(k): str(v) for k, v in sent.items()}}


def write_report_state(path, state):
    sent = dict(list(state["sent"].items())[-5000:])
    _write_json(path, {"choice": state["choice"], "runs": state["runs"][-200:], "sent": sent})


def read_send_state(path):
    j = _read_json(path)
    install = str(j.get("install") or "")
    return {"send": j.get("send") if j.get("send") in ("on", "off") else "",
            "install": install if re.fullmatch(r"[0-9a-f]{32}", install) else "",
            "asked": str(j.get("asked") or ""), "crashes": [str(c) for c in j.get("crashes") or []],
            "ask": j.get("ask") if isinstance(j.get("ask"), int) and not isinstance(j.get("ask"), bool) else 0,
            "note": "off" if j.get("note") == "off" else "on", "note_day": str(j.get("note_day") or "")}


def write_send_state(path, state):
    _write_json(path, {"send": state["send"], "install": state["install"], "asked": state["asked"],
                       "ask": int(state.get("ask") or 0), "crashes": state["crashes"][-200:],
                       "note": "off" if state.get("note") == "off" else "on", "note_day": str(state.get("note_day") or "")})


class Lock:
    """problem-send.ps1's two locks: 'reports' while a report is made, 'queue' while the queue is sent."""

    def __init__(self, logs, which, wait):
        self.path = Path(logs) / f".problem-{which}.lock"
        self.wait = wait
        self.f = None

    def __enter__(self):
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.f = open(self.path, "w")
        end = time.monotonic() + self.wait
        while True:
            try:
                if fcntl is not None:
                    fcntl.flock(self.f, fcntl.LOCK_EX | fcntl.LOCK_NB)
                return self
            except OSError:
                if time.monotonic() >= end:
                    self.f.close()
                    self.f = None
                    return None
                time.sleep(0.2)

    def __exit__(self, *a):
        if self.f:
            self.f.close()


# --- reading sessions -------------------------------------------------------------------------------------------------

def run_key(path):
    with open(path, "rb") as f:
        head = f.read(65536)
        size = os.fstat(f.fileno()).st_size
    m = re.search(rb"run_id: ([0-9a-f]{16,})", head)
    if m:
        return m.group(1).decode()
    return f"file-{size}-{hashlib.sha1(head).hexdigest()[:20]}"


def add_names(line, names):
    """The players' names a line gives where the module writes a name, added to names."""
    if "player " in line or "name '" in line or "join_lan: joining " in line:
        protect_names(line, names)


def log_names(logs, names):
    """The players' names in whole logs (the name lines only): for a crash record after a session read before."""
    for log in logs:
        try:
            with open(log, encoding="utf-8", errors="replace") as f:
                for line in f:
                    add_names(line.rstrip("\r\n"), names)
        except OSError:
            pass


def abort_block(lines):
    """The first C library abort of one run's lines, with the ABORT_BEFORE lines before it; [] when there is none."""
    before, block = collections.deque(maxlen=ABORT_BEFORE), []
    for line in lines:
        line = line.rstrip("\r\n")
        if ABORT_LINE.match(line):
            block = block or list(before)
            block.append(line)
            if sum(1 for t in block if ABORT_LINE.match(t)) >= ABORT_LINES:
                break
        elif block:
            break
        else:
            before.append(line)
    return block


def output_aborts(logs_dir):
    """{run_id: abort_block} of the start scripts' game-output*.log files, which hold many runs: a run goes from its
    run_id line to the next one, so an older run's abort is never given to a newer one. No such file: {}."""
    out = {}
    for path in sorted(Path(logs_dir).glob("game-output*.log")):
        run = [None]

        def run_of(line):
            m = _RUN_ID_LINE.match(line.rstrip("\r\n")) if "run_id:" in line else None
            if m:
                run[0] = m.group(1)
            return run[0]

        try:
            with open(path, encoding="utf-8", errors="replace") as f:
                for run_id, lines in itertools.groupby(f, run_of):
                    block = abort_block(lines) if run_id else []
                    if block:
                        out[run_id] = block
        except OSError:
            continue
    return out


def read_run(path, mask, user, pc, known, names=None, crash_tail=None, aborts=None):
    """One session: (key, events, module), events None for a known session; module is 'v0.14.1 (protocol 25)' from the
    module's start line, '' when the log has none (an older module). Players' names are masked once the whole session
    is read, with every name it gave (a problem line before the player's join line too) and those already in names
    (other sessions read now); the session's names are added to names. crash_tail (a list) gets the masked coop: lines
    before the session's first CRASH line."""
    names = set() if names is None else names
    key = run_key(path)
    if key in known:
        return key, None, ""
    module = ""
    lines = {}
    kinds = {}   # line -> "context" / "pair" / "census" (a plain problem is not in it)
    seen_kinds = {}
    lock_max, lock_line = 0, ""
    merge_tail = []
    merge_game = []
    coop_tail = collections.deque(maxlen=CRASH_TAIL_LINES)   # (line number, line)
    brain_tail = collections.deque(maxlen=CRASH_BRAIN_LINES)  # (row 1313: the boss brain lines)
    exefs_lines = []   # (fix-crash-record-fatal-text-0144: the start's switched ExeFS patch lines)
    mem_tail = collections.deque(maxlen=CRASH_MEM_LINES)   # (tooling-problem-mem-lines-0144)
    before_crash = None   # set at the first CRASH line
    run_id = None
    with open(path, encoding="utf-8", errors="replace") as f:
        for n, line in enumerate(f):
            line = line.rstrip("\r\n")
            add_names(line, names)
            if run_id is None and "run_id:" in line:
                rm = _RUN_ID_LINE.match(line)
                run_id = rm.group(1) if rm else None
            if before_crash is None:
                if "CRASH:" in line:
                    # (the last coop: lines and the boss brain lines, each once, in the log's order)
                    before_crash = [t for _, t in sorted(dict(list(coop_tail) + list(brain_tail) + exefs_lines + list(mem_tail)).items())]
                elif "ExeFS patches" in line and len(exefs_lines) < CRASH_EXEFS_LINES and CRASH_EXEFS.search(line):
                    exefs_lines.append((n, line))
                elif ("mem: " in line or "commit limit" in line) and CRASH_MEM.search(line):
                    mem_tail.append((n, line))
                elif "coop:" in line:
                    coop_tail.append((n, line))
                    if "coop: boss" in line and CRASH_BRAIN.search(line):
                        brain_tail.append((n, line))
            if not module and "coop: build " in line:
                mm = PROBLEM_MODULE.search(line)
                if mm:
                    module = f"{mm.group(1)} (protocol {mm.group(2)})"
            lm = PROBLEM_LOCK.search(line) if "menu's lock" in line else None
            if lm:
                ms = int(lm.group(1))
                if ms >= PROBLEM_LOCK_MIN and ms > lock_max:
                    lock_max, lock_line = ms, line.strip()
                continue
            if "coop: seen: " in line:   # (report-seen-tally: the first line of each kind with its count, 40 kinds; context)
                t = line.strip()
                kind = re.sub(r"\d+(?:\.\d+)?", "#", t.split("coop: seen: ", 1)[1])
                if kind in seen_kinds:
                    lines[seen_kinds[kind]] += 1
                elif len(seen_kinds) < 40 and t not in lines:
                    seen_kinds[kind] = t
                    lines[t] = 1
                    kinds[t] = "context"
                continue
            if "coop: merge: " in line:
                if PROBLEM_MERGE_END.search(line):
                    if PROBLEM_MERGE_FAILED.search(line):
                        for m in merge_game + merge_tail:
                            if m not in lines and len(lines) < 20000:
                                lines[m] = 1
                                kinds[m] = "context"
                    merge_tail = []
                    merge_game = []
                elif PROBLEM_MERGE_GAME in line:
                    if len(merge_game) < PROBLEM_MERGE_KEPT:
                        merge_game.append(line.strip())
                else:
                    merge_tail = (merge_tail + [line.strip()])[-PROBLEM_MERGE_KEPT:]
            kind = line_kind(line)
            if not kind:
                continue
            t = line.strip()
            if kind != "problem":
                kinds[t] = kind
            if t in lines:
                lines[t] += 1
            elif len(lines) < (20100 if CRASH_LINE.match(t) else 20000):   # (a crash is a full run's last lines)
                lines[t] = 1
    if lock_line and lock_line not in lines:
        lines[lock_line] = 1
    with open(path, encoding="utf-8", errors="replace") as f:
        abort_lines = abort_block(f)   # (fix-linux-report-abort-line-0152)
    if not abort_lines and aborts and run_id in aborts:
        abort_lines = aborts[run_id]
        for t in abort_lines:
            if ABORT_LINE.match(t):
                lines[t.strip()] = lines.get(t.strip(), 0) + 1
    events = {}
    crash = {}   # a crash's masked line -> its count
    for t, count in lines.items():
        if CRASH_LINE.match(t):
            masked = protect_names(protect(CRASH_PATH.sub(r"\1", t), mask, user, pc), names)
            if not has_address(masked):
                crash[masked] = crash.get(masked, 0) + count
            continue
        masked = protect_names(protect(t, mask, user, pc), names)
        if has_address(masked):
            continue
        fp = fingerprint(masked, kinds.get(t) == "census")
        if fp in events:
            events[fp]["count"] += count
        else:
            cut = 2000 if "CRASH:" in masked else PROBLEM_CENSUS_CUT if kinds.get(t) == "census" else line_cut(masked)
            events[fp] = {"line": masked[:cut], "count": count, "kind": kinds.get(t, "problem")}
    for group in crash_groups(crash):
        key_of = crash_key(group)
        for masked in group:
            fp = key_of + "-" + fingerprint(masked)
            if fp in events:
                events[fp]["count"] += crash[masked]
            else:
                events[fp] = {"line": masked[:2000], "count": crash[masked], "kind": "problem", "crash": key_of}
    if crash_tail is not None:
        stop = [ABORT_HEADING] + abort_lines if abort_lines else []
        for t in (before_crash or []) + stop:
            masked = protect_names(protect(CRASH_PATH.sub(r"\1", t.strip()), mask, user, pc), names) if t != ABORT_HEADING else t
            crash_tail.append("(a line with an address was left out)" if has_address(masked) else masked[:line_cut(masked)])
    return key, events, module


def write_zip(files, out):
    """files: {name: text or bytes}; a standard zip, '/' names, no folders. A half-written zip is removed."""
    out = Path(out)
    out.parent.mkdir(parents=True, exist_ok=True)
    tmp = out.with_name(out.name + ".part")
    try:
        with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as z:
            for name in sorted(files):
                data = files[name]
                z.writestr(name, data if isinstance(data, bytes) else data.encode("utf-8"))
        os.replace(tmp, out)
    finally:
        if tmp.exists():
            tmp.unlink()
    return out


def installed_time(kit_dir):
    """When the kit was installed (epoch seconds), or None when unknown: the later of VERSION.txt's mtime and the newest
    previous/<version>/ folder's. update.sh keeps the release's pack time on VERSION.txt (cp -p) and touches the kept
    old version's folder at the update."""
    try:
        at = (Path(kit_dir) / "VERSION.txt").stat().st_mtime
    except OSError:
        return None
    try:
        for d in (Path(kit_dir) / "previous").iterdir():
            if d.is_dir() and not d.name.endswith(".part"):
                at = max(at, d.stat().st_mtime)
    except OSError:
        pass
    return at


# fix-pack-make-crash-0144: the failed puppet pack make's own last lines (longshot-install.sh squadala_pack_fail_tail,
# data/logs/pack-make-failed.txt), masked, under their heading when a reported line is the game's 'no puppet pack' one (its
# why line holds 240 characters at most; a crash leaves the step it was on only here). Not counted. [] when none.
PACK_TAIL_HEADING = "The puppet pack make's last lines (it failed; not counted):"


def pack_tail(path, shown, mask, user, pc):
    if not path or not any("coop: look: no puppet pack" in s for s in shown):
        return []
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            got = [line.rstrip("\r\n") for line in f][:60]
    except OSError:
        return []
    out = ["", PACK_TAIL_HEADING]
    for line in got:
        if line.strip():
            m = protect(line, mask, user, pc)
            out.append(m[:300] + "..." if len(m) > 300 else m)
    return out


def update_lines(logs_dir, most=3):
    """The newest lines of logs/update-starts.txt (start.sh / play.ps1: one 'update: checked|skipped|failed: <why>' line
    per start, with its UTC time and the kit's release), at most most, each cut to 240 characters; [] without the file."""
    try:
        with open(os.path.join(str(logs_dir), "update-starts.txt"), encoding="utf-8", errors="replace") as f:
            rows = [l.strip() for l in f if l.strip()]
    except OSError:
        return []
    return [r[:240] for r in rows[-most:]]


def new_report(logs, state, out_dir, version="", user="", pc="", names=None, installed=None, crash_tails=None, has_crash=False,
               pack_tail_file=None):
    """The new problems of the logs not read before: (zip path, count, text) or None. state is brought up to date;
    names gets the players' names met (the crash records are masked with them). crash_tails (a list) gets the crashed
    runs' lines under their heading, also when no report is made (they are then sent with the record)."""
    names = set() if names is None else names
    mask = Mask()
    new = {}
    read = []
    mods = []   # the module of each session read, in step with read
    crashed = []   # (session number, lines) of the crashed runs, oldest first
    older = []   # filter-10: sessions last written before the kit was installed: an earlier kit's games, not read
    aborts = output_aborts(out_dir)
    for log in logs:
        if not os.path.isfile(log):
            continue
        if installed is not None:
            try:
                if os.path.getmtime(log) < installed:
                    okey = run_key(log)
                    if okey not in state["runs"] and okey not in read and okey not in older:
                        older.append(okey)
                    continue
            except OSError:
                pass
        tail = []
        try:
            key, events, module = read_run(log, mask, user, pc, set(state["runs"]) | set(read), names, tail, aborts)
        except OSError:
            continue
        if events is None:
            continue
        read.append(key)
        mods.append(module)
        if tail:
            crashed.append((len(read), tail))
        for fp, e in events.items():
            # (fix-crash-line-never-deduped-0152: a crash is known by where it stopped, not by its lines' prints. One
            # reported before makes no report, but its lines go with a report made for something else, as context does)
            if e.get("crash") in state["sent"]:
                e["kind"] = "context"
            # (filter-21: context is never marked sent, so a print left in sent from when its line was a problem does not
            # hide it)
            if fp in state["sent"] and e.get("kind") != "context":
                continue
            if fp in new:
                new[fp]["count"] += e["count"]
            else:
                new[fp] = e
    state["runs"] = state["runs"] + older + read
    tails = [CRASH_TAIL_HEADING] if crashed else []
    for session, tail in crashed[-CRASH_TAIL_RUNS:]:
        tails += [f"Session {session}:"] + ["  " + t for t in tail]
    if crash_tails is not None:
        crash_tails += tails
    # (filter-13: a pair line counts only beside its abandon line; context never counts and is never marked sent)
    pairs_ok = any(PROBLEM_PAIR_NEEDS in e["line"] for e in new.values() if e.get("kind", "problem") == "problem")
    shown = {fp: e for fp, e in new.items() if e.get("kind", "problem") != "pair" or pairs_ok}
    counted = [fp for fp, e in shown.items() if e.get("kind", "problem") not in ("context", "census", "way")]
    # (filter-21: a new crash record is a real problem too, so the context lines go with it)
    if not counted and not (has_crash and shown):
        return None
    new = shown
    seen = sum(1 for e in new.values() if "coop: seen: " in e["line"])
    lines = [f"Squadala! problem report: {len(counted)} new problem(s) from {len(read)} session(s)" + (f", {seen} seen kind(s)" if seen else ""),
             f"Kit at send: {protect(version, mask, user, pc)}",
             "Addresses, names, codes and passwords are masked (as collect-logs masks them). Send with /bugreport.", ""]
    # (rca-old-version-installs-0152: the update step of the newest starts, start.sh kit_update_line, so a report from an
    # old kit says why it was not updated)
    upd = update_lines(out_dir)
    lines += [f"Update at start: {protect(u, mask, user, pc)}" for u in upd] + ([""] if upd else [])
    if older:
        lines += [f"{len(older)} older session(s) of an earlier kit not sent.", ""]
    # (the module that made each session: the kit's own version above is only the one at send time)
    for i, m in enumerate(mods[:SESSIONS_LISTED]):
        lines.append(f"Session {i + 1}: module {m}" if m else f"Session {i + 1}: module version not in the log")
    if len(mods) > SESSIONS_LISTED:
        lines.append(f"... and {len(mods) - SESSIONS_LISTED} more session(s)")
    if mods:
        lines.append("")
    # (filter-21: the seen tally after the problems and not as 'Nx' lines, which the bot counts as problem lines)
    rows = sorted((e for e in new.values() if e.get("kind") not in ("census", "way")), key=lambda e: -e["count"])
    lines += [f"{e['count']}x {e['line']}" for e in rows if "coop: seen: " not in e["line"]]
    lines += [f"seen {e['count']}x {e['line']}" for e in rows if "coop: seen: " in e["line"]]
    # (design-room-direct-way-0144: not as 'Nx' lines, which the bot counts as problem lines)
    ways = [f"way {e['count']}x {e['line']}" for e in new.values() if e.get("kind") == "way"]
    if ways:
        lines += ["", "Ways to the host (how room guests reached the host; not problems):"] + ways
    census = [e["line"] for e in new.values() if e.get("kind") == "census"]
    if census:
        lines += ["", "Flags no list has (the flag census; not problems):"] + census
    if tails:
        lines += [""] + tails
    lines += pack_tail(pack_tail_file, [e["line"] for e in rows], mask, user, pc)
    text = "\r\n".join(lines) + "\r\n"
    zip_path = Path(out_dir) / f"coop-report-{time.strftime('%Y%m%d-%H%M%S')}.zip"
    write_zip({"problem-report.txt": text}, zip_path)
    for old in sorted(Path(out_dir).glob("coop-report-*.zip"), reverse=True)[ZIPS_KEPT:]:
        try:
            old.unlink()
        except OSError:
            pass
    today = time.strftime("%Y-%m-%d")
    for fp in counted:
        state["sent"][new[fp].get("crash") or fp] = today
    return zip_path, len(counted), text


# --- sending ----------------------------------------------------------------------------------------------------------

GAME_PROGRAMS = ("longshot", "longshot-game")  # (Longshot 4 runs the game as longshot-game)


class Kit:
    def __init__(self, kit):
        self.kit = Path(kit)
        self.data = self.kit / "data"
        self.logs = self.data / "logs"
        self.game = self.data / "game"
        self.send_dir = self.logs / "problem-send"
        self.report_state = self.logs / "problem-reports.json"
        self.send_state = self.logs / "problem-send.json"
        self.squadala_dir = None   # (Squadala's home, once squadala_game found it)

    def version(self):
        try:
            return (self.kit / "VERSION.txt").read_text(encoding="utf-8").splitlines()[0]
        except (OSError, IndexError):
            return ""

    def address_file(self):
        return self.logs / "problem-send-address.txt"

    def update_address(self, fetch=None, send=""):
        """Looks the address up (only reads, sending still needs the player's yes) and caches a valid answer in
        logs/problem-send-address.txt. Any failure keeps what was cached. fetch (tests) returns the text. With send
        "off" nothing is requested. The whole lookup is bounded by wall time (urllib's timeout does not cover the
        DNS lookup): it runs in a daemon thread that is waited for ADDRESS_LOOKUP_TIMEOUT seconds."""
        if send == "off" or os.environ.get("OOT_COOP_PROBLEM_ADDRESS_LOOKUP", "").strip().lower() == "off":
            return ""   # (the env: tests whose kit must not see main's live address; problem-send.ps1 the same)
        box = {}

        def work():
            try:
                if fetch is None:
                    ctx = ssl.create_default_context()
                    ctx.minimum_version = ssl.TLSVersion.TLSv1_2

                    class NoRedirect(urllib.request.HTTPRedirectHandler):
                        def redirect_request(self, *a, **k):
                            return None

                    req = urllib.request.Request(ADDRESS_LOOKUP, headers={"User-Agent": "Squadala-kit"})
                    opener = urllib.request.build_opener(urllib.request.HTTPSHandler(context=ctx), NoRedirect)
                    with opener.open(req, timeout=ADDRESS_LOOKUP_TIMEOUT) as resp:
                        if resp.status != 200:
                            return
                        box["text"] = resp.read(4096).decode("utf-8", "replace")
                else:
                    box["text"] = fetch()
            except Exception:
                pass

        t = threading.Thread(target=work, daemon=True)
        t.start()
        t.join(ADDRESS_LOOKUP_TIMEOUT)
        if t.is_alive() or "text" not in box:
            return ""
        try:
            u = address_from_text(box["text"])
            if u:
                self.logs.mkdir(parents=True, exist_ok=True)
                self.address_file().write_text(u + "\n", encoding="utf-8")
            return u
        except Exception:
            return ""

    def url(self):
        u = os.environ.get("OOT_COOP_PROBLEM_SEND_URL", "").strip()
        if not u:
            try:
                u = address_from_text(self.address_file().read_text(encoding="utf-8"))
            except OSError:
                u = ""
        if not u:
            try:
                lines = (self.kit / "scripts" / "problem-send-url.txt").read_text(encoding="utf-8").splitlines()[:20]
                u = next((l.strip() for l in lines if l.strip() and not l.strip().startswith("#")), "")
            except OSError:
                u = ""
        if re.fullmatch(r"https://[A-Za-z0-9.-]+(:\d+)?/[\w./-]*", u):
            return u
        if re.fullmatch(r"http://(127\.0\.0\.1|localhost)(:\d+)?/[\w./-]*", u):
            return u
        return ""

    def squadala_game(self):
        """On Longshot 4 (the kit has squadala-builders.json) the game folder of Squadala's last good build, else None."""
        if not (self.kit / "scripts" / "squadala-builders.json").is_file():
            return None
        try:
            # (the one rule for the place is lib.sh's squadala_home)
            home = subprocess.run(["bash", "-c", '. "$1/lib.sh" && squadala_home', "_", str(self.kit / "scripts")],
                                  capture_output=True, text=True, timeout=10, check=True).stdout.rstrip("\n")
        except (OSError, subprocess.SubprocessError):
            return None
        try:
            self.squadala_dir = Path(home)
            d = json.loads((Path(home) / "install.json").read_text(encoding="utf-8")).get("game_dir", "")
        except (OSError, ValueError, AttributeError):
            return None
        return Path(d) if d and os.path.isdir(d) else None

    def profiles_of(self, game):
        """The Longshot 4 profile folders that play `game` (Squadala's, and local co-op's), when it is its game."""
        sq = self.squadala_game()
        if sq is None or Path(game).resolve() != sq.resolve():
            return []
        return [self.squadala_dir / p for p in ("profile", "profileB", "profileC", "profileD")]

    def game_dirs(self):
        sq = self.squadala_game()
        dirs = ([sq] if sq else []) + [self.game]
        for p in Path("/proc").glob("[0-9]*"):
            try:
                exe = os.readlink(p / "exe")
            except OSError:
                continue
            if os.path.basename(exe) in GAME_PROGRAMS:
                dirs.append(Path(exe).parent)
        out = []
        for d in dirs:
            if d not in out:
                out.append(d)
        return out

    def logs_to_read(self, running=None):
        """The finished sessions' logs (the running game's own longshot_log.txt is left for later), oldest first.
        running=False: every log there is (a crashed run is looked for by its run_id, crashed_run)."""
        files = []
        for d in self.game_dirs():
            for sub in (d, d / "logs", d / "diagnostics" / "logs"):
                files += list(sub.glob("longshot_log*.txt"))
        files += list(self.logs.glob("longshot_log*.txt"))
        if running is None:
            running = game_running()
        files = [f for f in files if not (running and f.name == "longshot_log.txt")]
        seen = []
        for f in sorted(files, key=lambda f: f.stat().st_mtime):
            if str(f) not in seen:
                seen.append(str(f))
        return seen


def game_running():
    for p in Path("/proc").glob("[0-9]*"):
        try:
            if os.path.basename(os.readlink(p / "exe")) in GAME_PROGRAMS:
                return True
        except OSError:
            pass
    return False


def set_choice(kit, on):
    s = read_send_state(kit.send_state)
    s["send"] = "on" if on else "off"
    s["asked"] = time.strftime("%Y-%m-%d")
    s["ask"] = SEND_ASK_VERSION   # (an answer by hand, --problem-reports send/nosend/off, counts as one too)
    if on and not s["install"]:
        s["install"] = secrets.token_hex(16)
    write_send_state(kit.send_state, s)
    r = read_report_state(kit.report_state)
    choice = "on" if on else (r["choice"] or "off")
    if r["choice"] != choice:
        r["choice"] = choice
        write_report_state(kit.report_state, r)
    return s


def crash_current(path, version, installed):
    """Whether a crash record was made by this kit's game: its 'version:' line is in the kit's version, or it was made
    (its 'when:' line, else the UTC stamp in its name) at or after installed (the kit's install time, epoch seconds or
    None). A record that says nothing of either, in a kit with no known install time, is kept."""
    ver, when = "", None
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            for _, line in zip(range(60), f):
                m = re.match(r"\s*version:\s*(.+?)\s*$", line)
                if m and not ver:
                    ver = m.group(1)
                m = re.match(r"\s*when:\s*(.+?)\s*$", line)
                if m and when is None:
                    for fmt in ("%Y-%m-%dT%H:%M:%SZ", "%Y-%m-%d %H:%M:%S", "%Y%m%dT%H%M%SZ"):
                        try:
                            when = calendar.timegm(time.strptime(m.group(1).strip(), fmt))
                            break
                        except ValueError:
                            pass
    except OSError:
        pass
    if ver and version and ver.lower() in version.lower():
        return True
    if when is None:
        m = re.match(r"^(?:crash|stuck|unclean)-(\d{8}T\d{6}Z)", Path(path).name)
        if m:
            when = calendar.timegm(time.strptime(m.group(1), "%Y%m%dT%H%M%SZ"))
    if installed is not None and when is not None:
        return when >= installed
    return not (ver and version)


def unclean_devlost(path):
    """True for an unclean-<UTC>.txt record whose 'log_tail_device_lost:' line says yes (the log ended in a lost GPU device:
    a crash in all but name); any other unclean record (a closed window, a power cut) is no problem and is not sent."""
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            for _, line in zip(range(200), f):
                m = re.match(r"\s*log_tail_device_lost:\s*(\S+)", line, re.I)
                if m:
                    return m.group(1).lower() == "yes"
    except OSError:
        pass
    return False


def crash_records(game_dirs, known, version="", installed=None, old=None):
    """Longshot's crash records (crash-<UTC>.txt in pending; an unclean-<UTC>.txt only with 'log_tail_device_lost: yes',
    tooling-devlost-send-0141) and the module's stuck-load records (stuck-<UTC>.txt in
    coop-stuck beside pending: a load that never ended, fix-stuck-load-0141) no report had yet, oldest first, at most 3."""
    found = []
    for d in game_dirs:
        for p in (Path(d) / "bug-reports" / "pending", Path(d) / "diagnostics" / "bug-reports" / "pending"):
            found += [f for f in p.glob("crash-*.txt") if re.match(r"^crash-\d{8}T\d{6}Z", f.name) and f.name not in known]
            found += [f for f in (p.parent / "coop-stuck").glob("stuck-*.txt")
                      if re.match(r"^stuck-\d{8}T\d{6}Z", f.name) and f.name not in known]
            found += [f for f in p.glob("unclean-*.txt") if re.match(r"^unclean-\d{8}T\d{6}Z", f.name) and f.name not in known
                      and unclean_devlost(f)]
    cur = []
    for f in found:   # (an older record, of an earlier game version, is counted in old and not sent)
        if crash_current(f, version, installed):
            cur.append(f)
        elif old is not None:
            old.append(f)
    return sorted(cur, key=lambda f: re.sub(r"^(crash|stuck|unclean)-", "", f.name))[-3:]


STUCK_FS_MAX = 40
STUCK_COOP_MAX = 30
# fix-stuck-load-title-subscreen-0144 (rows 1336 1343 1348: 26 of the 30 lines were these): the periodic 'coop:' lines are
# left out of the stuck record's last STUCK_COOP_MAX lines (as problem-send.ps1's StuckCoopSkip).
STUCK_COOP_SKIP = re.compile(r"native tags: no markers|memory: screen heap|memory: process|mem: commit_free|"
                             r"flags native: the game's applier ran|world wraps: the game's flag applier")


def stuck_lines(logs):
    """A stuck load's missing files (fix-stuck-load-0141): Longshot's 'fs: OpenFile(...): not found' lines of that load,
    up to the module's 'coop: stuck load: a scene load' line, in the newest log that has one. Raw (the caller masks
    them); at most STUCK_FS_MAX. tooling-stuck-load-record-0143 (row 952): the load starts at the LATER of the last
    'scene load began' and the last "title's menu is gone" before the stuck line (the boot's load runs on through the
    boot title into the first save load with no new 'began' line, so 'began' alone took the boot's own probes). No
    "menu is gone" before it: no load start after the title is known, and note says so (no boot lines).
    Returns (fs lines, the last STUCK_COOP_MAX 'coop:' lines before the stuck line, note)."""
    def mtime(p):
        try:
            return Path(p).stat().st_mtime
        except OSError:
            return 0
    for log in sorted(logs, key=mtime, reverse=True):
        try:
            with open(log, encoding="utf-8", errors="replace") as f:
                lines = [l.rstrip("\r\n") for l in f]
        except OSError:
            continue
        stuck = next((i for i in range(len(lines) - 1, -1, -1) if "coop: stuck load: a scene load" in lines[i]), -1)
        if stuck < 0:
            continue
        began = next((i for i in range(stuck, -1, -1) if "scene load began" in lines[i]), -1)
        # (the later of the menu's and the title screen's going: a page of the title, Options, hides the menu only)
        gone = next((i for i in range(stuck, -1, -1)
                     if "title's menu is gone" in lines[i] or "title: the title screen is gone" in lines[i]), -1)
        coop = [l for l in lines[:stuck] if "coop:" in l and not STUCK_COOP_SKIP.search(l)][-STUCK_COOP_MAX:]
        if gone < 0:
            return [], coop, "no load start found after the title"
        start = max(began, gone)
        fs = [l for l in lines[start:stuck + 1] if re.search(r"fs: OpenFile\(.*\): not found", l)][:STUCK_FS_MAX]
        return fs, coop, ""
    return [], [], ""


DEVLOST_TAIL = 60
DEVLOST_GPU_MAX = 30
# (as problem-send.ps1's DevLostGpuFirst / DevLostGpuLast: the first line of each start line that names the GPU's path, and
# the run's last line of each memory kind before the loss; fix-devlost-writeback-gap-0144, rows 957 and 1152, added the
# sparse mirrors', imports', write-backs left out and drawn parts lines and the device-lost report's memory line;
# fix-local-games-vram-over-allowance-0144, row 1542: the start's switches line and the last share read in play;
# fix-devlost-w5700-record-r3-0153, row 2262: the mesh fallback's records area grown or refused, its last other line, its cuts;
# fix-devlost-dlss-evaluate-0152, row 2553: the last word on DLSS's queue, its feature, frame generation and DLSS 5)
DEVLOST_GPU_FIRST = ("vk: native matrix multiplies", "vk: GPU hang watch", "vk: RX_VK_CHECKPOINTS", "vk: integrated GPU or AMD RDNA 3:",
                     "vk: switches set (", "vk: fault map:")
DEVLOST_GPU_LAST = ("vk: over the driver's video-memory allowance", "mem: commit_free=", "vk: sparse mirrors:", "vk: imports:",
                    "vk: write-backs left out", "vk: drawn parts", "vk: device lost: memory:",
                    "vk: test allowance (RX_VK_TEST_ALLOWED_FILE)", "vk: device lost: heaps:", "vk: device lost: give-backs:",
                    "vk: device lost: sparse:", "vk: the driver's allowance is the count itself",
                    "vk: fallback: the mesh records area", "vk: fallback:", "vk: mesh fallback cuts so far",
                    "vk: async DLSS:", "vk: NVIDIA DLSS: feature", "vk: DLSS Frame Gen", "vk: DLSS 5 Neural Rendering")
_DEVLOST_RE = re.compile(r"device[ _]lost|vulkan fatal", re.I)


def devlost_record(path):
    """(run_id, log file name) of a crash record whose reason is 'device lost' or 'Vulkan fatal' (tooling-devlost-context-0141),
    else None. The record is data: only its 'reason:', 'run_id:' and 'log:' lines are looked at."""
    reason, run_id, logname = "", "", ""
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            for _, line in zip(range(200), f):
                m = re.match(r"\s*reason:\s*(.*?)\s*$", line, re.I)
                if m and not reason:
                    reason = m.group(1)
                m = re.search(r"run_id:\s*([0-9a-f]{16,})", line)
                if m and not run_id:
                    run_id = m.group(1)
                m = re.match(r"\s*log:\s*(.+?)\s*$", line, re.I)
                if m and not logname:
                    logname = re.split(r"[\\/]", m.group(1))[-1]
    except OSError:
        return None
    if _DEVLOST_RE.search(reason) or (Path(path).name.startswith("unclean-") and unclean_devlost(path)):
        return (run_id, logname)
    return None


# (fix-devlost-steamdeck-0144, reports/rca-devlost-steamdeck-0144.md) A Steam Deck's 'device lost' records could not say
# whether the GPU hung on a draw (a ring timeout), read a page it had no mapping for (a VM page fault) or was reset by
# another process: the kernel's amdgpu/drm lines say which. For a device-lost record, its kernel lines from 10 min before
# its 'when:' to 1 min after (journalctl -k, else dmesg), only the GPU drivers' (KERNEL_GPU_RE), at most KERNEL_GPU_MAX,
# the nearest the record's time, each "<seconds from the record> <text>" with its hex and PCI addresses as <addr>
# (kernel_mask: else has_address would leave the line out). Never fails the send: unreadable is said, not raised.
KERNEL_GPU_RE = re.compile(r"amdgpu|drm|ring .*timeout|page fault|VM_L2|GCVM|gpu reset|i915|\bxe\b|nouveau|NVRM|Xid", re.I)
KERNEL_GPU_MAX = 20
KERNEL_BEFORE_S, KERNEL_AFTER_S = 600, 60


def record_when(path):
    """A crash record's time (epoch seconds): its 'when:' line, else the UTC stamp in its name; None when it has neither."""
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            for _, line in zip(range(60), f):
                m = re.match(r"\s*when:\s*(.+?)\s*$", line)
                if m:
                    for fmt in ("%Y-%m-%dT%H:%M:%SZ", "%Y-%m-%d %H:%M:%S", "%Y%m%dT%H%M%SZ"):
                        try:
                            return calendar.timegm(time.strptime(m.group(1).strip(), fmt))
                        except ValueError:
                            pass
                    break
    except OSError:
        pass
    m = re.match(r"^(?:crash|stuck|unclean)-(\d{8}T\d{6}Z)", Path(path).name)
    return calendar.timegm(time.strptime(m.group(1), "%Y%m%dT%H%M%SZ")) if m else None


def _command_out(cmd):
    """(exit code, stdout, stderr) of a short command, or None when it cannot run."""
    try:
        r = subprocess.run(cmd, stdin=subprocess.DEVNULL, capture_output=True, text=True, errors="replace", timeout=15)
    except (OSError, subprocess.SubprocessError, ValueError):
        return None
    return r.returncode, r.stdout, r.stderr


def kernel_lines_read(t0, t1):
    """The kernel log's lines between epoch seconds t0 and t1 as [(epoch seconds, text)], or None when neither journalctl -k
    nor dmesg could be read (a user outside the systemd-journal group, dmesg_restrict)."""
    r = _command_out(["journalctl", "-k", "--no-pager", "-o", "short-unix", "--since", f"@{int(t0)}", "--until", f"@{int(t1)}"])
    if r is not None and r[0] == 0 and not re.search(r"not seeing messages|no journal files|permission", r[2], re.I):
        out = []
        for line in r[1].splitlines():
            m = re.match(r"^(\d+(?:\.\d+)?)\s+\S+\s+kernel:\s?(.*)$", line)
            if m:
                out.append((float(m.group(1)), m.group(2)))
        return out
    r = _command_out(["dmesg"])
    if r is None or r[0] != 0:
        return None
    try:
        boot = time.time() - float(Path("/proc/uptime").read_text().split()[0])
    except (OSError, ValueError, IndexError):
        return None
    out = []
    for line in r[1].splitlines():
        m = re.match(r"^\[\s*(\d+\.\d+)\]\s?(.*)$", line)
        if m and t0 <= boot + float(m.group(1)) <= t1:
            out.append((boot + float(m.group(1)), m.group(2)))
    return out


def kernel_mask(text):
    """A kernel line's addresses as <addr>: PCI slots (0000:04:00.0), 0x hex, bare hex of 8+ digits; 'ring:24' as 'ring=24' (a
    host with a port to has_address). The caller masks the rest as every line."""
    t = re.sub(r"\b[0-9A-Fa-f]{4}:[0-9A-Fa-f]{2}:[0-9A-Fa-f]{2}\.[0-7]\b", "<addr>", text)
    t = re.sub(r"\b0x[0-9A-Fa-f]+\b", "<addr>", t)
    t = re.sub(r"(?<![\w<])[0-9A-Fa-f]{8,}\b", "<addr>", t)
    return re.sub(r"\b([A-Za-z_]\w*):(\d+)\b", r"\1=\2", t)


def kernel_gpu_lines(path, reader=None):
    """For a crash record: its kernel GPU lines (see KERNEL_GPU_RE), raw but kernel_mask'ed, or None when the kernel log
    could not be read or the record has no time. reader(t0, t1) is kernel_lines_read unless given (the tests')."""
    when = record_when(path)
    if when is None:
        return None
    try:
        got = (reader or kernel_lines_read)(when - KERNEL_BEFORE_S, when + KERNEL_AFTER_S)
    except Exception:   # (never fails the send)
        return None
    if got is None:
        return None
    keep = [(t, s) for t, s in got if when - KERNEL_BEFORE_S <= t <= when + KERNEL_AFTER_S and KERNEL_GPU_RE.search(s)]
    if len(keep) > KERNEL_GPU_MAX:   # (the nearest the record's time, kept in the log's order)
        near = set(sorted(range(len(keep)), key=lambda i: abs(keep[i][0] - when))[:KERNEL_GPU_MAX])
        keep = [k for i, k in enumerate(keep) if i in near]
    return [f"{t - when:+.1f}s {kernel_mask(s)}" for t, s in keep]


# fix-devlost-no-log-context-0152 (rows 2169 2172), as problem-send.ps1's Get-ProblemCrashedRun: the run's own 'run_id:' line
# is looked for in the whole log (a game started again can go on in the same file) and only that run's lines are taken.
_RUN_ID_LINE = re.compile(r"^\s*(?:\[[^\]]*\]\s*)*run_id:\s*([0-9a-f]{16,})\s*$")


RUN_HEAD, RUN_TAIL = 5000, 100000   # (of a huge run only its first and last lines are kept)


def crashed_run(run_id, logname, logs):
    """The crashed run's lines, from the log that holds its 'run_id:' line, up to the next run's; None when no log does. A
    record without a run_id: the log it names, only when that log has no id either (never another run's lines)."""
    for log in logs:
        if not run_id and (not logname or Path(log).name != logname):
            continue
        head, tail = [], collections.deque(maxlen=RUN_TAIL)
        ids, found, on = 0, False, True   # (the lines above the log's first id are that run's)
        try:
            with open(log, encoding="utf-8", errors="replace") as f:
                for l in f:
                    l = l.rstrip("\r\n")
                    m = _RUN_ID_LINE.match(l) if "run_id:" in l else None
                    if m:
                        ids += 1
                        if not run_id or (found and m.group(1) != run_id):
                            break
                        on = found = m.group(1) == run_id
                        if not on:
                            head.clear()
                            tail.clear()
                    if on:
                        (head if len(head) < RUN_HEAD else tail).append(l)
        except OSError:
            continue
        if found or (not run_id and not ids):
            return head + list(tail)
    return None


def cards_read():
    """This PC's graphics cards for a 'device lost' record: lspci's name of each (no slot, no ids) and its kernel driver, else
    the vendor and device numbers of /sys/class/drm; NVIDIA's driver version, else the kernel's. At most 4."""
    out = []
    try:
        for d in sorted(Path("/sys/class/drm").glob("card[0-9]*")):
            if not re.fullmatch(r"card\d+", d.name):
                continue
            dev = d / "device"
            slot = os.path.basename(os.path.realpath(dev))
            drv = os.path.basename(os.path.realpath(dev / "driver")) if (dev / "driver").exists() else "not known"
            r = _command_out(["lspci", "-s", slot]) if re.fullmatch(r"[0-9a-f:.]+", slot) else None
            name = r[1].strip().partition(": ")[2] if r is not None and r[0] == 0 else ""
            if not name:
                name = " ".join(f"{k} {(dev / k).read_text().strip()}" for k in ("vendor", "device") if (dev / k).is_file())
            if name:
                ver = f"kernel {os.uname().release}"
                if drv == "nvidia":
                    m = re.search(r"\s(\d+\.\d+(?:\.\d+)?)\s", _first_line("/proc/driver/nvidia/version"))
                    ver = m.group(1) if m else ver
                out.append(f"{name}, driver {drv} ({ver})")
    except (OSError, AttributeError, ValueError):
        pass
    return out[:4]


def _first_line(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.readline()
    except OSError:
        return ""


def devlost_lines(path, logs):
    """For a 'device lost' crash record: (the 60 lines of that run's log before its last 'device lost' line, that line
    included; at most DEVLOST_GPU_MAX GPU lines: the first of each DEVLOST_GPU_FIRST line and the last before the loss of each
    DEVLOST_GPU_LAST line, then the log's other GPU / driver / VRAM lines, in the log's order), raw (the caller masks
    them). The run is crashed_run's. ([], []) for another reason or no such log."""
    rec = devlost_record(path)
    if rec is None:
        return [], []
    run = crashed_run(*rec, logs)
    if run is None:
        return [], []
    lines = [l for l in run if l.strip()]
    end = next((i for i in range(len(lines) - 1, -1, -1) if _DEVLOST_RE.search(lines[i])), len(lines) - 1)
    at = []
    for p in DEVLOST_GPU_FIRST:
        i = next((i for i in range(end + 1) if p in lines[i]), None)
        if i is not None and i not in at:
            at.append(i)
    for p in DEVLOST_GPU_LAST:
        i = next((i for i in range(end, -1, -1) if p in lines[i]), None)
        if i is not None and i not in at:
            at.append(i)
    for i, l in enumerate(lines):
        if len(at) >= DEVLOST_GPU_MAX:
            break
        if (re.search(r"\bGPU\b|\bVRAM\b|\bdriver\b", l, re.I) and i not in at
                and not any(p in l for p in DEVLOST_GPU_LAST)):   # (only the last of those)
            at.append(i)
    gpu = [lines[i] for i in sorted(at)[:DEVLOST_GPU_MAX]]
    return lines[max(0, end - DEVLOST_TAIL):end + 1], gpu


# The next start's word on the last crash (kit-crash-next-start-hint-0143), as problem-send.ps1 Show-ProblemCrashHint:
# the newest crash record of this kit's game (crash_records; a stuck load is no crash) gets one line, once per record
# (its name kept in logs/crash-hint.txt), whatever the sending choice. The id comes only from text in the record:
# "overlay" when a line names one of the DLLs of docs/known-issues.md, "device-lost" by devlost_record's test, else
# "other". tools/release/tests/fixtures/crash-hints.txt holds the wording for both kits' tests.
CRASH_HINTS = {
    "overlay": "Last time the game closed by itself in the graphics driver or an overlay (OBS game capture, Overwolf); not caused by co-op. Close OBS game capture (use Window or Display capture instead) and other overlays, update the GPU driver, then play.",
    "device-lost": "Last time the game closed by itself: the graphics driver reset (\"device lost\"); not caused by co-op. Update the GPU driver and close overlays such as OBS game capture or Overwolf; on a small graphics card do not run two games at once.",
    "other": "The game closed by itself last time; a report was made.",
}
_OVERLAY_DLL_RE = re.compile(r"(?<![\w.-])(?:nvoglv64|(?:ow-)?graphics-hook64)\.dll\b", re.I)


def crash_hint_id(path):
    """The hint id of one crash record: "overlay", "device-lost" or "other" (the record is data: only matched)."""
    overlay = False
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            for _, line in zip(range(400), f):
                if _OVERLAY_DLL_RE.search(line):
                    overlay = True
                    break
    except OSError:
        return "other"
    if overlay:
        return "overlay"
    return "device-lost" if devlost_record(path) is not None else "other"


def crash_hint(game_dirs, version, installed, state_file):
    """(id, record name, text) for the newest crash record not said yet, else None."""
    recs = [f for f in crash_records(game_dirs, [], version, installed) if not f.name.startswith("stuck-")]
    if not recs:
        return None
    rec = recs[-1]
    try:
        said = Path(state_file).read_text(encoding="utf-8").strip()
    except OSError:
        said = ""
    if said == rec.name:
        return None
    hid = crash_hint_id(rec)
    return hid, rec.name, CRASH_HINTS[hid]


# build-devlost-fault-map-0144 (patches-v4 0086, reports/rca-devlost-one-game-0144.md Diagnostic P2): the renderer's
# fault-address map runs only with RX_VK_FAULT_MAP=1, which start.sh sets when one of the newest FAULT_MAP_RECORDS crash
# records of the game folders (pending or sent, any version) says the GPU device was lost: its 'reason:' line is 'device
# lost', or an unclean record says 'log_tail_device_lost: yes'. Only those lines are read (the record is data). As the
# Windows kit's longshot-install.ps1 Test-SquadalaDevLostRecent.
# fix-devlost-w5700-over-share-r2-0152 (row 2147: a start without the map after four losses, their records gone): such a record,
# or a sent one, also leaves devlost_seen = <UTC yyyy-MM-dd> in Squadala's install.json, and the map is on while that mark is
# under DEVLOST_SEEN_DAYS days old. longshot-install.sh squadala_write_install keeps it (kit-paths.ps1 Set-KitV4DevLostSeen).
FAULT_MAP_RECORDS = 5
DEVLOST_SEEN_DAYS = 60
_DEVLOST_SEEN_RE = re.compile(r'"devlost_seen"\s*:\s*"(\d{4}-\d{2}-\d{2})"')


def devlost_record_text(name, lines):
    """Whether a crash record (its file name, its lines) says the GPU device was lost: the first 'reason:' line is 'device lost',
    or an unclean record's 'log_tail_device_lost:' says yes."""
    unclean = name.startswith("unclean-")
    for line in lines:
        m = re.match(r"\s*log_tail_device_lost:\s*(\S+)" if unclean else r"\s*reason:\s*(.*?)\s*$", line, re.I)
        if m:
            return m.group(1).lower() == "yes" if unclean else bool(re.fullmatch(r"device[ _]lost", m.group(1), re.I))
    return False


def devlost_seen(home, now=None):
    """Whether Squadala's install.json in home has the mark, under DEVLOST_SEEN_DAYS days old."""
    try:
        m = _DEVLOST_SEEN_RE.search((Path(home) / "install.json").read_text(encoding="utf-8"))
        day = calendar.timegm(time.strptime(m.group(1), "%Y-%m-%d")) if m else None
    except (OSError, ValueError):
        return False
    return day is not None and (time.time() if now is None else now) // 86400 - day // 86400 < DEVLOST_SEEN_DAYS


def mark_devlost_seen(home, now=None):
    """Writes the mark (only that value, the rest of install.json stays as it is). False with no install.json."""
    path = Path(home) / "install.json"
    day = time.strftime("%Y-%m-%d", time.gmtime(now))
    try:
        text = path.read_text(encoding="utf-8")
        if not re.match(r'\s*\{\s*"', text):
            return False
        m = _DEVLOST_SEEN_RE.search(text)
        if m and m.group(1) >= day:
            return True
        if re.search(r'"devlost_seen"\s*:', text):
            text = re.sub(r'"devlost_seen"\s*:\s*(?:"[^"]*"|null)', f'"devlost_seen": "{day}"', text, count=1)
        else:
            text = re.sub(r"^\s*\{", f'{{\n  "devlost_seen": "{day}",', text, count=1)
        tmp = path.with_name("install.json.seen")
        tmp.write_text(text, encoding="utf-8")
        os.replace(tmp, path)
    except OSError:
        return False
    return True


def sent_devlost(zip_path):
    """Whether a sent zip holds a crash record of a lost GPU device (its first line is the record's own file name)."""
    try:
        with zipfile.ZipFile(zip_path) as z:
            for n in z.namelist():
                if re.fullmatch(r"crash-record-\d\.txt", n):
                    lines = z.read(n).decode("utf-8", "replace").splitlines()[:200]
                    if lines and devlost_record_text(lines[0], lines):
                        return True
    except (OSError, zipfile.BadZipFile):
        pass
    return False


def fault_map_wanted(kit):
    """start.sh's question: a recent record of any seat's game folder, or the mark. A record found renews the mark."""
    dirs = kit.game_dirs()
    sq = kit.squadala_game()
    home = kit.squadala_dir   # (squadala_game found it)
    if sq is not None and sq.parent.name == "builds":   # (each seat's profile may have a game folder of its own beside it)
        dirs += [d for d in sorted(sq.parent.iterdir()) if d.is_dir() and d not in dirs]
    if devlost_recent(dirs):
        if home is not None:
            mark_devlost_seen(home)
        return True
    return home is not None and devlost_seen(home)


def devlost_recent(game_dirs, n=FAULT_MAP_RECORDS):
    """Whether one of the newest n crash records of these game folders says the GPU device was lost."""
    found = {}
    for d in game_dirs:
        for reports in (Path(d) / "bug-reports", Path(d) / "diagnostics" / "bug-reports"):
            for sub in ("pending", "sent"):
                for f in (reports / sub).glob("*.txt"):
                    if re.match(r"^(?:crash|unclean)-\d{8}T\d{6}Z", f.name):
                        found.setdefault(f.name, f)
    for f in sorted(found.values(), key=lambda f: re.sub(r"^(crash|unclean)-", "", f.name))[-n:]:
        try:
            with open(f, encoding="utf-8", errors="replace") as h:
                if devlost_record_text(f.name, [line for _, line in zip(range(200), h)]):
                    return True
        except OSError:
            pass
    return False


def show_crash_hint(kit, version, game_dirs=None):
    """Says the last crash (at-start, before the question: never waits, never asks) and remembers the record."""
    state = kit.logs / "crash-hint.txt"
    h = crash_hint(kit.game_dirs() if game_dirs is None else game_dirs, version, installed_time(kit.kit), state)
    if h is None:
        return
    print(h[2])
    try:
        state.write_text(h[1] + "\n", encoding="utf-8")
    except OSError:
        pass


# fix-crash-record-fatal-text-0144 (rca-crash-hos-fatal-ai-0144): beside a crash record, the game folder's exefs_switch.txt
# (<game>/[diagnostics/]bug-reports/pending/<record>): its header and its 'switch <n> <mod>' lines only (which mods' ExeFS
# patches the build put behind a switch; the 'write' lines after them are bytes, not read), masked as the record. Read at
# the send: a rebuild since the crash may have changed it, which the heading says. At most EXEFS_SWITCH_MAX.
EXEFS_SWITCH_MAX = 64


def exefs_switch_text(record, mask, user, pc, names=None):
    names = set() if names is None else names
    game = Path(record).parent.parent.parent
    if game.name == "diagnostics":
        game = game.parent
    path = game / "exefs_switch.txt"
    if not path.is_file():
        return "The game folder's exefs_switch.txt: none (no mod's ExeFS patches are behind a switch)\r\n"
    rows = []
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            for n, line in enumerate(f):
                line = line.rstrip("\r\n")
                if n >= 4096 or line.startswith("write\t"):   # (the switch lines come first)
                    break
                if line.startswith("# exefs_switch.txt") or line.startswith("switch\t"):
                    rows.append(line.replace("\t", " "))
                if len(rows) > EXEFS_SWITCH_MAX:
                    break
    except OSError:
        return "The game folder's exefs_switch.txt: not read\r\n"
    switches = sum(1 for r in rows if r.startswith("switch "))
    out = (f"The game folder's exefs_switch.txt at this send (its header and switch lines; a rebuild since the crash may "
           f"have changed it): {switches} switch(es)\r\n")
    for line in rows:
        m = protect_names(protect(line, mask, user, pc), names)
        out += ("(a line with an address was left out)" if has_address(m) else m[:300]) + "\r\n"
    return out


def crash_text(path, mask, user, pc, names=None):
    """A crash record masked as a problem line is: addresses and the rest, players' names (names, and any the record
    itself gives) as <name>, a line the address gate stops left out; 64 KB at most (the first 4000 lines)."""
    names = set() if names is None else names
    raw = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            if len(raw) >= 4000:
                break
            raw.append(line.rstrip("\r\n"))
            add_names(raw[-1], names)
    out = []
    size = 0
    for line in raw:
        m = protect_names(protect(line, mask, user, pc), names)
        if has_address(m):
            m = "(a line with an address was left out)"
        if size + len(m) + 2 > MAX_CRASH_BYTES:
            out.append("(cut)")
            break
        out.append(m)
        size += len(m) + 2
    return "\r\n".join(out) + "\r\n"


# tooling-problem-filter-28-0144 (row 1385): a report whose sessions say 'OOTRR could not make the seed' goes with the
# last OOTRR_KEPT lines of OOTRR's own output (last-build.txt, which collect-logs picks too), masked as the rest, in
# problem-report.txt under its own heading (no new file name: the bot takes the zip as before). (as problem-send.ps1)
OOTRR_KEPT = 40
OOTRR_SEED = re.compile(r"OOTRR could not make the seed \(")
OOTRR_PATH = re.compile(r"OOTRR could not make the seed \([^)]*\): OOTRR's output is in (.+?last-build\.txt)\s*$")


def ootrr_file(logs):
    """The last-build.txt the newest session's seed line names; with only the chat's short line (no path), the game's
    mods folder up to three folders above a log (where collect-logs looks). None when there is none."""
    order = sorted((Path(l) for l in logs if Path(l).is_file()), key=lambda p: p.stat().st_mtime, reverse=True)
    for log in order:
        found = None
        with open(log, encoding="utf-8", errors="replace") as f:
            for line in f:
                m = OOTRR_PATH.search(line.rstrip("\r\n"))
                if m:
                    found = m.group(1)
        if found and Path(found).is_file():
            return Path(found)
    for log in order:
        d = log.parent
        for _ in range(3):
            p = d / "mods" / "oot-remake-randomizer" / "last-build.txt"
            if p.is_file():
                return p
            d = d.parent
    return None


def ootrr_text(path, mask, user, pc, names):
    """Its last lines under their own heading, masked as a crash's lines (an address line left out, cut as problem lines are)."""
    data = Path(path).read_bytes()
    text = data.decode("utf-16") if data[:2] in (b"\xff\xfe", b"\xfe\xff") else data.decode("utf-8-sig", errors="replace")
    lines = text.splitlines()
    while lines and not lines[-1].strip():
        lines.pop()
    kept = lines[-OOTRR_KEPT:]
    out = ["", f"OOTRR's output (last-build.txt): its last {len(kept)} of {len(lines)} line(s):"]
    for l in kept:
        m = protect_names(protect(l, mask, user, pc), names)
        out.append("(a line with an address was left out)" if has_address(m) else m[:line_cut(m)])
    return "\r\n".join(out) + "\r\n"


# tooling-boot-crash-mods-context-0144 (rows 1589 1590, rca-crash-gfx-scene-null-0144): a crash at boot is most often a
# mod file that failed its load, and its upload held only the record. A boot crash (crash-*.txt whose uptime_s is under
# BOOT_CRASH_SECONDS, or a sead::MainThread hos_fatal with a guest frame in the boot's model scene, 0x831dd000-0x831dd4ff)
# adds to problem-report.txt the Mods tab's list (on / off, which serve GameGraphics or the Player models) and the
# crashed run's 'Size tables:' lines. (as problem-send.ps1)
# fix-boot-abort-rsdb-0152 (rows 2084-2089: a boot abort in the RSDB table setup, 'Size tables lines: 0', no host line
# to tell which table failed): 'Size tables:' is the kit's start merge's line only; Longshot 4 fits the size table itself
# and says so in 'mods: resource size table ...' lines. A boot crash now also adds the crashed run's host lines that tell
# a failed load (BOOT_HOST: the host's size table, the RSDB and size table files it serves, packs or tables it could not
# read, 'fs:' failures, the start merge's other lines) and the run's last BOOT_TAIL_LINES lines, masked as the rest.
BOOT_CRASH_SECONDS = 60
BOOT_MODS_MAX = 60
BOOT_SIZE_MAX = 30
BOOT_HOST_MAX = 40
BOOT_TAIL_LINES = 60
BOOT_HOST = re.compile(r"mods: .*(resource size|ResourceSizeTable|RSDB/|cannot|not a |failed|held to it)"
                       r"|fs: (?!mounted |the saves are kept)|coop: merge: (?!Size tables:)")


def _head(path, n):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return [line.rstrip("\r\n") for _, line in zip(range(n), f)]
    except OSError:
        return []


def _field(lines, name):
    return next((m.group(1) for m in (re.match(rf"\s*{name}:\s*(.*?)\s*$", l) for l in lines) if m), "")


def boot_crash(path):
    if not Path(path).name.startswith("crash-"):
        return False
    lines = _head(path, 200)
    uptime = _field(lines, "uptime_s")
    if re.fullmatch(r"\d{1,9}", uptime) and int(uptime) < BOOT_CRASH_SECONDS:
        return True
    return (_field(lines, "reason") == "hos_fatal" and _field(lines, "thread") == "sead::MainThread"
            and any(re.match(r"\s*guest_backtrace:\s*0x831dd[0-4][0-9a-f]{2}\s*$", l) for l in lines))


def mod_off(mods, name):
    """Whether the Mods tab has `name` (under mods, '/') off, as kit-paths.ps1 Test-KitModListOff: a Longshot 4 profile's
    profile.json beside mods, else mods/coop-mods.list."""
    profile = Path(mods).parent / "profile.json"
    if profile.is_file():
        toml = re.search(r"""^[ \t]*id[ \t]*=[ \t]*["']([^"'\r\n]*)["']""",
                         "\n".join(_head(Path(mods) / name / "mod.toml", 200)).split("\n[")[0], re.M)
        want = toml.group(1) if toml else f"local/{name}"
        recorded, entries = False, []
        try:
            top = json.loads(profile.read_text(encoding="utf-8-sig"))
            entries, recorded = list(top.get("mods", [])), "mods_recorded" in top
        except (OSError, ValueError, AttributeError, TypeError):
            pass
        for e in entries:
            if isinstance(e, dict) and e.get("id") == want:
                return not e.get("on", True)
        return bool(toml) or recorded
    lines = _head(Path(mods) / "coop-mods.list", 2000)
    if not lines or lines[0] != "coop-mods 1":
        return False
    for line in lines[1:]:
        state, _, row = line.partition(" ")
        if state in ("on", "off") and row.lower() == name.lower():
            return state == "off"
    return "default off" in lines


def mod_rows(mods):
    """(name under mods, off, what it serves) for each mod folder (contents/<title id>/ too)."""
    mods = Path(mods)
    names = []
    for d in sorted(p for p in mods.iterdir() if p.is_dir()):
        if d.name.lower() == "contents":
            names += sorted(f"contents/{t.name}/{m.name}" for t in d.iterdir() if t.is_dir()
                            for m in t.iterdir() if m.is_dir())
        elif not d.name.startswith("_"):
            names.append(d.name)
    for n in names:
        romfs = mods / n / "romfs"
        serves = []
        if any(p.is_file() for p in (romfs / "System" / "GameGraphics").rglob("*")):
            serves.append("System/GameGraphics")
        if any((romfs / "Model").glob("Player_*")):
            serves.append("Model/Player_*")
        yield n, mod_off(mods, n), serves


def boot_mods_dirs(record, profiles_of=None):
    """The mods folders of a record's game (<game>/[diagnostics/]bug-reports/pending/<record>): its mods/, and the
    mods/ of each Longshot 4 profile that plays it (profiles_of(game) gives the profile folders)."""
    game = Path(record).parent.parent.parent
    if game.name == "diagnostics":
        game = game.parent
    dirs = [game / "mods"] + [Path(p) / "mods" for p in (profiles_of(game) if profiles_of else [])]
    return [d for d in dirs if d.is_dir()]


def boot_context(crashes, logs, mask, user, pc, names, profiles_of=None, tail=True):
    """The lines a boot crash adds to problem-report.txt ('' for none); tail=False leaves the run's last lines out."""
    boot = [c for c in crashes if boot_crash(c)]
    if not boot:
        return ""
    rec = boot[-1]
    rows = []
    for d in boot_mods_dirs(rec, profiles_of):
        try:
            for name, off, serves in mod_rows(d):
                rows.append(f"  [{d.parent.name}] {name}: {'off' if off else 'on'}"
                            + (f", serves {' and '.join(serves)}" if serves else ""))
        except OSError:
            continue
    out = ["", f"Mods at the start (boot crash; the mods folders as they are at this send, not counted): {len(rows)}"]
    out += rows[:BOOT_MODS_MAX]
    head = _head(rec, 200)
    m = re.match(r"[0-9a-f]{16,}", _field(head, "run_id"))
    run_id = m.group(0) if m else ""
    logname = re.split(r"[\\/]", _field(head, "log"))[-1]
    run = crashed_run(run_id, logname, logs)
    if run is None:
        out.append("Size tables lines: the crashed run's log was not found")
    else:
        size, host, last = [], [], collections.deque(maxlen=BOOT_TAIL_LINES)
        for l in run:
            l = l.strip()
            if not l:
                continue
            last.append(l)
            if "Size tables:" in l:
                size.append(l)
            elif BOOT_HOST.search(l):
                host.append(l)
        out.append(f"Size tables lines of the crashed run: {len(size)}")
        out += [f"  {l}" for l in size[-BOOT_SIZE_MAX:]]
        out.append(f"Host lines of the crashed run (size table, RSDB, unread files, fs, start merge): {len(host)}")
        out += [f"  {l}" for l in host[-BOOT_HOST_MAX:]]
        if tail:
            out.append(f"The crashed run's last {len(last)} lines:")
            out += [f"  {l}" for l in last]
    masked = []
    for line in out:
        m = protect_names(protect(line, mask, user, pc), names)
        if has_address(m):
            m = "(a line with an address was left out)"
        masked.append(m[:300] + "..." if len(m) > 300 else m)
    return "\r\n".join(masked) + "\r\n"


def add_report(kit, version="", logs=None, game_dirs=None, user="", pc="", wait=60):
    """The report of the sessions since the last one (and the new crash records), queued as
    problem-send/<date>-<id>.zip; the local coop-report zip is written as before. The queued path or None."""
    with Lock(kit.logs, "reports", wait) as lock:
        if lock is None:
            return None
        run_logs = kit.logs_to_read(running=False) if logs is None else logs
        logs = kit.logs_to_read() if logs is None else logs
        game_dirs = kit.game_dirs() if game_dirs is None else game_dirs
        rs = read_report_state(kit.report_state)
        ss = read_send_state(kit.send_state)
        names = set()
        installed = installed_time(kit.kit)
        tails = []
        old = []
        crashes = crash_records(game_dirs, ss["crashes"], version, installed, old)
        rep = new_report(logs, rs, kit.logs, version, user, pc, names, installed, tails, bool(crashes),
                         kit.logs / "pack-make-failed.txt")
        if old:   # (known from now on: counted in one zip's header at most, never read again)
            ss["crashes"] = ss["crashes"] + [c.name for c in old]
            write_send_state(kit.send_state, ss)
        if crashes:   # (masked with every player's name in the logs, also those of sessions read before)
            log_names(list(dict.fromkeys([*logs, *run_logs])), names)
        write_report_state(kit.report_state, rs)
        if rep is None and not crashes:
            return None
        mask = Mask()
        if rep:
            files = {"problem-report.txt": rep[2]}
            if OOTRR_SEED.search(rep[2]):   # (tooling-problem-filter-28-0144: OOTRR's own output with its failed seed)
                try:
                    build = ootrr_file(logs)
                    if build:
                        files["problem-report.txt"] += ootrr_text(build, mask, user, pc, names)
                except (OSError, UnicodeError):
                    pass
        else:
            files = {"problem-report.txt": "\r\n".join([
                f"Squadala! problem report: 0 new problem(s) from 0 session(s), {len(crashes)} crash record(s)",
                f"Kit: {protect(version, mask, user, pc)}",
                "Addresses, names, codes and passwords are masked (as collect-logs masks them). Sent by the kit.", ""]
                + ([f"{len(old)} older crash record(s) of earlier game versions were not sent."] if old else [])
                # (a crash seen before makes no report: the run's lines still go with the record)
                + ([""] + tails if tails else [])) + "\r\n"}
        stuck_fs, stuck_coop, stuck_note = (stuck_lines(logs) if any(c.name.startswith("stuck-") for c in crashes)
                                            else ([], [], ""))
        try:   # (any fault leaves the report as it was; only while it stays under the gate's entry cap, 120 KB)
            block = boot_context(crashes, run_logs, mask, user, pc, names, kit.profiles_of)
            if len((files["problem-report.txt"] + block).encode("utf-8")) > 100 * 1024:   # (the run's last lines go first)
                block = boot_context(crashes, run_logs, mask, user, pc, names, kit.profiles_of, tail=False)
            if len((files["problem-report.txt"] + block).encode("utf-8")) <= 100 * 1024:
                files["problem-report.txt"] += block
        except Exception:
            pass
        cards = None
        for n, c in enumerate(crashes, 1):
            name = re.sub(r"-\d+-\d+(?=\.txt$)", "", c.name)
            text = name + "\r\n" + crash_text(c, mask, user, pc, names)
            if c.name.startswith("stuck-"):   # (fix-stuck-load-0141: which files that load waited for, masked as the rest)
                text += f"Longshot's 'fs: ... not found' lines of that load: {stuck_note or len(stuck_fs)}\r\n"
                for l in stuck_fs:
                    m = protect_names(protect(l, mask, user, pc), names)
                    text += ("(a line with an address was left out)" if has_address(m) else m) + "\r\n"
                # (tooling-stuck-load-record-0143: what the module did before it, as a crash's lines go)
                text += f"The log's last {len(stuck_coop)} 'coop:' line(s) before the stuck line:\r\n"
                for l in stuck_coop:
                    m = protect_names(protect(l, mask, user, pc), names)
                    text += ("(a line with an address was left out)" if has_address(m) else m[:line_cut(m)]) + "\r\n"
            tail, gpu = devlost_lines(c, run_logs)
            if devlost_record(c) is not None:   # (tooling-devlost-context-0141: what the game was doing, and which GPU and driver)
                if not tail:
                    text += f"The crashed run's log was not found (looked in {len(run_logs)} log file(s)): no log lines.\r\n"
                cards = cards_read() if cards is None else cards   # (once a zip)
                for title, group in ((f"This PC's graphics cards: {len(cards)}", cards), (f"The log's last {len(tail)} line(s) up to the 'device lost' line:", tail), (f"The log's GPU / driver lines: {len(gpu)}", gpu)):
                    if not tail and title.startswith("The log's "):
                        continue
                    text += title + "\r\n"
                    for l in group:
                        m = protect_names(protect(l, mask, user, pc), names)
                        text += ("(a line with an address was left out)" if has_address(m) else m) + "\r\n"
            if devlost_record(c) is not None:   # (fix-devlost-steamdeck-0144: ring timeout, page fault or reset)
                kernel = kernel_gpu_lines(c)
                if kernel is None:
                    text += "kernel log: not readable (journalctl/dmesg)\r\n"
                else:
                    text += f"The kernel's GPU lines: {len(kernel)}\r\n"
                    for l in kernel:
                        m = protect_names(protect(l, mask, user, pc), names)
                        text += ("(a line with an address was left out)" if has_address(m) else m[:line_cut(m)]) + "\r\n"
            if not c.name.startswith("stuck-"):   # (fix-crash-record-fatal-text-0144)
                text += exefs_switch_text(c, mask, user, pc, names)
            files[f"crash-record-{n}.txt"] = text
        out = kit.send_dir / f"{time.strftime('%Y%m%d-%H%M%S')}-{secrets.token_hex(16)}.zip"
        write_zip(files, out)
        if crashes:
            ss["crashes"] = ss["crashes"] + [c.name for c in crashes]
            write_send_state(kit.send_state, ss)
            # (which crash records this zip holds: once the bot took it, sent_crashes tells the game)
            out.with_name(out.name + ".crashes").write_text("".join(f"{c}\n" for c in crashes), encoding="utf-8")
        return out


def sent_crashes(zip_path):
    """The crash records a sent zip held, added to their game's bug-reports/coop-sent.txt: the game's title then does
    not ask the player to send that crash with /bugreport (hookshot/src/coop_problem_ask.h: we have it already)."""
    try:
        paths = [Path(l) for l in Path(str(zip_path) + ".crashes").read_text(encoding="utf-8").splitlines() if l]
    except OSError:
        return
    for p in paths:
        f = p.parent.parent / "coop-sent.txt"
        try:
            have = [l for l in f.read_text(encoding="utf-8").splitlines() if l] if f.exists() else []
            if p.name not in have:
                f.write_text("\n".join((have + [p.name])[-200:]) + "\n", encoding="utf-8")
        except OSError:
            pass


def picture_problem(data):
    """A player report's picture: '' when it is a PNG of the one form the module makes, else why not (problem-send.ps1
    Test-ProblemPicture): 8-bit RGB, not interlaced, at most 640x360; IHDR, IDAT, IEND last and nothing else."""
    if not 57 <= len(data) <= PLAYER_PICTURE_BYTES:
        return "size"
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        return "not a PNG"
    at, n, idat, end = 8, 0, 0, False
    while at < len(data):
        if end or at + 12 > len(data):
            return "chunks"
        size = int.from_bytes(data[at:at + 4], "big")
        kind = data[at + 4:at + 8]
        if at + 12 + size > len(data) or (kind == b"IHDR") != (n == 0):
            return "chunks"
        if kind == b"IHDR":
            if size != 13:
                return "chunks"
            w, h = int.from_bytes(data[at + 8:at + 12], "big"), int.from_bytes(data[at + 12:at + 16], "big")
            if not (1 <= w <= 640 and 1 <= h <= 360):
                return "picture size"
            if data[at + 16:at + 21] != b"\x08\x02\x00\x00\x00":
                return "picture form"
        elif kind == b"IDAT":
            idat += 1
        elif kind == b"IEND":
            if size or not idat:
                return "chunks"
            end = True
        else:
            return "chunks"
        at += 12 + size
        n += 1
    return "" if end else "chunks"


def is_player_zip(z):
    """Whether an open report zip is a player report: problem-report.txt's first line."""
    try:
        with z.open("problem-report.txt") as f:
            first = f.readline(200).decode("utf-8").rstrip("\r\n")
    except (KeyError, OSError, UnicodeDecodeError, zipfile.BadZipFile):
        return False
    return re.fullmatch(re.escape(PLAYER_HEADER) + r"[0-9a-f]{32}", first) is not None


def check_zip(path, user="", pc=""):
    """The gate before an upload: '' when it may go, else why not (problem-send.ps1's Test-ProblemSendZip)."""
    try:
        size = os.path.getsize(path)
    except OSError:
        return "size"
    if size <= 0 or size > PLAYER_ZIP_BYTES:
        return "size"
    try:
        z = zipfile.ZipFile(path)
    except (zipfile.BadZipFile, OSError):
        return "not a zip"
    with z:
        infos = z.infolist()
        if not 1 <= len(infos) <= 4:
            return "files"
        if "problem-report.txt" not in [i.filename for i in infos]:
            return "no problem-report.txt"
        player = is_player_zip(z)   # (its picture may go too, and nothing else but the text)
        if not player and size > MAX_ZIP_BYTES:
            return "size"
        if player and (len(infos) > 2 or any(i.filename not in ("problem-report.txt", "picture.png") for i in infos)):
            return "files"
        for i in infos:
            if player and i.filename == "picture.png":
                if i.file_size > PLAYER_PICTURE_BYTES:
                    return "size of picture.png"
                try:
                    why = picture_problem(z.read(i))
                except (zipfile.BadZipFile, OSError):
                    return "picture.png: damaged"
                if why:
                    return f"picture.png: {why}"
                continue
            if not SEND_NAMES.match(i.filename):
                return f"file name {i.filename}"
            if i.file_size > 120 * 1024:
                return f"size of {i.filename}"
            try:
                text = z.read(i).decode("utf-8")
            except (UnicodeDecodeError, zipfile.BadZipFile, OSError):
                return f"not UTF-8: {i.filename}"
            for line in re.split(r"\r?\n", text):
                if not line:
                    continue
                if protect(line, Mask(), user, pc) != line:
                    return f"unmasked text in {i.filename}"
                if has_address(line):
                    return f"an address in {i.filename}"
    return ""


def upload(path, url, install, report_id, timeout=SEND_TIMEOUT):
    """One upload: ('sent'|'duplicate'|'retry'|'refused', why)."""
    data = Path(path).read_bytes()
    req = urllib.request.Request(url, data=data, method="POST", headers={
        "Content-Type": "application/zip", "X-Squadala-Install": install, "X-Squadala-Report": report_id,
        "User-Agent": "Squadala-kit"})
    ctx = ssl.create_default_context()
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2

    class NoRedirect(urllib.request.HTTPRedirectHandler):
        def redirect_request(self, *a, **k):
            return None

    opener = urllib.request.build_opener(urllib.request.HTTPSHandler(context=ctx), NoRedirect)
    try:
        with opener.open(req, timeout=timeout) as resp:
            code = resp.status
            body = resp.read(4096).decode("utf-8", "replace")
    except urllib.error.HTTPError as e:
        code, body = e.code, ""
    except (urllib.error.URLError, OSError, ValueError):
        return "retry", "no answer"
    if code == 200:
        try:
            j = json.loads(body)
        except ValueError:
            j = {}
        n = j.get("report")
        return "duplicate" if j.get("duplicate") else "sent", f"report #{n}" if isinstance(n, int) else ""
    if code in (400, 404, 405, 411, 413, 415, 422):
        return "refused", f"answer {code}"
    return "retry", f"answer {code}"


def write_result(kit, text):
    kit.send_dir.mkdir(parents=True, exist_ok=True)
    (kit.send_dir / "result.txt").write_text(f"{time.strftime('%Y-%m-%d %H:%M')} {text}\n", encoding="utf-8")


def write_player_result(folder, line):
    """result.txt in a player report's request folder (gone: nothing), one line the game's Report page reads."""
    try:
        folder = Path(folder)
        if folder.is_dir():
            tmp = folder / "result.txt.new"
            tmp.write_text(re.sub(r"[\r\n]+", " ", line) + "\n", encoding="utf-8")
            os.replace(tmp, folder / "result.txt")
    except OSError:
        pass


def send_queue(kit, url=None, send=None, user="", pc="", wait=5, player_only=False):
    """Sends the queue, oldest first. A player report has a <zip>.player file beside it naming its request's folder: those
    go only with player_only, which sends them whatever the automatic reports' answer is and nothing else; each one's
    result is written into that folder."""
    url = kit.url() if url is None else url
    send = upload if send is None else send
    results = []
    with Lock(kit.logs, "queue", wait) as lock:
        if lock is None:
            return results
        state = read_send_state(kit.send_state)
        if (state["send"] != "on" and not player_only) or not state["install"]:
            return results
        for z in sorted(kit.send_dir.glob("*.zip")) if kit.send_dir.is_dir() else []:
            rid = z.stem.rsplit("-", 1)[-1]
            if not re.fullmatch(r"[0-9a-f]{32}", rid):
                continue
            player_file = z.with_name(z.name + ".player")
            player = player_file.is_file()
            if player != player_only:
                continue
            move = ""
            why = check_zip(z, user, pc)
            if why:
                result, why, move = "held", f"stopped before sending ({why})", "held"
            elif not url:
                result, why = "retry", "no address to send to in this kit yet"
            else:
                late = {"timeout": PLAYER_TIMEOUT} if player and send is upload else {}
                result, why = send(z, url, state["install"], rid, **late)
                move = "sent" if result in ("sent", "duplicate") else "held" if result == "refused" else ""
                if player and result == "retry" and why == "answer 429":
                    # (too many reports from this player: said on the page, which asks to try again later; the next one still goes)
                    result, why, move = "limit", "the bot takes no more reports from this PC for now", "held"
            tries_file = z.with_name(z.name + ".tries")
            if not move:
                try:
                    t = 1 + int(tries_file.read_text().strip())
                except (OSError, ValueError):
                    t = 1
                tries_file.write_text(str(t))
                if t >= SEND_MAX_TRIES or z.stat().st_mtime < time.time() - SEND_MAX_DAYS * 86400:
                    result, why, move = "gave up", f"not sent after {t} tries", "held"
            if player:
                try:
                    folder = player_file.read_text(encoding="utf-8").splitlines()[0]
                except (OSError, UnicodeDecodeError, IndexError):
                    folder = ""
                if folder:
                    write_player_result(folder, {
                        "sent": f"sent {why.replace('report #', '')}".strip(),
                        "duplicate": f"sent {why.replace('report #', '')}".strip(),
                        "retry": "kept offline", "limit": "limit", "refused": "held bot too old"}.get(result, f"held {why}"))
                if move:
                    try:
                        player_file.unlink()
                    except OSError:
                        pass
            if move == "sent" and not player:
                if sent_devlost(z):   # (row 2147: the record may be gone at the next start)
                    try:
                        kit.squadala_game()
                        if kit.squadala_dir is not None:
                            mark_devlost_seen(kit.squadala_dir)
                    except Exception:  # noqa: BLE001 (never stops a send)
                        pass
                sent_crashes(z)
            if move:
                try:
                    z.with_name(z.name + ".crashes").unlink()
                except OSError:
                    pass
                to = kit.send_dir / move
                to.mkdir(parents=True, exist_ok=True)
                os.replace(z, to / z.name)
                try:
                    tries_file.unlink()
                except OSError:
                    pass
                for old in sorted(to.glob("*.zip"), reverse=True)[SEND_KEPT:]:
                    old.unlink()
            text = {
                "sent": f"Problem report sent to the Squadala! team{f' ({why})' if why else ''}: {z.name}",
                "duplicate": f"Problem report sent to the Squadala! team (it had it already): {z.name}",
                "retry": f"Problem report not sent yet ({why}); tried again after your next game or start: {z.name}",
                "refused": f"Problem report not taken by the bot ({why}); kept in data/logs/problem-send/held: {z.name}"
                           + (". Please send the zip of collect-logs.sh with /bugreport on Discord" if player else ""),
            }.get(result, f"Problem report not sent, {why}; kept in data/logs/problem-send/held: {z.name}")
            write_result(kit, text)
            results.append((z.name, result))
            if result == "retry":
                break
    return results


def ask(url, seconds=SEND_ASK_SECONDS, read=None, out=print, isatty=None):
    """The question (owner 2026-12-08: Yes is the default): n is no; y, Enter or nothing in time is yes; no terminal (the
    menu entry is Terminal=false) is yes. read: tests (returns a line or None); isatty: tests."""
    q = "Send automatic problem reports to the Squadala team? (Y/n)"
    out("")
    out(q)
    out("  Masked, only after a game with a problem. Turn off any time: bash start-squadala.sh --problem-reports off")
    if read is None:
        if not (isatty() if isatty else (sys.stdin.isatty() and sys.stdout.isatty())):
            out("  y (no terminal: yes)")
            return True
        sys.stdout.write(f"  (press n and Enter not to send; Enter or nothing in {seconds} s: yes) ")
        sys.stdout.flush()
        ready, _, _ = select.select([sys.stdin], [], [], seconds)
        line = sys.stdin.readline() if ready else None
    else:
        line = read(seconds)
    yes = not (line and line.strip().lower() in ("n", "no"))
    out("y" if yes else "n")
    return yes


# --- the player's note (reports/design-auto-report-description-0141.md 4.4; problem-send.ps1's twin) --------------------
# After a report with a crash or a stuck load (warnings only: once a day) a desktop box asks "What happened?". The note
# is a second queued zip (problem-report.txt only, so the old bot takes it too) named after the report, sorted after it.

NOTE_MAX = 500
NOTE_LINE = 200
NOTE_ASK_SECONDS = 120      # (an untouched box closes itself: skip)
NOTE_CAP_SECONDS = 15 * 60  # (kdialog has no timeout of its own)
NOTE_GAME_POLL = 10
NOTE_GAME_CAP = 6 * 3600
NOTE_TITLE = "Squadala! problem report"
NOTE_TEXT = ("A problem report from your last game was sent to the Squadala team. What happened? (optional)\n"
             "Please leave out names. Names, addresses and codes from the logs are masked. 500 characters at most.\n"
             "Never ask again: bash start-squadala.sh --problem-reports note-off")
NOTE_HEADER = "Squadala! problem report: player note for report {}"
NOTE_MASKED = "Addresses, names, codes and passwords are masked (as collect-logs masks them). Sent by the kit."


def note_due(kit, zip_path, today=None):
    """Whether the report just queued asks for a note (decided before its upload starts: the upload removes the zip).
    A crash record (a crash or a stuck load) always; problem lines only once a day (note_day); note or sending off never."""
    with Lock(kit.logs, "reports", 60) as lock:
        if lock is None or not zip_path:
            return False
        s = read_send_state(kit.send_state)
        if s["send"] != "on" or s["note"] != "on":
            return False
        try:
            with zipfile.ZipFile(zip_path) as z:
                names = z.namelist()
        except (OSError, zipfile.BadZipFile):
            return False
        if any(re.fullmatch(r"crash-record-[1-3]\.txt", n) for n in names):
            return True
        today = today or time.strftime("%Y-%m-%d")
        if s["note_day"] == today:
            return False
        s["note_day"] = today
        write_send_state(kit.send_state, s)
        return True


def hide_addresses(text):
    """A player's words with each word that is or holds an address (a host name, host:port, an e-mail address) as
    <address>, the other words kept, after protect(). The whole word goes, up to a space or an East Asian letter: what
    stands before the @ or after the / of an address says as much as the address. Stricter than has_address, which passes a
    host name after a / \\ or _ (a log's paths): a link (https://...), \\\\pc\\share and a host name in any part of the word go
    too. As Hide-ProblemAddresses (Windows)."""
    def one(m):
        w = m.group(0)
        # (a letter such as an e with an accent is a letter of the name for the test, any other sign ends it)
        bare = "".join("x" if c > "\x7f" and unicodedata.category(c)[0] in "LM" else c for c in w)
        bare = re.sub(r"(?<![A-Za-z0-9])[.-]+|[.-]+(?![A-Za-z0-9])", " ", re.sub(r"[^A-Za-z0-9.:-]", " ", bare))
        if not re.search(r"\S@(\w|$)|\w://|^\W{0,3}\\\\\w", w) and not has_address(bare):
            return w
        return "<address>" + re.search(r"[.,;:!?)]*$", w).group(0)

    return re.sub(r"[^\s\u2E80-\u9FFF\uAC00-\uD7AF\uF900-\uFAFF\uFF00-\uFFEF]+", one, text)


def mask_note(text, user="", pc="", names=None):
    """The typed text as it may leave the PC: control characters out, one line, 500 characters at most, each sentence
    masked as the logs are (one mask over the note), players' names of the logs too, then each word holding an address
    (hide_addresses); a sentence still holding one is left out."""
    names = set() if names is None else names
    t = re.sub(r"\s+", " ", text or "")
    # (full-width letters, digits, . and @, as an East Asian keyboard types them, read as the plain ones)
    t = re.sub(r"[\uFF0E\uFF10-\uFF19\uFF20-\uFF3A\uFF41-\uFF5A]", lambda m: chr(ord(m.group(0)) - 0xFEE0), t)
    t = "".join(c for c in t if unicodedata.category(c) not in ("Cc", "Cf", "Cs", "Co")).strip()[:NOTE_MAX]
    mask = Mask()
    out = []
    for s in re.split(r"(?<=[.!?])\s+", t):
        if not s:
            continue
        m = hide_addresses(protect_names(protect(s, mask, user, pc), names))
        out.append("(a part with an address was left out)" if has_address(m) else m)
    return " ".join(out).strip()


def new_note_zip(kit, report_zip, text, version="", user="", pc="", names=None):
    """The note for report_zip queued as its own zip, its name's time at least a second after the report's (the queue
    is sent sorted by name, so the report always goes first). The path, or None for an empty note."""
    note = mask_note(text, user, pc, names)
    if not note:
        return None
    stem = Path(report_zip).stem
    rid = stem.rsplit("-", 1)[-1]
    try:
        after = time.mktime(time.strptime("-".join(stem.split("-")[:2]), "%Y%m%d-%H%M%S")) + 1
    except ValueError:
        after = 0
    when = max(after, time.time())
    mask = Mask()
    lines = [NOTE_HEADER.format(rid), f"Kit: {protect(version, mask, user, pc)}", NOTE_MASKED, ""]
    lines += ["Note: " + l for l in textwrap.wrap(note, NOTE_LINE - len("Note: "), break_on_hyphens=False)]
    out = kit.send_dir / f"{time.strftime('%Y%m%d-%H%M%S', time.localtime(when))}-{secrets.token_hex(16)}.zip"
    return write_zip({"problem-report.txt": "\r\n".join(lines) + "\r\n"}, out)


def note_display(env=None):
    """A desktop to show the box on: a display, and not Steam's Game Mode (gamescope)."""
    env = os.environ if env is None else env
    if not (env.get("DISPLAY") or env.get("WAYLAND_DISPLAY")):
        return False
    if "gamescope" in env.get("XDG_CURRENT_DESKTOP", "").lower():
        return False
    return not (env.get("GAMESCOPE_WAYLAND_DISPLAY") or "SteamGamepadUI" in env)


def ask_note(env=None, which=shutil.which, run=subprocess.run):
    """The box (zenity, else kdialog): the typed text, or None (no desktop, no tool, Cancel, timeout, any error)."""
    env = os.environ if env is None else env
    if not note_display(env):
        return None
    if which("zenity"):
        cmd = [which("zenity"), "--entry", "--title", NOTE_TITLE, "--text", NOTE_TEXT, f"--timeout={NOTE_ASK_SECONDS}"]
    elif which("kdialog"):
        cmd = [which("kdialog"), "--title", NOTE_TITLE, "--inputbox", NOTE_TEXT, ""]
    else:
        return None
    try:
        r = run(cmd, stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=NOTE_CAP_SECONDS, env=dict(env))
    except (OSError, subprocess.SubprocessError, ValueError):
        return None
    if r.returncode != 0:
        return None
    return (r.stdout or "").strip() or None


def after_game(kit, version="", user="", pc="", logs=None, game_dirs=None, ask_note=ask_note, spawn=None,
               running=game_running, sleep=time.sleep, display=note_display):
    """The report of the finished sessions queued; when a note is due, the queue's upload starts first in its own
    process, then (no game running) the box; a typed note is queued and sent. The note's zip path or None."""
    spawn = globals()["spawn"] if spawn is None else spawn
    try:
        rep = add_report(kit, version, logs, game_dirs, user, pc)
    except OSError:
        rep = None
    try:
        due = bool(rep) and display() and note_due(kit, rep)   # (no desktop, Game Mode: as before, no box)
    except Exception:
        due = False
    if not due:
        send_queue(kit, user=user, pc=pc)
        return None
    spawn(str(kit.kit), "send-pending")   # (the report never waits for the box)
    try:
        waited = 0
        while running():   # (never a box over a game started again)
            if waited >= NOTE_GAME_CAP:
                return None
            sleep(NOTE_GAME_POLL)
            waited += NOTE_GAME_POLL
        text = ask_note()
        if not text or not text.strip():
            return None
        names = set()
        log_names(kit.logs_to_read(running=False) if logs is None else logs, names)
        note = new_note_zip(kit, rep, text, version, user, pc, names)
        if note:
            send_queue(kit, user=user, pc=pc, wait=60)   # (the report's own upload may still hold the queue)
        return note
    except Exception:
        return None


# --- the player's own reports (docs/problem-reports.md, "A report from the game"; the Windows kit's player-report.ps1) ---
# The module writes one folder a report, <game>/[diagnostics/]bug-reports/coop-player/<id>/ (report.json, picture.png), and one
# marker line into the game's log. Here it becomes a masked zip, queued and sent as every report is, and result.txt in that
# folder tells the game's page how it went. A kit with no release tag keeps the zip in problem-send/held instead. The
# formats and their golden files: tests/fixtures/player-report.

PLAYER_LOG_LINES = 400
PLAYER_LOG_CUT = 300
PLAYER_TEXT_BYTES = 96 * 1024
PLAYER_DAY_LIMIT = 10
PLAYER_LOG_WINDOW = 8 * 1024 * 1024   # (how far back from the marker lines are looked for; a log's end looked at first)
PLAYER_MARKER_WAIT = 9                # (the marker can reach the log's file a moment after report.json)
PLAYER_KINDS = ("enemy", "door", "item", "player", "boss", "menu", "crash", "other")
PLAYER_LEFT_OUT = "(a line with an address was left out)"
# The form's words for PLAYER_KINDS, in that order, and how many typed characters are enough with none picked (the game's
# page: hookshot/src/coop_player_report.h kKinds, kMinChars).
PLAYER_KIND_LABELS = ("Enemy", "Door or switch", "Item or chest", "Another player", "Boss", "Menu or text", "Crash or freeze", "Other")
PLAYER_MIN_CHARS = 10
PLAYER_FORM_TITLE = "Squadala - Report a problem"
PLAYER_FORM_ASK = ("Where were you? What were you doing? What should have happened? What happened instead?\n"
                   "Please leave out names. 500 characters at most.")
PLAYER_FORM_SENT = ("What is sent: your words, the version and the last co-op lines of your last game's log.\n"
                    "Names, addresses and codes from the log are masked. Only the Squadala team gets it.")
PLAYER_FORM_SHORT = f"Pick what it is about, or type at least {PLAYER_MIN_CHARS} letters, first."


def player_folders(game_dirs):
    """The request folders of these games (v3 <game>/bug-reports, v4 <game>/diagnostics/bug-reports)."""
    out = []
    for d in game_dirs:
        for at in (Path(d) / "diagnostics" / "bug-reports" / "coop-player", Path(d) / "bug-reports" / "coop-player"):
            try:
                out += [f for f in at.iterdir() if re.fullmatch(r"[0-9a-f]{32}", f.name) and f.is_dir() and f not in out]
            except OSError:
                pass
    return out


def player_new(folder):
    return (folder / "report.json").is_file() and not (folder / "result.txt").exists()


def player_logs(kit):
    """Every log a running game writes or wrote, oldest first: Longshot's own, and the kit's copy of the game's output."""
    files = [Path(f) for f in kit.logs_to_read(running=False)] + list(kit.logs.glob("game-output*.log"))
    return [str(f) for f in sorted(files, key=lambda f: f.stat().st_mtime)]


def player_log(logs, rid):
    """(the log that holds the report's marker line, the lines before it), or None. Every log's end first, then the
    whole files (a report sent at a later start)."""
    mark = f"coop: player report {rid} ".encode()
    for whole in (False, True):
        for log in reversed(logs):
            try:
                with open(log, "rb") as f:
                    size = os.fstat(f.fileno()).st_size
                    if whole:
                        if size <= PLAYER_LOG_WINDOW:
                            continue
                    elif size > PLAYER_LOG_WINDOW:
                        f.seek(size - PLAYER_LOG_WINDOW)
                    have = b""
                    while True:
                        block = f.read(PLAYER_LOG_WINDOW)
                        if not block:
                            break
                        have += block
                        i = have.find(mark)
                        if i >= 0:
                            before = have[:have.rfind(b"\n", 0, i) + 1][-PLAYER_LOG_WINDOW:]
                            return log, [l for l in re.split(r"\r?\n", before.decode("utf-8", "replace")) if l]
                        have = have[-PLAYER_LOG_WINDOW:]   # (the marker may lie across two blocks)
            except OSError:
                pass
    return None


def player_last_log(logs):
    """The newest game log with something in it, as player_log returns one: a report from the form has no marker line (no
    game writes it), so it takes the end of the last game's log."""
    for log in reversed(logs):
        try:
            with open(log, "rb") as f:
                cut = os.fstat(f.fileno()).st_size > PLAYER_LOG_WINDOW
                if cut:
                    f.seek(-PLAYER_LOG_WINDOW, os.SEEK_END)
                lines = re.split(r"\r?\n", f.read(PLAYER_LOG_WINDOW).decode("utf-8", "replace"))[1 if cut else 0:]
        except OSError:
            continue
        lines = [l for l in lines if l]
        if lines:
            return log, lines
    return None


def protect_codes(text):
    """Join codes and room names out of a text: the relay's (HPAJ-ZC7K), Steam's (S- and 13 letters), an invite or answer
    code (groups of five) and room "name" (player-report.ps1 Protect-PlayerCodes)."""
    text = re.sub(r"(?i)(?<![\w-])[A-Z2-9]{5}(?:-[A-Z2-9]{5}){3,}(?:-[A-Z2-9]{1,5})?(?![\w-])", "<code>", text)
    text = re.sub(r"(?i)(?<![\w-])S-[0-9A-Z]{13}(?![\w-])", "<code>", text)
    text = re.sub(r"(?<![\w-])[A-HJ-NP-Z2-9]{4}-[A-HJ-NP-Z2-9]{4}(?![\w-])", "<code>", text)
    return re.sub(r'(\broom )"[^"]+"', r'\1"<code>"', text)


def player_log_lines(lines, mask, user, pc, names):
    """The last PLAYER_LOG_LINES lines with 'coop:' in them or a problem, masked as every log line, cut, and none that is
    not as the masking leaves it (the gate would hold the whole report for it)."""
    take = []
    for l in reversed(lines):
        if len(take) >= PLAYER_LOG_LINES:
            break
        if "coop:" in l or is_problem(l):
            take.append(l)
    out = []
    for l in reversed(take):
        m = protect_names(protect(protect_codes(re.sub(r"[\x00-\x08\x0a-\x1f\x7f]", "", l)), mask, user, pc), names)[:PLAYER_LOG_CUT]
        out.append(PLAYER_LEFT_OUT if has_address(m) or protect(m, Mask(), user, pc) != m else m)
    return out


def player_text(report, version, picture, lines, user="", pc="", names=None):
    """problem-report.txt of a request (report: report.json read; lines: those before the marker, None without a log).
    Every value is made to its form here (a number, a word of a list, a short plain name), then masked like the rest."""
    names = set() if names is None else names
    mask = Mask()

    def word(v, most):
        t = re.sub(r"[^\w .:'()+-]", "", v if isinstance(v, str) else "").strip()[:most].strip()
        t = protect(t, mask, user, pc)
        return "?" if not t or has_address(t) else t

    def num(v):
        ok = isinstance(v, (int, float)) and not isinstance(v, bool) and abs(v) < 1e9
        return str(int(v)) if ok else "?"

    def yes(v):
        return "yes" if v is True else "no"

    def of(v, among, other):
        return v if isinstance(v, str) and v in among else other

    gap = " " * 6
    pos = report.get("pos")
    where = " ".join(num(v) for v in pos) if isinstance(pos, list) and len(pos) == 3 else "?"
    about = report.get("about")
    about = about if isinstance(about, str) and re.fullmatch(r"[0-9a-f]{32}", about) else "-"
    out = [PLAYER_HEADER + report["id"],
           f"Kit at send: {protect((version or '').strip(), mask, user, pc) or '?'}{gap}"
           f"Module: {word(report.get('module'), 40)} (protocol {num(report.get('protocol'))})",
           NOTE_MASKED,
           f"Kind: {of(report.get('kind'), PLAYER_KINDS, 'other')}{gap}Picture: {picture}{gap}About: {about}",
           f"Where: {word(report.get('scene'), 64)}, room {num(report.get('room'))}, at {where}, "
           f"{of(report.get('age'), ('child', 'adult'), '?')}, form {word(report.get('form'), 40)}, paused {yes(report.get('paused'))}",
           f"Session: {of(report.get('role'), ('solo', 'host', 'guest'), '?')}, {num(report.get('players'))} players, "
           f"slot {num(report.get('slot'))}, seed {yes(report.get('seed'))}"]
    text = report.get("text")
    note = mask_note(protect_codes(text if isinstance(text, str) else ""), user, pc, names)
    said = ["Said: " + l for l in textwrap.wrap(note, NOTE_LINE - len("Said: "), break_on_hyphens=False)]
    out += [l if protect(l, Mask(), user, pc) == l and not has_address(l) else "Said: (a part with an address was left out)"
            for l in said] or ["Said: (nothing typed)"]
    if lines is None:
        out.append("Log: not found")
    else:
        got = player_log_lines(lines, mask, user, pc, names)
        left = PLAYER_TEXT_BYTES - 80 - sum(len(l.encode("utf-8")) + 2 for l in out)
        first = len(got)   # (the whole text at most PLAYER_TEXT_BYTES: the oldest log lines go first)
        while first > 0:
            left -= len(got[first - 1].encode("utf-8")) + 2
            if left < 0:
                break
            first -= 1
        got = got[first:]
        out.append(f"Log: the last {len(got)} lines before the report (masked):")
        out += got
    return "\r\n".join(out) + "\r\n"


def new_player_zip(folder, out, version="", logs=(), user="", pc="", wait=False):
    """The zip of one request folder: ("zip", path), ("held", why) when the request cannot be one, or ("wait", "") when the
    log's marker is not there yet and the request is only seconds old (never with wait False)."""
    js = folder / "report.json"
    try:
        report = json.loads(js.read_text(encoding="utf-8")) if js.stat().st_size <= 64 * 1024 else None
        made = js.stat().st_mtime
    except (OSError, ValueError):
        report = None
    if not isinstance(report, dict) or report.get("v") != 1 or report.get("id") != folder.name:
        return "held", "report not readable"
    window = report.get("from") == "window"   # (the form's: no marker to look or wait for)
    log = player_last_log(logs) if window else player_log(logs, folder.name)
    if log is None and wait and not window and time.time() - made < PLAYER_MARKER_WAIT:
        return "wait", ""
    names = set()
    if log:
        log_names([log[0]], names)
        for l in log[1]:   # (this player's own name, as the module wrote it into coop.ini: coop_pause_files.cpp)
            m = re.search(r"coop: name: [^:]+: now (.+?)(?: \(coop\.ini could not|$)", l)
            if m and len(m.group(1).strip()) >= 2:
                names.add(m.group(1).strip())
    picture, data = "no", None
    if report.get("picture") is True:
        picture = "no (not taken)"
        try:
            at = folder / "picture.png"
            if at.stat().st_size <= PLAYER_PICTURE_BYTES:
                data = at.read_bytes()
                if picture_problem(data):
                    data = None
                else:
                    picture = "yes"
        except OSError:
            data = None
    lines = log[1] if log else None
    files = {"problem-report.txt": player_text(report, version, picture, lines, user, pc, names)}
    if data:
        files["picture.png"] = data
    write_zip(files, out)
    if data and out.stat().st_size > PLAYER_ZIP_BYTES:   # (the words and the log still go)
        write_zip({"problem-report.txt": files["problem-report.txt"].replace("Picture: yes", "Picture: no (too large)", 1)}, out)
    return "zip", out


def player_day(kit, today=None):
    """Counts one more report of today (problem-send/player-day.txt); False when today's PLAYER_DAY_LIMIT are used up."""
    today = today or time.strftime("%Y-%m-%d")
    f = kit.send_dir / "player-day.txt"
    try:
        m = re.fullmatch(re.escape(today) + r" (\d{1,4})", f.read_text(encoding="utf-8").strip())
    except (OSError, UnicodeDecodeError):
        m = None
    n = int(m.group(1)) if m else 0
    if n >= PLAYER_DAY_LIMIT:
        return False
    kit.send_dir.mkdir(parents=True, exist_ok=True)
    f.write_text(f"{today} {n + 1}\n", encoding="utf-8")
    return True


def player_install(kit):
    """This install's random id, made for a player who never turned sending on; the answer stays as it is."""
    with Lock(kit.logs, "reports", 10):
        s = read_send_state(kit.send_state)
        if not s["install"]:
            s["install"] = secrets.token_hex(16)
            write_send_state(kit.send_state, s)
        return s


def clean_player_folders(kit, folders):
    """Old request folders: 24 h after their result (one kept for no network: once its zip has left the queue), and one
    that never got its report.json after 24 h."""
    for f in folders:
        try:
            result = f / "result.txt"
            if not result.exists() and (f / "report.json").exists():
                continue
            at = (result if result.exists() else f).stat().st_mtime
            if time.time() - at >= 86400 and not list(kit.send_dir.glob(f"*-{f.name}.zip")):
                shutil.rmtree(f)
        except OSError:
            pass


def player_form_dir(kit):
    """The form's own requests: read as a game folder is, so a PC with no game built yet can report too."""
    return kit.logs / "player-form"


def player_waiting(kit):
    """Whether a start has something of the player's to send: a request with no result, or a queued zip of one."""
    return any(kit.send_dir.glob("*.zip.player")) or any(player_new(f) for f in player_folders([*kit.game_dirs(), player_form_dir(kit)]))


def player_reports(kit, version="", game_dirs=None, pending=False, logs=None, send=None, url=None, user="", pc=""):
    """One look: every request with no result becomes a queued zip and is sent, its result written. pending (the game
    closed, a start): also what was kept for no network, and nothing is waited for longer. What send_queue returns."""
    folders = player_folders([*kit.game_dirs(), player_form_dir(kit)] if game_dirs is None else game_dirs)
    new = [f for f in folders if player_new(f)]
    kept = pending and any(kit.send_dir.glob("*.zip.player"))
    if pending:
        clean_player_folders(kit, folders)
    if not new and not kept:
        return []
    with Lock(kit.logs, "player", 30 if pending else 0) as lock:   # (one at a time)
        if lock is None:
            return []
        env_url = os.environ.get("OOT_COOP_PROBLEM_SEND_URL", "").strip()
        test = not is_release_version(version) and not env_url and send is None
        queued = []
        for f in sorted(new, key=lambda f: (f / "report.json").stat().st_mtime):
            if not player_new(f):
                continue
            if list(kit.send_dir.glob(f"*-{f.name}.zip")):   # (the last look ended before it was sent)
                queued.append(f)
                continue
            try:
                for old in kit.send_dir.glob(f"*-{f.name}.zip.player"):   # (or before its zip was there)
                    old.unlink()
                if logs is None:
                    logs = player_logs(kit)
                name = f"{time.strftime('%Y%m%d-%H%M%S')}-{f.name}.zip"
                part = kit.send_dir / (name + ".new")
                state, why = new_player_zip(f, part, version, logs, user, pc, wait=not pending)
                if state == "wait":
                    continue
                if state == "held":
                    write_player_result(f, f"held {why}")
                    continue
                if not player_day(kit):
                    part.unlink()
                    write_player_result(f, "limit")
                    continue
                if test:
                    held = kit.send_dir / "held"
                    held.mkdir(parents=True, exist_ok=True)
                    os.replace(part, held / name)
                    for old in sorted(held.glob("*.zip"), reverse=True)[SEND_KEPT:]:
                        old.unlink()
                    write_player_result(f, "kept dev")
                    continue
                (kit.send_dir / (name + ".player")).write_text(f"{f}\n", encoding="utf-8")
                os.replace(part, kit.send_dir / name)
                queued.append(f)
            except (OSError, ValueError):
                write_player_result(f, "held the kit could not make the zip")
        if test or not (queued or kept):
            return []
        state = player_install(kit)
        if url is None:
            # (a start looks the address up only for a player who sends automatic reports)
            if state["send"] != "on" and not env_url:
                kit.update_address(send="on")
            url = kit.url()
        r = send_queue(kit, url, send, user, pc, wait=15, player_only=True)
        for f in queued:
            if player_new(f):   # (behind one that found no network)
                write_player_result(f, "kept offline")
        return r


# The form ("Report a problem" with no game; docs/problem-reports.md, "From the Squadala window"; the Windows kit's twin:
# player-report.ps1 -PlayerForm).

def form_request(kit, kind, text):
    """The form's request folder, in the game's own format: "from": "window" says no game made it, so what only a game knows
    is left out ("?" in the report). report.json last and by a rename, as the module does."""
    rid = secrets.token_hex(16)
    folder = player_form_dir(kit) / "bug-reports" / "coop-player" / rid
    folder.mkdir(parents=True)
    report = {"v": 1, "id": rid, "made": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
              "kind": kind if kind in PLAYER_KINDS else "other", "text": text[:NOTE_MAX], "picture": False,
              "from": "window", "scene": "Squadala window", "about": ""}
    part = folder / "report.tmp"
    part.write_text(json.dumps(report), encoding="utf-8")
    os.replace(part, folder / "report.json")
    return folder


def form_said(folder):
    """What a request's result.txt says to the player: the page's words (coop_player_report.cpp Said)."""
    try:
        line = (folder / "result.txt").read_text(encoding="utf-8").strip()
    except OSError:
        return "Kept on this PC: sent at the next start with Squadala."
    m = re.fullmatch(r"sent ([1-9]\d*)", line)
    if m:
        return f"Sent (report #{m.group(1)}). Thank you!"
    if line.startswith("sent"):
        return "Sent. Thank you!"
    return {"kept offline": "No internet: kept on this PC, sent at the next start.",
            "kept dev": "A test build: kept on this PC, not sent.",
            "limit": "Too many reports from this PC: try again later.",
            }.get(line, "Not sent. Please run bash collect-logs.sh and use /bugreport on Discord with its zip.")


class PlayerForm:
    """How the form asks and answers: zenity, else kdialog, else the terminal; none of them: ready() is False."""

    def __init__(self, env=None, which=shutil.which, run=subprocess.run, read=input, out=print, isatty=None):
        env = os.environ if env is None else env
        self.env, self.run, self.read, self.out = dict(env), run, read, out
        desktop = note_display(env)
        self.zenity = which("zenity") if desktop else None
        self.kdialog = which("kdialog") if desktop and not self.zenity else None
        self.tty = (sys.stdin.isatty() and sys.stdout.isatty()) if isatty is None else isatty

    def ready(self):
        return bool(self.zenity or self.kdialog or self.tty)

    def dialog(self, *cmd):
        """What a dialog printed, or None (Cancel, closed, any error)."""
        try:
            r = self.run([str(c) for c in cmd], stdin=subprocess.DEVNULL, capture_output=True, text=True, env=self.env)
        except (OSError, subprocess.SubprocessError, ValueError):
            return None
        return (r.stdout or "").rstrip("\n") if r.returncode == 0 else None

    def ask(self):
        """(a word of PLAYER_KINDS or "", the typed text), or None when the player did not send."""
        if self.zenity:
            got = self.dialog(self.zenity, "--forms", "--title", PLAYER_FORM_TITLE, "--text", f"{PLAYER_FORM_ASK}\n\n{PLAYER_FORM_SENT}\n\nOK sends it.",
                              "--separator", "\t", "--add-combo", "What is it about?", "--combo-values", "|".join(PLAYER_KIND_LABELS),
                              "--add-entry", "What happened?")
            if got is None:
                return None
            label, _, text = got.partition("\t")
            label = label.strip()
            return (PLAYER_KINDS[PLAYER_KIND_LABELS.index(label)] if label in PLAYER_KIND_LABELS else ""), text.strip()
        if self.kdialog:
            menu = [x for pair in zip(PLAYER_KINDS, PLAYER_KIND_LABELS) for x in pair]
            kind = self.dialog(self.kdialog, "--title", PLAYER_FORM_TITLE, "--menu", "What is it about?", *menu)
            if kind is None:
                return None
            text = self.dialog(self.kdialog, "--title", PLAYER_FORM_TITLE, "--inputbox", f"{PLAYER_FORM_ASK}\n\n{PLAYER_FORM_SENT}\n\nOK sends it.", "")
            return None if text is None else (kind.strip(), text.strip())
        try:
            self.out(PLAYER_FORM_SENT)
            for i, label in enumerate(PLAYER_KIND_LABELS, 1):
                self.out(f"  {i}  {label}")
            n = self.read("What is it about? (its number) ").strip()
            kind = PLAYER_KINDS[int(n) - 1] if n.isascii() and n.isdigit() and 1 <= int(n) <= len(PLAYER_KINDS) else ""
            self.out(PLAYER_FORM_ASK)
            text = self.read("What happened? ").strip()
            return (kind, text) if self.read("Send it to the Squadala team? (y/N) ").strip().lower() in ("y", "yes") else None
        except (EOFError, KeyboardInterrupt):
            return None

    def say(self, line):
        if self.zenity:
            self.dialog(self.zenity, "--info", "--title", PLAYER_FORM_TITLE, "--text", line)
        elif self.kdialog:
            self.dialog(self.kdialog, "--title", PLAYER_FORM_TITLE, "--msgbox", line)
        else:
            self.out(line)


def player_form(kit, version="", user="", pc="", form=None, look=None):
    """Asks, and only when the player sends: writes the request, sends it (with those kept before for no network, never an
    automatic report) and says how it went. The process's exit code."""
    form = PlayerForm() if form is None else form
    if not form.ready():
        print("The report form needs a desktop with zenity or kdialog, or a terminal: bash start-squadala.sh --report", file=sys.stderr)
        return 1
    while True:
        answer = form.ask()
        if answer is None:
            return 0
        if answer[0] or len(answer[1]) >= PLAYER_MIN_CHARS:
            break
        form.say(PLAYER_FORM_SHORT)
    try:
        folder = form_request(kit, *answer)
    except OSError:
        form.say("The report could not be written on this PC.")
        return 1
    try:
        (player_reports if look is None else look)(kit, version, pending=True, user=user, pc=pc)
    except Exception:  # noqa: BLE001 (kept: the next start sends it)
        pass
    form.say(form_said(folder))
    return 0


def process_start(pid):
    """When process pid started (its /proc stat field), or None when it is gone: a process id is reused."""
    try:
        return Path(f"/proc/{pid}/stat").read_text(encoding="utf-8", errors="replace").rsplit(")", 1)[1].split()[19]
    except (OSError, IndexError):
        return None


def player_watch(kit, pid, version="", user="", pc="", sleep=time.sleep, start=process_start, look=None):
    """Beside the game until process pid (start.sh, the same through a restart from the game's menu) ends: every 3 s one
    look for a request the player sent. One a game: a second one for the same pid ends at once (one of the game before,
    still sending, holds up nothing: the 'player' lock lets one look at a time)."""
    look = player_reports if look is None else look
    with Lock(kit.logs, f"player-watch-{pid}", 0) as lock:
        if lock is None:
            return
        began, dirs, asked = start(pid), [], None
        while began is not None and start(pid) == began:
            try:
                now = time.monotonic()
                if asked is None or now - asked >= 60:   # (the game's own folder shows once its process runs)
                    asked, dirs = now, kit.game_dirs()
                look(kit, version, dirs, user=user, pc=pc)
            except Exception:  # noqa: BLE001 (the next look goes on)
                pass
            sleep(3)
        try:   # (a report sent just before the game closed, and those kept while there was no network)
            look(kit, version, dirs or None, pending=True, user=user, pc=pc)
        except Exception:  # noqa: BLE001
            pass
        try:
            lock.path.unlink()
        except OSError:   # (Windows, tests: open)
            pass


def spawn(kit_path, *command):
    """This script in the background, on its own (never waited for; it outlives start.sh)."""
    try:
        subprocess.Popen([sys.executable, "-I", "-B", os.path.abspath(__file__), "--kit", str(kit_path), *command],
                         stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                         start_new_session=True, close_fds=True)
    except OSError:
        pass


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    kit_path = os.environ.get("KIT") or str(Path(__file__).resolve().parent.parent)
    if len(argv) >= 2 and argv[0] == "--kit":
        kit_path = argv[1]
        argv = argv[2:]
    cmd = argv[0] if argv else "now"
    kit = Kit(kit_path)
    if cmd == "fault-map":   # (start.sh: 0 sets RX_VK_FAULT_MAP=1 for the game, build-devlost-fault-map-0144)
        try:
            return 0 if fault_map_wanted(kit) else 1
        except Exception:  # noqa: BLE001 (never stops the start)
            return 1
    user = os.environ.get("USER") or ""
    try:
        import pwd
        user = pwd.getpwuid(os.getuid()).pw_name or user
    except (ImportError, KeyError):
        pass
    pc = os.uname().nodename if hasattr(os, "uname") else ""
    version = kit.version()
    ss = read_send_state(kit.send_state)

    if cmd in ("send", "nosend"):
        set_choice(kit, cmd == "send")
        print("Sending is on: after a game with a co-op problem or a crash, its masked report goes to the Squadala! team."
              if cmd == "send" else "Sending is off: reports stay on this PC.")
        return 0
    if cmd in ("on", "off"):
        r = read_report_state(kit.report_state)
        r["choice"] = cmd
        write_report_state(kit.report_state, r)
        print("Problem reports are on: each start makes one when your games had a new problem." if cmd == "on"
              else "Problem reports are off.")
        if cmd == "off" and ss["send"] == "on":
            set_choice(kit, False)
            print("Sending problem reports is off too.")
        return 0
    if cmd in ("note-on", "note-off"):
        s = read_send_state(kit.send_state)
        s["note"] = cmd[5:]
        write_send_state(kit.send_state, s)
        print("After a sent crash report (warnings: once a day) a small window asks what happened; you may leave it empty."
              if cmd == "note-on" else "The 'What happened?' window is off; reports are still sent as before.")
        return 0
    if cmd == "after-game-bg":
        if ss["send"] == "on" and is_release_version(version):
            spawn(kit_path, "after-game")
        return 0
    if cmd == "after-game":
        time.sleep(float(os.environ.get("OOT_COOP_AFTER_GAME_WAIT", "20")))   # Longshot's crash watcher writes its record
        if ss["send"] == "on" and is_release_version(version):
            after_game(kit, version, user, pc)
        return 0
    if cmd in ("player-watch-bg", "player-watch"):
        if len(argv) < 2 or not argv[1].isdigit():
            return 1
        if cmd == "player-watch-bg":
            spawn(kit_path, "player-watch", argv[1])
        else:
            player_watch(kit, int(argv[1]), version, user, pc)
        return 0
    if cmd == "player-form":
        return player_form(kit, version, user, pc)
    if cmd == "send-pending":
        try:   # (the player's own reports first: whatever the automatic reports' answer is; a test kit keeps them)
            player_reports(kit, version, pending=True, user=user, pc=pc)
        except Exception:  # noqa: BLE001 (the queue still goes)
            pass
        if not is_release_version(version):
            return 0
        send_queue(kit, user=user, pc=pc)
        return 0
    if cmd == "at-start":
        try:
            show_crash_hint(kit, version)   # (the last crash in one line, kit-crash-next-start-hint-0143)
        except Exception:  # noqa: BLE001 (never stops the start)
            pass
        waits = False   # (a report the player sent from the game with no kit beside it, or with no network: sent now)
        try:
            waits = player_waiting(kit)
        except Exception:  # noqa: BLE001 (never stops the start)
            pass
        # asked once per question version: never answered, or answered the default-no question, is asked again
        to_ask = ss["ask"] < SEND_ASK_VERSION
        kit.update_address(send="" if to_ask else ss["send"])
        url = kit.url()
        if to_ask and url:
            yes = ask(url)
            ss = set_choice(kit, yes)
            print("Sending is on. bash start-squadala.sh --problem-reports off turns it off." if yes
                  else "Not sent. bash start-squadala.sh --problem-reports send turns sending on later.")
        if ss["send"] == "on" and is_release_version(version):
            last = kit.send_dir / "result.txt"
            try:
                line = last.read_text(encoding="utf-8").splitlines()[0]
                print(f"Last: {line}")
            except (OSError, IndexError):
                pass
            add_report(kit, version, user=user, pc=pc, wait=5)
            if waits or (kit.send_dir.is_dir() and any(kit.send_dir.glob("*.zip"))):
                spawn(kit_path, "send-pending")
            return 0
        if waits:
            spawn(kit_path, "send-pending")
        if read_report_state(kit.report_state)["choice"] != "on":
            return 0
    # at-start with local reports on, or now: the local report
    with Lock(kit.logs, "reports", 30):
        rs = read_report_state(kit.report_state)
        rep = new_report(kit.logs_to_read(), rs, kit.logs, version, user, pc, None, installed_time(kit.kit),
                         pack_tail_file=kit.logs / "pack-make-failed.txt")
        write_report_state(kit.report_state, rs)
    if rep:
        print(f"Problem report: {rep[1]} new problem(s) in {rep[0]}")
        print("Send it with /bugreport in the Squadala! Discord (addresses, names and codes are masked in it).")
    elif cmd == "now":
        print("Problem report: no new problem in your game logs since the last report.")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(1)
