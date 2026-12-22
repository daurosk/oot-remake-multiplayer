# Builds the puppet Link packs from this PC's own copy of the game into the kit's
# emulator (a LayeredFS mod in the emulator's load folder). Nothing from the game is in
# the kit: the packs are made here, from your game's .nup file (read directly, no keys
# needed) or a RomFS dump, and stay on this PC.
# Usage: make-puppet-pack.cmd                          finds the .nup or dump, else asks
#        make-puppet-pack.cmd -Romfs <.nup or folder>  no questions
#        puppet-pack.ps1 -Squadala [-Romfs <.nup>]       Longshot 4 kit: into the Squadala profile (section below)
param([string]$Romfs = '', [switch]$Squadala)

# ---- Squadala on Longshot 4 (design-longshot4-install phase I6): the pack made beside the game build ----------------
# Dot-sourced by longshot-install.ps1's start (Invoke-SquadalaV4Start); run with -Squadala by make-puppet-pack.cmd on a
# kit with Squadala's Longshot 4 program. The emulator flow below this section is unchanged.
# The pack is the Squadala profile's manual mod <profile>\mods\coop-puppet: v4 loads a profile's mods\<name> as
# local/<name>, on unless profile.json says "on": false (v4 profiles.md "mods"; p1-longshot4.md:84-86). It is made from
# the game file the build uses while the builder compiles (design-longshot4.md 4.3: both read the game file, neither
# reads the other's output), into <profile>\mods\_coop-puppet.new (Longshot skips mod folders starting with _). Only a
# WHOLE new pack replaces the one in place (a rename in the same folder), so a window closed during the ~20 min first
# voice make leaves the pack from before in play (design-fix-526 fault 3); the voices made so far stay in the voice
# cache's partial folder (voice_cache.Partial, row 526 phase 2) and the next start carries on from them.
# State, <Squadala home>\pack\: voice-cache\, parts\ (the pack's parts kept for the next make, parts.py), variants\ (whole packs kept per Character Select set until 0.14.3: removed by Start-SquadalaPackMake),
# make.txt (a make running: its Python's process id, its folder), make.out / make.err (the pack tool's lines).
function Get-SquadalaPackPaths([string]$SqHome, [string]$ProfileDir) {
    $st = Join-Path $SqHome 'pack'
    return [pscustomobject]@{
        Mod = (Join-Path $ProfileDir 'mods\coop-puppet'); New = (Join-Path $ProfileDir 'mods\_coop-puppet.new')
        Home = $SqHome; State = $st; VoiceCache = (Join-Path $st 'voice-cache'); Parts = (Join-Path $st 'parts'); Variants = (Join-Path $st 'variants')
        Note = (Join-Path $st 'make.txt'); Out = (Join-Path $st 'make.out'); Err = (Join-Path $st 'make.err')
    }
}

function Read-SquadalaPackKeys([string]$Path) {
    $h = @{}
    if (Test-Path -LiteralPath $Path -PathType Leaf) {
        foreach ($l in Get-Content -LiteralPath $Path) { if ($l -match '^\s*([A-Za-z0-9_]+)=(.*)$') { $h[$Matches[1]] = $Matches[2].Trim() } }
    }
    return $h
}

# The pack tool's Python. Longshot 4 carries none (its builder needs no Python, v4 builder.md:9), so: the one in Squadala
# home (python\), else the 0.13 kit's (hookshot\tools\python: Longshot v3.2.0's, the pack's Python until 0.13), else
# that same Python downloaded once into Squadala home: the 'python' windows-x64 line of the tools.lock that
# hookshot\TOOLS.txt pins (SHA-256 checked; Longshot's servers, then the co-op mirror). '' when none (the line said).
# Longshot's repo is TOOLS.txt's repo= (fix-kit-pin-missing-no-pack-0144: the kit has no hookshot\PIN since the 0.13 build
# left it, I6; a kit whose TOOLS.txt has no repo= still has PIN). A kit with neither says so: never a silent ''.
# $script:SquadalaPackPython (tests): used as it is.
# fix-pack-python-why-0152 (row 2179): every '' also keeps its reason in $script:SquadalaPackPythonWhy
# (Stop-SquadalaPackPython), so the why line (and a problem report) names it, not a guess: the window's lines reach none.
$script:SquadalaPackPython = ''
$script:SquadalaPackPythonWhy = ''
function Stop-SquadalaPackPython([string]$Line, [string]$Why) {
    Write-Host "  $Line" -ForegroundColor Yellow
    $script:SquadalaPackPythonWhy = $Why
    return ''
}
# That reason as one line of at most $Max characters (the module says 240 of the whole why): the two folders named by
# what they are (no user's paths), and a download's "host: reason; host: reason" cut host by host, so none is lost.
function Get-SquadalaPackPythonWhy([string]$SqHome, [string]$Kit, [int]$Max = 200) {
    $why = ("$($script:SquadalaPackPythonWhy)" -replace '\s+', ' ').Trim()
    if (-not $why) { return 'no reason was given' }
    foreach ($d in @(@($SqHome, '<Squadala home>'), @($Kit, '<kit>')) | Sort-Object { "$($_[0])".Length } -Descending) {
        $dir = "$($d[0])".TrimEnd('\')
        if ($dir) { $why = $why -replace [regex]::Escape($dir), $d[1] }
    }
    if ($why.Length -le $Max) { return $why }
    $hosts = @($why -split '; (?=[^ ;]+: )')
    $each = [int][math]::Floor(($Max - 2 * ($hosts.Count - 1)) / $hosts.Count)
    return (@($hosts | ForEach-Object { if ($_.Length -gt $each) { $_.Substring(0, [math]::Max(0, $each - 3)) + '...' } else { $_ } }) -join '; ')
}
function Get-SquadalaPackPython([string]$Kit, [string]$SqHome) {
    $script:SquadalaPackPythonWhy = ''
    if ($script:SquadalaPackPython) { return $script:SquadalaPackPython }
    foreach ($p in (Join-Path $SqHome 'python\python.exe'), (Join-Path $Kit 'hookshot\tools\python\python.exe')) {
        if (Test-Path -LiteralPath $p -PathType Leaf) { return $p }
    }
    $tp = Read-SquadalaPackKeys (Join-Path $Kit 'hookshot\TOOLS.txt')
    $repo = "$($tp.repo)"
    if ($repo -notmatch '^https://') { $repo = "$((Read-SquadalaPackKeys (Join-Path $Kit 'hookshot\PIN')).repo)" }
    if (-not $tp.release -or -not $tp.lock_sha256 -or $repo -notmatch '^https://') {
        $miss = @()
        if (-not $tp.release) { $miss += 'release=' }
        if (-not $tp.lock_sha256) { $miss += 'lock_sha256=' }
        if ($repo -notmatch '^https://') { $miss += 'repo=' }
        $miss = $miss -join ', '
        return (Stop-SquadalaPackPython "The puppet pack's Python cannot be downloaded: $(Join-Path $Kit 'hookshot\TOOLS.txt') has no $miss. Unzip the whole kit again." "the kit's hookshot\TOOLS.txt has no $miss (unzip the whole kit again)")
    }
    # (fix-kit-download-part-race-0151: one window at a time fetches and unpacks it; a second one waits for it and then
    # takes the Python the first one put in place)
    $lock = Enter-SquadalaPackLock $SqHome 'Python' $script:SquadalaPythonWaitMs "  Another Squadala window is getting the puppet pack's Python: waiting for it ..."
    if (-not $lock) {
        return (Stop-SquadalaPackPython "The puppet pack's Python is still being got by another Squadala window: the next start uses it." 'another Squadala window is still getting it: the next start uses it')
    }
    try {
        $p = Join-Path $SqHome 'python\python.exe'
        if (Test-Path -LiteralPath $p -PathType Leaf) { return $p }
        return (Install-SquadalaPackPython $SqHome $tp $repo)
    } finally { Exit-SquadalaPackLock $lock }
}

$script:SquadalaPythonWaitMs = 600000   # (tests: shorter)
# Get-SquadalaPackPython's download and unpack (its lock held): the python.exe path, or '' (the line said).
function Install-SquadalaPackPython([string]$SqHome, $tp, [string]$repo) {
    $repo = $repo.TrimEnd('/')
    $mirror = if ("$($tp.mirror)" -match '^https://') { $tp.mirror.TrimEnd('/') } else { '' }
    $dl = Join-Path $SqHome 'downloads'
    New-Item -ItemType Directory -Force -Path $dl | Out-Null
    Write-Host "  Getting the puppet pack's Python (once) ..."
    $lock = Join-Path $dl "tools-$($tp.release).lock"
    $why = Get-KitDownload @("$repo/releases/download/$($tp.release)/tools.lock") $lock $tp.lock_sha256 $(if ($mirror) { @("$mirror/tools.lock") } else { @() })
    if ($why) { return (Stop-SquadalaPackPython "The puppet pack's Python could not be downloaded: $why" "its tools.lock download failed: $why") }
    foreach ($line in Get-Content -LiteralPath $lock) {
        $f = $line.Trim() -split '\s+'
        if ($f[0] -ne 'tool' -or $f.Count -lt 9 -or $f[1] -ne 'python' -or $f[3] -ne 'windows-x64') { continue }
        $sha = $f[4].ToLowerInvariant()
        $urls = @($f[8..($f.Count - 1)] | Where-Object { $_ -match '^https://' })
        $zip = Join-Path $dl "python-$($sha.Substring(0, 12)).zip"
        $why = Get-KitDownload $urls $zip $sha $(if ($mirror) { @("$mirror/$sha-python.zip") } else { @() })
        if ($why) { return (Stop-SquadalaPackPython "The puppet pack's Python could not be downloaded: $why" "its download failed: $why") }
        $to = Join-Path $SqHome 'python'
        $tmp = "$to.new"
        $old = "$to.old"
        foreach ($d in $tmp, $old) { if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue } }
        if ((Test-Path -LiteralPath $tmp) -or (Test-Path -LiteralPath $old)) {
            $why = "a file in $tmp or $old is held open"
            return (Stop-SquadalaPackPython "The puppet pack's Python could not be put in place ($why)." "it could not be put in place: $why")
        }
        New-Item -ItemType Directory -Force -Path $tmp | Out-Null
        # (kit-paths.ps1 Expand-KitZip, .NET only: a PC without System32\tar.exe got no pack, row 1790)
        $member = if ($f[7] -eq '-') { '' } else { $f[7].Trim('/') }
        $uz = Expand-KitZip $zip $tmp $member $(if ($member) { @($member -split '/').Count } else { 0 })
        if ($uz -or -not (Test-Path -LiteralPath (Join-Path $tmp 'python.exe'))) {
            $why = if ($uz) { $uz } else { 'no python.exe in it' }
            Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
            return (Stop-SquadalaPackPython "The puppet pack's Python could not be unpacked ($why). Is the disk full?" "it could not be unpacked: $why")
        }
        # The new folder REPLACES python (a python without python.exe is there after a half delete or an antivirus
        # quarantine: Move-Item onto it would put python.new INSIDE it, python\python.new\python.exe, and every start would
        # download again). Directory.Move is one rename or nothing; the old folder is kept aside until the new one is in.
        $why = ''
        if (Test-Path -LiteralPath $to) {
            try { [System.IO.Directory]::Move($to, $old) } catch { $why = "$to is held open" }
        }
        if (-not $why) {
            try { [System.IO.Directory]::Move($tmp, $to) } catch {
                $why = "$to could not be written"
                if ((Test-Path -LiteralPath $old) -and -not (Test-Path -LiteralPath $to)) { try { [System.IO.Directory]::Move($old, $to) } catch { } }
            }
        }
        if ($why) {
            Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
            return (Stop-SquadalaPackPython "The puppet pack's Python could not be put in place ($why)." "it could not be put in place: $why")
        }
        Remove-Item -LiteralPath $old -Recurse -Force -ErrorAction SilentlyContinue
        return (Join-Path $to 'python.exe')
    }
    $why = "the tools.lock of Longshot $($tp.release) names no Python for windows-x64"
    return (Stop-SquadalaPackPython "The puppet pack's Python cannot be downloaded: $why." $why)
}

# One pack make at a time per Squadala HOME (the pack, its voice cache, make.txt and python\ are the home's, not a kit's):
# every kit's start and make-puppet-pack take this lock from Start-SquadalaPackMake to Complete-SquadalaPackMake.
# Start Squadala.bat's own lock (start-checks.ps1 Enter-KitStartLock) is per kit folder, so two kits (an old and a new
# release) or make-puppet-pack beside a start were not kept apart by it. A window that closes lets go of the lock
# (Windows: abandoned), so the next maker gets it. The mutex, or $null when another window holds it.
# $Kind 'Python' (fix-kit-download-part-race-0151): the lock of Get-SquadalaPackPython's download and unpack into the
# home's python\ (a second window waits up to $WaitMs for the first one's Python instead of fetching it beside it).
function Enter-SquadalaPackLock([string]$SqHome, [string]$Kind = 'Pack', [int]$WaitMs = 0, [string]$WaitLine = '') {
    $full = [System.IO.Path]::GetFullPath($SqHome).TrimEnd('\').ToLowerInvariant()
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $id = -join ($sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes($full)) | Select-Object -First 8 | ForEach-Object { $_.ToString('x2') })
    $m = New-Object System.Threading.Mutex($false, "Local\Squadala-$Kind-$id")
    try { if ($m.WaitOne(0)) { return $m } } catch [System.Threading.AbandonedMutexException] { return $m }
    if ($WaitMs -gt 0) {
        if ($WaitLine) { Write-Host $WaitLine }
        try { if ($m.WaitOne($WaitMs)) { return $m } } catch [System.Threading.AbandonedMutexException] { return $m }
    }
    $m.Dispose()
    return $null
}

function Exit-SquadalaPackLock($Lock) {
    if (-not $Lock) { return }
    try { $Lock.ReleaseMutex() } catch { }
    $Lock.Dispose()
}

# Can a running game hold a file of THIS pack (it reads the pack in place when it starts and holds its files)?
# fix-pack-waits-game-running-0142 (rows 818/820): only a game played from this Squadala home's own Longshot
# (<home>\longshot-<tag>\builds\<hash>\longshot-game.exe, longshot-install.ps1 $versionDir: every Squadala profile's game,
# local co-op's players 2-4 too) can; a plain Longshot game of another install or profile cannot (was: ANY longshot-game,
# so one such game kept the new pack waiting at every start, none in place). With $Paths and no pack in place
# ($Paths.Mod absent) nothing can be held: a rename into an absent folder holds nothing, the new pack goes in at once.
$script:SquadalaGamePaths = $null   # (tests: the running longshot-game programs' paths; $null = ask Windows)
function Get-SquadalaRunningGamePaths {
    if ($null -ne $script:SquadalaGamePaths) { return @($script:SquadalaGamePaths) }
    return @(Get-Process longshot-game -ErrorAction SilentlyContinue | ForEach-Object { "$($_.Path)" } | Where-Object { $_ })
}
function Test-SquadalaGameRunning($Paths = $null, [string]$SqHome = '') {
    if ($Paths) {
        if (-not (Test-Path -LiteralPath $Paths.Mod)) { return $false }
        if (-not $SqHome) { $SqHome = "$($Paths.Home)" }
    }
    if (-not $SqHome -and (Get-Command Get-SquadalaHome -ErrorAction SilentlyContinue)) { $SqHome = Get-SquadalaHome }
    if (-not $SqHome) { return $false }
    $root = ([System.IO.Path]::GetFullPath($SqHome)).TrimEnd('\') + '\'
    return [bool](@(Get-SquadalaRunningGamePaths | Where-Object { $_.StartsWith($root, [StringComparison]::OrdinalIgnoreCase) }).Count)
}

# A whole new pack (mods\_coop-puppet.new) takes the place of the one in place, by renames only (kit-paths.ps1
# Switch-KitPuppetPack: a held file fails the swap whole, the pack in place never half-deleted; the one before kept in
# variants\ for its Character Select set). Only with no Squadala game running: the callers ask Test-SquadalaGameRunning
# first. $true when it is in place.
# design-pack-parts-0144 phase 0: one "(time <what> <s> s, ended <hh:mm:ss> UTC)" line in the start log (its UTC end to
# line up with file times, e.g. the game's start merge); times only, nothing else changes.
function Write-SquadalaTimeLine([string]$What, [DateTime]$Since) {
    $now = [DateTime]::UtcNow
    Write-Host ([string]::Format([Globalization.CultureInfo]::InvariantCulture, '  (time {0} {1:0.0} s, ended {2:HH:mm:ss} UTC)', $What, ($now - $Since).TotalSeconds, $now))
}
function Install-SquadalaPackNew([string]$Kit, $Paths) {
    $t0 = [DateTime]::UtcNow
    $ok = Switch-KitPuppetPack $Kit $Paths.Mod $Paths.New -NoKeep
    Write-SquadalaTimeLine 'pack switch-in' $t0
    return $ok
}

# A whole pack made earlier waits in _coop-puppet.new for a start with no game running (make.txt "ready").
function Test-SquadalaPackReady($Paths) {
    if (-not (Test-Path -LiteralPath $Paths.Note)) { return $false }
    return ("$(Get-Content -LiteralPath $Paths.Note -TotalCount 1)".Trim() -eq 'ready' -and (Test-Path -LiteralPath (Join-Path $Paths.New 'coop_puppet.json')))
}

# Called only by the holder of the pack lock (Start-SquadalaPackMake), so a make named in make.txt is not running in
# another open window: it is one from before that did not end (its window closed, a kill). Its Python is stopped when it
# still runs, its half pack removed, its note gone; the pack in place was never touched. A whole pack waiting (make.txt
# "ready", Complete-SquadalaPackMake) is put in place now when no Squadala game runs; while one runs (it reads the pack in
# place and holds its files) nothing is touched and it waits, as when it cannot go in: a ready pack is never discarded,
# and the caller makes none over it (Test-SquadalaPackReady). The line to show, or ''.
function Stop-SquadalaPackLeftover($Paths, [string]$Kit = '') {
    if (Test-SquadalaPackReady $Paths) {
        if (Test-SquadalaGameRunning $Paths) { return '  Puppet pack: a new one is made and waits; it goes in at the next start with no Squadala game running (one runs now and uses the pack in place).' }
        if (Install-SquadalaPackNew $Kit $Paths) {
            Remove-Item -LiteralPath $Paths.Note -Force -ErrorAction SilentlyContinue
            return '  Puppet pack: the one made while a game ran is in place now.'
        }
        # (fix-merge-pack-gone-0143: a game of this profile is merging its mods now and reads the pack in place)
        if ($script:KitPackSwitchMerging) { return '  Puppet pack: a new one is made and waits; it goes in at the next start with no Squadala game running (one runs now and uses the pack in place).' }
        return '  The puppet pack made while a game ran could not be put in place yet (a file in the pack in place is held open): the pack from before stays, and the new one waits for the next start.'
    }
    $line = ''
    if (Test-Path -LiteralPath $Paths.Note) {
        $first = "$(Get-Content -LiteralPath $Paths.Note -TotalCount 1)".Trim()
        $id = 0
        [void][int]::TryParse($first, [ref]$id)
        $line = if ($first -eq 'ready') { '  The puppet pack made while a game ran is not whole any more: it is made again.' }
                elseif ($first -eq 'failed') { '  The puppet pack made beside the game last time could not be made (pack\make.err says why): the pack in place stays, and it is made again.' }
                else { '  The puppet pack''s make was stopped last time: the pack from before stays in play, and the voices made so far are kept: the make carries on from them.' }
        if ($id -gt 0) {
            $p = Get-Process -Id $id -ErrorAction SilentlyContinue
            if ($p -and "$($p.ProcessName)" -like 'python*') { try { $p.Kill(); [void]$p.WaitForExit(5000) } catch { } }
        }
        Remove-Item -LiteralPath $Paths.Note -Force -ErrorAction SilentlyContinue
    }
    if (Test-Path -LiteralPath $Paths.New) {
        if (Remove-KitFolderRetry $Paths.New 10) {
            # (a file held open: the half pack is moved out of the way, the make starts in a clean folder)
            try { Rename-Item -LiteralPath $Paths.New -NewName ('_coop-puppet.old-{0}' -f [DateTime]::UtcNow.Ticks) -ErrorAction Stop } catch { }
        }
    }
    return $line
}

# About how many minutes a make takes before the tool says (design-fix-526: 1 to 4 minutes; with Character Select's
# characters about 20 the first time, their voices made from the game; with voices in the cache they come back).
function Get-SquadalaPackEstimate([bool]$Characters, [bool]$VoicesKept) {
    if ($Characters -and -not $VoicesKept) { return 22 }
    return 4
}

# The pack's line when the window had none from it for 10 s (design-fix-526 fault 2; Owner check I6: it moves at
# least every 10 s and says about how long is left). Left: the pack tool's last "about N min left" (voices.py) less the
# minutes since it; before any: the estimate less the time so far.
function Get-SquadalaPackLine([int]$Seconds, [int]$LeftMin, [int]$SinceLeftSec, [int]$EstimateMin) {
    $so = '{0}:{1:00}' -f [int][math]::Floor($Seconds / 60), ($Seconds % 60)
    $left = if ($LeftMin -gt 0) { $LeftMin - [int][math]::Floor($SinceLeftSec / 60) } else { $EstimateMin - [int][math]::Floor($Seconds / 60) }
    $tail = if ($left -ge 2) { "about $left min left" } elseif ($left -eq 1) { 'about 1 min left' } else { 'longer than expected, still working' }
    return "  Puppet pack... $so so far, $tail"
}

# The whole lines added to $Path since byte $Pos; a line still being written waits for the next call unless $All (the
# writer has ended). @{Lines; Pos}.
function Read-SquadalaNewLines([string]$Path, [long]$Pos, [switch]$All) {
    $r = @{ Lines = @(); Pos = $Pos }
    if (-not (Test-Path -LiteralPath $Path)) { return $r }
    $fs = $null
    try {
        $fs = [System.IO.File]::Open($Path, 'Open', 'Read', 'ReadWrite, Delete')
        if ($fs.Length -le $Pos) { return $r }
        [void]$fs.Seek($Pos, 'Begin')
        $buf = New-Object byte[] ([int]($fs.Length - $Pos))
        $n = $fs.Read($buf, 0, $buf.Length)
        $cut = if ($n -gt 0) { [Array]::LastIndexOf($buf, [byte]10, $n - 1) } else { -1 }
        if ($All) { $cut = $n }
        if ($cut -le 0) { if ($cut -eq 0) { $r.Pos = $Pos + 1 }; return $r }
        $text = [System.Text.Encoding]::UTF8.GetString($buf, 0, $cut)
        $r.Lines = @($text -split '\n' | ForEach-Object { $_.TrimEnd([char]13) } | Where-Object { $_ -ne '' -or -not $All })
        $r.Pos = $Pos + [math]::Min($n, $cut + 1)
    } catch { } finally { if ($fs) { $fs.Dispose() } }
    return $r
}

# design-pack-parts-0144 phase 4: a make the kit started beside the game (REFRESH) holds one byte of make.txt locked for as
# long as it runs (build.py --lock, parts.MakeLock: at 1 MiB, past its text, so the note stays readable); Windows lets go
# of it when that Python ends. $true while such a make runs.
function Test-SquadalaPackMakeHeld($Paths) {
    if (-not (Test-Path -LiteralPath $Paths.Note)) { return $false }
    $fs = $null
    try { $fs = [System.IO.File]::Open($Paths.Note, 'Open', 'ReadWrite', 'ReadWrite') } catch { return $false }
    try {
        try { $fs.Lock(1048576, 1) } catch [System.IO.IOException] { return $true }
        $fs.Unlock(1048576, 1)
        return $false
    } finally { $fs.Dispose() }
}

# The pack tool's plan for the pack in place (build.py --plan, parts.plan_pack): answer wait / refresh / none, the parts
# made again (make, of) and about how many seconds. $null when the tool gives none (an older tool, an error): a wait.
function Get-SquadalaPackPlan([string]$Python, [string]$Tool, [string]$Game, $Paths) {
    $a = @('-X', 'utf8') + @(Get-KitPackArgs $Tool $Game $Paths.Mod '' $Paths.Parts) + @('--plan')
    $was = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $out = @(& $Python @a 2>$null)
        if ($LASTEXITCODE -ne 0 -or -not $out) { return $null }
        return ("$($out[-1])" | ConvertFrom-Json -ErrorAction Stop)
    } catch { return $null } finally { $ErrorActionPreference = $was }
}

# Starts the make when one is needed, beside whatever runs next (the builder). Returns the make for
# Update-/Wait-SquadalaPackMake, or $null when there is nothing to wait for (the line why was said). $Force: made even
# when the pack in place is up to date (make-puppet-pack.cmd).
# REFRESH (design-pack-parts-0144 phase 4): a pack in place the module can use (the tool's plan says refresh or none, and
# no file of it is gone) is played as it is while the new one is made beside the game, in its own hidden process at
# below-normal priority that outlives this window (--lock, --background); it waits in _coop-puppet.new ("ready") and goes
# in at the next start, before the mods list and the one build. Returns $null then (nothing to wait for). WAIT (no pack, a
# damaged one, another format or game, -Force, -Repair): as before. $Repair (Start Squadala.bat -Repair): made with every
# kept part made again (--repair).
function Start-SquadalaPackMake([string]$Kit, [string]$SqHome, [string]$ProfileDir, [string]$Game, [switch]$Force, [switch]$Repair) {
    if ($Repair) { $Force = $true }
    $script:SquadalaPackWhy = ''
    $p = Get-SquadalaPackPaths $SqHome $ProfileDir
    $toolDir = Join-Path $Kit 'tools\puppet_pack'
    $tool = Join-Path $toolDir 'build.py'
    if (-not (Test-Path -LiteralPath $tool)) { Write-Host "  No puppet pack: this kit has no pack tool ($tool)." -ForegroundColor Yellow; $script:SquadalaPackWhy = 'this kit has no pack tool (tools\puppet_pack\build.py)'; return $null }
    New-Item -ItemType Directory -Force -Path $p.State | Out-Null
    $lock = Enter-SquadalaPackLock $SqHome
    if (-not $lock) {
        Write-Host '  The puppet pack is being made in another window (another Squadala kit, or make-puppet-pack): this one goes on with the pack in place; that window puts the new one in.' -ForegroundColor Yellow
        $script:SquadalaPackWhy = 'the pack was being made in another window (its lock was held)'
        return $null
    }
    $handed = $false
    try {
    if (Test-SquadalaPackMakeHeld $p) {
        Write-Host '  Puppet pack: a new one is still being made beside the game (started at an earlier start); this start plays with the pack in place, and the new one goes in at the next start.'
        $script:SquadalaPackWhy = 'a new pack was still being made beside the game (started at an earlier start): it goes in at the next start'
        return $null
    }
    $stopped = Stop-SquadalaPackLeftover $p $Kit
    if ($stopped) { Write-Host $stopped }
    # (a whole pack still waiting, a game running or a held file: it goes in at the next start; none made over it)
    if (Test-SquadalaPackReady $p) { $script:SquadalaPackWhy = 'a made pack waits in _coop-puppet.new (a Squadala game was running)'; return $null }
    $manifest = Join-Path $p.Mod 'coop_puppet.json'
    if (-not $Force -and -not (Test-KitPuppetPackStale $manifest $toolDir)) {
        Write-Host '  puppet pack: up to date (made again only when the pack tool, the Character Select characters or a pack file change)'
        $script:SquadalaPackWhy = 'judged up to date (not made again)'
        return $null
    }
    # design-pack-parts-0144 phase 5: whole packs are no longer kept per Character Select set (pack-variants): the parts
    # store keeps the newest 2 keys of each part, so switching back is an assemble. The old kept packs go (up to 3 GB).
    if (Test-Path -LiteralPath $p.Variants) {
        Remove-Item -LiteralPath $p.Variants -Recurse -Force -ErrorAction SilentlyContinue
        if (-not (Test-Path -LiteralPath $p.Variants)) { Write-Host '  Puppet pack: the whole packs kept from before (pack\variants) are removed; its parts are kept instead.' }
    }
    if (-not $Game -or -not (Test-Path -LiteralPath $Game)) {
        Write-Host '  No puppet pack this time (no game file to make it from): the other players show as names only.' -ForegroundColor Yellow
        $script:SquadalaPackWhy = 'no game file to make it from'
        return $null
    }
    $python = Get-SquadalaPackPython $Kit $SqHome
    if (-not $python) {
        Write-Host '  No puppet pack this time (no Python for the pack tool): the other players show as names only. The next start tries again.' -ForegroundColor Yellow
        $script:SquadalaPackWhy = "no Python for the pack tool: $(Get-SquadalaPackPythonWhy $SqHome $Kit)"
        return $null
    }
    # (the voices the 0.13 kit made are kept: its cache moves to Squadala home once, row 490's ~20 min not paid again)
    $oldCache = Join-Path $Kit 'hookshot\voice-cache'
    if (-not (Test-Path -LiteralPath $p.VoiceCache) -and (Test-Path -LiteralPath $oldCache)) { [void](Move-KitFolder $oldCache $p.VoiceCache) }
    $kept = [bool](Get-ChildItem -LiteralPath $p.VoiceCache -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -notlike '.partial-*' } | Select-Object -First 1)
    $cs = Get-KitCharacterSelectSeen (Join-Path $p.New 'coop_puppet.json')
    $estimate = Get-SquadalaPackEstimate ([bool]$cs) $kept
    if (-not $Force -and (Test-Path -LiteralPath $manifest)) {
        $plan = Get-SquadalaPackPlan $python $tool $Game $p
        $hint = "$(Get-PuppetPackHint $manifest $toolDir)"
        if ($plan -and "$($plan.answer)" -in @('refresh', 'none') -and $hint -notmatch 'incomplete|could not be read') {
            $n = [int]$plan.make
            $min = [math]::Max(1, [int][math]::Ceiling([double]$plan.seconds / 60))
            if ($hint) { Write-Host "  $((($hint -split '\. ')[0]).TrimEnd('.'))." }
            Write-Host "  Puppet pack: $(if ($n -gt 0) { "$n of $($plan.of) parts are" } else { 'it is' }) being made again beside the game (about $min min); the game starts now with the pack in place, and the new pack goes in at your next start."
            $bgArgs = @('-X', 'utf8', '-X', 'faulthandler') + @(Get-KitPackArgs $tool $Game $p.New $p.VoiceCache $p.Parts) + @(Get-KitFormsPackArgs (Join-Path $Kit 'hookshot')) + @('--lock', $p.Note, '--background', '--out', $p.Out, '--err', $p.Err)
            foreach ($f in $p.Out, $p.Err) { Remove-Item -LiteralPath $f -Force -ErrorAction SilentlyContinue }
            # (a hidden console of its own, no redirect here: it outlives this window, whose console would end a child sharing
            # it; the tool writes its own lines to make.out / make.err (--out/--err) and lowers its own priority (--background))
            [void](Start-Process -FilePath $python -ArgumentList (Join-SquadalaArgs $bgArgs) -WorkingDirectory $p.State -WindowStyle Hidden -PassThru)
            $script:SquadalaPackWhy = "being made again beside the game$(if ($hint) { " ($((($hint -split '\. ')[0]).TrimEnd('.')))" }): it goes in at the next start$(if ("$stopped" -match 'could not be made') { '; the make beside the game failed last time (pack\make.err says why)' })"
            return $null
        }
    }
    $why = if (Test-Path -LiteralPath $manifest) { Get-PuppetPackHint $manifest $toolDir } else { 'Puppet pack: none yet.' }
    if ($why) { Write-Host "  $((($why -split '\. ')[0]).TrimEnd('.'))." }
    $words = if ($estimate -gt 4) { 'about 20 minutes this first time: the Character Select characters'' voices are made from your game, then kept' } else { '1 to 4 minutes' }
    Write-Host "  Making the puppet pack beside the game build (how you see the other players; $words). Its lines count up below. Closing the window is safe: the next start carries on."
    # (fix-pack-make-crash-0144: -X faulthandler: a Python that stops itself (a fatal error, an abort, an access violation
    # in a native part) writes its Python stack to make.err first, so the why line and the problem report name the step)
    $packArgs = @('-X', 'utf8', '-X', 'faulthandler') + @(Get-KitPackArgs $tool $Game $p.New $p.VoiceCache $p.Parts) + @(Get-KitFormsPackArgs (Join-Path $Kit 'hookshot')) + @(if ($Repair) { '--repair' })
    foreach ($f in $p.Out, $p.Err) { Remove-Item -LiteralPath $f -Force -ErrorAction SilentlyContinue }
    # (-NoNewWindow: the make belongs to this window, so closing it stops the make too; the next start carries on)
    $proc = Start-Process -FilePath $python -ArgumentList (Join-SquadalaArgs $packArgs) -WorkingDirectory $p.State -NoNewWindow -PassThru -RedirectStandardOutput $p.Out -RedirectStandardError $p.Err
    [void]$proc.Handle   # (keeps ExitCode readable after the exit)
    [System.IO.File]::WriteAllText($p.Note, ('{0}{2}{1}{2}' -f $proc.Id, $p.New, [char]10))
    $now = [DateTime]::UtcNow
    $handed = $true
    return [pscustomobject]@{
        Proc = $proc; Paths = $p; Kit = $Kit; ToolDir = $toolDir; Start = $now; SaidAt = $now; EstimateMin = $estimate
        LeftMin = 0; LeftAt = $now; OutPos = [long]0; ErrPos = [long]0; Done = $false; Ok = $false; Lock = $lock
    }
    } finally { if (-not $handed) { Exit-SquadalaPackLock $lock } }   # (the make holds it until Complete-SquadalaPackMake)
}

# One look at a make: its new lines to the window, the pack's line when it said nothing for 10 s, and at its end
# Complete-SquadalaPackMake. Call it about once a second. $true while it runs.
function Update-SquadalaPackMake($M) {
    if (-not $M -or $M.Done) { return $false }
    $ended = [bool]$M.Proc.HasExited
    $now = [DateTime]::UtcNow
    foreach ($s in @(@('Out', 'OutPos'), @('Err', 'ErrPos'))) {
        $r = Read-SquadalaNewLines $M.Paths.($s[0]) $M.($s[1]) -All:$ended
        $M.($s[1]) = $r.Pos
        foreach ($l in $r.Lines) {
            if ($l -match 'about (\d+) min left') { $M.LeftMin = [int]$Matches[1]; $M.LeftAt = $now }
            Write-Host "    $l"
            $M.SaidAt = $now
        }
    }
    if ($ended) { Complete-SquadalaPackMake $M; return $false }
    if (($now - $M.SaidAt).TotalSeconds -ge 10) {
        Write-Host (Get-SquadalaPackLine ([int]($now - $M.Start).TotalSeconds) $M.LeftMin ([int]($now - $M.LeftAt).TotalSeconds) $M.EstimateMin)
        $M.SaidAt = $now
    }
    return $true
}

# The make's end: a whole new pack (exit 0 and its coop_puppet.json) takes the place of the one before
# (Install-SquadalaPackNew); while a game runs (another window's: it holds the pack's files) the new pack waits whole in
# _coop-puppet.new with make.txt "ready" and the next start puts it in. Anything else leaves the pack before in place
# and removes the half one. Sets $M.Ok; the make's note goes (but "ready"); the pack lock is let go.
function Complete-SquadalaPackMake($M) {
    $p = $M.Paths
    $code = $null
    try { $code = $M.Proc.ExitCode } catch { }
    $M.Done = $true
    $ready = $false
    if ($code -eq 0 -and (Test-Path -LiteralPath (Join-Path $p.New 'coop_puppet.json')) -and (Test-SquadalaGameRunning $p)) {
        [System.IO.File]::WriteAllText($p.Note, ('ready{1}{0}{1}' -f $p.New, [char]10))
        $M.Ok = $true; $ready = $true
        Write-Host '  Puppet pack: made. A game is running (it uses the pack from before), so the new one is put in place at the next start.' -ForegroundColor Green
        $script:SquadalaPackWhy = 'made while a Squadala game was running: it goes in at the next start'
    } elseif ($code -eq 0 -and (Test-Path -LiteralPath (Join-Path $p.New 'coop_puppet.json'))) {
        $M.Ok = Install-SquadalaPackNew $M.Kit $p
        if ($M.Ok) { Write-Host '  Puppet pack: made.' -ForegroundColor Green; Remove-Item -LiteralPath (Get-SquadalaPackFailFile $M.Kit) -Force -ErrorAction SilentlyContinue }
        else {
            # (kept whole, never discarded: the next start puts it in, Stop-SquadalaPackLeftover)
            [System.IO.File]::WriteAllText($p.Note, ('ready{1}{0}{1}' -f $p.New, [char]10))
            $ready = $true
            $how = if (Test-Path -LiteralPath (Join-Path $p.Mod 'coop_puppet.json')) { 'this start plays with the pack from before' } else { 'this start plays without one' }
            if ($script:KitPackSwitchMerging) {
                # (fix-merge-pack-gone-0143: a game of this profile merging its mods now reads the pack in place)
                Write-Host '  Puppet pack: made. A game is running (it uses the pack from before), so the new one is put in place at the next start.' -ForegroundColor Green
                $script:SquadalaPackWhy = 'made while a Squadala game was running: it goes in at the next start'
            } else {
                Write-Host "  The puppet pack was made but could not be put in place yet (a file in $($p.Mod) is held open): $how, and the new one goes in at the next start." -ForegroundColor Yellow
                $script:SquadalaPackWhy = 'made, but a file in mods\coop-puppet was held open: it goes in at the next start'
            }
        }
    } else {
        [void](Remove-KitFolderRetry $p.New 10)
        $had = Test-Path -LiteralPath (Join-Path $p.Mod 'coop_puppet.json')
        $how = if ($had) { 'the one from before stays, so the game starts with it' } else { 'the game starts, and the other players show as names only until it is made' }
        $crash = Get-SquadalaPackCrashWords $code
        $what = if ($crash) { "the make failed: it crashed ($crash)" } else { "the make failed (code $code)" }
        Write-Host "  The puppet pack could not be made ($(if ($crash) { "it crashed: $crash" } else { "code $code" }); the lines above say why): $how. Every start tries again." -ForegroundColor Yellow
        $script:SquadalaPackWhy = "$what$(Get-SquadalaPackLastError $p.Err $p.Out)"
        Save-SquadalaPackFailTail $M.Kit $p $script:SquadalaPackWhy
    }
    if (-not $ready) { Remove-Item -LiteralPath $p.Note -Force -ErrorAction SilentlyContinue }
    Exit-SquadalaPackLock $M.Lock
}

# fix-v4-pack-missing-0141: why this start has no pack (Start-/Complete-SquadalaPackMake set it with the line they say),
# handed to the game as SQUADALA_PACK_WHY (Set-SquadalaPackWhyEnv): the module's "no puppet pack at ..." line says it,
# so a problem report names the cause (the kit's window lines are in no report).
$script:SquadalaPackWhy = ''

# The last line the pack tool wrote to make.err, as '; it said: <line>' (at most 160 characters), or ''. A Python that
# stopped itself (-X faulthandler, fix-pack-make-crash-0144) says its fatal line and then its stack, newest call first:
# that line and its newest frame ('Fatal Python error: Aborted @ bfres.py:120 in read'). An empty make.err (a crash with no
# words): the last line of make.out, the step it was on, as '; its last line: <line>'.
function Get-SquadalaPackLastError([string]$Err, [string]$Out = '') {
    try {
        $lines = @(Get-Content -LiteralPath $Err -Tail 200 -ErrorAction SilentlyContinue | ForEach-Object { "$_".Trim() } | Where-Object { $_ })
        $said = 'it said'
        $last = ''
        $fatal = @($lines | Where-Object { $_ -match '^(Fatal Python error:|Windows fatal exception:)' }) | Select-Object -Last 1
        if ($fatal) {
            $i = [Array]::LastIndexOf($lines, $fatal)
            $frame = @($lines | Select-Object -Skip ($i + 1) | Where-Object { $_ -match '^File "(?<f>[^"]+)", line (?<n>\d+) in (?<w>\S+)' }) | Select-Object -First 1
            $last = $fatal
            if ($frame -and $frame -match '^File "(?<f>[^"]+)", line (?<n>\d+) in (?<w>\S+)') {
                $last += " @ $(Split-Path -Leaf $Matches.f):$($Matches.n) in $($Matches.w)"
            }
        } elseif ($lines.Count) {
            $last = $lines[-1]
        } elseif ($Out) {
            $last = @(Get-Content -LiteralPath $Out -Tail 20 -ErrorAction SilentlyContinue | ForEach-Object { "$_".Trim() } | Where-Object { $_ }) | Select-Object -Last 1
            $said = 'its last line'
        }
        if (-not $last) { return '' }
        $last = "$last".Trim()
        if ($last.Length -gt 160) { $last = $last.Substring(0, 160) + '...' }
        return "; $($said): $last"
    } catch { return '' }
}

# fix-pack-make-crash-0144: a make that ended by a crash (Windows' own stop code, not the tool's exit): '0xC0000409,
# fail-fast: ...', or '' for a tool's own exit code (1, 2, ...). -1073740791 = 0xC0000409 (row 1289: no words in make.err).
function Get-SquadalaPackCrashWords($Code) {
    $n = 0L
    if ($null -eq $Code -or -not [long]::TryParse("$Code", [ref]$n)) { return '' }
    if ($n -lt 0) { $n += 4294967296L }   # (Process.ExitCode is an Int32: 0xC0000409 comes as -1073740791)
    if ($n -lt 3221225472L -or $n -gt 4294967295L) { return '' }   # (below 0xC0000000: the tool's own exit code)
    $hex = '{0:X8}' -f $n
    $what = switch ($hex) {
        'C0000409' { 'fail-fast: its Python or a native part stopped itself' }
        'C0000005' { 'access violation in its Python or a native part' }
        'C00000FD' { 'stack overflow' }
        'C0000017' { 'out of memory' }
        'C000012D' { 'out of memory (the page file is full)' }
        'C0000374' { 'heap corruption in its Python or a native part' }
        'C000001D' { 'illegal instruction: a native part needs a CPU feature this PC lacks' }
        'C0000135' { 'a DLL its Python needs is missing' }
        'C0000142' { 'a DLL its Python needs could not start' }
        'C000013A' { 'stopped with Ctrl+C or its window closed' }
        default { 'Windows stopped it' }
    }
    return "0x$hex, $what"
}

# fix-pack-make-crash-0144: the failed make's own last lines, kept in <kit>\logs\pack-make-failed.txt for the problem report
# (problem-report.ps1 New-ProblemReport -PackTailFile) and collect-logs (make.out / make.err are emptied at the next make,
# and the game's log only has the why line, 240 characters): the why, then make.err's last 25 lines and make.out's last 10.
# A whole pack made removes it (Complete-SquadalaPackMake). Never throws.
function Get-SquadalaPackFailFile([string]$Kit) { return (Join-Path $Kit 'logs\pack-make-failed.txt') }
function Save-SquadalaPackFailTail([string]$Kit, $P, [string]$Why) {
    try {
        $t = @("why: $Why", "when: $([DateTime]::UtcNow.ToString('yyyy-MM-dd HH:mm:ss')) UTC")
        foreach ($s in @(@('make.err', $P.Err, 25), @('make.out', $P.Out, 10))) {
            $l = @(Get-Content -LiteralPath $s[1] -Tail ($s[2] * 4) -ErrorAction SilentlyContinue | Where-Object { "$_".Trim() } | Select-Object -Last $s[2])
            $t += "$($s[0]) (last $($l.Count) lines):"
            $t += @($l | ForEach-Object { $x = "$_"; if ($x.Length -gt 300) { $x = $x.Substring(0, 300) + '...' }; "  $x" })
        }
        $f = Get-SquadalaPackFailFile $Kit
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $f) | Out-Null
        [System.IO.File]::WriteAllText($f, ($t -join "`r`n") + "`r`n", (New-Object System.Text.UTF8Encoding $false))
    } catch { }
}

# SQUADALA_PACK_WHY for the game this start runs (local co-op's games too: they inherit it): set only when the profile
# has no whole pack (no mods\coop-puppet\coop_puppet.json), else removed. fix-pack-stale-why-0144: a pack in place that
# this start did not put in (a failed make, one left for the next start, judged up to date) hands what the start said
# as SQUADALA_PACK_KEPT_WHY instead: the module's old-pack lines say it (row 1591's upload named no cause). Never throws.
function Set-SquadalaPackWhyEnv([string]$ProfileDir) {
    try {
        if ($ProfileDir -and (Test-Path -LiteralPath (Join-Path $ProfileDir 'mods\coop-puppet\coop_puppet.json') -PathType Leaf)) {
            Remove-Item -LiteralPath 'Env:SQUADALA_PACK_WHY' -ErrorAction SilentlyContinue
            if ($script:SquadalaPackWhy) { $env:SQUADALA_PACK_KEPT_WHY = $script:SquadalaPackWhy }
            else { Remove-Item -LiteralPath 'Env:SQUADALA_PACK_KEPT_WHY' -ErrorAction SilentlyContinue }
            return
        }
        Remove-Item -LiteralPath 'Env:SQUADALA_PACK_KEPT_WHY' -ErrorAction SilentlyContinue
        $why = if ($script:SquadalaPackWhy) { $script:SquadalaPackWhy } else { 'no pack in place after the pack step (none made this start)' }
        $env:SQUADALA_PACK_WHY = $why
    } catch { }
}

# Waits for a make to end, its lines and the pack's line every 10 s on the way. $true when a new pack is in place.
function Wait-SquadalaPackMake($M) {
    if (-not $M) { return $false }
    while (Update-SquadalaPackMake $M) { Start-Sleep -Milliseconds 1000 }
    return [bool]$M.Ok
}

# Dot-sourced (longshot-install.ps1, tests): the functions only.
if ($MyInvocation.InvocationName -eq '.') { return }

# make-puppet-pack.cmd on a kit with Squadala's Longshot 4 program: the pack made again now into the Squadala profile.
if ($Squadala) {
    $ErrorActionPreference = 'Stop'
    $given = $Romfs   # (longshot-install.ps1 dot-sources this file again: its param block sets $Romfs anew)
    $kit = Split-Path -Parent $PSScriptRoot
    foreach ($f in 'coop-ini.ps1', 'kit-paths.ps1', 'longshot-find.ps1', 'longshot-install.ps1') { . (Join-Path $PSScriptRoot $f) }
    $sq = Get-SquadalaHome
    $profileDir = Join-Path $sq 'profile'
    $pj = Read-LongshotJson (Join-Path $profileDir 'profile.json')
    if (-not $pj) { Write-Host 'Squadala is not set up yet: start "Start Squadala.bat" (it makes the puppet pack too).'; exit 1 }
    if (Test-SquadalaGameRunning (Get-SquadalaPackPaths $sq $profileDir)) { Write-Host 'Squadala is running: close the game first (it reads the pack when it starts).'; exit 1 }
    $game = if ($given) { $given } else { Get-SquadalaProfileGame $profileDir $pj }
    if ($game -and (Test-Path -LiteralPath $game -PathType Leaf) -and -not (Test-SquadalaNupFile $game)) {
        Write-Host (Get-SquadalaNotNupWords $game) -ForegroundColor Yellow
        Write-Host $(if ($given) { 'Give that .nup instead.' } else { 'Start "Start Squadala.bat": it asks for your .nup and keeps it, then make the pack again.' }) -ForegroundColor Yellow
        exit 1
    }
    # (a stored path is checked before it is used: the start asks for a moved file and stores it, longshot-install.ps1
    # Resolve-SquadalaGame)
    if (-not $given -and (-not $game -or -not (Test-Path -LiteralPath $game))) {
        # (owner 12-10, 0.14.1: looked for on the PC first, and the one found is stored as the start stores it)
        $f = Find-SquadalaGameOnPc $kit $sq $game
        if ($f) { $game = $f; $w = Set-SquadalaProfileGame $profileDir $game; if ($w) { Write-Host $w -ForegroundColor Yellow } }
    }
    if (-not $game -or -not (Test-Path -LiteralPath $game)) {
        Write-Host "Your game file is not at $(if ($game) { $game } else { 'the place Squadala knows' }) any more: start ""Start Squadala.bat"" (it asks for the file and keeps its new place), then make the pack again." -ForegroundColor Yellow
        exit 1
    }
    $m = Start-SquadalaPackMake $kit $sq $profileDir $game -Force
    if ($m -and (Wait-SquadalaPackMake $m)) { Write-Host ''; Write-Host 'Done: the puppet pack is made. Start "Start Squadala.bat" to play.' -ForegroundColor Green; exit 0 }
    exit 1
}

# ---- The emulator kit (make-puppet-pack.cmd without Squadala's Longshot 4 program) ----------------------------------
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'kit-paths.ps1')
$kit = Split-Path -Parent $PSScriptRoot
$user = Join-Path $kit 'emulator\user'
$tool = Join-Path $kit 'tools\puppet_pack\build.py'
if (-not (Test-Path $tool)) { Write-Host "Not found: $tool"; exit 1 }

# A copied kit must write into its own load folder, not the first copy's.
$fixed = Repair-KitPaths $user
if ($fixed) { Write-Host "This kit was copied: pointed $($fixed -join ', ') at $user" }

# Python: the one in the kit, else the PC's own.
$python = $null
$bundled = Join-Path $kit 'python\python.exe'
if (Test-Path $bundled) { $python = @($bundled) }
elseif (Get-Command py.exe -ErrorAction SilentlyContinue) { $python = @('py.exe', '-3') }
elseif (Get-Command python.exe -ErrorAction SilentlyContinue) { $python = @('python.exe') }
if (-not $python) {
    Write-Host 'No Python found. Install Python 3 from python.org, then in a Command Prompt:'
    Write-Host '  py -m pip install zstandard numpy   (numpy: the character voices; without it they are silent)'
    exit 1
}
$exe = $python[0]; $pre = @($python | Select-Object -Skip 1)
# Windows PowerShell stops on a native program's error output under 'Stop'; this one
# is expected (no zstandard), so let it through.
$ErrorActionPreference = 'Continue'
& $exe @pre -c 'import zstandard' 2>$null
$ErrorActionPreference = 'Stop'
if ($LASTEXITCODE -ne 0) {
    Write-Host 'Python is missing the zstandard package. In a Command Prompt:'
    Write-Host "  $($python -join ' ') -m pip install zstandard"
    exit 1
}
# numpy only makes the character voices from your game's own clips (docs/puppet.md); the pack itself needs only
# zstandard (as in 0.11.12). Without numpy, try pip once (short time limit: an offline PC must not wait); else the
# pack is made anyway and those characters are silent (build.py: voices.silent(), never Link's clips, never a stop).
$ErrorActionPreference = 'Continue'
& $exe @pre -c 'import numpy' 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host 'Python is missing the numpy package (it makes the character voices). Trying pip ...'
    & $exe @pre -m pip install --user --disable-pip-version-check --retries 1 --timeout 15 numpy *>$null
    & $exe @pre -c 'import numpy' 2>$null
    if ($LASTEXITCODE -ne 0) {
        Write-Host 'numpy could not be installed: the pack is made, and Character Select''s characters are silent.'
        Write-Host "  For their voices, in a Command Prompt: $($python -join ' ') -m pip install numpy, then run make-puppet-pack.cmd again."
    }
}
$ErrorActionPreference = 'Stop'

# The game check: finds the game's .nup in the emulator's game list folders, else the
# emulator's RomFS dump, and says, one line per problem, what is wrong and what to do.
$check = Join-Path $kit 'tools\puppet_pack\dumpcheck.py'
function Test-Dump([string[]]$More) {
    $out = & $exe @pre -I $check --user-dir $user @More
    $code = $LASTEXITCODE
    $found = $null
    foreach ($line in $out) {
        if ($line -like 'romfs=*') { $found = $line.Substring(6) } else { Write-Host $line }
    }
    return @{ Code = $code; Romfs = $found }
}

if (-not $Romfs) {
    $r = Test-Dump @()
    if ($r.Code -eq 0) {
        $Romfs = $r.Romfs
        Write-Host "Found the game files: $Romfs"
    } else {
        # (owner 12-10, 0.14.1: the PC's usual places before the question, kit-paths.ps1 Find-KitGameNupAnswer)
        $nupCheck = {
            param($p)
            $ErrorActionPreference = 'Continue'
            $o = @(& $exe @pre -I $check --user-dir $user --romfs $p 2>&1 | ForEach-Object { "$_" })
            if ($LASTEXITCODE -eq 0) { return $true }
            return [string](($o | Where-Object { $_ -match '^\s*-\s' }) -join ' ')
        }
        $found = ''
        try { $found = Find-KitGameNupAnswer '' $kit $nupCheck } catch { }
        if ($found) { $Romfs = $found }
    }
    if (-not $Romfs) {
        Write-Host ''
        Write-Host "Type (or drag in here) your game's .nup file, or the folder of a RomFS dump (the one that holds Pack, Model, AS, RSDB and System); press Enter to stop."
        $answer = Read-Host 'Game .nup or romfs folder'
        if (-not $answer) { exit 1 }
        $Romfs = $answer.Trim().Trim('"')
    }
}
$r = Test-Dump @('--romfs', $Romfs)
if ($r.Code -ne 0) { Write-Host 'Fix it as above, then run make-puppet-pack.cmd again.'; exit 1 }
$Romfs = $r.Romfs

# The longest file it writes; Python (and the emulator) cannot use paths past 259
# characters unless Windows long paths are on.
$loadDir = Get-KitLoadDir $user
$longest = Join-Path $loadDir '0400486024DEC000\coop-puppet\romfs\System\Resource\ResourceSizeTable.Product.111.Nin_Ounce_NVN2.rsizetable.zs.tmp'
if ($longest.Length -gt 259) {
    Write-Host "The kit folder is too deep for Windows ($($longest.Length) characters in the longest path, 259 at most)."
    Write-Host 'Move the kit to a shorter folder, for example C:\Squadala, and run this again.'
    exit 1
}

Write-Host "Building the puppet packs into $loadDir ..."
# --enemy-forms: enemy forms are on from 0.13.2 (kit-paths.ps1 Get-KitPackArgs has it too).
# --voice-cache (row 490): the Character Select voices made once are kept in hookshot\voice-cache (no MANIFEST names it,
# so an update keeps it) and put back instead of made again.
& $exe @pre -I $tool --romfs $Romfs --user-dir $user --enemy-forms --voice-cache (Join-Path $kit 'hookshot\voice-cache')
if ($LASTEXITCODE -ne 0) { Write-Host "The pack build failed ($LASTEXITCODE)."; exit 1 }
Write-Host 'Done. Start Host.bat or Join.bat; the emulator log shows "LayeredFS patches applied" when it loads the game.'
