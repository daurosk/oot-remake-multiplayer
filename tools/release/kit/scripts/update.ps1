# Updates a co-op kit to the newest release, keeping everything of the player's.
#
# Update.bat runs this (make_kit_hookshot.ps1 puts this whole script inside Update.bat, so the one
# file also works dropped into an old kit that has no updater yet).
#
#   update.ps1 [-Kit <kit folder>] [-Yes]   update this kit (asks before it starts, unless -Yes)
#   update.ps1 -Check                       only say whether a newer release is out
#   update.ps1 -Status                      one line for play.ps1: "newer <version>", "unfinished",
#                                           "failed <why>" (no answer from GitHub) or nothing
#   update.ps1 -Launch                      update without asking, for play.ps1 when the player
#                                           said yes (exit code 3: updated, start the new kit);
#                                           this kit's own co-op server is stopped first
#   update.ps1 -Version v0.10.1             install that release instead of the newest (older ones too)
#   update.ps1 -Revert                      go back to the version this kit had before (Revert.bat)
#   update.ps1 -Tidy                        only point the player's shortcuts at the kit's start file (play.ps1 -NoUpdate;
#                                           -Status does it too): Update-KitStartLinks
#
# Going back (Revert.bat, -Revert, -Version with an older tag): every update keeps the kit's own files of
# the version it replaces in previous\<version>\ (the last 2; saves, keys, settings, logs and the built
# game are never in it), and -Revert puts the newest older one back (or a backup-<version>\ an older
# updater left, which holds the same files). This kit's updater (scripts\update.ps1, Update.bat,
# Revert.bat) stays the newer one, and stay-on-version.txt remembers the choice: the start no longer
# offers the version the player left, only a release newer than it (and then asks, auto_update = yes
# too). Update.bat goes forward again and forgets it.
#
# Every failure says why and how to update by hand (Get-KitManualSteps).
#
# play.ps1 (Host.bat, Join.bat, play.cmd) runs -Status on every start and, as coop-options.ini's
# auto_update says (ask, yes or no), -Launch; then it starts the new kit's own play.ps1.
#
# What it does: reads the kit's version from VERSION.txt, asks GitHub for the releases of
# daurosk/oot-remake-multiplayer (test builds count, drafts never) and takes the newest. If that
# is newer, it downloads the release's zip, checks it against the SHA-256 published beside it
# (Squadala-<version>-windows.sha256 from 0.14.0, so the updaters of 0.11.3-0.13.7 never take a kit they cannot install;
# Squadala-<version>-windows.zip.sha256 up to 0.13.8; oot-coop-<version>-windows.zip.sha256 up to v0.11.2,
# oot-coop-<version>.zip.sha256 before v0.11.0), unpacks it to a temp folder and copies the kit's own files
# over this kit. Every file it replaces is first copied to backup-<old version>\; if anything
# fails, those are put back and the new files removed. VERSION.txt is written last, and
# update-in-progress.txt marks an update that has started: an update that was stopped half way
# (window closed, power cut) is done again by the next run.
#
# The shader cache (emulator\user\cache\shader\) belongs to one emulator build: when the new
# release brings a different emulator\lichii.exe, it is moved to backup-<old version>\ too, so
# the new emulator starts with an empty cache (an old one can crash it). Same emulator: kept.
#
# Never touched: emulator\user\ (keys, firmware, saves, settings, coop.ini with your name and
# server, the puppet pack), logs\ and every file that is not part of the kit. backup-*\: only the newest 2 stay
# (Limit-KitBackups), as in previous\.
# coop-options.ini keeps your values; every key the new kit's coop-options.ini has and yours
# does not is appended with its comment, as the new kit has it (on or behind '#'). The merge
# is the NEW kit's own code (its scripts\update.ps1), so a key this updater does not know
# still arrives. The kit also carries scripts\coop-options.default.ini, and every run
# (-Status too, which play.ps1 runs on every start) adds missing keys from it: a kit an
# older updater left short gets them on its next start.
# Then, when this kit has scripts\verify_kit.ps1 and the GitHub CLI is logged in, the zip's
# release signature (attestation) is checked too; a zip that fails it is refused
# (verify_signature = no in coop-options.ini skips that check).
# No data about you is sent: one request for the release list and the two downloads (and, for
# the signature check, gh's lookup of the zip's attestation by its SHA-256).
#
# For tests: -Api (or the environment variable OOT_COOP_UPDATE_API, which play.ps1 passes on)
# names the release list (a URL or a local .json file) and the download addresses in it may
# be local files; -NoRun only loads the functions.
# OOT_COOP_VERIFY_NO_AUTH_CHECK=1 skips the 'gh auth status' step before the signature check.
param(
    [string]$Kit = '',
    [switch]$Yes,
    [switch]$Check,
    [switch]$Status,
    [switch]$Launch,
    [string]$Repo = 'daurosk/oot-remake-multiplayer',
    [string]$Api = '',
    [ValidatePattern('^(v?\d+\.\d+\.\d+(-[0-9A-Za-z.-]+)?)?$')][string]$Version = '',
    [switch]$Revert,
    [switch]$Tidy,
    [switch]$NoRun
)
if ($Version -and -not $Version.StartsWith('v')) { $Version = 'v' + $Version }

if (-not $Api -and $env:OOT_COOP_UPDATE_API) { $Api = $env:OOT_COOP_UPDATE_API }
if ($Launch) { $Yes = [switch]$true }
$UserAgent = 'oot-coop-updater'
$InProgress = 'update-in-progress.txt'
$Previous = 'previous'               # previous\<version>\: the kit's own files of the versions it had
$StayFile = 'stay-on-version.txt'    # the player went back: stay=<version>, left=<the newest they left>
$KeepPrevious = 2
# Not replaced when going back: the updater stays the newer one (it knows stay-on-version.txt; the old one would
# update straight back on the next start).
$UpdaterFiles = @('scripts\update.ps1', 'Update.bat', 'Revert.bat')
$KitPage = ''
$KitNewTag = ''
$KitFailHint = @()

# --- The kit's layout -------------------------------------------------------------------
# From 0.14.0 a kit folder ("top") holds Start Squadala.bat, Start Squadala Local Co-op.bat, collect-logs.cmd, Tools\
# (Update.bat, Revert.bat ...) and "Squadala files\" ("home": the kit's data root, what the whole kit folder held before:
# scripts\, VERSION.txt, MANIFEST.txt, coop-options.ini, logs\, previous\, backup-*\ ...; design-kit-cleanup). An older
# kit has all of it at the top (top = home). Here kit files are named top-relative (a clean MANIFEST.txt names them so
# too); VERSION.txt, MANIFEST.txt and the player's items are in home; update-in-progress.txt is at the top. Going to a
# clean kit, the new kit's scripts\kit-layout.ps1 tidies an old top into the clean one; going back to an old-layout
# version, this kit's runs it backwards (Invoke-KitSwitch).
$KitHomeName = 'Squadala files'
$KitToolsName = 'Tools'
$KitLayoutJournalName = 'layout-move.txt'

# The kit folder for a folder a kit file runs from: the top, Tools\ or home of a clean kit, or an old kit itself (also
# from its own tools\ folder). The same as kit-layout.ps1's (this file runs alone from a temp file; update_test.ps1
# checks the two match), so Update.bat is one file: at the top of any kit or in Tools\, -Kit "%~dp0." finds the kit.
function Resolve-KitTop([string]$Dir) {
    $d = [System.IO.Path]::GetFullPath($Dir).TrimEnd('\')
    if (Test-Path -LiteralPath (Join-Path $d "$KitHomeName\scripts\start.ps1")) { return $d }
    $parent = Split-Path -Parent $d
    $leaf = Split-Path -Leaf $d
    if ($parent -and $leaf -ieq $KitToolsName -and (Test-Path -LiteralPath (Join-Path $parent $KitHomeName) -PathType Container)) { return $parent }
    if ($parent -and $leaf -ieq $KitHomeName -and (Test-Path -LiteralPath (Join-Path $d 'scripts\start.ps1')) -and
        (Test-Path -LiteralPath (Join-Path $parent $KitToolsName) -PathType Container)) { return $parent }
    # (an old kit's own tools folder, the same name as Tools: the release Update.bat dropped in there finds its kit)
    if ($parent -and $leaf -ieq $KitToolsName -and (Test-Path -LiteralPath (Join-Path $parent 'scripts\start.ps1') -PathType Leaf)) { return $parent }
    return $d
}

# The kit folder this run is about: -Kit (Update.bat gives its own folder: the top, Tools\, or an old kit), else the kit
# of this scripts\ folder.
# An Update.bat that is not in a kit (player report fix-update-to-0143-failed-0144: the release's Update.bat "put in the
# folder" said "Update failed: ... is not a co-op kit"; Explorer's Extract All puts the kit in a Squadala-<version> folder
# inside the folder the player picked, and 0.14 keeps the game in %LOCALAPPDATA%\Squadala): the one kit Find-KitNear finds
# is the kit (the run says so and asks before it changes anything); none or several: Invoke-KitUpdate says which.
# Not for -Check, -Status or -Tidy (a start's own kit). Searched once per run.
$KitRunTopCache = @{}
$KitNearKits = @()
function Get-KitRunTop {
    $d = if ($Kit) { $Kit } else { Split-Path -Parent $PSScriptRoot }
    try { $top = Resolve-KitTop $d } catch { return $d }
    if ($Check -or $Status -or $Tidy) { return $top }
    if ($script:KitRunTopCache.ContainsKey($top)) { return $script:KitRunTopCache[$top] }
    $found = $top
    if (-not (Test-KitFolder $top) -and -not (Test-KitUnfinished $top)) {
        $script:KitNearKits = @(Find-KitNear $top)
        if ($script:KitNearKits.Count -eq 1) { $found = $script:KitNearKits[0] }
    }
    $script:KitRunTopCache[$top] = $found
    return $found
}

# The Squadala home (kit-paths.ps1 Get-KitV4Home, which this file cannot dot-source: it runs alone from a temp file):
# SQUADALA_HOME, else the folder %LOCALAPPDATA%\Squadala-home.txt names, else %LOCALAPPDATA%\Squadala; '' with neither.
function Get-KitSquadalaHome {
    if ($env:SQUADALA_HOME) { return $env:SQUADALA_HOME }
    if (-not $env:LOCALAPPDATA) { return '' }
    $p = Join-Path $env:LOCALAPPDATA 'Squadala-home.txt'
    if (Test-Path -LiteralPath $p -PathType Leaf) {
        $h = ''
        try { $h = ([System.IO.File]::ReadAllText($p)).Trim() } catch { }
        if ($h -and [System.IO.Path]::IsPathRooted($h)) { return $h }
    }
    return (Join-Path $env:LOCALAPPDATA 'Squadala')
}

# The kit folders (tops) for a folder that is no kit: the kits in its subfolders, two deep (the folder a zip was unzipped
# into: <it>\Squadala-<version>\), else the kits the Squadala home names (install.json "kit" and each version's
# squadala\coop-kit.txt: Start Squadala writes them at every start, so they name the kit played last). Full paths, each once.
function Find-KitNear([string]$Dir) {
    $sub = @()
    try {
        $d = [System.IO.Path]::GetFullPath($Dir).TrimEnd('\')
        # (not a whole drive: C:\ two deep is every program's folder)
        if ($d -and (Split-Path -Parent $d) -and (Test-Path -LiteralPath $d -PathType Container)) {
            foreach ($a in @(Get-ChildItem -LiteralPath $d -Directory -ErrorAction SilentlyContinue)) {
                $sub += $a.FullName
                $sub += @(Get-ChildItem -LiteralPath $a.FullName -Directory -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName })
            }
        }
    } catch { }
    $kits = @(Select-KitTops $sub)
    if ($kits.Count) { return $kits }
    $named = @()
    $sq = Get-KitSquadalaHome
    if ($sq -and (Test-Path -LiteralPath $sq -PathType Container)) {
        $vdirs = @(Get-ChildItem -LiteralPath $sq -Directory -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName })
        try {
            $j = [System.IO.File]::ReadAllText((Join-Path $sq 'install.json')) | ConvertFrom-Json
            if ($j.kit) { $named += [string]$j.kit }
            if ($j.version_dir) { $vdirs = @([string]$j.version_dir) + $vdirs }
        } catch { }
        foreach ($v in $vdirs) {
            $f = Join-Path $v 'squadala\coop-kit.txt'
            try { if (Test-Path -LiteralPath $f -PathType Leaf) { $named += ([System.IO.File]::ReadAllText($f)).Trim() } } catch { }
        }
    }
    return @(Select-KitTops $named)
}

# The kit folders among these folders (a kit's Tools\ or "Squadala files\" counts as its kit), each once, in order.
function Select-KitTops([string[]]$Dirs) {
    $seen = @{}
    $out = @()
    foreach ($x in @($Dirs)) {
        if (-not $x -or -not [System.IO.Path]::IsPathRooted($x)) { continue }
        try {
            if (-not (Test-Path -LiteralPath $x -PathType Container)) { continue }
            $t = Resolve-KitTop $x
            if ($seen.ContainsKey($t.ToLowerInvariant())) { continue }
            $seen[$t.ToLowerInvariant()] = $true
            if ((Test-KitFolder $t) -or (Test-KitUnfinished $t)) { $out += $t }
        } catch { }
    }
    return $out
}

# Home of a kit folder, an unpacked release or a kept version: "Squadala files\" when it holds the kit's scripts or its
# VERSION.txt, else the folder itself (an old layout).
function Get-KitHomeDir([string]$Top) {
    $h = Join-Path $Top $KitHomeName
    foreach ($f in 'VERSION.txt', 'scripts\start.ps1') { if (Test-Path -LiteralPath (Join-Path $h $f) -PathType Leaf) { return $h } }
    return $Top
}

function Test-KitClean([string]$Top) { return (Get-KitHomeDir $Top) -ne $Top }

# A path inside home ('coop-options.ini'), top-relative for that kit.
function Get-KitHomeRel([string]$Top, [string]$Rel) {
    if (Test-KitClean $Top) { return (Join-Path $KitHomeName $Rel) }
    return $Rel
}

# The updater's own files (not replaced when going back) where a kit of that layout has them.
function Get-KitUpdaterFiles([bool]$Clean) {
    if ($Clean) { return [string[]]@("$KitHomeName\scripts\update.ps1", "$KitToolsName\Update.bat", "$KitToolsName\Revert.bat") }
    return [string[]]$UpdaterFiles
}

# --- Versions ---------------------------------------------------------------------------

# 'v0.1.0-beta2' -> @{ Core = 0,1,0; Pre = 'beta2' }; $null when it is not a version.
function ConvertTo-KitVersion([string]$Text) {
    if ($Text -notmatch '^v?(\d+)\.(\d+)\.(\d+)(?:-([0-9A-Za-z.-]+))?$') { return $null }
    return @{ Core = @([int]$Matches[1], [int]$Matches[2], [int]$Matches[3]); Pre = [string]$Matches[4] }
}

# One part of a test-build name, compared as text and number runs: beta2 < beta10 < betab.
function Compare-KitPreRun([string]$A, [string]$B) {
    $ra = @([regex]::Matches($A, '\d+|\D+') | ForEach-Object { $_.Value })
    $rb = @([regex]::Matches($B, '\d+|\D+') | ForEach-Object { $_.Value })
    for ($i = 0; $i -lt [Math]::Min($ra.Count, $rb.Count); $i++) {
        $x = $ra[$i]; $y = $rb[$i]
        $nx = $x -match '^\d+$'; $ny = $y -match '^\d+$'
        if ($nx -and $ny) {
            $c = ([decimal]$x).CompareTo([decimal]$y)
        } elseif ($nx -ne $ny) {
            $c = if ($nx) { -1 } else { 1 }
        } else {
            $c = [string]::CompareOrdinal($x, $y)
        }
        if ($c -ne 0) { return [Math]::Sign($c) }
    }
    return [Math]::Sign($ra.Count - $rb.Count)
}

# -1, 0 or 1. A version with no test-build part is newer than its test builds
# (v0.1.0 > v0.1.0-beta2). Something that is not a version counts as the oldest.
function Compare-KitVersion([string]$A, [string]$B) {
    $va = ConvertTo-KitVersion $A
    $vb = ConvertTo-KitVersion $B
    if (-not $va -and -not $vb) { return 0 }
    if (-not $va) { return -1 }
    if (-not $vb) { return 1 }
    for ($i = 0; $i -lt 3; $i++) {
        if ($va.Core[$i] -ne $vb.Core[$i]) { return [Math]::Sign($va.Core[$i] - $vb.Core[$i]) }
    }
    if ($va.Pre -eq $vb.Pre) { return 0 }
    if (-not $va.Pre) { return 1 }
    if (-not $vb.Pre) { return -1 }
    $pa = $va.Pre.Split('.'); $pb = $vb.Pre.Split('.')
    for ($i = 0; $i -lt [Math]::Min($pa.Count, $pb.Count); $i++) {
        $c = Compare-KitPreRun $pa[$i] $pb[$i]
        if ($c -ne 0) { return $c }
    }
    return [Math]::Sign($pa.Count - $pb.Count)
}

# The release this kit was made from, from the first line of VERSION.txt
# ("kit: Squadala-v0.11.3 (release v0.11.3)", "kit: oot-coop-..." up to v0.11.2); '' for a kit that is no release.
# (a clean kit's VERSION.txt is in its home, an old kit's at its top; a kit half way to the clean layout has the old one
# at the top until the new one is written)
function Get-KitVersion([string]$KitDir) {
    foreach ($d in (Join-Path $KitDir $KitHomeName), $KitDir) {
        $file = Join-Path $d 'VERSION.txt'
        if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { continue }
        foreach ($line in [System.IO.File]::ReadAllLines($file)) {
            if ($line -match '\(release ([^)]+)\)') { return $Matches[1] }
            if ($line -match '^kit: (?:Squadala|oot-coop)-(v\d[^ ]*)') { return $Matches[1] }
        }
        return ''
    }
    return ''
}

# True when an update of this kit started and did not finish.
# (at the top; an older updater of an old kit wrote it there too, which is the same place)
function Get-KitMarkerFile([string]$KitDir) {
    foreach ($d in $KitDir, (Join-Path $KitDir $KitHomeName)) {
        $f = Join-Path $d $InProgress
        if (Test-Path -LiteralPath $f -PathType Leaf) { return $f }
    }
    return ''
}

function Test-KitUnfinished([string]$KitDir) {
    return [bool](Get-KitMarkerFile $KitDir)
}

# The marker: at the top, true at every step of an update (R2 item 2): a launcher and an Update.bat exist all the way.
function Write-KitMarker([string]$KitDir, [string]$From, [string]$To, [bool]$Back) {
    $fromText = if ($From) { "from $From " } else { '' }
    $text = if ($Back) { "This kit was going back $($fromText)to $To (Revert.bat or Update.bat -Version). Run Revert.bat (in this folder or in Tools) again to finish it." }
            else { "Update.bat was updating this kit $($fromText)to $To. Run Start Squadala.bat or Update.bat (in this folder or in Tools) again to finish it." }
    [System.IO.File]::WriteAllText((Join-Path $KitDir $InProgress), $text + "`r`n")
}

# A stopped going back (Write-KitMarker -Back): @{ From; To }, else $null.
function Get-KitMarkerBack([string]$KitDir) {
    $file = Get-KitMarkerFile $KitDir
    if (-not $file) { return $null }
    $text = [System.IO.File]::ReadAllText($file)
    if ($text -notmatch '^This kit was going back (?:from (\S+) )?to (v\d[0-9A-Za-z.-]*) \(' -or -not (ConvertTo-KitVersion $Matches[2])) { return $null }
    return @{ From = $(if ($Matches[1] -and (ConvertTo-KitVersion $Matches[1])) { $Matches[1] } else { '' }); To = $Matches[2] }
}

# The version a stopped update started from, from update-in-progress.txt ("... this kit from
# v0.1.0-beta4.1 to ..."); '' when there is no marker or it does not say (older updaters).
# VERSION.txt may already be the new one then, so the backup is named after this one.
function Get-KitUnfinishedFrom([string]$KitDir) {
    $file = Get-KitMarkerFile $KitDir
    if (-not $file) { return '' }
    $text = [System.IO.File]::ReadAllText($file)
    if ($text -match '\bfrom (v\d[0-9A-Za-z.-]*) to ' -and (ConvertTo-KitVersion $Matches[1])) { return $Matches[1] }
    return ''
}

# Shader caches an earlier update moved into a backup-*\ folder of the kit (full paths).
function Get-KitBackedUpShaders([string]$KitDir) {
    $KitDir = Get-KitHomeDir $KitDir
    return @(Get-ChildItem -LiteralPath $KitDir -Directory -Filter 'backup-*' -Force -ErrorAction SilentlyContinue |
        ForEach-Object { Join-Path $_.FullName $ShaderCache } | Where-Object { Test-Path -LiteralPath $_ -PathType Container })
}

# One line for a failure: the error's first line, and what a refusal from GitHub means.
function Get-KitErrorText($Err) {
    $text = [string]$Err
    if ($Err -is [System.Management.Automation.ErrorRecord] -and $Err.Exception) { $text = $Err.Exception.Message }
    $text = ($text -split "`r?`n" | Where-Object { $_.Trim() } | Select-Object -First 1)
    if (-not $text) { $text = 'unknown error' }
    $text = $text.Trim()
    if ($text -match '\b403\b|rate limit') {
        $text = "GitHub turned the request away ($text); it allows 60 checks an hour from one internet address: try again later"
    }
    if ($text.Length -gt 200) { $text = $text.Substring(0, 200) + '...' }
    return $text
}

# How to update by hand, for every failure message (player report fix-update-to-0143-failed-0144: the steps named an
# emulator kit's emulator\user, which a Squadala kit has not, and the player could not follow them). A Squadala kit from
# 0.14 keeps the game, saves and settings in the Squadala home, and a new kit's start takes a 0.13 kit's game and saves
# (longshot-install.ps1, "An earlier kit's game"): a new kit folder is the whole update.
function Get-KitManualSteps([string]$Page, [string]$Tag = '') {
    $where = if ($Page -and $Page -match '^https://') { $Page } else { "https://github.com/$Repo/releases" }
    $zip = if ($Tag -and (Test-KitSafeVersion $Tag)) { "Squadala-$Tag-windows.zip" } else { 'Squadala-<newest version>-windows.zip' }
    return [string[]]@(
        'To update by hand (your game, saves and settings are kept):',
        '  1. Close Squadala: the game and its other windows.',
        "  2. Download $zip (only that file) from",
        "     $where",
        '  3. Right-click the downloaded zip, "Extract All...", and extract it to a NEW folder with a short',
        '     path, such as C:\Squadala-new (not into your old kit folder).',
        '  4. Open the new folder (and the Squadala-... folder in it, if there is one) and double-click',
        '     "Start Squadala.bat". It finds your game, saves and settings by itself: from 0.14 they are in',
        '     %LOCALAPPDATA%\Squadala, not in the kit folder (a 0.13 kit: keep the old folder until the new one works).',
        '  5. Only if you changed coop-options.ini: copy it from your old kit (its "Squadala files" folder,',
        '     or the kit folder itself before 0.14) into the new "Squadala files" folder.',
        '  6. Play from the new folder from now on. Delete the old kit folder once the new one works',
        '     (an emulator kit with Host.bat / Join.bat: keep its emulator\user folder, your emulator saves).')
}

# --- Releases ---------------------------------------------------------------------------

function Read-KitReleaseList([string]$Source) {
    if ($Source -notmatch '^https?://') {
        return [System.IO.File]::ReadAllText($Source) | ConvertFrom-Json
    }
    # Windows PowerShell 5.1 does not offer TLS 1.2 unless asked; GitHub needs it.
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    $timeout = if ($Check -or $Status) { 5 } else { 30 }
    return Invoke-RestMethod -Uri $Source -UserAgent $UserAgent -TimeoutSec $timeout -Headers @{ Accept = 'application/vnd.github+json' }
}

# The Windows kit zip of a release and its .sha256: Squadala-<tag>-windows.zip from v0.11.3 on,
# oot-coop-<tag>-windows.zip from v0.11.0 to v0.11.2, else oot-coop-<tag>.zip (every release before, and the same
# file again in later ones, for the older kits: up to v0.10.1 their updater knows only that name, and from v0.11.3
# it is the one the v0.11.0 to v0.11.2 updaters find). @(zip asset, sha256 asset) or $null.
# The checksum is <zip>.sha256, or Squadala-<tag>-windows.sha256 from 0.14.0 on (design-kit-cleanup Q1: the updaters of
# 0.11.3-0.13.7 pick a release only by <zip>.sha256 and cannot install a clean kit, so they never see 0.14.0 and take the
# 0.13.8 bridge instead; every updater from 0.13.8 takes both names).
function Get-KitReleaseZip($Release, [string]$Tag) {
    foreach ($n in "Squadala-$Tag-windows.zip", "oot-coop-$Tag-windows.zip", "oot-coop-$Tag.zip") {
        $zip = @($Release.assets) | Where-Object { $_.name -eq $n } | Select-Object -First 1
        $sums = @("$n.sha256")
        if ($n -like 'Squadala-*-windows.zip') { $sums += "Squadala-$Tag-windows.sha256" }
        $sum = @($Release.assets) | Where-Object { $sums -contains $_.name } | Select-Object -First 1
        if ($zip -and $sum) { return @($zip, $sum) }
    }
    return $null
}

# The newest release that has a Windows kit zip and its .sha256 beside it; drafts never.
function Select-KitRelease($Releases) {
    $best = $null
    foreach ($r in @($Releases)) {
        if ($r.draft) { continue }
        $tag = [string]$r.tag_name
        if (-not (ConvertTo-KitVersion $tag)) { continue }
        $pair = Get-KitReleaseZip $r $tag
        if (-not $pair) { continue }
        $zip = $pair[0]; $sum = $pair[1]
        if (-not $best -or (Compare-KitVersion $tag $best.Tag) -gt 0) {
            $best = @{ Tag = $tag; Zip = [string]$zip.browser_download_url; Sum = [string]$sum.browser_download_url;
                       Size = [long]$zip.size; Page = [string]$r.html_url; Assets = @($r.assets) }
        }
    }
    return $best
}

# True for a download address of this repository's own releases. Outside tests nothing else
# is fetched, so an odd address in the list can never make the updater read a local or
# network path.
function Test-KitDownloadUrl([string]$Url, [string]$RepoName) {
    $prefix = "https://github.com/$RepoName/releases/download/"
    return $Url.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase) -and $Url -notmatch '[\\]|/\.\.?(/|$)'
}

function Get-KitDownload([string]$From, [string]$To) {
    if ($From -notmatch '^https?://') { Copy-Item -LiteralPath $From -Destination $To; return }
    $old = $ProgressPreference
    $ProgressPreference = 'SilentlyContinue'   # the progress bar makes 5.1's download very slow
    try { Invoke-WebRequest -Uri $From -OutFile $To -UserAgent $UserAgent -UseBasicParsing -TimeoutSec 600 }
    finally { $ProgressPreference = $old }
}

# The hash in a .sha256 file ("<64 hex>  name" or only the hash).
function Read-KitSha256([string]$File) {
    $text = [System.IO.File]::ReadAllText($File)
    if ($text -notmatch '(?i)\b([0-9a-f]{64})\b') { throw "No SHA-256 in $File." }
    return $Matches[1].ToLowerInvariant()
}

# --- The changed-files update (design-build-seconds-0144 3.11, row bs-13) ----------------
# A release may carry, beside the whole zip, Squadala-<tag>-windows-from-<prev>.zip and its .sha256
# (make_update_delta.ps1): FILES.sha256 (every file of the whole kit with its SHA-256) and only the files that changed
# since <prev>. A clean kit of exactly <prev>, going forward with no unfinished update, takes it: the whole new kit is
# made in TEMP from it and this kit's identical files, every file is checked against FILES.sha256, and it is installed
# as an unpacked whole zip is (backup, put back on failure, VERSION.txt last, the player's files never touched); the
# files proved identical stay in place. Anything else (no such asset, a kit file the player changed, a damaged download,
# a signature that does not check) takes the whole zip, as before.
# The undo: update_changed_files = no in coop-options.ini (or OOT_COOP_UPDATE_WHOLE=1): always the whole zip.
function Get-KitUpdateChanged([string]$KitDir) {
    if ($env:OOT_COOP_UPDATE_WHOLE -eq '1') { return $false }
    $file = Join-Path (Get-KitHomeDir $KitDir) 'coop-options.ini'
    if (Test-Path -LiteralPath $file) {
        foreach ($line in [System.IO.File]::ReadAllLines($file)) {
            if ($line -match '^\s*update_changed_files\s*=\s*no\s*$') { return $false }
        }
    }
    return $true
}

# The changed-files zip of $Release (as Select-KitRelease gives it) for a kit of version $From: @{ Zip; Sum; Size }, or
# $null when the release has none for it.
function Get-KitReleaseDelta($Release, [string]$From) {
    if (-not $Release -or -not $From -or -not $Release.Assets) { return $null }
    $n = "Squadala-$($Release.Tag)-windows-from-$From"
    $zip = @($Release.Assets) | Where-Object { $_.name -eq "$n.zip" } | Select-Object -First 1
    $sum = @($Release.Assets) | Where-Object { $_.name -eq "$n.sha256" } | Select-Object -First 1
    if (-not $zip -or -not $sum) { return $null }
    return @{ Zip = [string]$zip.browser_download_url; Sum = [string]$sum.browser_download_url; Size = [long]$zip.size }
}

# (.NET, not Get-FileHash: the cmdlet costs about 15 ms a file, and a kit has hundreds)
$KitSha = [System.Security.Cryptography.SHA256]::Create()
function Get-KitSha([string]$Path) {
    $s = [System.IO.File]::OpenRead($Path)
    try { return ([BitConverter]::ToString($KitSha.ComputeHash($s)) -replace '-', '').ToLowerInvariant() } finally { $s.Dispose() }
}

# Copies a file, making its folder first (each folder once per $Made); File.Copy, not Copy-Item: the cmdlet costs about
# 15 ms a file. Overwrites, keeps the file's time and attributes, as Copy-Item -Force does.
function Copy-KitPlain([string]$From, [string]$To, [hashtable]$Made) {
    $dir = [System.IO.Path]::GetDirectoryName($To)
    if (-not $Made.ContainsKey($dir)) { [void][System.IO.Directory]::CreateDirectory($dir); $Made[$dir] = $true }
    [System.IO.File]::Copy($From, $To, $true)
}

# FILES.sha256 of a changed-files zip: @{ From; To; Files (top-relative path with '\' -> SHA-256) }. Throws on a bad list.
function Read-KitFileList([string]$File) {
    $lines = [System.IO.File]::ReadAllLines($File)
    if (-not $lines.Count -or $lines[0] -notmatch '^# from (\S+) to (\S+)\s*$') { throw 'its file list has no "# from <version> to <version>" line' }
    $out = @{ From = $Matches[1]; To = $Matches[2]; Files = [ordered]@{} }
    foreach ($l in @($lines | Select-Object -Skip 1)) {
        if (-not $l.Trim()) { continue }
        if ($l -notmatch '^([0-9a-f]{64})  (.+)$') { throw "its file list has a bad line: $l" }
        $rel = $Matches[2].Replace('/', '\')
        $h = $Matches[1]
        if (-not (Test-KitRelativePath $rel)) { throw "its file list names a path outside the kit: $rel" }
        $out.Files[$rel] = $h
    }
    return $out
}

# The whole new kit from an unpacked changed-files zip ($Delta: FILES.sha256 and the kit's top folder) and this kit
# ($KitDir), in $Out: @{ Kit = its top folder; Same = the files taken from this kit (top-relative) }. Every file of the
# result is the one FILES.sha256 names; throws why not.
function New-KitFromDelta([string]$KitDir, [string]$Delta, [string]$From, [string]$To, [string]$Out) {
    $list = Read-KitFileList (Join-Path $Delta 'FILES.sha256')
    if ($list.From -ne $From -or $list.To -ne $To) { throw "it is from $($list.From) to $($list.To), not from $From to $To" }
    $tops = @(Get-ChildItem -LiteralPath $Delta -Directory -Force)
    if ($tops.Count -ne 1) { throw 'it holds no kit folder' }
    $new = Join-Path $Out $tops[0].Name
    Move-Item -LiteralPath $tops[0].FullName -Destination $new
    $have = @{}
    foreach ($f in @(Get-KitFiles $new)) {
        if (-not $list.Files.Contains($f)) { throw "it has a file its list does not name: $f" }
        if ((Get-KitSha ([System.IO.Path]::Combine($new, $f))) -ne $list.Files[$f]) { throw "its $f is not the one its list names" }
        $have[$f.ToLowerInvariant()] = $true
    }
    $same = New-Object System.Collections.Generic.List[string]
    $made = @{}
    foreach ($rel in @($list.Files.Keys)) {
        if ($have.ContainsKey($rel.ToLowerInvariant())) { continue }
        if (Test-KitPlayerPath $rel) { continue }   # (never installed: the player's own stays)
        # (.NET paths, no cmdlets: this loop runs for every unchanged file, a few hundred)
        $mineFile = [System.IO.Path]::Combine($KitDir, $rel)
        if (-not [System.IO.File]::Exists($mineFile)) { throw "this kit has no $rel" }
        if ((Get-KitSha $mineFile) -ne $list.Files[$rel]) { throw "this kit's $rel is not its $From file" }
        Copy-KitPlain $mineFile ([System.IO.Path]::Combine($new, $rel)) $made
        $same.Add($rel)
    }
    return @{ Kit = $new; Same = [string[]]$same.ToArray() }
}

# A zip unpacked into $Dest with .NET's ZipFile only (fix-kit-no-tar-exe-0144: a PC without System32\tar.exe, removed or
# an edition without it, threw 'not recognized' at the start and made no puppet pack; .NET's zip is on every PC, so every
# PC gets the same result). -Member: only the entries under that folder ('a/b'); -Strip: the first n parts of each name
# dropped (tar's --strip-components). '/' and '\' names alike (Compress-Archive writes '\'). An entry that would land
# outside $Dest ('..', a drive, a rooted name) fails the whole unpack before anything is written. $Dest must be a fresh
# folder (absent or empty): files of the zip overwrite only each other there. Returns '' or why.
# (kit-paths.ps1's own, copied: this file runs alone; kit_zip_test.ps1 keeps the two the same)
function Get-KitZipError($Err) {
    $x = $Err.Exception
    while ($x.InnerException) { $x = $x.InnerException }
    return "$($x.Message)".Trim()
}

function Expand-KitZip([string]$Zip, [string]$Dest, [string]$Member = '', [int]$Strip = 0) {
    try { Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem -ErrorAction Stop } catch { return "this PC has no .NET zip ($($_.Exception.Message))" }
    if ((Test-Path -LiteralPath $Dest) -and @(Get-ChildItem -LiteralPath $Dest -Force -ErrorAction SilentlyContinue).Count) { return "$Dest is not empty" }
    $root = [System.IO.Path]::GetFullPath($Dest).TrimEnd('\') + '\'
    $m = $Member.Replace('\', '/').Trim('/')
    try { $z = [System.IO.Compression.ZipFile]::OpenRead($Zip) } catch { return "$(Split-Path -Leaf $Zip) is not a readable zip ($(Get-KitZipError $_))" }
    try {
        $todo = New-Object System.Collections.Generic.List[object]
        foreach ($e in $z.Entries) {
            $name = $e.FullName.Replace('\', '/')
            if ($m -and $name -ne $m -and -not $name.StartsWith("$m/", [StringComparison]::OrdinalIgnoreCase)) { continue }
            if ($name.StartsWith('/') -or $name -match '(^|/)\.\.(/|$)|:') { return "$(Split-Path -Leaf $Zip) has an entry outside its folder ($($e.FullName))" }
            $parts = @($name.Split('/') | Where-Object { $_ -ne '' -and $_ -ne '.' })
            if ($parts.Count -le $Strip) { continue }
            $rel = ($parts[$Strip..($parts.Count - 1)]) -join '\'
            $full = [System.IO.Path]::GetFullPath((Join-Path $root $rel))
            if (-not $full.StartsWith($root, [StringComparison]::OrdinalIgnoreCase)) { return "$(Split-Path -Leaf $Zip) has an entry outside its folder ($($e.FullName))" }
            $todo.Add(@($e, $full, $name.EndsWith('/')))
        }
        if ($m -and -not $todo.Count) { return "$(Split-Path -Leaf $Zip) has no $m/" }
        New-Item -ItemType Directory -Force -Path $root | Out-Null
        foreach ($t in $todo) {
            if ($t[2]) { [void][System.IO.Directory]::CreateDirectory($t[1]); continue }
            [void][System.IO.Directory]::CreateDirectory([System.IO.Path]::GetDirectoryName($t[1]))
            [System.IO.Compression.ZipFileExtensions]::ExtractToFile($t[0], $t[1], $true)
        }
        return ''
    } catch {
        return "unpacking $(Split-Path -Leaf $Zip) failed ($(Get-KitZipError $_))"
    } finally { $z.Dispose() }
}

# Downloads and checks the changed-files zip ($Delta, Get-KitReleaseDelta: SHA-256, then the signature as for the whole
# zip) and makes the whole new kit from it under $Work (New-KitFromDelta). Throws why it cannot.
function Get-KitDeltaKit([string]$KitDir, $Delta, [string]$From, [string]$To, [string]$Work) {
    $zip = Join-Path $Work "changed-$To.zip"
    Get-KitDownload $Delta.Sum "$zip.sha256"
    Get-KitDownload $Delta.Zip $zip
    $want = Read-KitSha256 "$zip.sha256"
    $got = Get-KitSha $zip
    if ($got -ne $want) { throw "the download is damaged (SHA-256 $got, the release says $want)" }
    Write-Host "SHA-256 checked: $got"
    # (the signature is checked beside the unpacking and the file checks; its answer is waited for before the kit is used)
    $sig = Start-KitSignature $KitDir $zip
    try {
        $d = Join-Path $Work 'changed'
        New-Item -ItemType Directory -Force -Path $d | Out-Null
        $uz = Expand-KitZip $zip $d
        if ($uz) { throw "it does not unpack ($uz)" }
        $k = Join-Path $Work 'changed-kit'
        New-Item -ItemType Directory -Force -Path $k | Out-Null
        $made = New-KitFromDelta $KitDir $d $From $To $k
    } catch { Stop-KitSignature $sig; throw }
    if ((Wait-KitSignature $sig) -eq 'good') { Write-Host 'Signature checked: signed by this project''s release workflow.' }
    return $made
}

# --- What belongs to the player ---------------------------------------------------------

# True for a kit-relative path the updater never writes or removes.
# A clean kit's paths are the same inside "Squadala files\" (top-relative, as its MANIFEST.txt names them); the tidy-up's
# journal and leftovers\ (kit-layout.ps1) and the marker are never the kit's either.
function Test-KitPlayerPath([string]$Rel) {
    $p = $Rel.Replace('/', '\').TrimStart('\')
    if ($p.StartsWith("$KitHomeName\", [StringComparison]::OrdinalIgnoreCase)) { $p = $p.Substring($KitHomeName.Length + 1) }
    if ($p -ieq 'coop-options.ini') { return $true }            # merged, never replaced
    if ($p -ieq 'launcher-ok.txt') { return $true }             # Squadala.exe ran on this PC (Test-KitLauncherOk)
    if ($p -ieq $KitLayoutJournalName -or $p.StartsWith('leftovers\', [StringComparison]::OrdinalIgnoreCase) -or $p -ieq $InProgress) { return $true }
    foreach ($dir in 'emulator\user\', 'logs\') {
        if ($p.StartsWith($dir, [StringComparison]::OrdinalIgnoreCase)) { return $true }
    }
    if ($p -match '^(?i)backup-[^\\]+\\') { return $true }
    if ($p.StartsWith($Previous + '\', [StringComparison]::OrdinalIgnoreCase) -or $p -ieq $StayFile) { return $true }
    return $false
}

# True for a plain path inside the kit: not rooted, no drive, no '.' or '..' part. A line of
# an old MANIFEST.txt that is not one is never acted on.
function Test-KitRelativePath([string]$Rel) {
    if (-not $Rel -or $Rel.Contains(':') -or [System.IO.Path]::IsPathRooted($Rel)) { return $false }
    foreach ($part in $Rel.Replace('/', '\').Split('\')) {
        if ($part -eq '' -or $part -eq '.' -or $part -eq '..') { return $false }
    }
    return $true
}

# Files of a kit folder, as kit-relative paths.
function Get-KitFiles([string]$Dir) {
    $root = [System.IO.Path]::GetFullPath($Dir).TrimEnd('\') + '\'
    return @(Get-ChildItem -LiteralPath $Dir -Recurse -File -Force | ForEach-Object { $_.FullName.Substring($root.Length) })
}

# VERSION.txt or MANIFEST.txt of the kit (at the top of an old one, in home of a clean one).
function Test-KitInstallLast([string]$Rel) {
    $p = $Rel.TrimStart('\')
    if ($p.StartsWith("$KitHomeName\", [StringComparison]::OrdinalIgnoreCase)) { $p = $p.Substring($KitHomeName.Length + 1) }
    return $p -in 'MANIFEST.txt', 'VERSION.txt'
}

# 0: a file inside a folder (home, or scripts\ ... of an old kit), 1: Tools\ of a clean kit, 2: a file at the top (the
# launchers). $Clean: the files are a clean kit's (an old kit's tools\ is a folder like any other).
function Get-KitInstallGroup([string]$Rel, [bool]$Clean) {
    if ($Clean -and $Rel.StartsWith("$KitToolsName\", [StringComparison]::OrdinalIgnoreCase)) { return 1 }
    if ($Rel.Contains('\')) { return 0 }
    return 2
}

# The order files are written in (stop-safe, design-kit-cleanup R2 item 2): the files inside folders (home), Tools\,
# the top files (the launchers), then MANIFEST.txt and VERSION.txt last, so a kit whose update stopped half way never
# says it is the new version, and a launcher is written after the scripts it calls.
function Get-KitInstallOrder([string[]]$Files) {
    $clean = [bool]@($Files | Where-Object { $_.StartsWith("$KitHomeName\", [StringComparison]::OrdinalIgnoreCase) }).Count
    $out = New-Object System.Collections.Generic.List[string]
    foreach ($g in 0, 1, 2) { foreach ($f in $Files) { if (-not (Test-KitInstallLast $f) -and (Get-KitInstallGroup $f $clean) -eq $g) { $out.Add($f) } } }
    foreach ($n in 'MANIFEST.txt', 'VERSION.txt') { foreach ($f in $Files) { if ((Test-KitInstallLast $f) -and (Split-Path -Leaf $f) -ieq $n) { $out.Add($f) } } }
    return [string[]]$out.ToArray()
}

# The key names a coop-options.ini mentions, set or behind a '#' ('name =' or 'name='):
# every key, not a list of known ones, so a key a later kit adds is never missed (an older
# updater knew only some names and so never added server_allow).
$OptionName = '([A-Za-z_][A-Za-z0-9_]*)'
function Get-KitOptionNames([string[]]$Lines) {
    $names = @{}
    foreach ($l in $Lines) {
        if ($l -match ('^\s*[#;]?\s*' + $OptionName + '\s*=')) { $names[$Matches[1]] = $true }
    }
    return $names
}

# coop-options.ini's auto_update: 'ask' (the default, also for a value it does not know),
# 'yes' or 'no'.
function Get-KitAutoUpdate([string]$KitDir) {
    $file = Join-Path (Get-KitHomeDir $KitDir) 'coop-options.ini'
    if (Test-Path -LiteralPath $file) {
        foreach ($line in [System.IO.File]::ReadAllLines($file)) {
            if ($line -match '^\s*auto_update\s*=\s*(ask|yes|no)\s*$') { return $Matches[1].ToLowerInvariant() }
        }
    }
    return 'ask'
}

# The player's coop-options.ini lines with every key the new template names and the
# player's file does not, appended as the template has it (on, or behind '#') with the
# template's comment above it. The player's own lines stay as they are; nothing is dropped.
# One-time changes of a player's own line (row 309, B #185: the owner wants everything on): when the new template
# names the marker 'options_migrated = 0121' and the player's file does not have it yet, a 'pvp = off' line (the
# old template's default, PvP being off before 0.13.0) becomes 'pvp = on', once; the template's marker line is then
# added like any new key, so a player who turns PvP off afterwards stays off. The native player the same way, once
# (0.13.2, row 438: 0.13.0/0.13.1 forced it off with the 'options_migrated_native = 0130' marker; carrying players
# needs it on, and native-veto (patch 0069) fixed the talk/chest failure): when the new template names
# 'options_native_on = 0132' and the player's file does not have it yet, a 'LICHII_COOP_NATIVE_PLAYER=0' / '=off'
# line becomes '=1', once; the marker is then added like any new key, so a player who turns it off afterwards stays
# off. A kit without the line gets the template's '=1'. The old 0130 marker line stays in the player's file (unused).
function Merge-KitOptions([string[]]$Mine, [string[]]$New, [string]$Version) {
    $have = Get-KitOptionNames $Mine
    $out = New-Object System.Collections.Generic.List[string]
    $marker = '^\s*options_migrated\s*=\s*0121\s*$'   # (a literal: a newer kit's copy of this function runs dot-sourced)
    $migrate = @($New | Where-Object { $_ -match $marker }).Count -gt 0 -and -not @($Mine | Where-Object { $_ -match $marker }).Count
    $markerN = '^\s*options_native_on\s*=\s*0132\s*$'   # (a literal, as $marker)
    $migrateN = @($New | Where-Object { $_ -match $markerN }).Count -gt 0 -and -not @($Mine | Where-Object { $_ -match $markerN }).Count
    foreach ($l in $Mine) {
        if ($migrate -and $l -match '^\s*pvp\s*=\s*off\s*$') { $out.Add('pvp = on'); continue }
        if ($migrateN -and $l -match '^\s*LICHII_COOP_NATIVE_PLAYER\s*=\s*(0|off)\s*$') { $out.Add('LICHII_COOP_NATIVE_PLAYER=1'); continue }
        $out.Add($l)
    }
    $added = New-Object System.Collections.Generic.List[string]
    $comment = New-Object System.Collections.Generic.List[string]
    foreach ($l in $New) {
        $t = $l.Trim()
        if ($t -match ('^[#;]?\s*' + $OptionName + '\s*=')) {
            $name = $Matches[1]
            if (-not $have.ContainsKey($name)) {
                foreach ($c in $comment) { $added.Add($c) }
                $added.Add($t)
                $have[$name] = $true
            }
        } elseif ($t.StartsWith('#') -and -not $t.StartsWith('# ---')) {
            $comment.Add($t)
            continue
        }
        $comment.Clear()
    }
    if ($added.Count) {
        while ($out.Count -and -not $out[$out.Count - 1].Trim()) { $out.RemoveAt($out.Count - 1) }
        $out.Add('')
        $out.Add("# --- Added by Update.bat ($Version): keys new in this version, as a new kit has them. A line with '#' in front is off. ---")
        foreach ($a in $added) { $out.Add($a) }
    }
    return ,([string[]]$out.ToArray())
}

# The merge as the new kit does it: its own scripts\update.ps1 is loaded (only its functions)
# and its Merge-KitOptions used, so keys and rules this older updater does not know still
# reach the player's file. When it has none or fails: this one's.
function Merge-KitOptionsWith([string]$NewKit, [string[]]$Mine, [string[]]$New, [string]$Version) {
    $newer = Join-Path (Get-KitHomeDir $NewKit) 'scripts\update.ps1'
    if ($NewKit -and (Test-Path -LiteralPath $newer)) {
        try {
            $r = & {
                param($f, $a, $b, $v)
                . $f -NoRun
                Merge-KitOptions $a $b $v
            } $newer $Mine $New $Version
            $r = [string[]]@($r)
            # Never fewer lines than the player had: a merge that drops one is not used.
            if ($r.Count -ge $Mine.Count) { return ,$r }
        } catch { }
    }
    return ,(Merge-KitOptions $Mine $New $Version)
}

# The kit's own copy of the options a fresh kit has (make_kit_hookshot.ps1).
$OptionsDefault = 'scripts\coop-options.default.ini'

# Adds to the kit's coop-options.ini every key scripts\coop-options.default.ini has and it
# does not (a kit an older updater left short); writes a coop-options.ini when there is none.
# True when it changed the file. Never throws.
function Update-KitOptions([string]$KitDir) {
    try {
        $KitDir = Get-KitHomeDir $KitDir
        $tmpl = Join-Path $KitDir $OptionsDefault
        $mine = Join-Path $KitDir 'coop-options.ini'
        if (-not (Test-Path -LiteralPath $tmpl)) { return $false }
        if (-not (Test-Path -LiteralPath $mine)) { Copy-Item -LiteralPath $tmpl -Destination $mine; return $true }
        $lines = [System.IO.File]::ReadAllLines($mine)
        $v = Get-KitVersion $KitDir
        $merged = Merge-KitOptions $lines ([System.IO.File]::ReadAllLines($tmpl)) $(if ($v) { $v } else { 'this kit' })
        if ($merged.Count -eq $lines.Count) { return $false }
        # Written aside and moved over: -Status can be stopped at any moment, and a
        # cut coop-options.ini would lose the player's settings.
        $part = "$mine.part"
        [System.IO.File]::WriteAllLines($part, $merged)
        Move-Item -LiteralPath $part -Destination $mine -Force
        return $true
    } catch { return $false }
}

# --- Installing -------------------------------------------------------------------------

# coop-options.ini's verify_signature: 'no' skips the signature check, anything else is 'auto'.
function Get-KitVerifySignature([string]$KitDir) {
    $KitDir = Get-KitHomeDir $KitDir
    $file = Join-Path $KitDir 'coop-options.ini'
    if (Test-Path -LiteralPath $file) {
        foreach ($line in [System.IO.File]::ReadAllLines($file)) {
            if ($line -match '^\s*verify_signature\s*=\s*no\s*$') { return 'no' }
        }
    }
    return 'auto'
}

# The release signature (issue 161): this kit's OWN scripts\verify_kit.ps1 (never the one in the
# download, which is not trusted yet) checks the zip's attestation with the GitHub CLI. Its exit
# codes: 0 good, 1 does not check, 2 could not check. Returns 'good', 'none' (no verifier in
# this kit, gh missing or not logged in, or verify_signature = no) or throws when it does not
# check. A kit from before the verifier has none: the SHA-256 is then the only check.
function Test-KitSignature([string]$KitDir, [string]$Zip) { return (Wait-KitSignature (Start-KitSignature $KitDir $Zip)) }

# The same check started beside the work that follows it (row speed-updates-0144: gh's attestation check takes 5 to 10 s
# and the unpacking, the file checks and the changed-files kit need none of its answer): the verifier runs in its own
# process from here, and Wait-KitSignature, called before anything in the kit is written, gives the answer as
# Test-KitSignature does (prints the same lines, throws the same way). @{ Answer } when it is known at once (skipped, no
# verifier), else @{ Proc; Out }.
function Start-KitSignature([string]$KitDir, [string]$Zip) {
    if ((Get-KitVerifySignature $KitDir) -eq 'no') { Write-Host 'Signature check skipped (verify_signature = no).'; return @{ Answer = 'none' } }
    $verifier = Join-Path (Get-KitHomeDir $KitDir) 'scripts\verify_kit.ps1'
    if (-not (Test-Path -LiteralPath $verifier -PathType Leaf)) { return @{ Answer = 'none' } }
    # gh that is not logged in fails every check: that is "could not check", not a bad file (exit 3 below). Asked only
    # after a failed check: 'gh auth status' is a request to GitHub of its own (10 s on a loaded PC, row speed-updates-0144),
    # and a good check already says gh works.
    $gh = Get-Command gh -ErrorAction SilentlyContinue
    $auth = [bool](-not $env:OOT_COOP_VERIFY_NO_AUTH_CHECK -and $gh)
    $ps = Join-Path $PSHOME 'powershell.exe'
    if (-not (Test-Path -LiteralPath $ps)) { $ps = 'powershell' }
    $out = "$Zip.verify.txt"
    $run = "$Zip.verify.ps1"
    $q = { param($s) "'" + $s.Replace("'", "''") + "'" }
    # (with a BOM: Windows PowerShell 5.1 reads a .ps1 without one as ANSI, so a kit or temp path with letters outside it
    # named no verifier, and the empty exit code of that ended as a good check. The verifier runs in its own powershell as
    # before: its exit code alone is the answer.)
    [System.IO.File]::WriteAllText($run, (
        "& $(& $q $ps) -NoProfile -ExecutionPolicy Bypass -File $(& $q $verifier) -Zip $(& $q $Zip) -Repo $(& $q $Repo)`r`n`$c = `$LASTEXITCODE`r`nif (`$null -eq `$c) { `$c = 2 }`r`n" +
        $(if ($auth) { "if (`$c -ne 0) { & $(& $q $gh.Source) auth status *> `$null; if (`$LASTEXITCODE -ne 0) { exit 3 } }`r`n" } else { '' }) +
        "exit `$c`r`n"), (New-Object System.Text.UTF8Encoding $true))
    $p = Start-Process -FilePath $ps -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', ('"' + $run + '"')) -NoNewWindow -PassThru -RedirectStandardOutput $out -RedirectStandardError "$out.err"
    [void]$p.Handle   # (Windows PowerShell 5.1: without the handle taken now, ExitCode stays empty after the wait)
    return @{ Proc = $p; Out = $out }
}

# A Start-KitSignature not waited for (the update stopped before it needed the answer): its process ends.
function Stop-KitSignature($Sig) {
    if ($Sig -and $Sig.Proc) { try { if (-not $Sig.Proc.HasExited) { $Sig.Proc.Kill() } } catch { } }
}

# The answer of a Start-KitSignature: 'good', 'none' or throws (Test-KitSignature).
function Wait-KitSignature($Sig) {
    if (-not $Sig) { return 'none' }
    if ($Sig.ContainsKey('Answer')) { return $Sig.Answer }
    $Sig.Proc.WaitForExit()
    $code = $Sig.Proc.ExitCode
    $out = @(foreach ($f in $Sig.Out, "$($Sig.Out).err") { if (Test-Path -LiteralPath $f) { [System.IO.File]::ReadAllLines($f) } })
    if ($code -eq 0) { return 'good' }
    if ($code -eq 3) {
        Write-Host "Signature not checked: the GitHub CLI is not logged in ('gh auth login'). The SHA-256 is checked."
        return 'none'
    }
    if ($code -eq 1) {
        $last = @($out | Where-Object { $_ -match 'FAIL' } | Select-Object -Last 1)
        if ($last) { Write-Host $last[0] }
        Write-Host 'A release only minutes old may not be signed yet: try again later. To update on the SHA-256 alone,'
        Write-Host "put 'verify_signature = no' in coop-options.ini."
        throw "The download's release signature does not check. Nothing changed."
    }
    $why = @($out | Where-Object { $_ -match 'Could not' } | Select-Object -First 1)
    Write-Host "Signature not checked$(if ($why) { ': ' + $why[0] } else { '' }) The SHA-256 is checked."
    return 'none'
}

# Why a kit's emulator must not be installed, or ''. A kit holds only the co-op build of the
# emulator: never a plain Fritchii (no co-op), and never one with Fritchii's own updater,
# which would offer to swap the co-op build for a plain one.
function Test-KitEmulator([string]$Exe) {
    if (-not (Test-Path -LiteralPath $Exe)) { return 'it has no emulator\lichii.exe' }
    $text = [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($Exe))
    if (-not $text.Contains('coop: loaded')) { return 'its emulator is not the co-op build' }
    foreach ($s in 'Check for Updates', 'update-old') {
        if ($text.Contains($s)) { return 'its emulator has Fritchii''s own updater' }
    }
    return ''
}

# The start file of a Hookshot-only kit: "Start Squadala.bat" from v0.11.3 on, else "Start OoT Co-op.bat" (the name up to
# v0.11.2; v0.11.3 kept it as a one-line call of the new one, v0.11.4 drops it); '' when there is neither.
$StartNames = @('Start Squadala.bat', 'Start OoT Co-op.bat')
function Get-KitStartFile([string]$Dir) {
    foreach ($n in $StartNames) {
        $f = Join-Path $Dir $n
        if (Test-Path -LiteralPath $f) { return $f }
    }
    return ''
}

# Where the player's shortcuts to a kit can be: the desktop (theirs and the shared one), the Start menu (theirs and the
# shared one) and the taskbar pins. OOT_COOP_SHORTCUT_DIRS (';'-separated) instead, for tests; OOT_COOP_DESKTOP alone
# (older tests) means only that folder.
function Get-KitShortcutDirs {
    if ($env:OOT_COOP_SHORTCUT_DIRS) { return @($env:OOT_COOP_SHORTCUT_DIRS -split ';' | Where-Object { $_ }) }
    if ($env:OOT_COOP_DESKTOP) { return @($env:OOT_COOP_DESKTOP) }
    $dirs = @('Desktop', 'CommonDesktopDirectory', 'Programs', 'CommonPrograms') | ForEach-Object { [Environment]::GetFolderPath($_) }
    if ($env:APPDATA) { $dirs += Join-Path $env:APPDATA 'Microsoft\Internet Explorer\Quick Launch\User Pinned' }
    return @($dirs | Where-Object { $_ -and (Test-Path -LiteralPath $_) })
}

# Steam's non-Steam game list of each Steam user (userdata\<id>\config\shortcuts.vdf). OOT_COOP_STEAM_DIR names the Steam
# folder (tests); OOT_COOP_SHORTCUT_DIRS or OOT_COOP_DESKTOP without it means none (a test never touches the PC's Steam).
function Get-KitSteamLists {
    $steam = $env:OOT_COOP_STEAM_DIR
    if (-not $steam) {
        if ($env:OOT_COOP_SHORTCUT_DIRS -or $env:OOT_COOP_DESKTOP) { return @() }
        try { $steam = (Get-ItemProperty -LiteralPath 'HKCU:\Software\Valve\Steam' -ErrorAction Stop).SteamPath } catch { return @() }
    }
    # (row 505: a Steam folder on a drive that is gone now is no Steam; this file runs alone, without kit-paths.ps1)
    if (-not $steam -or ($steam -match '^([A-Za-z]):' -and -not (Get-PSDrive -Name $Matches[1] -PSProvider FileSystem -ErrorAction SilentlyContinue))) { return @() }
    if (-not (Test-Path -LiteralPath (Join-Path $steam 'userdata'))) { return @() }
    return @(Get-ChildItem -LiteralPath (Join-Path $steam 'userdata') -Directory -ErrorAction SilentlyContinue |
        ForEach-Object { Join-Path $_.FullName 'config\shortcuts.vdf' } | Where-Object { Test-Path -LiteralPath $_ })
}

# The kit's launcher (design-launcher-exe-0144) and its "Windows let it run on this PC" file (Squadala.exe writes it at
# every start but --print, with a "pc: <id>" line: Get-KitPcId, never the PC's name itself).
$KitLauncherName = 'Squadala.exe'
$KitLauncherOkName = 'launcher-ok.txt'

# True when this kit's shortcuts and Steam entries start Squadala.exe (P2): the exe is at the top and has run on this PC
# (launcher-ok.txt names its id). Not yet (never started, SmartScreen / Smart App Control / an antivirus stopped it, a kit
# folder copied from another PC) -> they stay on "Start Squadala.bat", which works.
# This PC as launcher-ok.txt names it: SHA-256 of the upper-case PC name, 16 hex digits (Squadala.cs Kit.PcId).
function Get-KitPcId {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try { $h = $sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes([Environment]::MachineName.ToUpperInvariant())) } finally { $sha.Dispose() }
    return (($h[0..7] | ForEach-Object { $_.ToString('x2') }) -join '')
}
function Test-KitLauncherOk([string]$Top) {
    if (-not (Test-Path -LiteralPath (Join-Path $Top $KitLauncherName) -PathType Leaf)) { return $false }
    $ok = Join-Path (Get-KitHomeDir $Top) $KitLauncherOkName
    if (-not (Test-Path -LiteralPath $ok -PathType Leaf)) { return $false }
    try { return [bool](@([System.IO.File]::ReadAllLines($ok)) | Where-Object { $_.Trim() -ieq "pc: $(Get-KitPcId)" }) } catch { return $false }
}

# A Steam shortcuts.vdf entry's string fields after its Exe field (Steam writes Exe, StartDir, icon, ShortcutPath,
# LaunchOptions in a row: 0x01 name NUL value NUL each). $Text is the file as Latin-1 (one char per byte), $At the index
# just after the Exe value's NUL. Get: LaunchOptions' value ($null: none). Set: that value, the field added after Exe
# when the entry has none.
function Find-KitSteamOptions([string]$Text, [int]$At) {
    $i = $At
    while ($i -lt $Text.Length -and $Text[$i] -eq [char]1) {
        $n = $Text.IndexOf([char]0, $i + 1); if ($n -lt 0) { break }
        $v = $Text.IndexOf([char]0, $n + 1); if ($v -lt 0) { break }
        if ($Text.Substring($i + 1, $n - $i - 1) -ieq 'LaunchOptions') { return @(($n + 1), $v) }
        $i = $v + 1
    }
    return $null
}
function Get-KitSteamOptions([string]$Text, [int]$At) {
    $f = Find-KitSteamOptions $Text $At
    if (-not $f) { return $null }
    return $Text.Substring($f[0], $f[1] - $f[0])
}
function Set-KitSteamOptions([string]$Text, [int]$At, [string]$Value) {
    $f = Find-KitSteamOptions $Text $At
    if ($f) { return $Text.Substring(0, $f[0]) + $Value + $Text.Substring($f[1]) }
    if (-not $Value) { return $Text }
    return $Text.Substring(0, $At) + [char]1 + 'LaunchOptions' + [char]0 + $Value + [char]0 + $Text.Substring($At)
}

# Every way in to this kit follows its start file. A shortcut (desktop, Start menu, taskbar pin) or Steam entry that
# starts a launcher of the kit that is gone, or the old name "Start OoT Co-op.bat" once this version's MANIFEST.txt no
# longer has it (v0.11.4 on), now starts the kit's start file (Get-KitStartFile): forward after an update (the emulator
# kits' Play-OoT-Coop.bat, Host.bat and Join.bat too) and back after Revert.bat to a kit up to v0.11.2. Then that
# old-name file goes (an updater up to v0.11.3 removes it already, by MANIFEST.txt; a kit going back to v0.11.3 or older
# gets it back from previous\ and keeps it). Runs on every start (update.ps1 -Status / -Tidy) and after every update or
# Revert.bat. Returns the lines to say.
# Squadala.exe (design-launcher-exe-0144 P2): once it has run on this PC (Test-KitLauncherOk), the ones that start
# "Start Squadala.bat" (or a gone launcher) start "Squadala.exe --play" (their arguments after it; the exe's icon).
# Squadala.exe gone (Revert.bat to a kit without it, an antivirus took it): those that start it go back to
# "Start Squadala.bat" ("--local" ones to "Start Squadala Local Co-op.bat"), their arguments without the switch.
function Update-KitStartLinks([string]$KitDir) {
    $start = Get-KitStartFile $KitDir
    if (-not $start) { return @() }
    $startName = Split-Path -Leaf $start
    $root = [System.IO.Path]::GetFullPath($KitDir).TrimEnd('\')
    $old = Join-Path $root 'Start OoT Co-op.bat'
    $manifest = Join-Path (Get-KitHomeDir $root) 'MANIFEST.txt'
    $retire = ($startName -eq 'Start Squadala.bat') -and (Test-Path -LiteralPath $old) -and (Test-Path -LiteralPath $manifest) -and
        -not [bool](@([System.IO.File]::ReadAllLines($manifest)) | Where-Object { $_.Trim() -ieq 'Start OoT Co-op.bat' })
    $exe = Join-Path $root $KitLauncherName
    $useExe = ($startName -eq 'Start Squadala.bat') -and (Test-KitLauncherOk $root)
    $localBat = Join-Path $root 'Start Squadala Local Co-op.bat'
    $lines = @()
    $isOld = {
        param([string]$Target)
        if (-not $Target) { return $false }
        try { $t = [System.IO.Path]::GetFullPath($Target) } catch { return $false }
        if (-not ([System.IO.Path]::GetDirectoryName($t)).Equals($root, [StringComparison]::OrdinalIgnoreCase)) { return $false }
        if ($t.Equals($start, [StringComparison]::OrdinalIgnoreCase)) { return $false }
        if ($retire -and $t.Equals($old, [StringComparison]::OrdinalIgnoreCase)) { return $true }
        return ($t -match '(?i)\.(bat|cmd|exe)$') -and -not (Test-Path -LiteralPath $t)
    }
    # Where one that starts $Target with $Arguments goes: @(file, arguments), or $null when it stays.
    $move = {
        param([string]$Target, [string]$Arguments)
        if (-not $Target) { return $null }
        try { $t = [System.IO.Path]::GetFullPath($Target) } catch { return $null }
        $a = "$Arguments".Trim()
        if ($t.Equals($exe, [StringComparison]::OrdinalIgnoreCase)) {
            if (-not (& $isOld $t)) { return $null }
            if ($a -match '^(?i)--local(?:\s+(.*))?$' -and (Test-Path -LiteralPath $localBat)) { return @($localBat, "$($Matches[1])".Trim()) }
            return @($start, ($a -replace '^(?i)--(play|local)(\s+|$)', '').Trim())
        }
        if ($useExe -and ($t.Equals($start, [StringComparison]::OrdinalIgnoreCase) -or (& $isOld $t))) { return @($exe, "--play $a".Trim()) }
        if (& $isOld $t) { return @($start, $a) }
        return $null
    }
    $shell = $null
    $leaf = Split-Path -Leaf $root
    # Bounded (0.11.9): a Desktop holding project folders took 30 s to walk with -Recurse, which made -Status miss
    # play.ps1's 15 s. Shortcuts sit at most 2 folders down (Start menu\Programs\Folder\x.lnk), and the whole scan stops
    # after 8 s whatever is left.
    $deadline = [DateTime]::UtcNow.AddSeconds($(if ($env:OOT_COOP_LINKS_SECONDS) { [double]$env:OOT_COOP_LINKS_SECONDS } else { 8 }))
    foreach ($d in Get-KitShortcutDirs) {
        if ([DateTime]::UtcNow -gt $deadline) { break }
        foreach ($f in @(Get-ChildItem -LiteralPath $d -Filter '*.lnk' -File -Recurse -Depth 3 -ErrorAction SilentlyContinue)) {
            if ([DateTime]::UtcNow -gt $deadline) { break }
            try {
                # (only a shortcut that names this kit's folder is opened: the Start menu holds hundreds)
                $raw = [System.IO.File]::ReadAllBytes($f.FullName)
                $named = $false
                foreach ($t in [System.Text.Encoding]::Unicode.GetString($raw), [System.Text.Encoding]::Default.GetString($raw),
                        $(if ($raw.Length -gt 1) { [System.Text.Encoding]::Unicode.GetString($raw, 1, $raw.Length - 1) } else { '' })) {
                    if ($t.IndexOf($leaf, [StringComparison]::OrdinalIgnoreCase) -ge 0) { $named = $true; break }
                }
                if (-not $named) { continue }
                if (-not $shell) { $shell = New-Object -ComObject WScript.Shell }
                $s = $shell.CreateShortcut($f.FullName)
                $was = $s.TargetPath
                $to = & $move $was $s.Arguments
                if (-not $to) { continue }
                $s.TargetPath = $to[0]; $s.Arguments = $to[1]; $s.WorkingDirectory = $root
                # (the icon follows: the exe's own, or none again; an icon the player chose elsewhere stays)
                $icon = "$($s.IconLocation)" -replace ',-?\d+$', ''
                if (-not $icon -or $icon.Equals($was, [StringComparison]::OrdinalIgnoreCase)) {
                    $s.IconLocation = $(if ($to[0] -eq $exe) { "$exe,0" } else { ',0' })
                }
                $s.Save()
                $lines += "The shortcut ""$($f.BaseName)"" now starts ""$(Split-Path -Leaf $to[0])""."
            } catch { }
        }
    }
    # Steam keeps each field as plain UTF-8 text between binary bytes (no lengths), so a path is swapped in place: the
    # entry's Exe field ("<path>") and its LaunchOptions ("--play"), then the same path in its other fields (its icon).
    $latin = [System.Text.Encoding]::GetEncoding(28591)
    $utf8 = [System.Text.Encoding]::UTF8
    foreach ($vdf in Get-KitSteamLists) {
        try {
            $text = $latin.GetString([System.IO.File]::ReadAllBytes($vdf))
            $new = $text
            $moved = @()
            $exeFields = @([regex]::Matches($text, '\x01(?i:exe)\x00([^\x00]*)\x00'))
            [array]::Reverse($exeFields)
            foreach ($m in $exeFields) {
                $value = $utf8.GetString($latin.GetBytes($m.Groups[1].Value))
                $path = $value.Trim().Trim('"')
                if (-not $path) { continue }
                $at = $m.Index + $m.Length
                $to = & $move $path $utf8.GetString($latin.GetBytes("$(Get-KitSteamOptions $new $at)"))
                if (-not $to) { continue }
                if ($to[1] -cne $utf8.GetString($latin.GetBytes("$(Get-KitSteamOptions $new $at)"))) {
                    $new = Set-KitSteamOptions $new $at $latin.GetString($utf8.GetBytes($to[1]))
                }
                $q = if ($value.TrimStart().StartsWith('"')) { '"' } else { '' }
                $new = $new.Substring(0, $m.Groups[1].Index) + $latin.GetString($utf8.GetBytes("$q$($to[0])$q")) + $new.Substring($m.Groups[1].Index + $m.Groups[1].Length)
                $moved += , @($path, $to[0])
            }
            foreach ($pair in $moved) {
                $from = $latin.GetString($utf8.GetBytes($pair[0]))
                $into = $latin.GetString($utf8.GetBytes($pair[1]))
                $new = [regex]::Replace($new, [regex]::Escape($from), { param($x) $into }, 'IgnoreCase')
            }
            if ($new -ceq $text) { continue }
            Copy-Item -LiteralPath $vdf -Destination "$vdf.before-squadala" -Force
            [System.IO.File]::WriteAllBytes("$vdf.new", $latin.GetBytes($new))
            Move-Item -LiteralPath "$vdf.new" -Destination $vdf -Force
            $lines += "Your Steam entry for this kit now starts ""$(Split-Path -Leaf $moved[0][1])""" +
                $(if (Get-Process -Name steam -ErrorAction SilentlyContinue) { ' (after Steam restarts; until then start it from the kit folder).' } else { '.' })
        } catch { }
    }
    if ($retire) { try { Remove-Item -LiteralPath $old -Force -ErrorAction Stop } catch { } }
    return $lines
}

# A Squadala kit on Longshot 4 (0.14.0 on, design-longshot4-install): it carries Squadala's program and what it is made
# from (longshot4\squadala-program.json, make_kit_hookshot.ps1 -Longshot4Program) or the release's download list
# (scripts\squadala-builders.json, -Builders). Its game is the Longshot 4 install in the player's Squadala home, never
# a game of the kit's own (hookshot\PIN goes with phase I6).
function Test-KitV4Kit([string]$Dir) {
    $Dir = Get-KitHomeDir $Dir
    foreach ($f in 'longshot4\squadala-program.json', 'scripts\squadala-builders.json') {
        if (Test-Path -LiteralPath (Join-Path $Dir $f) -PathType Leaf) { return $true }
    }
    return $false
}

# A co-op kit folder: an emulator kit (emulator\), a Hookshot-only kit (make_kit_hookshot.ps1: hookshot\PIN and its
# launcher) or a Longshot 4 kit (Test-KitV4Kit and its launcher).
# (a clean kit: those in its home, the launcher at its top)
function Test-KitFolder([string]$Dir) {
    $h = Get-KitHomeDir $Dir
    if (Test-Path -LiteralPath (Join-Path $h 'emulator')) { return $true }
    return ((Test-Path -LiteralPath (Join-Path $h 'hookshot\PIN')) -or (Test-KitV4Kit $h)) -and [bool](Get-KitStartFile $Dir)
}

# Why an unpacked release must not be installed, or ''. An emulator kit: its emulator (Test-KitEmulator).
# A Hookshot-only kit: the co-op module (the kit's copy; the start puts it in the module home, <version>\squadala\ on
# Longshot 4), the Hookshot pin (a Longshot 4 kit: what its program is made from instead), the launcher and its script.
# A clean kit (its files in "Squadala files\"): also its scripts\kit-layout.ps1, which tidies an old top into it.
function Test-KitNewKit([string]$Dir) {
    $h = Get-KitHomeDir $Dir
    if (Test-Path -LiteralPath (Join-Path $h 'emulator')) { return (Test-KitEmulator (Join-Path $h 'emulator\lichii.exe')) }
    $need = @('hookshot\hookshot_coop.dll', 'scripts\start.ps1')
    if (-not (Test-KitV4Kit $h)) { $need += 'hookshot\PIN' }
    elseif (-not (Test-Path -LiteralPath (Join-Path $h 'scripts\longshot-install.ps1'))) { $need += 'scripts\longshot-install.ps1' }
    if ($h -ne $Dir) { $need += 'scripts\kit-layout.ps1' }
    foreach ($f in $need) {
        if (-not (Test-Path -LiteralPath (Join-Path $h $f))) { return "it has no $f" }
    }
    if (-not (Get-KitStartFile $Dir)) { return 'it has no Start Squadala.bat' }
    return ''
}

# After an update or a going back: every shortcut follows the kit's start file (Update-KitStartLinks), and after an
# emulator kit became a Hookshot-only kit the player hears that emulator\user (theirs: saves, keys, settings) is kept.
# Returns the lines to say.
function Complete-KitHookshotOnly([string]$KitDir, [bool]$HadEmulator) {
    $start = Get-KitStartFile $KitDir
    if (-not $start) { return @() }
    $startName = Split-Path -Leaf $start
    $lines = @(Update-KitStartLinks $KitDir)
    $h = Get-KitHomeDir $KitDir
    if ($HadEmulator -and -not (Test-Path -LiteralPath (Join-Path $h 'emulator\lichii.exe'))) {
        $lines += 'This version is Longshot only (no emulator): the emulator and its .bat files were removed (they are in the backup folder).'
        if (Test-Path -LiteralPath (Join-Path $h 'emulator\user')) {
            $lines += 'Your emulator files (emulator\user: its saves, keys and settings) were kept; delete that folder when you no longer need them.'
        }
        $lines += "From now on start the game with ""$startName""."
    }
    return $lines
}

# Where the emulator keeps its shader cache in a kit (Fritchii's portable user\ folder:
# user\cache\shader\, a folder per game and vulkan_static_pipelines.bin).
$ShaderCache = 'emulator\user\cache\shader'

# True when NewExe is another emulator build than OldExe (or OldExe cannot be read), so the
# old shader cache must not be used with it.
function Test-KitEmulatorChanged([string]$OldExe, [string]$NewExe) {
    if (-not (Test-Path -LiteralPath $OldExe)) { return $true }
    try {
        return (Get-FileHash -LiteralPath $OldExe -ErrorAction Stop).Hash -ne (Get-FileHash -LiteralPath $NewExe -ErrorAction Stop).Hash
    } catch { return $true }
}

function Get-KitRunning([string]$KitDir) {
    $root = [System.IO.Path]::GetFullPath($KitDir).TrimEnd('\') + '\'
    return @(Get-Process -Name lichii, coop_server, longshot, hookshot -ErrorAction SilentlyContinue | Where-Object {
        $_.Path -and $_.Path.StartsWith($root, [StringComparison]::OrdinalIgnoreCase)
    })
}

# The one folder at the top of an unpacked release zip (Squadala-<version>\, oot-coop-<version>\ up to v0.11.2).
function Get-KitUnpackedRoot([string]$Dir) {
    $top = @(Get-ChildItem -LiteralPath $Dir -Force)
    if ($top.Count -eq 1 -and $top[0].PSIsContainer) { return $top[0].FullName }
    return $Dir
}

# Copies the new kit's own files over the kit folder $KitDir, top-relative (a clean kit's are in "Squadala files\" and
# Tools\). Every file replaced or removed goes to Backup first; on failure everything is put back. With MoveShaders the
# shader cache is moved to Backup before anything else (and back on failure). Returns the number of files written.
# Copy-Item, tried again for about 3 s when the file is held: an antivirus or the search indexer opens a file it has
# just seen being written (the kit's own exe a moment ago) for a short scan, and one write in that moment failed the
# whole update (launch_test's update checks, on a PC's first run). A file held for longer (a running emulator) still fails.
function Copy-KitFile([string]$From, [string]$To) {
    for ($try = 1; ; $try++) {
        try {
            # File.Copy first (Copy-Item costs about 15 ms a file); Copy-Item -Force, which also writes over a read-only or
            # hidden file, when it fails
            try { [System.IO.File]::Copy($From, $To, $true) } catch { Copy-Item -LiteralPath $From -Destination $To -Force -ErrorAction Stop }
            # (VERSION.txt's write time is the kit's install time: problem-report.ps1 filter-10 reads no session last written
            # before it. Copy-Item keeps the unpacked file's own time, the pack time of the release, hours before the
            # install: a game of the old kit played in between was read as the new kit's. Stamped now. problem-report 0.14.2)
            if ([System.IO.Path]::GetFileName($To) -imatch '^VERSION\.txt(\.new)?$') {
                try { (Get-Item -LiteralPath $To -Force -ErrorAction Stop).LastWriteTimeUtc = [datetime]::UtcNow } catch { }
            }
            return
        }
        catch { if ($try -ge 12) { throw } }
        Start-Sleep -Milliseconds 250
    }
}

# Runs $Do (the tidy-up, or it backwards) with this run's log (Start-KitUpdateLog: hookshot\logs\start-log.txt, held
# open by the transcript) closed when it is inside the kit folder: Windows cannot move a folder holding an open file, so
# the move of hookshot\ between the top and home failed and every old -> clean update was rolled back. The log goes on
# where its folder is afterwards (home or the top; OOT_COOP_START_LOG follows it for the start that runs next).
function Invoke-KitLogAside([string]$KitDir, [scriptblock]$Do) {
    $rel = ''
    if ($script:KitUpdateLog) {
        $top = [System.IO.Path]::GetFullPath($KitDir).TrimEnd('\') + '\'
        $full = [System.IO.Path]::GetFullPath($script:KitUpdateLog)
        if ($full.StartsWith($top, [StringComparison]::OrdinalIgnoreCase)) {
            try { Stop-Transcript -ErrorAction Stop | Out-Null; $rel = $full.Substring($top.Length) } catch { }
        }
    }
    try { & $Do } finally {
        if ($rel) {
            $sub = if ($rel.StartsWith("$KitHomeName\", [StringComparison]::OrdinalIgnoreCase)) { $rel.Substring($KitHomeName.Length + 1) } else { $rel }
            $to = ''
            foreach ($c in (Join-Path $KitDir "$KitHomeName\$sub"), (Join-Path $KitDir $sub)) {
                if (Test-Path -LiteralPath (Split-Path -Parent $c) -PathType Container) { $to = $c; break }
            }
            $script:KitUpdateLog = ''
            if ($to) {
                try {
                    Start-Transcript -LiteralPath $to -Append -Force -ErrorAction Stop | Out-Null
                    $script:KitUpdateLog = $to
                    if ($env:OOT_COOP_START_LOG) { $env:OOT_COOP_START_LOG = $to }
                } catch { }
            }
        }
    }
}

# A file at the top (a launcher): written beside it and renamed over it, so the name always exists (a stop never leaves
# half a "Start Squadala.bat").
function Copy-KitFileAside([string]$From, [string]$To) {
    $tmp = "$To.new"
    Copy-KitFile $From $tmp
    for ($try = 1; ; $try++) {
        try {
            if (Test-Path -LiteralPath $To -PathType Leaf) {
                try { [System.IO.File]::Replace($tmp, $To, [NullString]::Value) } catch [System.PlatformNotSupportedException] { Move-Item -LiteralPath $tmp -Destination $To -Force -ErrorAction Stop }
            } else { Move-Item -LiteralPath $tmp -Destination $To -Force -ErrorAction Stop }
            return
        } catch {
            # A running exe (Squadala.exe, the launcher window left open while Tools\Update.bat runs) cannot be written or
            # deleted, but it can be renamed on its own volume. File.Replace above does that itself (the running image
            # becomes "<name>~RF<hex>.TMP"); where it fails all the same, the exe goes aside as <name>.old-<n> and the new
            # one takes its place. Remove-KitOldExe takes either away at a later start (design-launcher-exe-0144 N2).
            if ($To -match '(?i)\.exe$' -and (Move-KitRunningExeAside $tmp $To)) { return }
            if ($try -ge 12) { Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue; throw }
        }
        Start-Sleep -Milliseconds 250
    }
}

# $To (a running exe) renamed to <name>.old-<n>, then $New moved in; $true when done. A failed second move puts the old
# one back.
function Move-KitRunningExeAside([string]$New, [string]$To) {
    if (-not (Test-Path -LiteralPath $To -PathType Leaf)) { return $false }
    $n = 1
    while (Test-Path -LiteralPath "$To.old-$n") { $n++ }
    $aside = "$To.old-$n"
    try { [System.IO.File]::Move($To, $aside) } catch { return $false }
    try { [System.IO.File]::Move($New, $To) } catch { try { [System.IO.File]::Move($aside, $To) } catch { }; return $false }
    return $true
}

# A file of the old kit the new one no longer has, deleted. A running exe cannot be deleted (Squadala.exe, the launcher
# window left open while Tools\Revert.bat goes back to a kit without it): renamed aside as <name>.old-<n> instead, as
# Move-KitRunningExeAside does (Remove-KitOldExe takes it away at a later start of a kit that has it). Else it throws.
function Remove-KitGoneFile([string]$Path) {
    try { Remove-Item -LiteralPath $Path -Force -ErrorAction Stop }
    catch {
        if ($Path -notmatch '(?i)\.exe$' -or -not (Test-Path -LiteralPath $Path -PathType Leaf)) { throw }
        $n = 1
        while (Test-Path -LiteralPath "$Path.old-$n") { $n++ }
        [System.IO.File]::Move($Path, "$Path.old-$n")
    }
}

# The exes an update put aside while they ran: File.Replace over a running exe (Squadala.exe, the launcher window left
# open) succeeds and leaves the running image renamed "<name>~RF<hex>.TMP" (Windows' ReplaceFile), or
# Move-KitRunningExeAside's "<name>.old-<n>". Deleted at the top once they no longer run (each start's update.ps1
# -Status/-Tidy, and each update); one still running stays for the next time.
function Remove-KitOldExe([string]$Top) {
    foreach ($f in @(Get-ChildItem -LiteralPath $Top -File -Force -Filter '*.exe*' -ErrorAction SilentlyContinue)) {
        if ($f.Name -match '(?i)\.exe(\.old-\d+|~RF[0-9a-f]+\.TMP)$') { Remove-Item -LiteralPath $f.FullName -Force -ErrorAction SilentlyContinue }
    }
}

# Tests only (update_test.ps1): OOT_COOP_UPDATE_KILL=<step> ends this process at that step, as a closed window or a power
# cut would (no catch, no finally): home, tools, copies, top, layout:<n> (after n moves of the tidy-up), moved, gone, last.
function Stop-KitForTest([string]$At) {
    if ($env:OOT_COOP_UPDATE_KILL -and $env:OOT_COOP_UPDATE_KILL -eq $At) { [Environment]::Exit(9) }
}

# The stop-safe order (design-kit-cleanup R2 item 2), for every update: (1) the files inside folders (home), (2) Tools\,
# (3) the top files (Copy-KitFileAside), (4)+(5) with $Layout (a clean new kit, its kit-layout.ps1 loaded by the caller)
# the old top's own launchers kept first (Save-KitLayoutLaunchers, before (3)), then the old top tidied: the player's
# items into home, the old version's own files to home\previous\<old>\, Update.bat and Revert.bat last
# (Invoke-KitLayoutMove); then the files the new kit no longer has (its Update.bat and Revert.bat last), (6) MANIFEST.txt
# and VERSION.txt, (7) the marker removed. The marker (top) says at every step how to finish it, and it is true: an
# Update.bat (the old one at the top until (5), Tools\ from (2)) and a launcher exist all the way. A failure puts back
# the tidy-up of this run (its journal sections, newest first), then the files.
# $Leave: top-relative files left as they are (neither written nor removed); $NoOptions: coop-options.ini is not merged
# (going back: the player's file keeps its newer keys, an older kit ignores them); $Back: the marker says going back.
function Install-KitFiles([string]$NewKit, [string]$KitDir, [string]$Backup, [string]$Version, [bool]$MoveShaders = $false, [string]$From = '',
                          [string[]]$Leave = @(), [bool]$NoOptions = $false, [bool]$Layout = $false, [bool]$Back = $false) {
    $NewKit = [System.IO.Path]::GetFullPath($NewKit).TrimEnd('\')
    $KitDir = [System.IO.Path]::GetFullPath($KitDir).TrimEnd('\')
    # A tidy-up stopped half way (the window closed during an update to a clean kit) is finished first, before anything
    # is written: its next moves expect the folder as it left it (an old tools\ renamed aside for Tools\: writing Tools\
    # first made a second folder and the resumed move stopped on it), and every path below is then where it stays. It
    # only goes forward, as the start's own resume does.
    if ($Layout) {
        $j0 = Read-KitLayoutJournal $KitDir
        if ($j0 -and -not $j0.Done -and -not $j0.UndoNew) { Invoke-KitLogAside $KitDir { $n0 = 0; Complete-KitLayoutSection $KitDir $j0 ([ref]$n0) } }
    }
    $newClean = Test-KitClean $NewKit
    # Where a player's item is now: going to a clean kit ($Layout) it is at the top until the tidy-up moves it, also when
    # a stopped update already wrote home's new scripts (Get-KitHomeDir then says home: the player's coop-options.ini
    # was missed there, the default one written, and the tidy-up kept that one and put the player's in leftovers\).
    $atHome = Get-KitHomeDir $KitDir
    $playerDir = { param([string]$Rel) if ($Layout -and (Test-Path -LiteralPath (Join-Path $KitDir $Rel))) { $KitDir } else { $atHome } }
    $left = @{}
    foreach ($k in $Leave) { if ([System.IO.File]::Exists([System.IO.Path]::Combine($KitDir, $k))) { $left[$k.ToLowerInvariant()] = $true } }
    $newFiles = Get-KitInstallOrder @(Get-KitFiles $NewKit | Where-Object { -not (Test-KitPlayerPath $_) -and -not $left.ContainsKey($_.ToLowerInvariant()) })
    # Files of the old kit that the new one no longer has: only those the old kit's MANIFEST.txt lists (a kit before
    # this updater has none, so nothing is removed), and only plain files inside the kit. Going to a clean kit only a
    # clean MANIFEST.txt (home) counts: an old top's own files are moved by the tidy-up (to home\previous\<old>\).
    $gone = @()
    $manifest = if ($newClean) { Join-Path $KitDir "$KitHomeName\MANIFEST.txt" } else { Join-Path $KitDir 'MANIFEST.txt' }
    if (Test-Path -LiteralPath $manifest) {
        $keep = @{}
        foreach ($f in $newFiles) { $keep[$f.ToLowerInvariant()] = $true }
        # (a foreach and .NET paths, not a pipeline of cmdlets: a MANIFEST.txt has a few hundred lines)
        $gone = @(foreach ($l in [System.IO.File]::ReadAllLines($manifest)) {
            $l = $l.Trim()
            if (-not $l -or $l.StartsWith('#') -or -not (Test-KitRelativePath $l) -or (Test-KitPlayerPath $l)) { continue }
            if ($keep.ContainsKey($l.ToLowerInvariant()) -or $left.ContainsKey($l.ToLowerInvariant())) { continue }
            if ([System.IO.File]::Exists([System.IO.Path]::Combine($KitDir, $l))) { $l }
        })
        # (Update.bat and Revert.bat last: an Update.bat exists at every step)
        $gone = @($gone | Where-Object { (Split-Path -Leaf $_) -notin 'Update.bat', 'Revert.bat' }) + @($gone | Where-Object { (Split-Path -Leaf $_) -in 'Update.bat', 'Revert.bat' })
    }
    # A changed puppet pack tool means the pack should be made again (make-puppet-pack.cmd).
    $script:PackToolChanged = $false
    foreach ($rel in $newFiles) {
        $sub = if ($rel.StartsWith("$KitHomeName\", [StringComparison]::OrdinalIgnoreCase)) { $rel.Substring($KitHomeName.Length + 1) } else { $rel }
        if (-not $sub.StartsWith('tools\puppet_pack\', [StringComparison]::OrdinalIgnoreCase)) { continue }
        $old = Join-Path (& $playerDir $sub) $sub
        if (-not (Test-Path -LiteralPath $old) -or
            (Get-FileHash -LiteralPath $old).Hash -ne (Get-FileHash -LiteralPath (Join-Path $NewKit $rel)).Hash) {
            $script:PackToolChanged = $true
            break
        }
    }
    $body = @($newFiles | Where-Object { -not (Test-KitInstallLast $_) })
    $last = @($newFiles | Where-Object { Test-KitInstallLast $_ })
    $saved = New-Object System.Collections.Generic.List[string]    # backed up (replaced or removed)
    $created = New-Object System.Collections.Generic.List[string]  # new, nothing to put back
    $marker = Join-Path $KitDir $InProgress
    $hadMarker = Test-Path -LiteralPath $marker   # (a stopped update done again: its marker stays if this one fails too)
    $journal = Join-Path $KitDir "$KitHomeName\$KitLayoutJournalName"
    $journalStart = if (Test-Path -LiteralPath $journal) { @([System.IO.File]::ReadAllLines($journal)).Count } else { 0 }
    $homeMade = -not (Test-Path -LiteralPath (Join-Path $KitDir $KitHomeName))
    $toolsMade = -not (Test-Path -LiteralPath (Join-Path $KitDir $KitToolsName))
    $script:LayoutText = @()
    $script:ShadersMoved = $false
    $shaders = Join-Path (& $playerDir $ShaderCache) $ShaderCache
    $shadersBackup = Join-Path $Backup $ShaderCache
    try {
        # From here until the end, the kit is between two versions.
        Write-KitMarker $KitDir $From $Version $Back
        # First: a run stopped later has already moved it (and the next run sees the new exe).
        if ($MoveShaders -and (Test-Path -LiteralPath $shaders -PathType Container)) {
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $shadersBackup) | Out-Null
            Move-Item -LiteralPath $shaders -Destination $shadersBackup -ErrorAction Stop
            $script:ShadersMoved = $true
        }
        # (Copy-KitPlain and .NET paths: Test-Path, New-Item and Copy-Item cost about 15 ms a file each, and a whole-zip
        # update backs up every file of the kit)
        $madeB = @{}
        foreach ($rel in @($newFiles) + @($gone)) {
            $dest = [System.IO.Path]::Combine($KitDir, $rel)
            if ([System.IO.File]::Exists($dest)) {
                Copy-KitPlain $dest ([System.IO.Path]::Combine($Backup, $rel)) $madeB
                $saved.Add($rel)
            }
        }
        # The player's options: kept, with the new switches added behind '#' (where they are now: the tidy-up moves them).
        $mineDir = & $playerDir 'coop-options.ini'
        $mine = Join-Path $mineDir 'coop-options.ini'
        $mineRel = if ($mineDir -ne $KitDir) { "$KitHomeName\coop-options.ini" } else { 'coop-options.ini' }
        $tmpl = Join-Path (Get-KitHomeDir $NewKit) 'coop-options.ini'
        if ($NoOptions) {
            # (kept as it is)
        } elseif ((Test-Path -LiteralPath $mine) -and (Test-Path -LiteralPath $tmpl)) {
            $lines = [System.IO.File]::ReadAllLines($mine)
            $merged = Merge-KitOptionsWith $NewKit $lines ([System.IO.File]::ReadAllLines($tmpl)) $Version
            if ($merged.Count -ne $lines.Count) {
                New-Item -ItemType Directory -Force -Path (Split-Path -Parent (Join-Path $Backup $mineRel)) | Out-Null
                Copy-Item -LiteralPath $mine -Destination (Join-Path $Backup $mineRel) -Force
                $saved.Add($mineRel)
                [System.IO.File]::WriteAllLines($mine, $merged)
            }
        } elseif (Test-Path -LiteralPath $tmpl) {
            $newRel = if ($newClean) { "$KitHomeName\coop-options.ini" } else { 'coop-options.ini' }
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent (Join-Path $KitDir $newRel)) | Out-Null
            Copy-Item -LiteralPath $tmpl -Destination (Join-Path $KitDir $newRel)
            $created.Add($newRel)
        }
        # Folders the new kit has that this one lacks (empty user\ folders, logs\).
        $madeD = @{}
        foreach ($nd in [System.IO.Directory]::GetDirectories($NewKit, '*', [System.IO.SearchOption]::AllDirectories)) {
            $d = [System.IO.Path]::Combine($KitDir, $nd.Substring($NewKit.Length + 1))
            if (-not [System.IO.File]::Exists($d)) { [void][System.IO.Directory]::CreateDirectory($d) }
            $madeD[$d] = $true
        }
        # (1) home, (2) Tools\, (3) the top files; the old launchers kept before (3).
        $group = 0
        foreach ($rel in $body) {
            $g = Get-KitInstallGroup $rel $newClean
            while ($group -lt $g) {
                Stop-KitForTest $(if ($group -eq 0) { 'home' } else { 'tools' })
                $group++
                if ($group -eq 2 -and $Layout) { Invoke-KitLogAside $KitDir { [void](Save-KitLayoutLaunchers $KitDir) }; Stop-KitForTest 'copies' }
            }
            $dest = [System.IO.Path]::Combine($KitDir, $rel)
            if (-not $saved.Contains($rel)) { $created.Add($rel) }
            $dd = [System.IO.Path]::GetDirectoryName($dest)
            if (-not $madeD.ContainsKey($dd)) { [void][System.IO.Directory]::CreateDirectory($dd); $madeD[$dd] = $true }
            if ($g -eq 2) { Copy-KitFileAside ([System.IO.Path]::Combine($NewKit, $rel)) $dest } else { Copy-KitFile ([System.IO.Path]::Combine($NewKit, $rel)) $dest }
        }
        while ($group -lt 2) {
            Stop-KitForTest $(if ($group -eq 0) { 'home' } else { 'tools' })
            $group++
            if ($group -eq 2 -and $Layout) { Invoke-KitLogAside $KitDir { [void](Save-KitLayoutLaunchers $KitDir) }; Stop-KitForTest 'copies' }
        }
        Stop-KitForTest 'top'
        # (4) + (5): the old top tidied (a clean top: nothing to do; a stopped tidy-up: finished).
        if ($Layout) {
            $stopAfter = if ($env:OOT_COOP_UPDATE_KILL -match '^layout:(\d+)$') { [int]$Matches[1] } else { -1 }
            Invoke-KitLogAside $KitDir { $script:LayoutText = @((Invoke-KitLayoutMove $KitDir $stopAfter).Text) }
            Stop-KitForTest 'moved'
        }
        foreach ($rel in $gone) { Remove-KitGoneFile (Join-Path $KitDir $rel) }
        Stop-KitForTest 'gone'
        # (6) MANIFEST.txt, then VERSION.txt.
        foreach ($rel in $last) {
            $dest = Join-Path $KitDir $rel
            if (-not $saved.Contains($rel)) { $created.Add($rel) }
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dest) | Out-Null
            Copy-KitFile (Join-Path $NewKit $rel) $dest
        }
        Stop-KitForTest 'last'
        Remove-Item -LiteralPath $marker -Force
    } catch {
        # (tests: Invoke-KitLayoutMove -StopAfter is a closed window, never a failure)
        if ($_.Exception.GetType().Name -eq 'KitLayoutStop') { [Environment]::Exit(9) }
        $why = $_
        $lost = New-Object System.Collections.Generic.List[string]
        # The tidy-up of this run back first, newest section first (each puts its moves back): the files below are then
        # where this run found them.
        if ($Layout) {
            try {
                Invoke-KitLogAside $KitDir {
                    for ($j = Read-KitLayoutJournal $KitDir; $j -and $j.Start -ge $journalStart; $j = Read-KitLayoutJournal $KitDir) { Undo-KitLayoutSection $KitDir $j }
                }
            } catch { $lost.Add("the tidy-up of this folder ($KitHomeName\$($KitLayoutJournalName): $($_.Exception.Message))") }
        }
        if ($script:ShadersMoved) {
            try {
                if (Test-Path -LiteralPath $shaders) { Remove-Item -LiteralPath $shaders -Recurse -Force -ErrorAction Stop }
                Move-Item -LiteralPath $shadersBackup -Destination $shaders -ErrorAction Stop
                $script:ShadersMoved = $false
            } catch { $lost.Add($ShaderCache + '\') }
        }
        foreach ($rel in $created) {
            try { if (Test-Path -LiteralPath (Join-Path $KitDir $rel)) { Remove-Item -LiteralPath (Join-Path $KitDir $rel) -Force -ErrorAction Stop } } catch { $lost.Add($rel) }
        }
        foreach ($rel in $saved) {
            $from = Join-Path $Backup $rel
            $to = Join-Path $KitDir $rel
            try {
                # A file the failed write never changed (a running emulator's exe) is fine as it is.
                if ((Test-Path -LiteralPath $to) -and (Get-FileHash -LiteralPath $to).Hash -eq (Get-FileHash -LiteralPath $from).Hash) { continue }
                New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
                Copy-KitFile $from $to
            } catch { $lost.Add($rel) }
        }
        # Folders this run made for a clean kit over an old top, when nothing is left in them (the backup is in home).
        if ($Layout) {
            foreach ($d in @(if ($homeMade) { Join-Path $KitDir $KitHomeName }) + @(if ($toolsMade) { Join-Path $KitDir $KitToolsName })) {
                if ($d -and (Test-Path -LiteralPath $d) -and -not @(Get-ChildItem -LiteralPath $d -Recurse -File -Force).Count) {
                    try { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction Stop } catch { }
                }
            }
        }
        if ($lost.Count) {
            throw ("Updating failed ($why), and these could not be put back: $(($lost | Select-Object -First 5) -join ', ')" +
                   $(if ($lost.Count -gt 5) { " and $($lost.Count - 5) more" } else { '' }) +
                   ". Copy the files in $Backup back into the kit by hand, or run Update.bat again.")
        }
        if (-not $hadMarker) { Remove-Item -LiteralPath $marker -Force -ErrorAction SilentlyContinue }
        throw "Updating failed, the old files are back in place: $why"
    }
    return $newFiles.Count
}

# --- Going back -------------------------------------------------------------------------

# stay-on-version.txt when it is about this kit's version ($Mine): @{ Stay; Left }, else $null (a file about another
# version, as after the player copied old files in by hand, counts for nothing).
function Get-KitStay([string]$KitDir, [string]$Mine) {
    $file = Join-Path (Get-KitHomeDir $KitDir) $StayFile
    if (-not $Mine -or -not (Test-Path -LiteralPath $file)) { return $null }
    $r = @{ Stay = ''; Left = '' }
    foreach ($line in [System.IO.File]::ReadAllLines($file)) {
        if ($line -match '^\s*stay\s*=\s*(\S+)\s*$' -and (ConvertTo-KitVersion $Matches[1])) { $r.Stay = $Matches[1] }
        if ($line -match '^\s*left\s*=\s*(\S+)\s*$' -and (ConvertTo-KitVersion $Matches[1])) { $r.Left = $Matches[1] }
    }
    if (-not $r.Stay -or -not $r.Left -or (Compare-KitVersion $r.Stay $Mine) -ne 0) { return $null }
    return $r
}

function Write-KitStay([string]$KitDir, [string]$Stay, [string]$Left) {
    [System.IO.File]::WriteAllText((Join-Path (Get-KitHomeDir $KitDir) $StayFile), (
        "# You went back to $Stay on purpose (Revert.bat or Update.bat -Version). Starting the kit does not update to`r`n" +
        "# $Left or older again; a newer release is asked about first. Update.bat goes forward and removes this file.`r`n" +
        "stay=$Stay`r`nleft=$Left`r`n"))
}

# The kit's own files as they are now (kit-relative): what its MANIFEST.txt lists and what of $Also is here, never
# the player's (Test-KitPlayerPath). Exactly what an update replaces or removes, so previous\<version>\ can put it back.
function Get-KitOwnFiles([string]$KitDir, [string[]]$Also) {
    $names = New-Object System.Collections.Generic.List[string]
    $seen = @{}
    $manifest = Join-Path (Get-KitHomeDir $KitDir) 'MANIFEST.txt'
    $from = @($Also) + @((Get-KitHomeRel $KitDir 'VERSION.txt'), (Get-KitHomeRel $KitDir 'MANIFEST.txt'))
    if (Test-Path -LiteralPath $manifest) { $from += @([System.IO.File]::ReadAllLines($manifest) | ForEach-Object { $_.Trim() }) }
    foreach ($rel in $from) {
        if (-not $rel -or $rel.StartsWith('#') -or -not (Test-KitRelativePath $rel) -or (Test-KitPlayerPath $rel)) { continue }
        if ($seen.ContainsKey($rel.ToLowerInvariant())) { continue }
        if (-not [System.IO.File]::Exists([System.IO.Path]::Combine($KitDir, $rel))) { continue }
        $seen[$rel.ToLowerInvariant()] = $true
        $names.Add($rel)
    }
    return ,([string[]]$names.ToArray())
}

# A version that may name a folder (previous\<version>\, backup-<version>\): a release version (ConvertTo-KitVersion),
# with no '..' and no trailing dot, so a damaged or hand-edited VERSION.txt ('(release ..)', '(release ..\..)') never
# becomes a path outside the kit.
function Test-KitSafeVersion([string]$Ver) {
    return [bool](ConvertTo-KitVersion $Ver) -and -not $Ver.Contains('..') -and -not $Ver.EndsWith('.')
}

# Removes a folder, only one directly inside the kit's previous\ (at the top or in home; never the kit, never above it).
function Remove-KitPreviousDir([string]$KitDir, [string]$Path) {
    $roots = @($Previous, "$KitHomeName\$Previous") | ForEach-Object { [System.IO.Path]::GetFullPath((Join-Path $KitDir $_)).TrimEnd('\') }
    $full = [System.IO.Path]::GetFullPath($Path).TrimEnd('\')
    if ($roots -notcontains (Split-Path -Parent $full) -or (Split-Path -Leaf $full) -in '', '.', '..') { throw "Not removed (outside $Previous\): $Path" }
    if (Test-Path -LiteralPath $full) { Remove-Item -LiteralPath $full -Recurse -Force }
}

# Copies $Files of the kit to previous\<version>.part\ (Complete-KitPrevious names it previous\<version>\ once the
# update went through). Returns that folder, or '' for a kit with no version.
function Save-KitPrevious([string]$KitDir, [string]$Ver, [string[]]$Files) {
    if (-not (Test-KitSafeVersion $Ver) -or -not $Files) { return '' }
    $part = Join-Path (Join-Path (Get-KitHomeDir $KitDir) $Previous) "$Ver.part"
    Remove-KitPreviousDir $KitDir $part
    $made = @{}
    foreach ($rel in $Files) { Copy-KitPlain (Join-Path $KitDir $rel) (Join-Path $part $rel) $made }
    return $part
}

# previous\<version>.part\ becomes previous\<version>\ (an older copy of that version goes), and only the last
# $KeepPrevious stay. Returns the folder, or ''.
function Complete-KitPrevious([string]$KitDir, [string]$Part) {
    if (-not $Part -or -not (Test-Path -LiteralPath $Part)) { return '' }
    $dest = $Part.Substring(0, $Part.Length - '.part'.Length)
    Remove-KitPreviousDir $KitDir $dest
    Move-Item -LiteralPath $Part -Destination $dest
    (Get-Item -LiteralPath $dest).LastWriteTime = Get-Date
    Limit-KitPrevious $KitDir (Split-Path -Parent $dest)
    return $dest
}

# Only the last $KeepPrevious versions stay in a previous\ folder ($Root); half-made .part folders go.
function Limit-KitPrevious([string]$KitDir, [string]$Root) {
    if (-not (Test-Path -LiteralPath $Root -PathType Container)) { return }
    Get-ChildItem -LiteralPath $root -Directory -Filter '*.part' -Force | ForEach-Object { try { Remove-KitPreviousDir $KitDir $_.FullName } catch { } }
    @(Get-ChildItem -LiteralPath $Root -Directory -Force | Sort-Object LastWriteTime -Descending | Select-Object -Skip $KeepPrevious) |
        ForEach-Object { try { Remove-KitPreviousDir $KitDir $_.FullName } catch { } }
}

# fix-update-disk-size-0141: every update made a backup-<version>\ and none went, so a kit updated for months held every
# version it had (and an emulator kit each old shader cache). The same rule as previous\ now: only the newest
# $KeepPrevious backup-*\ stay, at the top and in home ($Current, this update's, always stays). Only folders named backup-*
# directly in the kit or its home.
function Limit-KitBackups([string]$KitDir, [string]$Current = '') {
    $cur = if ($Current) { [System.IO.Path]::GetFullPath($Current).TrimEnd('\') } else { '' }
    foreach ($root in @($KitDir, (Join-Path $KitDir $KitHomeName))) {
        if (-not (Test-Path -LiteralPath $root -PathType Container)) { continue }
        $dirs = @(Get-ChildItem -LiteralPath $root -Directory -Filter 'backup-*' -Force -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending)
        $hasCur = [bool]($cur -and @($dirs | Where-Object { $_.FullName.TrimEnd('\') -ieq $cur }).Count)
        $limit = if ($hasCur) { $KeepPrevious - 1 } else { $KeepPrevious }
        $n = 0
        foreach ($d in $dirs) {
            if ($cur -and $d.FullName.TrimEnd('\') -ieq $cur) { continue }
            $n++
            if ($n -le $limit) { continue }
            try { Remove-Item -LiteralPath $d.FullName -Recurse -Force -ErrorAction Stop } catch { }
        }
    }
}

# The versions this kit can go back to without a download: previous\<version>\ (newest first), then the backup-*\
# folders updates left (an update copies every file it replaces or removes there, so one holds that whole version;
# older updaters made only those). Each: @{ Version; Dir }; only complete kits (Test-KitNewKit).
# (a clean kit keeps them in home; a kit half way between the layouts may have them in both places)
function Get-KitKept([string]$KitDir) {
    $dirs = @()
    foreach ($d in @($KitDir, (Join-Path $KitDir $KitHomeName))) {
        $dirs += @(Get-ChildItem -LiteralPath (Join-Path $d $Previous) -Directory -Force -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -notlike '*.part' } | Sort-Object LastWriteTime -Descending)
    }
    foreach ($d in @($KitDir, (Join-Path $KitDir $KitHomeName))) {
        $dirs += @(Get-ChildItem -LiteralPath $d -Directory -Filter 'backup-*' -Force -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending)
    }
    $out = @()
    $seen = @{}
    foreach ($d in $dirs) {
        $v = Get-KitVersion $d.FullName
        if (-not (ConvertTo-KitVersion $v) -or $seen.ContainsKey($v)) { continue }
        if (-not (Test-KitFolder $d.FullName) -or (Test-KitNewKit $d.FullName) -or -not (Test-KitComplete $d.FullName)) { continue }
        $seen[$v] = $true
        $out += , @{ Version = $v; Dir = $d.FullName }
    }
    return , $out
}

# A kept kit folder that holds its whole version: every file its own MANIFEST.txt names is in it (a backup-*\ of an
# update that failed while copying holds only some). One without a MANIFEST.txt (kits before the updater) counts.
function Test-KitComplete([string]$Dir) {
    $manifest = Join-Path (Get-KitHomeDir $Dir) 'MANIFEST.txt'
    if (-not (Test-Path -LiteralPath $manifest)) { return $true }
    foreach ($l in [System.IO.File]::ReadAllLines($manifest)) {
        $rel = $l.Trim()
        if (-not $rel -or $rel.StartsWith('#') -or -not (Test-KitRelativePath $rel) -or (Test-KitPlayerPath $rel)) { continue }
        if (-not (Test-Path -LiteralPath (Join-Path $Dir $rel) -PathType Leaf)) { return $false }
    }
    return $true
}

# How the co-op game changes from kit $A to kit $B: 'same' (only co-op itself: seconds on the next start), 'patches'
# (its co-op patches: the next start updates the game, a few minutes) or 'pin' (another Longshot release or commit:
# built again, 15 to 45 minutes; the start asks first). An emulator kit on either side has no such game: 'same'.
# Longshot 4 kits (Test-KitV4Kit): 'longshot4' (a 0.13 kit to a Longshot 4 one: the next start sets Squadala up beside
# the player's Longshot), 'program' (another Squadala program: the changed parts built again) or 'same' (module only).
function Get-KitGameChange([string]$A, [string]$B) {
    $A = Get-KitHomeDir $A; $B = Get-KitHomeDir $B
    if (Test-KitV4Kit $B) {
        if (-not (Test-KitV4Kit $A)) { return $(if (Test-Path -LiteralPath (Join-Path $A 'emulator')) { 'same' } else { 'longshot4' }) }
        $prog = { param($k) (@('longshot4\squadala-program.json', 'longshot4\Longshot.exe', 'scripts\squadala-builders.json') |
            ForEach-Object { Join-Path $k $_ } | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } |
            ForEach-Object { (Get-FileHash -LiteralPath $_ -Algorithm SHA256).Hash }) -join ',' }
        return $(if ((& $prog $A) -eq (& $prog $B)) { 'same' } else { 'program' })
    }
    $pin = { param($k) (@('PIN', 'TOOLS.txt') | ForEach-Object { @(Get-Content -LiteralPath (Join-Path $k "hookshot\$_") -ErrorAction SilentlyContinue) } |
        Where-Object { $_ -match '^\s*(release|commit)\s*=' } | ForEach-Object { $_.Trim() }) -join "`n" }
    $patches = { param($k) (@(Get-ChildItem -LiteralPath (Join-Path $k 'hookshot\patches') -Filter '*.patch' -File -ErrorAction SilentlyContinue |
        Sort-Object Name | ForEach-Object { (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash })) -join ',' }
    $pa = & $pin $A; $pb = & $pin $B
    if (-not $pa -or -not $pb) { return 'same' }   # (no game of its own on one side: an emulator kit)
    if ($pa -ne $pb) { return 'pin' }
    if ((& $patches $A) -ne (& $patches $B)) { return 'patches' }
    return 'same'
}

function Get-KitGameChangeText([string]$Change, [string]$To) {
    switch ($Change) {
        'pin' { "The co-op game is built again for $To on the next start (Longshot changed between these versions: 15 to 45 minutes; it asks first). Your saves are kept." }
        'patches' { "The next start updates the co-op game for $To (a few minutes). Your saves are kept." }
        'longshot4' { "From $To Squadala runs on Longshot 4: the next start sets it up beside your Longshot (about 3 minutes when Longshot 4 is built on this PC, else about 10). Your saves are copied over once; your 0.13 game folder is left as it is." }
        'program' { "The next start builds the changed parts of the game for $To (about 3 minutes). Your saves are kept." }
        default { 'The co-op game stays as it is (only the co-op part changes, seconds on the next start).' }
    }
}

function Get-KitSameVersionText([string]$To) {
    return [string[]]@(
        "Every player in a session needs the same version: $To does not talk to other versions (the co-op protocol differs).",
        "Tell your friends to go back too (Revert.bat, or Update.bat -Version $To), or they cannot join you, nor you them.")
}

# Yes or no, $Default when no key comes in $Seconds (or no answer comes from a redirected input).
function Read-KitYesNo([string]$Question, [int]$Seconds, [bool]$Default) {
    [void](Show-KitConsole)   # (Squadala.exe's hidden console)
    $hint = if ($Default) { '[Y/n]' } else { '[y/N]' }
    $redirected = $true
    try { $redirected = [Console]::IsInputRedirected } catch { }
    if ($redirected) {
        Write-Host "$Question $hint"
        $line = [Console]::In.ReadLine()
        if (-not $line -or -not $line.Trim()) { return $Default }
        return $line.Trim() -match '^(?i)(y|yes)$'
    }
    Write-Host -NoNewline "$Question $hint (press Y or N; no key in $Seconds s: $(if ($Default) { 'yes' } else { 'no' })) "
    $end = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $end) {
        if ([Console]::KeyAvailable) {
            $key = [Console]::ReadKey($true)
            if ($key.Key -eq 'N') { Write-Host 'n'; return $false }
            if ($key.Key -eq 'Y') { Write-Host 'y'; return $true }
            if ($key.Key -eq 'Enter') { Write-Host $(if ($Default) { 'y' } else { 'n' }); return $Default }
        }
        Start-Sleep -Milliseconds 100
    }
    Write-Host $(if ($Default) { 'y' } else { 'n' })
    return $Default
}

# The tidy-up code: the clean side's own scripts\kit-layout.ps1 (the new kit's going forward, this kit's going back). A
# going back that was stopped half way has moved this kit's own files already: then the copy in home\undo-<version>\ or
# previous\<version>\ (Undo-KitLayoutMove's stage) is used.
function Find-KitLayoutScript([string]$Kit, [string]$Top) {
    $c = @(Join-Path (Get-KitHomeDir $Kit) 'scripts\kit-layout.ps1')
    $c += @(Get-ChildItem -LiteralPath (Join-Path $Top $KitHomeName) -Directory -Filter 'undo-*' -Force -ErrorAction SilentlyContinue |
        ForEach-Object { Join-Path $_.FullName "$KitHomeName\scripts\kit-layout.ps1" })
    $c += @(Get-ChildItem -LiteralPath (Join-Path $Top $Previous) -Directory -Force -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending |
        ForEach-Object { Join-Path $_.FullName "$KitHomeName\scripts\kit-layout.ps1" })
    foreach ($f in $c) { if (Test-Path -LiteralPath $f -PathType Leaf) { return $f } }
    throw "This kit has no scripts\kit-layout.ps1 (it moves the kit's files between the 0.13 and the 0.14 folder layout). Unzip the release you want into a new folder instead."
}

# The updater's own files of a clean kit and where an old-layout kit has them (going back keeps the newer updater).
$UpdaterPlaces = @(@("$KitHomeName\scripts\update.ps1", 'scripts\update.ps1'), @("$KitToolsName\Update.bat", 'Update.bat'), @("$KitToolsName\Revert.bat", 'Revert.bat'))

# Going back across the layout change (a clean kit to 0.13.x or older), before the old version's files are written:
# this kit's newer updater goes into the kept old files the tidy-up will move back (so Update.bat and Revert.bat at the
# top are the newer ones as soon as they are back: a stop after that resumes with this code), then the tidy-up runs
# backwards (Undo-KitLayoutMove: the player's items back to the top, the old version's own files back from
# home\previous\<old>\, this version's to previous\<this>\; a stopped one is finished). A kit that was never tidied (a 0.14
# zip unzipped as it is) gets a section for its player's items first (Add-KitLayoutHomeSection). Then the newer updater
# is put at the old places from previous\<this>\. Needs kit-layout.ps1 loaded. Returns the lines to say.
function Undo-KitLayoutForBack([string]$Dir) {
    for ($j = Read-KitLayoutJournal $Dir; $j; $j = $(if ($j.Start -gt 0) { Read-KitLayoutJournal $Dir $j.Start } else { $null })) {
        foreach ($st in $j.Steps) {
            if ($st[0] -ne 'move' -or -not $st[2]) { continue }
            foreach ($p in $UpdaterPlaces) {
                $now = Join-Path $Dir $p[0]
                $kept = Join-Path $Dir $st[2]
                if ($st[1] -ieq $p[1] -and (Test-Path -LiteralPath $now -PathType Leaf) -and (Test-Path -LiteralPath $kept -PathType Leaf)) { Copy-KitFile $now $kept }
            }
        }
    }
    if (-not (Undo-KitLayoutMove $Dir)) {
        if (-not (Add-KitLayoutHomeSection $Dir) -or -not (Undo-KitLayoutMove $Dir)) { throw 'Could not move this kit''s files back to the old folder layout.' }
    }
    $lines = @($KitLayoutNotes)
    # (Undo-KitLayoutMove left its journal in previous\<this>\: the newest such folder holds this version)
    $new = @(Get-ChildItem -LiteralPath (Join-Path $Dir $Previous) -Directory -Force -ErrorAction SilentlyContinue |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName $KitLayoutJournalName) } | Sort-Object LastWriteTime -Descending | Select-Object -First 1)
    if ($new) {
        foreach ($p in $UpdaterPlaces) {
            $from = Join-Path $new[0].FullName $p[0]
            $to = Join-Path $Dir $p[1]
            if (-not (Test-Path -LiteralPath $from -PathType Leaf)) { continue }
            if ((Test-Path -LiteralPath $to -PathType Leaf) -and (Get-FileHash -LiteralPath $to).Hash -eq (Get-FileHash -LiteralPath $from).Hash) { continue }
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
            Copy-KitFile $from $to
        }
    }
    return , $lines
}

# Puts the kit $Source (an unpacked release, or a kept one) in place of this kit's files ($Dir: the kit folder, the top).
# Keeps this version in previous\<version>\ first (in home). $Back: going back (the updater files stay, coop-options.ini
# is not merged, and stay-on-version.txt is written); else stay-on-version.txt goes. @{ N; Backup; Kept; HadEmu; Game;
# Notes }.
# Across the layout change (design-kit-cleanup K3): to a clean kit from an old one, Install-KitFiles tidies the old top
# with the new kit's kit-layout.ps1 (the old version is then kept in home\previous\<old>\ by the tidy-up's moves); back
# from a clean kit to an old-layout one, the tidy-up runs backwards first (Undo-KitLayoutForBack), which already puts the
# old version back when it is the one going back to, else that version is installed over it as between two old kits.
# $Same: top-relative files the new kit has byte for byte as this kit has them (the changed-files update proved it): left
# in place, neither backed up nor written again.
function Invoke-KitSwitch([string]$Dir, [string]$Source, [string]$To, [string]$Mine, [bool]$Back, [bool]$Unfinished, [string[]]$Same = @()) {
    # A stopped update may have written the new VERSION.txt already: the backup is named
    # after the version that update started from.
    $from = if ($Unfinished) { Get-KitUnfinishedFrom $Dir } else { '' }
    if (-not $from) { $from = $Mine }
    if (-not (Test-KitSafeVersion $from)) { $from = '' }
    $srcClean = $Source -and (Test-Path -LiteralPath $Source) -and (Test-KitClean $Source)
    $curClean = (Test-KitClean $Dir) -or (Test-Path -LiteralPath (Join-Path $Dir "$KitHomeName\$KitLayoutJournalName") -PathType Leaf)
    if ($srcClean -or $curClean) { . (Find-KitLayoutScript $(if ($srcClean) { $Source } else { $Dir }) $Dir) }
    $notes = @()
    $saveFrom = if (-not $Unfinished) { $Mine } else { '' }
    $hadEmu = Test-Path -LiteralPath (Join-Path (Get-KitHomeDir $Dir) 'emulator\lichii.exe')
    if (-not $srcClean -and $curClean) {
        Write-KitMarker $Dir $from $To $true
        Invoke-KitLogAside $Dir { $script:BackNotes = @(Undo-KitLayoutForBack $Dir) }
        $notes = @($script:BackNotes)
        $restored = Get-KitVersion $Dir
        if (-not (Test-KitSafeVersion $restored)) { $restored = '' }
        if ($restored -and (Compare-KitVersion $restored $To) -eq 0) {
            # The tidy-up's moves back were the whole going back.
            Remove-Item -LiteralPath (Join-Path $Dir $InProgress) -Force -ErrorAction SilentlyContinue
            if ($Back) { Write-KitStay $Dir $To $(if ($Mine) { $Mine } else { $To }) }
            return @{ N = 0; Backup = ''; Kept = ''; HadEmu = $hadEmu; Game = (Get-KitGameChange $Dir $Dir); Notes = $notes }
        }
        # A kept version moved back with the player's items (previous\, backup-*\): found again at its new place.
        if (-not $Source -or -not (Test-Path -LiteralPath $Source)) {
            $k = @(Get-KitKept $Dir | Where-Object { (Compare-KitVersion $_.Version $To) -eq 0 }) | Select-Object -First 1
            if (-not $k) { throw "The kept $To was not found after this folder went back to the old layout: run Update.bat -Version $To." }
            $Source = $k.Dir
        }
        $from = $restored; $saveFrom = $restored
    }
    $backup = Join-Path $(if ($srcClean) { Join-Path $Dir $KitHomeName } else { $Dir }) ('backup-' + $(if ($from) { $from } else { 'old' }))
    # (a name in use at the top or in home: across the layout change the tidy-up moves the other one in beside it)
    $leafB = Split-Path -Leaf $backup
    if ((Test-Path -LiteralPath $backup) -or (Test-Path -LiteralPath (Join-Path $Dir $leafB)) -or (Test-Path -LiteralPath (Join-Path $Dir "$KitHomeName\$leafB"))) {
        $backup += '-' + (Get-Date -Format 'yyyyMMdd-HHmmss')
    }
    $h = Get-KitHomeDir $Dir
    # (a Hookshot-only kit has no emulator: the old emulator's cache stays in emulator\user, the player's)
    $newEmu = (Test-Path -LiteralPath (Join-Path $Source 'emulator\lichii.exe')) -and
        (Test-KitEmulatorChanged (Join-Path $h 'emulator\lichii.exe') (Join-Path $Source 'emulator\lichii.exe'))
    $game = Get-KitGameChange $Dir $Source
    # This version, so the player can come back to it (not from a half-done kit: that is no one version; an old top going
    # to a clean kit: the tidy-up moves it to home\previous\<old>\). A stopped update kept it already (previous\<from>.part).
    $crossing = $srcClean -and -not $curClean
    $part = ''
    if (-not $crossing -and $saveFrom) {
        try { $part = Save-KitPrevious $Dir $saveFrom (Get-KitOwnFiles $Dir (Get-KitFiles $Source)) } catch {
            Write-Host "Could not keep $saveFrom in $Previous\ ($(Get-KitErrorText $_)); going on without it."
            $part = ''
        }
    } elseif ($Unfinished -and $from -and -not $crossing) {
        $p = Join-Path (Join-Path (Get-KitHomeDir $Dir) $Previous) "$from.part"
        if ((Test-Path -LiteralPath $p) -and (Test-KitComplete $p)) { $part = $p }
    }
    $keep = if ($Back) { Get-KitUpdaterFiles $srcClean } else { @() }
    try { $n = Install-KitFiles $Source $Dir $backup $To $newEmu $from ([string[]](@($keep) + @($Same))) $Back $srcClean $Back } catch {
        if ($part -and -not $Unfinished) { try { Remove-KitPreviousDir $Dir $part } catch { } }
        throw
    }
    $notes += @($script:LayoutText)
    $kept = ''
    try { $kept = Complete-KitPrevious $Dir $part } catch { }
    try { Limit-KitBackups $Dir $backup } catch { }
    if ($crossing) {
        $prev = Join-Path (Join-Path $Dir $KitHomeName) $Previous
        try { Limit-KitPrevious $Dir $prev } catch { }
        if ($from -and (Test-Path -LiteralPath (Join-Path $prev $from))) { $kept = Join-Path $prev $from }
    }
    $stayPath = Join-Path (Get-KitHomeDir $Dir) $StayFile
    if ($Back) {
        $old = Get-KitStay $Dir $Mine
        $left = if ($old -and (Compare-KitVersion $old.Left $Mine) -gt 0) { $old.Left } else { $Mine }
        if (-not $left) { $left = $To }
        Write-KitStay $Dir $To $left
    } elseif (Test-Path -LiteralPath $stayPath) {
        Remove-Item -LiteralPath $stayPath -Force -ErrorAction SilentlyContinue
    }
    return @{ N = $n; Backup = $backup; Kept = $kept; HadEmu = $hadEmu; Game = $game; Notes = $notes }
}

# Where a kit's Revert.bat is, as the player says it.
function Get-KitRevertName([string]$Dir) {
    if (Test-Path -LiteralPath (Join-Path $Dir "$KitToolsName\Revert.bat")) { return "$KitToolsName\Revert.bat" }
    if (Test-Path -LiteralPath (Join-Path $Dir 'Revert.bat')) { return 'Revert.bat' }
    return 'Update.bat -Revert'
}

# Waits until nothing runs from this kit ($Yes: fails instead).
function Wait-KitNotRunning([string]$Dir) {
    while ($true) {
        $running = Get-KitRunning $Dir
        if (-not $running) { return }
        Write-Host "Close these first (they run from this kit): $(($running | ForEach-Object { $_.Name + '.exe' } | Sort-Object -Unique) -join ', ')"
        if ($Yes) { throw "This kit's game or server is still running: close it, then run this again." }
        Read-Host 'Press Enter when they are closed' | Out-Null
    }
}

# A release by its tag ($Tag, 'v0.10.1'), in the release list or else asked for on its own (older than the
# list's 30); as Select-KitRelease gives it, or $null.
function Find-KitRelease([string]$List, [string]$Tag) {
    $all = @(Read-KitReleaseList $List | ForEach-Object { $_ })
    $rel = @($all | Where-Object { [string]$_.tag_name -ieq $Tag }) | Select-Object -First 1
    if (-not $rel -and -not $Api) {
        try { $rel = Read-KitReleaseList "https://api.github.com/repos/$Repo/releases/tags/$Tag" } catch { $rel = $null }
    }
    if (-not $rel) { return $null }
    return Select-KitRelease @($rel)
}

# Revert.bat (update.ps1 -Revert): back to the newest kept version older than this one. A going back that was stopped
# (its marker, Write-KitMarker -Back) is finished: to the version it was going to.
function Invoke-KitRevert([string]$Dir, [string]$Mine, [bool]$Unfinished) {
    $target = ''
    if ($Unfinished) {
        $mb = Get-KitMarkerBack $Dir
        if (-not $mb) { throw 'An update of this kit did not finish: run Update.bat to finish it first, then Revert.bat.' }
        $target = $mb.To
        if ($mb.From) { $Mine = $mb.From }
        Write-Host "Going back to $target was stopped half way: it is finished now."
    }
    Write-Host "Kit: $Dir"
    Write-Host "This kit: $(if ($Mine) { $Mine } else { 'a test build' })"
    $best = $null
    foreach ($k in @(Get-KitKept $Dir)) {
        if ($target) { if ((Compare-KitVersion $k.Version $target) -eq 0) { $best = $k; break } else { continue } }
        if ($Mine -and (Compare-KitVersion $k.Version $Mine) -ge 0) { continue }
        if (-not $best -or (Compare-KitVersion $k.Version $best.Version) -gt 0) { $best = $k }
    }
    # (a stopped going back across the layout change: the kept version may be half way back to the top; found after the
    # tidy-up has run backwards, Invoke-KitSwitch)
    if (-not $best -and $target -and (Test-Path -LiteralPath (Join-Path $Dir "$KitHomeName\$KitLayoutJournalName"))) { $best = @{ Version = $target; Dir = '' } }
    if (-not $best -and $target) { throw "The kept $target was not found: run Update.bat -Version $target to go back to it." }
    if (-not $best) {
        throw ("This kit keeps no older version (an update keeps the one it replaces, from 0.11 on). To install an older release, " +
               "run Update.bat -Version <tag>, such as: Update.bat -Version v0.10.1 (the tags: https://github.com/$Repo/releases).")
    }
    $to = $best.Version
    if ($best.Dir) { Write-Host "Going back to $to (kept in $($best.Dir))." } else { Write-Host "Going back to $to." }
    foreach ($l in Get-KitSameVersionText $to) { Write-Host $l }
    if ($best.Dir) { Write-Host (Get-KitGameChangeText (Get-KitGameChange $Dir $best.Dir) $to) }
    Write-Host "Your saves, keys, settings and coop-options.ini are kept, and so is $(if ($Mine) { $Mine } else { 'this version' }): Update.bat goes forward again."
    Wait-KitNotRunning $Dir
    if (-not $Yes) {
        $a = Read-Host "Go back to $to? [Y/n]"
        if ($a -and $a.Trim() -notmatch '^(y|yes)$') { Write-Host 'Nothing changed.'; return 0 }
    }
    $r = Invoke-KitSwitch $Dir $best.Dir $to $Mine $true $Unfinished
    foreach ($l in @($r.Notes)) { if ($l) { Write-Host $l } }
    if ($r.N) { Write-Host "Back on $($to): $($r.N) files. The replaced files are in $($r.Backup)." } else { Write-Host "Back on $($to): this folder has its $to files again." }
    foreach ($l in Update-KitStartLinks $Dir) { Write-Host $l }
    if ($script:ShadersMoved) { Write-Host "The emulator changed, so its shader cache was moved to $($r.Backup)\$ShaderCache." }
    Write-Host "Starting the kit stays on $to now; it asks only when a release newer than $(Get-KitStayLeft $Dir $to) comes out. Update.bat goes forward."
    Write-Host 'Tell the others in your session to go back too: everyone needs the same version.'
    return 0
}

function Get-KitStayLeft([string]$Dir, [string]$Ver) {
    $s = Get-KitStay $Dir $Ver
    if ($s) { return $s.Left }
    return $Ver
}

# --- The run ----------------------------------------------------------------------------

function Invoke-KitUpdate {
    # (Update.bat in Tools\ or at the top, an old kit, or this script in a kit's scripts\: the kit folder, Resolve-KitTop)
    $dir = [System.IO.Path]::GetFullPath((Get-KitRunTop))
    if (-not (Test-KitFolder $dir) -and -not (Test-KitUnfinished $dir)) {
        # (the said lines come after "Update failed: ...", whose one line Get-KitErrorText cuts at 200 characters)
        $script:KitFailHint = @(
            $(if ($script:KitNearKits.Count -gt 1) { "This PC has several kits: $($script:KitNearKits -join '; ')." }
              else { 'No kit was found in it or named by Squadala on this PC.' }),
            'Every kit already has an Update.bat: double-click Tools\Update.bat in your kit folder (the folder with',
            '"Start Squadala.bat"), or move this Update.bat into that folder and double-click it there.')
        throw "This Update.bat is not in a kit folder ($dir)."
    }
    if ($dir -ne [System.IO.Path]::GetFullPath((Resolve-KitTop $(if ($Kit) { $Kit } else { Split-Path -Parent $PSScriptRoot })))) {
        Write-Host "This Update.bat is not in a kit folder; it updates the kit it found: $dir"
    }
    $mine = Get-KitVersion $dir
    # (a damaged VERSION.txt: this kit counts as no release, the update goes on, nothing is named after it)
    if ($mine -and -not (Test-KitSafeVersion $mine)) { $mine = '' }
    $unfinished = Test-KitUnfinished $dir
    $have = if ($mine) { $mine } else { 'a test build' }
    $list = if ($Api) { $Api } else { "https://api.github.com/repos/$Repo/releases?per_page=30" }
    # Keys an older updater did not add (not while an update is half done).
    if (-not $unfinished) { Update-KitOptions $dir | Out-Null }
    # Shortcuts to a start file that is gone (the old "Start OoT Co-op.bat" after an update by an older updater) follow
    # the kit's start file (said with -Tidy; -Status prints only its one line).
    # -Status does it after its line is printed (below): the line must not wait for the shortcut scan.
    if (-not $unfinished) { Remove-KitOldExe $dir }
    if (-not $unfinished -and -not $Status) {
        $links = @(Update-KitStartLinks $dir)
        if ($Tidy) { foreach ($l in $links) { Write-Host $l } }
    }
    if ($Tidy) { return 0 }
    # The player went back to this version on purpose: only a release newer than the one they left counts.
    $stay = Get-KitStay $dir $mine
    # A kit with no release in VERSION.txt (a dated test kit) is never told about a release: no notice, no 'newer' line.
    $wanted = { param($tag) $mine -and (Compare-KitVersion $tag $mine) -gt 0 -and (-not $stay -or (Compare-KitVersion $tag $stay.Left) -gt 0) }

    if ($Status) {
        # Straight to stdout: a function's own output would become its return value.
        # (flushed before the shortcut scan: play.ps1 reads this line even when it stops the scan at its time limit)
        if ($unfinished) { [Console]::Out.WriteLine('unfinished'); [Console]::Out.Flush(); return 0 }
        $line = ''
        try { $newest = Select-KitRelease (Read-KitReleaseList $list) } catch {
            $line = 'failed ' + (Get-KitErrorText $_)
        }
        if (-not $line -and $newest -and (& $wanted $newest.Tag)) { $line = "newer $($newest.Tag)" }
        # (nothing to say is a line too, 'current': a check cut off after this point is an answer, not a silence)
        [Console]::Out.WriteLine($(if ($line) { $line } else { 'current' }))
        [Console]::Out.Flush()
        [void](Update-KitStartLinks $dir)
        return 0
    }
    if ($Check) {
        if ($unfinished) {
            Write-Host 'An update of this kit did not finish: close the games and run Update.bat.'
            return 0
        }
        try { $newest = Select-KitRelease (Read-KitReleaseList $list) } catch {
            Write-Host "Could not check for a new version: $(Get-KitErrorText $_)"
            return 0
        }
        if ($newest -and (& $wanted $newest.Tag)) {
            Write-Host "A new version is out: $($newest.Tag) (you have $have). Close the games and run Update.bat."
        } elseif ($stay -and $newest -and (Compare-KitVersion $newest.Tag $mine) -gt 0) {
            Write-Host "You stay on $mine (you went back from $($stay.Left)); $($newest.Tag) is out. Update.bat goes forward again."
        }
        return 0
    }
    # A going back that was stopped (Revert.bat, or Update.bat -Version with an older one) is finished, whatever started
    # this run: to a kept version by Revert's way, else by downloading that release again.
    $goingBack = if ($unfinished) { Get-KitMarkerBack $dir } else { $null }
    if ($goingBack -and -not $Revert) {
        $pending = Test-Path -LiteralPath (Join-Path $dir "$KitHomeName\$KitLayoutJournalName")
        if ($pending -or @(Get-KitKept $dir | Where-Object { (Compare-KitVersion $_.Version $goingBack.To) -eq 0 }).Count) {
            return (Invoke-KitRevert $dir $mine $unfinished)
        }
        Write-Host "Going back to $($goingBack.To) did not finish: it is done again now."
        $Version = $goingBack.To
        if ($goingBack.From) { $mine = $goingBack.From }
    }
    if ($Revert) { return (Invoke-KitRevert $dir $mine $unfinished) }

    Write-Host "Kit: $dir"
    Write-Host "This kit: $have"
    if ($unfinished) { Write-Host 'An update of this kit did not finish: it is done again now.' }
    if ($Version) {
        Write-Host "Looking for release $Version..."
        $newest = Find-KitRelease $list $Version
        if (-not $newest) { throw "No release $Version with a Windows kit was found (the releases: https://github.com/$Repo/releases)." }
    } else {
        Write-Host 'Looking for the newest release...'
        $newest = Select-KitRelease (Read-KitReleaseList $list)
        if (-not $newest) { throw 'No release with a kit was found in the release list.' }
    }
    $script:KitPage = $newest.Page
    $script:KitNewTag = $newest.Tag
    if (-not $Api) {
        foreach ($u in $newest.Zip, $newest.Sum) {
            if (-not (Test-KitDownloadUrl $u $Repo)) { throw "The release list names a download outside this project's releases: $u" }
        }
    }
    $cmp = Compare-KitVersion $newest.Tag $mine
    if (-not $unfinished -and $cmp -eq 0 -and $Version) { Write-Host "This kit is $mine already."; return 0 }
    if (-not $unfinished -and $cmp -le 0 -and -not $Version) {
        Write-Host "You have the newest version ($mine)."
        return 0
    }
    # Going back: an older release by its tag (Update.bat -Version).
    $back = ($cmp -lt 0 -and [bool]$Version) -or [bool]$goingBack
    if ($Launch -and $stay -and -not $Version -and (Get-KitAutoUpdate $dir) -eq 'yes') {
        # (auto_update = ask: the start asked already)
        if (-not (Read-KitYesNo "You went back to $mine on purpose. Co-op $($newest.Tag) is out, newer than $($stay.Left). Update now?" 20 $false)) {
            Write-Host "Staying on $mine. Update.bat updates when you want."
            return 0
        }
    }
    Write-Host ("{0}: {1}, {2:N0} MB.  {3}" -f $(if ($Version) { 'Release' } else { 'Newest' }), $newest.Tag, ($newest.Size / 1MB), $newest.Page)
    if ($back) {
        foreach ($l in Get-KitSameVersionText $newest.Tag) { Write-Host $l }
        Write-Host "This version ($have) is kept in $Previous\: Update.bat goes forward again."
    } elseif ($stay) {
        Write-Host "You went back to $mine on purpose; this goes forward to $($newest.Tag)."
    }

    while ($true) {
        $running = Get-KitRunning $dir
        if (-not $running) { break }
        # Started from Host.bat or Join.bat: this kit's server (a window left open since the last
        # game) is stopped, as it is replaced now and is the old version; Host.bat starts the
        # new one. The emulator is never stopped (the game may not be saved).
        $servers = @($running | Where-Object { $_.Name -ieq 'coop_server' })
        if ($Launch -and $servers.Count) {
            Write-Host "Stopping this kit's co-op server (the old version); hosting again starts the new one."
            $servers | Stop-Process -Force -ErrorAction SilentlyContinue
            $servers | ForEach-Object { try { $_.WaitForExit(5000) | Out-Null } catch { } }
            continue
        }
        Write-Host "Close these first (they run from this kit): $(($running | ForEach-Object { $_.Name + '.exe' } | Sort-Object -Unique) -join ', ')"
        if ($Yes) { throw "This kit's emulator or server is still running: close it, then start the kit (""Start Squadala.bat"", Host.bat or Join.bat) or Update.bat again." }
        Read-Host 'Press Enter when they are closed' | Out-Null
    }
    if (-not $Yes) {
        $verb = if ($back) { 'Go back' } else { 'Update' }
        $a = Read-Host "$verb to $($newest.Tag)? Your saves, keys, settings and coop-options.ini are kept. [Y/n]"
        if ($a -and $a.Trim() -notmatch '^(y|yes)$') { Write-Host 'Nothing changed.'; return 0 }
    }

    $work = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-update-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
    New-Item -ItemType Directory -Force -Path $work | Out-Null
    # (the seconds of the update in its log: row speed-updates-0144)
    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    try {
        $zip = Join-Path $work "oot-coop-$($newest.Tag).zip"
        $sum = "$zip.sha256"
        # The changed-files zip when this kit is the release it was made from (Get-KitReleaseDelta); any problem with it: the
        # whole zip, as before.
        $newKit = ''; $same = @()
        $delta = if (-not $back -and -not $unfinished -and $mine -and (Test-KitClean $dir) -and (Get-KitUpdateChanged $dir)) { Get-KitReleaseDelta $newest $mine } else { $null }
        if ($delta -and -not $Api -and -not ((Test-KitDownloadUrl $delta.Zip $Repo) -and (Test-KitDownloadUrl $delta.Sum $Repo))) { $delta = $null }
        if ($delta) {
            Write-Host ('Downloading only what changed since {0} ({1:N1} MB)...' -f $mine, ($delta.Size / 1MB))
            try {
                $d = Get-KitDeltaKit $dir $delta $mine $newest.Tag $work
                if (-not (Test-KitFolder $d.Kit)) { throw 'it makes no kit' }
                $why = Test-KitNewKit $d.Kit
                if ($why) { throw "it makes no co-op kit ($why)" }
                $newKit = $d.Kit; $same = @($d.Same)
                Write-Host "Every file checked against the release's list: $(@($same).Count) unchanged files stay as they are."
            } catch {
                Write-Host "The changed-files update cannot be used ($(Get-KitErrorText $_)): downloading the whole kit."
            }
        }
        if (-not $newKit) {
            Write-Host 'Downloading...'
            Get-KitDownload $newest.Sum $sum
            Get-KitDownload $newest.Zip $zip
            $want = Read-KitSha256 $sum
            $got = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
            if ($got -ne $want) { throw "The download is damaged (SHA-256 $got, the release says $want). Nothing changed; try again." }
            Write-Host "SHA-256 checked: $got"
            # (the signature is checked beside the unpacking; its answer is waited for before anything is installed)
            $sig = Start-KitSignature $dir $zip
            try {
                $unpacked = Join-Path $work 'kit'
                New-Item -ItemType Directory -Force -Path $unpacked | Out-Null
                $uz = Expand-KitZip $zip $unpacked
                if ($uz) { throw "Unpacking failed ($uz). Nothing changed." }
                $newKit = Get-KitUnpackedRoot $unpacked
                if (-not (Test-KitFolder $newKit)) { throw 'The release zip holds no kit. Nothing changed.' }
                $why = Test-KitNewKit $newKit
                if ($why) { throw "The release zip is not a co-op kit ($why). Nothing changed." }
            } catch { Stop-KitSignature $sig; throw }
            if ((Wait-KitSignature $sig) -eq 'good') { Write-Host 'Signature checked: signed by this project''s release workflow.' }
        }

        # The version kept for Revert: a stopped update may have written the new VERSION.txt already ($mine is then the new
        # one), so it is the one that update started from, as Invoke-KitSwitch names the backup.
        $keptVer = if ($unfinished) { Get-KitUnfinishedFrom $dir } else { '' }
        if (-not $keptVer) { $keptVer = $mine }
        $tReady = $clock.Elapsed.TotalSeconds
        $r = Invoke-KitSwitch $dir $newKit $newest.Tag $mine $back $unfinished $same
        $n = $r.N; $backup = $r.Backup
        foreach ($l in @($r.Notes)) { if ($l) { Write-Host $l } }
        # After the install: an emulator kit updated to a Hookshot-only one has the new launcher now.
        $hsOnly = [bool](Get-KitStartFile $dir)
        if ($n) { Write-Host "$(if ($back) { 'Went back' } else { 'Updated' }) to $($newest.Tag): $n files. The replaced files are in $backup (delete it once the new version works)." }
        else { Write-Host "Went back to $($newest.Tag): this folder has its $($newest.Tag) files again." }
        $tAll = $clock.Elapsed.TotalSeconds
        Write-Host ('Update time: {0:N1} s ({1}download and checks {2:N1} s, install {3:N1} s).' -f $tAll, $(if ($same.Count) { 'changed files, ' } else { '' }), $tReady, ($tAll - $tReady))
        if ($script:ShadersMoved) {
            Write-Host "The emulator changed, so its old shader cache was moved to $backup\$ShaderCache. The first minutes of play may stutter while a new one is built."
        } elseif ($unfinished -and -not (Test-Path -LiteralPath (Join-Path $dir $ShaderCache))) {
            # The stopped run moved it already, into its own backup folder.
            foreach ($s in Get-KitBackedUpShaders $dir) {
                Write-Host "The old shader cache, moved by the update that stopped, is in $s."
            }
        }
        foreach ($l in Complete-KitHookshotOnly $dir $r.HadEmu) { Write-Host $l }
        if ($hsOnly -and $r.Game -ne 'same') { Write-Host (Get-KitGameChangeText $r.Game $newest.Tag) }
        if ($script:PackToolChanged) {
            if ($hsOnly) { Write-Host 'The puppet pack tool changed: "Start Squadala.bat" makes the pack again when it starts.' }
            else { Write-Host 'The puppet pack tool changed: run make-puppet-pack.cmd once more before you play, for the other players'' sounds and the latest puppet fixes.' }
        }
        if ($back) {
            Write-Host "Starting the kit stays on $($newest.Tag) now; it asks only when a release newer than $(Get-KitStayLeft $dir $newest.Tag) comes out. Update.bat goes forward."
            Write-Host 'Tell the others in your session to go back too: everyone needs the same version.'
        } else {
            if ($r.Kept) {
                $rel = $r.Kept.Substring($dir.TrimEnd('\').Length).TrimStart('\')
                Write-Host "Changed your mind? $(Get-KitRevertName $dir) goes back to $keptVer (kept in $rel)."
            }
            Write-Host 'Every player needs the same version: tell the others to update too.'
        }
        if ($Launch) { return 3 }
        return 0
    } finally {
        Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
    }
}

# Squadala.exe's hidden console (design-launcher-exe-0144): a question shows it, as console-mode.ps1 Show-KitConsole
# does (this file runs alone from a temp file, so it carries this short copy; never fails).
function Show-KitConsole {
    if ($env:OOT_COOP_CONSOLE_HIDDEN -ne '1') { return $false }
    $env:OOT_COOP_CONSOLE_HIDDEN = ''
    try {
        $name = New-Object System.Reflection.AssemblyName 'OotCoopUpdateShow'
        $asm = [System.Reflection.Emit.AssemblyBuilder]::DefineDynamicAssembly($name, 'Run')
        $type = $asm.DefineDynamicModule('OotCoopUpdateShow').DefineType('OotCoopUpdateShow', 'Public, Class')
        $type.DefinePInvokeMethod('GetConsoleWindow', 'kernel32.dll', 'Public, Static, PinvokeImpl', 'Standard', [IntPtr], [Type[]]@(), 'Winapi', 'Unicode').SetImplementationFlags('PreserveSig')
        $type.DefinePInvokeMethod('ShowWindow', 'user32.dll', 'Public, Static, PinvokeImpl', 'Standard', [bool], [Type[]]@([IntPtr], [int]), 'Winapi', 'Unicode').SetImplementationFlags('PreserveSig')
        $native = $type.CreateType()
        $h = $native::GetConsoleWindow()
        if ($h -eq [IntPtr]::Zero) { return $false }
        return [bool]$native::ShowWindow($h, 1)
    } catch { return $false }
}
function Read-Host { [void](Show-KitConsole); Microsoft.PowerShell.Utility\Read-Host @args }

# QuickEdit off in this window: a click in it would pause the update (issue #68). The same function as
# console-mode.ps1 (this file runs alone from a temp file, so it carries its own copy; update_test.ps1 checks they match).
function Disable-KitQuickEdit {
    try {
        $name = New-Object System.Reflection.AssemblyName 'OotCoopConsoleMode'
        $asm = [System.Reflection.Emit.AssemblyBuilder]::DefineDynamicAssembly($name, 'Run')
        $type = $asm.DefineDynamicModule('OotCoopConsoleMode').DefineType('OotCoopConsoleMode', 'Public, Class')
        foreach ($m in @(@('CreateFileW', [IntPtr], @([string], [uint32], [uint32], [IntPtr], [uint32], [uint32], [IntPtr])),
                @('GetConsoleMode', [bool], @([IntPtr], [uint32].MakeByRefType())),
                @('SetConsoleMode', [bool], @([IntPtr], [uint32])),
                @('CloseHandle', [bool], @([IntPtr])))) {
            $type.DefinePInvokeMethod($m[0], 'kernel32.dll', 'Public, Static, PinvokeImpl', 'Standard', $m[1],
                [Type[]]$m[2], 'Winapi', 'Unicode').SetImplementationFlags('PreserveSig')   # (else the result is lost)
        }
        $native = $type.CreateType()
        # GENERIC_READ | GENERIC_WRITE, shared for reading and writing, OPEN_EXISTING
        $in = $native::CreateFileW('CONIN$', [uint32]3221225472, [uint32]3, [IntPtr]::Zero, [uint32]3, [uint32]0, [IntPtr]::Zero)
        if ($in -eq [IntPtr]::Zero -or $in -eq [IntPtr]-1) { return $false }
        try {
            $mode = [uint32]0
            if (-not $native::GetConsoleMode($in, [ref]$mode)) { return $false }
            # ENABLE_QUICK_EDIT_MODE (0x40) off; ENABLE_EXTENDED_FLAGS (0x80) on, without it the change is ignored.
            $new = [uint32](($mode -band 0xFFFFFFBF) -bor 0x80)
            return [bool]$native::SetConsoleMode($in, $new)
        } finally { [void]$native::CloseHandle($in) }
    } catch { return $false }
}

# Update.bat's last step, after an update and also when the kit is the newest already: the game's co-op parts this kit
# pins (the module, the puppet pack, the randomizer OOTRR in the game's tools\ootrr, seeds to build again) are put in now,
# by the kit's OWN scripts\hookshot-build.ps1 -Repair (the version just installed, not this updater's), while the game is
# closed. Before, only the next "Start Squadala.bat" did it, and a failure there was one line in a window that closes:
# Velvet's kit (2026-11-19) played on with no OOTRR, the randomizer broken, after an Update.bat that "worked".
# A kit with no Longshot game or no hookshot-build.ps1 has nothing to repair. Returns the repair's exit code (0: fine or
# nothing to do); never throws.
# A Longshot 4 kit (Test-KitV4Kit) has no game of its own: its start puts the module in and builds (seconds when only
# co-op changed), so nothing runs here (its hookshot-build.ps1 would build a 0.13 game).
function Invoke-KitGameRepair([string]$KitDir) {
    try {
        $KitDir = Get-KitHomeDir $KitDir
        if (Test-KitV4Kit $KitDir) {
            Write-Host 'Start Squadala.bat puts the new co-op files into your Squadala game when it starts next (seconds when only co-op changed).'
            return 0
        }
        $build = Join-Path $KitDir 'scripts\hookshot-build.ps1'
        if (-not (Test-Path -LiteralPath (Join-Path $KitDir 'hookshot\PIN')) -or -not (Test-Path -LiteralPath $build)) { return 0 }
        if (-not (Select-String -LiteralPath $build -SimpleMatch '[switch]$Repair' -Quiet)) { return 0 }   # (an older kit's script)
        if (@(Get-KitRunning $KitDir).Count) {
            Write-Host 'The game is running from this kit: close it, then run Update.bat again so it can check the game''s co-op parts and the randomizer.'
            return 0
        }
        Write-Host ''
        Write-Host 'Checking the game''s co-op parts and the randomizer...'
        $ps = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe"
        # (Start-Process in this window: its questions (the pack's game file) reach the player, and its lines never
        # become this function's return value as `& powershell` output would)
        $p = Start-Process -FilePath $ps -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', """$build""", '-Repair') -NoNewWindow -Wait -PassThru
        $code = $p.ExitCode
        if ($code -ne 0) { Write-Host 'The game could not be repaired now (above: why). "Start Squadala.bat" tries again at its next start.' }
        return $code
    } catch {
        Write-Host "The game's co-op parts were not checked: $($_.Exception.Message)"
        return 1
    }
}

# The window's lines into the start log (player report 266; kit-paths.ps1 Start-KitStartLog, which this copy cannot
# dot-source: it runs from a copy in TEMP while the kit's own files are replaced): appended to the file of the start
# that runs this (OOT_COOP_START_LOG, play.ps1 stopped its own meanwhile), or, from Update.bat, a new
# <kit>\hookshot\logs\start-log.txt with the one before kept as start-log.1.txt. Not for -Check, -Status or -Tidy (a
# start's quiet look while its own log is open). Never stops the update.
$KitUpdateLog = ''
# Not in a kit (Update.bat dropped in another folder, no kit found): Update-log.txt beside Update.bat ($Fallback).
function Start-KitUpdateLog([string]$KitDir, [string]$Fallback = '') {
    try {
        $log = $env:OOT_COOP_START_LOG
        if (-not $log -and $KitDir -and -not (Test-Path -LiteralPath (Join-Path $KitDir 'hookshot') -PathType Container) -and
            $Fallback -and (Test-Path -LiteralPath $Fallback -PathType Container)) {
            $log = Join-Path $Fallback 'Update-log.txt'
        }
        if (-not $log) {
            if (-not $KitDir -or -not (Test-Path -LiteralPath (Join-Path $KitDir 'hookshot') -PathType Container)) { return $false }
            $logDir = Join-Path $KitDir 'hookshot\logs'
            $log = Join-Path $logDir 'start-log.txt'
            New-Item -ItemType Directory -Force -Path $logDir | Out-Null
            if (Test-Path -LiteralPath $log) { Move-Item -LiteralPath $log -Destination (Join-Path $logDir 'start-log.1.txt') -Force -ErrorAction Stop }
        }
        Start-Transcript -LiteralPath $log -Append -Force -ErrorAction Stop | Out-Null
        $script:KitUpdateLog = $log
        return $true
    } catch {
        return $false
    }
}

if (-not $NoRun) {
    if (-not ($Check -or $Status -or $Tidy)) {
        [void](Disable-KitQuickEdit)
        # (where hookshot\logs\ is now: an old top's until the tidy-up moves it to home, so a stopped update goes on with
        # the same log, and never makes a second hookshot\logs\ beside a moved one: the resumed move then stops on it)
        $logTop = Get-KitRunTop
        $logAt = if (Test-Path -LiteralPath (Join-Path $logTop "$KitHomeName\hookshot\logs") -PathType Container) { Join-Path $logTop $KitHomeName }
                 elseif (Test-Path -LiteralPath (Join-Path $logTop 'hookshot') -PathType Container) { $logTop } else { Get-KitHomeDir $logTop }
        $fallback = if ((Test-KitFolder $logTop) -or (Test-KitUnfinished $logTop)) { '' } elseif ($Kit) { [System.IO.Path]::GetFullPath($Kit).TrimEnd('\') } else { '' }
        [void](Start-KitUpdateLog $logAt $fallback)
    }
    try {
        $code = Invoke-KitUpdate
        # (not for play.ps1's -Launch, whose new play.ps1 does the same step next, nor going back: the older kit's start does)
        if ($code -eq 0 -and -not ($Check -or $Status -or $Tidy -or $Launch -or $Revert)) {
            $kitDir = Get-KitRunTop
            if (Test-Path -LiteralPath $kitDir) { [void](Invoke-KitGameRepair ([System.IO.Path]::GetFullPath($kitDir))) }
        }
        exit $code
    } catch {
        if ($Check -or $Status -or $Tidy) { exit 0 }
        Write-Host "$(if ($Revert) { 'Going back failed' } else { 'Update failed' }): $(Get-KitErrorText $_)"
        # (play.ps1's 'update: failed: ...' line in logs\update-starts.txt: rca-old-version-installs-0152)
        if ($env:OOT_COOP_UPDATE_RESULT) { try { [System.IO.File]::WriteAllText($env:OOT_COOP_UPDATE_RESULT, (Get-KitErrorText $_)) } catch { } }
        foreach ($l in @($script:KitFailHint)) { if ($l) { Write-Host $l } }
        if (-not $Revert) { foreach ($l in Get-KitManualSteps $script:KitPage $script:KitNewTag) { Write-Host $l } }
        if ($script:KitUpdateLog -and -not $env:OOT_COOP_START_LOG) {
            Write-Host "Asking for help? Send this file (it holds this window's lines): $($script:KitUpdateLog)"
        }
        exit 1
    }
}
