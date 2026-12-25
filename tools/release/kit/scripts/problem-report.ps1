# Problem reports (docs/problem-reports.md): the co-op module's problems from the player's finished game sessions, masked
# as collect-logs masks them (log-mask.ps1 Protect-LogText: addresses, MAC addresses, the user and PC names, invite codes,
# passwords), players' names masked too, each problem in one report only, written as logs\coop-report-<date>.zip for the
# player to send with the /report bot command. Nothing is sent from here: no webhook, no network. Sending them, when the
# player said yes, is problem-send.ps1's (it makes them with these functions).
#
# Opt-in, asked once: start.ps1 calls it with -AtStart, which asks the first time (default no) and remembers the answer in
# logs\problem-reports.json; with yes, each start makes a zip when the sessions since the last one had a new problem.
# problem-report.cmd (-Now) makes one at once, whatever the answer (the player asked for it); problem-report.cmd on (or
# off) changes the answer; off turns sending off too. problem-report.cmd send (or nosend) turns sending on or off.
# Dot-source it for its functions (tools\release\tests\problem_report_test.ps1); run as a script for the above.
param([Parameter(Position = 0)][ValidateSet('on', 'off', 'send', 'nosend', 'note')][string]$Turn,
      [Parameter(Position = 1)][ValidateSet('on', 'off')][string]$Value, [switch]$AtStart, [switch]$Now)

# The module's problems: its own warnings and errors, lines that say something failed, was refused, gave up, timed out or
# was lost, faults the guard caught, crashes, and the exe's row 502 guard (patches-v4 0035: its draw slots H1/H2 verdict), its row 1149 guard, its row 2367 guard (patches-v4 0100: a draw job's slot) and the
# native NVN layer's own trouble lines (patches-v4 0059: 'nvn: ... is not a block', BeginRecording while recording, names slot). The words are whole words, as the module writes them (lower case), so a
# scene's name (Lost Woods) or a note that only mentions a crash is not a problem. Matched case-sensitively (-cmatch).
$script:ProblemLine = '(?i:warning|error): coop|coop: (?:link ended|rejoin try \d+ failed): |coop: .*\b(?:fail\w*|could not|couldn''t|refus\w*|not taken|gave up|' +
    'giving up|stuck|lost|timed out|not written|not sent|damaged|mismatch\w*|wrong)\b|coop: guard: a fault|\brow 502 guard\b|' +
    '\brow (?:1149|2367) guard\b|\bnvn: (?:BeginRecording while recording|command buffer 0x[0-9a-f]+ names slot \d+|pool class \d+ link \S+ is not a block)|' +
    '\bCRASH\b|\bcrash record\b|\b(?i:fatal error|unhandled exception)\b|\bmem: commit of .* failed \(error \d+\)|\bmem: Windows is out of memory|\bstill refused after \d+ s at the commit limit|\bboss end: .*: missing |\bboss watch: .* end .*: drifts (?!anim=0 verb=0 life=0 parts=0)'
# Routine status lines that only contain such words (counters a second or every 10 s, notes of normal states; 0.14.1: the
# traffic, relay, boss-shot, copy and end-of-session notes, a load window with the title menu up, a crash's register and
# stack dump lines; the lock line is read apart, ProblemLockRx)
$script:ProblemRoutine = 'coop: mods: .+ \([^()\s]+ [^()]*\): (?:on|off)(?:, game files)?(?:, code)?\s*$|coop: mods: .+: "[^"]*" changes at the next start\.\s*$|coop: enemy form: form gauge: the containers are stuck \([^)]*\): the game''s refresh asked|coop: host: boss fight: .* owner changes \d+ \(|coop: pose: |coop: actors: in \d+ s|invite code is made|camera lost, markers off|' +
    'coop: flags: (by the game''s events|native)|so far; |coop: objects: list head|[\w)]/s\b.*[\w)]/s\b|' +
    'local co-op: launcher: \d+ started, \d+ ran already, [1-9]\d* did not start; [^:]*\blost \[\], [^:]*: Local co-op: \d+ games need about 4 GB of video memory each; this PC''s .* has [\d.,]+ GB\. Play with fewer players on this PC, or online with a second PC\.\s*$|' +
    'local co-op: launcher: \d+ started, \d+ ran already, [1-9]\d* did not start; [^:]*\blost \[\], [^:]*: Local co-op on one Steam Deck needs Desktop Mode \(or a docked screen in Desktop Mode\): Game Mode shows one game window at a time\.\s*$|' +
    'coop: save: asked our game for its own autosave \(an event''s end request\), for the test commands'' autosave: the game''s own gate may refuse it\s*$|coop: flags: traffic:|coop: host: (stopping; relayed|flags relayed)|coop: event run: .*non-member pauses? refused|the first non-member pause refused|coop: bosses: (boss )?shots?:|coop: objects: copies: \d+ own plays refused|coop: pvp native: (?!the client refused)|coop: pvp stun: (?:ended|our Link plays )|coop: drops: .*unloaded here, not taken|server refused: server full|server the host ended the session|coop: actors: ''.*'' not made: a copy enemy''s own shot|coop: save: our game''s gate took the autosave ask( \(an earlier ask was still marked\))? after \d+ refusals|coop: ocarina heard: .*: a replay \(its cell is in a puppet block\): not sent|coop: world: .*: the mover put it down whole: ours not sent|coop: pvp: our Link''s life -?\d+ -> -?\d+ \(the game''s hit was not taken\)|coop: stuck load: it ended after all|coop: title: a load never ended last time|coop: puppet: P\d+ real Player''s poses, last \d+ frames: .*\b0 refused\b|coop: host: refused a connection, reason 11\b|coop: host: refused a connection, reason \d+: the host left before answering|a load window open for \d+ s(?=.*title menu up: (?!no))|CRASH:\s+(?:x\d+\b|\[x\d+)|coop: host: relay: the relay refused this host: another host has this room name|coop: host: UPnP: could not remove the forward of UDP port \d+: the router drops it by itself|local co-op: launcher: \d+ started, \d+ ran already, 0 did not start; [^:]*\blost \[\], [^:]*$|coop: lift: P\d+''s copy is left to our Link''s lift \(.*\), not asked: asked already in this lift|coop: drops: .* lost, actor deleted|coop: puppet: P\d+: create refused \d+ times; trying again every 5 s|coop: hearts: save check: .*-> refused: a (?:randomizer seed|mod''s saved values list) is served|coop: multiplayer tab: host: a pasted answer code was not taken: (?!.*could not be used)|coop: puppet: P\d+ lift: our Link''s lift would take it, but its game is known to refuse \(.*\): not left to the game, placed again|coop: puppet: P\d+''s real Player is taken out from under our thrown Link|coop: drops: .*, actor kept|coop: puppet: P\d+: Ocarina module 0x|worn again \(gear-refused-0130\)|coop: world: .*sign word .* not written: holds .*\(a pointer or two floats\)|coop: frame: \d+ of \d+ calls of our frame work took over| frame: [\d.]+ ms ours=[\d.]+ ms top=|coop: world: .*: the mover''s break came: ours not sent|coop: teleport: .* asked to come here: refused(?: \(off\)|, reason [123]\b)|coop: host: UPnP: the router refused to forward UDP port \d+|coop: flags: count 0x[0-9a-f]+ \+\d+ here was a pickup another player had taken|coop: scrubs: .* hit by another game''s hit given here: not sent back|coop: boss: Dm_\w+_BossOut: our game asked it again, not taken .*\(one per game\)|coop: boss: our boss left its pre-battle phase or lost life here|coop: native player: P\d+''s copy''s own PreAbyss .*its player''s game judges its fall|coop: host: player \d+: \d+ flag change\(s\) refused just after the host''s save load|coop: seed gate: the host''s game refused this one for the randomizer seed|coop: flags: reward .* got here while another player''s copy of the same reward had come: put back, not sent|coop: drops: .* listed again but taken or lost meanwhile: deleted|coop: save: player \d+ asked for our save again within 10 s: ignored|coop: lift probe: the manager refused our Link''s request|coop: bosses: .*: copy key .* \(0x[0-9a-f]+\): \d+ put back(?:, \d+ lag pairs, \d+ catch-ups, 0 uncancelled)?, 0 refused|coop: world: .*: another game''s life 0 not written: our Link moves it|coop: save: our game''s gate refused the autosave ask \((?:step 3, )?its cooldown after a save, \+0x15c = [\d.]+\): asked again every|server refused: the host restarted its server \(it has a new join password now\)|coop: server refused: the host took you out of the game|coop: save: the host''s save not written: this game uses its own saves \(|coop: refused\s*$|coop: cutscene: our game started the story cutscene .*: not sent|coop: save: resync from host: refused \(not a guest in a session|coop: host: refused a connection, reason 4\s*$|coop: hearts: save check: MaxLife (?<ml>\d+) expected \k<ml>\b.*refused: no one-time list|coop: sound count |the owner''s move was not taken by the game \(3: its slot had taken a request this frame\)|Multiplayer page says: Turned away: wrong protocol version|the join was turned away \(wrong protocol version\)|server refused: wrong protocol version|(?:server refused: |Multiplayer page says: Turned away: |the join was turned away \()the host plays another randomizer seed than this game|coop: host: messages the server could not send: reliable 0, unreliable \d+(?: \([^)]*\))?; players dropped to rejoin 0\s*$|' +
    'coop: horse hit: horse copy hit \(P\d+''s Epona, counted \d+\): not sent: not ours \(an enemy''s or another player''s\)|coop: native player: P\d+''s copy''s own PreDie \(.*\) not taken: its player''s game judges its death|' +
    'coop: cutscene: our game started \S+: not sent \(it changes the player''s own things\)|coop: bosses: .*: its move started over as ours was not taken by the game \(3: its slot had taken a request this frame\)|coop: lift: our held Link''s own PreAbyss \(the game''s void-out reaction\) not taken(?:: it is in P\d+''s hands| \d+ times in this hold)|: kept and waited for \(not a failed create\)\s*$|coop: bosses: .*: aim slot \d+: owner \(.*\), ours before \(.*\): ours: no place: not written \(it aims as its own\)\s*$|' +
    'coop: (?:dungeon|cutscene|pickup share): .*not sent \(not in a room: [^)]*\)|' +
    'coop: chat not sent \((?:no session: Solo|co-op off: a code mod)\)|' +
    # filter-39 (0144): v0.15.0 diagnostics: lift probe, copy ctx 60 s counters and start-up config, live use, all-zero host summaries, awake hold
    'coop: puppet: P\d+ lift probe(?: \(changed\))?: held (?!.*\brefus)|' +
    'lift probe: \S+ no longer held|' +
    'coop: copy ctx: 60 s: .*; refused copy 0 seat 0(?: \(refuse off\))?; .*leaks 0, stale 0, full 0, |' +
    'coop: live use: copy shot guard (?:on|off) |' +
    'coop: copy ctx: refuse (?:on|off) \(LICHII_COOP_COPY_CTX_REFUSE=0 turns it off\)|' +
    'coop: copy ctx guess: |' +
    'coop: copy ctx: feel requests \([^)]*\) wrapped: refused inside another player''s copy''s update \(counted\)|' +
    'coop: puppet: live use: P\d+ given \d+ edges \(.*copy feel refused 0 \(family off: |' +
    'spawns refused \(fix-spawn-grief-0144\): (?!.*\b[1-9]\d*\b)|' +
    'save load fence: refused 0, acks \d+, acks refused 0, timed out 0\s*$|' +
    # filter-42 (0151): designed notes still counted in kit v0.15.0 (row 1912): feel totals, awake counter, refused feel ask, own play played now, pusher-owned block moved
    'coop: copy ctx: feel \(totals\): |' +
    'coop: awake: held now \d+ \(cap \d+\), holds \d+, cap skips 0(?:, refused skip asks \d+ calc, \d+ level, \d+ tier)?\s*$|' +
    'coop: copy ctx: feel: .* asked .* \(refused: skipped with its own nothing answer\)\s*$|' +
    'coop: objects: \S+: its own play .* was refused in the frame it became ours: played now|' +
    'coop: world: \S+ \S+ moved here with no Link of ours at it: not a push of ours, not sent \(the pusher.s game owns it\)|' +
    'coop: awake: held \S+ of player \d+: its game''s far-skip is refused \(requests |' +
    # quiet-cct-writer-line-0152 (row 2196): the gate is on; the rule does not cover "not wrapped" / "off by LICHII_COOP_CCT_GATE"
    'coop: bosses: a boss copy''s CCT move state has one writer, |' +
    # filter-43 (0152): routine lines of kit v0.15.1 rows 2014-2130 (red setup checks, watched copy writes, guess notes, lines not sent while the link is down, unsteered boss)
    'coop: hv preflight: .+ fail\s*$|' +
    'coop: copy ctx: .*\(seen, not refused\)\s*$|' +
    'coop: puppet: P\d+ \S+: carried: its player''s AS variables \(row 307\) are not written while carried|' +
    'coop: boss aim guess: |coop: boss door guess: |coop: objects: look guess: |coop: enemy form: form (shot|water|wall|root) guess: |' +
    'coop: scrubs: brother \S+ [0-9a-f]+ stunned in its owner P\d+''s game: shown here, not sent\s*$|' +
    'coop: navi: our Npc_Navi (?:is not on the actor list|is not out), sending NAVI_SAMPLE \(not sent\)\s*$|coop: drops: asked for the drops of .+ \(not sent\)\s*$|coop: objects: rolled \S+ shared as made \d+ \(not sent\)\s*$|' +
    'coop: ocarina heard: .*: note, not sent \(our command is not playing the Ocarina\)\s*$|' +
    'coop: objects: boss copy anim .*\bgave up 0, own asks refused (?:0\b|\d+;.*: extrapolated 0%, starved 0%;)|' +
    'coop: boss aim: \S+ not steered \(N4 failed: .*\): one owner, it goes at the owner''s Link\s*$|' +
    # quiet-mod-label-refused-0152 (row 2194): a code mod's own bad label call, a note for the mod's author
    'coop: mod [a-z0-9][a-z0-9._-]{0,47}: label_set refused: .*\(said once\)\s*$|' +
    # tooling-problem-filter-gear-retry-0152 (rows 2232, 2110): a refused gear put that is asked again; the give-up counts
    'coop: (?:puppet: )?P\d+ wears [a-z ]+ ''[^'']*'' \(returned 0\): refused, .*; not worn, asked again in \d+ ms \(try \d+ of \d+\)\s*$|' +
    # tooling-problem-filter-denied-liveuse-0152 (row 2233): the host said no to a player; the host's own choice
    'coop: host: refused a connection, reason 9: the host did not let .* in(?: \(and keeps them out\))?\s*$|' +
    # tooling-problem-filter-run-teleport-0152 (row 2316): /teleport is off while a run is on, by design
    'coop: rogue: /teleport refused: a run is on\s*$|' +
    # tool-problem-filter-refusals-0152 (row 2305): the test script's hit out of a boss's reach; one intro per fight
    'coop: test hit \S+ 0x[0-9a-f]+: refused, out of reach: |' +
    'coop: boss: \S+: our game asked it again \d+ s after it ended here, not taken \(refused at the request\): one intro per fight(?: \(asked as [^)]*\))?\s*$|' +
    # fix-problem-filter-boss-asked-0152 (row 2368): a note of each event the game asks for, not a failure
    'coop: boss: the game asked the event ''[^'']*'' \(not taken\)(?:: refused by co-op)?\s*$|' +
    # fix-problem-filter-variation-put-0152 (rows 2376-2378): the feint test log's line of a copy's move, not a failure
    'coop: bosses: \S+: variation put in, not taken yet: verb \d+ (?:plain|''[^'']*'') \(seq \d+\)(?: after \d+ more plain)?\s*$|' +
    # fix-problem-filter-boss-cct-0152 (row 2386): a boss copy's own move-state ask, refused by design (one writer)
    'coop: bosses: boss copy CCT: \S+: its own ask for move state \d+ refused \(its owner''s \d+\): one writer, the body stays in its owner''s state \(design-boss-rally-0151 P-B\)\s*$|' +
    'coop: bosses: boss copy CCT: \S+: own asks refused \d+ while a copy \(design-boss-rally-0151 P-B\)\s*$|' +
    # tooling-problem-filter-zzl-0152 (row 2267): link-down navi notes, a fall rescue refused while down, the boss aim's own fallback
    'coop: navi state: ours type \d+ lock \d+ hidden \d+ target (?:none|P\d+ \([^)]*\)), sending NAVI_STATE \(not sent\)\s*$|coop: navi: our Npc_Navi is out at [-\d. ]+ from our Link, sending NAVI_SAMPLE \(not sent\)\s*$|coop: unstuck: (?:you kept falling: refused: unstuck: not while you are down \(|refused: unstuck: not while you are down\s*$)|coop: boss aim: \S+ lost its target: slot 0 holds no actor for \d+ ms \(kind [^)]*\): its own AI picks again|' +
    # filter-45 (0152): a fall rescue that was asked, the Trial's cooldown wait and second autosave ask (rows 2511, 2512, 2514)
    'coop: unstuck: you kept falling: (?:fight arrival|entrance) .+ of .+: place move to -?[\d.]+ -?[\d.]+ -?[\d.]+: asked \([^)]*\)\s*$|' +
    'coop: rogue: kit: our game''s gate refuses for its cooldown after a save: waited for \((?:not measured yet|about \d+ s)\)\s*$|coop: rogue: kit: our autosave asked again \(its window ended refused\)\s*$'
# CONTEXT lines (filter-13): a notice the player already reads in the game; never a report by itself, not counted, kept in
# the text of a report sent for other lines. PAIR lines: a problem only when the same report has $ProblemPairNeeds (the
# create's abandon line); alone they are routine. (as problem_report.py)
# fix-client-disconnect-why-0152: why each link to the host ended, and each failed rejoin try: kept with a report (its
# "link keeps ending" warning, the same cause again and again, is the problem).
# filter-45 (0152): the Trial's "menu stayed open" message to the player
$script:ProblemContext = 'coop: rogue: the menu stayed open, so your game could not save: no run\. Press Start run again and close the menu\.\s*$|' +
    'coop: link ended: |coop: rejoin try \d+ failed: |coop: look: the \S+ wardrobe''s step failed \(bad allocation\): tried again at the next step|coop: look: the look worker''s pass failed \(bad allocation\): tried again at the next one|' +
    'warning: coop: the game was not started with Start Squadala|warning: coop: memory: low: |warning: coop: this game''s network thread ran \d+ ms late|warning: coop: host: the server''s thread ran \d+ ms late|' +
    'warning: coop: no packets from the server for \d+ ms|warning: coop: connection lost; reconnecting|coop: host: player \d+ left: .*\(timed out|' +
    '(?:server refused: |Multiplayer page says: Turned away: |the join was turned away \()(?:wrong join password|this host asks for its join password on its own network too)|' +
    'coop: host: refused a connection, reason 6\b|too many wrong join passwords from one (?:address|Steam player|relayed player): it is turned away for \d+ s\s*$|' +
    'a new join password typed: not taken: the join password is shorter than \d+ characters\s*$|' +
    'coop: host: refused a connection, reason 9: .*''s knock was replaced by a new one from the same address\s*$|' +
    'coop: host: UPnP: could not remove the forward of UDP port \d+: remove it in the router''s page|' +
    'coop: host: UPnP: could not forward UDP port \d+: the router already forwards it to another device|' +
    'coop: host: UPnP: could not renew the forward; trying again in 60 seconds|' +
    'coop: pause world: the map change event \S+ is refused while the world runs under a menu|' +
    'coop: scene flow: the map change event \S+ is refused: the way back to the title has pressed Title Screen|' +
    'coop: cutscene: our game started \S+: not sent \((?:a part of a gift scene|the game has no event setting of that name|it changes the player''s own things|it turns a room of each game''s own)|' +
    'coop: host: relay: a guest asked for the direct way: not taken, they come through the relay\s*$|' +
    'coop: enemy form: not taken again: |coop: pvp stun: P\d+''s copy never showed the stun pose in \d+ ms \(last |coop: objects: share a hit for our enemy that was not here was lost \(\d+ from player \d+\)|' +
    '(?:server refused: |Multiplayer page says: Turned away: |the join was turned away \()the host banned you from this game|coop: bosses: .*: ours held ''.*'' \(brain -?\d+, action (?:-?\d+|none), life -?\d+\) \d+ s with no hit(?:, moved [\d.]+ m)?: stuck, its AI chooses again \(\d+ of \d+\)\s*$|' +
    'coop: save: our game(?: is in its autosave cooldown for longer than the wait and its last save is more than \d+ s old| did not save within \d+ s of the ask \([^)]*\)|''s autosave is off \(its own setting\)): sending our last save on disk|coop: save: our game''s own gate refused the autosave the whole window: the guests get our last save on disk\s*$|coop: save: our game''s gate (?:refused the autosave ask|refuses the autosave ask for its player state alone) \((?:step 4, a player state it does not save in \(a talk or a cutscene\), [^)]*\): asked again every|step 2, [^)]*\) after \d+ refusals: the guests get our last save on disk at once)|' +
    'coop: host: refused a connection, reason 3\b|coop: voice: microphone .* is not connected; silence until it is back\s*$|local co-op: launcher: \d+ started, \d+ ran already, 0 did not start; [^:]*\blost \[\], [^:]*: Not enough free memory for \d+ games? \(about [\d.]+ GB needed, \d+ GB free: RAM \+ page file\)\. The game may close: close other programs(?:, or [^.]*)?\.\s*$|' +
    'warning: coop: title: save list: not read again after \d+ s \(.*\): still watched\s*$|coop: host: messages the server could not send: reliable \d+, unreliable \d+(?: \([^)]*\))?; players dropped to rejoin 0\s*$|' +
    'coop: server refused: the host did not let you in|coop: host: refused a connection, reason \d+: the game speaks protocol \d+, older than this server''s \d+|coop: look: no puppet pack at [^\n]*(?:a whole new pack waits in _coop-puppet\.new|the kit''s start said: made while a Squadala game was running)|coop: voice: microphone .*\((?:only silence|Off in Longshot)\): the others hear nothing\s*$|' +
    'coop: teleport: stopped: the connection was lost\s*$|' +
    # filter-37 (0144): the designed keep of a dungeon event start after a lost connection
    'coop: dungeon: our game started the event \S+: not sent \(reconnecting\): kept until we are back\s*$|coop: dungeon: our event \S+ begun while not connected: not sent \(its event is over\)\s*$|' +
    # quiet-cutscene-theirs-0152: the designed keep of a cutscene another player started here first (row 176)
    'coop: cutscene: our game started the story cutscene \S+, which player \d+ started here earlier \(held for us\): theirs, not sent\s*$|' +
    # fix-darklink-takeover-restart-0152 (row 2471): our Dark Link's body ended with no session up: nobody to tell
    'coop: dark link bodies: our Dark Link''s body ended \(no session or switched off\): off said \(epoch \d+\) \(no session: not sent\)\s*$|' +
    # tooling-problem-filter-steam-lobby-0152 (row 2224): a refused Steam lobby join is shown to the player
    'coop: (?:host|multiplayer tab): Steam: Steam did not let this game into that lobby \(a wrong code, the host left, or not friends\)\s*$|' +
    # tooling-problem-filter-denied-liveuse-0152 (row 2233): a puppet's designed fallback to its donor's live use
    'coop: puppet: live use: P\d+ family .* off until the scene changes \(\d+ mismatches in \d+ s\): their donor shows it\s*$'
$script:ProblemPair = 'coop: puppet: P\d+: request 0x\w+ in handle slot 0x\w+ timed out before it gave an actor'
$script:ProblemPairNeeds = 'its create timed out'
# CENSUS lines (flag census, design-flag-census-0142): the flags the game wrote that no list of ours has. Never a problem
# and not counted; in a report sent for other lines they are its last section, "Flags no list has", uncut to 1000.
# (as problem_report.py)
$script:ProblemCensus = 'coop: flags: census: '
$script:ProblemCensusCut = 1000
# WAY lines (design-room-direct-way-0144 E): how each room guest reached the host (the host's "direct way: guest let
# through" / "direct way: no, <why>", the guest's "direct way: result" / "direct way: silent"). Never a problem and not
# counted; in a report sent for other lines they are their own section, "Ways to the host". (as problem_report.py)
$script:ProblemWayRx = New-Object regex 'coop: (?:host: direct way: (?:guest let through|no, )|join: direct way: (?:result |silent )|net: ways: )', 'Compiled'
# A start merge that failed or timed out: the report keeps the last $ProblemMergeKept lines of the tool's own output
# before it (context: in the text, not counted)
$script:ProblemMergeEnd = 'coop: merge: (?:ended with \d+ after|did not end in \d+ ms|could not be started)'
$script:ProblemMergeFailed = 'coop: merge: (?:ended with [1-9]\d* after|did not end in \d+ ms \(timed out\))'
$script:ProblemMergeKept = 5
# (fix-merge-game-files-unread-0152: its first lines, why it ran without the game's files, kept beside those)
$script:ProblemMergeGame = 'coop: merge: Game files:'
# The multiplayer tab's lock line (held or waited N ms): not a line of its own, one line with the largest N from 500 ms
$script:ProblemLock = 'multiplayer tab: the menu''s lock (?:held|waited) (\d+) ms'
$script:ProblemLockMin = 500
$script:ProblemSessionsListed = 20
# (crash-context: a run that ended in a CRASH record brings its last coop: lines before the CRASH line, not counted: the
# newest $ProblemCrashTailRuns crashed runs of one report)
$script:ProblemCrashTailLines = 30
$script:ProblemCrashTailRuns = 3
# (tooling-crash-record-boss-brains-0144, row 1313: every boss brain line of the run before the crash goes with them, the
# newest $ProblemCrashBrainLines, in the log's order: the 523 discriminator "a copy's brain verb is N, the owner's M", "its
# own AI started again (brain 0)", "put back ... refused", "held from the owner's first state", "ours held ... (brain N"; fix-crash-gohma-fight-update-0152: and
# whom a boss was set at, its refills and a target that was gone, "boss aim: ...": the crash in a Target slot's link)
$script:ProblemCrashBrainLines = 60
$script:ProblemCrashBrainRx = [regex]'coop: bosses: .*(?:brain verb|\(brain \d|started again|put back|owner''s first state)|coop: boss aim: .*(?: refill|refill: | is gone| goes at |lost its target)'
# fix-crash-record-fatal-text-0144 (rca-crash-hos-fatal-ai-0144): Longshot's own start lines of the mods' switched ExeFS
# patches ('mods: <mod>: its ExeFS patches are on/off at this start (built in behind a switch)', then 'mods: ExeFS patches:
# N of M switched mods on; ...') go with them too: which code mods were on in the run that crashed. The run's first
# $ProblemCrashExefsLines, in the log's order.
$script:ProblemCrashExefsLines = 40
$script:ProblemCrashExefsRx = [regex]'mods: .+: its ExeFS patches are (?:on|off) at this start|mods: ExeFS patches: \d+ of \d+ switched mods on'
# (tooling-problem-mem-lines-0144, rca-crash-boot-guest-window-0144: Longshot's own commit-limit lines, "mem: commit of .. failed
# (error 1455)", "mem: Windows is out of memory", "still refused after 5 s at the commit limit", have no "coop:": they are problem
# lines, and the newest $ProblemCrashMemLines of them go with a crash's lines too, so a crash at the PC's commit limit reads so)
$script:ProblemCrashMemLines = 10
$script:ProblemCrashMemRx = [regex]'\bmem: commit of .* failed \(error \d+\)|\bmem: Windows is out of memory|\bstill refused after \d+ s at the commit limit'
$script:ProblemCrashTailHeading = "Before the crash (the last $($script:ProblemCrashTailLines) coop: lines of each crashed run, with every boss brain line before them (the newest $($script:ProblemCrashBrainLines)) and the start's switched ExeFS patch lines, not counted):"
# Where the module writes a player's name: player 2 joined: Mido, player 2 left: Mido (...) (the server), player 2 'Mido'
# joined (a game), Mods: player 2 (Mido), name 'Mido' (our own)
$script:ProblemNameAt = 'player \d+ (?:joined|left): (?<n>[^(]+?)(?= \(|$)|player \d+ ''(?<n>[^'']+)''|' +
    'Mods: player \d+ \((?<n>[^)]+)\)|name ''(?<n>[^'']+)''|join_lan: joining (?<n>.+?)''s game on this network'
# Dotted words that are file names, not host names (the gate)
$script:ProblemFileExt = '^(?i:exe|dll|txt|log|ini|json|zip|cpp|hpp|h|ps1|cmd|bat|pak|sav|bin|png|dds|cfg|toml|md|nup|pdb|buil|bfres|bflyt|blarc|bfarc|bfsha|bntx|bflim|bars|ainb|asb|pack|sarc|byml|bgyml|zs)$'
# How many report zips are kept in logs\ (the oldest go)
$script:ProblemZipsKept = 10

# How much of a line a report keeps: the merge's and the look's lines end in a file's path (row 1098 lost it at 300); the
# randomizer's, the heart check's and the 'has no Liftable' lines end in their why (rows 1224, 1229); the flags' load
# window line ends in its reader misses, step and scene (row 2422)
function Get-ProblemLineCut([string]$Line) { if ($Line -match 'coop: (merge|look|mods: randomizer|hearts: save check):|has no Liftable|a load window open for') { 700 } else { 300 } }

function Get-ProblemStateFile([string]$Kit) { Join-Path $Kit 'logs\problem-reports.json' }

# The answer (on, off, or '' when never asked), the sessions read and the problems reported (oldest first), from the state
# file.
function Read-ProblemState([string]$Path) {
    $state = @{ choice = ''; runs = @(); sent = [ordered]@{} }
    try {
        $j = Get-Content -LiteralPath $Path -Raw -ErrorAction Stop | ConvertFrom-Json
        if ($j.choice -in @('on', 'off')) { $state.choice = $j.choice }
        if ($j.runs) { $state.runs = @($j.runs) }
        if ($j.sent) { foreach ($p in $j.sent.PSObject.Properties) { $state.sent[$p.Name] = [string]$p.Value } }
    } catch { }
    $state
}

# Keeps the newest 200 sessions and 5000 problems (sent is in the order they were reported).
function Write-ProblemState([string]$Path, [hashtable]$State) {
    $dir = Split-Path -Parent $Path
    if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
    $runs = @($State.runs | Select-Object -Last 200)
    $sent = [ordered]@{}
    foreach ($k in @($State.sent.Keys | Select-Object -Last 5000)) { $sent[$k] = $State.sent[$k] }
    $json = [ordered]@{ choice = $State.choice; runs = $runs; sent = $sent } | ConvertTo-Json -Depth 3
    $tmp = "$Path.new"
    [System.IO.File]::WriteAllText($tmp, $json, (New-Object System.Text.UTF8Encoding $false))
    Move-Item -LiteralPath $tmp -Destination $Path -Force
}

# Compiled once: a log is read a line at a time, and Windows PowerShell's per-line cost is most of a start's wait.
$script:ProblemLineRx = New-Object regex $script:ProblemLine, 'Compiled'
$script:ProblemRoutineRx = New-Object regex $script:ProblemRoutine, 'Compiled, IgnoreCase'
$script:ProblemLockRx = New-Object regex $script:ProblemLock, 'Compiled'
# The module's own start line ("coop: build v0.14.1, protocol 25"): which module made a session. The text is the player's
# (untrusted): only version characters and digits are taken.
$script:ProblemModuleRx = New-Object regex 'coop: build (?:[A-Za-z]+ )?([A-Za-z0-9._+-]{1,40}), protocol (\d{1,4})\b'
$script:ProblemContextRx = New-Object regex $script:ProblemContext, 'Compiled'
$script:ProblemPairRx = New-Object regex $script:ProblemPair, 'Compiled'

# fix-crash-line-never-deduped-0152 (report 2197): a crash's own lines ("[hos <thread>] CRASH: ..."), the register and stack
# dumps left out. No routine or context rule is asked about them (as problem_report.py CRASH_LINE).
$script:ProblemCrashLineRx = New-Object regex '^\s*(?:\[[^\]]*\]\s*)+CRASH:', 'Compiled'
$script:ProblemCrashDumpRx = New-Object regex 'CRASH:\s+(?:x\d+\b|\[x\d+)', 'Compiled'
$script:ProblemCrashPartRx = [regex]'CRASH: (?:host backtrace|guest backtrace|host registers|thread )'   # (what follows a crash's first line)
$script:ProblemCrashFrameRx = [regex]'([^\s/\\]+)\+(0x[0-9a-fA-F]+)'

# The CRASH lines of a run (masked, in order) as one group per crash: a new one starts at each first line. Each group is
# @{ Key; Lines }.
function Get-ProblemCrashGroups([string[]]$Lines) {
    $groups = New-Object 'System.Collections.Generic.List[hashtable]'
    $headed = $false
    foreach ($t in $Lines) {
        $head = -not $script:ProblemCrashPartRx.IsMatch($t)
        if ($groups.Count -eq 0 -or ($head -and $headed)) {
            $groups.Add(@{ Key = ''; Lines = (New-Object 'System.Collections.Generic.List[string]') })
            $headed = $false
        }
        $groups[$groups.Count - 1].Lines.Add($t)
        $headed = $headed -or $head
    }
    foreach ($g in $groups) { $g.Key = Get-ProblemCrashKey $g.Lines.ToArray() }
    , $groups.ToArray()
}

# Which crash it is: its first line with the module+offset it stopped at, every other number blanked. Stopped in another
# module (the C runtime, a driver: memcpy or abort() is one place for many crashes) or nowhere known: our first four
# frames of the host backtrace too.
function Get-ProblemCrashKey([string[]]$Group) {
    $head = @($Group | Where-Object { -not $script:ProblemCrashPartRx.IsMatch($_) })
    $s = $(if ($head.Count) { $head[0] } else { $Group[0] }) -replace '^\s*(?:\[[^\]]*\]\s*)+', ''
    $at = $script:ProblemCrashFrameRx.Match($s)
    $s = $s -creplace 'on thread .*? at ', 'on thread # at '
    $s = $s -creplace '(?<![\w.])\?\+0x[0-9a-fA-F]+', '?+#'
    $s = $s -creplace '(?<!\+)(?<!exception )\b(?:0x[0-9a-fA-F]+|[0-9a-f]{8,}|\d+(?:\.\d+)?)\b', '#'
    if (-not $at.Success -or $at.Groups[1].Value -notmatch '^(?:longshot|hookshot)') {
        $trace = @($Group | Where-Object { $_.Contains('CRASH: host backtrace') })
        $frames = @(if ($trace.Count) { $script:ProblemCrashFrameRx.Matches($trace[0]) | ForEach-Object { $_.Value } })
        if ($at.Success) {
            $i = [array]::IndexOf($frames, $at.Value)
            if ($i -ge 0) { $frames = @($frames | Select-Object -Skip ($i + 1)) }
        }
        foreach ($f in @($frames | Where-Object { $_ -match '^(?:longshot|hookshot)' } | Select-Object -First 4)) { $s += " $f" }
    }
    'crash-' + (Get-ProblemFingerprint $s -Exact)
}

# '' (not a problem), 'problem', 'context', 'pair', 'census' or 'way'
function Get-ProblemKind([string]$Line) {
    if ($script:ProblemCrashLineRx.IsMatch($Line)) { return $(if ($script:ProblemCrashDumpRx.IsMatch($Line)) { '' } else { 'problem' }) }
    if ($Line.Contains($script:ProblemCensus)) { return 'census' }
    if ($script:ProblemWayRx.IsMatch($Line)) { return 'way' }
    if (-not $script:ProblemLineRx.IsMatch($Line) -or $script:ProblemRoutineRx.IsMatch($Line)) { return '' }
    if ($script:ProblemContextRx.IsMatch($Line)) { return 'context' }
    if ($script:ProblemPairRx.IsMatch($Line)) { return 'pair' }
    'problem'
}

function Test-ProblemLine([string]$Line) {
    (Get-ProblemKind $Line) -eq 'problem'
}

# Players' names: the ones a line names where the module writes a name are added to $Names; every name known becomes
# <name> (in this line, and in later lines that name a player bare).
function Protect-ProblemNames([string]$Text, [System.Collections.Generic.HashSet[string]]$Names) {
    foreach ($m in [regex]::Matches($Text, $script:ProblemNameAt)) {
        $n = $m.Groups['n'].Value.Trim()
        if ($n.Length -ge 2 -and $n -notmatch '^<[a-z]+(-\d+)?>$') { [void]$Names.Add($n) }
    }
    foreach ($n in @($Names | Sort-Object Length -Descending)) {
        $Text = [regex]::Replace($Text, '(?<!\w)' + [regex]::Escape($n) + '(?!\w)', '<name>')
    }
    $Text
}

# The problem a masked line is, the same for every occurrence: its thread tag, the masks' numbers (<lan-1>, <lan-2>),
# addresses and numbers blanked (names are <name> already).
# -Exact (a census line): its hashes and counts are its content, so only the prefix goes (as problem_report.py)
function Get-ProblemFingerprint([string]$Masked, [switch]$Exact) {
    $s = $Masked -replace '^\[[^\]]*\]\s*', ''
    if (-not $Exact) {
        # design-boss-takeover-stuck-0153 P0: a stuck take-over's own state ("; plan ...") is no kind of its own
        $s = $s -replace '(take-over stuck: restarted \([^)]*?); plan [^)]*\)', '$1)'
        $s = $s -replace '<([a-z]+)-\d+>', '<$1>'
        $s = $s -replace '0x[0-9a-fA-F]+|\b[0-9a-f]{8,}\b', '#'
        $s = $s -replace '\d+(\.\d+)?', '#'
    }
    $sha = [System.Security.Cryptography.SHA1]::Create()
    try { -join ($sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes($s))[0..7] | ForEach-Object { $_.ToString('x2') }) }
    finally { $sha.Dispose() }
}

# A last gate after masking: anything Protect-LogText would still call an address (a mask it missed), a host name
# (myhost.duckdns.org) or a host with a port (myhost:27510) drops the line.
function Test-ProblemHasAddress([string]$Masked) {
    foreach ($m in [regex]::Matches($Masked, '(?<![\d.])\d{1,3}(?:\.\d{1,3}){3}(?![\d])')) {
        if (Get-MaskKind4 $m.Value) { return $true }
    }
    foreach ($m in [regex]::Matches($Masked, '(?<![\w:.])(?:[0-9A-Fa-f]{0,4}:){2,7}(?:\d{1,3}(?:\.\d{1,3}){3}|[0-9A-Fa-f]{0,4})(?:%[\w.-]+)?')) {
        if (Get-MaskKind6 $m.Value) { return $true }
    }
    # A PCI or USB vendor:device id (10de:25a2) reads like a host with a port. It passes only where a log writes it as
    # one: 'id vvvv:dddd' (the device lines; Mesa's software device has the vendor 10005), 'vk: policy: facts vvvv:dddd' before ' (arch' or ', driver id' (older
    # builds), 'vid:pid=vvvv:dddd' and '(vvvv:dddd) is the Steam Input pad' (controller lines). Anywhere else
    # 'abcd:2751' stays a host.
    $ports = $Masked -replace '(\bid |\bvid:pid=|\bvk: policy: facts (?=\S+ \(arch |\S+, driver id )|\((?=\S+\) is the Steam Input pad))(?:10005|[0-9a-f]{4}):[0-9a-f]{4}(?![\w:]|\.\w)', '$1<pci>'
    if ($ports -match '(?<![\w.<>-])[A-Za-z0-9][\w-]*(?:\.[\w-]+)*:\d{2,5}(?!\d)') { return $true }
    foreach ($m in [regex]::Matches($Masked, '(?<![\w.\\/-])(?:[A-Za-z0-9-]+\.)+(?<tld>[A-Za-z]{2,63})(?![\w-]|\.\w)')) {
        if ($m.Groups['tld'].Value -notmatch $script:ProblemFileExt) { return $true }
    }
    $false
}

# A player's words with each word that is or holds an address (a host name, host:port, an e-mail address) as <address>, the
# other words kept, after Protect-LogText. The whole word goes, up to a space or an East Asian letter: what stands before
# the @ or after the / of an address says as much as the address. What Test-ProblemHasAddress still finds is the caller's.
# Stricter than that gate, which passes a host name after a / \ or _ (a log's paths): here a link (https://...), \\pc\share and
# a host name in any part of the word go too.
function Hide-ProblemAddresses([string]$Text) {
    [regex]::Replace($Text, '[^\s\u2E80-\u9FFF\uAC00-\uD7AF\uF900-\uFAFF\uFF00-\uFFEF]+', {
        param($m)
        # (a letter such as an e with an accent is a letter of the name for the test, any other sign ends it)
        $bare = $m.Value -replace '(?![\x00-\x7F])[\p{L}\p{M}]', 'x' -replace '[^A-Za-z0-9.:-]', ' ' -replace '(?<![A-Za-z0-9])[.-]+|[.-]+(?![A-Za-z0-9])', ' '
        if ($m.Value -notmatch '\S@(\w|$)|\w://|^\W{0,3}\\\\\w' -and -not (Test-ProblemHasAddress $bare)) { return $m.Value }
        '<address>' + [regex]::Match($m.Value, '[.,;:!?)]*$').Value
    })
}

# A log opened as collect-logs opens it: another process may still have it open for writing, or delete it.
function Open-ProblemLog([string]$Path) {
    [System.IO.File]::Open($Path, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read,
        [System.IO.FileShare]'ReadWrite, Delete')
}

# A session's key from the start of its log only: its run_id line, else its size and first 64 KB (the stream is put back
# at its start).
function Get-ProblemRunKey([System.IO.Stream]$Stream) {
    $length = $Stream.Length
    $buf = New-Object byte[] ([int][Math]::Min(65536, $length))
    $got = 0
    while ($got -lt $buf.Length) {
        $n = $Stream.Read($buf, $got, $buf.Length - $got)
        if ($n -le 0) { break }
        $got += $n
    }
    $Stream.Position = 0
    if ([System.Text.Encoding]::UTF8.GetString($buf, 0, $got) -match 'run_id: ([0-9a-f]{16,})') { return $Matches[1] }
    $sha = [System.Security.Cryptography.SHA1]::Create()
    try { 'file-' + $length + '-' + (-join ($sha.ComputeHash($buf, 0, $got)[0..9] | ForEach-Object { $_.ToString('x2') })) }
    finally { $sha.Dispose() }
}

# The players' names a line gives where the module writes a name (Protect-ProblemNames' patterns), added to $Names.
function Add-ProblemNames([string]$Line, [System.Collections.Generic.HashSet[string]]$Names) {
    if ($Line.Contains('player ') -or $Line.Contains("name '") -or $Line.Contains('join_lan: joining ')) { [void](Protect-ProblemNames $Line $Names) }
}

# The players' names in whole logs (the name lines only, nothing kept but the names): for text that is not a log line of
# a session read now (a crash record after a session read before). A log that cannot be read is skipped.
function Get-ProblemLogNames([string[]]$Logs, [System.Collections.Generic.HashSet[string]]$Names) {
    foreach ($log in $Logs) {
        try {
            $stream = Open-ProblemLog $log
            try {
                $reader = New-Object System.IO.StreamReader($stream, (New-Object System.Text.UTF8Encoding $false), $true)
                # (Add-ProblemNames' own test here first: a call for every line of a big log took minutes)
                try { while ($null -ne ($line = $reader.ReadLine())) { if ($line.Contains('player ') -or $line.Contains("name '") -or $line.Contains('join_lan: joining ')) { Add-ProblemNames $line $Names } } }
                finally { $reader.Dispose() }
            } finally { $stream.Dispose() }
        } catch { }
    }
}

# One session's log: its key and its problems, masked. A session in $Known is not read past its start (Events is $null);
# the rest is read a line at a time. Players' names are masked once the whole session is read, with every name it gave
# (a problem line before the player's join line too) and those in $Names (other sessions read now); the session's names
# are added to $Names.
function Read-ProblemRun([string]$Path, [hashtable]$Mask, [string]$UserName = $env:USERNAME,
                         [string]$PcName = $env:COMPUTERNAME, [string[]]$Known = @(),
                         [System.Collections.Generic.HashSet[string]]$Names = $null) {
    if ($null -eq $Names) { $Names = New-Object 'System.Collections.Generic.HashSet[string]' }
    $stream = Open-ProblemLog $Path
    try {
        $key = Get-ProblemRunKey $stream
        if ($Known -contains $key) { return @{ Key = $key; Events = $null } }
        $kinds = @{}   # line -> 'context' / 'pair' (a plain problem is not in it)
        $lines = [ordered]@{}   # each problem line once (address-masked), with its count
        $reader = New-Object System.IO.StreamReader($stream, (New-Object System.Text.UTF8Encoding $false), $true)
        $isProblem = $script:ProblemLineRx
        $isRoutine = $script:ProblemRoutineRx
        $lockRx = $script:ProblemLockRx
        $lockMax = 0; $lockLine = ''
        $module = ''   # 'v0.14.1 (protocol 25)' from the module's start line, '' when the log has none (an older module)
        $mergeTail = New-Object 'System.Collections.Generic.List[string]'
        $mergeGame = New-Object 'System.Collections.Generic.List[string]'
        $seenKinds = @{}   # (report-seen-tally: 'coop: seen:' lines, the first of each kind with its count, 40 kinds; context)
        $coopTail = New-Object 'System.Collections.Generic.Queue[System.Tuple[long,string]]'
        $brainTail = New-Object 'System.Collections.Generic.Queue[System.Tuple[long,string]]'   # (row 1313)
        $exefsTail = New-Object 'System.Collections.Generic.List[System.Tuple[long,string]]'   # (fix-crash-record-fatal-text-0144)
        $memTail = New-Object 'System.Collections.Generic.Queue[System.Tuple[long,string]]'   # (tooling-problem-mem-lines-0144)
        $lineNo = [long]0
        $crash = New-Object 'System.Collections.Generic.List[string]'   # the run's CRASH lines, in order
        $crashTail = $null   # set at the run's first CRASH line: the coop: lines before it
        try {
            while ($null -ne ($line = $reader.ReadLine())) {
                if ($null -eq $crashTail) {
                    $lineNo++
                    if ($line.Contains('CRASH:')) {
                        # (the last coop: lines and the boss brain lines, each once, in the log's order)
                        $before = New-Object 'System.Collections.Generic.SortedDictionary[long,string]'
                        foreach ($q in @($coopTail) + @($brainTail) + @($exefsTail) + @($memTail)) { $before[$q.Item1] = $q.Item2 }
                        $crashTail = @($before.Values)
                    }
                    elseif ($line.Contains('ExeFS patches') -and $exefsTail.Count -lt $script:ProblemCrashExefsLines -and $script:ProblemCrashExefsRx.IsMatch($line)) {
                        $exefsTail.Add([System.Tuple]::Create($lineNo, $line))
                    }
                    elseif (($line.Contains('mem: ') -or $line.Contains('commit limit')) -and $script:ProblemCrashMemRx.IsMatch($line)) {
                        $memTail.Enqueue([System.Tuple]::Create($lineNo, $line))
                        if ($memTail.Count -gt $script:ProblemCrashMemLines) { [void]$memTail.Dequeue() }
                    }
                    elseif ($line.Contains('coop:')) {
                        $coopTail.Enqueue([System.Tuple]::Create($lineNo, $line))
                        if ($coopTail.Count -gt $script:ProblemCrashTailLines) { [void]$coopTail.Dequeue() }
                        if ($line.Contains('coop: boss') -and $script:ProblemCrashBrainRx.IsMatch($line)) {
                            $brainTail.Enqueue([System.Tuple]::Create($lineNo, $line))
                            if ($brainTail.Count -gt $script:ProblemCrashBrainLines) { [void]$brainTail.Dequeue() }
                        }
                    }
                }
                if ($line.Contains('CRASH:') -and $script:ProblemCrashLineRx.IsMatch($line)) {
                    # (kept past the 20000 lines too: a crash is a full run's last lines)
                    if (-not $script:ProblemCrashDumpRx.IsMatch($line) -and $crash.Count -lt 100) { $crash.Add($line.Trim()) }
                    continue
                }
                # (Test-ProblemLine, inline: a call a line is most of the time on a large log)
                if ($line.Contains('player ') -or $line.Contains("name '") -or $line.Contains('join_lan: joining ')) { [void](Protect-ProblemNames $line $Names) }
                if ($module -eq '' -and $line.Contains('coop: build ')) {
                    $mm = $script:ProblemModuleRx.Match($line)
                    if ($mm.Success) { $module = "$($mm.Groups[1].Value) (protocol $($mm.Groups[2].Value))" }
                }
                if ($line.Contains("menu's lock")) {
                    $lm = $lockRx.Match($line)
                    if ($lm.Success) {
                        $ms = [int64]$lm.Groups[1].Value
                        if ($ms -ge $script:ProblemLockMin -and $ms -gt $lockMax) { $lockMax = $ms; $lockLine = $line.Trim() }
                        continue
                    }
                }
                if ($line.Contains('coop: seen: ')) {
                    $t = $line.Trim()
                    $kind = [regex]::Replace($t, '^.*?coop: seen: ', '') -replace '\d+(?:\.\d+)?', '#'
                    if ($seenKinds.ContainsKey($kind)) { $lines[$seenKinds[$kind]]++ }
                    elseif ($seenKinds.Count -lt 40 -and -not $lines.Contains($t)) { $seenKinds[$kind] = $t; $lines[$t] = 1; $kinds[$t] = 'context' }
                    continue
                }
                if (($line.Contains(': direct way: ') -or $line.Contains('coop: net: ways: ')) -and $script:ProblemWayRx.IsMatch($line)) {
                    $t = $line.Trim()
                    $kinds[$t] = 'way'
                    if ($lines.Contains($t)) { $lines[$t]++ } elseif ($lines.Count -lt 20000) { $lines[$t] = 1 }
                    continue
                }
                if ($line.Contains($script:ProblemCensus)) {
                    $t = $line.Trim()
                    $kinds[$t] = 'census'
                    if ($lines.Contains($t)) { $lines[$t]++ } elseif ($lines.Count -lt 20000) { $lines[$t] = 1 }
                    continue
                }
                if ($line.Contains('coop: merge: ')) {
                    if ($line -match $script:ProblemMergeEnd) {
                        if ($line -match $script:ProblemMergeFailed) {
                            foreach ($m in @($mergeGame) + @($mergeTail)) { if (-not $lines.Contains($m) -and $lines.Count -lt 20000) { $lines[$m] = 1; $kinds[$m] = 'context' } }
                        }
                        $mergeTail.Clear()
                        $mergeGame.Clear()
                    } elseif ($line.Contains($script:ProblemMergeGame)) {
                        if ($mergeGame.Count -lt $script:ProblemMergeKept) { $mergeGame.Add($line.Trim()) }
                    } else {
                        $mergeTail.Add($line.Trim())
                        if ($mergeTail.Count -gt $script:ProblemMergeKept) { $mergeTail.RemoveAt(0) }
                    }
                }
                if (-not $isProblem.IsMatch($line) -or $isRoutine.IsMatch($line)) { continue }
                $t = $line.Trim()
                if ($script:ProblemContextRx.IsMatch($line)) { $kinds[$t] = 'context' }
                elseif ($script:ProblemPairRx.IsMatch($line)) { $kinds[$t] = 'pair' }
                if ($lines.Contains($t)) { $lines[$t]++ } elseif ($lines.Count -lt 20000) { $lines[$t] = 1 }
            }
        } finally { $reader.Dispose() }
        if ($lockLine -and -not $lines.Contains($lockLine)) { $lines[$lockLine] = 1 }
        $events = [ordered]@{}
        foreach ($t in $lines.Keys) {
            $masked = Protect-ProblemNames (Protect-LogText $t $Mask $UserName $PcName) $Names
            if (Test-ProblemHasAddress $masked) { continue }
            $fp = Get-ProblemFingerprint $masked -Exact:($kinds[$t] -eq 'census')
            if ($events.Contains($fp)) { $events[$fp].Count += $lines[$t] }
            else { $events[$fp] = @{ Line = $masked.Substring(0, [Math]::Min($(if ($masked.Contains('CRASH:')) { 2000 } elseif ($kinds[$t] -eq 'census') { $script:ProblemCensusCut } else { Get-ProblemLineCut $masked }), $masked.Length)); Count = $lines[$t]; Kind = $(if ($kinds.ContainsKey($t)) { $kinds[$t] } else { 'problem' }) } }
        }
        $crashCount = [ordered]@{}
        foreach ($t in $crash) {
            $masked = Protect-ProblemNames (Protect-LogText $t $Mask $UserName $PcName) $Names
            if (-not (Test-ProblemHasAddress $masked)) { $crashCount[$masked] = 1 + [int]$crashCount[$masked] }
        }
        if ($crashCount.Count) {
            foreach ($g in (Get-ProblemCrashGroups @($crashCount.Keys))) {
                foreach ($masked in $g.Lines) {
                    $fp = $g.Key + '-' + (Get-ProblemFingerprint $masked)
                    if ($events.Contains($fp)) { $events[$fp].Count += $crashCount[$masked] }
                    else { $events[$fp] = @{ Line = $masked.Substring(0, [Math]::Min(2000, $masked.Length)); Count = $crashCount[$masked]; Kind = 'problem'; Crash = $g.Key } }
                }
            }
        }
        $tail = @(foreach ($t in @($crashTail | Where-Object { $_ })) {
            $masked = Protect-ProblemNames (Protect-LogText $t.Trim() $Mask $UserName $PcName) $Names
            if (Test-ProblemHasAddress $masked) { '(a line with an address was left out)' }
            else { $masked.Substring(0, [Math]::Min((Get-ProblemLineCut $masked), $masked.Length)) }
        })
        @{ Key = $key; Events = $events; Module = $module; CrashTail = $tail }
    } finally { $stream.Dispose() }
}

# The new problems of the logs not read before, as a zip in $OutDir (coop-report-<date>.zip; the newest
# $ProblemZipsKept are kept), or $null when there is none. A log that cannot be read is skipped (and tried again next
# time); the others are still read. The state's runs and sent are brought up to date (the caller writes it).
# $Names: the players' names met (filled; problem-send.ps1 masks the crash records with them). $CrashTails: filled with the
# crashed runs' lines under their heading, also when no report is made (problem-send.ps1 then sends them with the record).
# fix-pack-make-crash-0144: the failed puppet pack make's own last lines (puppet-pack.ps1 Save-SquadalaPackFailTail,
# <kit>\logs\pack-make-failed.txt), masked, under their heading when a reported line is the game's 'no puppet pack' one
# (its why line holds 240 characters at most; a crash leaves the step it was on only here). Not counted. @() when none.
$script:ProblemPackTailHeading = "The puppet pack make's last lines (it failed; not counted):"
function Get-ProblemPackTail([string]$File, [string[]]$Shown, [hashtable]$Mask, [string]$UserName, [string]$PcName) {
    if (-not $File -or -not (@($Shown) -match 'coop: look: no puppet pack')) { return @() }
    try { $l = @(Get-Content -LiteralPath $File -TotalCount 60 -ErrorAction Stop) } catch { return @() }
    $out = @('', $script:ProblemPackTailHeading)
    foreach ($x in $l) {
        if (-not "$x".Trim()) { continue }
        $m = Protect-LogText "$x" $Mask $UserName $PcName
        $out += $(if ($m.Length -gt 300) { $m.Substring(0, 300) + '...' } else { $m })
    }
    return $out
}

# The newest lines of logs\update-starts.txt (play.ps1 / start.sh: one 'update: checked|skipped|failed: <why>' line per
# start, with its UTC time and the kit's release), at most $Max, each cut to 240 characters; none when there is no file.
function Get-ProblemUpdateLines([string]$LogsDir, [int]$Max = 3) {
    $file = Join-Path $LogsDir 'update-starts.txt'
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { return @() }
    try { $all = @([System.IO.File]::ReadAllLines($file) | Where-Object { $_.Trim() }) } catch { return @() }
    return @($all | Select-Object -Last $Max | ForEach-Object { $t = $_.Trim(); if ($t.Length -gt 240) { $t.Substring(0, 240) } else { $t } })
}

function New-ProblemReport([string[]]$Logs, [hashtable]$State, [string]$OutDir, [string]$Version = '',
                           [string]$UserName = $env:USERNAME, [string]$PcName = $env:COMPUTERNAME,
                           [System.Collections.Generic.HashSet[string]]$Names = $null, $Installed = $null,
                           [System.Collections.Generic.List[string]]$CrashTails = $null, [switch]$HasCrash,
                           [string]$PackTailFile = '') {
    if ($null -eq $Names) { $Names = New-Object 'System.Collections.Generic.HashSet[string]' }
    $mask = New-MaskState
    $new = [ordered]@{}
    $read = @()
    $mods = @()   # the module of each session read, in step with $read
    $older = @()
    $crashed = @()   # the crashed runs' tails, oldest first
    foreach ($log in $Logs) {
        if (-not (Test-Path -LiteralPath $log)) { continue }
        # (filter-10: a session last written before the kit was installed is an earlier kit's game: not read for problems,
        # its key known from now on, counted in the header)
        if ($null -ne $Installed) {
            $okey = $null
            try {
                if ((Get-Item -LiteralPath $log -ErrorAction Stop).LastWriteTimeUtc -lt $Installed) {
                    $os = Open-ProblemLog $log
                    try { $okey = Get-ProblemRunKey $os } finally { $os.Dispose() }
                }
            } catch { $okey = $null }
            if ($okey) {
                if ((@($State.runs) + $read + $older) -notcontains $okey) { $older += $okey }
                continue
            }
        }
        try { $run = Read-ProblemRun $log $mask $UserName $PcName (@($State.runs) + $read) $Names }
        catch { continue }
        if ($null -eq $run.Events) { continue }
        $read += $run.Key
        $mods += $run.Module
        if (@($run.CrashTail).Count) { $crashed += @{ Session = $read.Count; Lines = @($run.CrashTail) } }
        foreach ($fp in $run.Events.Keys) {
            # (fix-crash-line-never-deduped-0152: a crash is known by where it stopped, not by its lines' prints. One
            # reported before makes no report, but its lines go with a report made for something else, as context does)
            if ($run.Events[$fp].Crash -and $State.sent.Contains($run.Events[$fp].Crash)) { $run.Events[$fp].Kind = 'context' }
            # (filter-21: context is never marked sent, so a print left in sent from when its line was a problem does not
            # hide it)
            if ($State.sent.Contains($fp) -and $run.Events[$fp].Kind -ne 'context') { continue }
            if ($new.Contains($fp)) { $new[$fp].Count += $run.Events[$fp].Count }
            else { $new[$fp] = $run.Events[$fp] }
        }
    }
    $State.runs = @($State.runs) + $older + $read
    $tails = @()
    if ($crashed.Count) {
        $tails += $script:ProblemCrashTailHeading
        foreach ($c in @($crashed | Select-Object -Last $script:ProblemCrashTailRuns)) {
            $tails += "Session $($c.Session):"
            $tails += @($c.Lines | ForEach-Object { "  $_" })
        }
        if ($null -ne $CrashTails) { $CrashTails.AddRange([string[]]$tails) }
    }
    # (filter-13: a pair line counts only beside its abandon line; context never counts and is never marked sent)
    $pairsOk = @($new.Values | Where-Object { $_.Kind -eq 'problem' -and $_.Line.Contains($script:ProblemPairNeeds) }).Count -gt 0
    $shown = [ordered]@{}
    foreach ($fp in $new.Keys) { if ($new[$fp].Kind -ne 'pair' -or $pairsOk) { $shown[$fp] = $new[$fp] } }
    $counted = @($shown.Keys | Where-Object { $shown[$_].Kind -ne 'context' -and $shown[$_].Kind -ne 'census' -and $shown[$_].Kind -ne 'way' })
    # (filter-21: a new crash record is a real problem too, so the context lines go with it)
    if ($counted.Count -eq 0 -and (-not $HasCrash -or $shown.Count -eq 0)) { return $null }
    $new = $shown
    if (-not (Test-Path -LiteralPath $OutDir)) { New-Item -ItemType Directory -Path $OutDir -Force | Out-Null }
    $stage = Join-Path ([System.IO.Path]::GetTempPath()) ("coop-report-" + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $stage -Force | Out-Null
    try {
        $seen = @($new.Values | Where-Object { $_.Line.Contains('coop: seen: ') }).Count
        $head = "Squadala! problem report: $($counted.Count) new problem(s) from $($read.Count) session(s)"
        if ($seen) { $head += ", $seen seen kind(s)" }
        $lines = @($head,
            "Kit at send: $(Protect-LogText $Version $mask $UserName $PcName)",
            'Addresses, names, codes and passwords are masked (as collect-logs masks them). Send with /bugreport.', '')
        # (rca-old-version-installs-0152: the update step of the newest starts, play.ps1 Write-KitUpdateLine, so a report
        # from an old kit says why it was not updated)
        $upd = @(Get-ProblemUpdateLines $OutDir)
        foreach ($u in $upd) { $lines += "Update at start: $(Protect-LogText $u $mask $UserName $PcName)" }
        if ($upd.Count) { $lines += '' }
        if ($older.Count) { $lines += "$($older.Count) older session(s) of an earlier kit not sent."; $lines += '' }
        # (the module that made each session: the kit's own version above is only the one at send time)
        for ($i = 0; $i -lt [Math]::Min($mods.Count, $script:ProblemSessionsListed); $i++) {
            $lines += $(if ($mods[$i]) { "Session $($i + 1): module $($mods[$i])" } else { "Session $($i + 1): module version not in the log" })
        }
        if ($mods.Count -gt $script:ProblemSessionsListed) { $lines += "... and $($mods.Count - $script:ProblemSessionsListed) more session(s)" }
        if ($mods.Count) { $lines += '' }
        # (filter-21: most first, ties in the order met, as the Linux kit; the seen tally last and not as 'Nx' lines,
        # which the bot counts as problem lines)
        $i = 0
        $rows = @($new.Values | Where-Object { $_.Kind -ne 'census' -and $_.Kind -ne 'way' } | ForEach-Object { @{ E = $_; I = $i++ } } | Sort-Object { -$_.E.Count }, { $_.I } | ForEach-Object { $_.E })
        foreach ($e in $rows) { if (-not $e.Line.Contains('coop: seen: ')) { $lines += ('{0}x {1}' -f $e.Count, $e.Line) } }
        foreach ($e in $rows) { if ($e.Line.Contains('coop: seen: ')) { $lines += ('seen {0}x {1}' -f $e.Count, $e.Line) } }
        # (design-room-direct-way-0144: not as 'Nx' lines, which the bot counts as problem lines)
        $ways = @($new.Values | Where-Object { $_.Kind -eq 'way' } | ForEach-Object { 'way {0}x {1}' -f $_.Count, $_.Line })
        if ($ways.Count) { $lines += ''; $lines += 'Ways to the host (how room guests reached the host; not problems):'; $lines += $ways }
        $census = @($new.Values | Where-Object { $_.Kind -eq 'census' } | ForEach-Object { $_.Line })
        if ($census.Count) { $lines += ''; $lines += 'Flags no list has (the flag census; not problems):'; $lines += $census }
        if ($tails.Count) { $lines += ''; $lines += $tails }
        $lines += @(Get-ProblemPackTail $PackTailFile @($rows | ForEach-Object { $_.Line }) $mask $UserName $PcName)
        [System.IO.File]::WriteAllText((Join-Path $stage 'problem-report.txt'), ($lines -join "`r`n") + "`r`n",
            (New-Object System.Text.UTF8Encoding $false))
        $zip = Join-Path $OutDir ('coop-report-' + (Get-Date -Format 'yyyyMMdd-HHmmss') + '.zip')
        Write-LogZip $stage $zip
    } finally {
        Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
    }
    Get-ChildItem -LiteralPath $OutDir -Filter 'coop-report-*.zip' -File -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending | Select-Object -Skip $script:ProblemZipsKept |
        Remove-Item -Force -ErrorAction SilentlyContinue
    foreach ($fp in $counted) { $State.sent[$(if ($new[$fp].Crash) { $new[$fp].Crash } else { $fp })] = (Get-Date -Format 'yyyy-MM-dd') }
    @{ Zip = $zip; Count = $counted.Count }
}

# When this kit was installed (UTC), or $null when unknown: the later of VERSION.txt's last write and the newest
# previous\<version>\ folder's. An updater before 0.14.3 leaves VERSION.txt with the release's pack time, hours before the
# update, but every updater stamps the kept old version's folder with the update's own time (Complete-KitPrevious), so the
# first update to this report is judged right too. problem-send.ps1 judges its crash
# records by it too (Test-ProblemCrashCurrent), New-ProblemReport its session logs.
function Get-ProblemInstalled([string]$Kit) {
    try { $at = (Get-Item -LiteralPath (Join-Path $Kit 'VERSION.txt') -ErrorAction Stop).LastWriteTimeUtc } catch { return $null }
    foreach ($d in @(Get-ChildItem -LiteralPath (Join-Path $Kit 'previous') -Directory -Force -ErrorAction SilentlyContinue)) {
        if ($d.Name -notlike '*.part' -and $d.LastWriteTimeUtc -gt $at) { $at = $d.LastWriteTimeUtc }
    }
    $at
}

# The game's finished sessions' logs, where collect-logs looks (Get-KitLogGameExes, Get-KitHookshotLogDirs; on v4 each
# profile's run logs, Get-KitV4LogFiles: the game folder's log is rotated by every game started in it, the run log is
# one game's whole output): the running session's own log is left for next time (it is still being written).
# -All (fix-devlost-no-log-context-0152: only to look for a crashed run by its run_id, Get-ProblemCrashedRun): also the
# running game's log (a second game still open, or the crashed game started again) and Longshot 4's own rotated logs of the
# game folder (a game not started by the kit has no run log). $Running: tests.
function Get-ProblemLogs([string]$Kit, [switch]$All, $Running = $null) {
    $files = @()
    foreach ($exe in @(Get-KitLogGameExes $Kit)) {
        foreach ($dir in @(Get-KitHookshotLogDirs $exe)) {
            $files += @(Get-KitHookshotLogFiles $dir | ForEach-Object { $_.File })
        }
    }
    $files += @(Get-KitCopiedGameLogs (Join-Path $Kit 'logs'))
    $v4 = Get-KitV4Install
    if ($v4) { $files += @(Get-KitV4Layouts $v4 | ForEach-Object { Get-KitV4LogFiles $_ } | Where-Object { $All -or $_.Sub -eq 'run' } | ForEach-Object { $_.File }) }
    if ($null -eq $Running) { $Running = @(Get-Process longshot, hookshot, longshot-game -ErrorAction SilentlyContinue).Count -gt 0 }
    if ($All) { $Running = $false }
    @($files | Where-Object { -not ($Running -and $_.Name -match '^((longshot|hookshot)_log\.txt|squadala-run\.log)$') } |
        Sort-Object LastWriteTime | ForEach-Object { $_.FullName } | Select-Object -Unique)
}

if ($MyInvocation.InvocationName -eq '.') { return }   # (dot-sourced: the functions only)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'log-mask.ps1')
. (Join-Path $PSScriptRoot 'kit-paths.ps1')
$kit = if ($env:OOT_COOP_KIT) { $env:OOT_COOP_KIT } else { Split-Path -Parent $PSScriptRoot }
$stateFile = Get-ProblemStateFile $kit
if ($Turn -in 'send', 'nosend') { & (Join-Path $PSScriptRoot 'problem-send.ps1') $Turn; return }
if ($Turn -eq 'note') { if ($Value) { & (Join-Path $PSScriptRoot 'problem-send.ps1') note $Value } else { & (Join-Path $PSScriptRoot 'problem-send.ps1') note }; return }
# (the lock problem-send.ps1 makes its reports under: a game's end may be making one now)
$lock = New-Object System.Threading.Mutex($false, 'Local\SquadalaProblem-reports')
try { [void]$lock.WaitOne(30000) } catch [System.Threading.AbandonedMutexException] { }
$state = Read-ProblemState $stateFile
if ($Turn) {
    $state.choice = $Turn
    Write-ProblemState $stateFile $state
    if ($Turn -eq 'on') { Write-Host 'Problem reports are on: each start makes one when your games had a new problem.' }
    else { Write-Host 'Problem reports are off. scripts\problem-report.cmd still makes one when you ask.' }
    try { $lock.ReleaseMutex() } catch { }
    if ($Turn -eq 'off') { & (Join-Path $PSScriptRoot 'problem-send.ps1') off }
    return
}
if (-not $state.choice) {
    $interactive = [Environment]::UserInteractive -and -not [Console]::IsInputRedirected
    if (-not $interactive) { return }
    Write-Host ''
    Write-Host 'Problem reports: after your games, the kit can put the co-op problems it finds in your logs into a small zip'
    Write-Host 'for you to send with /bugreport in the Squadala! Discord. Addresses, names and codes are masked; nothing is'
    Write-Host 'sent by itself. Change it later with scripts\problem-report.cmd on (or off).'
    $answer = Read-Host 'Make problem reports? [y/N]'
    $state.choice = if ($answer -and $answer.Trim() -match '^(?i)(y|yes)$') { 'on' } else { 'off' }
    Write-ProblemState $stateFile $state
}
if ($AtStart -and $state.choice -ne 'on') { return }
$version = ''
try { $version = (Get-Content -LiteralPath (Join-Path $kit 'VERSION.txt') -TotalCount 1 -ErrorAction Stop) } catch { }
try {
    $report = New-ProblemReport @(Get-ProblemLogs $kit) $state (Join-Path $kit 'logs') $version $env:USERNAME $env:COMPUTERNAME $null (Get-ProblemInstalled $kit) -PackTailFile (Join-Path $kit 'logs\pack-make-failed.txt')
    Write-ProblemState $stateFile $state
} finally { try { $lock.ReleaseMutex() } catch { } }
if ($report) {
    Write-Host "Problem report: $($report.Count) new problem(s) in $($report.Zip)"
    Write-Host 'Send it with /bugreport in the Squadala! Discord (addresses, names and codes are masked in it).'
} elseif ($Now) {
    Write-Host 'Problem report: no new problem in your game logs since the last report.'
}
