# Tests for the reports a player sends from the game (tools/release/kit/scripts/player-report.ps1 and its part of
# problem-send.ps1): the golden request (tests/fixtures/player-report) gives the golden problem-report.txt, the picture's
# rules, masking of the words and the log, no report.json = nothing, no network = kept and sent later, a test kit keeps its
# reports, sending off sends the player's report and nothing else, the limits, and the hidden window beside a game.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\player_report_test.ps1
# Exits 1 when a check fails.
$ErrorActionPreference = 'Stop'
$scripts = Join-Path (Split-Path -Parent $PSScriptRoot) 'kit\scripts'
$fixtures = Join-Path $PSScriptRoot '..\..\..\tests\fixtures\player-report'
. (Join-Path $scripts 'log-mask.ps1')
. (Join-Path $scripts 'kit-paths.ps1')
. (Join-Path $scripts 'problem-report.ps1')
. (Join-Path $scripts 'problem-send.ps1')
. (Join-Path $scripts 'player-report.ps1')
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem

$failed = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}
$tmp = Join-Path ([System.IO.Path]::GetTempPath()) ('player-report-test-' + [guid]::NewGuid().ToString('N'))
$saved = @{}
foreach ($k in 'OOT_COOP_PROBLEM_SEND_URL', 'OOT_COOP_PROBLEM_ADDRESS_LOOKUP', 'OOT_COOP_KIT', 'SQUADALA_HOME') { $saved[$k] = [Environment]::GetEnvironmentVariable($k) }
$env:OOT_COOP_PROBLEM_SEND_URL = ''
$env:OOT_COOP_PROBLEM_ADDRESS_LOOKUP = 'off'
$env:SQUADALA_HOME = Join-Path $tmp 'sq-home'
$release = 'kit: Squadala-v0.15.3-windows (release v0.15.3)'
$url = 'https://reports.example.org/v1/problem-report'
$golden = [System.IO.File]::ReadAllText((Join-Path $fixtures 'request-v1\report.json')) | ConvertFrom-Json
$utf8 = New-Object System.Text.UTF8Encoding $false
$script:kitN = 0

# A kit and a game of their own; a request in it.
function New-TestKit {
    $script:kitN++
    $k = Join-Path $tmp "kit$($script:kitN)"
    New-Item -ItemType Directory -Path (Join-Path $k 'logs'), (Join-Path $k 'game') -Force | Out-Null
    $k
}
function New-Request([string]$Kit, [string]$Id = $golden.id, [hashtable]$Set = @{}, [byte[]]$Picture = $null, [string]$Under = 'diagnostics\bug-reports', [switch]$NoJson) {
    $f = Join-Path $Kit "game\$Under\coop-player\$Id"
    New-Item -ItemType Directory -Path $f -Force | Out-Null
    if ($null -eq $Picture) { $Picture = [System.IO.File]::ReadAllBytes((Join-Path $fixtures 'request-v1\picture.png')) }
    [System.IO.File]::WriteAllBytes((Join-Path $f 'picture.png'), $Picture)
    if (-not $NoJson) {
        $j = [System.IO.File]::ReadAllText((Join-Path $fixtures 'request-v1\report.json')) | ConvertFrom-Json
        $j.id = $Id
        foreach ($k in $Set.Keys) { $j.$k = $Set[$k] }
        [System.IO.File]::WriteAllText((Join-Path $f 'report.json'), ($j | ConvertTo-Json -Compress), $utf8)
    }
    $f
}
function New-GameLog([string]$Kit, [string]$Id = $golden.id, [string[]]$Before = @()) {
    $p = Join-Path $Kit 'game\longshot_log.txt'
    $t = [System.IO.File]::ReadAllText((Join-Path $fixtures 'request-v1\game-log.txt')).Replace($golden.id, $Id)
    if ($Before) { $t = ($Before -join "`r`n") + "`r`n[hos host] coop: player report $Id sent to the kit`r`n" }
    [System.IO.File]::WriteAllText($p, $t, $utf8)
    $p
}
function Look([string]$Kit, [scriptblock]$Send = $null, [string]$Version = $release, [switch]$Pending) {
    , @(Invoke-PlayerReports $Kit $Version @((Join-Path $Kit 'game')) -Logs @((Join-Path $Kit 'game\longshot_log.txt')) -Send $Send -Url $url -UserName 'testuser' -PcName 'testpc-01' -Pending:$Pending)
}
function Result([string]$Folder) { "$(Get-Content -LiteralPath (Join-Path $Folder 'result.txt') -TotalCount 1 -ErrorAction SilentlyContinue)" }
function Read-Zip([string]$Zip) {
    $out = @{}
    $z = [System.IO.Compression.ZipFile]::OpenRead($Zip)
    try {
        foreach ($e in $z.Entries) {
            $ms = New-Object System.IO.MemoryStream; $s = $e.Open()
            try { $s.CopyTo($ms) } finally { $s.Dispose() }
            $out[$e.FullName] = $ms.ToArray()
        }
    } finally { $z.Dispose() }
    $out
}
function Zips([string]$Kit, [string]$Sub = '') { , @(Get-ChildItem -LiteralPath (Join-Path (Get-ProblemSendDir $Kit) $Sub) -Filter '*.zip' -File -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName }) }
function U32([long]$V) { [byte[]]@((($V -shr 24) -band 255), (($V -shr 16) -band 255), (($V -shr 8) -band 255), ($V -band 255)) }
function Chunk([string]$Kind, [byte[]]$Data) { [byte[]]((U32 $Data.Length) + [System.Text.Encoding]::ASCII.GetBytes($Kind) + $Data + [byte[]](0, 0, 0, 0)) }
function Png([long]$W, [long]$H, [byte[]]$Form = @(8, 2, 0, 0, 0), [byte[]]$Extra = @(), [int]$Data = 20) {
    [byte[]]([byte[]](0x89, 0x50, 0x4e, 0x47, 13, 10, 26, 10) + (Chunk 'IHDR' ([byte[]]((U32 $W) + (U32 $H) + $Form))) + $Extra + (Chunk 'IDAT' (New-Object byte[] $Data)) + (Chunk 'IEND' ([byte[]]@())))
}
$script:calls = New-Object System.Collections.ArrayList
$sent = { param($z, $u, $i, $id) [void]$script:calls.Add(@{ Install = $i; Id = $id }); @{ Result = 'sent'; Why = 'report #42' } }
$away = { param($z, $u, $i, $id) @{ Result = 'retry'; Why = 'no answer' } }

try {
    New-Item -ItemType Directory -Path $tmp -Force | Out-Null

    # The golden request, with sending off (never asked): the golden text, the picture byte for byte, sent, the answer kept
    $k = New-TestKit; $f = New-Request $k; [void](New-GameLog $k)
    $r = Look $k $sent
    Check ($r.Count -eq 1 -and $r[0].Result -eq 'sent') 'a request is sent at the first look, with automatic reports never answered'
    Check ((Result $f) -ceq 'sent 42') "the page's line: $(Result $f)"
    Check ($calls[0].Id -ceq $golden.id -and $calls[0].Install -match '^[0-9a-f]{32}$') 'under its own id, with an install id made for it'
    $st = Read-ProblemSendState (Get-ProblemSendStateFile $k)
    Check ($st.send -eq '' -and $st.ask -eq 0 -and $st.install -eq $calls[0].Install) 'the automatic reports stay as they were (not on, still to be asked)'
    $z = Read-Zip (Zips $k 'sent')[0]
    $text = [System.Text.Encoding]::UTF8.GetString($z['problem-report.txt'])
    $want = [System.IO.File]::ReadAllText((Join-Path $fixtures 'upload-v1.txt')) -replace "`r`n", "`n"
    Check (($text -replace "`r`n", "`n") -ceq $want) 'problem-report.txt is upload-v1.txt'
    if (($text -replace "`r`n", "`n") -cne $want) { Write-Host $text }
    Check ($text -notmatch "(?<!`r)`n") 'its line ends are CRLF'
    Check ([Convert]::ToBase64String($z['picture.png']) -ceq [Convert]::ToBase64String([System.IO.File]::ReadAllBytes((Join-Path $f 'picture.png')))) 'the picture goes byte for byte'
    Check ($z.Count -eq 2) 'and nothing else'
    Check ((Look $k $sent).Count -eq 0 -and $calls.Count -eq 1) 'it is sent once'
    Check (@(Get-ChildItem (Get-ProblemSendDir $k) -Filter '*.player').Count -eq 0) 'nothing of it stays in the queue'

    # Masking: words and log
    $k = New-TestKit
    $f = New-Request $k -Set @{ text = 'My friend Saria at 203.0.113.9 on testpc-01 said: invite code: ABCDE-FGHJK-LMNPQ. See myhost.duckdns.org. C:\Users\Bob\x broke'; scene = '10.1.2.3 x'; form = "a`nb"; module = 'v<1>'; players = 'many'; kind = 'other thing' }
    [void](New-GameLog $k -Before @("[hos host] coop: player 2 'Saria' joined", '[hos host] coop: lost 203.0.113.9:27510 of Saria', '[hos host] coop: relay myhost.duckdns.org:27510', '[hos host] vk: a frame', ('[hos host] coop: ' + ('y' * 500)), "[hos host] coop: bell$([char]7) testuser"))
    [void](Look $k $sent)
    $text = [System.Text.Encoding]::UTF8.GetString((Read-Zip (Zips $k 'sent')[0])['problem-report.txt'])
    Check ($text -notmatch 'Saria|203\.0\.113|testpc-01|ABCDE|duckdns|Bob|testuser|10\.1\.2\.3|\x07') 'no name, address, code, user or PC name is left'
    Check ($text -match '(?m)^Said: My friend <name> at <public-1> on <pc> said: invite code: \(removed\)' -and $text -match 'See <address>\. ' -and $text -notmatch 'a part with an address') 'the words are masked, a host name alone is left out of its sentence'
    Check ($text -match '(?m)^Kind: other      Picture: yes      About: -' -and $text -match '\? players' -and $text -match 'form ab,' -and $text -match 'Module: v1 \(') 'a value of another form is made to its form'
    Check ($text -match '(?m)^Log: the last 5 lines' -and $text -notmatch 'vk: a frame' -and @($text -split "`r`n" | Where-Object { $_.Length -gt 300 }).Count -eq 0) "only the co-op lines, cut at 300 characters"
    # Join codes, room names and this player's own name (review-build-ingame-bug-report-1b-0153)
    $k = New-TestKit
    $f = New-Request $k -Set @{ text = 'Join HPAJ-ZC7K or s-0abcdefghjkmn or abcde-fghjk-lmnpq-rstuv-wx, says Cucco-5515. Door-side Wall-Trap 1234-5678 ok' }
    [void](New-GameLog $k -Before @('[hos host] coop: name: none in coop.ini: now Cucco-5515', '[hos host] coop: host: relay: join code HPAJ-ZC7K. Give your friends HPAJ-ZC7K@203.0.113.9:27530 (Join.bat takes it as the server address)', '[hos host] coop: join: room "lake-gang" found on the relay: connecting through it'))
    [void](Look $k $sent)
    $text = [System.Text.Encoding]::UTF8.GetString((Read-Zip (Zips $k 'sent')[0])['problem-report.txt'])
    Check ((Result $f) -like 'sent*' -and $text -notmatch 'HPAJ|0abcdef|lmnpq|Cucco|lake-gang|203\.0' -and $text.Contains('Said: Join <code> or <code> or <code>, says <name>. Door-side Wall-Trap') -and $text.Contains('join code <code>. Give your friends <code>@<public-')) 'no join code, room name or own name is left'
    # A window that ended between the queue's mark and its zip: made and sent anew, the old mark gone
    $k = New-TestKit; $f = New-Request $k; [void](New-GameLog $k)
    New-Item -ItemType Directory -Path (Get-ProblemSendDir $k) -Force | Out-Null
    [System.IO.File]::WriteAllText((Join-Path (Get-ProblemSendDir $k) "20260101-000000-$($golden.id).zip.player"), $f, $utf8)
    [void](Look $k $sent)
    Check ((Result $f) -like 'sent*' -and @(Get-ChildItem (Get-ProblemSendDir $k) -Filter '*.player').Count -eq 0) 'a mark with no zip does not keep a report back'
    $k = New-TestKit; $f = New-Request $k -Set @{ text = ''; picture = $false; role = 'solo'; players = 1 }
    [void](New-GameLog $k -Before (1..900 | ForEach-Object { "[hos host] coop: line $_ " + ('z' * 270) }))
    [void](Look $k $sent)
    $zip = Read-Zip (Zips $k 'sent')[0]
    $text = [System.Text.Encoding]::UTF8.GetString($zip['problem-report.txt'])
    Check ($text -match '(?m)^Said: \(nothing typed\)\r?$' -and $text -match 'Picture: no      ' -and $zip.Count -eq 1 -and $text -match 'Session: solo, 1 players') 'nothing typed, the picture off'
    Check ($zip['problem-report.txt'].Length -le 96KB -and $text -match 'line 900 ' -and $text -match "Log: the last $(@($text -split "`r`n" | Where-Object { $_ -match 'coop: line' }).Count) lines") 'at most 96 KB, the newest lines kept, their count said'

    # The marker: waited for a few seconds, then sent without a log
    $k = New-TestKit; $f = New-Request $k
    [System.IO.File]::WriteAllText((Join-Path $k 'game\longshot_log.txt'), "[hos host] coop: no marker yet`r`n")
    Check ((Look $k $sent).Count -eq 0 -and -not (Result $f)) 'the marker is not in the log yet: the next look'
    (Get-Item (Join-Path $f 'report.json')).LastWriteTimeUtc = [DateTime]::UtcNow.AddSeconds(-20)
    [void](Look $k $sent)
    Check ((Result $f) -ceq 'sent 42' -and [System.Text.Encoding]::UTF8.GetString((Read-Zip (Zips $k 'sent')[0])['problem-report.txt']) -match '(?m)^Log: not found') 'never there: it goes without a log'
    # The marker far behind the log's end (sent at a later start), and an open log
    $k = New-TestKit; $f = New-Request $k; $log = New-GameLog $k
    $script:PlayerLogWindow = 4096
    $hold = [System.IO.File]::Open($log, 'Append', 'Write', 'ReadWrite')
    $b = $utf8.GetBytes(('[hos host] vk: later' + "`n") * 2000); $hold.Write($b, 0, $b.Length); $hold.Flush()
    try { [void](Look $k $sent) } finally { $hold.Dispose(); $script:PlayerLogWindow = 8MB }
    Check ([System.Text.Encoding]::UTF8.GetString((Read-Zip (Zips $k 'sent')[0])['problem-report.txt']) -match 'Log: the last 5 lines') 'the marker is found far behind the end of a log the game still writes'

    # What is not a request
    $k = New-TestKit; $f = New-Request $k -NoJson; [void](New-GameLog $k)
    Check ((Look $k $sent).Count -eq 0 -and -not (Result $f)) 'no report.json: not looked at'
    (Get-Item $f).LastWriteTimeUtc = [DateTime]::UtcNow.AddHours(-25)
    [void](Look $k $sent -Pending)
    Check (-not (Test-Path $f)) 'a half-written one goes after 24 h'
    $f = New-Request $k; [System.IO.File]::WriteAllText((Join-Path $f 'report.json'), '{"v":1,"id":"x"')
    [void](Look $k $sent)
    Check ((Result $f) -ceq 'held report not readable') 'a damaged one is held'

    # The picture's rules
    Check ((Test-ProblemPicture (Png 640 360)) -eq '') 'picture: 640x360 passes'
    foreach ($c in @(@('too wide', (Png 641 360)), @('too high', (Png 640 361)), @('empty', (Png 0 5)), @('with alpha', (Png 8 6 @(8, 6, 0, 0, 0))), @('16 bit', (Png 8 6 @(16, 2, 0, 0, 0))),
                     @('interlaced', (Png 8 6 @(8, 2, 0, 0, 1))), @('a text chunk', (Png 8 6 -Extra (Chunk 'tEXt' ([byte[]](65, 0, 66))))), @('something behind the end', [byte[]]((Png 8 6) + [byte[]](1, 2, 3))),
                     @('cut short', [byte[]]((Png 8 6)[0..60])), @('no PNG', (New-Object byte[] 100)), @('over 800 KB', (Png 8 6 -Data 819200)))) {
        Check ((Test-ProblemPicture $c[1]) -ne '') "picture: $($c[0]) is refused ($(Test-ProblemPicture $c[1]))"
    }
    $k = New-TestKit; $f = New-Request $k -Picture (Png 641 360); [void](New-GameLog $k)
    [void](Look $k $sent)
    $zip = Read-Zip (Zips $k 'sent')[0]
    Check ($zip.Count -eq 1 -and [System.Text.Encoding]::UTF8.GetString($zip['problem-report.txt']) -match 'Picture: no \(not taken\)') 'a wrong picture stays here, the words go'
    $noise = New-Object byte[] 700000; (New-Object Random 5).NextBytes($noise)
    $big = [byte[]]([byte[]](0x89, 0x50, 0x4e, 0x47, 13, 10, 26, 10) + (Chunk 'IHDR' ([byte[]]((U32 640) + (U32 360) + [byte[]](8, 2, 0, 0, 0)))) + (Chunk 'IDAT' $noise) + (Chunk 'IEND' ([byte[]]@())))
    $k = New-TestKit; $f = New-Request $k -Picture $big; [void](New-GameLog $k)
    $most = $script:PlayerZipBytes; $script:PlayerZipBytes = 512KB
    try { [void](Look $k $sent) } finally { $script:PlayerZipBytes = $most }
    Check ((Result $f) -ceq 'sent 42' -and [System.Text.Encoding]::UTF8.GetString((Read-Zip (Zips $k 'sent')[0])['problem-report.txt']) -match 'Picture: no \(too large\)') 'a zip over the limit goes without its picture'
    $k = New-TestKit; $f = New-Request $k -Picture $big; [void](New-GameLog $k)
    [void](Look $k $sent)
    Check ((Result $f) -ceq 'sent 42' -and (Read-Zip (Zips $k 'sent')[0]).Count -eq 2) 'a picture that does not shrink still fits the bot''s 900 KB'
    # The gate: a picture only with a player report, and nothing else beside it
    $g = Join-Path $tmp 'gate'; New-Item -ItemType Directory -Path "$g\s" -Force | Out-Null
    [System.IO.File]::WriteAllBytes("$g\s\picture.png", (Png 8 6)); [System.IO.File]::WriteAllText("$g\s\problem-report.txt", "Squadala! problem report: 1 new problem(s)`r`n")
    Write-LogZip "$g\s" "$g\a.zip"
    Check ((Test-ProblemSendZip "$g\a.zip" 'testuser' 'testpc-01') -like 'file name*') 'the gate: no picture with an automatic report'
    [System.IO.File]::WriteAllText("$g\s\problem-report.txt", "$($script:PlayerHeader)$($golden.id)`r`n"); [System.IO.File]::WriteAllText("$g\s\crash-record-1.txt", 'x')
    Write-LogZip "$g\s" "$g\b.zip"
    Check ((Test-ProblemSendZip "$g\b.zip" 'testuser' 'testpc-01') -eq 'files') 'the gate: no crash record with a player report'

    # No network: kept, not tried at every look, sent when the game closed; an automatic report waits its own turn
    $k = New-TestKit; $f = New-Request $k; [void](New-GameLog $k)
    [void](Look $k $away)
    Check ((Result $f) -ceq 'kept offline' -and (Zips $k).Count -eq 1) 'no network: kept on this PC'
    Check ((Look $k { throw 'must not be called' }).Count -eq 0) 'the next looks do not try it again'
    (Get-Item (Join-Path $f 'result.txt')).LastWriteTimeUtc = [DateTime]::UtcNow.AddHours(-30)
    $auto = Join-Path (Get-ProblemSendDir $k) ('20261121-000000-' + ('b' * 32) + '.zip')
    Remove-Item "$g\s\*"; [System.IO.File]::WriteAllText("$g\s\problem-report.txt", "Squadala! problem report: 1 new problem(s)`r`n"); Write-LogZip "$g\s" $auto
    Check (Test-PlayerReportWaiting $k @((Join-Path $k 'game'))) 'a start sees it waits'
    $r = Look $k $sent -Pending
    Check ($r.Count -eq 1 -and (Result $f) -ceq 'sent 42') 'the game closed: it goes'
    Check (Test-Path $auto) 'the automatic report in the queue does not, sending is not on'
    [void](Set-ProblemSendChoice $k $true)
    [System.IO.File]::WriteAllText("$auto.player", "$f`n")
    Check (@(Send-ProblemQueue $k $url { throw 'must not be called' }).Count -eq 0) 'the automatic queue leaves a player report alone'
    Remove-Item "$auto.player"
    Check (@(Send-ProblemQueue $k $url { @{ Result = 'sent'; Why = '' } }).Count -eq 1 -and (Result $f) -ceq 'sent 42') 'and sends its own as before'
    Check (-not (Test-PlayerReportWaiting $k @((Join-Path $k 'game')))) 'nothing waits then'
    (Get-Item (Join-Path $f 'result.txt')).LastWriteTimeUtc = [DateTime]::UtcNow.AddHours(-30)
    [void](Look $k $sent -Pending)
    Check (-not (Test-Path $f)) 'its folder goes 24 h after the result'

    # The bot's other answers
    $k = New-TestKit; $f = New-Request $k; [void](New-GameLog $k)
    [void](Look $k { @{ Result = 'refused'; Why = 'answer 422' } })
    Check ((Result $f) -ceq 'held bot too old' -and (Zips $k 'held').Count -eq 1 -and (Get-Content (Join-Path (Get-ProblemSendDir $k) 'result.txt') -TotalCount 1) -match 'collect-logs') 'a bot that does not know it: held, the player told of collect-logs'
    $k = New-TestKit; $f = New-Request $k; $f2 = New-Request $k ('c' * 32) -Under 'bug-reports'; [void](New-GameLog $k)
    foreach ($x in $f, $f2) { (Get-Item (Join-Path $x 'report.json')).LastWriteTimeUtc = [DateTime]::UtcNow.AddSeconds($(if ($x -eq $f) { -40 } else { -20 })) }
    $script:n = 0
    [void](Look $k { $script:n++; if ($script:n -eq 1) { @{ Result = 'retry'; Why = 'answer 429' } } else { @{ Result = 'duplicate'; Why = 'report #9' } } })
    Check ("$(Result $f)|$(Result $f2)" -cin 'limit|sent 9', 'sent 9|limit') "too many: said so, the other one still goes ($(Result $f)|$(Result $f2))"

    # The day's limit, a test kit, two windows at once
    $k = New-TestKit; [void](New-GameLog $k)
    1..10 | ForEach-Object { [void](Add-PlayerReportDay $k) }
    $f = New-Request $k; [void](Look $k { throw 'must not be called' })
    Check ((Result $f) -ceq 'limit' -and (Zips $k).Count -eq 0) 'the eleventh of a day is not made'
    Check (Add-PlayerReportDay $k '2099-01-01') 'the next day it is'
    $k = New-TestKit; $f = New-Request $k; [void](New-GameLog $k)
    $r = @(Invoke-PlayerReports $k 'kit: test' @((Join-Path $k 'game')) -Logs @((Join-Path $k 'game\longshot_log.txt')) -Url $url -UserName 'testuser' -PcName 'testpc-01')
    Check ($r.Count -eq 0 -and (Result $f) -ceq 'kept dev' -and (Zips $k).Count -eq 0 -and (Zips $k 'held').Count -eq 1) 'a test kit keeps the zip and sends nothing'
    $k = New-TestKit; $f = New-Request $k; [void](New-GameLog $k)
    $other = [powershell]::Create()   # (a mutex is one thread's: another window is another thread)
    $has = New-Object System.Threading.ManualResetEvent $false; $end = New-Object System.Threading.ManualResetEvent $false
    [void]$other.AddScript('param($has, $end) $m = New-Object System.Threading.Mutex($false, "Local\SquadalaProblem-player"); [void]$m.WaitOne(20000); [void]$has.Set(); [void]$end.WaitOne(60000); $m.ReleaseMutex(); $m.Dispose()').AddArgument($has).AddArgument($end)
    $h = $other.BeginInvoke(); [void]$has.WaitOne(30000)
    $r = Look $k $sent
    [void]$end.Set(); [void]$other.EndInvoke($h); $other.Dispose()
    Check ($r.Count -eq 0 -and -not (Result $f)) 'another window is at it: left to that one'
    [void](Look $k $sent)
    Check ((Result $f) -ceq 'sent 42') 'and taken at the next look when it was not'

    # The window beside a game, as the kit starts it (a child PowerShell, automatic reports off): kept offline, and it ends
    $seen = New-Object System.Collections.ArrayList
    $script:KitPlayerWatchRun = { param($a) [void]$seen.Add($a) }
    Start-KitPlayerReportWatch (Get-Process -Id $PID)
    $script:KitPlayerWatchRun = $null
    Check ($seen.Count -eq 1 -and $seen[0] -contains '-PlayerWatch' -and $seen[0] -contains "$PID") 'every game started on Longshot 4 gets its window'
    $kp = [System.IO.File]::ReadAllText((Join-Path $scripts 'kit-paths.ps1'))
    Check ($kp -match 'Start-KitPlayerReportWatch \$played') 'Start-KitV4Play starts it'
    $k = New-TestKit
    $game = Join-Path $k 'hookshot\game'
    New-Item -ItemType Directory -Path $game -Force | Out-Null
    foreach ($e in 'longshot.exe', 'hookshot.exe') { [System.IO.File]::WriteAllText((Join-Path $game $e), 'x') }
    [System.IO.File]::WriteAllText((Join-Path $k 'VERSION.txt'), "$release`r`n")
    $env:OOT_COOP_KIT = $k; $env:OOT_COOP_PROBLEM_SEND_URL = 'http://127.0.0.1:1/v1/problem-report'
    [void](Set-ProblemSendChoice $k $false)
    $f = New-Request $k
    New-Item -ItemType Directory -Path (Join-Path $game 'bug-reports\coop-player') -Force | Out-Null
    $sleeper = Start-Process -FilePath "$env:SystemRoot\System32\ping.exe" -ArgumentList '-n', '15', '127.0.0.1' -WindowStyle Hidden -PassThru
    $ticks = $sleeper.StartTime.ToUniversalTime().Ticks
    $w = Start-Process -FilePath "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" -WindowStyle Hidden -PassThru -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$(Join-Path $scripts 'problem-send.ps1')`"", '-PlayerWatch', '-GamePid', "$($sleeper.Id)", '-GameStart', "$ticks")
    $null = $w.Handle
    Move-Item $f (Join-Path $game "bug-reports\coop-player\$($golden.id)")
    $f = Join-Path $game "bug-reports\coop-player\$($golden.id)"
    Copy-Item (New-GameLog $k) (Join-Path $game 'longshot_log.txt')
    $until = (Get-Date).AddSeconds(60)
    while (-not (Result $f) -and -not $w.HasExited -and (Get-Date) -lt $until) { Start-Sleep -Milliseconds 300 }
    $during = -not $sleeper.HasExited
    Check ((Result $f) -ceq 'kept offline') "the window beside the game takes the request with sending off: '$(Result $f)'$(if ($during) { ' (the game still runs)' })"
    if (-not $sleeper.HasExited) { $sleeper.Kill() }
    Check ($w.WaitForExit(60000)) 'and ends with the game'
    if (-not $w.HasExited) { $w.Kill() }
    Check ((Read-ProblemSendState (Get-ProblemSendStateFile $k)).send -eq 'off') 'the answer stays off'

    # --- the Squadala window's form ("Report a problem"): the same report with no game beside it
    $env:OOT_COOP_KIT = $null; $env:OOT_COOP_PROBLEM_SEND_URL = ''
    function Look-Form([string]$Kit, [string[]]$Logs = @(), [string]$Version = $release, [scriptblock]$Send = $sent) {
        [void](Invoke-PlayerReports $Kit $Version @((Get-PlayerFormDir $Kit)) -Logs $Logs -Send $Send -Url $url -UserName 'testuser' -PcName 'testpc-01' -Pending)
    }
    $k = New-TestKit
    $wantJson = [System.IO.File]::ReadAllText((Join-Path $fixtures 'request-window-v1.json')) | ConvertFrom-Json
    Check (-not (Test-PlayerReportWaiting $k)) 'window: nothing waits before a Send'
    $f = New-PlayerFormRequest $k $wantJson.kind $wantJson.text $wantJson.id
    $gotJson = [System.IO.File]::ReadAllText((Join-Path $f 'report.json')) | ConvertFrom-Json
    $names = @($wantJson.PSObject.Properties.Name)
    $bad = @($names | Where-Object { $_ -ne 'made' -and "$($gotJson.$_)" -cne "$($wantJson.$_)" })
    Check (-not $bad.Count -and (@($gotJson.PSObject.Properties.Name) -join ',') -eq ($names -join ',') -and "$($gotJson.made)" -and @(Get-ChildItem -LiteralPath $f).Count -eq 1) "window: the golden request is what the form writes $($bad -join ' ')"
    Check (Test-PlayerReportWaiting $k) 'window: a form closed before its report went: the next start sends it'
    Look-Form $k @((Join-Path $fixtures 'request-v1\game-log.txt'))
    Check ((Result $f) -ceq 'sent 42') "window: sent [$(Result $f)]"
    $zip = @(Get-ChildItem -LiteralPath (Join-Path (Get-ProblemSendDir $k) 'sent') -Filter '*.zip')[0].FullName
    $in = Read-Zip $zip
    $want = [System.IO.File]::ReadAllText((Join-Path $fixtures 'upload-window-v1.txt')).Replace("`r`n", "`n")
    Check ($in.Count -eq 1 -and $utf8.GetString($in['problem-report.txt']).Replace("`r`n", "`n") -ceq $want) 'window: the golden request gives the golden upload'
    $k = New-TestKit
    $f = New-PlayerFormRequest $k '' 'It does not start at all'
    Look-Form $k
    $zip = @(Get-ChildItem -LiteralPath (Join-Path (Get-ProblemSendDir $k) 'sent') -Filter '*.zip')[0].FullName
    $text = $utf8.GetString((Read-Zip $zip)['problem-report.txt'])
    Check ($text.Contains('Kind: other') -and $text.Contains('Log: not found')) 'window: no game, no log: the words still go'
    Check ((Get-PlayerFormProblem '' 'short') -and -not (Get-PlayerFormProblem 'door' '') -and -not (Get-PlayerFormProblem '' '0123456789')) 'window: a kind, or 10 letters'
    $bad = @()
    foreach ($r in @(@('', '^$'), @('sent', '^Sent\. '), @('sent 7', '#7'), @('kept offline', 'No internet'), @('kept dev', 'test build'), @('limit', 'Too many'), @('held bot too old', 'full log zip'))) {
        Remove-Item -LiteralPath (Join-Path $f 'result.txt') -Force -ErrorAction SilentlyContinue
        if ($r[0]) { Write-PlayerReportResult $f $r[0] }
        if ((Get-PlayerFormSaid $f) -notmatch $r[1]) { $bad += "$($r[0]): $(Get-PlayerFormSaid $f)" }
    }
    Check (-not $bad.Count) "window: what each result says $($bad -join '; ')"
    # The window itself, driven once shown (off the screen): too little is refused and writes nothing; Send writes the request,
    # the result shows. No desktop to show it on (a service session): skipped.
    if ([Environment]::UserInteractive) {
        $k = New-TestKit
        $script:seen = @{}
        Show-PlayerForm $k -Start { param($folder) Write-PlayerReportResult $folder 'sent 42' } -Drive {
            param($w)
            $w.Form.Location = New-Object System.Drawing.Point(-4000, -4000)
            $w.Send.PerformClick()
            $script:seen.Short = $w.Say.Text
            $script:seen.Wrote = Test-Path -LiteralPath (Get-PlayerFormDir $k)
            $w.Pick.SelectedIndex = 1
            $w.Box.Text = 'The door shut'
            $w.Send.PerformClick()
            $script:seen.Sending = $w.Say.Text
            $end = (Get-Date).AddSeconds(20)
            while ($w.Say.Text -eq 'Sending...' -and (Get-Date) -lt $end) { [System.Windows.Forms.Application]::DoEvents(); Start-Sleep -Milliseconds 50 }
            $script:seen.Said = $w.Say.Text
            if ($env:PLAYER_FORM_SHOT) {   # (a picture of the window, by hand)
                $b = New-Object System.Drawing.Bitmap($w.Form.Width, $w.Form.Height)
                $w.Form.DrawToBitmap($b, (New-Object System.Drawing.Rectangle(0, 0, $b.Width, $b.Height)))
                $b.Save($env:PLAYER_FORM_SHOT); $b.Dispose()
            }
            $w.Form.Close()
        }
        $f = @(Get-PlayerReportFolders @((Get-PlayerFormDir $k)))
        $j = if ($f.Count -eq 1) { [System.IO.File]::ReadAllText((Join-Path $f[0] 'report.json')) | ConvertFrom-Json }
        Check ($script:seen.Short -like 'Pick what*' -and -not $script:seen.Wrote) "window: Send with nothing said is refused, nothing written [$($script:seen.Short)]"
        Check ($j.kind -ceq 'door' -and $j.text -ceq 'The door shut' -and $script:seen.Sending -ceq 'Sending...' -and $script:seen.Said -ceq 'Sent (report #42). Thank you!') "window: Send writes the request and says how it went [$($script:seen.Said)]"
        $k = New-TestKit
        Show-PlayerForm $k -Start { throw 'never' } -Drive { param($w) $w.Form.Location = New-Object System.Drawing.Point(-4000, -4000); $w.Box.Text = 'Words that stay here'; $w.Close.PerformClick() }
        Check (-not (Test-Path -LiteralPath (Get-PlayerFormDir $k))) 'window: Cancel writes nothing'
    } else { Write-Host 'skip window: no desktop here' }
    # -PlayerSend, the hidden window its Send starts: sends the form's report with sending off, and never the automatic queue
    $k = New-TestKit
    [System.IO.File]::WriteAllText((Join-Path $k 'VERSION.txt'), "$release`r`n")
    $env:OOT_COOP_KIT = $k; $env:OOT_COOP_PROBLEM_SEND_URL = 'http://127.0.0.1:1/v1/problem-report'
    [void](Set-ProblemSendChoice $k $true)
    $auto = Join-Path (Get-ProblemSendDir $k) '20261224-000000-00000000000000000000000000000001.zip'
    New-Item -ItemType Directory -Path (Split-Path -Parent $auto) -Force | Out-Null
    [System.IO.File]::WriteAllText($auto, 'not looked at')
    $f = New-PlayerFormRequest $k 'crash' 'It closed'
    & "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File (Join-Path $scripts 'player-report.ps1') -PlayerSend
    Check ((Result $f) -ceq 'kept offline' -and (Test-Path -LiteralPath $auto)) "window: -PlayerSend sends the player's report alone [$(Result $f)]"
} finally {
    foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k]) }
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
if ($failed) { Write-Host "$failed check(s) failed"; exit 1 }
Write-Host 'all player-report checks passed'
