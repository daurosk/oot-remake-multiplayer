# Tests for sending problem reports (tools/release/kit/scripts/problem-send.ps1): the question (Yes by default, owner
# 2026-12-08: Enter, no key in time or no console is Yes; asked once per question version), the answer kept with a random install id, a report queued only when the sessions had a problem or a crash
# record is new (never the same problem twice), the crash record masked, the gate before an upload, the queue (sent,
# tried again later, held), and one real upload to a listener on this PC (headers, the bot's answer). Made-up lines only.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\problem_send_test.ps1
# Exits 1 when a check fails.
$ErrorActionPreference = 'Stop'
$scripts = Join-Path (Split-Path -Parent $PSScriptRoot) 'kit\scripts'
. (Join-Path $scripts 'log-mask.ps1')
. (Join-Path $scripts 'kit-paths.ps1')   # (Get-KitCrashPendingDir; problem-send.ps1 loads it itself when run)
. (Join-Path $scripts 'problem-report.ps1')
. (Join-Path $scripts 'problem-send.ps1')
$script:ProblemCardReader = { [pscustomobject]@{ Name = 'NVIDIA Test 9000'; DriverVersion = '32.0.15.6094' }; [pscustomobject]@{ Name = 'Test Radeon'; DriverVersion = '' } }   # (never this PC's own)
$script:ProblemEventReader = { param([hashtable]$Filter) @() }   # (this PC's own System log is never read here: the gap test's stand-ins)
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem

$failed = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}
function Read-ZipText([string]$Zip) {
    $out = @{}
    $z = [System.IO.Compression.ZipFile]::OpenRead($Zip)
    try {
        foreach ($e in $z.Entries) {
            $r = New-Object System.IO.StreamReader($e.Open())
            try { $out[$e.FullName] = $r.ReadToEnd() } finally { $r.Dispose() }
        }
    } finally { $z.Dispose() }
    $out
}
function New-TestZip([string]$Path, [hashtable]$Files) {
    $stage = "$Path.stage"
    New-Item -ItemType Directory -Path $stage -Force | Out-Null
    foreach ($k in $Files.Keys) { [System.IO.File]::WriteAllText((Join-Path $stage $k), $Files[$k]) }
    Write-LogZip $stage $Path
    Remove-Item -LiteralPath $stage -Recurse -Force
}

$tmp = Join-Path ([System.IO.Path]::GetTempPath()) ("problem-send-test-" + [guid]::NewGuid().ToString('N'))
$kit = Join-Path $tmp 'kit'
$game = Join-Path $tmp 'game'
New-Item -ItemType Directory -Path (Join-Path $kit 'logs'), (Join-Path $kit 'scripts'), (Join-Path $game 'bug-reports\pending') -Force | Out-Null
$env:OOT_COOP_PROBLEM_SEND_URL = ''
# (a sent record of a lost device writes its mark in the Squadala home: a test's own, never this PC's)
$hadSqHome = $env:SQUADALA_HOME
$env:SQUADALA_HOME = Join-Path $tmp 'sq-home'
function New-Log([string]$Name, [string]$RunId, [string[]]$Lines) {
    $path = Join-Path $game $Name
    [System.IO.File]::WriteAllText($path, ((@("[hos host] run_id: $RunId") + $Lines) -join "`r`n"), (New-Object System.Text.UTF8Encoding $false))
    $path
}

# The question
function Key([string]$K) { $k2 = $K; { [pscustomobject]@{ Key = $k2 } }.GetNewClosure() }
Check ((Read-ProblemSendAnswer 5 (Key 'Y')) -eq $true) 'Y sends'
Check ((Read-ProblemSendAnswer 5 (Key 'N')) -eq $false) 'N does not'
Check ((Read-ProblemSendAnswer 5 (Key 'Enter')) -eq $true) 'Enter is Yes (the default, owner 2026-12-08)'
$shown = @(& { [void](Read-ProblemSendAnswer 5 (Key 'N')) } 6>&1 | ForEach-Object { "$_" } | Where-Object { $_.Trim() -and $_.Trim() -ne 'n' -and $_ -notmatch 'no key in \d' })
Check ($shown.Count -eq 2 -and $shown[0] -match '\(Y/n\)' -and $shown[1] -match 'problem-report\.cmd off') 'the question is one line and one line under it'
$t0 = Get-Date
Check ((Read-ProblemSendAnswer 1 { $null }) -eq $true) 'no key in time is Yes'
Check (((Get-Date) - $t0).TotalSeconds -lt 4) 'the question does not wait past its time'

# The address
Check ((Get-ProblemSendUrl $kit) -eq '') 'no address file: nothing to send to'
[System.IO.File]::WriteAllText((Join-Path $kit 'scripts\problem-send-url.txt'), "# comment`n`nhttps://reports.example.org/v1/problem-report`n")
Check ((Get-ProblemSendUrl $kit) -eq 'https://reports.example.org/v1/problem-report') 'the address is the first line that is not a comment'
[System.IO.File]::WriteAllText((Join-Path $kit 'scripts\problem-send-url.txt'), "http://reports.example.org/v1/problem-report`n")
Check ((Get-ProblemSendUrl $kit) -eq '') 'plain http to another PC is never used'
$env:OOT_COOP_PROBLEM_SEND_URL = 'http://127.0.0.1:1/v1/problem-report'
Check ((Get-ProblemSendUrl $kit) -eq 'http://127.0.0.1:1/v1/problem-report') 'http to this PC (tests) is'
$env:OOT_COOP_PROBLEM_SEND_URL = ''

# The address looked up at a start (docs/problem-send-address.txt on main): cached, wins over the kit's file, never http
[System.IO.File]::WriteAllText((Join-Path $kit 'scripts\problem-send-url.txt'), "https://kit.example.org/v1/problem-report`n")
# Every check below that reads what a lookup block answered gives the lookup a long wall-time limit ($long). With the
# kit's own short limit (problem-send.ps1 $script:SendLookupMs) a busy test PC that needed longer to start the block's
# runspace got no answer, and these checks failed by timing alone (or passed without the block ever running). Only the
# 'stuck lookup' check below is about the limit itself.
$long = 120000
Check ((Update-ProblemSendAddress $kit { "# c`nhttps://new.example.org/v1/problem-report`n" } -Ms $long) -eq 'https://new.example.org/v1/problem-report') 'a lookup answer is read'
Check ((Get-ProblemSendUrl $kit) -eq 'https://new.example.org/v1/problem-report') 'the cached lookup wins over the kit file'
Check ((Update-ProblemSendAddress $kit { "http://evil.example.org/x`n" } -Ms $long) -eq '') 'an http lookup answer is refused'
Check ((Update-ProblemSendAddress $kit { throw 'offline' } -Ms $long) -eq '') 'a failed lookup returns nothing'
# (the lookup's work block runs in its own runspace: it counts by appending to a marker file, not a variable)
$mark = Join-Path $kit 'lookup-marker.txt'
$counted = [scriptblock]::Create("Add-Content -LiteralPath '$mark' -Value x; 'https://x.example.org/a'")
Check ((Update-ProblemSendAddress $kit $counted -Send 'off') -eq '' -and -not (Test-Path -LiteralPath $mark)) 'sending off: no lookup at all'
$env:OOT_COOP_PROBLEM_ADDRESS_LOOKUP = 'off'
Check ((Update-ProblemSendAddress $kit $counted) -eq '' -and -not (Test-Path -LiteralPath $mark)) 'OOT_COOP_PROBLEM_ADDRESS_LOOKUP=off (tests): no lookup at all'
Remove-Item Env:OOT_COOP_PROBLEM_ADDRESS_LOOKUP
[void](Update-ProblemSendAddress $kit $counted -Send 'on' -Ms $long)
[void](Update-ProblemSendAddress $kit $counted -Ms $long)
Check (@(Get-Content -LiteralPath $mark).Count -eq 2) 'sending on or not answered: the lookup is made'
Remove-Item -LiteralPath $mark -Force
# the wall-time bound: a lookup stuck for 60 s is cut at 300 ms and the cache is kept. The time checked is far under the
# 60 s the block would take and far over the limit, so the time a busy PC needs to start the runspace cannot fail it.
$sw = [Diagnostics.Stopwatch]::StartNew()
$slow = Update-ProblemSendAddress $kit { Start-Sleep -Seconds 60; 'https://slow.example.org/a' } -Ms 300
$sw.Stop()
Check ($slow -eq '' -and $sw.ElapsedMilliseconds -lt 30000) "a stuck lookup is cut by wall time ($($sw.ElapsedMilliseconds) ms)"
Remove-Item -LiteralPath (Join-Path $kit 'logs\problem-send-address.txt') -Force
[void](Update-ProblemSendAddress $kit { "https://new.example.org/v1/problem-report`n" } -Ms $long)
Check ((Get-ProblemSendUrl $kit) -eq 'https://new.example.org/v1/problem-report') 'a failed lookup keeps the cache'
Remove-Item -LiteralPath (Join-Path $kit 'logs\problem-send-address.txt') -Force
Check ((Get-ProblemSendUrl $kit) -eq 'https://kit.example.org/v1/problem-report') 'without a cache the kit file is used'

# The answer kept
$s = Set-ProblemSendChoice $kit $false
Check ($s.send -eq 'off' -and -not $s.install) 'No: off, and no install id is made'
Check ((Read-ProblemState (Get-ProblemStateFile $kit)).choice -eq 'off') 'No also answers the older local question (one question)'
$s = Set-ProblemSendChoice $kit $true
Check ($s.send -eq 'on' -and $s.install -match '^[0-9a-f]{32}$') 'Yes: on, with a random install id'
$again = Read-ProblemSendState (Get-ProblemSendStateFile $kit)
Check ($again.send -eq 'on' -and $again.install -eq $s.install) 'the answer and the id are kept'
Check ((Read-ProblemState (Get-ProblemStateFile $kit)).choice -eq 'on') 'sending turns the reports on too'
$install = $s.install

# A quiet session: nothing
$quiet = New-Log 'longshot_log.1.txt' '11111111111111111111111111111111' @('[hos host] coop: host: player 2 joined: Mido', '[hos host] coop: scene: Lost Woods')
Check ($null -eq (Add-ProblemSendReport $kit 'kit: test' @($quiet) @($game) 'Testuser' 'TESTPC-01')) 'a quiet session sends nothing'
Check (@(Get-ChildItem (Get-ProblemSendDir $kit) -Filter *.zip -ErrorAction SilentlyContinue).Count -eq 0) 'and queues nothing'

# A session with problems and a crash record
$bad = New-Log 'longshot_log.2.txt' '22222222222222222222222222222222' @(
    '[hos host] coop: host: player 2 joined: Mido',
    '[hos Presentation Thread] coop: boss: could not move into the boss room; giving up',
    '[hos host] coop: link: lost the server 203.0.113.9:27510',
    '[hos host] coop: net: Mido timed out')
$crash = Join-Path $game 'bug-reports\pending\crash-20261121T180000Z.txt'
[System.IO.File]::WriteAllText($crash, "Exception 0xc0000005 in longshot.exe+0x1234`r`nPath: C:\Users\Testuser\Games\kit\longshot.exe`r`nPC: TESTPC-01`r`nserver 192.168.1.20 port 27510`r`nlast peer Mido; player 4 'Darunia' joined`r`nDarunia left`r`n")
[System.IO.File]::WriteAllText((Join-Path $game 'bug-reports\pending\unclean-20261121T170000Z.txt'), 'unclean')
$zip = Add-ProblemSendReport $kit 'kit: Squadala-v0.11.9-windows (release v0.11.9)' @($quiet, $bad) @($game) 'Testuser' 'TESTPC-01'
Check ($zip -and (Test-Path -LiteralPath $zip)) 'a session with problems queues a zip'
Check ((Split-Path -Leaf $zip) -match '^\d{8}-\d{6}-[0-9a-f]{32}\.zip$') 'named <date>-<report id>.zip'
$files = Read-ZipText $zip
Check ((@($files.Keys | Sort-Object) -join ',') -eq 'crash-record-1.txt,problem-report.txt') 'the report and the new crash record (not the unclean one)'
$pr = $files['problem-report.txt']
Check ($pr -match 'giving up' -and $pr -match '<name> timed out') 'the problem lines, names masked'
Check ($pr -notmatch '203\.0\.113' -and $pr -notmatch 'Mido') 'no address or name in them'
$cr = $files['crash-record-1.txt']
Check ($cr -match 'C:\\Users\\<user>\\Games' -and $cr -match 'PC: <pc>') 'the crash record: user and PC names masked'
Check ($cr -notmatch '192\.168' -and $cr -match '<lan-1>') 'the crash record: addresses masked'
Check ($cr -match 'longshot\.exe\+0x1234') 'the crash record: the crash itself kept'
Check ($cr -notmatch 'Mido|Darunia' -and $cr -match 'last peer <name>') 'the crash record: players'' names masked (from the logs and its own name line)'
Check ($cr -match "The game folder's exefs_switch.txt: none") 'the crash record: no switch table in the game folder, said (fix-crash-record-fatal-text-0144)'
# fix-crash-record-fatal-text-0144: the game folder's exefs_switch.txt beside a crash record: its header and switch lines
# only (masked), both layouts (bug-reports in the game folder, or under diagnostics)
$swFile = Join-Path $game 'exefs_switch.txt'
[System.IO.File]::WriteAllText($swFile, "# exefs_switch.txt 2 2 4`nswitch`t0`tOoT Character Select`nswitch`t1`tC:\Users\Testuser\mods\cheat menu`nwrite`t3c462f0`t00`tgame`nwrite`t3c462f0`t1f`t0`nswitch`t9`tlate`n")
$sw = Get-ProblemExefsSwitchText $crash (New-MaskState) 'Testuser' 'TESTPC-01' $null
Check ($sw -match '2 switch\(es\)' -and $sw -match '# exefs_switch\.txt 2 2 4' -and $sw -match 'switch 0 OoT Character Select' -and $sw -match 'switch 1 C:\\Users\\<user>\\mods') 'the switch table: its header and switch lines, masked'
Check ($sw -notmatch 'write|3c462f0|Testuser|switch 9') 'the switch table: no write line, nothing after the first'
Remove-Item -LiteralPath $swFile
$swGame = Join-Path $tmp 'sw-organized'
$swPend = Join-Path $swGame 'diagnostics\bug-reports\pending'
New-Item -ItemType Directory -Path $swPend -Force | Out-Null
[System.IO.File]::WriteAllText((Join-Path $swGame 'exefs_switch.txt'), "# exefs_switch.txt 2 1 2`nswitch`t0`tOoT Character Select`nwrite`t10`t00`tgame`n")
Check ((Get-ProblemExefsSwitchText (Join-Path $swPend 'crash-20261121T180000Z.txt') (New-MaskState) 'Testuser' 'TESTPC-01' $null) -match '1 switch\(es\)') 'the switch table: the organized layout (diagnostics) finds the game folder'
Check (@(Get-ChildItem (Join-Path $kit 'logs') -Filter 'coop-report-*.zip').Count -eq 1) 'the local coop-report zip is made as before'
Check ((Test-ProblemSendZip $zip 'Testuser' 'TESTPC-01') -eq '') 'the queued zip passes the gate'

# Never the same problem twice
Check ($null -eq (Add-ProblemSendReport $kit '' @($quiet, $bad) @($game) 'Testuser' 'TESTPC-01')) 'the same sessions and crash: nothing new'
$bad2 = New-Log 'longshot_log.3.txt' '33333333333333333333333333333333' @('[hos Presentation Thread] coop: boss: could not move into the boss room; giving up')
Check ($null -eq (Add-ProblemSendReport $kit '' @($bad2) @($game) 'Testuser' 'TESTPC-01')) 'the same problem in a new session: nothing new'
[System.IO.File]::WriteAllText((Join-Path $game 'bug-reports\pending\crash-20261121T190000Z-1234-1.txt'), "Exception again near Mido`r`n")
$onlyCrash = Add-ProblemSendReport $kit 'kit: x' @($quiet, $bad) @($game) 'Testuser' 'TESTPC-01'
$f2 = Read-ZipText $onlyCrash
Check ($f2['crash-record-1.txt'] -match 'again near <name>') 'sessions read before: their names still mask a new crash record'
Check ($onlyCrash -and $f2['problem-report.txt'] -match '1 crash record' -and $f2['crash-record-1.txt'] -match 'again') 'a new crash alone is sent too'
# 0.14.1: only this kit's game's crash records (version: in the kit's version, or made after its install)
$ctmp = Join-Path ([System.IO.Path]::GetTempPath()) ('crash-age-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $ctmp | Out-Null
$cOld = Join-Path $ctmp 'crash-20261119T180000Z.txt'; [System.IO.File]::WriteAllText($cOld, "version: 3.0.0`r`nwhen: 2026-11-19T18:00:00Z`r`nException`r`n")
$cNew = Join-Path $ctmp 'crash-20261210T180000Z.txt'; [System.IO.File]::WriteAllText($cNew, "version: 3.2.0`r`nException`r`n")
$cPlain = Join-Path $ctmp 'crash-20261120T180000Z.txt'; [System.IO.File]::WriteAllText($cPlain, "Exception`r`n")
$inst = [datetime]::SpecifyKind([datetime]'2026-12-10 00:00:00', [DateTimeKind]::Utc)
$kv = 'kit: Squadala 0.14.1 (Longshot 3.2.0)'
Check (-not (Test-ProblemCrashCurrent (Get-Item $cOld) $kv $inst)) 'a crash record of an older version, made before the install: not sent'
Check (Test-ProblemCrashCurrent (Get-Item $cNew) $kv $inst) 'a record of the installed version: sent'
Check (-not (Test-ProblemCrashCurrent (Get-Item $cPlain) '' $inst)) 'a record with no version made before the install: not sent'
Check (Test-ProblemCrashCurrent (Get-Item $cPlain) '' $null) 'no known install time and no version: kept'
Remove-Item -LiteralPath $ctmp -Recurse -Force

# The gate
$g = Join-Path $tmp 'gate'
New-Item -ItemType Directory -Path $g -Force | Out-Null
$head = "Squadala! problem report: 1 new problem(s)`r`nKit: x`r`n`r`n"
New-TestZip "$g\ip.zip" @{ 'problem-report.txt' = $head + '1x coop: lost 203.0.113.9' }
Check ((Test-ProblemSendZip "$g\ip.zip" 'Testuser' 'TESTPC-01') -ne '') 'the gate stops an address'
New-TestZip "$g\user.zip" @{ 'problem-report.txt' = $head + '1x coop: could not write C:\Users\Testuser\x' }
Check ((Test-ProblemSendZip "$g\user.zip" 'Testuser' 'TESTPC-01') -ne '') 'the gate stops a user name'
New-TestZip "$g\pc.zip" @{ 'problem-report.txt' = $head + '1x coop: on TESTPC-01 failed' }
Check ((Test-ProblemSendZip "$g\pc.zip" 'Testuser' 'TESTPC-01') -ne '') 'the gate stops the PC name'
New-TestZip "$g\host.zip" @{ 'problem-report.txt' = $head + '1x coop: lost myhost.duckdns.org' }
Check ((Test-ProblemSendZip "$g\host.zip" 'Testuser' 'TESTPC-01') -ne '') 'the gate stops a host name'
New-TestZip "$g\code.zip" @{ 'problem-report.txt' = $head + '1x coop: failed, invite code: ABCDE-FGHJK-LMNPQ' }
Check ((Test-ProblemSendZip "$g\code.zip" 'Testuser' 'TESTPC-01') -ne '') 'the gate stops an invite code'
New-TestZip "$g\name.zip" @{ 'problem-report.txt' = $head; 'game-log.txt' = 'x' }
Check ((Test-ProblemSendZip "$g\name.zip" 'Testuser' 'TESTPC-01') -like 'file name*') 'the gate stops another file'
New-TestZip "$g\ok.zip" @{ 'problem-report.txt' = $head + '1x coop: lost <public-1>:27510, hookshot_coop.dll' }
Check ((Test-ProblemSendZip "$g\ok.zip" 'Testuser' 'TESTPC-01') -eq '') 'a masked report passes'

# The queue
$dir = Get-ProblemSendDir $kit
$calls = New-Object System.Collections.ArrayList
$retry = { param($z, $u, $i, $id) [void]$calls.Add($id); @{ Result = 'retry'; Why = 'no answer' } }.GetNewClosure()
$r = @(Send-ProblemQueue $kit 'https://reports.example.org/v1/problem-report' $retry)
Check ($r.Count -eq 1 -and $r[0].Result -eq 'retry') 'no network: the first waits and the rest wait with it'
Check (@(Get-ChildItem $dir -Filter *.zip).Count -eq 2) 'both stay queued'
Check ((Get-Content (Join-Path $dir 'result.txt') -TotalCount 1) -match 'not sent yet') 'the result line says so'
$ids = @($zip, $onlyCrash | ForEach-Object { (Split-Path -Leaf $_) -replace '^.*-|\.zip$', '' })
Check ($ids -contains $calls[0]) 'the upload carries the report id'
$sent = { param($z, $u, $i, $id) [void]$calls.Add("$i"); @{ Result = 'sent'; Why = 'report #7' } }.GetNewClosure()
$r = @(Send-ProblemQueue $kit 'https://reports.example.org/v1/problem-report' $sent)
Check ($r.Count -eq 2 -and ($r | Where-Object { $_.Result -ne 'sent' }).Count -eq 0) 'then both go'
Check ($calls[-1] -eq $install) 'with the install id'
Check (@(Get-ChildItem $dir -Filter *.zip).Count -eq 0 -and @(Get-ChildItem (Join-Path $dir 'sent') -Filter *.zip).Count -eq 2) 'a copy of each stays in sent\'
Check (-not (Test-Path (Join-Path $dir '*.tries'))) 'their tries are forgotten'
$sentList = @(Get-Content (Join-Path $game 'bug-reports\coop-sent.txt') -ErrorAction SilentlyContinue)
Check (($sentList -join ',') -in 'crash-20261121T180000Z.txt,crash-20261121T190000Z-1234-1.txt', 'crash-20261121T190000Z-1234-1.txt,crash-20261121T180000Z.txt') 'the sent crash records are listed for the game''s title (coop-sent.txt), by their own names'
Check (-not (Test-Path (Join-Path $dir '*.crashes'))) 'and their lists are gone'
Check ((Get-Content (Join-Path $dir 'result.txt') -TotalCount 1) -match 'sent to the Squadala! team \(report #7\)') 'the result line'
$r = @(Send-ProblemQueue $kit 'https://reports.example.org/v1/problem-report' $sent)
Check ($r.Count -eq 0) 'nothing is sent twice'
Copy-Item "$g\ip.zip" (Join-Path $dir ('20261121-000000-' + ('a' * 32) + '.zip'))
$r = @(Send-ProblemQueue $kit 'https://reports.example.org/v1/problem-report' { throw 'must not be called' })
Check ($r.Count -eq 1 -and $r[0].Result -eq 'held') 'a zip the gate stops is never sent'
Check (@(Get-ChildItem (Join-Path $dir 'held') -Filter *.zip).Count -eq 1) 'it is kept in held\'
Copy-Item "$g\ok.zip" (Join-Path $dir ('20261121-000001-' + ('b' * 32) + '.zip'))
$r = @(Send-ProblemQueue $kit 'https://reports.example.org/v1/problem-report' { @{ Result = 'refused'; Why = 'answer 422' } })
Check ($r[0].Result -eq 'refused' -and @(Get-ChildItem (Join-Path $dir 'held') -Filter *.zip).Count -eq 2) 'a zip the bot refuses is held, not retried'
Copy-Item "$g\ok.zip" (Join-Path $dir ('20261121-000002-' + ('c' * 32) + '.zip'))
$script:SendMaxTries = 2
[void](Send-ProblemQueue $kit 'https://reports.example.org/v1/problem-report' $retry)
$r = @(Send-ProblemQueue $kit 'https://reports.example.org/v1/problem-report' $retry)
Check ($r[0].Result -eq 'gave up') 'one that never goes is given up after its tries (kept)'
$script:SendMaxTries = 30
Copy-Item "$g\ok.zip" (Join-Path $dir ('20261121-000003-' + ('d' * 32) + '.zip'))
[void](Set-ProblemSendChoice $kit $false)
$r = @(Send-ProblemQueue $kit 'https://reports.example.org/v1/problem-report' { throw 'must not be called' })
Check ($r.Count -eq 0) 'sending off: nothing goes'
[void](Set-ProblemSendChoice $kit $true)
$r = @(Send-ProblemQueue $kit '' { throw 'must not be called' })
Check ($r[0].Result -eq 'retry') 'no address: kept for later'

# One real upload (a listener on 127.0.0.1 answering as the bot does)
$listener = New-Object System.Net.Sockets.TcpListener([System.Net.IPAddress]::Loopback, 0)
$listener.Start()
$port = $listener.LocalEndpoint.Port
$ps = [powershell]::Create()
[void]$ps.AddScript({
    param($l)
    $c = $l.AcceptTcpClient()
    $s = $c.GetStream()
    $buf = New-Object byte[] 65536
    $got = New-Object System.IO.MemoryStream
    $deadline = (Get-Date).AddSeconds(10)
    while ((Get-Date) -lt $deadline) {
        if ($s.DataAvailable) { $n = $s.Read($buf, 0, $buf.Length); $got.Write($buf, 0, $n) } else { Start-Sleep -Milliseconds 50 }
        $t = [System.Text.Encoding]::ASCII.GetString($got.ToArray())
        $i = $t.IndexOf("`r`n`r`n")
        if ($i -ge 0 -and $t -match 'Content-Length: (\d+)' -and $got.Length -ge $i + 4 + [int]$Matches[1]) { break }
    }
    $body = '{"ok": true, "report": 12}'
    $out = [System.Text.Encoding]::ASCII.GetBytes("HTTP/1.1 200 OK`r`nContent-Type: application/json`r`nContent-Length: $($body.Length)`r`nConnection: close`r`n`r`n$body")
    $s.Write($out, 0, $out.Length)
    $c.Close()
    [System.Text.Encoding]::ASCII.GetString($got.ToArray())
}).AddArgument($listener)
$async = $ps.BeginInvoke()
$res = Send-ProblemZip "$g\ok.zip" "http://127.0.0.1:$port/v1/problem-report" $install ('e' * 32) 10000
$req = "$($ps.EndInvoke($async))"
$ps.Dispose(); $listener.Stop()
Check ($res.Result -eq 'sent' -and $res.Why -eq 'report #12') 'a real upload: the bot''s answer read'
Check ($req -match '^POST /v1/problem-report HTTP/1\.1') 'POST to the path'
Check ($req -match 'Content-Type: application/zip' -and $req -match "X-Squadala-Install: $install" -and $req -match "X-Squadala-Report: e{32}") 'the headers'
Check ($req -match 'PK\x03\x04') 'the zip itself'
$res = Send-ProblemZip "$g\ok.zip" "http://127.0.0.1:$port/v1/problem-report" $install ('e' * 32) 2000
Check ($res.Result -eq 'retry') 'nobody listening: tried again later'

# The script as the kit runs it (start.ps1 5b, problem-report.cmd): a child PowerShell, input redirected (no console).
# Up to fix-auto-reports, dot-sourcing problem-report.ps1 reset this script's -AtStart and -Turn, so these did nothing.
$psExe = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe"
$kit2 = Join-Path $tmp 'kit2'
New-Item -ItemType Directory -Path (Join-Path $kit2 'logs') -Force | Out-Null
$saved = @($env:OOT_COOP_KIT, $env:OOT_COOP_PROBLEM_SEND_URL, $env:OOT_COOP_PROBLEM_ADDRESS_LOOKUP)
$env:OOT_COOP_KIT = $kit2; $env:OOT_COOP_PROBLEM_SEND_URL = 'http://127.0.0.1:1/v1/problem-report'; $env:OOT_COOP_PROBLEM_ADDRESS_LOOKUP = 'off'
function Invoke-Kit([string]$Script, [string[]]$KitArgs) {
    @('' | & $psExe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $scripts $Script) @KitArgs 2>&1 | ForEach-Object { "$_" })
}
$sf2 = Get-ProblemSendStateFile $kit2
$out = Invoke-Kit 'problem-send.ps1' @('-AtStart')
Check ([bool]($out -match '^Send automatic problem reports to the Squadala team\? \(Y/n\)$')) 'run as the kit: -AtStart asks'
$st = Read-ProblemSendState $sf2
Check ([bool]($out -match 'no console: yes') -and $st.send -eq 'on' -and $st.ask -eq 2 -and $st.install) 'no console: yes (the default), kept'
$out = Invoke-Kit 'problem-send.ps1' @('-AtStart')
Check (-not ($out -match '\(Y/n\)')) 'answered: not asked again'
$null = Invoke-Kit 'problem-report.ps1' @('off')
Check ((Read-ProblemSendState $sf2).send -eq 'off') 'problem-report.cmd off turns sending off too'
$out = Invoke-Kit 'problem-send.ps1' @('-AtStart')
Check (-not ($out -match '\(Y/n\)') -and (Read-ProblemSendState $sf2).send -eq 'off') 'off by hand: stays off, not asked again'
$null = Invoke-Kit 'problem-report.ps1' @('send')
Check ((Read-ProblemSendState $sf2).send -eq 'on') 'problem-report.cmd send turns sending on'
$null = Invoke-Kit 'problem-send.ps1' @('nosend')
Check ((Read-ProblemSendState $sf2).send -eq 'off') 'problem-send.ps1 nosend'
# a kit that answered the old default-no question (no 'ask' kept) is asked once again
[System.IO.File]::WriteAllText($sf2, '{"send":"off","install":"","asked":"2026-12-01","crashes":[]}')
$out = Invoke-Kit 'problem-send.ps1' @('-AtStart')
Check ([bool]($out -match '\(Y/n\)') -and (Read-ProblemSendState $sf2).send -eq 'on') 'an old answer: asked once again'
$null = Invoke-Kit 'problem-report.ps1' @('note', 'off')
Check ((Read-ProblemSendState $sf2).note -eq 'off') 'problem-report.cmd note off'
$null = Invoke-Kit 'problem-report.ps1' @('note', 'on')
Check ((Read-ProblemSendState $sf2).note -eq 'on') 'problem-report.cmd note on'
$env:OOT_COOP_KIT, $env:OOT_COOP_PROBLEM_SEND_URL, $env:OOT_COOP_PROBLEM_ADDRESS_LOOKUP = $saved

# No kit script dot-sources a script whose param() names one of its own parameters (that rebinds the caller's).
$params = @{}
$kitFiles = @(Get-ChildItem -LiteralPath $scripts -Filter *.ps1)
foreach ($f in $kitFiles) {
    $ast = [System.Management.Automation.Language.Parser]::ParseFile($f.FullName, [ref]$null, [ref]$null)
    $params[$f.Name] = if ($ast.ParamBlock) { @($ast.ParamBlock.Parameters | ForEach-Object { $_.Name.VariablePath.UserPath }) } else { @() }
}
$clash = @()
foreach ($f in $kitFiles) {
    foreach ($m in [regex]::Matches((Get-Content -Raw -LiteralPath $f.FullName), '\. \(Join-Path \$PSScriptRoot ''([\w.-]+\.ps1)''\)')) {
        $t = $m.Groups[1].Value
        $both = @($params[$t] | Where-Object { $params[$f.Name] -contains $_ })
        if ($both -and -not ($f.Name -eq 'problem-send.ps1' -and $t -eq 'problem-report.ps1')) { $clash += "$($f.Name) . $t ($($both -join ','))" }
    }
}
Check ($clash.Count -eq 0) "no dot-sourced script rebinds its caller's parameters $($clash -join '; ')"

# fix-stuck-load-0141: a load that never ended (the module's stuck record in coop-stuck) goes with the missing files of that load
$stuckLog = New-Log 'longshot_log.5.txt' '55555555555555555555555555555555' @(
    '[hos Resource Memory] fs: OpenFile(content:/Tex/Before_Alb.bntx): not found: neither the game nor any mod has it (1 such opens so far)',
    '[hos sead::MainThread] coop: native ui: the title''s menu is gone: screens handed out once the game''s HUD screen has run',
    '[hos sead::MainThread] coop: native ui: scene load began (Sequence_IsLoadingBanc): no screen''s layout is called into until it ends',
    '[hos host] coop: save: the slot read from C:\Users\Testuser\saves',
    '[hos ARes Loading 1] fs: OpenFile(content:/Tex/Mt_Missing_Alb.bntx): not found: neither the game nor any mod has it (2 such opens so far)',
    '[hos Presentation Thread] warning: coop: stuck load: a scene load (the game''s Sequence_IsLoadingBanc) has run 120 s and not ended')
New-Item -ItemType Directory -Path (Join-Path $game 'bug-reports\coop-stuck') -Force | Out-Null
[System.IO.File]::WriteAllText((Join-Path $game 'bug-reports\coop-stuck\stuck-20261121T200000Z.txt'), "a scene load has run 120 s and not ended at C:\Users\Testuser\x`r`n")
$stuckZip = Add-ProblemSendReport $kit 'kit: x' @($stuckLog) @($game) 'Testuser' 'TESTPC-01'
$sf = if ($stuckZip) { Read-ZipText $stuckZip } else { @{} }
$st = "$($sf['crash-record-1.txt'])"
Check ($st.StartsWith('stuck-20261121T200000Z.txt') -and $st -match 'C:\\Users\\<user>\\x') 'a stuck-load record is sent as a record, masked'
Check ($st -match 'not found'' lines of that load: 1' -and $st -match 'Mt_Missing_Alb' -and $st -notmatch 'Before_Alb') 'with the missing files of that load only'
Check ($st -match "last 3 'coop:' line\(s\) before the stuck line" -and $st -match 'saves' -and $st -notmatch 'Testuser') 'and the coop: lines before it, masked'
Check ((Test-ProblemSendZip $stuckZip 'Testuser' 'TESTPC-01') -eq '') 'the stuck record''s zip passes the gate'
Check ($null -eq (Add-ProblemSendReport $kit 'kit: x' @($stuckLog) @($game) 'Testuser' 'TESTPC-01')) 'and is never sent twice'

# tooling-stuck-load-record-0143 (row 952): a first load from the boot title: the boot's load ran on with no new 'began'
# line, so its probes are not that load's; the load starts where the title's menu went away
$bootLog = New-Log 'longshot_log.6.txt' '66666666666666666666666666666666' @(
    '[hos sead::MainThread] coop: native ui: scene load began (Sequence_IsLoadingBanc): no screen''s layout is called into until it ends',
    '[hos ARes Loading 1] fs: OpenFile(content:/Tex/Boot_Probe_Alb.bntx): not found: neither the game nor any mod has it (38 such opens so far)',
    '[hos sead::MainThread] coop: native ui: the title''s menu is gone: screens handed out once the game''s HUD screen has run',
    '[hos ARes Loading 1] fs: OpenFile(content:/Tex/After_Title_Alb.bntx): not found: neither the game nor any mod has it (39 such opens so far)',
    '[hos Presentation Thread] warning: coop: stuck load: a scene load (the game''s Sequence_IsLoadingBanc) has run 120 s and not ended')
$bl = Get-ProblemStuckLines @($bootLog)
Check (@($bl.Fs).Count -eq 1 -and $bl.Fs[0] -match 'After_Title_Alb' -and $bl.Note -eq '') 'boot title: the boot''s probes are not sent; the load starts at the menu''s going'
Check (@($bl.Coop).Count -eq 2 -and $bl.Coop[1] -match 'menu is gone') 'boot title: the coop: lines before the stuck line'
$noTitleLog = New-Log 'longshot_log.7.txt' '77777777777777777777777777777777' @(
    '[hos sead::MainThread] coop: native ui: scene load began (Sequence_IsLoadingBanc): no screen''s layout is called into until it ends',
    '[hos ARes Loading 1] fs: OpenFile(content:/Tex/Boot_Probe_Alb.bntx): not found: neither the game nor any mod has it (38 such opens so far)',
    '[hos Presentation Thread] warning: coop: stuck load: a scene load (the game''s Sequence_IsLoadingBanc) has run 120 s and not ended')
$nt = Get-ProblemStuckLines @($noTitleLog)
Check (@($nt.Fs).Count -eq 0 -and $nt.Note -eq 'no load start found after the title') 'no menu-gone line: no boot lines, said so'
# fix-stuck-load-title-subscreen-0144: the load starts at the title screen's going (after an Options page's menu-gone
# line), and the periodic coop: lines are not among the last 30
$pageLog = New-Log 'longshot_log.8.txt' '88888888888888888888888888888888' @(
    '[hos sead::MainThread] coop: native ui: the title''s menu is gone: screens handed out once the game''s HUD screen has run',
    '[hos ARes Loading 1] fs: OpenFile(content:/Tex/Options_Page_Alb.bntx): not found: neither the game nor any mod has it (1 such opens so far)',
    '[hos sead::MainThread] coop: title: the title screen is gone (a file''s load starts, or the game ends; the focus was last on button 0)',
    '[hos coop] coop: mem: commit_free=5000 ours=1 actors=2 notes=3',
    '[hos coop] coop: memory: screen heap 12 MB',
    '[hos ARes Loading 1] fs: OpenFile(content:/Tex/Picked_Alb.bntx): not found: neither the game nor any mod has it (2 such opens so far)',
    '[hos Presentation Thread] warning: coop: stuck load: a scene load (the game''s Sequence_IsLoadingBanc) has run 120 s and not ended')
$pl = Get-ProblemStuckLines @($pageLog)
Check (@($pl.Fs).Count -eq 1 -and $pl.Fs[0] -match 'Picked_Alb') 'title page: the load starts where the title screen went'
Check (@($pl.Coop).Count -eq 2 -and $pl.Coop[1] -match 'title screen is gone') 'title page: periodic coop: lines left out'
Remove-Item -LiteralPath $bootLog, $noTitleLog, $pageLog -Force -ErrorAction SilentlyContinue

# tooling-devlost-context-0141: a 'device lost' crash record goes with the last 60 log lines of its run before it and the GPU lines, masked
# (fix-igpu-wmma-network-stub-0143: 60 lines; the GPU path's start lines, the last allowance and memory lines among the GPU lines)
$dlLines = @('[hos Presentation Thread] vulkan: GPU: NVIDIA Test 9000, driver 999.1, VRAM 2.6 of 30.7 GB',
        '[hos Presentation Thread] vk: native matrix multiplies on (WMMA 16x16x16 through workgroup tiles, a, b)',
        '[hos Presentation Thread] vk: GPU hang watch: work that finishes nothing for 30 s ends the game (gpu_hang_seconds)',
        '[hos Presentation Thread] vk: RX_VK_CHECKPOINTS: VK_AMD_buffer_marker, a marker before each draw and dispatch (memory type 3)',
        '[hos Presentation Thread] vk: integrated GPU or AMD RDNA 3: the Render resolution networks take the plain upscale (RX_VK_NETWORK_KEEP=all keeps them)',
        "[hos Presentation Thread] vk: over the driver's video-memory allowance (2.5 of 2.0 GB)",
        '[hos coop] coop: mem: commit_free=5000 ours=1 actors=2 notes=3') +
    @(1..65 | ForEach-Object { "[hos host] frame line $_ of C:\Users\Testuser\game" }) +
    @("[hos Presentation Thread] vk: over the driver's video-memory allowance (3.1 of 2.0 GB)", '[hos coop] coop: mem: commit_free=900 ours=1 actors=2 notes=3',
      '[hos host] net: peer 192.168.7.8 gone', '[hos Presentation Thread] error: VK_ERROR_DEVICE_LOST (VkResult -4)')
$dlLog = New-Log 'longshot_log.6.txt' '66666666666666666666666666666666' $dlLines
$pend = Get-KitCrashPendingDir $game
New-Item -ItemType Directory -Path $pend -Force | Out-Null
[System.IO.File]::WriteAllText((Join-Path $pend 'crash-20261122T100000Z.txt'), "reason: device lost`r`nrun_id: 66666666666666666666666666666666`r`nlog: C:\Users\Testuser\logs\longshot_log.6.txt`r`n")
[System.IO.File]::WriteAllText((Join-Path $pend 'crash-20261122T110000Z.txt'), "reason: exception`r`nrun_id: 66666666666666666666666666666666`r`n")
$dlZip = Add-ProblemSendReport $kit 'kit: x' @($dlLog) @($game) 'Testuser' 'TESTPC-01'
$df = if ($dlZip) { Read-ZipText $dlZip } else { @{} }
$d1 = "$($df['crash-record-1.txt'])"; $d2 = "$($df['crash-record-2.txt'])"
Check ($d1 -match 'device lost' -and $d1 -match 'frame line 65 ' -and $d1 -match 'frame line 9 ' -and $d1 -notmatch 'frame line 8 ' -and $d1 -match 'DEVICE_LOST') 'a device-lost record comes with the last 60 lines before it'
Check ($d1 -match 'GPU / driver lines: 7' -and $d1 -match 'NVIDIA Test 9000, driver 999\.1') 'and the GPU and driver lines'
Check ($d1 -match 'native matrix multiplies on \(WMMA' -and $d1 -match 'GPU hang watch: work' -and $d1 -match 'RX_VK_CHECKPOINTS: VK_AMD_buffer_marker' -and $d1 -match 'integrated GPU or AMD RDNA 3: the Render resolution') 'the GPU path start lines among them'
Check ($d1 -match 'allowance \(3\.1 of' -and $d1 -notmatch 'allowance \(2\.5 of' -and $d1 -match 'commit_free=900 ' -and $d1 -notmatch 'commit_free=5000 ') 'the last allowance and memory lines, not the first'
Check ($d1 -match 'C:\\Users\\<user>\\game' -and $d1 -notmatch 'Testuser' -and $d1 -notmatch '192\.168\.7\.8') 'masked (names, addresses)'
Check ($d2 -notmatch 'frame line' -and $d2 -notmatch 'GPU / driver') 'another reason gets none'
Check ((Test-ProblemSendZip $dlZip 'Testuser' 'TESTPC-01') -eq '') 'the device-lost zip passes the gate'

# fix-devlost-writeback-gap-0144 (rows 957, 1152): the memory side's last lines among the GPU lines, and the System log's display
# events of the 10 minutes before the record's 'when:' (4101 and nvlddmkm: time, id and source only), through a stand-in reader
$gapLines = @('[hos Presentation Thread] vulkan: GPU: NVIDIA Test 3070, driver 999.2, VRAM 2.0 of 8.0 GB',
        '[hos Presentation Thread] vk: sparse mirrors: unbound 600+ submissions 1 (10 MB)', '[hos Presentation Thread] vk: imports: 3 (old)',
        '[hos Presentation Thread] vk: drawn parts: 1 (old)') +
    @(1..70 | ForEach-Object { "[hos host] gap line $_" }) +
    @('[hos Presentation Thread] vk: sparse mirrors: unbound 600+ submissions 45 (1040 MB)', '[hos Presentation Thread] vk: imports: 52, 19 retired given back (524 MB)',
      '[hos Presentation Thread] vk: write-backs left out (600 submits): 12', '[hos Presentation Thread] vk: drawn parts: 4 (8 MB)',
      '[hos Presentation Thread] error: VK_ERROR_DEVICE_LOST (VkResult -4)', '[hos Presentation Thread] vk: device lost: reading the checkpoints',
      '[hos Presentation Thread] vk: device lost: memory: sparse binds signalled 548, done 547; recording 70123, GPU done 70121; dead blocks 45, frees waiting 3; blocks grown at the last submission 12 (recording 70123); last write-back: pool 0x2c0000000, 8101 KB, diff, drawn parts yes',
      '[hos Presentation Thread] vk: device lost: 2 checkpoints (9000 markers set)')
$gapLog = New-Log 'longshot_log.8.txt' '88888888888888888888888888888888' $gapLines
$script:evAsked = @()
$script:ProblemEventReader = { param([hashtable]$Filter)
    $script:evAsked += ,$Filter
    $mk = { param($t, $id, $src) [pscustomobject]@{ TimeCreated = ([datetime]::SpecifyKind([datetime]$t, [DateTimeKind]::Utc)).ToLocalTime(); Id = $id; ProviderName = $src } }
    if ($Filter.Id -eq 4101) { @((& $mk '2026-12-12T09:58:30' 4101 'Display'), (& $mk '2026-12-12T09:58:30' 4101 'Display')) }
    elseif ($Filter.ProviderName -eq 'nvlddmkm') { @((& $mk '2026-12-12T09:58:29' 153 'nvlddmkm')) }
}
[System.IO.File]::WriteAllText((Join-Path $pend 'crash-20261212T100100Z.txt'), "when: 2026-12-12T10:00:00Z`r`nreason: device lost`r`nrun_id: 88888888888888888888888888888888`r`n")
$gl = Get-ProblemDevLostLines (Join-Path $pend 'crash-20261212T100100Z.txt') @($gapLog)
$gj = @($gl.Gpu) -join "`n"
Check ($gj -match 'unbound 600\+ submissions 45 ' -and $gj -notmatch 'submissions 1 \(' -and $gj -match 'imports: 52' -and $gj -notmatch 'imports: 3 ' -and
       $gj -match 'write-backs left out \(600' -and $gj -match 'drawn parts: 4 ' -and $gj -notmatch 'drawn parts: 1 ' -and $gj -match 'device lost: memory: sparse binds signalled 548') 'gap: the last sparse mirrors, imports, write-backs left out, drawn parts and memory lines among the GPU lines'
Check (@($gl.Tail).Count -eq 61 -and $gl.Tail[-1] -match 'checkpoints \(9000') 'gap: 60 lines before the last device-lost line'
Check (@($gl.Events).Count -eq 2 -and $gl.Events[0] -eq '20261212T095829Z event 153 nvlddmkm' -and $gl.Events[1] -eq '20261212T095830Z event 4101 Display') 'gap: the display events, once each, in time order, time id and source only'
Check (@($script:evAsked).Count -eq 2 -and @($script:evAsked | Where-Object { $_.LogName -eq 'System' -and
        ([datetime]$_.EndTime).ToUniversalTime() -eq [datetime]::new(2026, 12, 12, 10, 0, 0, [DateTimeKind]::Utc) -and
        ([datetime]$_.StartTime).ToUniversalTime() -eq [datetime]::new(2026, 12, 12, 9, 50, 0, [DateTimeKind]::Utc) }).Count -eq 2) 'gap: the System log, the 10 minutes before the record''s when'
# fix-devlost-late-value-free-0144 (rows 1716 1618 1542, patches-v4 0085): the device-lost report's second memory line (late
# recordings) is the last memory line among the GPU lines; the first (sparse binds) stays in the tail. Record and log removed after
$lateLog = New-Log 'longshot_log.9.txt' '99999999999999999999999999999999' (@('[hos Presentation Thread] vulkan: GPU: AMD Radeon Test 5600, driver 1.2.3, VRAM 5.0 of 6.0 GB') +
    @(1..10 | ForEach-Object { "[hos host] late line $_" }) +
    @('[hos Presentation Thread] error: VK_ERROR_DEVICE_LOST (VkResult -4)',
      '[hos Presentation Thread] vk: device lost: memory: sparse binds signalled 548, done 547; recording 70123, GPU done 70121; dead blocks 45, frees waiting 3; blocks grown at the last submission 12 (recording 70123); last write-back: none',
      '[hos Presentation Thread] vk: device lost: memory: late recordings 3 (last at recording 70120, value 70118 under signal 70119); frees held by the fence 41 (compaction passes 1, images 38, arenas 2), last at recording 70120; compaction: run 4, last pass ended at recording 70121, 5 blocks (160 MB) given back, GPU done 70119; video memory 4710 MB used, driver allowance 4710 MB (taken as 4239), 812 MB free in blocks',
      '[hos Presentation Thread] vk: device lost: 2 checkpoints (9000 markers set)'))
$lateRec = Join-Path $pend 'crash-20261212T110100Z.txt'
[System.IO.File]::WriteAllText($lateRec, "when: 2026-12-12T11:00:00Z`r`nreason: device lost`r`nrun_id: 99999999999999999999999999999999`r`n")
$ll = Get-ProblemDevLostLines $lateRec @($lateLog)
$lj = @($ll.Gpu) -join "`n"; $lt = @($ll.Tail) -join "`n"
Check ($lj -match 'device lost: memory: late recordings 3 \(last at recording 70120, value 70118 under signal 70119\)' -and $lj -match '5 blocks \(160 MB\) given back' -and
       $lt -match 'memory: sparse binds signalled 548' -and $lt -match 'memory: late recordings 3 ' -and $ll.Tail[-1] -match 'checkpoints \(9000') 'late: the late recordings line among the GPU lines, both memory lines in the tail'
Remove-Item -LiteralPath $lateRec, $lateLog -Force
# build-devlost-fault-map-0144 (patches-v4 0086): the renderer's fault map start line is among the GPU lines (its first)
Check ($script:DevLostGpuFirst -contains 'vk: fault map:') 'fault map: its start line among the device-lost GPU lines'
# fix-devlost-dlss-evaluate-0152 (row 2553): the last line of each DLSS kind is among them, and the GPU's own name line beside them
$dssLog = Join-Path $pend 'dlss_log.txt'
$dssRec = Join-Path $pend 'crash-20261226T001057Z.txt'
[System.IO.File]::WriteAllText($dssRec, "when: 2026-12-26T00:10:54Z`r`nreason: device lost`r`nrun_id: 77777777777777777777777777777777`r`n")
[System.IO.File]::WriteAllText($dssLog, ((@('[hos host] run_id: 77777777777777777777777777777777', '[hos host] vk: device 0: NVIDIA Test 9000, driver 0x1',
    '[hos host] vk: async DLSS: on, a compute queue for it (RX_VK_ASYNC_DLSS=0: off)', '[hos host] vk: NVIDIA DLSS: feature 1 made (first): 1280x720',
    '[hos host] vk: NVIDIA DLSS: feature 2 made (size): 1707x960', '[hos host] vk: DLSS Frame Gen (NGX): inputs 1707x960',
    '[hos host] vk: async DLSS: DLSS on the graphics queue now: frame generation') + @(1..79 | ForEach-Object { "[hos host] vk: GPU line $_" }) +
    '[hos host] vk: device lost: 2 checkpoints (9000 markers set)') -join "`r`n"))
$dj = @((Get-ProblemDevLostLines $dssRec @($dssLog)).Gpu) -join "`n"
Check ($dj -match 'graphics queue now: frame generation' -and $dj -match 'feature 2 made' -and $dj -match 'Frame Gen \(NGX\): inputs' -and $dj -match 'NVIDIA Test 9000' -and
       $dj -notmatch 'a compute queue for it' -and $dj -notmatch 'feature 1 made') 'dlss: the last line of each DLSS kind among the device-lost GPU lines'
Check ($script:DevLostGpuFirst.Count + $script:DevLostGpuLast.Count + 3 -le $script:DevLostGpuMax) 'dlss: every named line fits beside the GPU name lines'
Remove-Item -LiteralPath $dssRec, $dssLog -Force
$script:ProblemEventReader = { param([hashtable]$Filter) throw 'no such source' }
Check (@((Get-ProblemDevLostLines (Join-Path $pend 'crash-20261212T100100Z.txt') @($gapLog)).Events).Count -eq 0) 'gap: no events readable: none, no error'
$script:ProblemEventReader = { param([hashtable]$Filter) if ($Filter.Id -eq 4101) { [pscustomobject]@{ TimeCreated = [datetime]::new(2026, 12, 12, 9, 59, 0, [DateTimeKind]::Utc).ToLocalTime(); Id = 4101; ProviderName = 'Display' } } }
$gZip = Add-ProblemSendReport $kit 'kit: x' @($gapLog) @($game) 'Testuser' 'TESTPC-01'
$gf = if ($gZip) { Read-ZipText $gZip } else { @{} }
$g1 = "$(@($gf.Keys | Where-Object { $_ -like 'crash-record-*' } | ForEach-Object { $gf[$_] }) -join "`n")"
Check ($g1 -match 'Windows display events \(4101, nvlddmkm\) in the 10 minutes before it: 1' -and $g1 -match '20261212T095900Z event 4101 Display') 'gap: the events go in the crash record'
Check ($gZip -and (Test-ProblemSendZip $gZip 'Testuser' 'TESTPC-01') -eq '') 'gap: its zip passes the gate'
$script:ProblemEventReader = { param([hashtable]$Filter) @() }

# fix-devlost-no-log-context-0152 (rows 2169 2172): a run whose id is thousands of lines into a shared run log (Restart now) is
# found, with its own lines only; no log of the run: the events, the cards and a line saying so, never another run's tail
$ra = 'a1' * 16; $rb = 'b2' * 16; $rc = 'c3' * 16
$shLines = @('[hos host] vulkan: GPU: First Run Card, driver 1') + @(1..500 | ForEach-Object { "[hos host] first run $_" }) +
    @('[hos host] error: VK_ERROR_DEVICE_LOST first', "[hos host] run_id: $rb", '[hos host] vulkan: GPU: Second Run Card, driver 2') +
    @(1..5 | ForEach-Object { "[hos host] second run $_" }) + @("[hos host] coop: the last crash was run_id: $rc", '[hos host] error: VK_ERROR_DEVICE_LOST second', "[hos host] run_id: $('d4' * 16)", '[hos host] third run', '[hos host] error: VK_ERROR_DEVICE_LOST third')
$shLog = New-Log 'squadala-run.log' $ra $shLines
$shRec = Join-Path $pend 'crash-20261212T120000Z.txt'
[System.IO.File]::WriteAllText($shRec, "when: 2026-12-12T12:00:00Z`r`nreason: device lost`r`nrun_id: $rb`r`nlog: longshot_log.txt`r`n")
$sh = Get-ProblemDevLostLines $shRec @($shLog)
Check (@($sh.Tail).Count -eq 9 -and $sh.Tail[-1] -match 'LOST second' -and "$($sh.Tail)" -notmatch 'first run|third' -and "$($sh.Gpu)" -match 'Second Run Card' -and "$($sh.Gpu)" -notmatch 'First Run Card') 'no log: a run started again in the same log is found, its own lines only'
$r1 = Get-ProblemCrashedRun $ra '' @($shLog)
Check (@($r1.Lines).Count -ge 503 -and $r1.Lines[0] -match $ra -and "$($r1.Lines)" -notmatch 'second run') 'no log: the first run ends where the next one starts'
$other = New-Log 'longshot_log.txt' $ra @('[hos host] other run line', '[hos host] error: VK_ERROR_DEVICE_LOST other')
Check ($null -eq (Get-ProblemCrashedRun $rc 'longshot_log.txt' @($shLog, $other))) 'no log: another run with the named file is not taken (nor a line that quotes the id)'
Check ($null -eq (Get-ProblemCrashedRun '' 'longshot_log.txt' @($other))) 'no log: a record without an id does not take a log that has one'
Remove-Item -LiteralPath $shRec
[System.IO.File]::WriteAllText((Join-Path $pend 'crash-20261212T121000Z.txt'), "when: 2026-12-12T10:00:00Z`r`nreason: device lost`r`nrun_id: $rc`r`nlog: longshot_log.txt`r`n")
$script:ProblemEventReader = { param([hashtable]$Filter) if ($Filter.Id -eq 4101) { [pscustomobject]@{ TimeCreated = [datetime]::new(2026, 12, 12, 9, 59, 0, [DateTimeKind]::Utc).ToLocalTime(); Id = 4101; ProviderName = 'Display' } } }
$nZip = Add-ProblemSendReport $kit 'kit: x' @($other) @($game) 'Testuser' 'TESTPC-01'
$script:ProblemEventReader = { param([hashtable]$Filter) @() }
$nf = if ($nZip) { Read-ZipText $nZip } else { @{} }
$n1 = "$(@($nf.Keys | Where-Object { $_ -like 'crash-record-*' } | ForEach-Object { $nf[$_] }) -join "`n")"
Check ($n1 -match "crashed run's log was not found \(looked in 1 log file\(s\)\)" -and $n1 -match '20261212T095900Z event 4101 Display' -and $n1 -notmatch 'other run line|LOST other') 'no log: the record says so, the display events still go, no other run lines'
Check ($n1 -match "graphics cards: 2" -and $n1 -match 'NVIDIA Test 9000, driver 32\.0\.15 build 6094' -and $n1 -match 'Test Radeon, driver not known') 'no log: the cards and drivers still go'
Check ($nZip -and (Test-ProblemSendZip $nZip 'Testuser' 'TESTPC-01') -eq '') 'no log: its zip passes the gate'
& {   # -All: the running game's log and Longshot 4's own rotated logs, which the reports leave out
    function Get-KitLogGameExes { @() }
    function Get-KitV4Install { 'v4' }
    function Get-KitV4Layouts { 'lay' }
    function Get-KitV4LogFiles { [pscustomobject]@{ File = (Get-Item -LiteralPath $shLog); Sub = 'run' }; [pscustomobject]@{ File = (Get-Item -LiteralPath $other); Sub = 'game' } }
    $few = @(Get-ProblemLogs $kit -Running $true); $all = @(Get-ProblemLogs $kit -All -Running $true)
    Check ($few -notcontains $shLog -and $few -notcontains $other -and $all -contains $shLog -and $all -contains $other) 'no log: a crashed run is looked for in the running game''s and the game folder''s logs too'
}
# review-fix-devlost-no-log-context-0152: a name with an accent, joined long before the tail, is masked in it (the log is UTF-8)
$zoe = 'Zo' + [char]0xE9 + 'Link'
$rz = 'e5' * 16
$zLog = New-Log 'squadala-run.log' $rz (@("[hos Main] coop: player 2 joined: $zoe") + @(1..80 | ForEach-Object { "[hos Main] line $_" }) + @("[hos Main] coop: waiting for $zoe now", '[hos host] error: VK_ERROR_DEVICE_LOST'))
[System.IO.File]::WriteAllText((Join-Path $pend 'crash-20261212T122000Z.txt'), "when: 2026-12-12T12:20:00Z`r`nreason: device lost`r`nrun_id: $rz`r`nlog: longshot_log.txt`r`n")
$zZip = Add-ProblemSendReport $kit 'kit: x' @($zLog) @($game) 'Testuser' 'TESTPC-01'
$zf = if ($zZip) { Read-ZipText $zZip } else { @{} }
$z1 = "$(@($zf.Keys | Where-Object { $_ -like 'crash-record-*' } | ForEach-Object { $zf[$_] }) -join "`n")"
Check ($z1 -match 'coop: waiting for <name> now' -and $z1 -notmatch 'Link now') 'no log: a player name with an accent is masked in the run''s lines'
$long = New-Log 'longshot_log.7.txt' $rz (@('[hos host] vulkan: GPU: Long Card') + @(1..300 | ForEach-Object { "[hos Main] line $_" }) + @('[hos host] error: VK_ERROR_DEVICE_LOST'))
$h0, $t0max = $script:ProblemRunHead, $script:ProblemRunTail
$script:ProblemRunHead = 10; $script:ProblemRunTail = 100
$lr = Get-ProblemCrashedRun $rz '' @((Join-Path $game 'gone.txt'), $long)
$script:ProblemRunHead, $script:ProblemRunTail = $h0, $t0max
Check (@($lr.Lines).Count -eq 110 -and $lr.Lines[1] -match 'Long Card' -and $lr.Lines[-1] -match 'DEVICE_LOST') 'no log: of a huge run only its first and last lines are kept, a log that is gone is passed over'
Remove-Item -LiteralPath $shLog, $other, $long -ErrorAction SilentlyContinue
# fix-devlost-w5700-over-share-r2-0152 (row 2147): a sent record of a lost device leaves the mark the next start's fault map reads
# (kit-paths.ps1 Test-KitV4DevLostSeen), whether or not the record is still there; another crash leaves none
Check (-not (Test-Path -LiteralPath $env:SQUADALA_HOME)) 'mark: no Squadala home so far: the sends above made none'
New-Item -ItemType Directory -Path $env:SQUADALA_HOME -Force | Out-Null
$sqJson = Join-Path $env:SQUADALA_HOME 'install.json'
$kitM = Join-Path $tmp 'kitM'
New-Item -ItemType Directory -Path (Get-ProblemSendDir $kitM) -Force | Out-Null
[void](Set-ProblemSendChoice $kitM $true)
$sentM = { param($z, $u, $i, $id) @{ Result = 'sent'; Why = '' } }
$n = 0
foreach ($m in @(@('crash-20261220T100000Z.txt', 'reason: exception', $false), @('unclean-20261220T100000Z.txt', "reason: device lost`r`nlog_tail_device_lost: no", $false),
                 @('crash-20261220T110000Z.txt', 'reason: device lost', $true), @('unclean-20261220T110000Z.txt', 'log_tail_device_lost: yes', $true))) {
    $n++
    [System.IO.File]::WriteAllText($sqJson, '{ "v": 1 }')
    New-TestZip (Join-Path (Get-ProblemSendDir $kitM) "20261220-10000$n-$([guid]::NewGuid().ToString('N')).zip") @{ 'problem-report.txt' = "x`r`n"; 'crash-record-1.txt' = "$($m[0])`r`n$($m[1])`r`n" }
    $r = @(Send-ProblemQueue $kitM 'https://reports.example.org/v1/problem-report' $sentM)
    Check ($r.Count -eq 1 -and $r[0].Result -eq 'sent' -and (Test-KitV4DevLostSeen $env:SQUADALA_HOME) -eq $m[2] -and (Get-Content $sqJson -Raw | ConvertFrom-Json).v -eq 1) "mark: $($m[0]): $(if ($m[2]) { 'marked' } else { 'none' }) on send ($($r[0].Result) $($r[0].Why))"
}
# (patches-v4 0094 and the cap: a log with every line of both lists, among other GPU lines, keeps every one)
$evLog = New-Log 'longshot_log.7.txt' '77777777777777777777777777777777' (@($script:DevLostGpuFirst | ForEach-Object { "[hos Presentation Thread] $_ x" }) +
    @(1..30 | ForEach-Object { "[hos host] the driver says $_" }) + @('[hos Presentation Thread] error: VK_ERROR_DEVICE_LOST (VkResult -4)') +
    @($script:DevLostGpuLast | ForEach-Object { "[hos Presentation Thread] $_ the last" }) + @('[hos Presentation Thread] vk: device lost: 2 checkpoints (9000 markers set)'))
$evRec = Join-Path $pend 'crash-20261212T120100Z.txt'
[System.IO.File]::WriteAllText($evRec, "when: 2026-12-12T12:00:00Z`r`nreason: device lost`r`nrun_id: 77777777777777777777777777777777`r`n")
$evGpu = @((Get-ProblemDevLostLines $evRec @($evLog)).Gpu)
$evMiss = @(@($script:DevLostGpuFirst) + @($script:DevLostGpuLast) | Where-Object { $p = $_; -not @($evGpu | Where-Object { $_.Contains($p) }).Count })
Check ($evMiss.Count -eq 0 -and $evGpu.Count -le $script:DevLostGpuMax) "evidence: every device-lost line is kept (missing: $($evMiss -join ', '))"
Check (@('vk: device lost: heaps:', 'vk: device lost: give-backs:', 'vk: device lost: sparse:' | Where-Object { $script:DevLostGpuLast -notcontains $_ }).Count -eq 0) 'evidence: the heaps, give-backs and sparse lines are among them'
# (fix-devlost-w5700-record-r3-0153, row 2262: the mesh fallback's refused growth, with a later 'vk: fallback:' line, and its last cuts)
$mfLog = New-Log 'longshot_log.41.txt' '77777777777777777777777777777777' (@('[hos host] vulkan: GPU: Test 5700',
    '[hos GameMain] vk: fallback: the mesh records area grows from 32 MB to 64 MB for a recording thread',
    '[hos GameMain] vk: mesh fallback cuts so far (600 frames): 1 mesh workgroups',
    '[hos GameMain] vk: mesh fallback cuts so far (1200 frames): 2 mesh workgroups',
    # (the renderer's own words: they name the cuts line, which must not take its place)
    '[hos GameMain] vk: fallback: the mesh records area stays 64 MB, not 128 MB: 3197 MB of the GPU''s memory in use, 2877 MB allowed; what does not fit is cut, and counted (vk: mesh fallback cuts); asked again in 600 frames',
    '[hos GameMain] vk: fallback: 0000000000000001''s descriptors built again after a dispatch') + @(1..70 | ForEach-Object { "[hos host] line $_" }) +
    @('[hos Presentation Thread] error: VK_ERROR_DEVICE_LOST (VkResult -4)'))
$mfGpu = (Get-ProblemDevLostLines $evRec @($mfLog)).Gpu -join "`n"
Check ($mfGpu -match 'area stays 64 MB' -and $mfGpu -match 'built again' -and $mfGpu -match '1200 frames' -and $mfGpu -notmatch 'area grows|\(600 frames' -and $mfGpu -match 'Test 5700') "evidence: the mesh fallback's last records area, other and cuts lines ($mfGpu)"
Remove-Item -LiteralPath $mfLog -Force
Remove-Item -LiteralPath $evRec, $evLog -Force

# tooling-devlost-send-0141: an unclean-*.txt record with 'log_tail_device_lost: yes' is sent like a crash record (once); any other is not
[System.IO.File]::WriteAllText((Join-Path $pend 'unclean-20261122T120000Z.txt'), "reason: ended without a clean exit`r`nrun_id: 66666666666666666666666666666666`r`nlog_tail_device_lost: yes`r`n")
[System.IO.File]::WriteAllText((Join-Path $pend 'unclean-20261122T130000Z.txt'), "reason: ended without a clean exit`r`nrun_id: 66666666666666666666666666666666`r`nlog_tail_device_lost: no`r`n")
$ucZip = Add-ProblemSendReport $kit 'kit: x' @($dlLog) @($game) 'Testuser' 'TESTPC-01'
$uf = if ($ucZip) { Read-ZipText $ucZip } else { @{} }
$u1 = "$($uf['crash-record-1.txt'])"
Check (@($uf.Keys | Where-Object { $_ -like 'crash-record-*' }).Count -eq 1 -and $u1.StartsWith('unclean-20261122T120000Z.txt')) 'an unclean record with log_tail_device_lost: yes is sent; the one with no is not'
Check ($u1 -match 'frame line 65 ' -and $u1 -match 'GPU / driver lines: 7' -and $u1 -notmatch 'Testuser' -and $u1 -notmatch '192\.168\.7\.8') 'with the log lines and the GPU line, masked'
Check ((Test-ProblemSendZip $ucZip 'Testuser' 'TESTPC-01') -eq '') 'its zip passes the gate'
Check ($null -eq (Add-ProblemSendReport $kit 'kit: x' @($dlLog) @($game) 'Testuser' 'TESTPC-01')) 'and is never sent twice'

# The player's note (design-auto-report-description-0141, Windows): "What happened?" after a sent crash report
$kit3 = Join-Path $tmp 'kit3'
New-Item -ItemType Directory -Path (Join-Path $kit3 'logs') -Force | Out-Null
$st3 = Set-ProblemSendChoice $kit3 $true
$q3 = Get-ProblemSendDir $kit3
New-Item -ItemType Directory -Path $q3 -Force | Out-Null
$rid = 'f' * 32
$crashZip = Join-Path $q3 "20261210-120000-$rid.zip"
New-TestZip $crashZip @{ 'problem-report.txt' = $head + '1x coop: lost <public-1>'; 'crash-record-1.txt' = "crash-x.txt`r`nboom" }
$warnZip = Join-Path $tmp 'warn-20261210-120000.zip'
New-TestZip $warnZip @{ 'problem-report.txt' = $head + '1x coop: lost <public-1>' }
$s = Read-ProblemSendState (Get-ProblemSendStateFile $kit3)
Check (Test-ProblemNoteDue $crashZip $s '2026-12-10') 'note due: a crash or stuck-load report always'
Check (Test-ProblemNoteDue $crashZip $s '2026-12-10') 'note due: a crash report again the same day'
$s.note_day = ''
Check ((Test-ProblemNoteDue $warnZip $s '2026-12-10') -and $s.note_day -eq '2026-12-10') 'note due: problem lines only, the first of the day'
Check (-not (Test-ProblemNoteDue $warnZip $s '2026-12-10')) 'note not due: problem lines only, again that day'
Check (Test-ProblemNoteDue $warnZip $s '2026-12-11') 'note due: problem lines only, the next day'
Check (-not (Test-ProblemNoteDue '' $s)) 'note not due: a quiet game (nothing queued)'
$s.note = 'off'
Check (-not (Test-ProblemNoteDue $crashZip $s)) 'note not due: note off'
$s.note = ''; $s.send = 'off'
Check (-not (Test-ProblemNoteDue $crashZip $s)) 'note not due: sending off'

# the masking
$nlog = New-Log 'longshot_log.7.txt' '77777777777777777777777777777777' @('[hos host] coop: player 2 joined: Saria')
$nn = New-Object 'System.Collections.Generic.HashSet[string]'
Get-ProblemLogNames @($nlog) $nn
$typed = "Saria fell in the well at 192.168.1.20 and C:\Users\Testuser\game on TESTPC-01 crashed. invite code: ABCDE-FGHJK-LMNPQ. My server is myhost.duckdns.org! The end"
$nl = @(Protect-ProblemNoteText $typed $nn 'Testuser' 'TESTPC-01')
$nj = $nl -join ' '
Check ($nl.Count -ge 1 -and @($nl | Where-Object { $_ -notmatch '^Note: ' -or $_.Length -gt 200 }).Count -eq 0) 'the note: "Note: " lines of at most 200 characters'
Check ($nj -notmatch 'Saria' -and $nj -match '<name> fell') 'the note: a player''s name of the logs masked'
Check ($nj -notmatch '192\.168' -and $nj -match '<lan-1>') 'the note: an IP address masked'
Check ($nj -notmatch 'Testuser' -and $nj -notmatch 'TESTPC' -and $nj -match '<user>' -and $nj -match '<pc>') 'the note: user and PC names masked'
Check ($nj -notmatch 'ABCDE' -and $nj -match '\(removed\)') 'the note: an invite code masked'
Check ($nj -notmatch 'duckdns' -and $nj -match 'My server is <address>! The end') 'the note: a host name masked, the words beside it kept'
# (the same words and answers as test_problem_report_py.py test_address_words)
foreach ($c in @(
        @('TEST text a.b@example.com and the door shut', 'TEST text <address> and the door shut'),
        @('Mail me: me@home, or see (www.example.org/x?y=1).', 'Mail me: <address>, or see <address>).'),
        @('Join myhost:27510 then 203.0.113.9:27510 failed', 'Join <address> then <public-1>:27510 failed'),
        @(([string][char]0x95E8 + 'example.com' + [char]0x5F00), ([string][char]0x95E8 + '<address>' + [char]0x5F00)),
        @(('Sur b' + [char]0xFC + 'cher.example.com la porte'), 'Sur <address> la porte'),
        @('See https://myhost.example.org/x?y=1 or http://nas/x now', 'See <address> or <address> now'),
        @('At my_host.example.org, a/host.example.org and host.example.org- too', 'At <address>, <address> and <address> too'),
        @('Shared on \\MYNAS\share\x and v203.0.113.9 twice', 'Shared on <address> and <address> twice'),
        @(('Sur caf' + [char]0xE9 + '.example ou ' + [char]0xE9 + '.example.com la'), 'Sur <address> ou <address> la'),
        @(('To a.b@' + [char]0x4F8B + ' or host' + [char]0x200B + '.example.org now'), ('To <address>' + [char]0x4F8B + ' or <address> now')),
        @((-join [char[]](0xFF12, 0xFF10, 0xFF13, 0xFF0E, 0xFF10, 0xFF0E, 0xFF11, 0xFF11, 0xFF13, 0xFF0E, 0xFF19) + ' fell'), '<public-1> fell'),
        @('It fell...then mods/foo.zip and/or v0.15.2 broke', 'It fell...then mods/foo.zip and/or v0.15.2 broke'),
        @('Look in coop.ini and longshot_log.txt @ the door', 'Look in coop.ini and longshot_log.txt @ the door'))) {
    $got = (@(Protect-ProblemNoteText $c[0] $null 'Testuser' 'TESTPC-01') -replace '^Note: ', '') -join ' '
    Check ($got -ceq $c[1]) "the note: '$($c[1])' (got '$got')"
}
$long = @(Protect-ProblemNoteText (('word ' * 200) + 'TAIL') $null 'Testuser' 'TESTPC-01')
Check ((($long -replace '^Note: ', '') -join ' ').Length -le 500 -and ($long -join ' ') -notmatch 'TAIL') 'the note: 500 characters at most'
Check (@(Protect-ProblemNoteText "  `r`n`t  " $null).Count -eq 0) 'the note: only spaces is nothing'
Check (((Protect-ProblemNoteText "a`r`nb`tc`ad" $null) -join '') -eq 'Note: a b cd') 'the note: line breaks and tabs a space, control characters out'

# the note's zip
$nz = New-ProblemNoteZip $kit3 $crashZip $typed 'kit: Squadala 0.14.1' 'Testuser' 'TESTPC-01' $nn ([datetime]'2026-12-10 11:00:00')
Check ($nz -and (Split-Path -Leaf $nz) -match '^20261210-120001-[0-9a-f]{32}\.zip$' -and (Split-Path -Leaf $nz) -notmatch $rid) 'the note zip: its own id, named one second after its report (sorts after it)'
$nf = if ($nz) { Read-ZipText $nz } else { @{} }
$nlines = @("$($nf['problem-report.txt'])" -split "`r`n")
Check (@($nf.Keys).Count -eq 1 -and $nlines[0] -eq "Squadala! problem report: player note for report $rid" -and $nlines[1] -eq 'Kit: kit: Squadala 0.14.1') 'the note zip: problem-report.txt only, the header names the report'
Check ($nlines[2] -match '^Addresses, names, codes and passwords are masked' -and $nlines[3] -eq '' -and $nlines[4] -match '^Note: <name> fell') 'the note zip: the masking line, then the "Note: " lines'
Check (@($nlines | Where-Object { $_ -match '^\d+x ' }).Count -eq 0) 'the note zip: no problem lines (nothing the bot counts)'
Check ((Test-ProblemSendZip $nz 'Testuser' 'TESTPC-01') -eq '') 'the note zip passes the gate'
$nz2 = New-ProblemNoteZip $kit3 $crashZip 'later' '' 'Testuser' 'TESTPC-01' $null ([datetime]'2026-12-10 13:00:00')
Check ((Split-Path -Leaf $nz2) -match '^20261210-130000-') 'the note zip: named by its own time when that is later'
Check ($null -eq (New-ProblemNoteZip $kit3 $crashZip '   ' '' 'Testuser' 'TESTPC-01')) 'an empty note: no zip'
Remove-Item -LiteralPath $nz, $nz2 -Force
New-TestZip "$g\note.zip" @{ 'problem-report.txt' = "Squadala! problem report: player note for report $rid`r`nKit: x`r`n`r`nNote: it broke at 203.0.113.9 for Testuser" }
Check ((Test-ProblemSendZip "$g\note.zip" 'Testuser' 'TESTPC-01') -ne '') 'the gate stops a hand-made unmasked note'

# the order: the report queued and its upload started BEFORE the window; then the note queued after it and sent
$order = New-Object System.Collections.ArrayList
$sentIds = New-Object System.Collections.ArrayList
$startSend = { [void]$order.Add('send-started') }.GetNewClosure()
$askSend = { [void]$order.Add('asked'); @{ Text = 'It froze when Saria opened the door.'; NoAsk = $false } }.GetNewClosure()
$noGame = { $false }
$upload = { param($z, $u, $i, $id) [void]$sentIds.Add($id); @{ Result = 'sent'; Why = 'report #9' } }.GetNewClosure()
$r = Invoke-ProblemNote $kit3 $crashZip 'kit: x' $startSend $askSend $noGame $upload @($nlog) 'Testuser' 'TESTPC-01' 'https://reports.example.org/v1/problem-report'
Check ($r.Due -and $r.Note -and ($order -join ',') -eq 'send-started,asked') 'the report''s upload starts before the window opens'
Check ($sentIds.Count -eq 2 -and $sentIds[0] -eq $rid -and $sentIds[1] -ne $rid) 'the queue sends the report first, then the note'
$sentNote = Join-Path (Join-Path $q3 'sent') (Split-Path -Leaf $r.Note)
Check ((Test-Path -LiteralPath $sentNote) -and (Read-ZipText $sentNote)['problem-report.txt'] -match 'Note: It froze when <name> opened the door\.') 'the note sent, masked'
# skip, time out, empty Send: nothing queued
New-TestZip $crashZip @{ 'problem-report.txt' = $head; 'crash-record-1.txt' = 'x' }
foreach ($a in @({ $null }, { @{ Text = ''; NoAsk = $false } }, { @{ Text = '   '; NoAsk = $false } })) {
    $r = Invoke-ProblemNote $kit3 $crashZip '' { } $a $noGame { throw 'must not be called' } @($nlog) 'Testuser' 'TESTPC-01' 'https://reports.example.org/v1/problem-report'
    Check ($r.Due -and -not $r.Note -and @(Get-ChildItem $q3 -Filter *.zip).Count -eq 1) "skip / time out / an empty box: no note ($a)"
}
# a game running again: the window waits for it
$script:NoteWaitPoll = 0
$polls = New-Object System.Collections.ArrayList
$twice = { [void]$polls.Add(1); $polls.Count -le 2 }.GetNewClosure()
$order.Clear()
$r = Invoke-ProblemNote $kit3 $crashZip '' $startSend { [void]$order.Add('asked'); $null }.GetNewClosure() $twice { } @($nlog)
Check ($polls.Count -eq 3 -and ($order -join ',') -eq 'send-started,asked') 'a game running: the window waits for it to close'
$order.Clear()
$always = { $true }
Check (-not (Wait-ProblemNoGame $always 0 0)) 'a game still running at the cap: no window'
$script:NoteWaitPoll = 10
# Don't ask again: the note is off, with either button
$r = Invoke-ProblemNote $kit3 $crashZip '' { } { @{ Skip = $true; NoAsk = $true } } $noGame { } @($nlog)
Check ((Read-ProblemSendState (Get-ProblemSendStateFile $kit3)).note -eq 'off') '"Don''t ask again": the note is off'
$r = Invoke-ProblemNote $kit3 $crashZip '' { throw 'must not start' } { throw 'must not ask' } $noGame { } @($nlog)
Check ($null -eq $r) 'note off: no window, the queue is sent as before'
[void](Set-ProblemNoteChoice $kit3 $true)
Check ((Read-ProblemSendState (Get-ProblemSendStateFile $kit3)).note -eq 'on' -and (Read-ProblemSendState (Get-ProblemSendStateFile $kit3)).send -eq 'on') 'note on again; sending untouched'
# a window that cannot open: no note, nothing else changes
$r = Invoke-ProblemNote $kit3 $crashZip '' { } { throw 'no WinForms' } $noGame { throw 'must not be called' } @($nlog)
Check ($r.Due -and -not $r.Note) 'the window fails: no note'
# the real window closes itself while empty (1 s)
if ([Environment]::UserInteractive) {
    $t0 = Get-Date
    $w = Read-ProblemNote $null 1 5
    Check ($null -eq $w -and ((Get-Date) - $t0).TotalSeconds -lt 15) 'the real window: empty, it closes itself (skip)'
}
# Auto-send only from a kit whose version line holds a release tag
foreach ($c in @(@('v0.14.1', $true), @('v0.14.1-rc2', $true), @('Squadala kit v0.14.1', $true), @('lane-0141', $false), @('', $false), @('v0.14', $false))) {
    Check ((Test-ProblemReleaseVersion $c[0]) -eq $c[1]) "version '$($c[0])' sends by itself: $($c[1])"
}

# crash-context: a crash seen before makes no report; the run's lines (its CRASH lines too, not counted) go with its new record
$ctLines = @('[hos host] coop: native ui: scene load began', '[hos host] CRASH: exception 0xc0000005 (read 0x150) at longshot.exe+0x1a2b3c')
$ct1 = New-Log 'longshot_log.ct1.txt' 'cccc0000cccc0000cccc0000cccc0000' $ctLines
[void](Add-ProblemSendReport $kit 'kit: x' @($ct1) @($game) 'Testuser' 'TESTPC-01')
$ct2 = New-Log 'longshot_log.ct2.txt' 'dddd0000dddd0000dddd0000dddd0000' $ctLines
[System.IO.File]::WriteAllText((Join-Path $game 'bug-reports\pending\crash-20261121T191000Z.txt'), "Exception`r`n")
$ctZip = Add-ProblemSendReport $kit 'kit: x' @($ct2) @($game) 'Testuser' 'TESTPC-01'
$ctText = if ($ctZip) { (Read-ZipText $ctZip)['problem-report.txt'] } else { '' }
Check ($ctText -match '0 new problem\(s\) from 1 session' -and $ctText -match '1x \[hos host\] CRASH: exception' -and $ctText -match 'Before the crash' -and $ctText -match 'scene load began') 'a crash seen before: the record goes with the lines before it'
Check ((Test-ProblemSendZip $ctZip 'Testuser' 'TESTPC-01') -eq '') 'and that zip passes the gate'

# kit-crash-next-start-hint-0143: the next start says the last crash in one line, once per record, from the record's text only
$hk = Join-Path $tmp 'kit-hint'
$hg = Join-Path $tmp 'game-hint'
$hp = Join-Path $hg 'bug-reports\pending'
New-Item -ItemType Directory -Path (Join-Path $hk 'logs'), $hp -Force | Out-Null
[System.IO.File]::WriteAllText((Join-Path $hk 'VERSION.txt'), "Squadala 0.14.3`r`n")
function Get-HintSaid([string[]]$Dirs = @($hg)) { (Show-ProblemCrashHint $hk 'Squadala 0.14.3' $Dirs 6>&1 | ForEach-Object { "$_" }) -join "`n" }
function New-HintRecord([string]$Name, [string]$Body) {
    [System.IO.File]::WriteAllText((Join-Path $hp $Name), "Longshot crash record 1`r`nversion: 0.14.3`r`nrun_id: 77777777777777777777777777777777`r`n$Body")
}
$table = @{}
foreach ($l in @(Get-Content -LiteralPath (Join-Path $PSScriptRoot 'fixtures\crash-hints.txt'))) {
    if ($l -and -not $l.StartsWith('#')) { $p = $l.Split([char]9, 2); $table[$p[0]] = $p[1] }
}
$setupDoc = [System.IO.File]::ReadAllText((Join-Path $PSScriptRoot '..\..\..\docs\setup.md'))
Check ($table.Count -eq $script:CrashHintText.Count -and @($table.Keys | Where-Object { $table[$_] -cne $script:CrashHintText[$_] }).Count -eq 0) 'hint: the kit says the shared table (fixtures/crash-hints.txt) word for word'
Check (@($table.Values | Where-Object { -not $setupDoc.Contains($_) }).Count -eq 0) 'hint: docs/setup.md quotes each line'
Check ((Get-HintSaid) -eq '') 'hint: no record, no output'
New-HintRecord 'stuck-20261212T090000Z.txt' "reason: stuck load`r`n"
Move-Item -LiteralPath (Join-Path $hp 'stuck-20261212T090000Z.txt') -Destination (New-Item -ItemType Directory -Path (Join-Path $hg 'bug-reports\coop-stuck') -Force).FullName
Check ((Get-HintSaid) -eq '') 'hint: a stuck load is no crash: nothing said'
New-HintRecord 'crash-20261212T100000Z.txt' "when: 2026-12-12T10:00:00Z`r`nreason: exception`r`nmodule_offset: graphics-hook64.dll+0x1a2b`r`nhost_backtrace: longshot.exe+0x10`r`n"
$s1 = Get-HintSaid
Check ($s1 -eq $table['overlay']) 'hint: a record naming graphics-hook64.dll gives the overlay line'
Check ((Get-HintSaid) -eq '') 'hint: and not at the start after (said once per record)'
Check ("$(Get-Content -LiteralPath (Get-ProblemCrashHintFile $hk) -TotalCount 1)" -eq 'crash-20261212T100000Z.txt') 'hint: the record kept in logs\crash-hint.txt'
New-HintRecord 'crash-20261212T110000Z.txt' "reason: device lost`r`nmodule_offset: nvoglv64.dll+0x99`r`n"
Check ((Get-HintSaid) -eq $table['overlay']) 'hint: nvoglv64.dll in the record: overlay (as known-issues.md)'
New-HintRecord 'crash-20261212T120000Z.txt' "reason: device lost`r`nmodule_offset: longshot.exe+0x10`r`n"
Check ((Get-HintSaid) -eq $table['device-lost']) 'hint: a device-lost record gives the driver line'
[System.IO.File]::WriteAllText((Join-Path $hp 'unclean-20261212T130000Z.txt'), "version: 0.14.3`r`nreason: ended without a clean exit`r`nlog_tail_device_lost: yes`r`n")
Check ((Get-HintSaid) -eq $table['device-lost']) 'hint: an unclean record with log_tail_device_lost: yes too'
[System.IO.File]::WriteAllText((Join-Path $hp 'unclean-20261212T133000Z.txt'), "version: 0.14.3`r`nreason: ended without a clean exit`r`nlog_tail_device_lost: no`r`n")
Check ((Get-HintSaid) -eq '') 'hint: a closed window (unclean, no device lost) is no crash'
New-HintRecord 'crash-20261212T140000Z.txt' "reason: exception`r`nmodule_offset: longshot.exe+0x10`r`nhost_backtrace: my-graphics-hook64.dll.bak+0x1`r`n"
Check ((Get-HintSaid) -eq $table['other']) 'hint: any other record: the neutral line (a DLL name inside another word is not one)'
[System.IO.File]::WriteAllText((Join-Path $hp 'crash-20261212T150000Z.txt'), "Longshot crash record 1`r`nversion: 0.13.7`r`nwhen: 2026-12-12T15:00:00Z`r`nreason: device lost`r`n")
# (its 'when:' is before the kit's install, VERSION.txt written above)
Check ((Get-HintSaid) -eq '') 'hint: a record of an older game version is ignored (as Test-ProblemCrashCurrent)'
Check ((Get-ProblemCrashHintId (Join-Path $tmp 'no-such-record.txt')) -eq 'other') 'hint: an unreadable record: the neutral id'
$atStart = [System.IO.File]::ReadAllText((Join-Path $scripts 'problem-send.ps1'))
$ai = $atStart.IndexOf('if ($AtStart) {')
Check ($ai -gt 0 -and $atStart.IndexOf('Show-ProblemCrashHint $kit $version', $ai) -gt $ai -and $atStart.IndexOf('Show-ProblemCrashHint $kit $version', $ai) -lt $atStart.IndexOf('Read-ProblemSendAnswer', $ai)) 'hint: -AtStart says it first, before the question and whatever the sending choice'

# filter-21: seen lines alone queue nothing; beside a new crash record they are sent with it (a kit of its own)
$kit9 = Join-Path $tmp 'kit9'
$game = Join-Path $tmp 'game9'
New-Item -ItemType Directory -Path (Join-Path $kit9 'logs'), (Join-Path $kit9 'scripts'), (Join-Path $game 'bug-reports\pending') -Force | Out-Null
[void](Set-ProblemSendChoice $kit9 $true)
$seen1 = New-Log 'longshot_log.4.txt' '44444444444444444444444444444444' @('[hos host] coop: seen: p2 shown')
Check ($null -eq (Add-ProblemSendReport $kit9 'kit: x' @($seen1) @($game) 'Testuser' 'TESTPC-01')) 'seen lines only: nothing queued'
$seen2 = New-Log 'longshot_log.5.txt' '55555555555555555555555555555555' @('[hos host] coop: seen: p3 shown')
[System.IO.File]::WriteAllText((Join-Path $game 'bug-reports\pending\crash-20261121T190500Z-1234-2.txt'), "Exception`r`n")
$f9 = Read-ZipText (Add-ProblemSendReport $kit9 'kit: x' @($seen2) @($game) 'Testuser' 'TESTPC-01')
Check ($f9['crash-record-1.txt'] -and $f9['problem-report.txt'] -match 'seen 1x \[hos host\] coop: seen: p3 shown') 'seen lines go with a new crash record'

# tooling-problem-filter-28-0144 (row 1385): a failed OOTRR seed goes with the last 40 lines of OOTRR's own output, masked
$ob = Join-Path $game 'mods\oot-remake-randomizer'
New-Item -ItemType Directory -Path $ob -Force | Out-Null
$obLines = @(1..50 | ForEach-Object { "ootrr line $_" }) + @('error: C:\Users\Testuser\ootrr\settings.json is damaged', 'fetching from 203.0.113.9:443 failed', '')
[System.IO.File]::WriteAllText((Join-Path $ob 'last-build.txt'), ($obLines -join "`r`n"), (New-Object System.Text.UnicodeEncoding $false, $true))   # (UTF-16 with a BOM, as PowerShell's *> writes it)
$seedLog = New-Log 'longshot_log.28.txt' '28282828282828282828282828282828' @("[hos host] coop: mods: randomizer: OOTRR could not make the seed (exit 1): OOTRR's output is in $ob\last-build.txt")
$seedZip = Add-ProblemSendReport $kit 'kit: x' @($seedLog) @($game) 'Testuser' 'TESTPC-01'
$sp = if ($seedZip) { "$((Read-ZipText $seedZip)['problem-report.txt'])" } else { '' }
Check ($sp -match "OOTRR's output \(last-build\.txt\): its last 40 of 52 line\(s\):") 'filter-28: a failed seed goes with the last 40 lines of OOTRR''s output'
Check ($sp -match 'ootrr line 50' -and $sp -match 'ootrr line 13\r?\n' -and $sp -notmatch 'ootrr line 12\r?\n') 'filter-28: only its last lines'
Check ($sp -match 'C:\\Users\\<user>\\ootrr' -and $sp -notmatch 'Testuser' -and $sp -notmatch '203\.0\.113' -and $sp -match 'fetching from <public-1>:443') 'filter-28: masked as the rest'Check ($seedZip -and (Test-ProblemSendZip $seedZip 'Testuser' 'TESTPC-01') -eq '') 'filter-28: the zip passes the gate'
$seedLog2 = New-Log 'longshot_log.29.txt' '29292929292929292929292929292929' @("[hos host] coop: mods: randomizer: OOTRR could not make the seed (exit 2): see last-build.txt in the game's mods folder, oot-remake-randomizer (the chat has its full path)")
$seedZip2 = Add-ProblemSendReport $kit 'kit: x' @($seedLog2) @($game) 'Testuser' 'TESTPC-01'
Check ($seedZip2 -and "$((Read-ZipText $seedZip2)['problem-report.txt'])" -match "OOTRR's output \(last-build\.txt\)") 'filter-28: the short line (no path) finds it in the game''s mods folder'
$plainLog = New-Log 'longshot_log.30.txt' '30303030303030303030303030303030' @('[hos host] coop: mods: randomizer: the game reads it, failed: 30')
$plainZip = Add-ProblemSendReport $kit 'kit: x' @($plainLog) @($game) 'Testuser' 'TESTPC-01'
Check ($plainZip -and "$((Read-ZipText $plainZip)['problem-report.txt'])" -notmatch 'OOTRR''s output') 'filter-28: no seed line, no OOTRR output'

# tooling-boot-crash-mods-context-0144: a boot crash brings the Mods list and the run's size table lines; a play crash not
$bg = Join-Path $tmp 'bootgame'
New-Item -ItemType Directory -Path (Join-Path $bg 'bug-reports\pending'), (Join-Path $bg 'mods\bigskin\romfs\Model'), (Join-Path $bg 'mods\gfx\romfs\System\GameGraphics'), (Join-Path $bg 'mods\_hidden') -Force | Out-Null
[System.IO.File]::WriteAllText((Join-Path $bg 'mods\bigskin\romfs\Model\Player_Adult.bfres.zs'), 'x')
[System.IO.File]::WriteAllText((Join-Path $bg 'mods\gfx\romfs\System\GameGraphics\a.byml'), 'x')
[System.IO.File]::WriteAllText((Join-Path $bg 'mods\coop-mods.list'), "coop-mods 1`noff gfx`n")
$bootLog = New-Log 'longshot_log.40.txt' '40404040404040404040404040404040' @('[hos host] coop: merge: Size tables: the game reads the puppet pack''s for C:\Users\Testuser\x',
    '[hos host] fs: mounted save: -> C:\Users\Testuser\s', '[hos host] mods: RSDB/ActorInfo.Product.111.rstbl.byml.zs <- C:\Users\Testuser\m\x (merged)',
    '[hos host] mods: Model/Player_Adult.bfres.zs <- C:\Users\Testuser\m\y',
    '[hos host] mods: resource size table: 2 tables of mods merged (9 entries), 3 entries raised for mod files (0 added files estimated), 0 for the members of 0 packs, served from modcache, 4 ms',
    '[hos host] coop: merge: not run: no Python here has the zstandard package the merge needs', '[hos host] coop: native ui: boot', '[hos host] CRASH: hos_fatal')
foreach ($case in @(@{ Up = 28; Name = 'crash-20261217T091621Z.txt' }, @{ Up = 900; Name = 'crash-20261217T101621Z.txt' })) {
    [System.IO.File]::WriteAllText((Join-Path $bg "bug-reports\pending\$($case.Name)"), "Longshot crash record 1`r`nrun_id: 40404040404040404040404040404040`r`nuptime_s: $($case.Up)`r`nreason: hos_fatal`r`nthread: sead::MainThread`r`nguest_backtrace: 0x80001000`r`n")
    $bz = Add-ProblemSendReport $kit 'kit: x' @($bootLog) @($bg) 'Testuser' 'TESTPC-01'
    $bt = if ($bz) { "$((Read-ZipText $bz)['problem-report.txt'])" } else { '' }
    if ($case.Up -lt 60) {
        Check ($bt -match 'Mods at the start .*: 2\r' -and $bt -match 'bigskin: on, serves Model/Player_\*' -and $bt -match 'gfx: off, serves System/GameGraphics') 'boot crash: the Mods list with what each serves'
        Check ($bt -match 'Size tables lines of the crashed run: 1' -and $bt -match 'C:\\Users\\<user>' -and $bt -notmatch 'Testuser') 'boot crash: the size table lines, masked'
        Check ($bz -and (Test-ProblemSendZip $bz 'Testuser' 'TESTPC-01') -eq '') 'boot crash: the zip passes the gate'
        # fix-boot-abort-rsdb-0152: Longshot 4's own size table lines, the RSDB it serves, the merge, the run's last lines
        Check ($bt -match 'Host lines of the crashed run \(size table, RSDB, unread files, fs, start merge\): 3\r' -and $bt -match '  \[hos host\] mods: RSDB/ActorInfo\.Product\.111\.rstbl\.byml\.zs <- ' -and
               $bt -match 'mods: resource size table: 2 tables of mods merged' -and $bt -match 'coop: merge: not run: no Python here') 'boot crash: the host''s size table, RSDB and merge lines'
        Check ($bt -match "The crashed run's last 9 lines:" -and $bt -match '  \[hos host\] CRASH: hos_fatal') 'boot crash: the run''s last lines'
        $short = @(Get-ProblemBootContext @(Get-Item -LiteralPath (Join-Path $bg "bug-reports\pending\$($case.Name)")) @($bootLog) @{} 'Testuser' 'TESTPC-01' (New-Object 'System.Collections.Generic.HashSet[string]') -NoTail) -join "`n"
        Check ($short -match 'Host lines of the crashed run' -and $short -notmatch "The crashed run's last") 'boot crash: -NoTail leaves the last lines out'
    } else {
        Check ($bz -and $bt -notmatch 'Mods at the start') 'a play crash adds no Mods list'
    }
}

Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
if ($null -ne $hadSqHome) { $env:SQUADALA_HOME = $hadSqHome } else { Remove-Item Env:\SQUADALA_HOME -ErrorAction SilentlyContinue }

if ($failed) { Write-Host "$failed check(s) failed"; exit 1 }
Write-Host 'all problem-send checks passed'
