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
$lockLog = New-Log 'lock_log.txt' '33333333333333333333333333333333' @(
    "[hos sead::MainThread] warning: coop: multiplayer tab: the menu's lock held 90 ms",
    "[hos sead::MainThread] warning: coop: multiplayer tab: the menu's lock waited 200 ms",
    "[hos sead::MainThread] warning: coop: multiplayer tab: the menu's lock held 480 ms",
    "[hos sead::MainThread] warning: coop: multiplayer tab: the menu's lock waited 160 ms")
$lockEv = @((Read-ProblemRun $lockLog (New-MaskState) 'Testuser' 'TESTPC-01').Events.Values)
Check ($lockEv.Count -eq 1 -and $lockEv[0].Line -match 'held 480 ms') 'the menu lock lines: one line, the largest, from 150 ms'
$lockLog2 = New-Log 'lock_log2.txt' '44444444444444444444444444444444' @("[hos sead::MainThread] warning: coop: multiplayer tab: the menu's lock held 149 ms")
Check (@((Read-ProblemRun $lockLog2 (New-MaskState) 'Testuser' 'TESTPC-01').Events.Values).Count -eq 0) 'a lock under 150 ms is no problem'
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
    '[hos host] coop: save: our game''s gate took the autosave ask (an earlier ask was still marked) after 3 refusals: it saves at its own next step',
    '[hos host] warning: coop: save: our game did not save within 30 s of the ask',
    '[hos host] coop: owner: the owner''s move for Pot was not taken',
    '[hos host] coop: host: UPnP: could not remove the forward of UDP port 7777: remove it in the router''s page',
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
Check ((Get-ProblemKind 'start: from Steam') -eq '' -and -not (Test-ProblemLine 'start: from Steam')) 'the start line "start: from Steam" is never a problem (build-steam-launch-0143)'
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
Check ($seenEv.Count -eq 2 -and (@($seenEv | Where-Object { $_.Count -eq 2 }).Count -eq 1)) "'coop: seen:' lines come as a tally: one line a kind with its count"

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
    @{ l = '[gst guest] warning: coop: server refused: wrong join password: ask the host for it, then start Join.bat again and type it'; r = $false }
    @{ l = '[hos host] warning: coop: host: player 2 left: Ann (timed out: no packets for 10 s)'; r = $false }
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
    @{ l = '[hos host] coop: bosses: Gohma: the owner''s move (verb 233) was asked again 3 times, not taken: left until its next change'; r = $false }
    @{ l = '[hos host] coop: bosses: Gohma: the owner''s move was not taken by the game (2)'; r = $false }
    @{ l = '[hos host] coop: bosses: Gohma: its own move made late was not taken by the game (3: its slot had taken a request this frame)'; r = $false }
)) { Check ((Test-ProblemLine $c.l) -eq (-not $c.r)) "filter-18 routine=$($c.r): $($c.l)" }

# filter-19 (0142): another release's turned-away join and the cooldown ask are quiet; the near lines still count
foreach ($c in @(
    @{ l = '[hos host] coop: multiplayer tab: the pause menu''s Multiplayer page says: Turned away: wrong protocol version'; r = $true }
    @{ l = '[hos host] coop: multiplayer tab: the join was turned away (wrong protocol version): co-op stopped, the Join rows again'; r = $true }
    @{ l = '[gst guest] warning: coop: server refused: wrong protocol version: this game and the server are different releases; run Update.bat in every kit, the host''s too'; r = $true }
    @{ l = '[hos host] coop: multiplayer tab: the join was turned away (wrong join password): co-op stopped, the Join rows again'; r = $false }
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

# filter-19: a failed or timed-out start merge keeps its last 5 output lines as context; one that ended with 0 none
$m = 0
foreach ($c in @(
    @{ end = 'ended with 1 after 900 ms (failed: it said why above)'; want = 'cdefg' }
    @{ end = 'did not end in 30000 ms (timed out) and was stopped; the game starts with the mods as they are'; want = 'cdefg' }
    @{ end = 'ended with 0 after 900 ms'; want = '' }
)) {
    $m++
    $mergeLog = New-Log "merge_log$m.txt" "7777777777777777777777777777777$m" (@('a', 'b', 'c', 'd', 'e', 'f', 'g' | ForEach-Object { "[hos host] coop: merge: step $_ of the tool" }) +
        @("[hos host] coop: merge: $($c.end)", '[hos host] warning: coop: flags: could not apply'))
    $steps = @((Read-ProblemRun $mergeLog (New-MaskState) 'Testuser' 'TESTPC-01').Events.Values | Where-Object { $_.Line -like '*step *' })
    $got = -join @($steps | ForEach-Object { $_.Line -replace '^.*step (\w).*$', '$1' })
    Check ($got -eq $c.want -and @($steps | Where-Object { $_.Kind -ne 'context' -or $_.Count -ne 1 }).Count -eq 0) "filter-19 merge '$($c.end)' keeps '$($c.want)' (got '$got')"
}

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

Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
if ($failed) { Write-Host "$failed check(s) failed"; exit 1 }
Write-Host 'problem report tests: all passed'
