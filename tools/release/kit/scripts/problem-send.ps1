# Sending problem reports (docs/problem-reports.md, "Sending"): after a game closes, the masked problem report of the
# finished sessions (problem-report.ps1: the co-op problem lines and crash lines) and Longshot's new crash records,
# masked the same way, go to the Squadala! report bot, which files them for the team. Asked at the first start with Yes
# as the default (owner 2026-12-08; n turns it off), and only when the sessions had a problem: a quiet session sends nothing. Nothing goes to Longshot.
#
#   -AtStart       start.ps1, step 5b: asks once (Yes in 20 s; again once when the answer is older), says the last result, then what problem-report.ps1
#                  -AtStart does (with sending on: the new problems are queued) and sends the queue in a hidden window.
#   -Watch <pid>   play.ps1, right after the game started: with sending on, a hidden window waits for that game to
#                  close (a crash too), then makes the report and sends it. Returns at once.
#   -AfterGame     that hidden window (-GamePid, -GameStart).
#   -SendPending   send what is queued (a hidden window from -AtStart).
#   -PlayerWatch   the hidden window beside every Longshot 4 game (kit-paths.ps1 Start-KitPlayerReportWatch; -GamePid,
#                  -GameStart): only the reports the player sends from the game's Report page (player-report.ps1), whatever
#                  the automatic reports' answer is. Nothing is sent unless the player pressed Send.
#   on | off       problem-report.cmd on / off: off turns sending off too; send turns sending (and reports) on.
#   note on | off  problem-report.cmd note on / off: the "What happened?" window after a sent crash or stuck-load report
#                  (owner 2026-12-10; design-auto-report-description-0141): the player's line goes as a second upload.
#
# The queue: logs\problem-send\<id>.zip, each zip sent once (the bot answers a resend 'already received'); a sent zip is
# kept in logs\problem-send\sent\ (the newest 10), and the last result is one line in logs\problem-send\result.txt.
# Before each upload the zip is checked again (Test-ProblemSendZip): only the kit's own file names, small, and every line
# as the masking leaves it (masking it again changes nothing, and no address, host, user or PC name is left in it). A zip
# that fails stays here and is never sent.
# Dot-source it for its functions (tools\release\tests\problem_send_test.ps1).
param([Parameter(Position = 0)][ValidateSet('on', 'off', 'send', 'nosend', 'note')][string]$Turn,
      [Parameter(Position = 1)][ValidateSet('on', 'off')][string]$Value, [switch]$AtStart,
      [int]$Watch = 0, [switch]$AfterGame, [int]$GamePid = 0, [long]$GameStart = 0, [switch]$SendPending, [switch]$PlayerWatch)

# How long a start waits for the answer (no key: yes, owner 2026-12-08)
$script:SendAskSeconds = 20
# The question's version kept with the answer ('ask' in problem-send.json): 2 = the default-yes question (owner 2026-12-08).
# A kit whose answer is older (none, or the default-no question's) is asked once again.
$script:SendAskVersion = 2
# An upload's whole time (connect, send, answer)
$script:SendTimeoutMs = 15000
# A zip not sent after this many tries (each start and each game's end tries once) or days is given up (kept locally)
$script:SendMaxTries = 30
$script:SendMaxDays = 30
$script:SendKept = 10
$script:SendNames = '^(?:problem-report\.txt|crash-record-[1-3]\.txt)$'
$script:SendMaxCrashBytes = 64 * 1024
# A report the player sent from the game (player-report.ps1): its first line, and the picture that may go with it alone.
$script:PlayerHeader = 'Squadala! problem report: player report '
$script:PlayerZipBytes = 900KB   # (the bot's own limit for these)
$script:PlayerTimeoutMs = 60000   # (a picture on a slow line)
$script:PlayerPictureBytes = 800KB
# The player's note (design-auto-report-description-0141 4.4): at most this many characters typed, "Note: " lines of at
# most NoteLine characters; the window closes itself (= skip) after NoteIdleSeconds while empty, NoteCapSeconds at most.
$script:NoteMaxChars = 500
$script:NoteLine = 200
$script:NoteIdleSeconds = 120
$script:NoteCapSeconds = 900
# A game started again before the window opens: no window over a game; checked every NoteWaitPoll s, NoteWaitCap s at most.
$script:NoteWaitPoll = 10
$script:NoteWaitCap = 6 * 3600
$script:NoteGames = @('longshot', 'hookshot', 'longshot-game', 'lichii')

function Get-ProblemSendDir([string]$Kit) { Join-Path $Kit 'logs\problem-send' }
function Get-ProblemSendStateFile([string]$Kit) { Join-Path $Kit 'logs\problem-send.json' }

# The address the kit sends to: OOT_COOP_PROBLEM_SEND_URL (tests), else scripts\problem-send-url.txt (its first line
# that is not a # comment; the release puts the bot's address there). HTTPS only (http only to this PC, for tests); ''
# when there is none: then the start does not ask and nothing is sent.
function Get-ProblemSendUrl([string]$Kit) {
    $u = "$env:OOT_COOP_PROBLEM_SEND_URL".Trim()
    # Then the address looked up at an earlier start (logs\problem-send-address.txt), then the kit's own file.
    if (-not $u) { $u = Read-ProblemSendAddressText (Get-Content -LiteralPath (Join-Path $Kit 'logs\problem-send-address.txt') -TotalCount 20 -ErrorAction SilentlyContinue) }
    if (-not $u) {
        try {
            $u = "$(@(Get-Content -LiteralPath (Join-Path $Kit 'scripts\problem-send-url.txt') -TotalCount 20 -ErrorAction Stop |
                Where-Object { $_.Trim() -and $_.Trim() -notmatch '^#' }) | Select-Object -First 1)".Trim()
        } catch { }
    }
    if ($u -match '^https://[A-Za-z0-9.-]+(:\d+)?/[\w./-]*$') { return $u }
    if ($u -match '^http://(127\.0\.0\.1|localhost)(:\d+)?/[\w./-]*$') { return $u }
    ''
}

# The first line of a text that is not a # comment, when it is an allowed address ('' otherwise).
function Read-ProblemSendAddressText($Lines) {
    $u = "$(@($Lines | Where-Object { "$_".Trim() -and "$_".Trim() -notmatch '^#' }) | Select-Object -First 1)".Trim()
    if ($u -match '^https://[A-Za-z0-9.-]+(:\d+)?/[\w./-]*$') { return $u }
    ''
}

# The address can change without a new release: the file docs/problem-send-address.txt on main (one address line).
$script:SendAddressLookup = 'https://raw.githubusercontent.com/daurosk/oot-remake-multiplayer/main/docs/problem-send-address.txt'
$script:SendLookupMs = 4000

# Runs $Work (a script block that returns text) in its own runspace and waits at most $Ms for it: a lookup that is stuck in
# DNS or connect (HttpWebRequest.Timeout and BeginGetResponse do not bound those on .NET Framework, they run on the calling
# thread) is left behind and gives $null. $Work runs in a fresh runspace: it sees only its arguments, not this script's
# variables.
function Invoke-ProblemSendTimed([scriptblock]$Work, [object[]]$ArgList = @(), [int]$Ms = 4000) {
    $ps = $null
    try {
        $ps = [powershell]::Create()
        [void]$ps.AddScript($Work.ToString())
        foreach ($a in $ArgList) { [void]$ps.AddArgument($a) }
        $h = $ps.BeginInvoke()
        if (-not $h.AsyncWaitHandle.WaitOne($Ms)) { try { [void]$ps.BeginStop($null, $null) } catch { }; return $null }
        $o = @($ps.EndInvoke($h))
        $ps.Dispose()
        if ($o.Count -eq 0) { return $null }
        return "$($o[0])"
    } catch { return $null }
}

$script:SendLookupWork = {
    param($Url, $Ms)
    try { [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12 } catch { }
    $req = [System.Net.HttpWebRequest]::Create($Url)
    $req.Timeout = $Ms
    $req.ReadWriteTimeout = $Ms
    $req.AllowAutoRedirect = $false
    $req.UserAgent = 'Squadala-kit'
    $resp = $req.GetResponse()
    try {
        if ([int]$resp.StatusCode -ne 200) { return '' }
        $r = New-Object System.IO.StreamReader($resp.GetResponseStream())
        try { $t = $r.ReadToEnd(); if ($t.Length -gt 4096) { $t = '' } } finally { $r.Dispose() }
        return $t
    } finally { $resp.Dispose() }
}

# Looks the address up (same GitHub access as Update.bat), short time limit, and caches a valid answer in
# logs\problem-send-address.txt. Any failure keeps what was cached (or the kit's file). It only reads: nothing is sent,
# and sending still needs the player's yes. $Fetch (tests) is the lookup's work block (it returns the file's text and goes
# through the same timed path; it runs in its own runspace, see Invoke-ProblemSendTimed). $Ms = the wall-time limit.
# $Send is the player's answer: with 'off' (no sending) nothing is requested at all.
function Update-ProblemSendAddress([string]$Kit, [scriptblock]$Fetch = $null, [string]$Send = '', [int]$Ms = $script:SendLookupMs) {
    if ($Send -eq 'off' -or "$env:OOT_COOP_PROBLEM_ADDRESS_LOOKUP".Trim() -eq 'off') { return '' }   # (the env: tests whose kit must not see main's live address)
    try {
        if ($Fetch) { $text = Invoke-ProblemSendTimed $Fetch @() $Ms }
        else { $text = Invoke-ProblemSendTimed $script:SendLookupWork @($script:SendAddressLookup, $Ms) $Ms }
        if ($null -eq $text) { return '' }
        $u = Read-ProblemSendAddressText ("$text" -split "`r?`n" | Select-Object -First 20)
        if ($u) {
            $dir = Join-Path $Kit 'logs'
            if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }
            [System.IO.File]::WriteAllText((Join-Path $dir 'problem-send-address.txt'), "$u`n")
            return $u
        }
    } catch { }
    ''
}

# The answer ('' = never asked, on, off), this install's random id (made when the player says yes; 32 hex digits,
# nothing about the PC or the player), and the crash records already in a report.
function Read-ProblemSendState([string]$Path) {
    $s = @{ send = ''; install = ''; crashes = @(); asked = ''; ask = 0; note = ''; note_day = '' }
    # (none yet: never asked. Not read and caught: a start's transcript logged the caught error as a TerminatingError in
    # every start-log.txt, a false lead in a player's zip; Discord 2026-12-09, fix-discord-u16)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $s }
    try {
        $j = Get-Content -LiteralPath $Path -Raw -ErrorAction Stop | ConvertFrom-Json
        if ($j.send -in @('on', 'off')) { $s.send = $j.send }
        if ("$($j.install)" -match '^[0-9a-f]{32}$') { $s.install = "$($j.install)" }
        if ($j.crashes) { $s.crashes = @($j.crashes | ForEach-Object { "$_" }) }
        if ($j.asked) { $s.asked = "$($j.asked)" }
        if ("$($j.ask)" -match '^\d{1,3}$') { $s.ask = [int]"$($j.ask)" }
        if ($j.note -in @('on', 'off')) { $s.note = $j.note }
        if ("$($j.note_day)" -match '^\d{4}-\d{2}-\d{2}$') { $s.note_day = "$($j.note_day)" }
    } catch { }
    $s
}

function Write-ProblemSendState([string]$Path, [hashtable]$State) {
    $dir = Split-Path -Parent $Path
    if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
    $json = [ordered]@{ send = $State.send; install = $State.install; asked = $State.asked; ask = [int]$State.ask
        note = "$($State.note)"; note_day = "$($State.note_day)"
        crashes = @($State.crashes | Select-Object -Last 200) } | ConvertTo-Json -Depth 4
    $tmp = "$Path.new"
    [System.IO.File]::WriteAllText($tmp, $json, (New-Object System.Text.UTF8Encoding $false))
    Move-Item -LiteralPath $tmp -Destination $Path -Force
}

function New-ProblemSendId { [guid]::NewGuid().ToString('N') }

# Two locks (a game's end and a start, or two games, at the same moment): 'reports' for the two state files while a
# report is made, 'queue' while the queue is sent (an upload can take seconds; a start never waits for it). $null when
# another holds it longer than $Seconds.
function Enter-ProblemSendLock([int]$Seconds = 60, [string]$Which = 'reports') {
    $m = New-Object System.Threading.Mutex($false, "Local\SquadalaProblem-$Which")
    try { if ($m.WaitOne($Seconds * 1000)) { return $m } } catch [System.Threading.AbandonedMutexException] { return $m }
    $m.Dispose()
    $null
}
function Exit-ProblemSendLock($Lock) { if ($Lock) { try { $Lock.ReleaseMutex() } catch { }; $Lock.Dispose() } }

# The question (owner 2026-12-08: Yes is the default): N is no; Y, Enter or no key in $Seconds is yes; no console
# (input redirected) is yes. $ReadKey: tests.
function Read-ProblemSendAnswer([int]$Seconds = $script:SendAskSeconds, [scriptblock]$ReadKey = $null, [string]$Url = '') {
    $q = 'Send automatic problem reports to the Squadala team? (Y/n)'
    Write-Host ''
    Write-Host $q
    Write-Host '  Masked, only after a game with a problem. Turn off any time: scripts\problem-report.cmd off'
    $redirected = $true
    try { $redirected = [Console]::IsInputRedirected } catch { }
    if ($redirected -and -not $ReadKey) { Write-Host "  y (no console: yes)"; return $true }
    if (-not $ReadKey) { [void](Clear-KitKeysAhead) }   # (kit-paths.ps1: a local co-op digit is kept, row 302)
    $end = (Get-Date).AddSeconds($Seconds)
    $left = -1
    while ((Get-Date) -lt $end) {
        $now = [int][Math]::Ceiling(($end - (Get-Date)).TotalSeconds)
        if ($now -ne $left) { $left = $now; Write-Host -NoNewline "`r  (press N not to send; Y, Enter or no key in $left s: yes)  " }
        $key = if ($ReadKey) { & $ReadKey } elseif ([Console]::KeyAvailable) { [Console]::ReadKey($true) } else { $null }
        if ($key) {
            if ("$($key.Key)" -eq 'N') { Write-Host 'n'; return $false }
            if ("$($key.Key)" -eq 'Y' -or "$($key.Key)" -eq 'Enter') { Write-Host 'y'; return $true }
            [void](Save-KitLocalDigit $key)
        }
        Start-Sleep -Milliseconds 100
    }
    Write-Host 'y'
    $true
}

# Sets the answer in both states: sending on turns the reports on too (the report is what is sent).
function Set-ProblemSendChoice([string]$Kit, [bool]$On) {
    $sf = Get-ProblemSendStateFile $Kit
    $s = Read-ProblemSendState $sf
    $s.send = if ($On) { 'on' } else { 'off' }
    $s.asked = (Get-Date -Format 'yyyy-MM-dd')
    $s.ask = $script:SendAskVersion   # (an answer by hand, problem-report.cmd send/nosend/off, counts as one too)
    if ($On -and -not $s.install) { $s.install = New-ProblemSendId }
    Write-ProblemSendState $sf $s
    # (a No here also answers problem-report.ps1's older question for a player who never had it: one question a start)
    $rf = Get-ProblemStateFile $Kit
    $r = Read-ProblemState $rf
    $choice = if ($On) { 'on' } elseif (-not $r.choice) { 'off' } else { $r.choice }
    if ($r.choice -ne $choice) { $r.choice = $choice; Write-ProblemState $rf $r }
    $s
}

# Longshot's crash records (crash-<UTC>.txt in the game's pending folder, Get-KitCrashPendingDir, as coop_problem_ask.h reads them; an
# "unclean-" one only when its 'log_tail_device_lost: yes' flag says the log ended in a lost GPU device: tooling-devlost-send-0141) and the module's stuck-load records (stuck-<UTC>.txt in coop-stuck beside pending: a load that never
# ended, fix-stuck-load-0141) that no report had yet, oldest first, at most 3.
function Get-ProblemCrashRecords([string[]]$GameDirs, [string[]]$Known, [string]$Version = '', $Installed = $null,
                                 [System.Collections.ArrayList]$Old = $null) {
    $found = @()
    foreach ($d in $GameDirs) {
        $p = Get-KitCrashPendingDir $d
        $found += @(Get-ChildItem -LiteralPath $p -Filter 'crash-*.txt' -File -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -match '^crash-\d{8}T\d{6}Z' -and $Known -notcontains $_.Name })
        $found += @(Get-ChildItem -LiteralPath $p -Filter 'unclean-*.txt' -File -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -match '^unclean-\d{8}T\d{6}Z' -and $Known -notcontains $_.Name -and (Test-ProblemUncleanDevLost $_.FullName) })
        $found += @(Get-ChildItem -LiteralPath (Join-Path (Split-Path -Parent $p) 'coop-stuck') -Filter 'stuck-*.txt' -File -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -match '^stuck-\d{8}T\d{6}Z' -and $Known -notcontains $_.Name })
    }
    # (0.14.1: only this kit's game's records; an older one is counted in $Old, not sent)
    $cur = @()
    foreach ($f in $found) {
        if (Test-ProblemCrashCurrent $f $Version $Installed) { $cur += $f } elseif ($null -ne $Old) { [void]$Old.Add($f) }
    }
    @($cur | Sort-Object { $_.Name -replace '^(crash|stuck|unclean)-', '' } | Select-Object -Last 3)
}

# An unclean-<UTC>.txt record (the game ended without its own exit) whose 'log_tail_device_lost:' line says yes: the log's end
# shows the GPU device was lost, so it is a crash in all but name. Any other unclean record (a closed window, a power cut) is no
# problem and is not sent. Only that one line is read (the record is data).
function Test-ProblemUncleanDevLost([string]$Path) {
    try {
        foreach ($l in @(Get-Content -LiteralPath $Path -TotalCount 200 -ErrorAction Stop)) {
            if ($l -match '^\s*log_tail_device_lost:\s*(\S+)') { return ($Matches[1] -ieq 'yes') }
        }
    } catch { }
    $false
}

# Whether a crash record was made by this kit's game: its 'version:' line is the installed version ($Version, the kit's
# VERSION.txt line, may hold it among other words), or it was made (its 'when:' line, else the UTC stamp in its name) at or
# after $Installed (the kit's install time). A record that says nothing of either, in a kit with no known install time, is kept.
function Test-ProblemCrashCurrent($File, [string]$Version, $Installed) {
    $ver = ''; $when = $null
    try {
        foreach ($l in @(Get-Content -LiteralPath $File.FullName -TotalCount 60 -ErrorAction Stop)) {
            if (-not $ver -and $l -match '^\s*version:\s*(.+?)\s*$') { $ver = $Matches[1] }
            elseif ($null -eq $when -and $l -match '^\s*when:\s*(.+?)\s*$') {
                $t = [datetime]::MinValue
                if ([datetime]::TryParse($Matches[1], [System.Globalization.CultureInfo]::InvariantCulture,
                        [System.Globalization.DateTimeStyles]'AdjustToUniversal, AssumeUniversal', [ref]$t)) { $when = $t }
            }
        }
    } catch { }
    if ($ver -and $Version -and $Version.IndexOf($ver, [System.StringComparison]::OrdinalIgnoreCase) -ge 0) { return $true }
    if ($null -eq $when -and $File.Name -match '^(?:crash|stuck|unclean)-(\d{8})T(\d{6})Z') {
        $t = [datetime]::MinValue
        if ([datetime]::TryParseExact($Matches[1] + $Matches[2], 'yyyyMMddHHmmss', [System.Globalization.CultureInfo]::InvariantCulture,
                [System.Globalization.DateTimeStyles]'AdjustToUniversal, AssumeUniversal', [ref]$t)) { $when = $t }
    }
    if ($null -ne $Installed -and $null -ne $when) { return ($when -ge ([datetime]$Installed).ToUniversalTime()) }
    -not ($ver -and $Version)
}

# A stuck load's missing files (fix-stuck-load-0141): Longshot's 'fs: OpenFile(...): not found' lines of that load, up
# to the module's 'coop: stuck load: a scene load' line, in the newest log that has one. Raw (the caller masks them);
# at most 40. tooling-stuck-load-record-0143 (row 952): the load starts at the LATER of the last 'scene load began' and
# the last "title's menu is gone" before the stuck line: the boot's load runs on through the boot title into the first
# save load with no new 'began' line, so 'began' alone took the boot's own probes. No "menu is gone" before it: no load
# start after the title is known, and Note says so (no boot lines). Coop: the last 30 'coop:' lines before the stuck
# line (as a crash's lines go), raw too.
$script:StuckFsMax = 40
$script:StuckCoopMax = 30
# fix-stuck-load-title-subscreen-0144 (rows 1336 1343 1348: 26 of the 30 lines were these): the periodic 'coop:' lines
# are left out of the stuck record's last StuckCoopMax lines, so the lines that say what the player did stay in.
$script:StuckCoopSkip = 'native tags: no markers|memory: screen heap|memory: process|mem: commit_free|flags native: the game''s applier ran|world wraps: the game''s flag applier'
function Get-ProblemStuckLines([string[]]$Logs) {
    foreach ($log in @($Logs | Sort-Object { (Get-Item -LiteralPath $_ -ErrorAction SilentlyContinue).LastWriteTime } -Descending)) {
        $lines = @()
        try { $lines = @(Get-Content -LiteralPath $log -Encoding UTF8 -ErrorAction Stop) } catch { continue }   # (UTF-8: a name with an accent is masked)
        $stuck = -1
        for ($i = $lines.Count - 1; $i -ge 0; $i--) { if ($lines[$i] -match 'coop: stuck load: a scene load') { $stuck = $i; break } }
        if ($stuck -lt 0) { continue }
        $began = -1; $gone = -1
        for ($i = $stuck; $i -ge 0 -and ($began -lt 0 -or $gone -lt 0); $i--) {
            if ($began -lt 0 -and $lines[$i] -match 'scene load began') { $began = $i }
            # (the later of the menu's and the title screen's going: a page of the title, Options, hides the menu only)
            if ($gone -lt 0 -and $lines[$i] -match "title's menu is gone|title: the title screen is gone") { $gone = $i }
        }
        $coop = New-Object 'System.Collections.Generic.List[string]'
        for ($i = $stuck - 1; $i -ge 0 -and $coop.Count -lt $script:StuckCoopMax; $i--) { if ($lines[$i] -match 'coop:' -and $lines[$i] -notmatch $script:StuckCoopSkip) { $coop.Insert(0, $lines[$i]) } }
        if ($gone -lt 0) { return @{ Fs = @(); Coop = $coop.ToArray(); Note = 'no load start found after the title' } }
        $from = [Math]::Max($began, $gone)
        return @{ Fs = @($lines[$from..$stuck] | Where-Object { $_ -match 'fs: OpenFile\(.*\): not found' } | Select-Object -First $script:StuckFsMax)
                  Coop = $coop.ToArray(); Note = '' }
    }
    @{ Fs = @(); Coop = @(); Note = '' }
}

# A 'device lost' / 'Vulkan fatal' crash record (tooling-devlost-context-0141): the 60 lines of that run's log before its last
# 'device lost' line (that line included) and the log's GPU / driver / VRAM lines (at most 12), raw (the caller masks them).
# The GPU lines first hold (fix-igpu-wmma-network-stub-0143) the first line of each start line that names the GPU's path
# (DevLostGpuFirst) and the run's last video-memory allowance line and last memory line before the loss (DevLostGpuLast);
# the log's other GPU / driver / VRAM lines fill the rest, in the log's order. fix-devlost-writeback-gap-0144 (rows 957,
# 1152): DevLostGpuLast also holds the last sparse mirrors', imports', write-backs left out and drawn parts lines and the
# device-lost report's memory line (patches-v4 0060). fix-local-games-vram-over-allowance-0144 (row
# 1542): the start's switches line (a local game's share of the card) and the last share read in play (vram-share.txt).
# fix-devlost-w5700-record-r3-0153 (row 2262): the mesh fallback's last lines: its records area grown or refused, the last other
# word of it, what it cut (its records area's line has a prefix of its own: a later 'vk: fallback:' line would hide it).
# fix-devlost-dlss-evaluate-0152 (row 2553): the last word on DLSS's queue, its feature (sizes, mode), frame generation, DLSS 5. Events (Windows): the System log's display
# events of the 10 minutes before the record's 'when:' (else the UTC stamp in its name): id 4101 (the display driver
# stopped responding and was reset) and any of the source nvlddmkm, each as its UTC time (20261212T095830Z), id and source only (no message
# text, which may hold the PC's or user's name), at most 20 (Get-ProblemDisplayEvents).
# The run is found by Get-ProblemCrashedRun; without its log the display events still come (DevLost: such a record). Only the record's reason:/run_id:/log: lines are
# read (player text is data). Empty for another reason or no such log.
$script:DevLostTail = 60
$script:DevLostGpuMax = 30
$script:DevLostGpuFirst = @('vk: native matrix multiplies', 'vk: GPU hang watch', 'vk: RX_VK_CHECKPOINTS', 'vk: integrated GPU or AMD RDNA 3:',
    'vk: switches set (', 'vk: fault map:')
$script:DevLostGpuLast = @("vk: over the driver's video-memory allowance", 'mem: commit_free=', 'vk: sparse mirrors:', 'vk: imports:',
    'vk: write-backs left out', 'vk: drawn parts', 'vk: device lost: memory:', 'vk: test allowance (RX_VK_TEST_ALLOWED_FILE)',
    'vk: device lost: heaps:', 'vk: device lost: give-backs:', 'vk: device lost: sparse:', "vk: the driver's allowance is the count itself",
    'vk: fallback: the mesh records area', 'vk: fallback:', 'vk: mesh fallback cuts so far',
    'vk: async DLSS:', 'vk: NVIDIA DLSS: feature', 'vk: DLSS Frame Gen', 'vk: DLSS 5 Neural Rendering')
$script:DevLostEventMinutes = 10
$script:DevLostEventMax = 20
# (how the System log is read; a test puts a stand-in here: param($Filter) gives events with TimeCreated, Id, ProviderName)
$script:ProblemEventReader = { param([hashtable]$Filter) Get-WinEvent -FilterHashtable $Filter -MaxEvents 50 -ErrorAction Stop }
function Get-ProblemDisplayEvents($When) {
    if ($null -eq $When) { return @() }
    $to = ([datetime]$When).ToUniversalTime()
    $from = $to.AddMinutes(-$script:DevLostEventMinutes)
    $seen = @{}
    $got = New-Object System.Collections.Generic.List[object]
    foreach ($f in @(@{ LogName = 'System'; Id = 4101 }, @{ LogName = 'System'; ProviderName = 'nvlddmkm' })) {
        # (Get-WinEvent compares local times; no such event or no such source: nothing)
        $f.StartTime = $from.ToLocalTime(); $f.EndTime = $to.ToLocalTime()
        try {
            foreach ($e in @(& $script:ProblemEventReader $f)) {
                if ($null -eq $e) { continue }
                $t = ([datetime]$e.TimeCreated).ToUniversalTime()
                $k = "$($t.Ticks) $($e.Id) $($e.ProviderName)"
                if (-not $seen.ContainsKey($k)) { $seen[$k] = 1; $got.Add([pscustomobject]@{ T = $t; Id = [int]$e.Id; Src = "$($e.ProviderName)" }) }
            }
        } catch { }
    }
    @($got | Sort-Object T | Select-Object -First $script:DevLostEventMax | ForEach-Object {
        "$($_.T.ToString('yyyyMMddTHHmmssZ')) event $($_.Id) $($_.Src)"   # (no colons: an hh:mm:ss reads as an address to the gate)
    })
}
# The record's time: its 'when:' line, else the UTC stamp in its name; $null when neither
function Get-ProblemRecordWhen([string]$Record) {
    try {
        foreach ($l in @(Get-Content -LiteralPath $Record -TotalCount 60 -ErrorAction Stop)) {
            if ($l -match '^\s*when:\s*(.+?)\s*$') {
                $t = [datetime]::MinValue
                if ([datetime]::TryParse($Matches[1], [System.Globalization.CultureInfo]::InvariantCulture,
                        [System.Globalization.DateTimeStyles]'AdjustToUniversal, AssumeUniversal', [ref]$t)) { return $t }
                break
            }
        }
    } catch { }
    if ((Split-Path -Leaf $Record) -match '^(?:crash|stuck|unclean)-(\d{8})T(\d{6})Z') {
        $t = [datetime]::MinValue
        if ([datetime]::TryParseExact($Matches[1] + $Matches[2], 'yyyyMMddHHmmss', [System.Globalization.CultureInfo]::InvariantCulture,
                [System.Globalization.DateTimeStyles]'AdjustToUniversal, AssumeUniversal', [ref]$t)) { return $t }
    }
    $null
}
# The crashed run's lines (fix-devlost-no-log-context-0152, rows 2169 2172): @{ Log; Lines } of the log that holds the run's
# own 'run_id:' line, $null when none does. The whole log is looked through: a game Longshot started again (the Insert
# menu's Restart now, a mod change) goes on in the same squadala-run.log, so the run's id can be thousands of lines in; only
# that run's lines are returned, up to the next run's id. A record without a run_id: the log it names, only when that log
# has no id either (Longshot's own log name goes to the next run at every start: never another run's lines).
# Read a line at a time as UTF-8 (as Get-ProblemLogNames reads the names masked in these lines), and of a huge run only its
# first $ProblemRunHead and last $ProblemRunTail lines are kept.
$script:ProblemRunIdLine = '^\s*(?:\[[^\]]*\]\s*)*run_id:\s*([0-9a-f]{16,})\s*$'
$script:ProblemRunHead = 5000
$script:ProblemRunTail = 100000
function Get-ProblemCrashedRun([string]$RunId, [string]$LogName, [string[]]$Logs) {
    foreach ($log in @($Logs | Where-Object { $_ })) {
        if (-not $RunId -and (-not $LogName -or (Split-Path -Leaf $log) -ne $LogName)) { continue }
        $head = New-Object 'System.Collections.Generic.List[string]'
        $tail = New-Object 'System.Collections.Generic.Queue[string]'
        $headMax = $script:ProblemRunHead; $tailMax = $script:ProblemRunTail
        $ids = 0; $found = $false; $on = $true   # (the lines above the log's first id are that run's)
        try {
            $reader = New-Object System.IO.StreamReader((Open-ProblemLog $log), (New-Object System.Text.UTF8Encoding $false), $true)
            try {
                while ($null -ne ($line = $reader.ReadLine())) {
                    if ($line.Contains('run_id:') -and $line -match $script:ProblemRunIdLine) {
                        $ids++
                        if (-not $RunId) { break }
                        if ($Matches[1] -eq $RunId) { $found = $true; $on = $true }
                        elseif ($found) { break }
                        else { $on = $false; $head.Clear(); $tail.Clear() }
                    }
                    if (-not $on) { continue }
                    if ($head.Count -lt $headMax) { $head.Add($line) }
                    else { $tail.Enqueue($line); if ($tail.Count -gt $tailMax) { [void]$tail.Dequeue() } }
                }
            } finally { $reader.Dispose() }
        } catch { continue }
        if ($found -or (-not $RunId -and -not $ids)) { $head.AddRange($tail); return @{ Log = $log; Lines = $head.ToArray() } }
    }
    $null
}
# This PC's graphics cards as Windows lists them, for a 'device lost' record: name and driver version only, at most 4. The
# version's last number apart ('32.0.15 build 6094'): four numbers with dots read as an address to the gate.
$script:ProblemCardReader = { Get-CimInstance Win32_VideoController -OperationTimeoutSec 15 -ErrorAction Stop }   # (tests put a stand-in here)
function Get-ProblemCards {
    try {
        @(& $script:ProblemCardReader | Where-Object { $_ -and $_.Name } | Select-Object -First 4 | ForEach-Object {
            "$($_.Name), driver $(if ($_.DriverVersion) { "$($_.DriverVersion)" -replace '\.(\d+)$', ' build $1' } else { 'not known' })"
        })
    } catch { }
}
function Get-ProblemDevLostLines([string]$Record, [string[]]$Logs) {
    $reason = ''; $runId = ''; $logName = ''
    try {
        foreach ($l in @(Get-Content -LiteralPath $Record -TotalCount 200 -ErrorAction Stop)) {
            if (-not $reason -and $l -match '^\s*reason:\s*(.*?)\s*$') { $reason = $Matches[1] }
            if (-not $runId -and $l -match 'run_id:\s*([0-9a-f]{16,})') { $runId = $Matches[1] }
            if (-not $logName -and $l -match '^\s*log:\s*(.+?)\s*$') { $logName = ($Matches[1] -split '[\\/]')[-1] }
        }
    } catch { return @{ Tail = @(); Gpu = @() } }
    if ($reason -notmatch '(?i)device[ _]lost|vulkan fatal' -and -not ((Split-Path -Leaf $Record) -like 'unclean-*' -and (Test-ProblemUncleanDevLost $Record))) { return @{ Tail = @(); Gpu = @() } }
    $events = @(Get-ProblemDisplayEvents (Get-ProblemRecordWhen $Record))   # (no log needed: sent without one too)
    $run = Get-ProblemCrashedRun $runId $logName $Logs
    if (-not $run) { return @{ Tail = @(); Gpu = @(); Events = $events; DevLost = $true } }
    $lines = @($run.Lines)
    $end = $lines.Count - 1
    for ($i = $lines.Count - 1; $i -ge 0; $i--) { if ($lines[$i] -match '(?i)device[ _]lost|vulkan fatal') { $end = $i; break } }
    $from = [Math]::Max(0, $end - $script:DevLostTail)
    $at = New-Object System.Collections.Generic.List[int]
    foreach ($p in $script:DevLostGpuFirst) {
        for ($i = 0; $i -le $end; $i++) { if ($lines[$i].Contains($p)) { if (-not $at.Contains($i)) { $at.Add($i) }; break } }
    }
    foreach ($p in $script:DevLostGpuLast) {
        for ($i = $end; $i -ge 0; $i--) { if ($lines[$i].Contains($p)) { if (-not $at.Contains($i)) { $at.Add($i) }; break } }
    }
    for ($i = 0; $i -lt $lines.Count -and $at.Count -lt $script:DevLostGpuMax; $i++) {
        $l = $lines[$i]
        if ($l -match '(?i)\bGPU\b|\bVRAM\b|\bdriver\b' -and -not $at.Contains($i) -and
            -not @($script:DevLostGpuLast | Where-Object { $l.Contains($_) }).Count) { $at.Add($i) }   # (only the last of those)
    }
    $gpu = @($at | Sort-Object | Select-Object -First $script:DevLostGpuMax | ForEach-Object { $lines[$_] })
    @{ Tail = @($lines[$from..$end]); Gpu = $gpu; Events = $events; DevLost = $true }
}

# The next start's word on the last crash (kit-crash-next-start-hint-0143): the newest crash record of this kit's game
# (Get-ProblemCrashRecords: crash-*.txt, a device-lost unclean-*.txt; a stuck load is no crash) gets one line, once per
# record (its name kept in logs\crash-hint.txt), whatever the sending choice. The id comes only from text in the record:
# 'overlay' when a line names one of the DLLs of docs/known-issues.md ("A crash in the graphics driver with OBS game
# capture or Overwolf running"; Longshot's record names modules only on its module_offset:/host_backtrace: lines, no
# module list), 'device-lost' by the test Get-ProblemDevLostLines uses, else 'other'. The wording is the Linux kit's
# (problem_report.py CRASH_HINTS) and docs/setup.md's; tools/release/tests/fixtures/crash-hints.txt holds it for both tests.
$script:CrashHintText = [ordered]@{
    'overlay'     = 'Last time the game closed by itself in the graphics driver or an overlay (OBS game capture, Overwolf); not caused by co-op. Close OBS game capture (use Window or Display capture instead) and other overlays, update the GPU driver, then play.'
    'device-lost' = 'Last time the game closed by itself: the graphics driver reset ("device lost"); not caused by co-op. Update the GPU driver and close overlays such as OBS game capture or Overwolf; on a small graphics card do not run two games at once.'
    'other'       = 'The game closed by itself last time; a report was made.'
}
function Get-ProblemCrashHintId([string]$Path) {
    $reason = ''; $overlay = $false
    try {
        foreach ($l in @(Get-Content -LiteralPath $Path -TotalCount 400 -ErrorAction Stop)) {
            if (-not $reason -and $l -match '^\s*reason:\s*(.*?)\s*$') { $reason = $Matches[1] }
            if ($l -match '(?i)(?<![\w.-])(?:nvoglv64|(?:ow-)?graphics-hook64)\.dll\b') { $overlay = $true }
        }
    } catch { return 'other' }
    if ($overlay) { return 'overlay' }
    if ($reason -match '(?i)device[ _]lost|vulkan fatal' -or ((Split-Path -Leaf $Path) -like 'unclean-*' -and (Test-ProblemUncleanDevLost $Path))) { return 'device-lost' }
    'other'
}
function Get-ProblemCrashHintFile([string]$Kit) { Join-Path $Kit 'logs\crash-hint.txt' }
# @{ Id; Name; Text } for the newest record not said yet, else $null (no record: nothing read but the folders).
function Get-ProblemCrashHint([string[]]$GameDirs, [string]$Version, $Installed, [string]$StateFile) {
    $recs = @(Get-ProblemCrashRecords $GameDirs @() $Version $Installed | Where-Object { $_.Name -notlike 'stuck-*' })
    if ($recs.Count -eq 0) { return $null }
    $rec = $recs[-1]
    $said = ''
    try { $said = "$(Get-Content -LiteralPath $StateFile -TotalCount 1 -ErrorAction Stop)".Trim() } catch { }
    if ($said -eq $rec.Name) { return $null }
    $id = Get-ProblemCrashHintId $rec.FullName
    @{ Id = $id; Name = $rec.Name; Text = $script:CrashHintText[$id] }
}
# Says it (start.ps1 5b, before the question: never waits, never asks) and remembers the record.
function Show-ProblemCrashHint([string]$Kit, [string]$Version, [string[]]$GameDirs = $null) {
    if ($null -eq $GameDirs) { $GameDirs = @(Get-ProblemGameDirs $Kit) }
    $f = Get-ProblemCrashHintFile $Kit
    $h = Get-ProblemCrashHint $GameDirs $Version (Get-ProblemInstalled $Kit) $f
    if (-not $h) { return }
    Write-Host $h.Text -ForegroundColor Yellow
    try { [System.IO.File]::WriteAllText($f, $h.Name + "`r`n") } catch { }
}

# The game folders whose crash records are this kit's (Add-ProblemSendReport, Show-ProblemCrashHint).
function Get-ProblemGameDirs([string]$Kit) {
    $dirs = @(Get-KitLogGameExes $Kit | ForEach-Object { Get-KitHookshotLogDirs $_ })
    $v4 = Get-KitV4Install
    if ($v4) { $dirs += @(Get-KitV4Layouts $v4 | ForEach-Object { $_.GameDir } | Where-Object { $_ }) }
    @($dirs | Select-Object -Unique)
}

# A crash record, masked as a problem line is: Protect-LogText, players' names (those in $Names, from the sessions' logs,
# and any the record itself gives where the module writes one) as <name>, then the address gate drops a line. 64 KB at
# most (the first 4000 lines).
function Get-ProblemCrashText([string]$Path, [hashtable]$Mask, [string]$UserName = $env:USERNAME,
                              [string]$PcName = $env:COMPUTERNAME, [System.Collections.Generic.HashSet[string]]$Names = $null) {
    if ($null -eq $Names) { $Names = New-Object 'System.Collections.Generic.HashSet[string]' }
    $raw = New-Object System.Collections.Generic.List[string]
    $stream = Open-ProblemLog $Path
    try {
        $reader = New-Object System.IO.StreamReader($stream, (New-Object System.Text.UTF8Encoding $false), $true)
        try {
            while ($raw.Count -lt 4000 -and $null -ne ($line = $reader.ReadLine())) { Add-ProblemNames $line $Names; $raw.Add($line) }
        } finally { $reader.Dispose() }
    } finally { $stream.Dispose() }
    $out = New-Object System.Text.StringBuilder
    foreach ($line in $raw) {
        $m = Protect-ProblemNames (Protect-LogText $line $Mask $UserName $PcName) $Names
        if (Test-ProblemHasAddress $m) { $m = '(a line with an address was left out)' }
        if ($out.Length + $m.Length + 2 -gt $script:SendMaxCrashBytes) { [void]$out.Append("(cut)`r`n"); break }
        [void]$out.Append($m).Append("`r`n")
    }
    $out.ToString()
}

# tooling-problem-filter-28-0144 (row 1385): a report whose sessions say 'OOTRR could not make the seed' goes with the
# last $ProblemOotrrKept lines of OOTRR's own output (last-build.txt, which collect-logs picks too), masked as the rest, in
# problem-report.txt under its own heading (no new file name: the bot takes the zip as before). (as problem_report.py)
$script:ProblemOotrrKept = 40
$script:ProblemOotrrSeed = 'OOTRR could not make the seed \('
$script:ProblemOotrrPath = 'OOTRR could not make the seed \([^)]*\): OOTRR''s output is in (.+?last-build\.txt)\s*$'
# The last-build.txt the newest session's seed line names; with only the chat's short line (no path), the game's mods
# folder up to three folders above a log (where collect-logs looks). $null when there is none.
function Get-ProblemOotrrFile([string[]]$Logs) {
    $sorted = @(@($Logs) | Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) } |
        Sort-Object { (Get-Item -LiteralPath $_).LastWriteTime } -Descending)
    foreach ($log in $sorted) {
        $hit = @(Select-String -LiteralPath $log -Pattern $script:ProblemOotrrPath -Encoding UTF8 -ErrorAction SilentlyContinue) | Select-Object -Last 1
        if ($hit) {
            $p = $hit.Matches[0].Groups[1].Value
            if (Test-Path -LiteralPath $p -PathType Leaf) { return $p }
        }
    }
    foreach ($log in $sorted) {
        $d = Split-Path -Parent $log
        for ($i = 0; $i -lt 3 -and $d; $i++) {
            $p = Join-Path $d 'mods\oot-remake-randomizer\last-build.txt'
            if (Test-Path -LiteralPath $p -PathType Leaf) { return $p }
            $d = Split-Path -Parent $d
        }
    }
    $null
}
# Its last lines under their own heading, masked as a crash's lines (an address line left out, cut as problem lines are).
function Get-ProblemOotrrText([string]$Path, $Mask, [string]$UserName, [string]$PcName, $Names) {
    if ($null -eq $Names) { $Names = New-Object 'System.Collections.Generic.HashSet[string]' }
    $all = @([System.IO.File]::ReadAllLines($Path))   # (a BOM picks the encoding: PowerShell's *> writes UTF-16)
    $n = $all.Count
    while ($n -gt 0 -and -not $all[$n - 1].Trim()) { $n-- }
    $from = [math]::Max(0, $n - $script:ProblemOotrrKept)
    $out = @('', "OOTRR's output (last-build.txt): its last $($n - $from) of $n line(s):")
    for ($i = $from; $i -lt $n; $i++) {
        $m = Protect-ProblemNames (Protect-LogText $all[$i] $Mask $UserName $PcName) $Names
        if (Test-ProblemHasAddress $m) { $m = '(a line with an address was left out)' } elseif ($m.Length -gt (Get-ProblemLineCut $m)) { $m = $m.Substring(0, (Get-ProblemLineCut $m)) }
        $out += $m
    }
    ($out -join "`r`n") + "`r`n"
}

# fix-crash-record-fatal-text-0144 (rca-crash-hos-fatal-ai-0144): beside a crash record, the game folder's exefs_switch.txt
# (in the game's pending bug report folder, beside the record): its header and its 'switch <n> <mod>' lines only (which mods'
# ExeFS patches the build put behind a switch; the 'write' lines after them are bytes, not read), masked as the record.
# Read at the send: a rebuild since the crash may have changed it, which the heading says. At most $ProblemExefsSwitchMax.
$script:ProblemExefsSwitchMax = 64
function Get-ProblemExefsSwitchText([string]$CrashPath, $Mask, [string]$UserName, [string]$PcName, $Names) {
    if ($null -eq $Names) { $Names = New-Object 'System.Collections.Generic.HashSet[string]' }
    $game = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $CrashPath))
    if ((Split-Path -Leaf $game) -eq 'diagnostics') { $game = Split-Path -Parent $game }
    $file = Join-Path $game 'exefs_switch.txt'
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { return "The game folder's exefs_switch.txt: none (no mod's ExeFS patches are behind a switch)`r`n" }
    $rows = @()
    try {
        $r = New-Object System.IO.StreamReader($file, (New-Object System.Text.UTF8Encoding $false), $true)
        try {
            $n = 0
            while ($n -lt 4096 -and $null -ne ($line = $r.ReadLine())) {
                $n++
                if ($line.StartsWith("write`t")) { break }   # (the switch lines come first)
                if ($line.StartsWith('# exefs_switch.txt') -or $line.StartsWith("switch`t")) { $rows += ($line -replace "`t", ' ') }
                if ($rows.Count -gt $script:ProblemExefsSwitchMax) { break }
            }
        } finally { $r.Dispose() }
    } catch { return "The game folder's exefs_switch.txt: not read`r`n" }
    $switches = @($rows | Where-Object { $_.StartsWith('switch ') }).Count
    $out = "The game folder's exefs_switch.txt at this send (its header and switch lines; a rebuild since the crash may have changed it): $switches switch(es)`r`n"
    foreach ($l in $rows) {
        $m = Protect-ProblemNames (Protect-LogText $l $Mask $UserName $PcName) $Names
        if (Test-ProblemHasAddress $m) { $m = '(a line with an address was left out)' } elseif ($m.Length -gt 300) { $m = $m.Substring(0, 300) }
        $out += $m + "`r`n"
    }
    $out
}

# The zip to send for one report: its problem-report.txt (from the report zip problem-report.ps1 just made, or a short
# one when only a crash is new) and the new crash records as crash-record-<n>.txt. $null when there is nothing new.
function New-ProblemSendZip([string]$ReportZip, [System.IO.FileInfo[]]$Crashes, [string]$OutZip, [string]$Version = '',
                            [string]$UserName = $env:USERNAME, [string]$PcName = $env:COMPUTERNAME,
                            [System.Collections.Generic.HashSet[string]]$Names = $null, [int]$OldCrashes = 0, [hashtable]$Stuck = $null, [string[]]$Logs = @(), [string[]]$CrashTails = @(), [string[]]$RunLogs = $null) {
    if ($null -eq $RunLogs) { $RunLogs = $Logs }   # (the logs a crashed run is looked for in: Get-ProblemLogs -All)
    if (-not $ReportZip -and @($Crashes).Count -eq 0) { return $null }
    $stage = Join-Path ([System.IO.Path]::GetTempPath()) ("coop-send-" + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $stage -Force | Out-Null
    try {
        $mask = New-MaskState
        $report = Join-Path $stage 'problem-report.txt'
        if ($ReportZip) {
            Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
            $z = [System.IO.Compression.ZipFile]::OpenRead($ReportZip)
            try { [System.IO.Compression.ZipFileExtensions]::ExtractToFile($z.GetEntry('problem-report.txt'), $report) }
            finally { $z.Dispose() }
            try {   # (tooling-problem-filter-28-0144: OOTRR's own output with its failed seed)
                if ([System.IO.File]::ReadAllText($report) -match $script:ProblemOotrrSeed) {
                    $build = Get-ProblemOotrrFile $Logs
                    if ($build) { [System.IO.File]::AppendAllText($report, (Get-ProblemOotrrText $build $mask $UserName $PcName $Names), (New-Object System.Text.UTF8Encoding $false)) }
                }
            } catch { }
        } else {
            $lines = @("Squadala! problem report: 0 new problem(s) from 0 session(s), $(@($Crashes).Count) crash record(s)",
                "Kit: $(Protect-LogText $Version $mask $UserName $PcName)",
                'Addresses, names, codes and passwords are masked (as collect-logs masks them). Sent by the kit.', '')
            if ($OldCrashes -gt 0) { $lines += "$OldCrashes older crash record(s) of earlier game versions were not sent." }
            if (@($CrashTails).Count) { $lines += ''; $lines += $CrashTails }   # (a crash seen before: no report, the run's lines still go)
            [System.IO.File]::WriteAllText($report, ($lines -join "`r`n") + "`r`n", (New-Object System.Text.UTF8Encoding $false))
        }
        try {
            $boot = @(Get-ProblemBootContext $Crashes $RunLogs $mask $UserName $PcName $Names)
            $bt = ($boot -join "`r`n") + "`r`n"   # (only while problem-report.txt stays under the gate's entry cap, 120 KB)
            if ($boot.Count -and ((Get-Item -LiteralPath $report).Length + [System.Text.Encoding]::UTF8.GetByteCount($bt)) -gt 100KB) {
                $boot = @(Get-ProblemBootContext $Crashes $RunLogs $mask $UserName $PcName $Names -NoTail)   # (the run's last lines go first)
                $bt = ($boot -join "`r`n") + "`r`n"
            }
            if ($boot.Count -and ((Get-Item -LiteralPath $report).Length + [System.Text.Encoding]::UTF8.GetByteCount($bt)) -le 100KB) {
                [System.IO.File]::AppendAllText($report, $bt, (New-Object System.Text.UTF8Encoding $false))
            }
        } catch { }
        $n = 0
        $cards = $null
        foreach ($c in @($Crashes)) {
            $n++
            $text = "$($c.Name -replace '-\d+-\d+(?=\.txt$)', '')`r`n" + (Get-ProblemCrashText $c.FullName $mask $UserName $PcName $Names)
            if ($c.Name -like 'stuck-*') {   # (fix-stuck-load-0141: which files that load waited for, masked as the rest)
                if (-not $Stuck) { $Stuck = @{ Fs = @(); Coop = @(); Note = '' } }
                $text += "Longshot's 'fs: ... not found' lines of that load: $(if ($Stuck.Note) { $Stuck.Note } else { @($Stuck.Fs).Count })`r`n"
                foreach ($l in @($Stuck.Fs)) {
                    $m = Protect-ProblemNames (Protect-LogText $l $mask $UserName $PcName) $Names
                    if (Test-ProblemHasAddress $m) { $m = '(a line with an address was left out)' }
                    $text += $m + "`r`n"
                }
                # (tooling-stuck-load-record-0143: what the module did before it, as a crash's lines go)
                $text += "The log's last $(@($Stuck.Coop).Count) 'coop:' line(s) before the stuck line:`r`n"
                foreach ($l in @($Stuck.Coop)) {
                    $m = Protect-ProblemNames (Protect-LogText $l $mask $UserName $PcName) $Names
                    if (Test-ProblemHasAddress $m) { $m = '(a line with an address was left out)' } elseif ($m.Length -gt (Get-ProblemLineCut $m)) { $m = $m.Substring(0, (Get-ProblemLineCut $m)) }
                    $text += $m + "`r`n"
                }
            }
            $dl = Get-ProblemDevLostLines $c.FullName $RunLogs   # (tooling-devlost-context-0141)
            if ($dl.DevLost) {
                if (-not @($dl.Tail).Count) { $text += "The crashed run's log was not found (looked in $(@($RunLogs).Count) log file(s)): no log lines.`r`n" }
                if ($null -eq $cards) { $cards = @(Get-ProblemCards) }   # (asked once a zip: a slow answer is waited for once)
                foreach ($grp in @(@("This PC's graphics cards: $($cards.Count)", $cards), @("The log's last $(@($dl.Tail).Count) line(s) up to the 'device lost' line:", $dl.Tail), @("The log's GPU / driver lines: $(@($dl.Gpu).Count)", $dl.Gpu),
                                   @("Windows display events (4101, nvlddmkm) in the $($script:DevLostEventMinutes) minutes before it: $(@($dl.Events).Count)", $dl.Events))) {
                    if (-not @($dl.Tail).Count -and $grp[0] -like "The log's *") { continue }
                    $text += $grp[0] + "`r`n"
                    foreach ($l in @($grp[1])) {
                        $m = Protect-ProblemNames (Protect-LogText $l $mask $UserName $PcName) $Names
                        if (Test-ProblemHasAddress $m) { $m = '(a line with an address was left out)' }
                        $text += $m + "`r`n"
                    }
                }
            }
            if ($c.Name -notlike 'stuck-*') { $text += Get-ProblemExefsSwitchText $c.FullName $mask $UserName $PcName $Names }   # (fix-crash-record-fatal-text-0144)
            [System.IO.File]::WriteAllText((Join-Path $stage "crash-record-$n.txt"), $text, (New-Object System.Text.UTF8Encoding $false))
        }
        $dir = Split-Path -Parent $OutZip
        if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
        Write-LogZip $stage $OutZip
        $OutZip
    } finally {
        Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
    }
}

# tooling-boot-crash-mods-context-0144 (rows 1589 1590, rca-crash-gfx-scene-null-0144): a crash at boot is most often a
# mod file that failed its load, and its upload held only the record. A boot crash (crash-*.txt whose uptime_s is under
# $BootCrashSeconds, or a sead::MainThread hos_fatal with a guest frame in the boot's model scene, 0x831dd000-0x831dd4ff)
# adds to problem-report.txt the Mods tab's list (on / off, which serve GameGraphics or the Player models) and the
# crashed run's 'Size tables:' lines. (as problem_report.py)
$script:BootCrashSeconds = 60
$script:BootModsMax = 60
$script:BootSizeMax = 30
# fix-boot-abort-rsdb-0152: the crashed run's host lines that tell a failed load and its last lines too (as problem_report.py)
$script:BootHostMax = 40
$script:BootTailLines = 60
$script:BootHostPattern = 'mods: .*(resource size|ResourceSizeTable|RSDB/|cannot|not a |failed|held to it)|fs: (?!mounted |the saves are kept)|coop: merge: (?!Size tables:)'
function Test-ProblemBootCrash([string]$Record) {
    if ((Split-Path -Leaf $Record) -notlike 'crash-*') { return $false }
    try { $l = @(Get-Content -LiteralPath $Record -TotalCount 200 -ErrorAction Stop) } catch { return $false }
    foreach ($x in $l) { if ($x -match '^\s*uptime_s:\s*(\d{1,9})\s*$') { if ([int]$Matches[1] -lt $script:BootCrashSeconds) { return $true }; break } }
    [bool](($l -match '^\s*reason:\s*hos_fatal\s*$') -and ($l -match '^\s*thread:\s*sead::MainThread\s*$') -and
        ($l -match '^\s*guest_backtrace:\s*0x831dd[0-4][0-9a-f]{2}\s*$'))
}
# A record's game folder: three folders up, one more when that is diagnostics.
function Get-ProblemRecordGameDir([string]$Record) {
    $dir = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $Record))
    if ((Split-Path -Leaf $dir) -eq 'diagnostics') { $dir = Split-Path -Parent $dir }
    $dir
}
# The mods folders of a record's game: its mods\, and the mods\ of each Longshot 4 profile that plays it.
function Get-ProblemModsDirs([string]$Record) {
    $game = Get-ProblemRecordGameDir $Record
    $dirs = @(Join-Path $game 'mods')
    try {
        $v4 = Get-KitV4Install
        if ($v4) { $dirs += @(Get-KitV4Layouts $v4 | Where-Object { $_.GameDir -and $_.GameDir.TrimEnd('\') -eq $game.TrimEnd('\') } | ForEach-Object { Join-Path $_.Profile 'mods' }) }
    } catch { }
    @($dirs | Where-Object { Test-Path -LiteralPath $_ -PathType Container } | Select-Object -Unique)
}
# @{ Name (under mods, '/'); Off; Serves } for each mod folder of one mods folder (contents\<title id>\ too).
function Get-ProblemModRows([string]$ModsDir) {
    $names = @()
    foreach ($d in @(Get-ChildItem -LiteralPath $ModsDir -Directory -ErrorAction SilentlyContinue | Sort-Object Name)) {
        if ($d.Name -ieq 'contents') {
            foreach ($t in @(Get-ChildItem -LiteralPath $d.FullName -Directory -ErrorAction SilentlyContinue)) {
                $names += @(Get-ChildItem -LiteralPath $t.FullName -Directory -ErrorAction SilentlyContinue | ForEach-Object { "contents/$($t.Name)/$($_.Name)" })
            }
        } elseif ($d.Name -notlike '_*') { $names += $d.Name }
    }
    foreach ($n in $names) {
        $romfs = Join-Path (Join-Path $ModsDir $n) 'romfs'
        $serves = @()
        $gg = Join-Path $romfs 'System\GameGraphics'
        if ((Test-Path -LiteralPath $gg) -and @(Get-ChildItem -LiteralPath $gg -File -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1).Count) { $serves += 'System/GameGraphics' }
        if (@(Get-ChildItem -LiteralPath (Join-Path $romfs 'Model') -Filter 'Player_*' -ErrorAction SilentlyContinue | Select-Object -First 1).Count) { $serves += 'Model/Player_*' }
        $off = $false
        try { $off = [bool](Test-KitModListOff $ModsDir $n) } catch { }
        @{ Name = $n; Off = $off; Serves = $serves }
    }
}
function Get-ProblemBootContext([System.IO.FileInfo[]]$Crashes, [string[]]$Logs, [hashtable]$Mask, [string]$UserName,
                                [string]$PcName, [System.Collections.Generic.HashSet[string]]$Names, [switch]$NoTail) {
    $boot = @($Crashes | Where-Object { Test-ProblemBootCrash $_.FullName })
    if (-not $boot.Count) { return @() }
    $rec = $boot[-1].FullName
    $rows = @()
    foreach ($dir in @(Get-ProblemModsDirs $rec)) {
        $of = Split-Path -Leaf (Split-Path -Parent $dir)
        foreach ($m in @(Get-ProblemModRows $dir)) {
            $row = "  [$of] $($m.Name): $(if ($m.Off) { 'off' } else { 'on' })"
            if ($m.Serves.Count) { $row += ", serves $($m.Serves -join ' and ')" }
            $rows += $row
        }
    }
    $out = @('', "Mods at the start (boot crash; the mods folders as they are at this send, not counted): $($rows.Count)")
    $out += @($rows | Select-Object -First $script:BootModsMax)
    # the crashed run's log: the record's run_id, else the log it names
    $runId = ''; $logName = ''
    try {
        foreach ($l in @(Get-Content -LiteralPath $rec -TotalCount 200 -ErrorAction Stop)) {
            if ($l -match '^\s*run_id:\s*([0-9a-f]{16,})') { $runId = $Matches[1] }
            elseif ($l -match '^\s*log:\s*(.+?)\s*$') { $logName = ($Matches[1] -split '[\\/]')[-1] }
        }
    } catch { }
    $run = Get-ProblemCrashedRun $runId $logName $Logs
    if (-not $run) { $out += "Size tables lines: the crashed run's log was not found" }
    else {
        $all = @($run.Lines | ForEach-Object { "$_".Trim() } | Where-Object { $_ })
        $size = @($all | Where-Object { $_.Contains('Size tables:') })
        $host_ = @($all | Where-Object { -not $_.Contains('Size tables:') -and $_ -cmatch $script:BootHostPattern })
        $out += "Size tables lines of the crashed run: $($size.Count)"
        $out += @($size | Select-Object -Last $script:BootSizeMax | ForEach-Object { "  $_" })
        $out += "Host lines of the crashed run (size table, RSDB, unread files, fs, start merge): $($host_.Count)"
        $out += @($host_ | Select-Object -Last $script:BootHostMax | ForEach-Object { "  $_" })
        if (-not $NoTail) {
            $last = @($all | Select-Object -Last $script:BootTailLines)
            $out += "The crashed run's last $($last.Count) lines:"
            $out += @($last | ForEach-Object { "  $_" })
        }
    }
    @($out | ForEach-Object {
        $m = Protect-ProblemNames (Protect-LogText "$_" $Mask $UserName $PcName) $Names
        if (Test-ProblemHasAddress $m) { '(a line with an address was left out)' }
        elseif ($m.Length -gt 300) { $m.Substring(0, 300) + '...' } else { $m }
    })
}

# A player report's picture (hookshot/src/coop_report_picture.h writes it): '' when it is a PNG of the one form the module
# makes, else why not. The signature, one IHDR (8-bit RGB, not interlaced, at most 640x360), IDAT, IEND last and nothing
# else: no text or metadata chunk, nothing behind the end. (as problem_report.py picture_problem, tools/discord-bot)
function Test-ProblemPicture([byte[]]$Bytes) {
    if ($null -eq $Bytes -or $Bytes.Length -lt 57 -or $Bytes.Length -gt $script:PlayerPictureBytes) { return 'size' }
    if ([BitConverter]::ToString($Bytes, 0, 8) -ne '89-50-4E-47-0D-0A-1A-0A') { return 'not a PNG' }
    $u32 = { param($at) ([long]$Bytes[$at] * 16777216) + ([long]$Bytes[$at + 1] * 65536) + ([long]$Bytes[$at + 2] * 256) + [long]$Bytes[$at + 3] }
    $at = 8; $n = 0; $data = 0; $end = $false
    while ($at -lt $Bytes.Length) {
        if ($end -or $at + 12 -gt $Bytes.Length) { return 'chunks' }
        $len = & $u32 $at
        if ($at + 12 + $len -gt $Bytes.Length) { return 'chunks' }
        $kind = [System.Text.Encoding]::ASCII.GetString($Bytes, $at + 4, 4)
        if (($kind -ceq 'IHDR') -ne ($n -eq 0)) { return 'chunks' }
        if ($kind -ceq 'IHDR') {
            if ($len -ne 13) { return 'chunks' }
            $w = & $u32 ($at + 8); $h = & $u32 ($at + 12)
            if ($w -lt 1 -or $w -gt 640 -or $h -lt 1 -or $h -gt 360) { return 'picture size' }
            if ([BitConverter]::ToString($Bytes, $at + 16, 5) -ne '08-02-00-00-00') { return 'picture form' }
        } elseif ($kind -ceq 'IDAT') { $data++ }
        elseif ($kind -ceq 'IEND') { if ($len -ne 0 -or $data -eq 0) { return 'chunks' }; $end = $true }
        else { return 'chunks' }
        $at += 12 + [int]$len; $n++
    }
    if (-not $end) { return 'chunks' }
    ''
}

# Whether an open report zip is a player report: problem-report.txt's first line.
function Test-ProblemPlayerZip($Zip) {
    $e = $Zip.GetEntry('problem-report.txt')
    if (-not $e) { return $false }
    $r = New-Object System.IO.StreamReader($e.Open(), (New-Object System.Text.UTF8Encoding $false))
    try { return ("$($r.ReadLine())" -cmatch ('^' + [regex]::Escape($script:PlayerHeader) + '[0-9a-f]{32}$')) } catch { return $false } finally { $r.Dispose() }
}

# The gate before an upload: '' when the zip may go, else why not. Only the kit's own names, small, UTF-8 text, and every
# line as the masking leaves it: masking it again changes nothing, no address or host is left (Test-ProblemHasAddress),
# and neither this PC's user name nor its PC name is in it (Protect-LogText's own rules for them).
function Test-ProblemSendZip([string]$Zip, [string]$UserName = $env:USERNAME, [string]$PcName = $env:COMPUTERNAME) {
    Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
    $info = Get-Item -LiteralPath $Zip -ErrorAction SilentlyContinue
    if (-not $info -or $info.Length -le 0 -or $info.Length -gt $script:PlayerZipBytes) { return 'size' }
    try { $z = [System.IO.Compression.ZipFile]::OpenRead($Zip) } catch { return 'not a zip' }
    try {
        if ($z.Entries.Count -lt 1 -or $z.Entries.Count -gt 4) { return 'files' }
        if (-not $z.GetEntry('problem-report.txt')) { return 'no problem-report.txt' }
        $player = Test-ProblemPlayerZip $z   # (its picture may go too, and nothing else but the text)
        if (-not $player -and $info.Length -gt 200KB) { return 'size' }
        if ($player -and ($z.Entries.Count -gt 2 -or @($z.Entries | Where-Object { $_.FullName -cnotin 'problem-report.txt', 'picture.png' }).Count)) { return 'files' }
        foreach ($e in $z.Entries) {
            if ($player -and $e.FullName -ceq 'picture.png') {
                if ($e.Length -gt $script:PlayerPictureBytes) { return 'size of picture.png' }
                $ms = New-Object System.IO.MemoryStream
                $es = $e.Open()
                try { $es.CopyTo($ms) } catch { return 'picture.png: damaged' } finally { $es.Dispose() }
                $why = Test-ProblemPicture $ms.ToArray()
                if ($why) { return "picture.png: $why" }
                continue
            }
            if ($e.FullName -notmatch $script:SendNames) { return "file name $($e.FullName)" }
            if ($e.Length -gt 120KB) { return "size of $($e.FullName)" }
            $r = New-Object System.IO.StreamReader($e.Open(), (New-Object System.Text.UTF8Encoding($false, $true)))
            try { $text = $r.ReadToEnd() } catch { return "not UTF-8: $($e.FullName)" } finally { $r.Dispose() }
            foreach ($line in ($text -split "`r?`n")) {
                if (-not $line) { continue }
                if ((Protect-LogText $line (New-MaskState) $UserName $PcName) -cne $line) { return "unmasked text in $($e.FullName)" }
                if (Test-ProblemHasAddress $line) { return "an address in $($e.FullName)" }
            }
        }
    } finally { $z.Dispose() }
    ''
}

# The crash records a sent zip held ($Zip.crashes), added to coop-sent.txt beside their pending folder: the game's title then
# does not ask the player to send that crash with /bugreport (hookshot/src/coop_problem_ask.h: we have it already).
# A record of a lost GPU device leaves its mark in install.json (kit-paths.ps1 Set-KitV4DevLostSeen; row 2147): the next starts run
# with the renderer's fault map though the record itself may be gone by then. Read from the zip, which holds what was sent.
function Test-ProblemSentDevLost([string]$Zip) {
    try {
        Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
        $z = [System.IO.Compression.ZipFile]::OpenRead($Zip)
    } catch { return $false }
    try {
        foreach ($e in @($z.Entries | Where-Object { $_.FullName -match '^crash-record-\d\.txt$' })) {
            $r = New-Object System.IO.StreamReader($e.Open(), [System.Text.Encoding]::UTF8)
            try { $lines = @($r.ReadToEnd() -split "`r?`n" | Select-Object -First 200) } finally { $r.Dispose() }
            if (Test-KitDevLostRecordText $lines[0] $lines) { return $true }   # (its first line: the record's own file name)
        }
    } catch { } finally { $z.Dispose() }
    $false
}
function Add-ProblemSentCrashes([string]$Zip) {
    try { if (Test-ProblemSentDevLost $Zip) { [void](Set-KitV4DevLostSeen (Get-KitV4Home)) } } catch { }
    $list = "$Zip.crashes"
    if (-not (Test-Path -LiteralPath $list)) { return }
    foreach ($p in @(Get-Content -LiteralPath $list -ErrorAction SilentlyContinue | Where-Object { $_ })) {
        try {
            $file = Join-Path (Split-Path -Parent (Split-Path -Parent $p)) 'coop-sent.txt'
            $have = @(Get-Content -LiteralPath $file -ErrorAction SilentlyContinue)
            $name = Split-Path -Leaf $p
            if ($have -notcontains $name) {
                $keep = @($have | Where-Object { $_ } | Select-Object -Last 199) + $name
                [System.IO.File]::WriteAllText($file, (($keep -join "`n") + "`n"), (New-Object System.Text.UTF8Encoding $false))
            }
        } catch { }
    }
}

# One upload over HTTPS: 'sent', 'duplicate' (the bot had it), 'retry' (no network, the bot busy or away: tried again
# later) or 'refused' (the bot will never take it). TLS 1.2 or newer; $TimeoutMs for all of it.
function Send-ProblemZip([string]$Zip, [string]$Url, [string]$Install, [string]$Id, [int]$TimeoutMs = $script:SendTimeoutMs) {
    try { [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12 } catch { }
    try { [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]'Tls13' } catch { }
    $bytes = [System.IO.File]::ReadAllBytes($Zip)
    $req = [System.Net.HttpWebRequest]::Create($Url)
    $req.Method = 'POST'
    $req.ContentType = 'application/zip'
    $req.ContentLength = $bytes.Length
    $req.Timeout = $TimeoutMs
    $req.ReadWriteTimeout = $TimeoutMs
    $req.AllowAutoRedirect = $false
    $req.ServicePoint.Expect100Continue = $false
    $req.UserAgent = 'Squadala-kit'
    $req.Headers.Add('X-Squadala-Install', $Install)
    $req.Headers.Add('X-Squadala-Report', $Id)
    $code = 0
    $body = ''
    try {
        $s = $req.GetRequestStream()
        try { $s.Write($bytes, 0, $bytes.Length) } finally { $s.Dispose() }
        $resp = $req.GetResponse()
        $code = [int]$resp.StatusCode
        $r = New-Object System.IO.StreamReader($resp.GetResponseStream())
        try { $body = $r.ReadToEnd() } finally { $r.Dispose(); $resp.Dispose() }
    } catch {
        # (PowerShell wraps the WebException of a .NET call: an HTTP error's answer is on the inner one)
        $ex = $_.Exception
        while ($ex -and -not ($ex -is [System.Net.WebException])) { $ex = $ex.InnerException }
        $resp = if ($ex) { $ex.Response } else { $null }
        if (-not $resp) { return @{ Result = 'retry'; Why = 'no answer' } }
        $code = [int]$resp.StatusCode
        $resp.Dispose()
    }
    if ($code -eq 200) {
        $n = ''
        try { $n = "$(($body | ConvertFrom-Json).report)" } catch { }
        $said = if ($n -match '^\d+$') { "report #$n" } else { '' }
        if ($body -match '"duplicate"\s*:\s*true') { return @{ Result = 'duplicate'; Why = $said } }
        return @{ Result = 'sent'; Why = $said }
    }
    if ($code -in 400, 404, 405, 411, 413, 415, 422) { return @{ Result = 'refused'; Why = "answer $code" } }
    @{ Result = 'retry'; Why = "answer $code" }
}

function Write-ProblemSendResult([string]$Kit, [string]$Text) {
    $dir = Get-ProblemSendDir $Kit
    if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
    $line = "$(Get-Date -Format 'yyyy-MM-dd HH:mm') $Text"
    [System.IO.File]::WriteAllText((Join-Path $dir 'result.txt'), "$line`r`n", (New-Object System.Text.UTF8Encoding $false))
}

# Sends the queue, oldest first, once each: a zip the gate stops or the bot refuses is moved to held\ (never sent); one
# that could not go stays for the next try (each start and each game's end), until $SendMaxTries or $SendMaxDays. With a
# 'retry' the rest waits too (no network now). Returns the results (tests).
# A player report (player-report.ps1) has a <zip>.player file beside it naming its request's folder: those go only with
# -PlayerOnly, which sends them whatever the automatic reports' answer is (the player pressed Send) and nothing else;
# each one's result is written into that folder for the game's page (Write-PlayerReportResult).
function Send-ProblemQueue([string]$Kit, [string]$Url = (Get-ProblemSendUrl $Kit), [scriptblock]$Send = $null, [int]$LockSeconds = 5, [switch]$PlayerOnly) {
    $dir = Get-ProblemSendDir $Kit
    $sf = Get-ProblemSendStateFile $Kit
    $results = @()
    $lock = Enter-ProblemSendLock $LockSeconds 'queue'
    if (-not $lock) { return $results }
    try {
        $state = Read-ProblemSendState $sf
        if (($state.send -ne 'on' -and -not $PlayerOnly) -or -not $state.install) { return $results }
        foreach ($zip in @(Get-ChildItem -LiteralPath $dir -Filter '*.zip' -File -ErrorAction SilentlyContinue | Sort-Object Name)) {
            $id = [System.IO.Path]::GetFileNameWithoutExtension($zip.Name) -replace '^.*-', ''
            if ($id -notmatch '^[0-9a-f]{32}$') { continue }
            $playerFile = "$($zip.FullName).player"
            $player = Test-Path -LiteralPath $playerFile -PathType Leaf
            if ($player -ne [bool]$PlayerOnly) { continue }
            $move = ''
            $why = Test-ProblemSendZip $zip.FullName
            if ($why) { $r = @{ Result = 'held'; Why = "stopped before sending ($why)" }; $move = 'held' }
            elseif (-not $Url) { $r = @{ Result = 'retry'; Why = 'no address to send to in this kit yet' } }
            else {
                $r = if ($Send) { & $Send $zip.FullName $Url $state.install $id } else { Send-ProblemZip $zip.FullName $Url $state.install $id $(if ($player) { $script:PlayerTimeoutMs } else { $script:SendTimeoutMs }) }
                if ($r.Result -in 'sent', 'duplicate') { $move = 'sent' } elseif ($r.Result -eq 'refused') { $move = 'held' }
                # (too many reports from this player: said on the page, which asks to try again later; the next one still goes)
                elseif ($player -and $r.Why -eq 'answer 429') { $r = @{ Result = 'limit'; Why = 'the bot takes no more reports from this PC for now' }; $move = 'held' }
            }
            $triesFile = "$($zip.FullName).tries"
            if (-not $move) {
                $t = 1
                try { $t += [int]"$(Get-Content -LiteralPath $triesFile -TotalCount 1 -ErrorAction Stop)".Trim() } catch { }
                try { [System.IO.File]::WriteAllText($triesFile, "$t") } catch { }
                if ($t -ge $script:SendMaxTries -or $zip.CreationTime -lt (Get-Date).AddDays(-$script:SendMaxDays)) {
                    $r = @{ Result = 'gave up'; Why = "not sent after $t tries" }; $move = 'held'
                }
            }
            if ($move -eq 'sent' -and -not $player) { Add-ProblemSentCrashes $zip.FullName }
            if ($player) {
                $line = switch ($r.Result) {
                    { $_ -in 'sent', 'duplicate' } { ("sent $($r.Why -replace '^report #', '')").Trim() }
                    'retry' { 'kept offline' }
                    'limit' { 'limit' }
                    'refused' { 'held bot too old' }
                    default { "held $($r.Why)" }
                }
                Write-PlayerReportResult "$(Get-Content -LiteralPath $playerFile -TotalCount 1 -Encoding UTF8 -ErrorAction SilentlyContinue)" $line
                if ($move) { Remove-Item -LiteralPath $playerFile -Force -ErrorAction SilentlyContinue }
            }
            if ($move) {
                Remove-Item -LiteralPath "$($zip.FullName).crashes" -Force -ErrorAction SilentlyContinue
                $to = Join-Path $dir $move
                if (-not (Test-Path -LiteralPath $to)) { New-Item -ItemType Directory -Path $to -Force | Out-Null }
                Move-Item -LiteralPath $zip.FullName -Destination (Join-Path $to $zip.Name) -Force
                Remove-Item -LiteralPath $triesFile -Force -ErrorAction SilentlyContinue
                Get-ChildItem -LiteralPath $to -Filter '*.zip' -File -ErrorAction SilentlyContinue | Sort-Object Name -Descending |
                    Select-Object -Skip $script:SendKept | Remove-Item -Force -ErrorAction SilentlyContinue
            }
            $text = switch ($r.Result) {
                'sent' { "Problem report sent to the Squadala! team$(if ($r.Why) { " ($($r.Why))" }): $($zip.Name)" }
                'duplicate' { "Problem report sent to the Squadala! team (it had it already): $($zip.Name)" }
                'retry' { "Problem report not sent yet ($($r.Why)); tried again after your next game or start: $($zip.Name)" }
                'refused' { "Problem report not taken by the bot ($($r.Why)); kept in logs\problem-send\held: $($zip.Name)$(if ($player) { '. Please send the zip of collect-logs.cmd with /bugreport on Discord' })" }
                default { "Problem report not sent, $($r.Why); kept in logs\problem-send\held: $($zip.Name)" }
            }
            Write-ProblemSendResult $Kit $text
            $results += @{ Zip = $zip.Name; Result = $r.Result }
            if ($r.Result -eq 'retry') { break }
        }
    } finally { Exit-ProblemSendLock $lock }
    $results
}

# A kit sends by itself only when its VERSION.txt line holds a release tag (v0.14.1, v0.14.1-rc2): a dev/test build
# ('lane-0141', no version) writes its local report and sends nothing (problem-report.cmd -Now by hand still can).
function Test-ProblemReleaseVersion([string]$Version) { return [bool]($Version -match '(?<![\w.])v\d+\.\d+\.\d+(?!\.\d)') }

# The report of the sessions since the last one (problem-report.ps1's New-ProblemReport, which also writes its
# coop-report-<date>.zip as before) and the new crash records, queued as logs\problem-send\<date>-<id>.zip. Returns the
# queued zip or $null (a quiet session: nothing). $Logs, $GameDirs: tests.
function Add-ProblemSendReport([string]$Kit, [string]$Version = '', [string[]]$Logs = $null, [string[]]$GameDirs = $null,
                               [string]$UserName = $env:USERNAME, [string]$PcName = $env:COMPUTERNAME, [int]$Wait = 60) {
    $lock = Enter-ProblemSendLock $Wait
    if (-not $lock) { return $null }
    try {
        $runLogs = $Logs   # (fix-devlost-no-log-context-0152: a crashed run is looked for in every log there is)
        if ($null -eq $Logs) { $Logs = @(Get-ProblemLogs $Kit); $runLogs = @(Get-ProblemLogs $Kit -All) }
        if ($null -eq $GameDirs) { $GameDirs = @(Get-ProblemGameDirs $Kit) }
        $rf = Get-ProblemStateFile $Kit
        $rs = Read-ProblemState $rf
        $sf = Get-ProblemSendStateFile $Kit
        $ss = Read-ProblemSendState $sf
        $names = New-Object 'System.Collections.Generic.HashSet[string]'
        $installed = Get-ProblemInstalled $Kit
        $tails = New-Object 'System.Collections.Generic.List[string]'
        $old = New-Object System.Collections.ArrayList
        $crashes = @(Get-ProblemCrashRecords $GameDirs $ss.crashes $Version $installed $old)
        $report = New-ProblemReport $Logs $rs (Join-Path $Kit 'logs') $Version $UserName $PcName $names $installed $tails -HasCrash:($crashes.Count -gt 0) -PackTailFile (Join-Path $Kit 'logs\pack-make-failed.txt')
        # (a crash record is masked with every player's name in the logs, also those of sessions read before)
        if ($crashes) { Get-ProblemLogNames @(@($Logs) + @($runLogs) | Select-Object -Unique) $names }
        $out = Join-Path (Get-ProblemSendDir $Kit) ((Get-Date -Format 'yyyyMMdd-HHmmss') + '-' + (New-ProblemSendId) + '.zip')
        $stuck = if (@($crashes | Where-Object { $_.Name -like 'stuck-*' }).Count) { Get-ProblemStuckLines $Logs } else { $null }
        $zip = New-ProblemSendZip $(if ($report) { $report.Zip } else { '' }) $crashes $out $Version $UserName $PcName $names $old.Count $stuck $Logs $tails.ToArray() $runLogs
        Write-ProblemState $rf $rs
        # (an older record is known from now on: counted in one zip's header at most, never read again)
        if ($old.Count) { $ss.crashes = @($ss.crashes) + @($old | ForEach-Object { $_.Name }); Write-ProblemSendState $sf $ss }
        if ($crashes) {
            $ss.crashes = @($ss.crashes) + @($crashes | ForEach-Object { $_.Name }); Write-ProblemSendState $sf $ss
            # (which crash records this zip holds: once the bot took it, Add-ProblemSentCrashes tells the game)
            if ($zip) { [System.IO.File]::WriteAllLines("$zip.crashes", [string[]]@($crashes | ForEach-Object { $_.FullName })) }
        }
        $zip
    } finally { Exit-ProblemSendLock $lock }
}

# ---- The player's note (owner 2026-12-10: "an option for players to type a description of what happened";
# design-auto-report-description-0141, Windows phase). After a report this -AfterGame queued, a small kit window asks
# "What happened? (optional)". The line goes as a SECOND upload in the same queue: a zip with only problem-report.txt,
# header "Squadala! problem report: player note for report <id32>", the Kit: line, the masking line, then "Note: " lines.
# Its own report id; its name sorts after the report's, so the queue (oldest first, a retry stops the rest) sends the
# report first. The report is queued and its upload started BEFORE the window opens: the note never delays it.

# Due: a report holding a crash or stuck-load record (crash-record-N.txt) always; one with problem lines only once a day
# (note_day, set here); never with the note or sending off. Read from the zip's own entries, before -SendPending starts
# (the queue moves the zip to sent\ once uploaded). $State is changed (note_day); the caller writes it.
function Test-ProblemNoteDue([string]$Zip, [hashtable]$State, [string]$Today = (Get-Date -Format 'yyyy-MM-dd')) {
    if (-not $Zip -or -not (Test-Path -LiteralPath $Zip -PathType Leaf)) { return $false }
    if ($State.send -ne 'on' -or $State.note -eq 'off') { return $false }
    Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
    $crash = $false
    $z = [System.IO.Compression.ZipFile]::OpenRead($Zip)
    try { $crash = @($z.Entries | Where-Object { $_.FullName -match '^crash-record-\d+\.txt$' }).Count -gt 0 } finally { $z.Dispose() }
    if ($crash) { return $true }
    if ($State.note_day -eq $Today) { return $false }
    $State.note_day = $Today
    $true
}

# The note turned on or off (problem-report.cmd note on|off, or the window's "Don't ask again").
function Set-ProblemNoteChoice([string]$Kit, [bool]$On) {
    $sf = Get-ProblemSendStateFile $Kit
    $lock = Enter-ProblemSendLock 30
    try {
        $s = Read-ProblemSendState $sf
        $s.note = if ($On) { 'on' } else { 'off' }
        Write-ProblemSendState $sf $s
        $s
    } finally { Exit-ProblemSendLock $lock }
}

# The typed text as "Note: " lines: control characters out, line breaks and tabs a space, trimmed, $NoteMaxChars at
# most; then each sentence masked as a log line is (Protect-LogText, one mask state over the note, then the players'
# names of the logs), then each word holding an address (Hide-ProblemAddresses); a sentence still holding one after that is
# left out. Lines of at most $NoteLine
# characters, cut at spaces. @() when nothing is left.
function Protect-ProblemNoteText([string]$Text, [System.Collections.Generic.HashSet[string]]$Names = $null,
                                 [string]$UserName = $env:USERNAME, [string]$PcName = $env:COMPUTERNAME) {
    if ($null -eq $Names) { $Names = New-Object 'System.Collections.Generic.HashSet[string]' }
    $t = "$Text" -replace '[\r\n\t]+', ' ' -replace '[\x00-\x1f\x7f]|\p{Cf}|\p{Co}', ''
    # (full-width letters, digits, . and @, as an East Asian keyboard types them, read as the plain ones)
    $t = [regex]::Replace($t, '[\uFF0E\uFF10-\uFF19\uFF20-\uFF3A\uFF41-\uFF5A]', { param($m) [string][char]([int]$m.Value[0] - 0xFEE0) })
    $t = ($t -replace ' {2,}', ' ').Trim()
    if ($t.Length -gt $script:NoteMaxChars) { $t = $t.Substring(0, $script:NoteMaxChars).TrimEnd() }
    if (-not $t) { return @() }
    $mask = New-MaskState
    $parts = foreach ($s in ($t -split '(?<=[.!?])\s+')) {
        if (-not $s) { continue }
        $m = Hide-ProblemAddresses (Protect-ProblemNames (Protect-LogText $s $mask $UserName $PcName) $Names)
        if (Test-ProblemHasAddress $m) { '(a part with an address was left out)' } else { $m }
    }
    $all = (@($parts) -join ' ').Trim()
    $width = $script:NoteLine - 'Note: '.Length
    $lines = New-Object System.Collections.Generic.List[string]
    $cur = ''
    foreach ($w in ($all -split ' ')) {
        if (-not $w) { continue }
        while ($w.Length -gt $width) {   # (one word longer than a line: cut it)
            if ($cur) { $lines.Add($cur); $cur = '' }
            $lines.Add($w.Substring(0, $width)); $w = $w.Substring($width)
        }
        if (-not $cur) { $cur = $w } elseif ($cur.Length + 1 + $w.Length -le $width) { $cur += ' ' + $w } else { $lines.Add($cur); $cur = $w }
    }
    if ($cur) { $lines.Add($cur) }
    @($lines | ForEach-Object { "Note: $_" })
}

# The note's zip, queued beside the report it names: logs\problem-send\<time>-<new id>.zip, its time never earlier than
# the report zip's + 1 s (Sort-Object Name keeps the report first). $null when the masked note is empty.
function New-ProblemNoteZip([string]$Kit, [string]$ReportZip, [string]$Text, [string]$Version = '',
                            [string]$UserName = $env:USERNAME, [string]$PcName = $env:COMPUTERNAME,
                            [System.Collections.Generic.HashSet[string]]$Names = $null, [datetime]$Now = (Get-Date)) {
    $leaf = Split-Path -Leaf $ReportZip
    if ($leaf -notmatch '^(\d{8}-\d{6})-([0-9a-f]{32})\.zip$') { return $null }
    $target = $Matches[2]
    $after = [datetime]::ParseExact($Matches[1], 'yyyyMMdd-HHmmss', [Globalization.CultureInfo]::InvariantCulture).AddSeconds(1)
    $note = @(Protect-ProblemNoteText $Text $Names $UserName $PcName)
    if ($note.Count -eq 0) { return $null }
    $when = if ($Now -lt $after) { $after } else { $Now }
    $out = Join-Path (Get-ProblemSendDir $Kit) ($when.ToString('yyyyMMdd-HHmmss', [Globalization.CultureInfo]::InvariantCulture) + '-' + (New-ProblemSendId) + '.zip')
    $lines = @("Squadala! problem report: player note for report $target",
        "Kit: $(Protect-LogText $Version (New-MaskState) $UserName $PcName)",
        'Addresses, names, codes and passwords are masked (as collect-logs masks them). Sent by the kit.', '') + $note
    $stage = Join-Path ([System.IO.Path]::GetTempPath()) ("coop-note-" + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $stage -Force | Out-Null
    try {
        [System.IO.File]::WriteAllText((Join-Path $stage 'problem-report.txt'), ($lines -join "`r`n") + "`r`n", (New-Object System.Text.UTF8Encoding $false))
        $dir = Split-Path -Parent $out
        if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
        Write-LogZip $stage $out
        $out
    } finally { Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue }
}

# The window (design 4.2/4.3): @{ Text; NoAsk } with Send (an empty box: Text ''), $null with Skip, Esc, closing it or
# the time running out (NoAsk still kept). "Don't ask again" turns the note off with either button. It closes itself
# after $IdleSeconds while the box is empty, $CapSeconds at most. $Ask: tests (no window).
function Read-ProblemNote([scriptblock]$Ask = $null, [int]$IdleSeconds = $script:NoteIdleSeconds, [int]$CapSeconds = $script:NoteCapSeconds) {
    if ($Ask) { return (& $Ask) }
    Add-Type -AssemblyName System.Windows.Forms, System.Drawing
    [System.Windows.Forms.Application]::EnableVisualStyles()
    $form = New-Object System.Windows.Forms.Form
    $form.Text = 'Squadala! problem report'
    $form.StartPosition = 'CenterScreen'
    $form.TopMost = $true
    $form.FormBorderStyle = 'FixedDialog'
    $form.MaximizeBox = $false; $form.MinimizeBox = $false
    $form.ClientSize = New-Object System.Drawing.Size(460, 236)
    $l1 = New-Object System.Windows.Forms.Label
    $l1.Text = 'A problem report from your last game was sent to the Squadala team. What happened? (optional)'
    $l1.SetBounds(12, 10, 436, 36)
    $l2 = New-Object System.Windows.Forms.Label
    $l2.Text = 'Please leave out names. Names, addresses and codes from the logs are masked. 500 characters at most.'
    $l2.SetBounds(12, 48, 436, 32)
    $box = New-Object System.Windows.Forms.TextBox
    $box.Multiline = $true; $box.AcceptsReturn = $false; $box.WordWrap = $true; $box.ScrollBars = 'Vertical'
    $box.MaxLength = $script:NoteMaxChars
    $box.SetBounds(12, 84, 436, 96)
    $no = New-Object System.Windows.Forms.CheckBox
    $no.Text = "Don't ask again"
    $no.SetBounds(12, 196, 200, 24)
    $send = New-Object System.Windows.Forms.Button
    $send.Text = 'Send'; $send.DialogResult = 'OK'; $send.SetBounds(276, 194, 80, 28)
    $skip = New-Object System.Windows.Forms.Button
    $skip.Text = 'Skip'; $skip.DialogResult = 'Cancel'; $skip.SetBounds(368, 194, 80, 28)
    $form.Controls.AddRange(@($l1, $l2, $box, $no, $send, $skip))
    $form.AcceptButton = $send; $form.CancelButton = $skip
    $start = Get-Date
    $timer = New-Object System.Windows.Forms.Timer
    $timer.Interval = 1000
    $timer.add_Tick({
        $s = ((Get-Date) - $start).TotalSeconds
        if ($s -ge $CapSeconds -or (-not $box.Text.Trim() -and $s -ge $IdleSeconds)) { $timer.Stop(); $form.DialogResult = 'Abort'; $form.Close() }
    }.GetNewClosure())
    $form.add_Shown({ $form.Activate(); $box.Focus() }.GetNewClosure())
    try {
        $timer.Start()
        $r = $form.ShowDialog()
        $noAsk = [bool]$no.Checked
        if ("$r" -eq 'OK') { return @{ Text = $box.Text; NoAsk = $noAsk } }
        if ($noAsk) { return @{ Skip = $true; NoAsk = $true } }
        $null
    } finally { $timer.Stop(); $timer.Dispose(); $form.Dispose() }
}

# A game of the kit running (a relaunch right after a crash): the window waits for it to close (no window over a game).
# $false when one still runs after $CapSeconds (then no window). $Running: tests.
function Wait-ProblemNoGame([scriptblock]$Running = $null, [int]$PollSeconds = $script:NoteWaitPoll, [int]$CapSeconds = $script:NoteWaitCap) {
    if (-not $Running) { $Running = { @(Get-Process -Name $script:NoteGames -ErrorAction SilentlyContinue).Count -gt 0 } }
    $end = (Get-Date).AddSeconds($CapSeconds)
    while (& $Running) {
        if ((Get-Date) -ge $end) { return $false }
        Start-Sleep -Seconds $PollSeconds
    }
    $true
}

# -AfterGame's note step, after Add-ProblemSendReport queued $Zip: $null when no note is due (the caller sends the queue
# as before). Due: the report's upload starts first ($StartSend: a hidden -SendPending window), then no game running,
# then the window; a note is queued and the queue sent here (waiting up to 60 s for the first window's queue lock; no
# lock: the note waits in the queue for the next game end or start). Any error: no note, nothing else changes.
# Returns @{ Due = $true; Note = <zip or $null> }. $StartSend, $Ask, $Running, $Send, $Logs: tests.
function Invoke-ProblemNote([string]$Kit, [string]$Zip, [string]$Version = '', [scriptblock]$StartSend = $null,
                            [scriptblock]$Ask = $null, [scriptblock]$Running = $null, [scriptblock]$Send = $null,
                            [string[]]$Logs = $null, [string]$UserName = $env:USERNAME, [string]$PcName = $env:COMPUTERNAME,
                            [string]$Url = $null) {
    $sf = Get-ProblemSendStateFile $Kit
    $due = $false
    $lock = Enter-ProblemSendLock 30
    try {
        $s = Read-ProblemSendState $sf
        $day = $s.note_day
        $due = Test-ProblemNoteDue $Zip $s
        if ($s.note_day -ne $day) { Write-ProblemSendState $sf $s }
    } finally { Exit-ProblemSendLock $lock }
    if (-not $due) { return $null }
    if ($StartSend) { & $StartSend } else { Start-ProblemSendHidden @('-SendPending') }
    $result = @{ Due = $true; Note = $null }
    if (-not (Wait-ProblemNoGame $Running)) { return $result }
    $answer = $null
    try { $answer = Read-ProblemNote $Ask } catch { return $result }
    if ($answer -and $answer.NoAsk) { try { [void](Set-ProblemNoteChoice $Kit $false) } catch { } }
    if (-not $answer -or $answer.Skip -or -not "$($answer.Text)".Trim()) { return $result }
    $names = New-Object 'System.Collections.Generic.HashSet[string]'
    try { if ($null -eq $Logs) { $Logs = @(Get-ProblemLogs $Kit) }; Get-ProblemLogNames $Logs $names } catch { }
    $result.Note = New-ProblemNoteZip $Kit $Zip $answer.Text $Version $UserName $PcName $names
    if ($result.Note) {
        if ($null -eq $Url) { $Url = Get-ProblemSendUrl $Kit }
        try { [void](Send-ProblemQueue $Kit $Url $Send 60) } catch { }
    }
    $result
}

# result.txt in a player report's request folder ($Folder; gone: nothing), one line the game's Report page reads: written
# whole or not at all. Here, not in player-report.ps1: Send-ProblemQueue writes it too.
function Write-PlayerReportResult([string]$Folder, [string]$Line) {
    if (-not $Folder -or -not (Test-Path -LiteralPath $Folder -PathType Container)) { return }
    $to = Join-Path $Folder 'result.txt'
    try {
        [System.IO.File]::WriteAllText("$to.new", ($Line -replace '[\r\n]+', ' ') + "`n", (New-Object System.Text.UTF8Encoding $false))
        Move-Item -LiteralPath "$to.new" -Destination $to -Force -ErrorAction Stop
    } catch { }
}

# A hidden PowerShell window running this script with $Arguments (it never holds the start or the game up).
function Start-ProblemSendHidden([string[]]$Arguments) {
    $ps = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe"
    $args2 = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-WindowStyle', 'Hidden', '-File', "`"$PSCommandPath`"") + $Arguments
    Start-Process -FilePath $ps -ArgumentList $args2 -WindowStyle Hidden | Out-Null
}

if ($MyInvocation.InvocationName -eq '.') { return }   # (dot-sourced: the functions only)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'log-mask.ps1')
. (Join-Path $PSScriptRoot 'kit-paths.ps1')
# Dot-sourcing a script binds ITS param() block in this scope: problem-report.ps1's own -Turn and -AtStart (defaults: none)
# replaced this script's, so -AtStart (start.ps1 5b, hookshot-build.ps1) and send/nosend/off did nothing at all from
# 0.11.9 on: no player was ever asked and nothing was ever sent (fix-auto-reports). This script's own are kept.
$ownTurn = $Turn; $ownAtStart = [bool]$AtStart; $ownValue = $Value
. (Join-Path $PSScriptRoot 'problem-report.ps1')
$Turn = $ownTurn; $AtStart = $ownAtStart; $Value = $ownValue
. (Join-Path $PSScriptRoot 'player-report.ps1')   # (its param block: -PlayerForm and -PlayerSend, neither a name used here)
$kit = if ($env:OOT_COOP_KIT) { $env:OOT_COOP_KIT } else { Split-Path -Parent $PSScriptRoot }
$version = ''
try { $version = (Get-Content -LiteralPath (Join-Path $kit 'VERSION.txt') -TotalCount 1 -ErrorAction Stop) } catch { }
$sendState = Read-ProblemSendState (Get-ProblemSendStateFile $kit)

if ($Turn) {
    if ($Turn -eq 'note') {
        if (-not $Value) { Write-Host 'scripts\problem-report.cmd note on (or off): ask "What happened?" after a sent crash report, or not.'; return }
        [void](Set-ProblemNoteChoice $kit ($Value -eq 'on'))
        if ($Value -eq 'on') { Write-Host 'After a crash or a stuck load is reported, the kit asks what happened (optional; masked, sent with the report).' }
        else { Write-Host 'The kit no longer asks what happened after a report. scripts\problem-report.cmd note on asks again.' }
    } elseif ($Turn -in 'send', 'nosend') {
        [void](Set-ProblemSendChoice $kit ($Turn -eq 'send'))
        if ($Turn -eq 'send') { Write-Host 'Sending is on: after a game with a co-op problem or a crash, its masked report goes to the Squadala! team.' }
        else { Write-Host 'Sending is off: reports stay on this PC (scripts\problem-report.cmd still makes one when you ask).' }
    } elseif ($Turn -eq 'off' -and $sendState.send -eq 'on') {
        [void](Set-ProblemSendChoice $kit $false)
        Write-Host 'Sending problem reports is off too.'
    }
    return
}

if ($Watch) {
    if ($sendState.send -ne 'on' -or -not (Test-ProblemReleaseVersion $version)) { return }
    $p = Get-Process -Id $Watch -ErrorAction SilentlyContinue
    if (-not $p) { return }
    $started = 0
    try { $started = $p.StartTime.ToUniversalTime().Ticks } catch { }
    Start-ProblemSendHidden @('-AfterGame', '-GamePid', "$Watch", '-GameStart', "$started")
    return
}

if ($PlayerWatch) {
    # Beside the game until it closes: every 3 s one look for a request the player sent. The game folders are asked for
    # once (Longshot's own answer, kept), and again each minute only while there is none.
    $p = Get-Process -Id $GamePid -ErrorAction SilentlyContinue
    try { if ($p -and $GameStart -and $p.StartTime.ToUniversalTime().Ticks -ne $GameStart) { $p = $null } } catch { }
    $dirs = @(); $asked = [DateTime]::MinValue
    while ($p) {
        try {
            if (-not $dirs.Count -and ([DateTime]::UtcNow - $asked).TotalSeconds -ge 60) { $asked = [DateTime]::UtcNow; $dirs = @(Get-ProblemGameDirs $kit) }
            if ($dirs.Count) { [void](Invoke-PlayerReports $kit $version $dirs) }
        } catch { }
        $gone = $false
        try { $gone = $p.WaitForExit(3000) } catch { Start-Sleep -Seconds 3; $gone = -not (Get-Process -Id $GamePid -ErrorAction SilentlyContinue) }
        if ($gone) { break }
    }
    # (a report sent just before the game closed, and those kept while there was no network)
    try { [void](Invoke-PlayerReports $kit $version $(if ($dirs.Count) { $dirs } else { $null }) -Pending) } catch { }
    return
}

# (the player's own reports first: they go whatever the automatic reports' answer is, and from a test kit they are kept)
if ($SendPending) { try { [void](Invoke-PlayerReports $kit $version -Pending) } catch { } }
if (($AfterGame -or $SendPending) -and -not (Test-ProblemReleaseVersion $version)) { return }   # a dev/test kit sends nothing by itself

if ($AfterGame) {
    # Wait for this game (the same process: its start time too, as a process id is reused) to close, a crash too.
    while ($true) {
        $p = Get-Process -Id $GamePid -ErrorAction SilentlyContinue
        if (-not $p) { break }
        try { if ($GameStart -and $p.StartTime.ToUniversalTime().Ticks -ne $GameStart) { break } } catch { }
        try { [void]$p.WaitForExit(600000) } catch { Start-Sleep -Seconds 30 }
        if ($p.HasExited) { break }
    }
    # Longshot's crash watcher writes its record just after the game ends; the log is closed by then too.
    Start-Sleep -Seconds 20
    $queued = $null
    try { $queued = Add-ProblemSendReport $kit $version } catch { }
    # The player's note (design-auto-report-description-0141): when due, the report's upload starts in its own hidden
    # window first, then "What happened?" opens; not due (or any error): the queue is sent here as before.
    $note = $null
    if ($queued) { try { $note = Invoke-ProblemNote $kit $queued $version } catch { } }
    if (-not $note) { try { [void](Send-ProblemQueue $kit) } catch { } }
    return
}

if ($SendPending) {
    try { [void](Send-ProblemQueue $kit) } catch { }
    return
}

if ($AtStart) {
    try { Show-ProblemCrashHint $kit $version } catch { }   # (the last crash in one line, kit-crash-next-start-hint-0143)
    # Asked once per question version: a kit that never answered, or answered the default-no question (up to 0.14.0's
    # first builds), is asked the default-yes one. Only when sending is on or to be asked (the question needs the
    # address); with 'off' answered to this question no request is made.
    # (a report the player sent from the game with no kit beside it, or with no network: sent now, never waited for)
    $playerWaits = $false
    try { $playerWaits = Test-PlayerReportWaiting $kit } catch { }
    $toAsk = $sendState.ask -lt $script:SendAskVersion
    [void](Update-ProblemSendAddress $kit -Send $(if ($toAsk) { '' } else { $sendState.send }))
    $url = Get-ProblemSendUrl $kit
    if ($toAsk -and $url) {
        $yes = Read-ProblemSendAnswer -Url $url
        $sendState = Set-ProblemSendChoice $kit $yes
        if ($yes) { Write-Host 'Sending is on. scripts\problem-report.cmd off turns it off.' }
        else { Write-Host 'Not sent. scripts\problem-report.cmd send turns sending on later.' }
    }
    if ($sendState.send -ne 'on' -or -not (Test-ProblemReleaseVersion $version)) {   # (a dev/test kit: the local report only)
        if ($playerWaits) { Start-ProblemSendHidden @('-SendPending') }
        & (Join-Path $PSScriptRoot 'problem-report.ps1') -AtStart
        return
    }
    $last = Join-Path (Get-ProblemSendDir $kit) 'result.txt'
    if (Test-Path -LiteralPath $last) {
        $line = "$(Get-Content -LiteralPath $last -TotalCount 1)"
        if ($line) { Write-Host "Last: $line" }
    }
    # The sessions since the last report (a game whose end was not seen: the PC was shut down, the window closed).
    # (at most 5 s: a game's end making its report just now has these sessions anyway)
    try { [void](Add-ProblemSendReport $kit $version -Wait 5) } catch { }
    if ($playerWaits -or @(Get-ChildItem -LiteralPath (Get-ProblemSendDir $kit) -Filter '*.zip' -File -ErrorAction SilentlyContinue).Count -gt 0) {
        Start-ProblemSendHidden @('-SendPending')
    }
}
