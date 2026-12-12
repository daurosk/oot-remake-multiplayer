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
$inst = [datetime]::SpecifyKind([datetime]'2026-12-10 00:00:00', 'Utc')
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
    '[hos sead::MainThread] coop: native ui: scene load began (Sequence_IsLoadingBanc): no screen''s layout is called into until it ends',
    '[hos ARes Loading 1] fs: OpenFile(content:/Tex/Mt_Missing_Alb.bntx): not found: neither the game nor any mod has it (2 such opens so far)',
    '[hos Presentation Thread] warning: coop: stuck load: a scene load (the game''s Sequence_IsLoadingBanc) has run 120 s and not ended')
New-Item -ItemType Directory -Path (Join-Path $game 'bug-reports\coop-stuck') -Force | Out-Null
[System.IO.File]::WriteAllText((Join-Path $game 'bug-reports\coop-stuck\stuck-20261121T200000Z.txt'), "a scene load has run 120 s and not ended at C:\Users\Testuser\x`r`n")
$stuckZip = Add-ProblemSendReport $kit 'kit: x' @($stuckLog) @($game) 'Testuser' 'TESTPC-01'
$sf = if ($stuckZip) { Read-ZipText $stuckZip } else { @{} }
$st = "$($sf['crash-record-1.txt'])"
Check ($st.StartsWith('stuck-20261121T200000Z.txt') -and $st -match 'C:\\Users\\<user>\\x') 'a stuck-load record is sent as a record, masked'
Check ($st -match 'not found'' lines of that load: 1' -and $st -match 'Mt_Missing_Alb' -and $st -notmatch 'Before_Alb') 'with the missing files of that load only'
Check ((Test-ProblemSendZip $stuckZip 'Testuser' 'TESTPC-01') -eq '') 'the stuck record''s zip passes the gate'
Check ($null -eq (Add-ProblemSendReport $kit 'kit: x' @($stuckLog) @($game) 'Testuser' 'TESTPC-01')) 'and is never sent twice'

# tooling-devlost-context-0141: a 'device lost' crash record goes with the last 40 log lines of its run before it and the GPU line, masked
$dlLines = @('[hos Presentation Thread] vulkan: GPU: NVIDIA Test 9000, driver 999.1, VRAM 2.6 of 30.7 GB') +
    @(1..45 | ForEach-Object { "[hos host] frame line $_ of C:\Users\Testuser\game" }) +
    @('[hos host] net: peer 192.168.7.8 gone', '[hos Presentation Thread] error: VK_ERROR_DEVICE_LOST (VkResult -4)')
$dlLog = New-Log 'longshot_log.6.txt' '66666666666666666666666666666666' $dlLines
$pend = Get-KitCrashPendingDir $game
New-Item -ItemType Directory -Path $pend -Force | Out-Null
[System.IO.File]::WriteAllText((Join-Path $pend 'crash-20261122T100000Z.txt'), "reason: device lost`r`nrun_id: 66666666666666666666666666666666`r`nlog: C:\Users\Testuser\logs\longshot_log.6.txt`r`n")
[System.IO.File]::WriteAllText((Join-Path $pend 'crash-20261122T110000Z.txt'), "reason: exception`r`nrun_id: 66666666666666666666666666666666`r`n")
$dlZip = Add-ProblemSendReport $kit 'kit: x' @($dlLog) @($game) 'Testuser' 'TESTPC-01'
$df = if ($dlZip) { Read-ZipText $dlZip } else { @{} }
$d1 = "$($df['crash-record-1.txt'])"; $d2 = "$($df['crash-record-2.txt'])"
Check ($d1 -match 'device lost' -and $d1 -match 'frame line 45 ' -and $d1 -match 'frame line 7 ' -and $d1 -notmatch 'frame line 6 ' -and $d1 -match 'DEVICE_LOST') 'a device-lost record comes with the last 40 lines before it'
Check ($d1 -match 'GPU / driver lines: 1' -and $d1 -match 'NVIDIA Test 9000, driver 999\.1') 'and the GPU and driver line'
Check ($d1 -match 'C:\\Users\\<user>\\game' -and $d1 -notmatch 'Testuser' -and $d1 -notmatch '192\.168\.7\.8') 'masked (names, addresses)'
Check ($d2 -notmatch 'frame line' -and $d2 -notmatch 'GPU / driver') 'another reason gets none'
Check ((Test-ProblemSendZip $dlZip 'Testuser' 'TESTPC-01') -eq '') 'the device-lost zip passes the gate'

# tooling-devlost-send-0141: an unclean-*.txt record with 'log_tail_device_lost: yes' is sent like a crash record (once); any other is not
[System.IO.File]::WriteAllText((Join-Path $pend 'unclean-20261122T120000Z.txt'), "reason: ended without a clean exit`r`nrun_id: 66666666666666666666666666666666`r`nlog_tail_device_lost: yes`r`n")
[System.IO.File]::WriteAllText((Join-Path $pend 'unclean-20261122T130000Z.txt'), "reason: ended without a clean exit`r`nrun_id: 66666666666666666666666666666666`r`nlog_tail_device_lost: no`r`n")
$ucZip = Add-ProblemSendReport $kit 'kit: x' @($dlLog) @($game) 'Testuser' 'TESTPC-01'
$uf = if ($ucZip) { Read-ZipText $ucZip } else { @{} }
$u1 = "$($uf['crash-record-1.txt'])"
Check (@($uf.Keys | Where-Object { $_ -like 'crash-record-*' }).Count -eq 1 -and $u1.StartsWith('unclean-20261122T120000Z.txt')) 'an unclean record with log_tail_device_lost: yes is sent; the one with no is not'
Check ($u1 -match 'frame line 45 ' -and $u1 -match 'GPU / driver lines: 1' -and $u1 -notmatch 'Testuser' -and $u1 -notmatch '192\.168\.7\.8') 'with the log lines and the GPU line, masked'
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
Check ($nj -notmatch 'duckdns' -and $nj -match '\(a part with an address was left out\) The end') 'the note: a part with a host name left out, the rest kept'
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

Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
if ($failed) { Write-Host "$failed check(s) failed"; exit 1 }
Write-Host 'all problem-send checks passed'
