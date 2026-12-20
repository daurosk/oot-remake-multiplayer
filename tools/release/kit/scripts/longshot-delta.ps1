# The Squadala builder (our Longshot.exe) into its version folder (design-longshot4-install, phase I2), dot-sourced by
# longshot-install.ps1. squadala-builders.json (made by CI's squadala-builder workflow, tools/release/squadala_builder.py)
# lists, per platform, the full file and, per stock Longshot release's SHA-256, a zstd delta from it.
#
#   . scripts\longshot-delta.ps1
#   $m = Read-SquadalaBuilders <kit>\scripts\squadala-builders.json
#   $r = Install-SquadalaBuilder -Manifest $m -OutDir <Squadala home>\longshot-4.2.0 -Zstd <kit>\scripts\zstd.exe `
#           [-Base <their Longshot.exe> -BaseSha256 <longshot_release.json's full.sha256>]
#   $r: Via (present | delta | full), Sha256 (the file AS RELEASED, what install.json keeps), Windowed, BaseTag,
#       Downloaded (bytes). Throws when not even the full file could be had; nothing old is replaced before the new
#       program is whole and checked.
#
# Row bs-14 (design-build-seconds-0144 3.12): the program Squadala itself put in OutDir before (an earlier release's,
# and <program>.previous: the one a game was last built with) is tried first: the list carries deltas from the last 2
# released Squadala programs (base squadala-<version>), found by that program's released SHA-256. A missing or failed
# one goes on to the player's Longshot's delta, then the whole file: today's path, so nothing is lost.
#
# The player's Longshot is only read: its program's bytes, as released (a fetched Windows program was made windowed:
# PE subsystem 2; Longshot's release crate install.rs as_released turns it back to 3 before comparing), go to a temporary
# file of ours. The delta is decoded with the kit's own zstd.exe and `-d --long=31` (a --long=31 delta is refused
# without it); the result's SHA-256 must be the manifest's, else the full file is downloaded (one file, two transports).
# On Windows the program is then made windowed (subsystem 2), as Longshot's own fetch installs it, so no console window
# opens behind the game.

# A PE image's subsystem set to $To (2 windowed, 3 console); returns what it was. Throws for anything else.
function Set-SquadalaPeSubsystem([byte[]]$Bytes, [int]$To) {
    if ($Bytes.Length -lt 0x40 -or $Bytes[0] -ne 0x4D -or $Bytes[1] -ne 0x5A) { throw 'the Windows program is not a PE image' }
    $pe = [BitConverter]::ToInt32($Bytes, 0x3C)
    if ($pe -lt 0 -or $pe + 24 + 70 -gt $Bytes.Length -or $Bytes[$pe] -ne 0x50 -or $Bytes[$pe + 1] -ne 0x45 -or $Bytes[$pe + 2] -ne 0 -or $Bytes[$pe + 3] -ne 0) {
        throw 'the Windows program is not a PE image'
    }
    $magic = [BitConverter]::ToUInt16($Bytes, $pe + 24)
    if ($magic -ne 0x10B -and $magic -ne 0x20B) { throw 'the Windows program has no optional header' }
    $at = $pe + 24 + 68
    $was = [BitConverter]::ToUInt16($Bytes, $at)
    if ($was -ne 2 -and $was -ne 3) { throw "the Windows program's subsystem is $was, not a console's or a window's" }
    $Bytes[$at] = [byte]($To -band 0xFF); $Bytes[$at + 1] = [byte](($To -shr 8) -band 0xFF)
    return [int]$was
}

function Get-SquadalaBytesSha256([byte[]]$Bytes) {
    $h = [System.Security.Cryptography.SHA256]::Create()
    try { return (($h.ComputeHash($Bytes) | ForEach-Object { $_.ToString('x2') }) -join '') } finally { $h.Dispose() }
}

# The bytes of the program at $Path as the full file released with SHA-256 $Sha256: as they are, or a windowed
# Windows program turned back to the console one. $null when neither is that file (another or a changed program).
function Get-SquadalaReleasedBytes([string]$Path, [string]$Sha256) {
    $Sha256 = $Sha256.ToLowerInvariant()
    $b = [System.IO.File]::ReadAllBytes($Path)
    if ((Get-SquadalaBytesSha256 $b) -eq $Sha256) { return , $b }
    try { $was = Set-SquadalaPeSubsystem $b 3 } catch { return $null }
    if ($was -eq 2 -and (Get-SquadalaBytesSha256 $b) -eq $Sha256) { return , $b }
    return $null
}

function Read-SquadalaBuilders([string]$Path) {
    $m = Get-Content -LiteralPath $Path -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($m.v -ne 1 -or -not $m.platforms -or -not $m.url) { throw "$Path is not a squadala-builders.json this kit reads" }
    return $m
}

function Get-SquadalaPlatform { if ($env:OS -eq 'Windows_NT') { 'windows-x64' } else { 'linux-x64' } }

# The manifest's delta for a base's released SHA-256, $null when it has none.
function Find-SquadalaDelta($Manifest, [string]$Platform, [string]$BaseSha256) {
    $p = $Manifest.platforms.$Platform
    if (-not $p -or -not $BaseSha256 -or -not $p.deltas) { return $null }
    $d = $p.deltas.PSObject.Properties[$BaseSha256.ToLowerInvariant()]
    if ($d) { return $d.Value }
    return $null
}

# (bs-14) The program Squadala installed before at $Path as a delta base: { Delta; Bytes (as released) } when the
# list has a delta from its released bytes (as they are, or a windowed Windows program turned back), else $null.
function Find-SquadalaOwnBase($Manifest, [string]$Platform, [string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $null }
    try { $b = [System.IO.File]::ReadAllBytes($Path) } catch { return $null }
    $d = Find-SquadalaDelta $Manifest $Platform (Get-SquadalaBytesSha256 $b)
    if (-not $d -and $Platform -eq 'windows-x64') {
        try { $was = Set-SquadalaPeSubsystem $b 3 } catch { return $null }
        if ($was -eq 2) { $d = Find-SquadalaDelta $Manifest $Platform (Get-SquadalaBytesSha256 $b) }
    }
    if (-not $d) { return $null }
    return [pscustomobject]@{ Delta = $d; Bytes = $b }
}

# What a delta's base is called to the player: 'your Squadala 0.14.3' or 'your Longshot v4.1.0' (any base of PIN-v4).
function Get-SquadalaBaseWords([string]$Base) {
    if ($Base -like 'squadala-*') { return "your Squadala $($Base.Substring(9))" }
    return "your Longshot $Base"
}

# One delta tried: its file downloaded, decoded with the kit's zstd on $Released (the base's bytes as released) into
# $Made and checked against the full file's SHA-256. Returns { Why ('' when $Made is the released file); Downloaded }.
function Invoke-SquadalaDelta($Manifest, $Delta, [byte[]]$Released, [string]$Stage, [string]$Made, [string]$Zstd, [string]$Sha256, [scriptblock]$Download) {
    $r = [pscustomobject]@{ Why = ''; Downloaded = [long]0 }
    $baseFile = Join-Path $Stage 'base'
    $dfile = Join-Path $Stage $Delta.name
    try {
        [System.IO.File]::WriteAllBytes($baseFile, $Released)
        $r.Why = & $Download ($Manifest.url + $Delta.name) $dfile $Delta.sha256
        if (-not $r.Why) {
            $r.Downloaded = [long]$Delta.size
            $out = & $Zstd @($Manifest.decode) '-q' '-f' "--patch-from=$baseFile" $dfile '-o' $Made 2>&1
            if ($LASTEXITCODE -ne 0) {
                $r.Why = "zstd could not apply it ($(($out | Out-String).Trim()))"
            } elseif ((Get-FileHash -LiteralPath $Made -Algorithm SHA256).Hash.ToLowerInvariant() -ne $Sha256) {
                $r.Why = 'the result is not the released file (SHA-256 differs)'
            }
        }
    } finally {
        Remove-Item -LiteralPath $baseFile, $dfile -Force -ErrorAction SilentlyContinue
    }
    if ($r.Why) { Remove-Item -LiteralPath $Made -Force -ErrorAction SilentlyContinue }
    return $r
}

function Format-SquadalaSize([long]$Bytes) {
    if ($Bytes -ge 1MB) { return ('{0:N0} MB' -f [Math]::Ceiling($Bytes / 1MB)) }
    return ('{0:N0} KB' -f [Math]::Ceiling($Bytes / 1KB))
}

function Install-SquadalaBuilder {
    param(
        [Parameter(Mandatory)] $Manifest,
        [Parameter(Mandatory)] [string]$OutDir,
        [Parameter(Mandatory)] [string]$Zstd,
        [string]$Base = '',
        [string]$BaseSha256 = '',
        [string]$Platform = (Get-SquadalaPlatform),
        # { param($Url, $To, $Sha256) ... } returning '' when $To is there and right, else why not. Default: the kit's
        # Get-KitDownload (kit-paths.ps1).
        [scriptblock]$Download = $null,
        [scriptblock]$Say = { param($Line) Write-Host $Line }
    )
    $p = $Manifest.platforms.$Platform
    if (-not $p) { throw "squadala-builders.json has no Squadala builder for $Platform" }
    $full = $p.full
    $windows = $Platform -eq 'windows-x64'
    $program = Join-Path $OutDir $p.program
    if (-not $Download) {
        if (-not (Get-Command Get-KitDownload -ErrorAction SilentlyContinue)) { throw 'no downloader: dot-source kit-paths.ps1 first' }
        $Download = { param($Url, $To, $Sha256) Get-KitDownload @($Url) $To $Sha256 }
    }
    $result = [pscustomobject]@{ Via = 'present'; Sha256 = $full.sha256; Windowed = $windows; BaseTag = $null; Downloaded = [long]0; Program = $program }

    # Already there (its bytes as released are the manifest's): nothing to do.
    if ((Test-Path -LiteralPath $program) -and (Get-SquadalaReleasedBytes $program $full.sha256)) { return $result }

    New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
    $stage = Join-Path $OutDir '.squadala-fetch'
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $stage | Out-Null
    try {
        $made = Join-Path $stage $full.name
        $said = $false
        # (bs-14) the program Squadala installed before, then the one a game was last built with: the smallest delta
        foreach ($own in @($program, "$program.previous")) {
            if ($result.Via -eq 'delta') { break }
            $ob = Find-SquadalaOwnBase $Manifest $Platform $own
            if (-not $ob) { continue }
            & $Say "Downloading the Squadala builder: $(Format-SquadalaSize $ob.Delta.size) (made from $(Get-SquadalaBaseWords $ob.Delta.base); the whole file would be $(Format-SquadalaSize $full.size))."
            $t = Invoke-SquadalaDelta $Manifest $ob.Delta $ob.Bytes $stage $made $Zstd $full.sha256 $Download
            $result.Downloaded += $t.Downloaded
            if ($t.Why) { & $Say "The small download did not work ($($t.Why))." }
            else { $result.Via = 'delta'; $result.BaseTag = [string]$ob.Delta.base }
            $ob = $null
        }
        $delta = Find-SquadalaDelta $Manifest $Platform $BaseSha256
        if ($result.Via -eq 'delta') {
            # (made from the program Squadala had: the player's Longshot is not read)
        } elseif ($delta -and $Base -and (Test-Path -LiteralPath $Base)) {
            $why = ''
            $released = Get-SquadalaReleasedBytes $Base $BaseSha256
            if (-not $released) {
                $why = "your Longshot's program is not the $($delta.base) release file (changed since it was installed)"
            } else {
                & $Say "Downloading the Squadala builder: $(Format-SquadalaSize $delta.size) (made from your Longshot $($delta.base); the whole file would be $(Format-SquadalaSize $full.size))."
                $t = Invoke-SquadalaDelta $Manifest $delta $released $stage $made $Zstd $full.sha256 $Download
                $released = $null
                $result.Downloaded += $t.Downloaded
                $why = $t.Why
                if (-not $why) { $result.Via = 'delta'; $result.BaseTag = $delta.base }
            }
            if ($result.Via -ne 'delta') {
                $said = $true
                & $Say "The small download did not work ($why); downloading the whole file instead."
                Remove-Item -LiteralPath $made -Force -ErrorAction SilentlyContinue
            }
        } elseif ($BaseSha256 -and -not $delta) {
            $said = $true
            & $Say "Your Longshot is not a version Squadala $($Manifest.version) is made from, so it downloads its own copy ($(Format-SquadalaSize $full.size)). Your Longshot stays as it is."
        }
        if ($result.Via -ne 'delta') {
            if (-not $said) { & $Say "Downloading the Squadala builder: $(Format-SquadalaSize $full.size)." }
            $why = & $Download ($Manifest.url + $full.name) $made $full.sha256
            if ($why) { throw "The Squadala builder could not be downloaded: $why" }
            $result.Via = 'full'; $result.Downloaded += $full.size
        }

        # Checked as released; then made windowed (Windows) and put in place through a .new file.
        $bytes = [System.IO.File]::ReadAllBytes($made)
        if ((Get-SquadalaBytesSha256 $bytes) -ne $full.sha256) { throw 'The Squadala builder is not the released file (SHA-256 differs).' }
        if ($windows) { [void](Set-SquadalaPeSubsystem $bytes 2) }
        $new = "$program.new"
        [System.IO.File]::WriteAllBytes($new, $bytes)
        # (the program before is kept as <program>.previous until a game is built with the new one, longshot-install.ps1
        # Complete-SquadalaProgram; a .previous already there is the last program a game was built with: kept)
        # (kit-test-intermittent-0144: each move tried again for up to 10 s while the file is held, a game of the old
        # program still ending or a virus scanner reading the new one; never a half update: the old one goes back)
        $step = { param([string]$From, [string]$To)
            $until = [DateTime]::UtcNow.AddSeconds(10)
            while ($true) {
                try { Move-Item -LiteralPath $From -Destination $To -Force -ErrorAction Stop; return }
                catch { if ([DateTime]::UtcNow -ge $until) { throw }; Start-Sleep -Milliseconds 250 }
            }
        }
        $movedOld = $false
        try {
            if ((Test-Path -LiteralPath $program) -and -not (Test-Path -LiteralPath "$program.previous")) {
                & $step $program "$program.previous"
                $movedOld = $true
            }
            & $step $new $program
        } catch {
            if ($movedOld) { try { Move-Item -LiteralPath "$program.previous" -Destination $program -Force -ErrorAction Stop } catch { } }
            Remove-Item -LiteralPath $new -Force -ErrorAction SilentlyContinue
            throw "The new Squadala builder could not be put in place: $program is still in use (a game still ending, or a virus scanner reading it). Nothing was changed: close the game and start again."
        }
        return $result
    } finally {
        Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
    }
}
