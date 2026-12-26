# Tests for the kit's problem reports (tools/release/kit/scripts/problem-report.ps1): which lines are problems, the
# masking (collect-logs' Protect-LogText) and the last gate for addresses, one fingerprint per problem, a problem in one
# report only (across sessions too), the zip's contents, and the answer kept. Made-up log lines only (no game output).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\problem_report_test.ps1
# Exits 1 when a check fails.
$ErrorActionPreference = 'Stop'
$scripts = Join-Path (Split-Path -Parent $PSScriptRoot) 'kit\scripts'
. (Join-Path $scripts 'log-mask.ps1')
. (Join-Path $scripts 'problem-report.ps1')

$failed = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}

$tmp = Join-Path ([System.IO.Path]::GetTempPath()) ("problem-report-test-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $tmp -Force | Out-Null
function New-Log([string]$Name, [string]$RunId, [string[]]$Lines) {
    $path = Join-Path $tmp $Name
    $text = (@("[hos host] run_id: $RunId") + $Lines) -join "`r`n"
    [System.IO.File]::WriteAllText($path, $text, (New-Object System.Text.UTF8Encoding $false))
    $path
}
$problems = @(
    '[hos sead::MainThread] coop: on, server 192.168.1.20:27510, name ''Saria'', join password set',
    '[hos sead::MainThread] coop: pose: Player_Child 309 bones, 0 moving; 0 sent/s, 0 received/s, 0 refused/s',
    '[hos Presentation Thread] coop: boss: could not move into the boss room of InsideTheDekuTree after 5 tries; giving up',
    '[hos Presentation Thread] coop: boss: could not move into the boss room of InsideTheDekuTree after 5 tries; giving up',
    '[hos host] coop: host: player 2 left: Mido (timed out: nothing heard for 10003 ms from 203.0.113.9:27510)',
    '[hos host] warning: coop: save: could not write C:\Users\Testuser\Games\coop\user\save\slot_01',
    '[hos host] coop: guard: a fault in co-op at 0x80021234 was caught (peer fe80::1c2b:3a4d:5e6f:7a8b%12)',
    '[hos host] coop: invite: could not copy: invite code: ABCDE-FGHJK-LMNPQ-RSTUV',
    '[hos host] coop: player 3 ''Ruto'' joined',
    '[hos host] coop: boss: could not hand Gohma to Saria or Ruto'
)

# A name in a problem line before the player's join line, and a name from another session read at the same time
$early = New-Log 'longshot_log.early.txt' '99999999999999999999999999999999' @('[hos host] coop: net: Nabooru timed out', '[hos host] coop: host: player 2 joined: Nabooru')
$earlyRun = Read-ProblemRun $early (New-MaskState) 'Testuser' 'TESTPC-01'
$earlyText = ($earlyRun.Events.Values | ForEach-Object { $_.Line }) -join "`n"
Check ($earlyText -match '<name> timed out' -and $earlyText -notmatch 'Nabooru') 'a name before its join line is masked too'
$shared = New-Object 'System.Collections.Generic.HashSet[string]'
$sa = New-Log 'longshot_log.sa.txt' '88888888888888888888888888888888' @('[hos host] coop: host: player 2 joined: Impa')
$sb = New-Log 'longshot_log.sb.txt' '77777777777777777777777777777777' @('[hos host] coop: link: lost Impa')
[void](Read-ProblemRun $sa (New-MaskState) 'Testuser' 'TESTPC-01' @() $shared)
$sbText = ((Read-ProblemRun $sb (New-MaskState) 'Testuser' 'TESTPC-01' @() $shared).Events.Values | ForEach-Object { $_.Line }) -join "`n"
Check ($shared.Contains('Impa') -and $sbText -match 'lost <name>' -and $sbText -notmatch 'Impa') 'names met in one session mask the next one read'
Remove-Item -LiteralPath $early, $sa, $sb -Force

# Which lines are problems
Check (Test-ProblemLine $problems[2]) 'a failure is a problem'
Check (-not (Test-ProblemLine $problems[1])) 'a routine counter (refused/s) is not a problem'
Check (-not (Test-ProblemLine '[hos host] coop: host: player 2 joined: Mido')) 'a join is not a problem'
# (row 1113, patches-v4 0057) the exe's row 502 guard line is a problem, and its H1/H2 verdict survives the 300-char cut
$guard = '[hos GraphicsWorker] nvn: nvnCommandBufferEndRecording with no command buffer (lr 0x8007bc58, 0 more since the last line): answered 0x1c0000a1b2c3d4, row 502 guard; coop: draw slots: H1: the table ran out (taken 9 of 8 a frame set, total 40, most 9, frame set 1 of 2, slot index 0)'
Check (Test-ProblemLine $guard) 'the row 502 guard line is a problem'
# fix-life-step-give-refused-0144: the Life step table's refusal (counted, with why) and its scene total
foreach ($l in @('[hos Presentation Thread] warning: coop: objects: the game''s Life step table refused a change for 0x1053035c70 ''Enemy_DungeonBoss_Gohma_Egg'' (its table is full; 256 of 256 slots live, refusal 1 in this scene): an enemy''s is lost, anything else''s life written',
    '[hos Presentation Thread] warning: coop: objects: the game''s Life step table refused 40 changes in all (the scene ended)')) { Check (Test-ProblemLine $l) "a Life step refusal is a problem: $l" }
Check ($guard.Substring(0, [Math]::Min(300, $guard.Length)) -match 'draw slots: H1: the table ran out') 'the row 502 verdict is inside the cut'
# (row 1149, patches-v4 0059) the exe's row 1149 guard and the native NVN layer's trouble lines are problems; its statistics are not
Check (Test-ProblemLine '[hos ModuleSystemWorker5] nvn: nvnCommandBufferEndRecording on another job''s command buffer 0x1006c6ad88 (lr 0x8008678c, 0 more since the last line): run on its own 0x1006c6b010, row 1149 guard; coop: draw slots: H2: the frame set moved (taken 3 of 8 a frame set, total 40, most 5, frame set 1 of 2, slot index 11)') 'a 0059 nvn line is a problem'
Check (Test-ProblemLine '[hos ModuleSystemWorker5] nvn: nvnCommandBufferFinalize with a finalized command buffer 0x1006c6ad88 (lr 0x80001234, 0 more since the last line): answered 0, row 1149 guard') 'a 0059 nvn line is a problem'
# (row 2367, patches-v4 0100) the row 2367 guard's two lines
Check (Test-ProblemLine '[hos ModuleSystemWorker2] nvn: a draw job''s slot 0x10334641e0 holds 0x1006c6ac00 at the job''s end, not its context 0x1006235c00 (lr 0x800867fc, 0 more since the last line): left as it is, row 2367 guard; coop: draw slots: H1: the table ran out (taken 202 of 200 a frame set, total 400, most 168, frame set 1 of 2, slot index 0)') 'a 0100 slot line is a problem'
Check (Test-ProblemLine '[hos ModuleSystemWorker2] nvn: a draw job''s slot 0x10334641e0 named no job at its start (lr 0x8008533c, 0 more since the last line): named its own 0x1006235c00 again, row 2367 guard') 'a 0100 slot line is a problem'
Check (Test-ProblemLine '[hos ModuleSystemWorker5] nvn: pool class 16 link 0x800000002 is not a block: a block written after its free (row 1149); that list dropped, its blocks from the heap') 'a 0059 nvn line is a problem'
Check (Test-ProblemLine '[hos ModuleSystemWorker5] nvn: BeginRecording while recording') 'a 0059 nvn line is a problem'
Check (Test-ProblemLine '[hos ModuleSystemWorker5] nvn: command buffer 0x1006c6ad88 names slot 12, which is not its own: a new one') 'a 0059 nvn line is a problem'
Check (-not (Test-ProblemLine '[hos host] nvn: native NVN layer: 512 procs')) 'an nvn statistics line is not a problem'
$lockLog = New-Log 'lock_log.txt' '33333333333333333333333333333333' @(
    "[hos sead::MainThread] warning: coop: multiplayer tab: the menu's lock held 90 ms",
    "[hos sead::MainThread] warning: coop: multiplayer tab: the menu's lock waited 200 ms",
    "[hos sead::MainThread] warning: coop: multiplayer tab: the menu's lock held 680 ms",
    "[hos sead::MainThread] warning: coop: multiplayer tab: the menu's lock waited 160 ms")
$lockEv = @((Read-ProblemRun $lockLog (New-MaskState) 'Testuser' 'TESTPC-01').Events.Values)
Check ($lockEv.Count -eq 1 -and $lockEv[0].Line -match 'held 680 ms') 'the menu lock lines: one line, the largest, from 500 ms'
$lockLog2 = New-Log 'lock_log2.txt' '44444444444444444444444444444444' @("[hos sead::MainThread] warning: coop: multiplayer tab: the menu's lock held 499 ms")
Check (@((Read-ProblemRun $lockLog2 (New-MaskState) 'Testuser' 'TESTPC-01').Events.Values).Count -eq 0) 'a lock under 500 ms is no problem'
# 0.14.1: routine notes that only contain problem words are not problems; real ones stay
foreach ($l in @(
    '[hos host] coop: flags: traffic: 415 not sent, 3 failures',
    '[hos host] coop: host: stopping; relayed 12 not sent',
    '[hos host] coop: host: flags relayed 4, refused 0',
    '[hos host] coop: event run: Mido''s non-member pauses refused 3',
    '[hos host] coop: event run: the first non-member pause refused',
    '[hos host] coop: bosses: boss shots: 4 refused',
    '[hos host] coop: bosses: shots: 9 refused',
    '[hos host] coop: objects: copies: 7 own plays refused',
    '[hos host] coop: pvp native: 2 refused',
    '[hos host] coop: pvp stun: ended, not taken',
    '[hos host] coop: pvp stun: our Link plays ''Damage_Stun'' 0.5 s in (rule 3 not taken yet)',
    '[hos host] coop: drops: Rupee unloaded here, not taken',
    '[hos host] coop: refused: server refused: server full',
    '[hos host] coop: refused: server the host ended the session',
    '[hos host] coop: actors: ''Octorok'' not made: a copy enemy''s own shot',
    '[hos host] coop: save: our game''s gate took the autosave ask after 0 refusals',
    '[hos sead::MainThread] coop: save: our game''s gate took the autosave ask (an earlier ask was still marked) after 0 refusals: it saves at its own next step',
    '[hos host] coop: stuck load: it ended after all',
    '[hos host] coop: title: a load never ended last time',
    '[hos host] coop: puppet: P2 real Player''s poses, last 60 frames: 60 seen, 0 refused',
    '[hos host] coop: host: refused a connection, reason 11',
    '[hos host] warning: coop: flags: a load window open for 12 s (title menu up: yes)',
    '[hos host] CRASH:   x0 0000000000000001 x1 0000000000000002',
    '[hos host] coop: host: UPnP: could not remove the forward of UDP port 7777: the router drops it by itself within 60 minutes',
    '[hos Presentation Thread] coop: world: b47325837019c730 Obj_LiftRock_A_01: the mover''s break came: ours not sent',
    '[hos host] coop: teleport: B asked to come here: refused, reason 1',
    '[hos host] coop: teleport: B asked to come here: refused, reason 2',
    '[hos host] coop: teleport: B asked to come here: refused, reason 3',
    '[hos host] coop: teleport: B asked to come here: refused (off)',
    '[hos host] coop: host: UPnP: the router refused to forward UDP port 27510 (HTTP 500, UPnP error 403)',
    '[hos host] coop: multiplayer tab: local co-op: launcher: 2 started, 0 ran already, 0 did not start; restart asked [], restarted [], lost [], not refit []',
    '[hos host] coop: lift: P2''s copy is left to our Link''s lift (carrying Pot), not asked: asked already in this lift (refused or ended)',
    '[hos host] coop: drops: P2 Rupee lost, actor deleted',
    '[hos host] coop: puppet: P2: create refused 10 times; trying again every 5 s',
    '[hos host] coop: hearts: save check: MaxLife 12 expected 14 (a b) -> refused: a randomizer seed is served (its placements may hold other items)',
    '[hos host] coop: hearts: save check: MaxLife 12 expected 14 (a b) -> refused: a mod''s saved values list is served',
    '[hos host] coop: multiplayer tab: host: a pasted answer code was not taken: No answer code found in what you copied',
    '[hos host] coop: puppet: P2 lift: our Link''s lift would take it, but its game is known to refuse (carrying Pot): not left to the game, placed again (no rise, no ask)',
    '[hos host] coop: puppet: P2''s real Player is taken out from under our thrown Link (it stood 1.13 m under it, 0.15 m flat): parked until the throw is over, its donor stands in (the game''s throw is one speed, lost at once by a Link that stands on something)',
    '[hos host] coop: drops: P1#0x2ade188 Obj_Rupee_Green lost to P2#0xf6b875a, actor kept',
    '[hos host] coop: puppet: P66: Ocarina module 0x108a9ef5a8, user +0x40 0x108a9ef908 '''' accessor 0x0 flags 0x2 fails the user check, back link 0x108a9ef658, its +0x8 0x108a9ef6a8 ''Ocarina'' accessor 0x108a65f908 passes the user check',
    '[hos host] coop: puppet: P66 shield ''Weapon_Shield_Deku_Look1_A'': its slot holds nothing (the game''s equip from our save, after ours on a new actor): worn again (gear-refused-0130)',
    '[hos host] coop: world: efdc0a94a9a0cc67 sign word c+0x268+0x98 not written: holds 42fec1154304d300 here (a pointer or two floats), 42dd6b2ec225545d not written over it',
    '[hos host] CRASH: [x1+00000] 00 11 22 33',
    '[hos host] coop: host: boss fight: a boss in InsideTheDekuTree: owner changes 1 (turn 0, stun 0, finder 0, unready 0, other 1); stuns asked 0 given 0, refused: cooldown 0, owner hit 0, ask pending 0, stunner unfit 0, finish 0 (its end)',
    '[hos host] coop: host: boss fight: Enemy_MiddleBoss_FlareDancer in FireTemple: owner changes 1 (turn 0, stun 0, finder 0, unready 0, other 1); stuns asked 0 given 0, refused: cooldown 2, owner hit 0, ask pending 0, stunner unfit 0, finish 0 (its end)',
    '[hos host] coop: host: refused a connection, reason 9: the host left before answering')) { Check (-not (Test-ProblemLine $l)) "routine: $l" }
foreach ($l in @(
    '[hos host] coop: host: refused a connection, reason 9: the host did not like it',
    '[hos host] coop: host: refused a connection, reason 4: name taken',
    '[hos host] coop: puppet: P2 real Player''s poses, last 60 frames: 60 seen, 5 refused',
    '[hos host] warning: coop: flags: a load window open for 12 s (title menu up: no)',
    '[hos host] warning: coop: flags: a load window open for 12 s',
    '[hos host] CRASH: exception 0xc0000005 (read 0x8) at longshot.exe+0x1a2b3c',
    '[hos host] CRASH: guest backtrace 0x1 0x2',
    '[hos host] CRASH: host backtrace longshot.exe+0x10',
    '[hos host] coop: stuck load: the load has run 30 s',
    '[hos host] coop: net: lost the link, no packets from the server for 10 s',
    '[hos host] coop: lift: Pot has no Liftable, refused',
    '[hos host] warning: coop: save: our game did not save within 30 s of the ask',
    '[hos host] coop: owner: the owner''s move for Pot was not taken',
    '[hos host] coop: world: b47325837019c730 Obj_LiftRock_A_01: sign word 3 not written',
    '[hos host] coop: teleport: B asked to come here: refused, reason 4',
    '[hos host] coop: teleport: B asked to come here: refused, reason 11',
    '[hos host] coop: multiplayer tab: the invite code is on the clipboard (it could not be)',
    '[hos host] coop: multiplayer tab: local co-op: launcher: 1 started, 0 ran already, 1 did not start; restart asked [], restarted [], lost [], not refit []',
    '[hos host] coop: multiplayer tab: local co-op: launcher: 2 started, 0 ran already, 0 did not start; restart asked [], restarted [], lost [2], not refit []',
    '[hos host] coop: multiplayer tab: local co-op: launcher: 2 started, 0 ran already, 0 did not start; restart asked [], restarted [], lost [], not refit []: the launcher failed',
    '[hos host] coop: puppet: P2: create refused (most often the game does not know Octorok: no row); trying again each second',
    '[hos host] coop: hearts: save check: MaxLife 12 expected 14 (a b) -> refused: no one-time list with heart lines',
    '[hos host] coop: multiplayer tab: host: a pasted answer code was not taken: it could not be used',
    '[hos host] coop: puppet: P66: the Ocarina sound user is lost',
    '[hos host] coop: world: efdc0a94a9a0cc67 sign word c+0x268+0x98 not written: the component moved',
    '[hos host] coop: pvp native: the client refused to send message type 542',
    '[hos host] coop: bosses: En_Goma: the owner''s move (verb 4) was asked again 3 times, not taken',
    '[hos host] coop: pvp native: the client refused to send message type 12 (1 so far)')) { Check (Test-ProblemLine $l) "still a problem: $l" }
# 0.14.1 filter-6: the frame-time lines end with a part name that can hold a problem word
foreach ($l in @('[hos sead::MainThread] coop: frame: 1 of 290 calls of our frame work took over 25 ms in 5.0 s (the slowest 28.6 ms, site 1, part pick-guard-and-stuck-load 23.4 ms)', '[hos sead::MainThread] coop: boss kill frame: 40.1 ms ours=28.6 ms top=pick-guard-and-stuck-load 23.4 ms')) { Check (-not (Test-ProblemLine $l)) "routine: $l" }
Check (Test-ProblemLine '[hos host] coop: stuck load: a scene load Kokiri Forest has run 120 s and not ended') 'the stuck load warning stays a problem'
Check (Test-ProblemLine '[hos host] coop: net: lost the link, no packets from the server for 10 s') 'a problem line beside a frame line stays'
Check (-not (Test-ProblemLine '[hos host] coop: scene: Lost Woods, entrance 3')) 'a scene named Lost Woods is not a problem'
Check (-not (Test-ProblemLine '[hos sead::MainThread] coop: mods: 03-Lost Woods Ensemble Carry-over (03-lost-woods-ensemble-carry-over 0): off, game files')) 'filter-38: a mod named Lost in the start list line is routine'
Check (-not (Test-ProblemLine '[hos host] coop: mods: stuck fix (stuck-fix 1.2): on, code')) 'filter-38: Stuck Fix plain is routine'
Check (-not (Test-ProblemLine '[hos host] coop: mods: lost mod: "wrong" changes at the next start.')) 'filter-38: changes at the next start line is routine'
Check (Test-ProblemLine '[hos sead::MainThread] coop: mods: 03-Lost Woods Ensemble Carry-over (03-lost-woods-ensemble-carry-over 0): off, game files; its mod.json is not valid') 'filter-38: the list line with a problem tail stays a problem'
Check (Test-ProblemLine '[hos host] coop: mods: lost mod: Its code crashed or hung the game at the last start, so it was not loaded this time.') 'filter-38: the crash-skip line stays a problem'
# filter-39 (0144): v0.15.0 diagnostic lines are routine; non-zero refused counts stay problems
Check (-not (Test-ProblemLine '[hos ModuleSystemWorker2] coop: puppet: P66 lift probe (changed): held CoopPuppet_Adult_Red_Pvp (a Link copy): body tilt 1 deg, upright; its AS slot 0 ''Wait'', its player''s command ''Wait''; its player''s AS variables 0 (not written on a Link copy)')) 'filter-39: routine line 1'
Check (-not (Test-ProblemLine '[hos ModuleSystemWorker2] coop: puppet: P66 lift probe: held CoopPuppet_Adult_Red_Pvp (a Link copy): body tilt 0 deg, upright; its AS slot 0 ''Wait'', its player''s command ''Wait''; its player''s AS variables 0 (not written on a Link copy)')) 'filter-39: routine line 2'
Check (-not (Test-ProblemLine '[hos ModuleSystemWorker2] coop: puppet: P66 lift probe: held X (a Character Select character''s copy): body tilt 0 deg, upright (not written on this copy while carried: round 2)')) 'filter-39: routine line 3'
Check (-not (Test-ProblemLine '[hos host] coop: puppet: P66 lift probe: CoopPuppet_Adult_Red_Pvp no longer held')) 'filter-39: routine line 4'
Check (-not (Test-ProblemLine '[hos ModuleSystemWorker2] coop: copy ctx: 60 s: actor updates 500; notes copy 0 seat 0 named 1; writes in a note copy 0 seat 0 named 0; refused copy 0 seat 0; new keys 0 (total 0); leaks 0, stale 0, full 0, deep 0; open now 0')) 'filter-39: routine line 5'
Check (-not (Test-ProblemLine '[hos ModuleSystemWorker2] coop: live use: copy shot guard on (a copy''s shoot node is refused, patches-v4 0082); aim off (LICHII_COOP_LIVE_AIM; N-U4 not proven): bow, slingshot and hookshot stay on their donor; aim camera watch off')) 'filter-39: routine line 6'
Check (-not (Test-ProblemLine '[hos ModuleSystemWorker2] coop: copy ctx: refuse on (LICHII_COOP_COPY_CTX_REFUSE=0 turns it off): a copy''s save writes, a seat''s PlayerStatus members')) 'filter-39: routine line 7'
Check (-not (Test-ProblemLine '[hos ModuleSystemWorker2] coop: copy ctx guess: a copy needs none of its save writes (allow list empty, N5); confirmed by "copy ctx: copy ... wrote ... (refused)" lines')) 'filter-39: routine line 8'
Check (-not (Test-ProblemLine '[hos ModuleSystemWorker2] coop: copy ctx guess: another player''s copy asks our pad, camera and HUD for nothing we should feel (rumble, camera shake, HUD notice refused in a copy''s update; no play counted them yet)')) 'filter-39: routine line 9'
Check (-not (Test-ProblemLine '[hos ModuleSystemWorker2] coop: copy ctx: feel requests (rumble, camera shake, HUD notice) wrapped: refused inside another player''s copy''s update (counted)')) 'filter-39: routine line 10'
Check (-not (Test-ProblemLine '[hos host] coop: puppet: live use: P1 given 0 edges (roll 0, bomb 0), dropped 1 unconfirmed, matched 0, donor fallbacks 0, copy feel refused 0 (family off: none)')) 'filter-39: routine line 11'
Check (-not (Test-ProblemLine '[hos host] coop: host: spawns refused (fix-spawn-grief-0144): actor not allowed 0, too many alive 0, too fast 0, far from its Link 0; drops refused 0, room event floods 0, boss deaths not kept 0, world changes refused 0, placed announces refused 0')) 'filter-39: routine line 12'
Check (-not (Test-ProblemLine '[hos host] coop: host: save load fence: refused 0, acks 2, acks refused 0, timed out 0')) 'filter-39: routine line 13'
Check (-not (Test-ProblemLine '[hos host] coop: awake: held Enemy_Tektite_Red of player 1: its game''s far-skip is refused (requests 0x2a000 -> 0x2a000)')) 'filter-39: routine line 14'
Check (Test-ProblemLine '[hos host] coop: copy ctx: 60 s: actor updates 500; notes copy 0 seat 0 named 1; writes in a note copy 0 seat 0 named 0; refused copy 2 seat 0; new keys 0 (total 0); leaks 0, stale 0, full 0, deep 0; open now 0') 'filter-39: problem line 1 stays a problem'
Check (Test-ProblemLine '[hos host] coop: copy ctx: 60 s: actor updates 500; notes copy 0 seat 0 named 1; writes in a note copy 0 seat 0 named 0; refused copy 0 seat 0; new keys 0 (total 0); leaks 1, stale 0, full 0, deep 0; open now 0') 'filter-39: problem line 2 stays a problem'
Check (Test-ProblemLine '[hos host] coop: copy ctx: 60 s: actor updates 500; notes copy 0 seat 0 named 1; writes in a note copy 0 seat 0 named 0; refused copy 0 seat 0; new keys 0 (total 0); leaks 0, stale 0, full 3, deep 0; open now 0') 'filter-39: problem line 3 stays a problem'
Check (Test-ProblemLine '[hos host] coop: puppet: P66 lift probe: held X (a Link copy): refused by the game (not written on a Link copy)') 'filter-39: problem line 4 stays a problem'
Check (Test-ProblemLine '[hos host] coop: puppet: live use: P1 given 0 edges (roll 0), dropped 1 unconfirmed, matched 0, donor fallbacks 0, copy feel refused 4 (family off: none)') 'filter-39: problem line 5 stays a problem'
Check (Test-ProblemLine '[hos host] coop: host: spawns refused (fix-spawn-grief-0144): actor not allowed 0, too many alive 2, too fast 0, far from its Link 0; drops refused 0') 'filter-39: problem line 6 stays a problem'
Check (Test-ProblemLine '[hos host] coop: host: save load fence: refused 0, acks 2, acks refused 0, timed out 1') 'filter-39: problem line 7 stays a problem'
Check (Test-ProblemLine '[hos host] coop: host: save load fence: refused 1, acks 2, acks refused 0, timed out 0') 'filter-39: problem line 8 stays a problem'
Check (Test-ProblemLine '[hos host] coop: host: spawn guard: refused player 2 ... placed announce 5: far from its Link') 'filter-39: problem line 9 stays a problem'
Check (Test-ProblemLine 'warning: coop: title: the title screen is gone without its destructor''s call') 'filter-39: problem line 10 stays a problem'
# filter-42 (0151): designed notes of kit v0.15.0 row 1912 are routine; spawn guard and cap skips stay problems
Check (-not (Test-ProblemLine '[hos ModuleSystemWorker2] coop: copy ctx: feel (totals): rumble copy 1 seat 0 named 0; camera shake copy 0 seat 0 named 0; HUD notice copy 0 seat 0 named 0; callers 1; refused rumble 1 camera shake 0 HUD notice 0')) 'filter-42: routine line 1'
Check (-not (Test-ProblemLine '[hos host] coop: awake: held now 0 (cap 6), holds 1, cap skips 0, refused skip asks 216 calc, 216 level, 0 tier')) 'filter-42: routine line 2'
Check (-not (Test-ProblemLine '[hos ModuleSystemWorker2] coop: copy ctx: feel: copy+named 0x1a2b3c (Enemy_Tektite_Red, P2) asked rumble at main+0x7ae3c4 (refused: skipped with its own nothing answer)')) 'filter-42: routine line 3'
Check (-not (Test-ProblemLine '[hos host] coop: objects: 0x1a2b3c4d: its own play ''CeilingWait'' was refused in the frame it became ours: played now')) 'filter-42: routine line 4'
Check (-not (Test-ProblemLine '[hos host] coop: world: 0123456789abcdef Obj_Tombstone_A_01 moved here with no Link of ours at it: not a push of ours, not sent (the pusher''s game owns it); our Link 12.0 m across')) 'filter-42: routine line 5'
Check (Test-ProblemLine '[hos host] coop: awake: held now 6 (cap 6), holds 9, cap skips 3, refused skip asks 216 calc, 216 level, 0 tier') 'filter-42: problem line 1 stays a problem'
Check (Test-ProblemLine '[hos host] coop: host: spawn guard: refused player 2 (Bob) in Kokiri Forest: placed announce 5: far from its Link') 'filter-42: problem line 2 stays a problem'
# filter-43 (0152): routine lines of kit v0.15.1; their failing forms stay problems
Check (-not (Test-ProblemLine '[hos host] coop: hv preflight: Saria no ready fail')) 'filter-43: routine line 1'
Check (-not (Test-ProblemLine '[hos host] coop: copy ctx: named 0x1a2b3c (Enemy_X, P2) wrote set(w3) hash 0x1234abcd at main+0x7ae3c4 (seen, not refused)')) 'filter-43: routine line 2'
Check (-not (Test-ProblemLine '[hos host] coop: puppet: P2 CoopPuppet_Adult_Red: carried: its player''s AS variables (row 307) are not written while carried, as its bones are not (its AS shows its player''s command alone, as a Link copy''s)')) 'filter-43: routine line 3'
Check (-not (Test-ProblemLine '[hos host] coop: boss aim guess: Barinade''s beam aims at her own Target slot 0 (refused: none seen)')) 'filter-43: routine line 4'
Check (-not (Test-ProblemLine '[hos host] coop: objects: look guess: Enemy_X torch expected off: no line refused it')) 'filter-43: routine line 5'
Check (-not (Test-ProblemLine '[hos host] coop: enemy form: form root guess: a root-only move no AI asks plays when asked; overturned by it refused')) 'filter-43: routine line 6'
Check (-not (Test-ProblemLine '[hos host] coop: enemy form: form shot guess: verb 112 asked blind shoots the pack''s CoopFormShot (N4); overturned by no shot (kind CoopForm_Octarock)')) 'filter-43: routine line 6 shot'
Check (-not (Test-ProblemLine '[hos host] coop: enemy form: form water guess: a water kind made on land moves by its own Walk / Swim (N6); overturned by ''form loco: STALLED'' or speed 0 (kind CoopForm_Tektite)')) 'filter-43: routine line 6 water'
Check (-not (Test-ProblemLine '[hos host] coop: enemy form: form wall guess: a wall / thread body made on the ground turns and bites (N5); overturned by it refused or the body falling (kind CoopForm_Skulltula)')) 'filter-43: routine line 6 wall'
Check (Test-ProblemLine '[hos host] coop: enemy form: form move: slot B verb 112 asked, refused') 'filter-43: form move refused stays a problem'
Check (-not (Test-ProblemLine '[hos host] coop: navi: our Npc_Navi is not on the actor list, sending NAVI_SAMPLE (not sent)')) 'filter-43: routine line 7'
Check (-not (Test-ProblemLine '[hos host] coop: drops: asked for the drops of Spot04 (not sent)')) 'filter-43: routine line 8'
Check (-not (Test-ProblemLine '[hos host] coop: objects: rolled Enemy_Keese shared as made 7 (not sent)')) 'filter-43: routine line 9'
Check (-not (Test-ProblemLine '[hos host] coop: ocarina heard: our game started ''Note_A'' on user 0x12 (cmd ''Wait''): note, not sent (our command is not playing the Ocarina)')) 'filter-43: routine line 10'
Check (-not (Test-ProblemLine '[hos host] coop: objects: boss copy anim Enemy_X 0x12: plays 3 (owner replays 0), frame sets 1, gave up 0, own asks refused 0; sample spacing avg 50 max 60 ms; draws 144: extrapolated 0%, starved 0%; x')) 'filter-43: routine line 11 (1)'
Check (-not (Test-ProblemLine '[hos host] coop: objects: boss copy anim Enemy_X 0x12: plays 3 (owner replays 0), frame sets 1, gave up 0, own asks refused 16; sample spacing avg 50 max 60 ms; draws 144: extrapolated 0%, starved 0%; x')) 'filter-43: routine line 11 (2)'
Check (-not (Test-ProblemLine '[hos host] coop: objects: boss copy anim Enemy_X 0x12: plays 3 (owner replays 0), frame sets 1, gave up 0, own asks refused 16; moved by itself between our puts (3) avg 0.010 max 0.020 m, left to its own event 0%; sample spacing avg 50 max 60 ms; draws 144: choppy 0%, starved 0%; moving 100, resting 44, jumps 0 (worst 0.0 x the even step), stands 0; frame sets a play 0.33; animation ahead of its place avg 12 max 20 ms (3 starts, 0 told over 100 ms old); off its put at the draw avg 0.010 max 0.020 m; 150 samples, 3.1 KB/s')) 'boss-copies-0152: an even boss copy is routine'
Check (Test-ProblemLine '[hos host] coop: objects: boss copy anim Enemy_X 0x12: plays 3 (owner replays 0), frame sets 1, gave up 0, own asks refused 16; moved by itself between our puts (3) avg 0.010 max 0.020 m, left to its own event 0%; sample spacing avg 50 max 60 ms; draws 144: choppy 5%, starved 0%; moving 100, resting 44, jumps 0 (worst 0.0 x the even step), stands 0; frame sets a play 0.33; animation ahead of its place avg 12 max 20 ms (3 starts, 0 told over 100 ms old); off its put at the draw avg 0.010 max 0.020 m; 150 samples, 3.1 KB/s') 'boss-copies-0152: a choppy boss copy with refused asks stays a problem'
Check (-not (Test-ProblemLine '[hos host] coop: boss aim: Enemy_X not steered (N4 failed: no target): one owner, it goes at the owner''s Link')) 'filter-43: routine line 12'
Check (Test-ProblemLine '[hos host] coop: copy ctx: named 0x1a2b3c (Enemy_X, P2) wrote set(w3) hash 0x1234abcd at main+0x7ae3c4 (refused)') 'filter-43: problem line 1 stays a problem'
Check (Test-ProblemLine '[hos host] coop: objects: boss copy anim Enemy_X 0x12: plays 3 (owner replays 0), frame sets 1, gave up 2, own asks refused 0; sample spacing avg 50 max 60 ms; draws 144: extrapolated 0%, starved 0%; x') 'filter-43: boss copy anim stays a problem (1)'
Check (Test-ProblemLine '[hos host] coop: objects: boss copy anim Enemy_X 0x12: plays 3 (owner replays 0), frame sets 1, gave up 0, own asks refused 16; sample spacing avg 50 max 60 ms; draws 144: extrapolated 5%, starved 0%; x') 'filter-43: boss copy anim stays a problem (2)'
Check (Test-ProblemLine '[hos host] coop: objects: boss copy anim Enemy_X 0x12: plays 3 (owner replays 0), frame sets 1, gave up 0, own asks refused 16; sample spacing avg 50 max 60 ms; draws 144: extrapolated 0%, starved 3%; x') 'filter-43: boss copy anim stays a problem (3)'
Check (-not (Test-ProblemLine '[hos host] coop: objects: boss copy anim Enemy_X 0x12: plays 3 (owner replays 0), frame sets 1, gave up 0, own asks refused 0; sample spacing avg 50 max 60 ms; draws 144: extrapolated 10%, starved 0%; x')) 'filter-43: routine line 11 (3)'
Check (Test-ProblemLine '[hos host] coop: objects: boss copy anim Enemy_X 0x12: plays 3 (owner replays 0), frame sets 1, gave up 2, own asks refused 10; sample spacing avg 50 max 60 ms; draws 144: extrapolated 0%, starved 0%; x') 'filter-43: boss copy anim stays a problem (5)'
Check (Test-ProblemLine '[hos host] coop: objects: share remove 0x1a reason 2 (not sent)') 'filter-43: problem line 4 stays a problem'
Check (Test-ProblemLine '[hos host] coop: drops: sent take P1#0x2 reason 1 (not sent)') 'filter-43: problem line 5 stays a problem'
Check (Test-ProblemLine '[hos host] coop: ocarina heard: our game started ''Song'' on user 0x12 (cmd ''Wait''): id 4 not sent (limiter)') 'filter-43: problem line 6 stays a problem'
Check (Test-ProblemLine '[hos host] coop: net: Steam way lost: back on LAN') 'filter-43: problem line 7 stays a problem'
Check ((Get-ProblemKind '[hos host] coop: net: ways: straight 40 ms, Steam 90 ms (3 of 20 lost): using straight') -eq 'way') 'filter-43: way line 1'
Check ((Get-ProblemKind '[hos host] coop: net: ways: back on the straight way') -eq 'way') 'filter-43: way line 2'
# quiet-mod-label-refused-0152
Check (-not (Test-ProblemLine '[hos host] coop: mod save-profiles: label_set refused: a slot is 0 to 7 (said once)')) 'mod label refusal is the mod''s note'
Check (Test-ProblemLine '[hos host] coop: mod save-profiles: data_set refused: too big (said once)') 'mod label: neighbour 1 stays a problem'
Check (Test-ProblemLine '[hos host] coop: labels: label_set refused: a slot is 0 to 7') 'mod label: neighbour 2 stays a problem'
Check (-not (Test-ProblemLine '[hos host] coop: bosses: a boss copy''s CCT move state has one writer, its owner (wrap 63, patch 0102 / patches-v4 0093): its own asks refused')) 'cct writer: the gate on is routine'
Check (-not $script:ProblemRoutineRx.IsMatch('[hos host] coop: bosses: a boss copy''s CCT move state wrapped, off by LICHII_COOP_CCT_GATE: its own asks run')) 'cct writer: the routine rule leaves the gate off by env alone'
Check (-not $script:ProblemRoutineRx.IsMatch('[hos host] coop: bosses: a boss copy''s CCT move state not wrapped in this hookshot.exe: its own asks run (put back each frame)')) 'cct writer: the routine rule leaves the change not wrapped alone'
# fix-customize-camera-lost-why-0152: the line carries the last reason, and the report shows all of it
$camHead = '[hos BaseProcExecutor1] coop: look: the game camera is not turned by the Customize picture (the camera hook hands in state 4, the page is asked, a wanted direction: yes, the steer gave up on it for this opening (lost, no tries left; try 4 of 4 ended with: '
$camTail = ')): the probe starts only in states 3 and 4 with a wanted direction'
$camEye = $camHead + 'the eye turned 0.31 and 0.02 times the camera' + $camTail
$camOff = $camHead + 'off by 41 degrees across and 3 up for 45 frames' + $camTail
foreach ($l in $camEye, $camOff) {
    Check (Test-ProblemLine $l) 'a Customize camera given up on is a problem'
    Check ($l.Length -lt (Get-ProblemLineCut $l)) 'a Customize camera line is not cut'
}
Check ((Get-ProblemFingerprint $camEye) -eq (Get-ProblemFingerprint ($camEye -replace '0\.31 and 0\.02', '1.20 and 0.41'))) 'a Customize camera line is one kind whatever its numbers'
Check ((Get-ProblemFingerprint $camEye) -ne (Get-ProblemFingerprint $camOff)) 'another reason is another kind'
# tooling-problem-filter-gear-retry-0152
$gear = '[hos host] coop: puppet: P2 wears ocarina holder ''ItemOcarina'' (returned 0): refused, its slot holds nothing; not worn, '
Check (-not (Test-ProblemLine ($gear + 'asked again in 500 ms (try 1 of 3)'))) 'gear retry is routine'
Check (Test-ProblemLine ($gear + 'given up after 3 tries (asked anew after a park or when their gear changes)')) 'gear given up stays a problem'
# fix-darklink-takeover-restart-0152 (row 2471)
$dlBody = '[hos host] coop: dark link bodies: our Dark Link''s body ended ('
Check (-not (Test-ProblemLine ($dlBody + 'no session or switched off): off said (epoch 3) (no session: not sent)'))) 'dark link body ended with no session is routine'
Check (Test-ProblemLine ($dlBody + 'no session or switched off): off said (epoch 3) (not sent)')) 'dark link body off not sent in a session stays a problem'
Check (Test-ProblemLine ($dlBody + 'dead): off said (epoch 3) (no session: not sent)')) 'dark link body: another reason stays a problem'
# quiet-cutscene-theirs-0152
Check (-not (Test-ProblemLine '[hos host] coop: cutscene: our game started the story cutscene spot00_demo01, which player 2 started here earlier (held for us): theirs, not sent')) 'cutscene theirs: the designed keep is routine'
Check (Test-ProblemLine '[hos host] coop: cutscene: our game started the story cutscene spot00_demo01, which player 2 started here earlier (held for us): could not be sent') 'cutscene theirs: near miss stays a problem'
Check (Test-ProblemLine '[hos host] coop: cutscene: our game started the story cutscene spot00_demo01, which player 2 started here earlier: theirs, not sent') 'cutscene theirs: a line without the designed keep words stays a problem'
Check (-not (Test-ProblemLine '[hos host] coop: guard: crash handler is on')) 'a note that mentions a crash is not a problem'
Check (-not (Test-ProblemLine '[hos host] coop: actors: unfailing wrongness')) 'the words are whole words'
Check (Test-ProblemLine '[hos host] coop: link: lost the server') 'lost, as the module writes it, is a problem'
Check (Test-ProblemLine '[hos host] CRASH: access violation at 0x1234') 'a CRASH line is a problem'

# filter-13: a context line (never a report alone, in the text beside another problem), a pair line (a problem only beside
# its abandon line), the repeat save ask (routine)
$ctx13 = '[hos sead::MainThread] warning: coop: the game was not started with Start Squadala (the kit''s start file): the title and the chat say so'
$pair13 = '[hos host] coop: puppet: P2: request 0x1a in handle slot 0x3 timed out before it gave an actor (90 game frames): watched, kept or deleted if it still lands'
$abandon13 = '[hos host] coop: puppet: P2: its create timed out (300 game frames): abandoned'
$save13 = '[hos host] warning: coop: save: player 2 asked for our save again within 10 s: ignored'
$near13 = '[hos host] warning: coop: save: player 2 asked for our save again: could not answer'
Check ((Get-ProblemKind $ctx13) -eq 'context' -and -not (Test-ProblemLine $ctx13)) 'the not-started notice is context, not a problem'
Check ((Get-ProblemKind $pair13) -eq 'pair' -and -not (Test-ProblemLine $pair13)) 'a request timed out line is a pair line'
Check (-not (Test-ProblemLine $save13)) 'the repeat save ask is routine'
Check ((Test-ProblemLine $near13) -and (Test-ProblemLine $abandon13)) 'a real neighbour (save could not answer, create abandoned) is a problem'
function Get-Report13([string]$N, [string[]]$Lines) {
    $l = New-Log "longshot_log.f13$N.txt" ($N * 32) $Lines
    $st = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
    $r = New-ProblemReport @($l) $st $tmp '' 'Testuser' 'TESTPC-01'
    if ($null -eq $r) { return $null }
    $z = [System.IO.Compression.ZipFile]::OpenRead($r.Zip)
    try { $rd = New-Object System.IO.StreamReader($z.GetEntry('problem-report.txt').Open()); try { $txt = $rd.ReadToEnd() } finally { $rd.Dispose() } } finally { $z.Dispose() }
    @{ Count = $r.Count; Text = $txt }
}
Add-Type -AssemblyName System.IO.Compression.FileSystem
Check ($null -eq (Get-Report13 '1' @($ctx13, $ctx13, $ctx13))) 'the context line alone makes no report'
Check ($null -eq (Get-Report13 '2' @($pair13, $save13))) 'a pair line alone and the save ask make no report'
$r3 = Get-Report13 '3' @($ctx13, $ctx13, $near13)
Check ($null -ne $r3 -and $r3.Count -eq 1 -and $r3.Text -match '2x .*Start Squadala') 'the context line beside a problem is in the text, not counted'
$r4 = Get-Report13 '4' @($pair13, $abandon13)
# design-flag-census-0142: census lines are never a problem, never counted; beside a problem the report's last section
$census14 = '[hos host] coop: flags: census: 12 writes of 2 flags on no list (Bool 2, Int 0, Float 0, Enum 0, String64 0, UInt 0, key64 0; 0 in loads not counted) (new: 0x1a2b3c4d Bool 1 in Field, 0x0badf00d Bool 0 in Market)' + (' ' * 300) + 'END'
$start14 = '[hos host] coop: flags: census on: the game''s writes of flags no list has are logged here (LICHII_COOP_FLAG_CENSUS=0 turns it off)'
Check ((Get-ProblemKind $census14) -eq 'census' -and -not (Test-ProblemLine $census14) -and (Get-ProblemKind $start14) -eq '') 'a census line is census, not a problem'
Check ($null -eq (Get-Report13 'c1' @($start14, $census14, $census14))) 'the census alone makes no report'
$rc2 = Get-Report13 'c2' @($census14, $near13)
Check ($null -ne $rc2 -and $rc2.Count -eq 1 -and $rc2.Text -match '(?s)Flags no list has \(the flag census; not problems\):\r?\n.*0x1a2b3c4d Bool 1 in Field.*END') 'the census beside a problem is the last section, uncut'
$census14b = $census14.Replace('0x1a2b3c4d', '0x5e6f7a8b').Replace('0x0badf00d', '0x0c0ffee0')
$rc3 = Get-Report13 'c3' @($census14, $census14b, $near13)
Check ($null -ne $rc3 -and $rc3.Text -match '0x1a2b3c4d' -and $rc3.Text -match '0x5e6f7a8b') 'two census lines naming other flags are both in the report'
# design-room-direct-way-0144 E: the direct way's outcome lines are never a problem, never counted; beside a problem they
# are their own section, "Ways to the host" (as problem_report.py)
$ways44 = @('[hos host] coop: host: direct way: guest let through, after 1480 ms',
    '[hos host] coop: host: direct way: no, another join password',
    '[gst join] coop: join: direct way: result punched, 2210 ms',
    '[gst join] coop: join: direct way: silent 10 s, now through the relay')
Check (@($ways44 | Where-Object { (Get-ProblemKind $_) -eq 'way' -and -not (Test-ProblemLine $_) }).Count -eq 4) 'the four direct way lines are way lines, not problems'
Check ($null -eq (Get-Report13 'w1' $ways44)) 'the direct way lines alone make no report'
$rw2 = Get-Report13 'w2' ($ways44 + @($near13))
Check ($null -ne $rw2 -and $rw2.Count -eq 1) 'beside a problem the direct way lines count no problem of their own'
Check ($null -ne $rw2 -and $rw2.Text.Contains('Ways to the host (how room guests reached the host; not problems):')) 'beside a problem the direct way lines are their own section'
$rwTail = if ($null -ne $rw2) { ($rw2.Text -split 'Ways to the host', 2)[1] } else { '' }
Check (@('guest let through, after', 'no, another join password', 'result punched', 'silent 10 s, now through the relay' | Where-Object { $rwTail.Contains($_) }).Count -eq 4 -and -not $rwTail.Contains('could not answer')) 'all four direct way lines are in "Ways to the host", the problem is not'
$netWays = @('[hos host] coop: net: ways: straight 40 ms, Steam 90 ms (3 of 20 lost): using straight', '[hos host] coop: net: ways: back on the straight way')
Check ($null -eq (Get-Report13 'w3' $netWays)) 'filter-43: the net ways lines alone make no report'
$rw4 = Get-Report13 'w4' ($netWays + @($near13))
Check ($null -ne $rw4 -and $rw4.Count -eq 1 -and ($rw4.Text -split 'Ways to the host', 2)[1].Contains('3 of 20 lost')) 'filter-43: net ways lines are listed under Ways, not counted'
Check ($null -ne $r4 -and $r4.Count -eq 2 -and $r4.Text -match 'timed out before it gave an actor') 'a pair line beside its abandon line is a problem'
$r5 = Get-Report13 '5' @($pair13, $near13)
Check ($null -ne $r5 -and $r5.Count -eq 1 -and $r5.Text -notmatch 'timed out before it gave an actor') 'a pair line beside another problem is dropped'

# One session: masked, one fingerprint per problem
$log1 = New-Log 'longshot_log.1.txt' '0123456789abcdef0123456789abcdef' $problems
$run = Read-ProblemRun $log1 (New-MaskState) 'Testuser' 'TESTPC-01'
Check ($run.Key -eq '0123456789abcdef0123456789abcdef') 'a session is known by its run_id'
$all = ($run.Events.Values | ForEach-Object { $_.Line }) -join "`n"
Check ($all -notmatch '192\.168|203\.0\.113|fe80|1c2b') 'no address is left in what is reported'
Check ($all -notmatch 'Testuser' -and $all -notmatch 'ABCDE-FGHJK') 'no user name or invite code is left'
Check ($all -match '<public-1>') 'an address becomes its kind (as collect-logs masks it)'
$boss = @($run.Events.Values | Where-Object { $_.Line -match 'giving up' })
Check ($boss.Count -eq 1 -and $boss[0].Count -eq 2) 'the same problem twice is one problem counted twice'
Check ((Get-ProblemFingerprint '[a] coop: x could not load slot 3 from <lan-1> after 12 ms') -eq
       (Get-ProblemFingerprint '[b] coop: x could not load slot 5 from <lan-2> after 40 ms')) 'a fingerprint ignores numbers and which address'
# design-boss-takeover-stuck-0153 P0: the stuck take-over line's "; plan ..." is no kind of its own
$tsHead = "coop: bosses: Enemy_DungeonBoss_Volvagia: take-over stuck: restarted ('DownDamage' 180 frames in one place with no hit, 3 s after it was made ours"
$tsTail = '): its AI chooses again from its root (1 of 2)'
foreach ($p in '; plan hit, 0 late, handed in same, held from 0 s, brain ? owner 4, attacking ?',
               "; plan rechoose, 0 late, handed in 'Fly_Loop', held from 2 s, brain 7 owner 4, attacking 1") {
    Check ((Get-ProblemFingerprint ($tsHead + $p + $tsTail)) -eq (Get-ProblemFingerprint ($tsHead + $tsTail))) 'a stuck take-over is one kind whatever its plan'
    Check (-not (Test-ProblemHasAddress ($tsHead + $p + $tsTail))) 'a stuck take-over line is no address'
}

# Players' names: <name> where the module writes one, and wherever a known name comes up later
Check ($all -notmatch 'Mido|Saria|Ruto') 'no player name is left in what is reported'
Check ($all -match 'player 2 left: <name> \(timed out') 'a name becomes <name>'
Check ($all -match 'could not hand Gohma to <name> or <name>') 'a name seen in an earlier line is masked in a later one'
$n1 = New-Object 'System.Collections.Generic.HashSet[string]'
$n2 = New-Object 'System.Collections.Generic.HashSet[string]'
Check ((Get-ProblemFingerprint (Protect-ProblemNames 'coop: host: player 2 left: Mido (timed out)' $n1)) -eq
       (Get-ProblemFingerprint (Protect-ProblemNames 'coop: host: player 3 left: Darunia (timed out)' $n2))) 'another player with the same problem is the same fingerprint'

# The last gate: anything still an address or a host drops the line
Check (Test-ProblemHasAddress 'coop: could not reach 10.0.0.5') 'a raw address is caught by the gate'
Check (Test-ProblemHasAddress 'coop: could not reach 2001:db8::1') 'a raw IPv6 address is caught by the gate'
Check (Test-ProblemHasAddress 'coop: could not reach myhost.duckdns.org:27510') 'a host name with a port is caught by the gate'
Check (Test-ProblemHasAddress 'coop: could not reach myhost.duckdns.org') 'a host name is caught by the gate'
Check (Test-ProblemHasAddress 'coop: could not reach DESKTOP-AB12:27510') 'a bare host with a port is caught by the gate'
Check (-not (Test-ProblemHasAddress 'coop: could not reach <lan-1> (version 1.1.1, 10.0.26200.0)')) 'masks and versions pass the gate'
Check (-not (Test-ProblemHasAddress 'coop: could not reach <lan-1>:27510; hookshot_coop.dll not loaded from game.exe')) 'a masked address with a port and file names pass the gate'
foreach ($id in '10de:25a2', '1002:73ff', '10de:1f95', '8086:a788', '10005:0000') {
    Check (-not (Test-ProblemHasAddress "[hos host] vk: device 0: Some GPU, Vulkan 1.4, driver 0x9b4bc000, type 2, id $id")) "a device line with PCI id $id passes the gate"
}
Check (-not (Test-ProblemHasAddress '[hos host] vk: policy: facts 10de:2504 (arch nvidia_ampere), driver id 4; VRAM 11997 MB')) 'the policy line with a PCI id passes the gate'
Check (-not (Test-ProblemHasAddress '[hos host] vk: policy: facts 10de:2786, driver id 4, version 0x9b460000 (621.24), type 2')) 'the older policy line (no arch) passes the gate'
Check (-not (Test-ProblemHasAddress 'hid: controller "Pad" connected (SDL); id=1; serial=2; vid:pid=054c:09cc; transport=usb')) 'a controller line passes the gate'
Check (-not (Test-ProblemHasAddress 'hid: motion: "Pad" (057e:2009) is the Steam Input pad used last')) 'the Steam Input pad line passes the gate'
foreach ($bad in 'myhost:27510', 'cafe:27510', 'id cafe:27510', 'connected to abcd:2751', '2001:db8::1', '203.0.113.9', 'id 10de:25a2, then myhost:27510') {
    Check (Test-ProblemHasAddress "coop: could not reach $bad") "'$bad' is still caught by the gate"
}

# Reading: the key from the start only, a known session not read, a log another process is writing still read
Check ((Read-ProblemRun $log1 (New-MaskState) 'Testuser' 'TESTPC-01' @($run.Key)).Events -eq $null) 'a known session is not read past its start'
$plain = Join-Path $tmp 'hookshot_log.txt'
[System.IO.File]::WriteAllText($plain, ($problems -join "`r`n"), (New-Object System.Text.UTF8Encoding $false))
Check ((Read-ProblemRun $plain (New-MaskState) 'Testuser' 'TESTPC-01').Key -match '^file-\d+-[0-9a-f]{20}$') 'without a run_id a session is known by its size and start'
$writer = [System.IO.File]::Open($plain, 'Open', 'ReadWrite', 'Read')
try {
    $open = $null
    try { $open = Read-ProblemRun $plain (New-MaskState) 'Testuser' 'TESTPC-01' } catch { }
    Check ($null -ne $open -and $open.Events.Count -ge 5) 'a log another process has open for writing is still read'
} finally { $writer.Dispose() }
$locked = New-Log 'longshot_log.9.txt' '99990000999900009999000099990000' $problems
$lock = [System.IO.File]::Open($locked, 'Open', 'ReadWrite', 'None')
try {
    $skipState = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
    $r = $null
    try { $r = New-ProblemReport @($locked, $plain) $skipState (Join-Path $tmp 'skip') '' 'Testuser' 'TESTPC-01' } catch { }
    Check ($null -ne $r -and $skipState.runs.Count -eq 1) 'a log that cannot be opened is skipped, the others still read'
    Check ($skipState.runs -notcontains '99990000999900009999000099990000') 'the skipped log is tried again next time'
} finally { $lock.Dispose() }

# Reports: the new problems in a zip, each problem in one report only
$state = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
$first = New-ProblemReport @($log1) $state $tmp 'Squadala! 0.11.3' 'Testuser' 'TESTPC-01'
Check ($null -ne $first -and (Test-Path -LiteralPath $first.Zip)) 'the first report is a zip'
Check ($first.Count -ge 5) "the first report has the problems ($($first.Count))"
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::OpenRead($first.Zip)
try {
    $entry = $zip.GetEntry('problem-report.txt')
    $reader = New-Object System.IO.StreamReader($entry.Open())
    try { $text = $reader.ReadToEnd() } finally { $reader.Dispose() }
} finally { $zip.Dispose() }
Check ($text -match 'Send with /bugreport') 'the report says how to send it'
Check ($text -notmatch '192\.168|203\.0\.113|fe80|Testuser|ABCDE-FGHJK|Mido|Saria|Ruto') 'the zip holds no address, user name, code or player name'
Check ($null -eq (New-ProblemReport @($log1) $state $tmp '' 'Testuser' 'TESTPC-01')) 'the same session is never reported again'
$log2 = New-Log 'longshot_log.2.txt' 'fedcba9876543210fedcba9876543210' $problems
Check ($null -eq (New-ProblemReport @($log2) $state $tmp '' 'Testuser' 'TESTPC-01')) 'the same problems from another session are not reported again'
$log3 = New-Log 'longshot_log.3.txt' '11112222333344445555666677778888' @('[hos host] coop: flags: could not apply a new flag')
$third = New-ProblemReport @($log3) $state $tmp '' 'Testuser' 'TESTPC-01'
Check ($null -ne $third -and $third.Count -eq 1) 'a new problem makes a new report with only it'

# The answer and what was reported are kept
$file = Join-Path $tmp 'logs\problem-reports.json'
Write-ProblemState $file $state
$back = Read-ProblemState $file
Check ($back.choice -eq 'on') 'the answer is kept'
Check ($back.runs.Count -eq 3 -and $back.sent.Count -eq $state.sent.Count) 'the sessions read and the problems reported are kept'
Check ((Read-ProblemState (Join-Path $tmp 'none.json')).choice -eq '') 'never asked: no answer (the start asks once)'
$order = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
foreach ($i in 1..5003) { $order.sent[('fp{0:d5}' -f $i)] = 'd' }
Write-ProblemState $file $order
$kept = @((Read-ProblemState $file).sent.Keys)
Check ($kept.Count -eq 5000 -and $kept[0] -eq 'fp00004' -and $kept[-1] -eq 'fp05003') 'the oldest problems reported are the ones dropped'

# Only the newest report zips are kept
$zips = Join-Path $tmp 'zips'
New-Item -ItemType Directory -Path $zips -Force | Out-Null
foreach ($i in 1..12) { [System.IO.File]::WriteAllText((Join-Path $zips ('coop-report-2000010{0:d2}-000000.zip' -f $i)), 'x') }
$zipState = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
[void](New-ProblemReport @($log1) $zipState $zips '' 'Testuser' 'TESTPC-01')
$left = @(Get-ChildItem -LiteralPath $zips -Filter 'coop-report-*.zip' | Sort-Object Name)
Check ($left.Count -eq $script:ProblemZipsKept -and $left[0].Name -eq 'coop-report-200001004-000000.zip') "only the newest $($script:ProblemZipsKept) zips are kept"

# filter-10 (0141): four more info lines, the seed gate and password refusals, a boss's end lines, 'coop: seen:' tallies
foreach ($l in @(
    '[hos host] coop: flags: count 0x04735978 +1 here was a pickup another player had taken: put back, not sent',
    '[hos host] coop: scrubs: brother One 9b04ae25f50c7fca hit by another game''s hit given here: not sent back',
    '[hos host] coop: boss: Dm_Deku_BossOut: our game asked it again, not taken (refused at the request once its event is over): its death cutscene played here already (one per game)',
    '[hos host] coop: boss: Dm_DodongoCave_BossOut: our game asked it again, not taken (refused at the request once its event is over): its death cutscene played here already (one per game)',
    '[hos host] coop: boss: our boss left its pre-battle phase or lost life here: ready to own it without our intro',
    '[hos host] coop: native player: P2''s copy''s own PreAbyss (the game''s void-out reaction) not taken: its player''s game judges its fall (600 times)',
    '[hos host] coop: host: player 2: 1 flag change(s) refused just after the host''s save load (sent before its game had the reset; report 138)',
    '[hos host] coop: seed gate: the host''s game refused this one for the randomizer seed: Mido plays randomizer seed 5',
    '[hos host] coop: host: refused a connection, reason 6: wrong join password',
    '[hos host] coop: flags: reward Bottle (0x12) got here while another player''s copy of the same reward had come: put back, not sent',
    '[hos host] coop: drops: P1#12 Obj_DekuNut listed again but taken or lost meanwhile: deleted')) { Check (-not (Test-ProblemLine $l)) "routine: $l" }
foreach ($l in @(
    '[hos host] coop: no packets from the server for 10 s: stuck',
    '[hos host] coop: connection lost; reconnecting',
    '[hos host] coop: puppet: P1: actor 0x12 is a stray (its create timed out)',
    '[hos host] coop: look: row 198 cross guard refused',
    '[hos host] coop: boss: Dm_Deku_BossOut: our game asked it again, not taken (its death cutscene is not over)',
    '[hos host] coop: native player: our held Link''s own PreAbyss (x) not taken: lift',
    '[hos host] coop: host: refused a connection, reason 7: wrong thing',
    'boss end: InsideTheDekuTree (boss 0): missing outro from player 3',
    'boss watch: BossGoma end win: drifts anim=2 verb=0 life=0 parts=0 worst=anim 40 ms')) { Check (Test-ProblemLine $l) "still a problem: $l" }
Check (-not (Test-ProblemLine 'boss end: InsideTheDekuTree (boss 0): players 2 intro 2 outro 2 beaten 2')) 'a complete boss end is no problem'
Check (-not (Test-ProblemLine 'boss watch: BossGoma end win: drifts anim=0 verb=0 life=0 parts=0 worst=none 0 ms')) 'a boss watch end with no drift is no problem'
# filter-12 (0142): routine forms quiet, their kept neighbours still problems
foreach ($l in @(
    '[hos host] coop: refused',
    '[hos host] coop: cutscene: our game started the story cutscene Cs_DekuTree: not sent',
    '[hos host] coop: save: resync from host: refused (not a guest in a session)',
    '[hos host] coop: host: refused a connection, reason 4',
    '[hos host] coop: hearts: save check: MaxLife 12 expected 12 -> refused: no one-time list')) { Check (-not (Test-ProblemLine $l)) "routine: $l" }
foreach ($l in @(
    '[hos host] coop: refused: server refused: name taken',
    '[hos host] coop: save: resync from host: refused (race mode)',
    '[hos host] coop: save: resync from host: refused (save folder not writable)',
    '[hos host] coop: host: refused a connection, reason 9: not let in',
    '[hos host] coop: hearts: save check: MaxLife 64 expected 12 -> refused: no one-time list')) { Check (Test-ProblemLine $l) "still a problem: $l" }
$seenLog = New-Log 'seen_log.txt' '55555555555555555555555555555555' @(
    '[hos host] coop: seen: p2 hidden (other area)', '[hos host] coop: seen: p3 hidden (other area)',
    '[hos host] coop: seen: floor Obj_Floor_A_03 fell 6.0 m in 1200 ms, from p2')
$seenEv = @((Read-ProblemRun $seenLog (New-MaskState) 'Testuser' 'TESTPC-01').Events.Values)
Check (@($seenEv | Where-Object { $_.Kind -ne 'context' }).Count -eq 0) "'coop: seen:' lines are context"
Check ($seenEv.Count -eq 2 -and (@($seenEv | Where-Object { $_.Count -eq 2 }).Count -eq 1)) "'coop: seen:' lines come as a tally: one line a kind with its count"

# filter-21: 'coop: seen:' lines are context: never a report alone, sent beside a real problem; one fixture and one expected
# text for both kits (test_problem_report_py.py)
$fx = @(Get-Content -LiteralPath (Join-Path $PSScriptRoot 'problem_report_seen_fixture.txt'))
$fxProblems = @('[hos host] coop: save: could not write slot_01', '[hos host] coop: boss: could not hand Gohma over')
function Get-SeenReport([string]$Name, [string]$RunId, [string[]]$Lines) {
    $log = New-Log $Name $RunId $Lines
    $st = Read-ProblemState (Join-Path $tmp "$Name.state")
    # (a kit before filter-21 marked the seen lines sent: they are context now and still go)
    foreach ($l in $fx) { $st.sent[(Get-ProblemFingerprint $l)] = '2026-12-01' }
    New-ProblemReport @($log) $st (Join-Path $tmp $Name.Replace('.', '-')) '' 'Testuser' 'TESTPC-01'
}
function Get-SeenText($Report) {
    $z = [System.IO.Compression.ZipFile]::OpenRead($Report.Zip)
    try {
        $r = New-Object System.IO.StreamReader($z.GetEntry('problem-report.txt').Open())
        try { $r.ReadToEnd() -split "`r`n" } finally { $r.Dispose() }
    } finally { $z.Dispose() }
}
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
Check ($null -eq (Get-SeenReport 'fx_seen.txt' ('a1' * 16) $fx)) 'seen lines only: no report'
$rep = Get-SeenReport 'fx_both.txt' ('a2' * 16) ($fx + $fxProblems)
$text = @(Get-SeenText $rep)
$want = @(Get-Content -LiteralPath (Join-Path $PSScriptRoot 'problem_report_seen_expected.txt'))
Check ($rep.Count -eq 2 -and $text[0] -ceq 'Squadala! problem report: 2 new problem(s) from 1 session(s), 5 seen kind(s)') 'the header counts problems and seen kinds apart'
Check ((@($text | Where-Object { $_ -match '^(seen )?\d+x ' }) -join "`n") -ceq ($want -join "`n")) 'the report body is the expected text, seen lines last'
$many = @(0..44 | ForEach-Object { "[hos host] coop: seen: web Obj_$([char][int](65 + [Math]::Floor($_ / 26)))$([char](65 + $_ % 26)) burned" })
$rep = Get-SeenReport 'fx_many.txt' ('a3' * 16) ($many + $fxProblems[0])
Check ($rep.Count -eq 1 -and (Get-SeenText $rep)[0].EndsWith(', 40 seen kind(s)')) 'at most 40 seen kinds'

# filter-14 (0142): five by-design info lines quiet; the near lines still count
foreach ($c in @(
    @{ l = '[hos host] coop: lift probe: the manager refused our Link''s request ''Obj_Bombchu'': actor 0x80a1 +30 0x1c'; r = $true }
    @{ l = '[hos host] coop: bosses: BossGoma: copy key Dm_Goma (0x4a3): 3 put back, 0 refused'; r = $true }
    @{ l = '[hos host] coop: bosses: BossGoma: copy key Dm_Goma (0x4a3): 3 put back, 2 refused'; r = $false }
    @{ l = '[hos host] coop: world: 0x80b2 ''Obj_Rock'': another game''s life 0 not written: our Link moves it (fix-rock-midair-0140)'; r = $true }
    @{ l = '[hos host] coop: save: our game''s gate refused the autosave ask (its cooldown after a save, +0x15c = 40): asked again every 250 ms for 6 s'; r = $true }
    @{ l = '[hos host] warning: coop: save: our game''s gate refused the autosave the whole window'; r = $false }
    @{ l = '[hos host] warning: coop: save: our game did not save within 6 s'; r = $false }
    @{ l = '[hos host] warning: coop: server refused: the host restarted its server (it has a new join password now): ask the host for the new invite, then join again'; r = $true }
    @{ l = '[hos host] warning: coop: server refused: the version differs'; r = $false }
    @{ l = '[gst guest] warning: coop: server refused: the host took you out of the game: you can join again'; r = $true }
)) { Check ((Test-ProblemLine $c.l) -eq (-not $c.r)) "filter-14 routine=$($c.r): $($c.l)" }

# filter-15 (0142): the own-saves line is quiet; the near lines still count
foreach ($c in @(
    @{ l = '[hos host] coop: save: the host''s save not written: this game uses its own saves (C:/x/save.bin)'; r = $true }
    @{ l = '[hos host] warning: coop: save: the host''s save not written: the file is locked (C:/x/save.bin)'; r = $false }
    @{ l = '[hos host] warning: coop: puppet: P2: create refused (most often the game does not know Octorok: no row); trying again each second'; r = $false }
    @{ l = '[hos host] coop: net: lost the link, no packets from the server for 3000 ms'; r = $false }
)) { Check ((Test-ProblemLine $c.l) -eq (-not $c.r)) "filter-15 routine=$($c.r): $($c.l)" }

# filter-18 (0142): the sound count line and the first busy answer of a boss move are quiet; the near lines still count
foreach ($c in @(
    @{ l = '[hos host] coop: sound count 60 s: ours 22 emits (steps 0), copies'' own 105 (steps 102), relayed started 19 / still playing 1 / dropped 0; system-actor pauses kept 0 (a 0, b 0); copy event asks refused 0 ('''')'; r = $true }
    @{ l = '[hos host] coop: bosses: Gohma: the owner''s move was not taken by the game (3: its slot had taken a request this frame)'; r = $true }
    @{ l = '[hos host] coop: bosses: Gohma: the owner''s move (verb 233) was asked again 3 times, not taken (let go: record free; record free; update full, actor state 4; our Link 15-30 m; slot runs verb 40)'; r = $false }
    @{ l = '[hos host] coop: bosses: Gohma: the owner''s move was not taken by the game (2)'; r = $false }
    @{ l = '[hos host] coop: bosses: Gohma: its own move made late was not taken by the game (3: its slot had taken a request this frame)'; r = $false }
)) { Check ((Test-ProblemLine $c.l) -eq (-not $c.r)) "filter-18 routine=$($c.r): $($c.l)" }

# filter-32 (0144): held Link's void-out not taken and a made actor not run yet are quiet; the near lines still count
foreach ($c in @(
    @{ l = '[hos host] coop: lift: our held Link''s own PreAbyss (the game''s void-out reaction) not taken 4 times in this hold'; r = $true }
    @{ l = '[hos host] coop: lift: our held Link''s own PreAbyss (the game''s void-out reaction) not taken: it is in P2''s hands at 1.00 -2.00 3.00'; r = $true }
    @{ l = '[hos host] coop: lift: our held Link''s own PreAbyss (the game''s void-out reaction) not taken: it is in P2''s hands (place not read)'; r = $true }
    @{ l = '[hos host] coop: puppet: P2 Carry_Pvp made (actor 0x2ade188, state 3) but not run by the game after 10000 ms: kept and waited for (not a failed create)'; r = $true }
    @{ l = '[hos host] coop: puppet: P1 Dm_Npc_Navi_Look1 made (actor 0x2ade190, state 5) but not run by the game after 10000 ms: kept and waited for (not a failed create)'; r = $true }
    @{ l = '[hos host] coop: bosses: Enemy_DungeonBoss_Dodongo: aim slot 1: owner (9.2, 73.4, -77.6), ours before (0.0, 0.0, 0.0): ours: no place: not written (it aims as its own)'; r = $true }
    @{ l = '[hos host] coop: bosses: Enemy_DungeonBoss_Dodongo: aim slot 1: owner (9.2, 73.4, -77.6), ours before (0.0, 0.0, 0.0): ours: write failed: not written (it aims as its own)'; r = $false }
    @{ l = '[hos host] coop: puppet: P1: actor 0x12 is a stray (its create timed out): deleted'; r = $false }
    @{ l = '[hos host] warning: coop: native player: P2''s real Player was made but not run by the game in 10000 ms, 3x: P2''s copy is the plain puppet until our next zone load (failure 1 of 3 this session) (the other players keep theirs)'; r = $false }
    @{ l = '[hos host] coop: lift: our held Link''s own PreAbyss (the game''s void-out reaction) not taken: something else failed'; r = $false }
)) { Check ((Test-ProblemLine $c.l) -eq (-not $c.r)) "filter-32 routine=$($c.r): $($c.l)" }

# filter-19 (0142): another release's turned-away join and the cooldown ask are quiet; the near lines still count
foreach ($c in @(
    @{ l = '[hos host] coop: multiplayer tab: the pause menu''s Multiplayer page says: Turned away: wrong protocol version'; r = $true }
    @{ l = '[hos host] coop: multiplayer tab: the join was turned away (wrong protocol version): co-op stopped, the Join rows again'; r = $true }
    @{ l = '[gst guest] warning: coop: server refused: wrong protocol version: this game and the server are different releases; run Update.bat in every kit, the host''s too'; r = $true }
    @{ l = '[gst guest] warning: coop: server refused: wrong protocol version: this game and the server are different releases; the player with the older one: close the game, start Squadala again and say yes to the update'; r = $true }
    @{ l = '[hos host] coop: save: our game''s gate refused the autosave ask (step 3, its cooldown after a save, +0x15c = 39.5): asked again every 250 ms for 6 s'; r = $true }
    @{ l = '[hos host] warning: coop: save: our game did not save within 6 s: sending our last save on disk at once'; r = $false }
)) { Check ((Test-ProblemLine $c.l) -eq (-not $c.r)) "filter-19 routine=$($c.r): $($c.l)" }

# filter-19: the seed gate's turned-away join (0.14.2 out) is quiet
foreach ($c in @(
    @{ l = '[gst guest] warning: coop: server refused: the host plays another randomizer seed than this game (or none, or this game plays one the host does not): only games on the host''s seed join'; r = $true }
    @{ l = '[gst guest] coop: multiplayer tab: the join was turned away (the host plays another randomizer seed than this game (or none, or this game plays one the host does not)): co-op stopped, the Join rows again'; r = $true }
    @{ l = '[gst guest] coop: multiplayer tab: the pause menu''s Multiplayer page says: Turned away: the host plays another randomizer seed than this game (or none, or this game plays one the host does not)'; r = $true }
    @{ l = '[gst guest] warning: coop: rando: the host plays another randomizer seed than this game could not be applied'; r = $false }
)) { Check ((Test-ProblemLine $c.l) -eq (-not $c.r)) "filter-19 seed routine=$($c.r): $($c.l)" }

# row 1216: one unreliable sample lost is by design; a reliable loss or a drop stays a problem
foreach ($c in @(
    @{ t = 'reliable 0, unreliable 1 (OBJECT_SAMPLE 1); players dropped to rejoin 0'; r = $true }
    @{ t = 'reliable 0, unreliable 3; players dropped to rejoin 0'; r = $true }
    @{ t = 'reliable 1, unreliable 0 (FLAGS 1); players dropped to rejoin 0'; r = $true }   # (filter-28: no one dropped: sends to a player already going, counted only; context)
    @{ t = 'reliable 10, unreliable 1 (FLAGS 10, OBJECT_SAMPLE 1); players dropped to rejoin 0'; r = $true }
    @{ t = 'reliable 0, unreliable 1 (OBJECT_SAMPLE 1); players dropped to rejoin 1'; r = $false }
)) { Check ((Test-ProblemLine "[hos host] coop: host: messages the server could not send: $($c.t)") -eq (-not $c.r)) "refused sends routine=$($c.r): $($c.t)" }

# filter-19: a failed or timed-out start merge keeps its last 5 output lines as context; one that ended with 0 none
$m = 0
foreach ($c in @(
    @{ end = 'ended with 1 after 900 ms (failed: it said why above)'; want = 'cdefg' }
    @{ end = 'did not end in 30000 ms (timed out) and was stopped; the game starts with the mods as they are'; want = 'cdefg' }
    @{ end = 'ended with 0 after 900 ms'; want = '' }
)) {
    $m++
    $mergeLog = New-Log "merge_log$m.txt" "7777777777777777777777777777777$m" (@('[hos host] coop: merge: Game files: not read: OoT.nup is gone') + @('a', 'b', 'c', 'd', 'e', 'f', 'g' | ForEach-Object { "[hos host] coop: merge: step $_ of the tool" }) +
        @("[hos host] coop: merge: $($c.end)", '[hos host] warning: coop: flags: could not apply'))
    $kept = @((Read-ProblemRun $mergeLog (New-MaskState) 'Testuser' 'TESTPC-01').Events.Values)
    $steps = @($kept | Where-Object { $_.Line -like '*step *' })
    # (fix-merge-game-files-unread-0152: its first line, why no game files were read, is kept beside those)
    $gf = @($kept | Where-Object { $_.Line -like '*Game files:*' })
    Check ($gf.Count -eq [int][bool]$c.want -and @($gf | Where-Object { $_.Kind -ne 'context' }).Count -eq 0) "merge '$($c.end)' keeps its Game files line"
    $got = -join @($steps | ForEach-Object { $_.Line -replace '^.*step (\w).*$', '$1' })
    Check ($got -eq $c.want -and @($steps | Where-Object { $_.Kind -ne 'context' -or $_.Count -ne 1 }).Count -eq 0) "filter-19 merge '$($c.end)' keeps '$($c.want)' (got '$got')"
}

# filter-20 (0143): by-design lines are quiet, the link and memory notes are context; the near lines still count
foreach ($c in @(
    @{ l = '[hos host] coop: ocarina heard: our game started ''NA_SE_X'' on user 0x12ab (cmd ''play''): a replay (its cell is in a puppet block): not sent'; k = '' }
    @{ l = '[hos host] coop: ocarina heard: our game started ''NA_SE_X'' on user 0x12ab (cmd ''play''): id 7 not sent (limiter)'; k = 'problem' }
    @{ l = '[hos host] coop: world: b47325837019c730 Obj_Pot: the mover put it down whole: ours not sent'; k = '' }
    @{ l = '[hos host] coop: pvp: our Link''s life 12 -> 8 (the game''s hit was not taken)'; k = '' }
    @{ l = '[hos host] coop: save: our game''s gate took the autosave ask after 3 refusals: it saves at its own next step'; k = '' }
    @{ l = '[hos host] coop: save: our game''s gate took the autosave ask (an earlier ask was still marked) after 3 refusals: it saves at its own next step'; k = '' }
    @{ l = '[hos host] coop: look: the tunic wardrobe''s step failed (bad allocation): tried again at the next step'; k = 'context' }
    @{ l = '[hos host] coop: look: the gear wardrobe''s step failed (bad allocation): tried again at the next step (said no more)'; k = 'context' }
    @{ l = '[hos host] coop: look: the look worker''s pass failed (bad allocation): tried again at the next one'; k = 'context' }
    @{ l = '[hos host] coop: look: the tunic wardrobe''s step failed (vector too long): tried again at the next step'; k = 'problem' }
    @{ l = '[hos host] coop: look: the gear wardrobe''s step failed (invalid map<K, T> key): tried again at the next step'; k = 'problem' }
    @{ l = '[hos host] warning: coop: memory: low: This PC is almost out of memory (312 MB left). The game may close: close other programs, or make the page file larger.'; k = 'context' }
    @{ l = '[hos host] warning: coop: this game''s network thread ran 812 ms late (a long load or a busy PC held it up)'; k = 'context' }
    @{ l = '[hos host] warning: coop: host: the server''s thread ran 1184 ms late (a long load or a busy PC held it up)'; k = 'context' }
    @{ l = '[hos host] warning: coop: no packets from the server for 5003 ms (round trip 40 ms, loss 0%, datagram 1392 bytes): a firewall or VPN may be dropping them'; k = 'context' }
    @{ l = '[hos host] warning: coop: connection lost; reconnecting (nothing from the server for 10000 ms, round trip 40 ms)'; k = 'context' }
    @{ l = '[hos host] coop: link ended: timeout (nothing came from the host''s server: its game closed or stood still, or the network dropped; up 754 s; last packet 30012 ms ago; path relay)'; k = 'context' }
    @{ l = '[hos host] coop: link ended: kicked (you were kicked by the server (too many refused spawns or world changes); up 61 s; last packet 12 ms ago; path direct (LAN))'; k = 'context' }
    @{ l = '[hos host] coop: link ended: left (this game stopped co-op: Leave, another Host or Join, or its exit; up 90 s; path relay)'; k = 'context' }
    @{ l = '[hos host] coop: rejoin try 2 failed: no answer to the join (the host''s server did not answer the join in time; last packet 4000 ms ago; path direct (server))'; k = 'context' }
    @{ l = '[hos host] coop: rejoin try 3 got back in'; k = '' }
    @{ l = '[hos host] warning: coop: link loop: stopped after 4 drops in 62 s (timeout)'; k = 'problem' }
    @{ l = '[hos host] warning: coop: link keeps ending: timeout, 3 times in 5 min (the lines ''coop: link ended:'' above say more)'; k = 'problem' }
    @{ l = '[hos host] warning: coop: host: player 2 left: Ann (timed out: no packets for 10 s)'; k = 'context' }
    @{ l = '[hos Presentation Thread] coop: teleport: stopped: the connection was lost'; k = 'context' }
    @{ l = '[hos Presentation Thread] coop: dungeon: our game started the event SpritTemple_Room12_OpenShutter: not sent (reconnecting): kept until we are back'; k = 'context' }
    @{ l = '[hos Presentation Thread] coop: dungeon: our event SpritTemple_Room12_OpenShutter begun while not connected: not sent (its event is over)'; k = 'context' }
    @{ l = '[hos host] coop: dungeon: our event SpritTemple_Room12_OpenShutter begun while not connected: not sent (older than 20 s)'; k = 'problem' }
    @{ l = '[hos host] coop: teleport: stopped: the new scene did not settle'; k = '' }
    @{ l = '[hos host] warning: coop: teleport: stopped: the new scene did not settle: failed'; k = 'problem' }
    @{ l = '[hos host] coop: bosses: En_Goma: the owner''s move (verb 4) was asked again 3 times, not taken'; k = 'problem' }
    @{ l = '[hos host] coop: pvp native: the client refused to send message type 542'; k = 'problem' }
    @{ l = '[hos host] warning: coop: flags: a load window open for 12 s'; k = 'problem' }
)) { Check ((Get-ProblemKind $c.l) -eq $c.k) "filter-20 kind='$($c.k)': $($c.l)" }

# filter-22 (0143): a joiner's wrong password and the router's UPnP remove answer are context; the near lines still count
$ctx22 = @(
    '[gst guest] warning: coop: server refused: wrong join password: ask the host for it, then start Join.bat again and type it',
    '[gst guest] warning: coop: server refused: wrong join password: ask the host for it, type it in the Password row and press Join again',
    '[hos host] coop: multiplayer tab: the pause menu''s Multiplayer page says: Turned away: wrong join password Ask the host for it, type it in the Password row, then Join again.',
    '[gst guest] warning: coop: server refused: this host asks for its join password on its own network too: type the password the host sent you, then join again',
    '[hos host] coop: multiplayer tab: the join was turned away (wrong join password): co-op stopped, the Join rows again',
    '[hos host] coop: multiplayer tab: the pause menu''s Multiplayer page says: Turned away: wrong join password: ask the host for it',
    '[hos host] coop: host: refused a connection, reason 6: wrong join password',
    '[hos host] coop: host: too many wrong join passwords from one address: it is turned away for 60 s',
    '[hos host] coop: multiplayer tab: host: a new join password typed: not taken: the join password is shorter than 6 characters',
    '[hos host] coop: pause tab: a new join password typed: not taken: the join password is shorter than 6 characters',
    '[hos host] coop: host: too many wrong join passwords from one Steam player: it is turned away for 60 s',
    '[hos host] coop: host: too many wrong join passwords from one relayed player: it is turned away for 60 s',
    '[hos host] coop: host: UPnP: could not remove the forward of UDP port 7777: remove it in the router''s page'
)
foreach ($l in $ctx22) { Check ((Get-ProblemKind $l) -eq 'context') "filter-22 context: $l" }
foreach ($l in @(
    '[hos host] coop: multiplayer tab: host: a new join password typed: not taken: the join password has a space; use one without',
    '[hos host] coop: pause tab: a new join password typed: not taken: the join password is longer than 128 bytes',
    '[hos host] coop: host: refused a connection, reason 7: wrong thing',
    '[hos host] coop: host: too many wrong join passwords from one address: it is turned away for 60 s (it is this PC''s own address: with a relay that is every relayed player, so new ones wait too; players already in stay)',
    '[gst guest] warning: coop: server refused: the server did not ask for the join password, so the game did not join it unencrypted'
)) { Check ((Get-ProblemKind $l) -eq 'problem') "filter-22 problem: $l" }
$s22 = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
$log22 = New-Log 'filter22_log.txt' 'ffff2222ffff2222ffff2222ffff2222' $ctx22
Check ($null -eq (New-ProblemReport @($log22) $s22 (Join-Path $tmp 'f22') '' 'Testuser' 'TESTPC-01')) 'filter-22: these lines alone make no report'

# filter-24 (0143): the router's port-taken answer and one missed UPnP renew are context
$ctx24 = @(
    '[hos host] coop: host: UPnP: could not forward UDP port 27510: the router already forwards it to another device (or to an old address of this PC). Remove that forward in the router''s page, or use another port',
    '[hos host] coop: host: UPnP: could not forward UDP port 7777: the router already forwards it to another device (or to an old address of this PC). Remove that forward in the router''s page, or use another port',
    '[hos host] coop: host: UPnP: could not renew the forward; trying again in 60 seconds'
)
$s24 = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
$i24 = 0
foreach ($l in $ctx24) {
    Check ((Get-ProblemKind $l) -eq 'context') "filter-24 context: $l"
    $i24++
    $log24 = New-Log "filter24_$($i24)_log.txt" ('a24' + $i24 + ('0' * 28)) @($l)
    Check ($null -eq (New-ProblemReport @($log24) $s24 (Join-Path $tmp "f24_$i24") '' 'Testuser' 'TESTPC-01')) "filter-24 alone makes no report: $l"
}
$log24 = New-Log 'filter24_real_log.txt' 'bbbb2424bbbb2424bbbb2424bbbb2424' ($ctx24 + '[hos host] coop: host: refused a connection, reason 7: wrong thing')
$r24 = New-ProblemReport @($log24) $s24 (Join-Path $tmp 'f24real') '' 'Testuser' 'TESTPC-01'
Check ($null -ne $r24) 'filter-24: a real problem beside them makes a report'

# filter-25 (0144): the form gauge's self-heal note is routine, a knock replaced from the same address is context
$heal25 = '[hos host] coop: enemy form: form gauge: the containers are stuck (gauge 12 of 48, shown 12 of 48, a form on): the game''s refresh asked'
$knock25 = '[hos host] coop: host: refused a connection, reason 9: Mido''s knock was replaced by a new one from the same address'
Check ((Get-ProblemKind $heal25) -eq '') 'filter-25: the form gauge self-heal note is routine'
Check ((Get-ProblemKind $knock25) -eq 'context') 'filter-25: a replaced knock is context'
foreach ($l in @(
    '[hos host] warning: coop: enemy form: form gauge: STILL FOUGHT: 3 refreshes (another intake takes the pair)',
    '[hos host] coop: host: refused a connection, reason 9: the host did not like it'
)) { Check ((Get-ProblemKind $l) -eq 'problem') "filter-25 problem: $l" }
$s25 = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
$log25 = New-Log 'filter25_log.txt' 'cccc2525cccc2525cccc2525cccc2525' @($heal25, $knock25)
Check ($null -eq (New-ProblemReport @($log25) $s25 (Join-Path $tmp 'f25') '' 'Testuser' 'TESTPC-01')) 'filter-25: these lines alone make no report'

# filter-25 rows 1229, 1220: the relay's direct-way fallback is context, the video-memory refusal is routine; the lines
# that say why at their end keep 700 chars
$relay25 = '[hos host] coop: host: relay: a guest asked for the direct way: not taken, they come through the relay'
$lc25 = '[hos host] coop: multiplayer tab: local co-op: launcher: 0 started, 0 ran already, 1 did not start; restart asked [], restarted [], lost [], not refit []: '
$why25 = 'Local co-op: 2 games need about 4 GB of video memory each; this PC''s NVIDIA GeForce RTX 2060 has 6 GB. Play with fewer players on this PC, or online with a second PC.'
Check ((Get-ProblemKind $relay25) -eq 'context') 'filter-25: the relay fallback is context'
Check ((Get-ProblemKind ($lc25 + $why25)) -eq '') 'filter-25: the video-memory refusal is routine'
foreach ($l in @(
    ($lc25 + 'Player 2''s game did not start: access denied'),
    ($lc25 + $why25 + ' Game 2 closed at its start.'),
    ($lc25.Replace('lost []', 'lost [2]') + $why25)
)) { Check ((Get-ProblemKind $l) -eq 'problem') "filter-25 problem: $l" }
$s25r = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
$log25r = New-Log 'filter25r_log.txt' 'dddd2525dddd2525dddd2525dddd2525' @($relay25, ($lc25 + $why25))
Check ($null -eq (New-ProblemReport @($log25r) $s25r (Join-Path $tmp 'f25r') '' 'Testuser' 'TESTPC-01')) 'filter-25: the relay and video-memory lines alone make no report'
$cuts25 = @('coop: mods: randomizer: the game reads it, failed: ', 'coop: hearts: save check: refused: ', 'coop: lift: Pot has no Liftable, refused: ')
$long25 = New-Log 'filter25_cut_log.txt' 'eeee2525eeee2525eeee2525eeee2525' @($cuts25 | ForEach-Object { '[hos host] warning: ' + $_ + ('z' * 900) })
$longLines25 = @((Read-ProblemRun $long25 (New-MaskState) 'Testuser' 'TESTPC-01').Events.Values | ForEach-Object { $_.Line })
Check ($longLines25.Count -eq 3 -and @($longLines25 | Where-Object { $_.Length -eq 700 }).Count -eq 3) 'filter-25: randomizer, heart check and Liftable lines keep 700 chars'

# filter-35 (0144): the Game Mode (Steam Deck) advice of the local co-op launcher is routine
$lc35 = '[hos host] coop: multiplayer tab: local co-op: launcher: 0 started, 0 ran already, 1 did not start; restart asked [], restarted [], lost [], not refit []: '
$why35 = 'Local co-op on one Steam Deck needs Desktop Mode (or a docked screen in Desktop Mode): Game Mode shows one game window at a time.'
Check ((Get-ProblemKind ($lc35 + $why35)) -eq '') 'filter-35: the Desktop Mode advice is routine'
Check ((Get-ProblemKind ($lc35.Replace('not refit []', 'not refit [1]') + $why35)) -eq '') 'filter-35: the Desktop Mode advice with not refit [1] is routine'
foreach ($l in @(($lc35.Replace('lost []', 'lost [2]') + $why35), ($lc35 + 'python3 was not found'), ($lc35 + 'Squadala''s program was not found'), ($lc35 + $why35 + ' More.'))) { Check ((Get-ProblemKind $l) -eq 'problem') "filter-35 problem: $l" }

# filter-23 (0143): a map change event refused on purpose (under a menu, on the way to the title) is context
$ctx23 = @(
    '[hos ModuleSystemWorker2] coop: pause world: the map change event Dm_SY_BancChangeGo is refused while the world runs under a menu (not kept here: it goes only if its asker asks again; said 8 times at most)',
    '[hos ModuleSystemWorker2] coop: scene flow: the map change event Dm_SY_BancChangeGo is refused: the way back to the title has pressed Title Screen (said 8 times at most)',
    '[hos BaseProcExecutor3] coop: cutscene: our game started Dm_InsideGanonCastle_0190: not sent (a part of a gift scene (its setting gives the gift): joined alone it spends the gift here without it)',
    '[hos BaseProcExecutor3] coop: cutscene: our game started Dm_InsideGanonCastle_0190: not sent (the game has no event setting of that name)',
    '[hos BaseProcExecutor3] coop: cutscene: our game started Dm_InsideGanonCastle_0190: not sent (it turns a room of each game''s own (the held flags bring it))'
)
foreach ($l in $ctx23) { Check ((Get-ProblemKind $l) -eq 'context') "filter-23 context: $l" }
Check ((Get-ProblemKind '[hos BaseProcExecutor3] coop: cutscene: our game started Dm_InsideGanonCastle_0190: not sent (another reason)') -eq 'problem') 'filter-23: an unknown not-sent reason still counts'
$s23 = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
$log23 = New-Log 'filter23_log.txt' 'ffff2323ffff2323ffff2323ffff2323' $ctx23
Check ($null -eq (New-ProblemReport @($log23) $s23 (Join-Path $tmp 'f23') '' 'Testuser' 'TESTPC-01')) 'filter-23: these lines alone make no report'

# filter-10: a session last written before the kit's install time is an earlier kit's game: not read, known from now on
$oldLog = New-Log 'older_log.txt' 'aaaa0000aaaa0000aaaa0000aaaa0000' @('[hos host] coop: net: CRASH: exception 0xc0000005 at longshot.exe+0xf9f3dae')
$newLog = New-Log 'newer_log.txt' 'bbbb0000bbbb0000bbbb0000bbbb0000' @('[hos host] coop: flags: could not apply a flag of this kit')
(Get-Item -LiteralPath $oldLog).LastWriteTimeUtc = [datetime]::UtcNow.AddDays(-3)
$inst = [datetime]::UtcNow.AddDays(-1)
$oState = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
$oRep = New-ProblemReport @($oldLog, $newLog) $oState (Join-Path $tmp 'older') 'Squadala! 0.14.1' 'Testuser' 'TESTPC-01' $null $inst
Check ($null -ne $oRep -and $oRep.Count -eq 1) 'older session: only the newer log gives a problem'
$oz = [System.IO.Compression.ZipFile]::OpenRead($oRep.Zip)
try { $oe = New-Object System.IO.StreamReader($oz.GetEntry('problem-report.txt').Open()); try { $oText = $oe.ReadToEnd() } finally { $oe.Dispose() } } finally { $oz.Dispose() }
Check ($oText -match '1 older session\(s\) of an earlier kit not sent' -and $oText -notmatch 'CRASH|0xc0000005' -and $oText -match 'could not apply') 'the header counts 1 older session, its CRASH line is not in the report'
Check ($oState.runs -contains 'aaaa0000aaaa0000aaaa0000aaaa0000' -and $oState.runs -contains 'bbbb0000bbbb0000bbbb0000bbbb0000') 'both sessions are known after it'
Check ($null -eq (New-ProblemReport @($oldLog, $newLog) $oState (Join-Path $tmp 'older') '' 'Testuser' 'TESTPC-01' $null $inst)) 'a second run reads neither again'
$nState = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
$nRep = New-ProblemReport @($oldLog, $newLog) $nState (Join-Path $tmp 'older2') '' 'Testuser' 'TESTPC-01'
Check ($null -ne $nRep -and $nRep.Count -ge 2) 'no install time known: both read as before'
$onlyState = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
Check ($null -eq (New-ProblemReport @($oldLog) $onlyState (Join-Path $tmp 'older3') '' 'Testuser' 'TESTPC-01' $null $inst) -and -not (Test-Path (Join-Path $tmp 'older3'))) 'only older sessions: no report is made'
Check ($onlyState.runs -contains 'aaaa0000aaaa0000aaaa0000aaaa0000') 'the only-older session is known from now on'

# 0142 (session-version): each session names its module (the 'coop: build <v>, protocol <n>' start line); the header says
# 'Kit at send'; a log with no such line says so; a session last written before the install time is not read, counted older
$mA = New-Log 'mod_a_log.txt' 'cccc0000cccc0000cccc0000cccc0000' @('[hos host] coop: build v0.14.0, protocol 21', '[hos host] coop: flags: could not apply a flag of mod A')
$mB = New-Log 'mod_b_log.txt' 'dddd0000dddd0000dddd0000dddd0000' @('[hos host] coop: flags: could not apply a flag of mod B')
$mOld = New-Log 'mod_old_log.txt' 'eeee0000eeee0000eeee0000eeee0000' @('[hos host] coop: build v0.13.6, protocol 20', '[hos host] coop: flags: could not apply a flag of mod OLD')
(Get-Item -LiteralPath $mOld).LastWriteTimeUtc = [datetime]::UtcNow.AddDays(-3)
$mState = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
$mRep = New-ProblemReport @($mOld, $mA, $mB) $mState (Join-Path $tmp 'modver') 'kit: Squadala-v0.14.1' 'Testuser' 'TESTPC-01' $null $inst
$mz = [System.IO.Compression.ZipFile]::OpenRead($mRep.Zip)
try { $me = New-Object System.IO.StreamReader($mz.GetEntry('problem-report.txt').Open()); try { $mText = $me.ReadToEnd() } finally { $me.Dispose() } } finally { $mz.Dispose() }
Check ($mText -match '(?m)^Kit at send: kit: Squadala-v0\.14\.1\r?$' -and $mText -notmatch '(?m)^Kit: ') 'header: Kit at send'
Check ($mText -match '(?m)^Session 1: module v0\.14\.0 \(protocol 21\)\r?$') 'session with the version line names its module'
Check ($mText -match '(?m)^Session 2: module version not in the log\r?$') 'session without the line says so'
Check ($mText -match '1 older session\(s\) of an earlier kit not sent' -and $mText -notmatch 'v0\.13\.6|mod OLD' -and $mText -notmatch 'Session 3') 'the pre-install session is not read, only counted'
$mMid = $mText.IndexOf('Session 1:'); $mFirst = $mText.IndexOf('1x ')
Check ($mMid -gt 0 -and $mFirst -gt $mMid) 'the session lines are above the problem lines'
$hostile = New-Log 'mod_host_log.txt' 'ffff0000ffff0000ffff0000ffff0000' @('[hos host] coop: build v1.0 <b>evil</b>, protocol 9', '[hos host] coop: build v0.14.0-3-gabc123, protocol 25', '[hos host] coop: flags: could not apply a flag of mod H')
$hRun = Read-ProblemRun $hostile (New-MaskState) 'Testuser' 'TESTPC-01'
Check ($hRun.Module -eq 'v0.14.0-3-gabc123 (protocol 25)') 'only a clean version/protocol start line is taken'
# 0144: the hookshot module writes 'coop: build hookshot v0.14.3, protocol 26' (a name word before the version)
$hsLog = New-Log 'mod_hs_log.txt' '99990000999900009999000099990000' @('[hos host] coop: build hookshot v0.14.3, protocol 26', '[hos host] coop: flags: could not apply a flag of mod HS')
Check ((Read-ProblemRun $hsLog (New-MaskState) 'Testuser' 'TESTPC-01').Module -eq 'v0.14.3 (protocol 26)') 'hookshot-named start line: the version is taken'
$hsLog2 = New-Log 'mod_hs2_log.txt' '88880000888800008888000088880000' @('[hos host] coop: build hookshot v0.14.2-524-g3c128043a, protocol 26', '[hos host] coop: flags: could not apply a flag of mod HS2')
Check ((Read-ProblemRun $hsLog2 (New-MaskState) 'Testuser' 'TESTPC-01').Module -eq 'v0.14.2-524-g3c128043a (protocol 26)') 'hookshot-named start line with a git-describe tail'

# 0142: install time = the later of VERSION.txt and the newest previous\<version>\ (an older updater kept the zip's time)
$ik = Join-Path $tmp 'instkit'
New-Item -ItemType Directory -Force -Path (Join-Path $ik 'previous\v0.14.0'), (Join-Path $ik 'previous\v0.14.1.part') | Out-Null
Set-Content -LiteralPath (Join-Path $ik 'VERSION.txt') -Value 'kit: x'
$packed = [datetime]::UtcNow.AddHours(-9); $updated = [datetime]::UtcNow.AddHours(-2)
(Get-Item -LiteralPath (Join-Path $ik 'VERSION.txt')).LastWriteTimeUtc = $packed
(Get-Item -LiteralPath (Join-Path $ik 'previous\v0.14.0')).LastWriteTimeUtc = $updated
Check ([Math]::Abs(((Get-ProblemInstalled $ik) - $updated).TotalSeconds) -lt 2) 'install time: the previous\ folder stamped by the update; a .part folder does not count'
Remove-Item -LiteralPath (Join-Path $ik 'previous') -Recurse -Force
Check ([Math]::Abs(((Get-ProblemInstalled $ik) - $packed).TotalSeconds) -lt 2) 'install time: VERSION.txt with no previous\ folder'
Check ($null -eq (Get-ProblemInstalled (Join-Path $tmp 'nokit'))) 'install time unknown with no VERSION.txt'

# 0142: a CRASH line keeps up to 2000 chars, any other line is cut at 300
$lgLong = New-Log 'longshot_log.long.txt' '66666666666666666666666666666666' @(('[hos host] CRASH: host backtrace: ' + ((1..60 | ForEach-Object { 'longshot-game+0x{0:x}' -f (4096 + $_ * 16) }) -join ' ').Substring(0, 900)), ('[hos host] warning: coop: puppet: refused ' + ('x' * 900)), '[hos host] CRASH: access violation at 0x1234')
$lgLines = @((Read-ProblemRun $lgLong (New-MaskState) 'Testuser' 'TESTPC-01').Events.Values | ForEach-Object { $_.Line })
Check (@($lgLines | Where-Object { $_ -like '*CRASH: host backtrace*' -and $_.Length -eq 934 }).Count -eq 1) 'a 900-char CRASH line comes out whole'
Check (@($lgLines | Where-Object { $_ -like '*refused xxx*' -and $_.Length -eq 300 }).Count -eq 1) 'a 900-char other line is cut at 300'
Check ($lgLines -contains '[hos host] CRASH: access violation at 0x1234') 'a short CRASH line is unchanged'
# (tooling-report-lines-uncut-0143, row 1098: the merge's and the look's lines keep their path: 700 chars)
$mlLog = New-Log 'longshot_log.merge.txt' '99999999999999999999999999999999' @(
    ('[hos host] warning: coop: merge: could not open the pack''s table, failed: ' + ('x' * 900)),
    ('[hos host] warning: coop: look: the look worker''s pass failed: ' + ('y' * 900)))
$mlLines = @((Read-ProblemRun $mlLog (New-MaskState) 'Testuser' 'TESTPC-01').Events.Values | ForEach-Object { $_.Line })
Check ($mlLines.Count -eq 2 -and @($mlLines | Where-Object { $_.Length -eq 700 }).Count -eq 2) 'coop: merge: and coop: look: lines keep 700 chars'
Check (-not (Test-ProblemHasAddress 'guest_memory: x3 0x100002d000 "Talk.buil" 0000')) 'a game file''s name in a crash record is no host name'

# (row 2422: the flags' load window lines keep their end: reader misses, step, scene)
$lwLog = New-Log 'longshot_log.window.txt' '99999999999999999999999999999998' @(
    "[hos Presentation Thread] warning: coop: flags: a load window open for 300 s (held by no Link of ours read: a load, or a cutscene that takes our Link away; title menu up: no): our own flag changes are not sent while it lasts (held 300.0 s of it in 1 stretch(es), 0 s of it at the title; reader misses since the last line 359 (last at: the player actor's address); scene spot00)",
    "[hos Presentation Thread] info: coop: flags: a load window open for 300 s: its hold of our own flag changes ended 280 s in (no Link of ours read: a load, or a cutscene that takes our Link away); our Link is read, they are sent now (held 280.0 s of it in 41 stretch(es), 0 s of it at the title; reader misses since the last line 359 (last at: the player actor's address); scene spot00)")
$lwLines = @((Read-ProblemRun $lwLog (New-MaskState) 'Testuser' 'TESTPC-01').Events.Values | ForEach-Object { $_.Line })
Check (@($lwLines | Where-Object { $_.Length -gt 300 -and $_.EndsWith('scene spot00)') }).Count -eq @($lwLines).Count -and @($lwLines).Count -ge 1) 'a long load window line keeps its scene end'
Check ((Get-ProblemLineCut "[hos Presentation Thread] info: coop: flags: a load window open for 300 s: its hold of our own flag changes ended 280 s in (no Link of ours read: a load, or a cutscene that takes our Link away); our Link is read, they are sent now (held 280.0 s of it in 41 stretch(es), 0 s of it at the title; reader misses since the last line 359 (last at: the player actor's address); scene spot00)") -eq 700) 'the info form of the load window line keeps 700 chars'

# crash-context: a run that ended in a CRASH record brings its last 30 coop: lines before the CRASH line, masked, one heading
function Read-ReportZip([string]$Zip) {
    $z = [System.IO.Compression.ZipFile]::OpenRead($Zip)
    try { $r = New-Object System.IO.StreamReader($z.GetEntry('problem-report.txt').Open()); try { $r.ReadToEnd() } finally { $r.Dispose() } } finally { $z.Dispose() }
}
$ctLines = @(1..40 | ForEach-Object { "[hos host] coop: menu: step $_ end" }) + @(
    '[hos host] coop: host: player 2 joined: Mido', '[hos host] fs: not a coop line',
    '[hos host] coop: pause tab: back to the title with Mido at 203.0.113.9:27510',
    '[hos host] CRASH: exception 0xc0000005 (read 0x150) at longshot.exe+0x1a2b3c',
    '[hos host] coop: menu: after the crash')
$ctLog = New-Log 'crash_context.txt' 'cccc0000cccc0000cccc0000cccc0000' $ctLines
$ctTails = New-Object 'System.Collections.Generic.List[string]'
$ctRep = New-ProblemReport @($ctLog) @{ choice = 'on'; runs = @(); sent = [ordered]@{} } (Join-Path $tmp 'ct') '' 'Testuser' 'TESTPC-01' $null $null $ctTails
$ct = Read-ReportZip $ctRep.Zip
Check ($ctRep.Count -eq 1 -and @([regex]::Matches($ct, 'Before the crash')).Count -eq 1) 'a crashed run: one heading, its lines not counted'
Check (@($ctTails | Where-Object { $_ -like '  *coop:*' }).Count -eq 30 -and $ct -match 'step 13 end' -and $ct -notmatch 'step 12 end') 'the last 30 coop: lines'
Check ($ct -match 'back to the title with <name> at <public-1>' -and $ct -notmatch 'Mido|203\.0\.113' -and $ct -notmatch 'after the crash|not a coop line') 'masked; only coop: lines before the CRASH line'
$noCrash = New-Log 'no_crash.txt' 'dddd0000dddd0000dddd0000dddd0000' @('[hos host] coop: menu: open', '[hos host] warning: coop: flags: could not apply')
$ncRep = New-ProblemReport @($noCrash) @{ choice = 'on'; runs = @(); sent = [ordered]@{} } (Join-Path $tmp 'nc') '' 'Testuser' 'TESTPC-01'
Check ((Read-ReportZip $ncRep.Zip) -notmatch 'Before the crash|menu: open') 'a run with no crash brings no lines'
# a crash seen before makes no report, its lines are still handed to the sender
$again = New-Log 'crash_again.txt' 'eeee0000eeee0000eeee0000eeee0000' $ctLines
$seen = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
[void](New-ProblemReport @($ctLog) $seen (Join-Path $tmp 'seen') '' 'Testuser' 'TESTPC-01')
$againTails = New-Object 'System.Collections.Generic.List[string]'
Check ($null -eq (New-ProblemReport @($again) $seen (Join-Path $tmp 'seen') '' 'Testuser' 'TESTPC-01' $null $null $againTails) -and $againTails.Count -eq 32) 'a crash seen before: no report, the lines kept for the record'

# fix-crash-line-never-deduped-0152 (report 2197 came without its "CRASH: exception" line): a crash is known by where it
# stopped; one not reported before brings all its lines, one reported before makes no report (as the Linux kit)
function New-CrashLog([int]$N, [string]$Off = '0x12d53c0', [string]$Read = '0x10', [string[]]$More = @()) {
    New-Log "cr0152_$N.txt" ('{0:d32}' -f $N) ($More + @(
        "[hos Presentation Thread] CRASH: exception 0xc0000005 (read $Read, guest 0xfffff00000000010) at hookshot_coop.dll+$Off",
        '[hos Presentation Thread] CRASH: host backtrace: hookshot_coop.dll+0x12d53c0 longshot-game.exe+0x3e47b11',
        "[hos Presentation Thread] CRASH: thread Presentation Thread, sp $Read",
        '[hos Presentation Thread] CRASH:   x0  0000000000000001  x1  0000000000000002',
        '[hos Presentation Thread] CRASH: guest backtrace: lr 0x80547f7c 0x805904b8 0'))
}
function New-CrashReport([string[]]$Logs, [switch]$HasCrash) {
    $r = New-ProblemReport $Logs $script:crState (Join-Path $tmp 'cr0152') '' 'Testuser' 'TESTPC-01' -HasCrash:$HasCrash
    if ($null -eq $r) { return $null }
    @{ Count = $r.Count; Text = (Read-ReportZip $r.Zip) }
}
$crState = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
foreach ($e in (Read-ProblemRun (New-CrashLog 1) (New-MaskState) 'Testuser' 'TESTPC-01').Events.Values) { $crState.sent[(Get-ProblemFingerprint $e.Line)] = '2026-12-01' }
$cr = New-CrashReport @(New-CrashLog 2)
Check ($cr.Count -eq 4 -and $cr.Text -match 'read 0x10, guest 0xfffff00000000010\) at hookshot_coop\.dll\+0x12d53c0') '0152: prints an older kit kept hide no crash line'
Check ($null -eq (New-CrashReport @(New-CrashLog 3 '0x12d53c0' '0x7f0012345678'))) '0152: the same place again: no report'
$cr = New-CrashReport @(New-CrashLog 4 '0x12d5400')
Check ($cr.Count -eq 4 -and $cr.Text -match '\+0x12d5400' -and $cr.Text -match 'guest backtrace' -and $cr.Text -match 'thread Presentation') '0152: another place: every line of it'
$cr = New-CrashReport @(New-CrashLog 5 '0x12d5400' '0x20' @('[hos host] warning: coop: flags: could not apply'))
Check ($cr.Count -eq 1 -and $cr.Text -match '\(read 0x20,') '0152: a known crash goes with a new problem, not counted'
$cr = New-CrashReport @(New-CrashLog 6 '0x12d5400' '0x30') -HasCrash
Check ($cr.Count -eq 0 -and $cr.Text -match '\(read 0x30,') '0152: a known crash goes with its new record'
$cr = New-CrashReport @((New-CrashLog 7 '0x77'), (New-CrashLog 8 '0x99'), (New-CrashLog 9 '0x77' '0x44'))
Check ($cr.Count -eq 8 -and $cr.Text -match '2x \[hos Presentation Thread\] CRASH: exception .*\+0x77' -and $cr.Text -match '1x \[hos Presentation Thread\] CRASH: exception .*\+0x99') '0152: two crashes in one report, both whole'
$crKey = { param($h, $t) Get-ProblemCrashKey @("[hos a] CRASH: $h", "[hos a] CRASH: host backtrace: $t") }
$crAbort = 'abort() on thread ModuleSystemWorker{0} at ucrtbase.dll+0x7a: the process ends here'
$crTrace = 'ntdll.dll+0x1 ucrtbase.dll+0x7a hookshot_coop.dll+0x{0} longshot-game.exe+0x7'
Check ((& $crKey ($crAbort -f 3) ($crTrace -f 5)) -eq (& $crKey ($crAbort -f 5) ($crTrace -f 5))) '0152: abort() from one caller is one crash'
Check ((& $crKey ($crAbort -f 3) ($crTrace -f 5)) -ne (& $crKey ($crAbort -f 3) ($crTrace -f 6))) '0152: abort() from another caller is another'
Check ((Get-ProblemKind '[hos host] CRASH: exception 0xc0000005 (read 0) at /home/x/.local/share/squadala/s/longshot-game+0x12') -eq 'problem') '0152: no routine rule takes a CRASH line'
Check ((Get-ProblemKind '[hos host] CRASH: [x1+00000] 00 11') -eq '' -and (Get-ProblemKind '[hos host] coop: samples: 3.0 written/s, 0 refused/s') -eq '') '0152: dumps and rates stay routine'

# tooling-crash-record-boss-brains-0144 (row 1313): every boss brain line before the crash (the newest 60) goes with the
# last 30 coop: lines, each once, in the log's order; other boss lines do not
$brLines = @(100..169 | ForEach-Object { "[hos host] coop: bosses: Enemy_Peahat: a copy's brain verb is $_, the owner's 3 (own sets skipped 0, started 0)" }) + @(
    '[hos host] coop: bosses: Enemy_Guay: a copy''s brain verb is 0, the owner''s 18 (own sets skipped 0, started 1)',
    '[hos host] coop: bosses: Enemy_Guay: brain verb 18 put back 3 times, refused: left until the owner''s next state',
    '[hos host] coop: bosses: Enemy_Guay: action stream: copy 2 verb 4') + @(1..40 | ForEach-Object { "[hos host] coop: menu: step $_ end" }) + @(
    '[hos host] coop: bosses: Enemy_Guay: a copy''s brain verb is 12, the owner''s 18 (own sets skipped 2, started 1)',
    '[hos host] CRASH: exception 0xc0000005 (read 0x1f) at longshot.exe+0x1a2b3c',
    '[hos host] coop: bosses: Enemy_Guay: a copy''s brain verb is 44, the owner''s 18 (after)')
$brTail = @((Read-ProblemRun (New-Log 'crash_brain.txt' 'acac0000acac0000acac0000acac0000' $brLines) (New-MaskState) 'Testuser' 'TESTPC-01').CrashTail)
Check ($brTail.Count -eq 89 -and $brTail[-32] -like "*brain verb is 0, the owner's 18*" -and $brTail[-31] -like '*put back 3 times, refused*' -and $brTail[-30] -like '*step 12 end' -and $brTail[-1] -like '*brain verb is 12,*') 'the boss brain lines before the crash, then the last 30, each once in order'
Check ($brTail[0] -like '*brain verb is 113,*' -and -not ($brTail -match 'brain verb is 112,|action stream|\(after\)')) 'the newest 60 brain lines; no other boss line, none after the crash'

# fix-crash-gohma-fight-update-0152: the boss aim lines (whom a boss was set at, its refills, a target that was gone) go too
$aimLines = @('[hos host] coop: boss aim: Enemy_DungeonBoss_Gohma goes at P1 (nearest, 4.0 m)',
    '[hos host] coop: boss aim: refill: link bound, now put in slot 0',
    '[hos host] coop: boss aim: P1''s copy is gone (its record names it no more): no boss is set at it',
    '[hos host] coop: boss aim: Enemy_DungeonBoss_Gohma slot 0 = ours') + @(1..40 | ForEach-Object { "[hos host] coop: menu: step $_ end" }) + @(
    '[hos host] CRASH: exception 0xc0000005 (read 0x1f) at longshot.exe+0x1a2b3c')
$aimTail = @((Read-ProblemRun (New-Log 'crash_aim.txt' 'acad0000acad0000acad0000acad0000' $aimLines) (New-MaskState) 'Testuser' 'TESTPC-01').CrashTail)
Check ($aimTail.Count -eq 33 -and $aimTail[0] -like '*goes at P1*' -and $aimTail[1] -like '*refill: link bound*' -and $aimTail[2] -like '*copy is gone*') 'the boss aim lines before the crash go with the last 30'

# tooling-problem-mem-lines-0144 (rca-crash-boot-guest-window-0144): Longshot's own commit-limit lines ("mem: commit of .. failed
# (error 1455)", "mem: Windows is out of memory", "still refused after 5 s at the commit limit") are problem lines (they have no
# "coop:"), masked of the user and PC name, and go with a crash's lines (the newest 10) before the coop: lines
$memLines = @('[hos host] coop: menu: open', '[hos host] mem: commit of 0x10000 bytes at 0x83bb7000 failed (error 1455): C:\Users\Testuser\kit\longshot-game.exe on TESTPC-01',
    '[hos host] mem: Windows is out of memory: the commit limit (RAM + page file) is used up', '[hos host] mem: write at 0x83bb7000 still refused after 5 s at the commit limit',
    '[hos host] mem: commit_free=900 ours=1') + @(1..40 | ForEach-Object { "[hos host] coop: menu: step $_ end" }) + @(
    '[hos host] CRASH: exception 0xc0000005 (write 0x83bb7000) at longshot.exe+0x1a2b3c')
$memRun = Read-ProblemRun (New-Log 'mem_lines.txt' 'bcbc0000bcbc0000bcbc0000bcbc0000' $memLines) (New-MaskState) 'Testuser' 'TESTPC-01'
$memText = (@($memRun.Events.Values | ForEach-Object { $_.Line }) -join "`n")
Check ($memText -match 'mem: commit of .* failed \(error 1455\)' -and $memText -match 'Windows is out of memory' -and $memText -match 'still refused after 5 s at the commit limit' -and $memText -notmatch 'commit_free') 'the commit-limit mem: lines are problem lines'
Check ($memText -notmatch 'Testuser|TESTPC' -and $memText -match '<user>' -and $memText -match '<pc>') 'the commit-limit lines are masked of the user and the PC name'
$memTailText = @($memRun.CrashTail) -join "`n"
Check ($memTailText -match 'mem: commit of' -and $memTailText -match 'out of memory' -and $memTailText -match 'still refused' -and $memTailText -notmatch 'Testuser|TESTPC|commit_free' -and @($memRun.CrashTail).Count -eq 33) 'the crash tail brings the mem: commit lines (masked), before the coop: lines'

# fix-crash-record-fatal-text-0144: the start's switched ExeFS patch lines go with a crashed run's lines, first, in order
$exLines = @('[hos host] mods: OoT Character Select: its ExeFS patches are on at this start (built in behind a switch)',
    '[hos host] mods: ExeFS patches: 1 of 1 switched mods on; 12 bytes of the game''s data set to match') + @(1..40 | ForEach-Object { "[hos host] coop: menu: step $_ end" }) + @(
    '[hos host] CRASH: exception 0xc0000005 (read 0x1f) at longshot.exe+0x1a2b3c',
    '[hos host] mods: Late Mod: its ExeFS patches are off at this start (built in behind a switch)')
$exTail = @((Read-ProblemRun (New-Log 'crash_exefs.txt' 'aeae0000aeae0000aeae0000aeae0000' $exLines) (New-MaskState) 'Testuser' 'TESTPC-01').CrashTail)
Check ($exTail.Count -eq 32 -and $exTail[0] -like '*OoT Character Select: its ExeFS patches are on at this start*' -and $exTail[1] -like '*1 of 1 switched mods on*' -and $exTail[2] -like '*step 11 end') 'the switched ExeFS patch lines, then the last 30 coop: lines'
Check (-not ($exTail -match 'Late Mod')) 'no switch line after the crash'

$bare = New-Log 'crash_bare.txt' 'ffff0000ffff0000ffff0000ffff0000' @('[hos host] CRASH: exception 0xc0000005')
$short = New-Log 'crash_short.txt' 'abab0000abab0000abab0000abab0000' @(
    '[hos host] coop: multiplayer tab: join_lan: joining Saria''s game on this network (5 ms after the start)',
    '[hos host] CRASH: exception 0x80000003')
$shTails = New-Object 'System.Collections.Generic.List[string]'
$shRep = New-ProblemReport @((Join-Path $tmp 'missing.txt'), $bare) @{ choice = 'on'; runs = @(); sent = [ordered]@{} } (Join-Path $tmp 'sh') '' 'Testuser' 'TESTPC-01' $null $null $shTails
Check ((Read-ReportZip $shRep.Zip) -notmatch 'Before the crash' -and $shTails.Count -eq 0) 'no log, or no coop: line before the crash: no heading'
[void](New-ProblemReport @($short) @{ choice = 'on'; runs = @(); sent = [ordered]@{} } (Join-Path $tmp 'sh2') '' 'Testuser' 'TESTPC-01' $null $null $shTails)
Check ($shTails.Count -eq 3 -and $shTails[2] -like '*joining <name>''s game*') 'a short log: its one line, the LAN host''s name masked'

# filter-26 (0144): a kept enemy form not taken again, a stun look never shown and a dropped kept hit are designed notes
$ctx26 = @(
    '[hos Presentation Thread] coop: enemy form: not taken again: no load followed the end (Enemy_Stalchild, after the form''s actor went)',
    '[hos Presentation Thread] coop: enemy form: not taken again: no load followed the end (Enemy_Freezard, after an event)',
    '[hos Presentation Thread] coop: enemy form: not taken again: the re-take was refused (Enemy_Stalchild, after a loading zone)',
    '[hos Presentation Thread] coop: enemy form: not taken again: forms are off',
    '[hos sead::MainThread] coop: pvp stun: P1''s copy never showed the stun pose in 2000 ms (last no shown body): no boomerang stun look (refused, or the shown body never played it)',
    '[hos Presentation Thread] coop: objects: share a hit for our enemy that was not here was lost (1 from player 2)'
)
foreach ($l in $ctx26) { Check ((Get-ProblemKind $l) -eq 'context') "filter-26 context: $l" }
foreach ($l in @(
    '[hos host] coop: enemy form: the start was refused',
    '[hos host] coop: pvp native: the client refused the hit',
    '[hos host] coop: objects: share damage to our enemy was lost'
)) { Check ((Get-ProblemKind $l) -eq 'problem') "filter-26 problem: $l" }
$s26 = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
$log26 = New-Log 'filter26_log.txt' 'abcd2626abcd2626abcd2626abcd2626' $ctx26
Check ($null -eq (New-ProblemReport @($log26) $s26 (Join-Path $tmp 'f26') '' 'Testuser' 'TESTPC-01')) 'filter-26: these lines alone make no report'
$log26r = New-Log 'filter26_real_log.txt' 'abce2626abce2626abce2626abce2626' ($ctx26 + '[hos host] coop: enemy form: the start was refused')
$r26 = New-ProblemReport @($log26r) $s26 (Join-Path $tmp 'f26real') '' 'Testuser' 'TESTPC-01'
Check ($null -ne $r26 -and (Read-ReportZip $r26.Zip) -match 'not taken again: no load followed' -and (Read-ReportZip $r26.Zip) -match 'never showed the stun pose' -and (Read-ReportZip $r26.Zip) -match 'enemy that was not here was lost') 'filter-26: beside a real problem they stay in the text'

# fix-pack-make-crash-0144: the failed pack make's kept lines (puppet-pack.ps1 Save-SquadalaPackFailTail) go into a report
# that has the game's 'no puppet pack' line, masked, under their heading; never into one without it, never counted.
$packFail = Join-Path $tmp 'pack-make-failed.txt'
[System.IO.File]::WriteAllText($packFail, "why: the make crashed (0xC0000409, fail-fast: its Python or a native part stopped itself)`r`nmake.err (last 1 lines):`r`n  File ""C:\Users\Testuser\Squadala\tools\puppet_pack\bfres.py"", line 120 in read`r`n")
$sPk = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
$logPk = New-Log 'pack_log.txt' 'abcf3030abcf3030abcf3030abcf3030' @('[hos host] coop: look: no puppet pack at <profile>/mods/coop-puppet (Longshot 4): no such folder; the kit''s start said: the make failed: it crashed (0xC0000409, fail-fast)')
$rPk = New-ProblemReport @($logPk) $sPk (Join-Path $tmp 'pk') '' 'Testuser' 'TESTPC-01' -PackTailFile $packFail
$tPk = if ($rPk) { Read-ReportZip $rPk.Zip } else { '' }
Check ($null -ne $rPk -and $rPk.Count -eq 1 -and $tPk.Contains($script:ProblemPackTailHeading) -and $tPk -match 'bfres\.py", line 120 in read' -and $tPk -notmatch 'Testuser') "pack tail: a 'no puppet pack' report carries the make's own last lines, masked, not counted [$tPk]"
$sPk2 = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
$logPk2 = New-Log 'pack2_log.txt' 'abd03030abd03030abd03030abd03030' @('[hos Presentation Thread] coop: boss: could not move into the boss room of InsideTheDekuTree after 5 tries; giving up')
$rPk2 = New-ProblemReport @($logPk2) $sPk2 (Join-Path $tmp 'pk2') '' 'Testuser' 'TESTPC-01' -PackTailFile $packFail
Check ($null -ne $rPk2 -and -not (Read-ReportZip $rPk2.Zip).Contains($script:ProblemPackTailHeading)) 'pack tail: a report without the no puppet pack line has none'

# filter-27 (0144): a host's ban, a boss AI's designed re-choice, the autosave-cooldown fallback and a full game (reason 3) are designed notes
$ctx27 = @(
    '[hos sead::MainThread] warning: coop: server refused: the host banned you from this game: you cannot join it again until the host stops hosting',
    '[hos Presentation Thread] coop: bosses: Boss_Goma: ours held ''Wait'' (brain 3, action 12, life 6) 20 s with no hit: stuck, its AI chooses again (1 of 3)',
    '[hos Presentation Thread] coop: bosses: Boss_Dodongo: ours held ''Roll'' (brain 2, action none, life 12) 20 s with no hit: stuck, its AI chooses again (3 of 3)',
    '[hos Presentation Thread] coop: bosses: Enemy_Bari: ours held ''AttackLoop_R'' (brain 12, action 112, life 2) 8 s with no hit, moved 0.0 m: stuck, its AI chooses again (1 of 1)',
    '[hos host] warning: coop: save: our game is in its autosave cooldown for longer than the wait and its last save is more than 30 s old: sending our last save on disk at once, not the game as it is now',
    '[hos host] coop: host: refused a connection, reason 3',
    '[hos host] coop: host: refused a connection, reason 3: 4 players wait for the host''s answer already',
    '[hos sead::MainThread] warning: coop: voice: microphone USB Audio Device is not connected; silence until it is back',
    '[hos host] coop: save: our game''s gate refused the autosave ask (step 4, a player state it does not save in (a talk or a cutscene), +0x158 = 0x0, Bool 0x1a2b clear, no cooldown): asked again every 500 ms for 25 s',
    '[hos host] coop: save: our game''s gate refuses the autosave ask for its player state alone (step 4, a player state it does not save in (a talk or a cutscene), +0x158 = 0x1, Bool 0x7c138e1f clear, no cooldown): asked again every 250 ms, the guests wait at most 25 s',
    '[hos host] warning: coop: save: our game did not save within 25 s of the ask (it took the ask or was in a talk or a cutscene the whole wait): sending our last save on disk, not the game as it is now',
    '[hos host] warning: coop: save: our game did not save within 60 s of the ask (it refused: a boss room, just saved at a door, or its own off bits): sending our last save on disk, not the game as it is now',
    '[hos host] warning: coop: save: our game''s autosave is off (its own setting): sending our last save on disk at once, not the game as it is now',
    '[hos host] warning: coop: save: our game''s own gate refused the autosave the whole window: the guests get our last save on disk',
    '[hos host] coop: save: our game''s gate refused the autosave ask (step 2, the game''s autosave-off Bool 0x1a2b is set, +0x158 = 0x0) after 1 refusals: the guests get our last save on disk at once',
    '[hos host] coop: multiplayer tab: local co-op: launcher: 1 started, 0 ran already, 0 did not start; restart asked [], restarted [], lost [], not refit [1]: Not enough free memory for 1 game (about 6 GB needed, 3 GB free: RAM + page file). The game may close: close other programs, or free space on drive C: (too full for the page file to grow).'
)
foreach ($l in $ctx27) { Check ((Get-ProblemKind $l) -eq 'context') "filter-27 context: $l" }
foreach ($l in @(
    '[hos host] warning: coop: server refused: wrong game build',
    '[hos Presentation Thread] coop: bosses: Boss_Goma: ours held ''Wait'' 60 s with no hit: stuck, its AI gave up',
    '[hos Presentation Thread] coop: bosses: Boss_Goma: ours held ''Wait'' 60 s with no hit, moved 0.0 m: stuck, its AI gave up',
    '[hos host] warning: coop: save: could not send our save to player 2',
    '[hos host] coop: host: refused a connection, reason 13',
    '[hos sead::MainThread] warning: coop: voice: microphone USB Audio Device could not be opened',
    '[hos host] warning: coop: save: our game''s own gate refused the autosave the whole window: the test''s autosave is not asked',
    '[hos host] coop: multiplayer tab: local co-op: launcher: 1 started, 0 ran already, 0 did not start; restart asked [], restarted [], lost [2], not refit [1]: Not enough free memory for 1 game (about 6 GB needed, 3 GB free: RAM + page file). The game may close: close other programs.'
)) { Check ((Get-ProblemKind $l) -eq 'problem') "filter-27 problem: $l" }
# filter-29 (0144): a host's choice, the other player's old kit, a pack waiting for the next start and a silent microphone are designed notes
$ctx29 = @(
    '[hos sead::MainThread] warning: coop: server refused: the host did not let you in (they said no, did not answer in time, or left): ask them, then join again',
    '[hos host] coop: host: refused a connection, reason 5: the game speaks protocol 12, older than this server''s 14 (the host runs co-op v0.14.3): that player runs Update.bat in their kit',
    '[hos Presentation Thread] warning: coop: look: no puppet pack at <profile>/mods/coop-puppet (Longshot 4): no such folder; a whole new pack waits in _coop-puppet.new (made while a game ran: the next start puts it in)',
    '[hos Presentation Thread] warning: coop: look: no puppet pack at <profile>/mods/coop-puppet (Longshot 4): no such folder; the kit''s start said: made while a Squadala game was running',
    '[hos sead::MainThread] warning: coop: voice: microphone USB Audio Device (only silence): the others hear nothing'
)
# filter-41 (0144): the player's own Longshot microphone Off is context; other microphone forms stay problems
Check ((Get-ProblemKind '[hos Presentation Thread] warning: coop: voice: microphone (Off in Longshot): the others hear nothing') -eq 'context') 'filter-41 context: mic Off in Longshot'
Check ((Get-ProblemKind '[hos sead::MainThread] warning: coop: voice: microphone USB Audio Device (did not start): the others hear nothing') -eq 'problem') 'filter-41 problem: mic did not start'
foreach ($l in $ctx29) { Check ((Get-ProblemKind $l) -eq 'context') "filter-29 context: $l" }
foreach ($l in @('[hos Presentation Thread] warning: coop: look: no puppet pack at <profile>/mods/coop-puppet (Longshot 4): no such folder', '[hos host] warning: coop: server refused: wrong game build')) { Check ((Get-ProblemKind $l) -eq 'problem') "filter-29 problem: $l" }
$s29 = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
$log29 = New-Log 'filter29_log.txt' 'abcd2929abcd2929abcd2929abcd2929' $ctx29
Check ($null -eq (New-ProblemReport @($log29) $s29 (Join-Path $tmp 'f29') '' 'Testuser' 'TESTPC-01')) 'filter-29: these lines alone make no report'

# filter-44 (0152): the autosave ask for the test commands is routine; a failed or refused save still counts
$ask44 = '[hos host] coop: save: asked our game for its own autosave (an event''s end request), for the test commands'' autosave: the game''s own gate may refuse it'
Check ((Get-ProblemKind $ask44) -eq '') 'filter-44 routine: the autosave ask'
foreach ($l in @(
    ($ask44 + ': the call failed'),
    '[hos host] warning: coop: save: could not send our save to player 2',
    '[hos host] warning: coop: save: our game''s own gate refused the autosave the whole window: the test''s autosave is not asked'
)) { Check ((Get-ProblemKind $l) -eq 'problem') "filter-44 problem: $l" }

$s27 = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
$log27 = New-Log 'filter27_log.txt' 'abcd2727abcd2727abcd2727abcd2727' $ctx27
Check ($null -eq (New-ProblemReport @($log27) $s27 (Join-Path $tmp 'f27') '' 'Testuser' 'TESTPC-01')) 'filter-27: these lines alone make no report'
$log27r = New-Log 'filter27_real_log.txt' 'abce2727abce2727abce2727abce2727' ($ctx27 + '[hos host] warning: coop: save: could not send our save to player 2')
$r27 = New-ProblemReport @($log27r) $s27 (Join-Path $tmp 'f27real') '' 'Testuser' 'TESTPC-01'
$z27 = if ($r27) { Read-ReportZip $r27.Zip } else { '' }
Check ($null -ne $r27 -and $z27 -match 'the host banned you' -and $z27 -match 'its AI chooses again' -and $z27 -match 'autosave cooldown for longer' -and $z27 -match 'reason 3' -and $z27 -match 'could not send our save') 'filter-27: beside a real problem they stay in the text'

# filter-28 (0144): designed notes: a horse hit that is not ours, a copy's PreDie judged by its player's game, a story scene
# that changes the player's own things, a boss's restart refused as its slot was busy (routine); the slow-disk save list
# watch and the server's send counters with no player dropped (context). The near lines still count.
foreach ($l in @(
    '[hos host] coop: horse hit: horse copy hit (P2''s Epona, counted 4): not sent: not ours (an enemy''s or another player''s) (3 so far)',
    '[hos Presentation Thread] coop: native player: P2''s copy''s own PreDie (the game''s death reaction, it would ask Delayed_GameOver) not taken: its player''s game judges its death (600 times)',
    '[hos BaseProcExecutor3] coop: cutscene: our game started Dm_InsideGanonCastle_0190: not sent (it changes the player''s own things)',
    '[hos Presentation Thread] coop: bosses: Boss_Goma: its move started over as ours was not taken by the game (3: its slot had taken a request this frame)'
)) { Check ((Get-ProblemKind $l) -eq '') "filter-28 routine: $l" }
$ctx28 = @(
    '[hos ModuleSystemWorker2] warning: coop: title: save list: not read again after 10 s (state 1, the game reading; a save yes, a Master Quest save no, latest slot -1): still watched',
    '[hos host] coop: host: messages the server could not send: reliable 2, unreliable 1 (PLAYER_LEFT 1, PLAYER_POSE 1, DIFFICULTY 1); players dropped to rejoin 0'
)
foreach ($l in $ctx28) { Check ((Get-ProblemKind $l) -eq 'context') "filter-28 context: $l" }
foreach ($l in @(
    '[hos host] coop: horse hit: horse copy hit (P2''s Epona, counted 4): not sent: the server is gone (3 so far)',
    '[hos ModuleSystemWorker2] warning: coop: title: save list: the game''s re-read never ran after 10 s (state 1; a save yes): the new list shows when the title opens again',
    '[hos Presentation Thread] coop: bosses: Boss_Goma: its move started over as ours was not taken by the game (2)',
    '[hos Presentation Thread] coop: bosses: Boss_Goma: its own move made late was not taken by the game (3: its slot had taken a request this frame)',
    '[hos host] coop: host: messages the server could not send: reliable 1, unreliable 0 (PLAYER_LEFT 1); players dropped to rejoin 1'
)) { Check ((Get-ProblemKind $l) -eq 'problem') "filter-28 problem: $l" }
$s28 = @{ choice = 'on'; runs = @(); sent = [ordered]@{} }
$log28 = New-Log 'filter28_log.txt' 'abcd2828abcd2828abcd2828abcd2828' $ctx28
Check ($null -eq (New-ProblemReport @($log28) $s28 (Join-Path $tmp 'f28') '' 'Testuser' 'TESTPC-01')) 'filter-28: these lines alone make no report'

# filter-34 (0144): a start, story end or pickup share of ours not sent with no session up is routine; the other reasons count.
foreach ($l in @(
    '[hos BaseProcExecutor3] coop: dungeon: our game started the event DodongoCavern_Gimmick_SwitchShutter_Room19: not sent (not in a room: stopped)',
    '[hos BaseProcExecutor3] coop: cutscene: our story cutscene''s end not sent (not in a room: idle)',
    '[hos BaseProcExecutor3] coop: pickup share: seq 4 not sent (not in a room: refused)'
)) { Check ((Get-ProblemKind $l) -eq '') "filter-34 routine: $l" }
foreach ($l in @(
    '[hos BaseProcExecutor3] coop: dungeon: our game started the event DodongoCavern_Gimmick_SwitchShutter_Room19: not sent (joining: kept until we are in)',
    '[hos BaseProcExecutor3] warning: coop: dungeon: our game started the event X: not sent (our own check refused it: bad value)',
    '[hos BaseProcExecutor3] coop: dungeon: our game started the event X: not sent (link error): kept',
    '[hos BaseProcExecutor3] coop: dungeon: our game started the event X: not sent'
)) { Check ((Get-ProblemKind $l) -eq 'problem') "filter-34 problem: $l" }

# filter-45 (0152, rows 2511-2514): the Trial's and the fall rescue's designed waits are not problems; failures count.
foreach ($c in @(
    @('', '[hos host] coop: unstuck: you kept falling: fight arrival boss of Gohma: place move to 12.0 -3.5 100.2: asked (the ask was refused)'),
    @('', '[hos host] coop: unstuck: you kept falling: entrance - of Kakariko Village: place move to -1.0 0.0 2.0: asked (no answer in time)'),
    @('problem', '[hos host] coop: unstuck: you kept falling: entrance - of Kakariko Village: place move to -1.0 0.0 2.0: NOT asked (the ask was refused)'),
    @('problem', '[hos host] coop: unstuck: you kept falling: entrance - of Kakariko Village: place move to -1.0 0.0 2.0: asked (the ask was refused), then failed'),
    @('', '[hos host] coop: rogue: kit: our game''s gate refuses for its cooldown after a save: waited for (about 12 s)'),
    @('', '[hos host] coop: rogue: kit: our game''s gate refuses for its cooldown after a save: waited for (not measured yet)'),
    @('problem', '[hos host] coop: rogue: kit: our game''s gate refuses for its cooldown after a save: waited for (about 12 s), gave up'),
    @('', '[hos host] coop: rogue: kit: our autosave asked again (its window ended refused)'),
    @('problem', '[hos host] coop: rogue: kit: our autosave asked again (its window ended refused), failed'),
    @('context', '[hos host] coop: rogue: the menu stayed open, so your game could not save: no run. Press Start run again and close the menu.'),
    @('problem', '[hos host] coop: rogue: your game could not save: no run.'),
    @('problem', '[hos host] coop: save: our game''s own gate refused the autosave the whole window: the test''s autosave is not asked')
)) { Check ((Get-ProblemKind $c[1]) -eq $c[0]) "filter-45 '$($c[0])': $($c[1])" }

# tooling-problem-filter-steam-lobby-0152 (row 2224): a refused Steam lobby join is context; other Steam failures count.
foreach ($said in @('[hos host] coop: host: Steam: ','[hos sead::MainThread] coop: multiplayer tab: Steam: ')) {
    Check ((Get-ProblemKind ($said + 'Steam did not let this game into that lobby (a wrong code, the host left, or not friends)')) -eq 'context') "steam lobby context: $said"
    Check ((Get-ProblemKind ($said + 'Steam could not make a lobby')) -eq 'problem') "steam lobby: another Steam failure counts: $said"
}

# tooling-problem-filter-room-taken-0152 (rows 2229, 2328): a taken room name is routine; another relay refusal counts.
$said = '[hos host] coop: host: relay: the relay refused this host: '
Check ((Get-ProblemKind ($said + 'another host has this room name (a host that just stopped keeps it for 30 seconds); trying again every 30 seconds')) -eq '') 'relay: room name taken is routine'
Check ((Get-ProblemKind ($said + 'the relay is full; trying again every 30 seconds')) -eq 'problem') 'relay: another refusal counts'

# tool-problem-filter-refusals-0152 (row 2305): two intended refusals are routine; other refusals count.
$hit = '[hos host] coop: test hit Boss_Ganondrof 0x21a3f0c0: '
$intro = '[hos host] coop: boss: Dm_ForestTemple_BossAppear: our game asked it again 21 s after it ended here, not taken (refused at the request): one intro per fight'
Check ((Get-ProblemKind ($hit + 'refused, out of reach: it rides in a painting')) -eq '') 'test hit out of reach is routine'
Check ((Get-ProblemKind ($hit + 'refused, another reason')) -eq 'problem') 'test hit: another refusal counts'
foreach ($tail in @('', ' (asked as Dm_Other)')) { Check ((Get-ProblemKind ($intro + $tail)) -eq '') "late intro ask is routine: $tail" }
Check ((Get-ProblemKind ($intro + ': our game did not take it')) -eq 'problem') 'late intro ask: a near miss counts'

# tooling-problem-filter-denied-liveuse-0152 (row 2233): the host's own "no" is routine; the live use fallback is context.
foreach ($tail in @('',' (and keeps them out)')) { Check ((Get-ProblemKind ('[hos host] coop: host: refused a connection, reason 9: the host did not let Mido in' + $tail)) -eq '') "denied join routine: $tail" }
Check ((Get-ProblemKind '[hos host] coop: host: refused a connection, reason 9: the host did not let Mido in: send failed') -eq 'problem') 'denied join: a near miss counts'
Check ((Get-ProblemKind '[hos sead::MainThread] coop: puppet: live use: P2 family bow off until the scene changes (3 mismatches in 10 s): their donor shows it') -eq 'context') 'live use fallback is context'

# tooling-problem-filter-zzl-0152 (row 2267): four designed lines of kit v0.15.1 are routine; another reason or a count counts.
foreach ($l in @(
    '[hos host] coop: navi state: ours type 3 lock 1 hidden 0 target none, sending NAVI_STATE (not sent)',
    '[hos host] coop: navi state: ours type 2 lock 0 hidden 0 target P2 (1.00 -2.50 0.00 from their body), sending NAVI_STATE (not sent)',
    '[hos host] coop: navi: our Npc_Navi is out at 12.00 -3.50 0.25 from our Link, sending NAVI_SAMPLE (not sent)',
    '[hos host] coop: unstuck: you kept falling: refused: unstuck: not while you are down (the ask was refused, in spot04)',
    '[hos host] coop: unstuck: refused: unstuck: not while you are down',
    '[hos host] coop: boss aim: Boss_Goma lost its target: slot 0 holds no actor for 1500 ms (kind 2): its own AI picks again (a slot is set from outside only while it holds an actor)',
    '[hos host] coop: bosses: Boss_Goma: copy key eyeState (0x1a2b): 40 put back, 3 lag pairs, 34 catch-ups, 0 uncancelled, 0 refused'
)) { Check ((Get-ProblemKind $l) -eq '') "row 2267 routine: $l" }
foreach ($l in @(
    '[hos host] coop: unstuck: you kept falling: refused: unstuck: not during a cutscene or a talk (the ask was refused, in spot04)',
    '[hos host] coop: bosses: Boss_Goma: copy key eyeState (0x1a2b): 40 put back, 3 lag pairs, 34 catch-ups, 0 uncancelled, 1 refused',
    '[hos host] coop: bosses: Boss_Goma: copy key eyeState (0x1a2b): 40 put back, 3 lag pairs, 33 catch-ups, 1 uncancelled, 0 refused'
)) { Check ((Get-ProblemKind $l) -eq 'problem') "row 2267 problem: $l" }

# fix-problem-filter-boss-asked-0152 (row 2368): the event ask note is routine; a longer line still counts.
$asked = '[hos host] coop: boss: the game asked the event '
foreach ($l in @(
    '''Dm_SY_BancChangeArrive_InsideTheDekuTree_01'' (not taken)',
    '''InsideTheDekuTree_BossArea_ShutIn'' (not taken): refused by co-op'
)) { Check ((Get-ProblemKind ($asked + $l)) -eq '') "row 2368 routine: $l" }
Check ((Get-ProblemKind ($asked + '''InsideTheDekuTree_BossArea_ShutIn'' (not taken): our game failed')) -eq 'problem') 'row 2368: a longer line counts'

# fix-problem-filter-variation-put-0152 (rows 2376-2378): the feint test log of a copy's move is routine.
$put = '[hos host] coop: bosses: Enemy_IronKnuckle_Black: variation put in, not taken yet: '
foreach ($l in @('verb 112 plain (seq 1391)', 'verb 22 ''Quick'' (seq 3873)', 'verb 22 plain (seq 705) after 3 more plain')) {
    Check ((Get-ProblemKind ($put + $l)) -eq '') "rows 2376-2378 routine: $l"
}
Check ((Get-ProblemKind ($put + 'verb 22 plain (seq 705): failed')) -eq 'problem') 'rows 2376-2378: a longer line counts'
Check ((Get-ProblemKind '[hos host] coop: bosses: Enemy_IronKnuckle_Black: its own move made late was not taken') -eq 'problem') 'rows 2376-2378: other not-taken lines count'

# fix-problem-filter-boss-cct-0152 (row 2386): the two designed one-writer notes of a boss copy are routine.
$cct = '[hos host] coop: bosses: boss copy CCT: Enemy_DungeonBoss_Ganondorf: '
foreach ($l in @('its own ask for move state 1 refused (its owner''s 2): one writer, the body stays in its owner''s state (design-boss-rally-0151 P-B)',
    'own asks refused 1 while a copy (design-boss-rally-0151 P-B)')) {
    Check ((Get-ProblemKind ($cct + $l)) -eq '') "row 2386 routine: $l"
}
Check ((Get-ProblemKind ($cct + 'own asks refused 36')) -eq 'problem') 'row 2386: other refused asks count'

# tooling-problem-filter-run-teleport-0152 (row 2316): the designed refusal is routine; other teleport refusals count.
Check ((Get-ProblemKind '[hos host] coop: rogue: /teleport refused: a run is on') -eq '') 'row 2316 routine'
foreach ($l in @(
    '[hos host] coop: rogue: /teleport refused: the target is gone',
    '[hos host] warning: coop: teleport: stopped: the new scene did not settle: failed',
    '[hos host] coop: teleport: B asked to come here: refused, reason 4'
)) { Check ((Get-ProblemKind $l) -eq 'problem') "row 2316 problem: $l" }

# filter-40 (0144): the designed Solo chat note is routine; other not-sent reasons count.
foreach ($l in @('[hos host] coop: chat not sent (no session: Solo); the box stays open','[hos host] coop: chat not sent (co-op off: a code mod); the box stays open')) { Check ((Get-ProblemKind $l) -eq '') "filter-40 routine: $l" }
foreach ($l in @('[hos host] coop: chat not sent (client reconnecting); the box stays open','[hos host] coop: chat not sent (the line was refused); the box stays open')) { Check ((Get-ProblemKind $l) -eq 'problem') "filter-40 problem: $l" }

# rca-old-version-installs-0152: the newest 3 lines of logs\update-starts.txt (play.ps1 Write-KitUpdateLine) go in the
# report as 'Update at start:' lines, masked as the rest; none without the file.
$u0 = Join-Path $tmp 'upd'
New-Item -ItemType Directory -Path $u0 -Force | Out-Null
Check (@(Get-ProblemUpdateLines $u0).Count -eq 0) 'update lines: none without logs\update-starts.txt'
[System.IO.File]::WriteAllLines((Join-Path $u0 'update-starts.txt'), [string[]]@(
    '2026-12-20 10:00 UTC kit v0.14.3: update: checked: no newer release for this kit (v0.14.3)',
    '2026-12-20 11:00 UTC kit v0.14.3: update: failed: the check: GitHub did not answer',
    '', '2026-12-20 12:00 UTC kit v0.14.3: update: skipped: v0.15.0 is out; the player said no',
    '2026-12-20 13:00 UTC kit v0.14.3: update: failed: the update to v0.15.0 ended 1: C:\Users\Testuser\Squadala is read-only'))
$ul = @(Get-ProblemUpdateLines $u0)
Check ($ul.Count -eq 3 -and $ul[0] -match 'failed: the check' -and $ul[2] -match 'ended 1') "update lines: the newest 3, blank lines left out [$($ul -join ' | ')]"
$logU = New-Log 'upd_log.txt' 'abcdabcdabcdabcdabcdabcdabcd0152' @('[hos host] coop: boss: could not hand Gohma to Saria or Ruto')
$repU = New-ProblemReport @($logU) @{ choice = 'on'; runs = @(); sent = [ordered]@{} } $u0 'kit: Squadala-v0.14.3 (release v0.14.3)' 'Testuser' 'TESTPC-01'
$textU = ''
if ($repU) {
    $zU = [System.IO.Compression.ZipFile]::OpenRead($repU.Zip)
    try { $rU = New-Object System.IO.StreamReader($zU.GetEntry('problem-report.txt').Open()); try { $textU = $rU.ReadToEnd() } finally { $rU.Dispose() } } finally { $zU.Dispose() }
}
Check (([regex]::Matches($textU, '(?m)^Update at start: ')).Count -eq 3) 'the report carries the 3 update lines'
Check ($textU -match 'Update at start: .*the player said no' -and $textU -notmatch 'Testuser') 'the update lines are masked (no user name)'

Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
if ($failed) { Write-Host "$failed check(s) failed"; exit 1 }
Write-Host 'problem report tests: all passed'

