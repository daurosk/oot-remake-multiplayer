# Finds the player's Longshot 4 (design-longshot4-install, phase I1; reports/design-longshot4-install.md sections 2-4).
# Dot-source it. Every function here only READS: no file under a Longshot folder is ever written (the test checks).
#
# Longshot's own rules this follows (v4.1.0 docs, the tree at hookshot/PIN-v4):
#   - a launcher install: %LOCALAPPDATA%\Longshot\data\versions\<version>\Longshot.exe, profiles in ...\data\profiles\<id>
#     (docs/user/updates-and-saves.md:178-186); a portable launcher: the same under <its folder>\Longshot\data;
#   - beside a launcher-installed program, launcher-instance.json (format 1: absolute 'profiles' and 'cache' folders,
#     'upscalers'; docs/dev/reference/profiles.md:240-248) is the truth for a moved cache or data folder;
#   - longshot_release.json beside a fetched program: version, platform, full.size, full.sha256 (the released file's,
#     before it was made windowed; builder/crates/release/src/install.rs Record);
#   - the builder cache LONGSHOT_CACHE must name (docs/dev/reference/build.md:1065-1072): launcher-instance.json's
#     'cache' as written; else a version under <root>\data\versions uses <root>\cache\longshot-builder; else a standalone
#     folder with a populated cache\ beside its program keeps it; else %LOCALAPPDATA%\Longshot\cache\longshot-builder.

# Squadala's own home (never inside Longshot\data): SQUADALA_HOME (the player's own choice, docs/setup.md; tests), else
# the folder %LOCALAPPDATA%\Squadala-home.txt names (a home the start put on the drive of the player's Longshot or kit,
# longshot-install.ps1 Select-SquadalaHomePlace), else %LOCALAPPDATA%\Squadala.
function Get-SquadalaDefaultHome { return (Join-Path $env:LOCALAPPDATA 'Squadala') }
function Get-SquadalaHomePointer { return (Join-Path $env:LOCALAPPDATA 'Squadala-home.txt') }
function Get-SquadalaHome {
    if ($env:SQUADALA_HOME) { return $env:SQUADALA_HOME }
    $p = Get-SquadalaHomePointer
    if ($env:LOCALAPPDATA -and (Test-Path -LiteralPath $p -PathType Leaf)) {
        $h = ''
        try { $h = ([System.IO.File]::ReadAllText($p)).Trim() } catch { }
        if ($h -and [System.IO.Path]::IsPathRooted($h)) { return $h }
    }
    return (Get-SquadalaDefaultHome)
}

# %LOCALAPPDATA% as the finder sees it (SQUADALA_LOCALAPPDATA: tests only, a fake tree).
function Get-LongshotLocalAppData {
    if ($env:SQUADALA_LOCALAPPDATA) { return $env:SQUADALA_LOCALAPPDATA }
    return $env:LOCALAPPDATA
}

# A JSON file as an object, $null when missing or not JSON. Read only.
function Read-LongshotJson([string]$Path) {
    if (-not $Path -or -not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $null }
    try { return ([System.IO.File]::ReadAllText($Path) | ConvertFrom-Json) } catch { return $null }
}

# 'v4.0.0' / '4.0.0' -> [version] 4.0.0 for sorting; $null for anything else.
function ConvertTo-LongshotVersion([string]$Tag) {
    if ($Tag -match '^v?(\d+)\.(\d+)\.(\d+)') { return [version]"$($Matches[1]).$($Matches[2]).$($Matches[3])" }
    return $null
}

# The builder cache for a version folder (section 2 row 3). $Instance: its launcher-instance.json object or $null.
function Get-LongshotCacheOf([string]$Version, $Instance, [string]$LocalAppData) {
    if ($Instance -and $Instance.cache) { return [string]$Instance.cache }
    $versions = Split-Path -Parent $Version
    $data = Split-Path -Parent $versions
    if ((Split-Path -Leaf $versions) -ieq 'versions' -and (Split-Path -Leaf $data) -ieq 'data') {
        return (Join-Path (Split-Path -Parent $data) 'cache\longshot-builder')
    }
    $own = Join-Path $Version 'cache'
    if ((Test-Path -LiteralPath $own -PathType Container) -and @(Get-ChildItem -LiteralPath $own -Force -ErrorAction SilentlyContinue).Count -gt 0) {
        return $own
    }
    return (Join-Path $LocalAppData 'Longshot\cache\longshot-builder')
}

# The profile folders a version folder plays: launcher-instance.json's 'profiles', else <root>\data\profiles for a
# launcher's version, plus the version's own portable profile\ . Each one that holds a profile.json.
function Get-LongshotProfilesOf([string]$Version, $Instance) {
    $roots = @()
    if ($Instance -and $Instance.profiles) { $roots += [string]$Instance.profiles }
    else {
        $versions = Split-Path -Parent $Version
        $data = Split-Path -Parent $versions
        if ((Split-Path -Leaf $versions) -ieq 'versions' -and (Split-Path -Leaf $data) -ieq 'data') { $roots += (Join-Path $data 'profiles') }
    }
    $out = @()
    foreach ($r in $roots) {
        if (-not (Test-Path -LiteralPath $r -PathType Container)) { continue }
        foreach ($d in Get-ChildItem -LiteralPath $r -Directory -ErrorAction SilentlyContinue) {
            if (Test-Path -LiteralPath (Join-Path $d.FullName 'profile.json')) { $out += $d.FullName }
        }
    }
    $portable = Join-Path $Version 'profile'
    if (Test-Path -LiteralPath (Join-Path $portable 'profile.json')) { $out += $portable }
    return $out
}

# The profile to copy from (section 4.4): the newest 'last_played' (ISO 8601, as written); one profile: that one;
# none: $null. A profile without 'last_played' counts as never played.
function Select-LongshotProfile([string[]]$Profiles) {
    $best = $null; $bestAt = [datetime]::MinValue
    foreach ($p in $Profiles) {
        $j = Read-LongshotJson (Join-Path $p 'profile.json')
        if (-not $j) { continue }
        $at = [datetime]::MinValue
        if ($j.last_played) {
            try { $at = [datetime]::Parse([string]$j.last_played, [Globalization.CultureInfo]::InvariantCulture, [Globalization.DateTimeStyles]::RoundtripKind).ToUniversalTime() } catch { }
        }
        if (-not $best -or $at -gt $bestAt) { $best = $p; $bestAt = $at }
    }
    return $best
}

# The upscalers the player's Longshot builds its version folder $Version with: a port of the builder's
# play.rs installed_upscalers (PIN-v4). <version>\version.json (the launcher's record) owns the choice: missing or not
# JSON -> $null (no answer); format not 1, or id / version not a non-empty string -> $null. When any of dlss / fsr / xess
# is a boolean, the true ones (dlss -> dlss, fsr -> fsr4, xess -> xess; all false = none, no fallback); else the default
# build's record (kit-paths.ps1 Get-KitV4BaseBuildRecords; folder.rs Record) upscalers, none when
# it is not one. XeSS only on Windows. An empty answer is an empty array, never $null.
function Get-SquadalaBaseUpscalers([string]$VersionDir) {
    $vf = Join-Path $VersionDir 'version.json'
    if (-not $VersionDir -or -not (Test-Path -LiteralPath $vf -PathType Leaf)) { return $null }
    try { $r = [System.IO.File]::ReadAllText($vf) | ConvertFrom-Json } catch { return $null }
    if (-not $r) { return $null }
    $isOne = { param($v) ($v -is [int] -or $v -is [long]) -and $v -eq 1 }
    $isText = { param($v) $v -is [string] -and $v -ne '' }
    if (-not (& $isOne $r.format) -or -not (& $isText $r.id) -or -not (& $isText $r.version)) { return $null }
    $flags = [ordered]@{ dlss = 'dlss'; fsr = 'fsr4'; xess = 'xess' }
    $out = @()
    if (@($flags.Keys | Where-Object { $r.$_ -is [bool] }).Count) {
        foreach ($k in $flags.Keys) { if ($r.$k -is [bool] -and $r.$k) { $out += $flags[$k] } }
    } else {
        # (folder.rs RECORD_FILES: the first name there is the record; one that is not this builder's format: none)
        foreach ($f in @(Get-KitV4BaseBuildRecords $VersionDir)) {
            if (-not (Test-Path -LiteralPath $f -PathType Leaf)) { continue }
            try { $b = [System.IO.File]::ReadAllText($f) | ConvertFrom-Json } catch { $b = $null }
            $names = @($b.upscalers | ForEach-Object { "$_" })
            if ($b -and (& $isOne $b.format) -and $b.builder -is [string] -and $null -ne $b.game -and $b.upscalers -is [array] -and
                -not @($names | Where-Object { $_ -notin @('dlss', 'fsr4', 'xess') }).Count) { $out = $names }
            break
        }
    }
    if ([System.Environment]::OSVersion.Platform -ne [System.PlatformID]::Win32NT) { $out = @($out | Where-Object { $_ -ne 'xess' }) }
    return , ([string[]]@($out | Select-Object -Unique))
}

# One found Longshot: the version folder $Version (holding Longshot.exe) read into an object. $null: no program there.
function Read-LongshotInstall([string]$Version, [string]$How, [string]$LocalAppData) {
    $exe = Join-Path $Version 'Longshot.exe'
    if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { return $null }
    # (fix-update-unknown-longshot, report #535: an earlier kit's game folder, ...\hookshot\game, holds Longshot 3's longshot.exe
    # beside the game's unpacked files; given as "your Longshot" it was taken for a Longshot 4 "of an unknown version", its
    # cache named to the builder and its game never found. It is no Longshot 4: longshot-install.ps1 uses it as the earlier
    # kit's game, Get-SquadalaV3GameIn)
    if ((Test-LongshotV3Game $Version) -and -not (Test-Path -LiteralPath (Join-Path $Version 'longshot_release.json') -PathType Leaf)) { return $null }
    $release = Read-LongshotJson (Join-Path $Version 'longshot_release.json')
    $instance = Read-LongshotJson (Join-Path $Version 'launcher-instance.json')
    if ($instance -and $instance.format -and [int]$instance.format -ne 1) { $instance = $null }   # (a newer format: not ours to read)
    $tag = if ($release -and $release.version) { [string]$release.version } else { '' }
    $sha = if ($release -and $release.full -and $release.full.sha256) { ([string]$release.full.sha256).ToLowerInvariant() } else { '' }
    $profiles = @(Get-LongshotProfilesOf $Version $instance)
    $prof = Select-LongshotProfile $profiles
    # (the builder's order, main.rs profile_of: version.json's answer; only without one, a managed profile's
    # launcher-instance.json upscalers)
    $ups = Get-SquadalaBaseUpscalers $Version
    if ($null -eq $ups) { $ups = if ($instance -and $instance.upscalers) { @($instance.upscalers | ForEach-Object { "$_" }) } else { @() } }
    $game = ''
    if ($prof) {
        $pj = Read-LongshotJson (Join-Path $prof 'profile.json')
        if ($pj -and $pj.game) {
            $game = [string]$pj.game
            if (-not [System.IO.Path]::IsPathRooted($game)) { $game = Join-Path $prof $game }   # (relative: the profile's, build.md:296)
        }
    }
    return [pscustomobject]@{
        Version = $Version; Exe = $exe; How = $How; Tag = $tag; Sha256 = $sha
        Sort = (ConvertTo-LongshotVersion $tag)
        Cache = (Get-LongshotCacheOf $Version $instance $LocalAppData)
        Profile = $prof; Game = $game
        Upscalers = @($ups)
    }
}

# A Longshot 3 game folder (an earlier kit's hookshot\game, or a Longshot 3 launcher's game): the game's files unpacked,
# romfs\ and the game's code as read in .longshot_exefs\ (ls32 nx2/make_game.py:3148), or the kit's build stamp
# coop-built-from.txt. A Longshot 4 version folder has neither at its top (its game is in builds\<name>\).
function Test-LongshotV3Game([string]$Dir) {
    if (-not $Dir) { return $false }
    foreach ($d in (Join-Path $Dir 'bin'), $Dir) {
        if (Test-Path -LiteralPath (Join-Path $d 'coop-built-from.txt') -PathType Leaf) { return $true }
        if ((Test-Path -LiteralPath (Join-Path $d 'romfs') -PathType Container) -and (Test-Path -LiteralPath (Join-Path $d '.longshot_exefs') -PathType Container)) { return $true }
    }
    return $false
}

# A folder the player named (or install.json remembered): a version folder itself, or a launcher folder whose
# data\versions (or Longshot\data\versions) holds versions. Every program found.
function Find-LongshotIn([string]$Dir, [string]$How, [string]$LocalAppData) {
    if (-not $Dir -or -not (Test-Path -LiteralPath $Dir -PathType Container)) { return @() }
    $one = Read-LongshotInstall $Dir $How $LocalAppData
    if ($one) { return @($one) }
    $out = @()
    foreach ($v in @((Join-Path $Dir 'data\versions'), (Join-Path $Dir 'Longshot\data\versions'), (Join-Path $Dir 'versions'))) {
        if (-not (Test-Path -LiteralPath $v -PathType Container)) { continue }
        foreach ($d in Get-ChildItem -LiteralPath $v -Directory -ErrorAction SilentlyContinue) {
            $hit = Read-LongshotInstall $d.FullName $How $LocalAppData
            if ($hit) { $out += $hit }
        }
    }
    return $out
}

# Every Longshot this PC has, in the finder's order (phase I1): the folder install.json remembers ($Remembered), then
# the launcher's versions under %LOCALAPPDATA%. The one question (Read-LongshotFolder) is the caller's, when none.
function Find-LongshotInstalls([string]$Remembered = '') {
    $lad = Get-LongshotLocalAppData
    $out = @()
    if ($Remembered) { $out += @(Find-LongshotIn $Remembered 'remembered' $lad) }
    $out += @(Find-LongshotIn (Join-Path $lad 'Longshot') 'launcher' $lad)
    $seen = @{}
    return @($out | Where-Object { $k = $_.Version.ToLowerInvariant(); if ($seen[$k]) { $false } else { $seen[$k] = $true; $true } })
}

# The one Longshot to use (section 4.4): a version whose released SHA-256 is one of $Bases (the versions Squadala is
# made from, hookshot/PIN-v4), newest first; else the newest of any (its cache, profile and game file are still
# used: an unknown version is never blocked and never patched). $null: none.
function Select-LongshotBase($Installs, [string[]]$Bases) {
    $all = @($Installs)
    if (-not $all) { return $null }
    $known = @($all | Where-Object { $_.Sha256 -and ($Bases -contains $_.Sha256) })
    $pool = if ($known) { $known } else { $all }
    return ($pool | Sort-Object -Property @{ Expression = { if ($_.Sort) { $_.Sort } else { [version]'0.0.0' } } } -Descending | Select-Object -First 1)
}

# Whether the found Longshot is one Squadala is made from.
function Test-LongshotKnown($Install, [string[]]$Bases) {
    return [bool]($Install -and $Install.Sha256 -and ($Bases -contains $Install.Sha256))
}
