# The release choice and new-kit check of the v0.13.7 kit's updater, as released (git show
# v0.13.7:tools/release/kit/scripts/update.ps1, these functions unchanged): update_test.ps1 checks that the
# 0.11.3-0.13.7 kits out there never take a 0.14 clean kit (named Squadala-<tag>-windows.sha256, design-kit-cleanup Q1)
# and take the 0.13.8 bridge instead, and that their new-kit check would refuse a clean kit.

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
function Get-KitVersion([string]$KitDir) {
    $file = Join-Path $KitDir 'VERSION.txt'
    if (-not (Test-Path -LiteralPath $file)) { return '' }
    foreach ($line in [System.IO.File]::ReadAllLines($file)) {
        if ($line -match '\(release ([^)]+)\)') { return $Matches[1] }
        if ($line -match '^kit: (?:Squadala|oot-coop)-(v\d[^ ]*)') { return $Matches[1] }
    }
    return ''
}

# True when an update of this kit started and did not finish.
function Test-KitUnfinished([string]$KitDir) {
    return Test-Path -LiteralPath (Join-Path $KitDir $InProgress)
}

# The version a stopped update started from, from update-in-progress.txt ("... this kit from
# v0.1.0-beta4.1 to ..."); '' when there is no marker or it does not say (older updaters).
# VERSION.txt may already be the new one then, so the backup is named after this one.
function Get-KitUnfinishedFrom([string]$KitDir) {
    $file = Join-Path $KitDir $InProgress
    if (-not (Test-Path -LiteralPath $file)) { return '' }
    $text = [System.IO.File]::ReadAllText($file)
    if ($text -match '\bfrom (v\d[0-9A-Za-z.-]*) to ' -and (ConvertTo-KitVersion $Matches[1])) { return $Matches[1] }
    return ''
}

# Shader caches an earlier update moved into a backup-*\ folder of the kit (full paths).
function Get-KitBackedUpShaders([string]$KitDir) {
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

# How to update by hand, for every failure message.
function Get-KitManualSteps([string]$Page) {
    $where = if ($Page -and $Page -match '^https://') { $Page } else { "https://github.com/$Repo/releases" }
    return [string[]]@(
        'To update by hand:',
        "  1. Close the games and the server window, and download the newest Squadala-...-windows.zip from $where",
        '  2. Unzip it to a new folder with a short path, such as C:\Squadala-new.',
        '  3. Copy the folder emulator\user (keys, firmware, saves, settings, your name, the puppet pack)',
        '     and the file coop-options.ini from this kit into the new folder. Missing switches are added',
        '     to coop-options.ini when you start the new kit.',
        '  4. Play from the new folder ("Start Squadala.bat", or Host.bat / Join.bat in an emulator kit).')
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
function Get-KitReleaseZip($Release, [string]$Tag) {
    foreach ($n in "Squadala-$Tag-windows.zip", "oot-coop-$Tag-windows.zip", "oot-coop-$Tag.zip") {
        $zip = @($Release.assets) | Where-Object { $_.name -eq $n } | Select-Object -First 1
        $sum = @($Release.assets) | Where-Object { $_.name -eq "$n.sha256" } | Select-Object -First 1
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
                       Size = [long]$zip.size; Page = [string]$r.html_url }
        }
    }
    return $best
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

# Why an unpacked release must not be installed, or ''. An emulator kit: its emulator (Test-KitEmulator).
# A Hookshot-only kit: the co-op module, the Hookshot pin, the launcher and its script.
function Test-KitNewKit([string]$Dir) {
    if (Test-Path -LiteralPath (Join-Path $Dir 'emulator')) { return (Test-KitEmulator (Join-Path $Dir 'emulator\lichii.exe')) }
    foreach ($f in 'hookshot\hookshot_coop.dll', 'hookshot\PIN', 'scripts\start.ps1') {
        if (-not (Test-Path -LiteralPath (Join-Path $Dir $f))) { return "it has no $f" }
    }
    if (-not (Get-KitStartFile $Dir)) { return 'it has no Start Squadala.bat' }
    return ''
}
