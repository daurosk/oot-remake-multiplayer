# Squadala on the player's Longshot 4 (design-longshot4-install, phase I1, Windows; reports/design-longshot4-install.md).
# Dot-source it (with longshot-find.ps1, coop-ini.ps1, kit-paths.ps1) and call Invoke-SquadalaV4Start, or the steps one by one (tests).
#
# The ONE mechanism (design section 2): Squadala is a version folder of its own, <Squadala home>\longshot-<tag>\ with
# OUR Longshot.exe (v4.2.0 + hookshot/patches-v4), its own profile (<home>\profile, seeded once from the player's), and
# the co-op module in <version>\squadala\ (the bridge loads it there: patch-v4 0027). It builds with
# LONGSHOT_CACHE = the player's own builder cache, so only our changed files are compiled again (p0: 147 s vs 664 s).
# Nothing under a Longshot folder is written (section 4.1); the cache is only named to the builder, never touched.
# The program (Get-SquadalaProgramSource, Install-SquadalaV4Program; design I2, owner #353 Q6): the release's list
# scripts\squadala-builders.json (make_kit_hookshot.ps1 -Builders): a zstd delta from the player's own Longshot.exe, else
# the same file whole (one file, two transports; longshot-delta.ps1); when even that cannot be downloaded, the program the
# kit carries (longshot4\Longshot.exe, -Longshot4Program) if it has one. From-source is CI's fallback for the full file
# (N2), never a build on the player's PC.

$script:SquadalaFreeBytes = 4GB   # program 0.16 + game ~1.5 + pack 1.7 GB (p1-longshot4.md:130), said before anything is written
# The puppet pack made beside the build (phase I6): puppet-pack.ps1's Squadala functions (dot-sourced: functions only).
$script:SquadalaPackScript = Join-Path $PSScriptRoot 'puppet-pack.ps1'
if (Test-Path -LiteralPath $script:SquadalaPackScript) { . $script:SquadalaPackScript }
# The start's license question per upscaler (design-v4-dlss P2): upscalers-v4.ps1 (functions only).
if (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'upscalers-v4.ps1')) { . (Join-Path $PSScriptRoot 'upscalers-v4.ps1') }

# The program the kit carries and what it is made from: $null when this kit has no v4 program (the 0.13 start then).
#   { Exe; MadeFor ('v4.2.0', PIN-v4 tag); Bases (released SHA-256s of the Longshot it is made from, PIN-v4) }
# The release's list of Squadala's program (longshot-delta.ps1: Read-SquadalaBuilders, Install-SquadalaBuilder).
$script:SquadalaDeltaScript = Join-Path $PSScriptRoot 'longshot-delta.ps1'
if (Test-Path -LiteralPath $script:SquadalaDeltaScript) { . $script:SquadalaDeltaScript }

# Where Squadala's program comes from: $null when this kit has none (the 0.13 start then).
#   { Exe (the kit-carried longshot4\Longshot.exe, or $null); MadeFor ('v4.2.0'); Bases (released SHA-256s of the Longshot
#     it is made from); Manifest, List, Zstd (scripts\squadala-builders.json read, its path, the kit's zstd.exe) or $null }
# A kit with the list takes it first (its tag; its windows-x64 deltas' bases), the carried program then only as fallback.
function Get-SquadalaProgramSource([string]$Kit) {
    $dir = Join-Path $Kit 'longshot4'
    $exe = Join-Path $dir 'Longshot.exe'
    $info = Read-LongshotJson (Join-Path $dir 'squadala-program.json')
    $carried = $null
    if ((Test-Path -LiteralPath $exe -PathType Leaf) -and $info -and $info.made_for) {
        $carried = [pscustomobject]@{
            Exe = $exe; MadeFor = [string]$info.made_for
            Bases = @($info.bases | ForEach-Object { ([string]$_).ToLowerInvariant() })
            Manifest = $null; List = ''; Zstd = ''
        }
    }
    $list = Join-Path $Kit 'scripts\squadala-builders.json'
    if (-not (Test-Path -LiteralPath $list -PathType Leaf)) { return $carried }
    $m = $null
    if (Get-Command Read-SquadalaBuilders -ErrorAction SilentlyContinue) { try { $m = Read-SquadalaBuilders $list } catch { $m = $null } }
    $p = if ($m) { $m.platforms.'windows-x64' } else { $null }
    $tag = if ($m -and $m.longshot) { ([string]$m.longshot.tag).TrimStart('v') } else { '' }
    if (-not $p -or -not $p.full -or "$($p.full.sha256)" -notmatch '^[0-9a-fA-F]{64}$' -or -not $p.program -or $tag -notmatch '^[0-9]') {
        if (-not $carried) { Write-Host "$list cannot be read (a damaged kit?): unpack the release again." -ForegroundColor Yellow }
        return $carried
    }
    $bases = @()
    # (bs-14: a delta from an earlier Squadala program, base squadala-<version>, names no Longshot release)
    if ($p.deltas) { $bases = @($p.deltas.PSObject.Properties | Where-Object { "$($_.Value.base)" -notlike 'squadala-*' } | ForEach-Object { $_.Name.ToLowerInvariant() }) }
    if ($carried) { $bases = @(@($bases) + @($carried.Bases) | Select-Object -Unique) }
    return [pscustomobject]@{
        Exe = $(if ($carried) { $carried.Exe } else { $null }); MadeFor = "v$tag"; Bases = $bases
        Manifest = $m; List = $list; Zstd = (Join-Path $Kit 'scripts\zstd.exe')
    }
}

function Read-SquadalaInstallJson([string]$SqHome) { return (Read-LongshotJson (Join-Path $SqHome 'install.json')) }

# install.json: what was found and made (design section 3). Written whole, beside, then moved over the old one.
function Write-SquadalaInstallJson([string]$SqHome, [hashtable]$Values) {
    $path = Join-Path $SqHome 'install.json'
    # (the lost-device mark, kit-paths.ps1 Set-KitV4DevLostSeen, stays: a hidden send may have written it since this record was read)
    $seen = if (Get-Command Get-KitV4DevLostSeen -ErrorAction SilentlyContinue) { Get-KitV4DevLostSeen $SqHome } else { '' }
    if ($seen -and [string]::CompareOrdinal([string]$Values.devlost_seen, $seen) -lt 0) { $Values.devlost_seen = $seen }
    $tmp = "$path.new"
    $json = ([pscustomobject]$Values | ConvertTo-Json -Depth 4)
    [System.IO.File]::WriteAllText($tmp, $json + "`n", (New-Object System.Text.UTF8Encoding($false)))
    Move-Item -LiteralPath $tmp -Destination $path -Force
}

function Get-SquadalaSha256([string]$Path) { return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }

# Our program into <home>\longshot-<tag>\Longshot.exe: written beside as Longshot.exe.new, checked, then moved over (a
# program that is whole stays until the new one is). Same bytes already there: nothing written. Returns its SHA-256.
# Phase I4 (design 4.4 "Squadala updates", "Repair"):
#   $Known: install.json as the last start left it. When its record of the installed program and of the kit's program
#     (size + time, Get-SquadalaProgramRecord) still matches both files, nothing is hashed (a start in seconds); any
#     difference falls back to the SHA-256 compare.
#   A program that changes keeps the last one a game was built with as Longshot.exe.previous until the new game folder
#     is built (Complete-SquadalaProgram removes it after a good build). Nothing starts or restores it: it is a file
#     for going back by hand only. A second update before a good build keeps the .previous there (the last good one).
#     $script:SquadalaProgramChanged says the installed file was written.
#   -Force (Start Squadala.bat -Repair): no fast check: the installed program's SHA-256 is compared with the kit's,
#     and one that differs (damaged, changed by hand) is written again.
$script:SquadalaProgramChanged = $false
function Install-SquadalaProgram([string]$From, [string]$VersionDir, $Known = $null, [switch]$Force) {
    $script:SquadalaProgramChanged = $false
    New-Item -ItemType Directory -Force -Path $VersionDir | Out-Null
    $to = Join-Path $VersionDir 'Longshot.exe'
    if (-not $Force -and $Known -and $Known.program_sha256 -and (Test-Path -LiteralPath $to -PathType Leaf)) {
        $now = Get-SquadalaProgramRecord $From $to
        $same = $true
        foreach ($k in $now.Keys) { if ("$($Known.$k)" -ne "$($now[$k])") { $same = $false } }
        if ($same) { return [string]$Known.program_sha256 }
    }
    $want = Get-SquadalaSha256 $From
    $had = Test-Path -LiteralPath $to -PathType Leaf
    # (the installed program hashed once, only when its size could make it the same file)
    if ($had -and (Get-Item -LiteralPath $to).Length -eq (Get-Item -LiteralPath $From).Length -and
        (Get-SquadalaSha256 $to) -eq $want) { return $want }
    $new = "$to.new"
    Copy-Item -LiteralPath $From -Destination $new -Force
    if ((Get-SquadalaSha256 $new) -ne $want) { Remove-Item -LiteralPath $new -Force; throw "The copy of Squadala's Longshot.exe is damaged ($new)." }
    $prev = "$to.previous"
    $movedOld = $false
    try {
        if ($had -and -not (Test-Path -LiteralPath $prev)) {
            # (the last program a game was built with is kept beside until the new game is built. A .previous that is
            # already there is that program, from an update whose build never finished: it is kept, and the program over
            # which the new one is written now was never built with)
            Invoke-SquadalaFileStep { Move-Item -LiteralPath $to -Destination $prev -Force -ErrorAction Stop }
            $movedOld = $true
        }
        Invoke-SquadalaFileStep { Move-Item -LiteralPath $new -Destination $to -Force -ErrorAction Stop }
    } catch {
        # (never a half update: the program before goes back in place and the copy goes; the next start tries again)
        if ($movedOld) { try { Move-Item -LiteralPath $prev -Destination $to -Force -ErrorAction Stop } catch { } }
        Remove-Item -LiteralPath $new -Force -ErrorAction SilentlyContinue
        throw "Squadala's new Longshot.exe could not be put in place: $to is still in use (a game still ending, or a virus scanner reading it). Nothing was changed: close the game and start again."
    }
    $script:SquadalaProgramChanged = $true
    return $want
}

# Size and time of the kit's program ($From) and the installed one ($To), as install.json keeps them (the fast check).
function Get-SquadalaProgramRecord([string]$From, [string]$To) {
    $f = Get-Item -LiteralPath $From; $t = Get-Item -LiteralPath $To
    return [ordered]@{
        program_size = [long]$t.Length; program_time = [long]$t.LastWriteTimeUtc.Ticks
        source_size = [long]$f.Length; source_time = [long]$f.LastWriteTimeUtc.Ticks
    }
}

# A file step ($Step: a move or a delete with -ErrorAction Stop) tried again while another program still holds the file:
# a game closed a moment ago is still ending (its program is the old Longshot.exe), or a virus scanner reads a new
# program. Up to $Seconds, then the step's own error (kit-test-intermittent-0144: one try left the old program behind).
function Invoke-SquadalaFileStep([scriptblock]$Step, [int]$Seconds = 10) {
    $until = [DateTime]::UtcNow.AddSeconds($Seconds)
    while ($true) {
        try { & $Step; return }
        catch { if ([DateTime]::UtcNow -ge $until) { throw }; Start-Sleep -Milliseconds 250 }
    }
}

# After a good build: the program before an update (Longshot.exe.previous) is not needed any more. True when one went.
# Still held after $WaitSeconds (a game of the old program still running): kept, said, and removed after the next good
# build (this runs after every one).
function Complete-SquadalaProgram([string]$VersionDir, [int]$WaitSeconds = 10) {
    $prev = Join-Path $VersionDir 'Longshot.exe.previous'
    if (-not (Test-Path -LiteralPath $prev)) { return $false }
    try { Invoke-SquadalaFileStep { Remove-Item -LiteralPath $prev -Force -ErrorAction Stop } $WaitSeconds; return $true }
    catch {
        Write-Host "  Squadala's program from before this update is still in use ($prev): it is removed at the next start." -ForegroundColor Yellow
        return $false
    }
}

# A folder removed with what is in it, never through a folder link (local co-op links parts of the 0.13 game into
# local-players\: a junction is removed as a link, what it points at is not touched). Files that cannot be removed (open,
# denied) are left. Returns the bytes removed.
# review-fix-update-disk-size-0141: never removed, wherever it sits: a .nup (a player may keep it in the kit's
# hookshot\game) and the game files the kit or the build was given (hookshot\game-files.txt, the build's -Game): a
# folder that holds one is emptied around it and stays (its non-recursive delete fails).
$script:SquadalaDiskKeep = @{}
function Set-SquadalaDiskKeep([string]$Kit, [string[]]$Also = @()) {
    $script:SquadalaDiskKeep = @{}
    $list = @($Also)
    $note = if ($Kit) { Join-Path $Kit 'hookshot\game-files.txt' } else { '' }
    if ($note -and (Test-Path -LiteralPath $note -PathType Leaf)) { $list += @(Get-Content -LiteralPath $note -ErrorAction SilentlyContinue) }
    foreach ($l in $list) {
        $f = "$l".Trim().Trim('"')
        if (-not $f) { continue }
        try { $script:SquadalaDiskKeep[[System.IO.Path]::GetFullPath($f).TrimEnd('\').ToLowerInvariant()] = $true } catch { }
    }
}
function Test-SquadalaDiskKeep([System.IO.FileSystemInfo]$Item) {
    if ($Item -isnot [System.IO.DirectoryInfo] -and $Item.Name -like '*.nup') { return $true }
    return $script:SquadalaDiskKeep.ContainsKey($Item.FullName.TrimEnd('\').ToLowerInvariant())
}

function Remove-SquadalaTree([string]$Path) {
    $freed = [long]0
    $d = New-Object System.IO.DirectoryInfo($Path)
    if (-not $d.Exists -or (Test-SquadalaDiskKeep $d)) { return $freed }
    if ($d.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
        try { [System.IO.Directory]::Delete($d.FullName, $false) } catch { }
        return $freed
    }
    foreach ($e in @($d.EnumerateFileSystemInfos())) {
        if ($e -is [System.IO.DirectoryInfo]) { $freed += Remove-SquadalaTree $e.FullName; continue }
        if (Test-SquadalaDiskKeep $e) { continue }
        try {
            $n = $e.Length
            if ($e.Attributes -band [System.IO.FileAttributes]::ReadOnly) { $e.Attributes = [System.IO.FileAttributes]::Normal }
            $e.Delete(); $freed += $n
        } catch { }
    }
    try { $d.Delete($false) } catch { }
    return $freed
}

# What of a 0.13 game folder (and of its bin\, where image.bin may be) is the player's: as hookshot-build.ps1's copy from
# the game cache leaves them (saves, user\, mods\ with the puppet pack, local players, coop.ini, the options, logs), plus
# a player's own swapped DLL kept as <file>.yours (Save-KitGameExtras).
$script:SquadalaV3KeepDirs = @('user', 'save', 'autotest-save', 'mods', 'local-players', 'nucleus-players', 'logs')
# (the player's files of that folder: kit-paths.ps1 $KitV3PlayerFiles, the one place that names a game file)
function Test-SquadalaV3Keep([System.IO.FileSystemInfo]$Item) {
    if (Test-SquadalaDiskKeep $Item) { return $true }
    if ($Item -is [System.IO.DirectoryInfo]) { return $script:SquadalaV3KeepDirs -contains $Item.Name.ToLowerInvariant() }
    return ($script:KitV3PlayerFiles -contains $Item.Name.ToLowerInvariant()) -or $Item.Name -like '*.yours'
}

# fix-update-disk-size-0141: what 0.13 built in this kit and 0.14 never uses, removed after Squadala's own game is built
# (the 0.14 start builds in <Squadala home>, design-longshot4-install): the build-made files of the kit's own
# hookshot\game (about 35 GB: the game's unpacked files and its shaders), hookshot\work (the 0.13 build's work folder) and
# hookshot\game-variants\ (kept 0.13 builds, about 650 MB each). The player's files in the game folder stay where 0.13
# reads them (Test-SquadalaV3Keep), so Revert.bat to 0.13 builds that game again (as its first start) with the same saves.
# A game folder hookshot\game-folder.txt puts somewhere else (-Out) is not touched. Never touched either: the .nup,
# hookshot\tools (the Python the puppet pack falls back on), hookshot\downloads (OOTRR, Character Select's files).
# Returns the bytes removed (0: nothing of 0.13 was there).
function Remove-SquadalaV3Build([string]$Kit, [string]$Game = '') {
    $freed = [long]0
    if (-not $Kit) { return $freed }
    Set-SquadalaDiskKeep $Kit @($Game)
    $hs = Join-Path $Kit 'hookshot'
    $own = Join-Path $hs 'game'
    $game = if (Get-Command Get-KitHookshotGame -ErrorAction SilentlyContinue) { Get-KitHookshotGame $Kit } else { $own }
    $isOwn = $game -and ([System.IO.Path]::GetFullPath($game).TrimEnd('\') -ieq [System.IO.Path]::GetFullPath($own).TrimEnd('\'))
    if ($isOwn -and (Test-Path -LiteralPath $own -PathType Container)) {
        $gd = New-Object System.IO.DirectoryInfo($own)
        if (-not ($gd.Attributes -band [System.IO.FileAttributes]::ReparsePoint)) {
            foreach ($e in @($gd.EnumerateFileSystemInfos())) {
                if (Test-SquadalaV3Keep $e) { continue }
                if ($e -is [System.IO.DirectoryInfo] -and $e.Name -ieq 'bin' -and -not ($e.Attributes -band [System.IO.FileAttributes]::ReparsePoint)) {
                    # (bin\ holds the image and, beside it, user\ with the saves: only its build-made files go)
                    foreach ($b in @($e.EnumerateFileSystemInfos())) {
                        if (Test-SquadalaV3Keep $b) { continue }
                        if ($b -is [System.IO.DirectoryInfo]) { $freed += Remove-SquadalaTree $b.FullName }
                        else { try { $n = $b.Length; $b.Attributes = [System.IO.FileAttributes]::Normal; $b.Delete(); $freed += $n } catch { } }
                    }
                    if (-not @($e.EnumerateFileSystemInfos()).Count) { try { $e.Delete($false) } catch { } }
                    continue
                }
                if ($e -is [System.IO.DirectoryInfo]) { $freed += Remove-SquadalaTree $e.FullName }
                else { try { $n = $e.Length; $e.Attributes = [System.IO.FileAttributes]::Normal; $e.Delete(); $freed += $n } catch { } }
            }
        }
    }
    foreach ($sub in 'work', 'game-variants') { $freed += Remove-SquadalaTree (Join-Path $hs $sub) }
    return $freed
}

# fix-update-disk-size-0141: Squadala's version folders of other Longshot tags (<Squadala home>\longshot-<tag>\: the
# program, its module home and the game builds in it, about 2 GB each), removed after a good build in $VersionDir. The
# player's own files in their module homes were copied into this one first (Install-SquadalaModule). Only folders named
# longshot-<version> directly in Squadala home; never $VersionDir. Returns the bytes removed.
function Remove-SquadalaOldVersions([string]$SqHome, [string]$VersionDir, [string]$Kit = '', [string]$Game = '') {
    $freed = [long]0
    if (-not $SqHome -or -not $VersionDir -or -not (Test-Path -LiteralPath (Join-Path $VersionDir 'Longshot.exe') -PathType Leaf)) { return $freed }
    Set-SquadalaDiskKeep $Kit @($Game)
    $keep = [System.IO.Path]::GetFullPath($VersionDir).TrimEnd('\')
    foreach ($d in @(Get-ChildItem -LiteralPath $SqHome -Directory -Force -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^longshot-v?\d' })) {
        if ($d.FullName.TrimEnd('\') -ieq $keep) { continue }
        $freed += Remove-SquadalaTree $d.FullName
    }
    return $freed
}

# The line the start says for what was removed ('' for nothing).
function Get-SquadalaFreedWords([long]$V3, [long]$Old) {
    $parts = @()
    if ($V3 -gt 0) { $parts += ('the 0.13 game this kit built ({0:N1} GB; your saves and settings in it stay)' -f ($V3 / 1GB)) }
    if ($Old -gt 0) { $parts += ('Squadala''s program for an older Longshot ({0:N1} GB)' -f ($Old / 1GB)) }
    if (-not $parts) { return '' }
    return ('Removed what this version no longer uses: ' + ($parts -join ' and ') + '.')
}

# Squadala's program into <home>\longshot-<tag>\ from $Source (Get-SquadalaProgramSource), for every start, update and
# -Repair. Returns { Sha256 (install.json's program_sha256: for the list, the file AS RELEASED); Via (present | delta |
# full | kit); From (the file the fast check records with the program: the list or the kit's program) }, and sets
# $script:SquadalaProgramChanged.
#   The list: Install-SquadalaBuilder with $Base's Longshot.exe and released SHA-256 (longshot-find.ps1): a delta from it,
#   else the same file whole. When even that cannot be downloaded: the program the kit carries when it has one, else a
#   throw with the offline words; nothing old is replaced before the new program is whole and checked.
#   $Known / -Force as Install-SquadalaProgram: install.json's record of the list and the installed program unchanged ->
#   nothing read or hashed; -Force (Repair) always compares the installed program's released bytes.
function Install-SquadalaV4Program($Source, [string]$VersionDir, $Base = $null, $Known = $null, [switch]$Force) {
    $script:SquadalaProgramChanged = $false
    if ($Source.Manifest) {
        $p = $Source.Manifest.platforms.'windows-x64'
        $want = ([string]$p.full.sha256).ToLowerInvariant()
        $program = Join-Path $VersionDir $p.program
        if (-not $Force -and $Known -and "$($Known.base)" -eq 'release' -and "$($Known.program_sha256)" -eq $want -and
            (Test-Path -LiteralPath $program -PathType Leaf)) {
            $now = Get-SquadalaProgramRecord $Source.List $program
            $same = $true
            foreach ($k in $now.Keys) { if ("$($Known.$k)" -ne "$($now[$k])") { $same = $false } }
            if ($same) { return [pscustomobject]@{ Sha256 = $want; Via = 'present'; From = $Source.List } }
        }
        # (the delta needs the kit's zstd.exe and the player's released program; without them the same file whole)
        $zstd = [string]$Source.Zstd
        $useBase = [bool]($Base -and $Base.Exe -and $Base.Sha256 -and $zstd -and (Test-Path -LiteralPath $zstd -PathType Leaf))
        try {
            $r = Install-SquadalaBuilder -Manifest $Source.Manifest -OutDir $VersionDir -Zstd $zstd -Platform 'windows-x64' `
                -Base $(if ($useBase) { [string]$Base.Exe } else { '' }) -BaseSha256 $(if ($useBase) { [string]$Base.Sha256 } else { '' }) `
                -Say { param($Line) Write-Host "  $Line" }
            $script:SquadalaProgramChanged = $r.Via -ne 'present'
            return [pscustomobject]@{ Sha256 = $want; Via = [string]$r.Via; From = $Source.List }
        } catch {
            $why = "$($_.Exception.Message)".TrimEnd('.')
            if (-not $Source.Exe) {
                throw ("$why. Squadala needs the internet once to get its game program ($(Format-SquadalaSize $p.full.size) at most): " +
                    'check the connection (a VPN, a proxy or an antivirus web shield can block it), then start Squadala again. Your Longshot is not changed.')
            }
            Write-Host "  $why. Squadala uses the program this kit brings instead." -ForegroundColor Yellow
        }
    }
    $sha = Install-SquadalaProgram $Source.Exe $VersionDir $(if ($Known -and "$($Known.base)" -ne 'release') { $Known } else { $null }) -Force:$Force
    return [pscustomobject]@{ Sha256 = $sha; Via = 'kit'; From = $Source.Exe }
}

# The kit's version (VERSION.txt's first word that is one, '' for a test build) and its co-op module's SHA-256: what
# install.json keeps, so a start from another kit says "Updating Squadala" and what changes.
function Get-SquadalaKitStamp([string]$Kit) {
    $ver = ''
    $vf = Join-Path $Kit 'VERSION.txt'
    if (Test-Path -LiteralPath $vf) {
        $m = [regex]::Match(([System.IO.File]::ReadAllText($vf)), 'v?\d+\.\d+\.\d+(-[0-9A-Za-z.]+)?')
        if ($m.Success) { $ver = $m.Value.TrimStart('v') }
    }
    $dll = Join-Path $Kit 'hookshot\hookshot_coop.dll'
    $mod = if (Test-Path -LiteralPath $dll) { Get-SquadalaSha256 $dll } else { '' }
    return [pscustomobject]@{ Version = $ver; Module = $mod }
}

# The line a start from another kit says (OWNER LOOK; design 4.4 "Squadala updates"), '' when nothing changed.
function Get-SquadalaUpdateWords($Was, $Stamp, [bool]$ProgramChanged) {
    if (-not $Was) { return '' }
    $from = if ($Was.kit_version) { [string]$Was.kit_version } else { 'an older version' }
    $to = if ($Stamp.Version) { $Stamp.Version } else { 'a test build' }
    if ($ProgramChanged) {
        return "Updating Squadala ($from -> $to): its game program changed, so the changed parts of the game are built again (about 3 minutes). Your saves are kept."
    }
    if ("$($Was.module_sha256)" -ne $Stamp.Module -or "$($Was.kit_version)" -ne $Stamp.Version) {
        return "Updating Squadala ($from -> $to): co-op files only, seconds. Your saves are kept."
    }
    return ''
}

# The Squadala profile (<home>\profile): made once from the player's profile $From ($null: none, a fresh profile).
# profile.json {v, name, game, upscalers, language, copy_of}; saves\, settings\, longshot_env.txt copied once; never
# mods\ or trust.json (design 7, Q2: the kit's own tested mods only). An existing Squadala profile is left as it is
# (its saves are the player's from then on; nothing is synced back). Returns $true when it was made now.
# Phase I4: $V3Game, the 0.13 kit's own game folder (kit-paths.ps1 Get-KitHookshotGame): its save slots come first
# (design 4.4 "Coming from 0.13.6"), the Longshot profile's saves only when it has none. A saves\ folder already in
# $Dir (kept by "Uninstall Squadala.bat") is the player's Squadala saves: left as it is, nothing copied over it.
# $script:SquadalaSavesFrom says where the saves came from: 'v3', 'longshot', 'kept' or ''.
$script:SquadalaSavesFrom = ''
function New-SquadalaProfile([string]$Dir, [string]$From, [string]$Game, [string]$V3Game = '') {
    $script:SquadalaSavesFrom = ''
    $file = Join-Path $Dir 'profile.json'
    if (Test-Path -LiteralPath $file) { return $false }
    New-Item -ItemType Directory -Force -Path $Dir | Out-Null
    $theirs = if ($From) { Read-LongshotJson (Join-Path $From 'profile.json') } else { $null }
    $p = [ordered]@{ v = 1; name = 'Squadala' }
    if ($Game) { $p.game = $Game }
    # (no upscalers or licenses copied: only the builder writes them, after the start's license question;
    # design-v4-dlss P2, Get-SquadalaStartUpscalerArgs)
    if ($theirs -and $theirs.language) { $p.language = [string]$theirs.language }
    if ($From) { $p.copy_of = (Split-Path -Leaf $From) }
    $saves = Join-Path $Dir 'saves'
    if (Test-Path -LiteralPath $saves -PathType Container) { $script:SquadalaSavesFrom = 'kept' }
    elseif ($V3Game -and (Copy-SquadalaV3Saves $V3Game (Join-Path $saves 'save'))) { $script:SquadalaSavesFrom = 'v3' }
    if ($From) {
        foreach ($sub in 'saves', 'settings') {
            if ($sub -eq 'saves' -and $script:SquadalaSavesFrom) { continue }
            $src = Join-Path $From $sub
            if (Test-Path -LiteralPath $src -PathType Container) {
                Copy-Item -LiteralPath $src -Destination (Join-Path $Dir $sub) -Recurse -Force
                if ($sub -eq 'saves') { $script:SquadalaSavesFrom = 'longshot' }
            }
        }
        $envFile = Join-Path $From 'longshot_env.txt'
        if (Test-Path -LiteralPath $envFile -PathType Leaf) { Copy-Item -LiteralPath $envFile -Destination (Join-Path $Dir 'longshot_env.txt') -Force }
    }
    # (written last: a profile.json means the copy is whole; a start cut off before it copies again)
    $tmp = "$file.new"
    [System.IO.File]::WriteAllText($tmp, (([pscustomobject]$p) | ConvertTo-Json -Depth 4) + "`n", (New-Object System.Text.UTF8Encoding($false)))
    Move-Item -LiteralPath $tmp -Destination $file -Force
    return $true
}

# The save slots of the 0.13 kit's game (<image dir>\user\save\<account>\slot_NN, account.sav, option.sav; kit-paths.ps1
# Copy-KitLongshotSaves reads the same files) into a v4 profile's saves\save\<account>\ (the same account folder: its one
# user id is a constant, kit-paths.ps1 Copy-KitLongshotSaves; v4 keeps it there, p1-longshot4.md:84). The co-op guest
# folders (<account>-coop) are not copied. Returns the number of slots copied (0: none, nothing written).
function Copy-SquadalaV3Saves([string]$V3Game, [string]$ToSaveDir) {
    $image = if (Get-Command Get-KitLongshotImageDir -ErrorAction SilentlyContinue) { Get-KitLongshotImageDir $V3Game } else { '' }
    if (-not $image) { return 0 }
    $from = Join-Path $image 'user\save'
    if (-not (Test-Path -LiteralPath $from -PathType Container)) { return 0 }
    $n = 0
    foreach ($acct in @(Get-ChildItem -LiteralPath $from -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -notlike '*-coop' })) {
        $files = @(Get-ChildItem -LiteralPath $acct.FullName -Force -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -like 'slot_*' -or $_.Name -in @('account.sav', 'option.sav') })
        if (-not @($files | Where-Object { $_.Name -like 'slot_*' }).Count) { continue }
        $to = Join-Path $ToSaveDir $acct.Name
        New-Item -ItemType Directory -Force -Path $to | Out-Null
        foreach ($f in $files) {
            Copy-Item -LiteralPath $f.FullName -Destination (Join-Path $to $f.Name) -Recurse -Force
            if ($f.Name -like 'slot_*') { $n++ }
        }
    }
    return $n
}

# The player's own co-op files in a module home: their name and settings (coop.ini, coop-options.ini), the key the host
# knows them by (player-key.txt) and what the module keeps for them. gold-race is a folder. Program files and a run's
# own output are not the player's.
$script:SquadalaPlayerFiles = @('coop.ini', 'coop-options.ini', 'player-key.txt', 'coop-player.ini',
    'coop-name-checked.txt', 'coop-bans.txt', 'coop-saves.ini', 'coop-difficulty.ini', 'coop-ngplus.ini',
    'coop-character-ages.txt', 'gold-race',
    # design-perma-ban-0144: the player's id secret, the host's key and ban list, the players the host knows.
    'player-id.txt', 'coop-host-key.txt', 'coop-banlist.txt', 'coop-known.txt')

# The co-op module's one home, <version>\squadala\ (patch-v4 0027: two folders above the game program, whichever
# builds\<name>\ the builder plays): hookshot_coop.dll and the runtime DLLs the kit carries beside it, the window icon,
# coop.ini (made from the template when there is none) and coop-options.ini (the kit's, when there is none),
# coop-kit.txt (this kit's folder: the module's FindKit). A new Longshot version has a new, empty home, so first the
# player's own files are copied from the version before ($PreviousVersionDir: install.json's version_dir). A file already
# there is never written over. Returns the folder.
function Install-SquadalaModule([string]$Kit, [string]$VersionDir, [string]$PreviousVersionDir = '') {
    $home_ = Join-Path $VersionDir 'squadala'
    New-Item -ItemType Directory -Force -Path $home_ | Out-Null
    $hs = Join-Path $Kit 'hookshot'
    $module = Join-Path $hs 'hookshot_coop.dll'
    if (-not (Test-Path -LiteralPath $module)) { throw "No hookshot\hookshot_coop.dll in this kit ($Kit): co-op cannot be put in." }
    if ($PreviousVersionDir) {
        foreach ($n in $script:SquadalaPlayerFiles) {
            $was = Join-Path $PreviousVersionDir "squadala\$n"
            $now = Join-Path $home_ $n
            if ((Test-Path -LiteralPath $was) -and -not (Test-Path -LiteralPath $now)) {
                try { Copy-Item -LiteralPath $was -Destination $now -Recurse -ErrorAction Stop }
                catch { throw "Your co-op file $n could not be copied from ${PreviousVersionDir}: $($_.Exception.Message)" }
            }
        }
    }
    Get-ChildItem -LiteralPath $hs -Filter '*.dll' -File | Copy-Item -Destination $home_ -Force
    # (the Steam link beside the module, design-steam-relay-0144: the module starts it from its own folder)
    foreach ($n in 'squadala-steam-link.exe', 'steam_appid.txt') {
        $f = Join-Path $hs $n
        if (Test-Path -LiteralPath $f) { Copy-Item -LiteralPath $f -Destination $home_ -Force }
    }
    $icon = Join-Path $Kit 'scripts\squadala-icon.png'
    if (Test-Path -LiteralPath $icon) { Copy-Item -LiteralPath $icon -Destination $home_ -Force }
    $ini = Join-Path $home_ 'coop.ini'
    $template = Join-Path $Kit 'scripts\coop.ini.template'
    if (-not (Test-Path -LiteralPath $ini) -and (Test-Path -LiteralPath $template)) { Write-CoopIni $template $ini '' '27510' '' }
    $options = Join-Path $home_ 'coop-options.ini'
    if (-not (Test-Path -LiteralPath $options)) {
        foreach ($o in @((Join-Path $Kit 'coop-options.ini'), (Join-Path $Kit 'scripts\coop-options.default.ini'))) {
            if (Test-Path -LiteralPath $o) { Copy-Item -LiteralPath $o -Destination $options; break }
        }
    }
    [System.IO.File]::WriteAllText((Join-Path $home_ 'coop-kit.txt'), "$Kit`n", (New-Object System.Text.UTF8Encoding($false)))
    return $home_
}

# One command line from arguments, each quoted as Windows' CommandLineToArgvW reads it (Start-Process in PowerShell
# 5.1 joins an array with spaces only: a path with a space would be two arguments).
function Join-SquadalaArgs([string[]]$Arguments) {
    return (($Arguments | ForEach-Object {
        if ($_ -and $_ -notmatch '[\s"]') { $_ } else { '"' + ($_ -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"' }
    }) -join ' ')
}

# How long the build will take, in honest words (OWNER LOOK 4/6): a game folder built before -> seconds (the
# builder's fast check); a builder cache with files -> about 3 minutes (p0: 147 s on a stock-warmed cache); none ->
# about 10 minutes (a first build, 8-11 min).
# $Built: the builder's info says this profile's game folder is there (kit-paths.ps1 Get-KitV4Layout .Present).
function Get-SquadalaBuildWords([string]$VersionDir, [string]$Cache, [bool]$Built = $false) {
    if ($Built) { return 'Checking the game (seconds; longer if something changed).' }
    if ($Cache -and (Test-Path -LiteralPath (Join-Path $Cache 'work')) -and @(Get-ChildItem -LiteralPath (Join-Path $Cache 'work') -Force -ErrorAction SilentlyContinue).Count) {
        return 'Building the game from the files your PC already built: about 3 minutes. Longshot''s own window shows the progress.'
    }
    return 'Building the game for the first time on this PC: about 10 minutes. Longshot''s own window shows the progress.'
}

# The builder's lines about the shaders from the newest build log in the cache (N4: a shader preparation on a warm
# cache is logged, for a DESIGN QUESTION when its reason is not a changed translator). '' when none.
function Get-SquadalaShaderLines([string]$Cache) {
    $work = Join-Path $Cache 'work'
    if (-not (Test-Path -LiteralPath $work)) { return '' }
    $log = Get-ChildItem -LiteralPath $work -Filter 'build.log' -File -Recurse -Depth 1 -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
    if (-not $log) { return '' }
    return ((Get-Content -LiteralPath $log.FullName -ErrorAction SilentlyContinue | Select-String -Pattern 'shader' | Select-Object -Last 5 | ForEach-Object { $_.Line }) -join "`n")
}

# A shader preparation that stopped (fix-shader-prepare-retry, player report 2026-12-08). Longshot v4.1's preparation run
# ends when nothing has moved for 300 s (gpu/vk/vk_main.cpp prepare_watchdog, l.1746-1808) and leaves
# longshot_prepare_skipped: the game then builds each shader when it is first drawn (vk_main.cpp:2137-2140), so loading
# screens are long. The builder notes the failed inputs' key in <game>\cache\longshot_prepare_failed_key.txt
# (build-driver build.rs:976-979, shaders.rs:1104-1129), and its fast check never prepares for that key again
# (shaders.rs:1091-1101 would_prepare) until a driver, the renderer or the level changes. The kit tries ONCE more per
# failed key: it removes the note before the build, so this start's build prepares again (a run that gets to its end removes
# longshot_prepare_skipped, vk_main.cpp:2129, and the builder the note, shaders.rs:1361). The key tried is kept in
# install.json (shader_retry): the same key again is said and left (no loop). Not on -Restart (the game's menu restart is
# not made minutes longer; the next plain start tries). The start never waits on more than the build it runs anyway.
# Returns @{ Action = 'none'|'retry'|'tried'|'later'|'builder'; Key; Lines }.
function Get-SquadalaShaderRetry([string]$GameDir, [string]$Tried, [switch]$Restart) {
    $r = @{ Action = 'none'; Key = ''; Lines = @() }
    if (-not $GameDir) { return $r }
    $failed = Join-Path $GameDir 'cache\longshot_prepare_failed_key.txt'
    $hasSkip = Test-Path -LiteralPath (Join-Path $GameDir 'cache\longshot_prepare_skipped') -PathType Leaf
    $key = ''
    if (Test-Path -LiteralPath $failed -PathType Leaf) { try { $key = ([System.IO.File]::ReadAllText($failed)).Trim() } catch { } }
    if (-not $hasSkip -and -not $key) { return $r }
    $r.Key = $key
    $stopped = 'The last shader preparation on this PC stopped (nothing moved for 5 minutes: the GPU driver or low memory), so the game builds each shader the first time it is drawn and loading screens are long.'
    if (-not $key) {
        # (no failed note, shaders.rs:1099 failed_before: the builder's own check prepares again in this build)
        $r.Action = 'builder'
        $r.Lines = @($stopped, '  shaders: Longshot prepares them again in this build.')
        return $r
    }
    if ($key -eq $Tried) {
        $r.Action = 'tried'
        $r.Lines = @($stopped, "  shaders: already tried once more for this driver and game, not again. Update the GPU driver and close big programs (a new driver tries again by itself), or delete $failed to try at the next start.")
        return $r
    }
    if ($Restart) {
        $r.Action = 'later'
        $r.Lines = @($stopped, '  shaders: tried once more at the next start from Start Squadala.bat (not on a restart from the game).')
        return $r
    }
    try { Remove-Item -LiteralPath $failed -Force -ErrorAction Stop }
    catch {
        $r.Lines = @($stopped, "  shaders: $failed could not be removed ($($_.Exception.Message)): not tried again.")
        return $r
    }
    $r.Action = 'retry'
    $r.Lines = @($stopped, '  Preparing the shaders once more in this build (a few minutes; Longshot''s window shows it). If it stops again, the game still starts and it is not tried again.')
    return $r
}

# After the build, how the one retry above ended (Action 'retry' or 'builder'): '' when there was none.
function Get-SquadalaShaderRetryResult([string]$GameDir, [string]$Action, [int]$Code) {
    if ($Action -notin @('retry', 'builder') -or -not $GameDir) { return '' }
    if ($Code -ne 0) { return '  shaders: the build did not finish, so the preparation is tried once more at the next start.' }
    $still = (Test-Path -LiteralPath (Join-Path $GameDir 'cache\longshot_prepare_failed_key.txt') -PathType Leaf) -or
             (Test-Path -LiteralPath (Join-Path $GameDir 'cache\longshot_prepare_skipped') -PathType Leaf)
    if ($still) { return '  shaders: the preparation stopped again: the game builds each shader when it is first drawn (not tried again for this driver).' }
    return '  shaders: prepared again: loading screens should be short again.'
}

# Runs our program ($Exe) with $Arguments, LONGSHOT_CACHE = $Cache, and prints a line at least every 10 s while it
# runs (its own window shows the progress; design-fix-526 fault 2: a silent console looks stuck). Returns its exit code.
# $Beside: a puppet pack make running beside it (puppet-pack.ps1 Start-SquadalaPackMake, design-longshot4-install I6):
# its lines and its own line every 10 s go to the window too, so both are seen moving.
function Invoke-SquadalaBuilder([string]$Exe, [string[]]$Arguments, [string]$Cache, [string]$What, $Beside = $null) {
    $had = $env:LONGSHOT_CACHE
    $env:LONGSHOT_CACHE = $Cache
    try {
        $p = Start-Process -FilePath $Exe -ArgumentList (Join-SquadalaArgs $Arguments) -WorkingDirectory (Split-Path -Parent $Exe) -PassThru
        $t0 = [DateTime]::UtcNow
        $said = $t0
        while (-not $p.WaitForExit($(if ($Beside) { 1000 } else { 10000 }))) {
            if ($Beside) { [void](Update-SquadalaPackMake $Beside) }
            if (([DateTime]::UtcNow - $said).TotalSeconds -lt 9.5) { continue }
            $said = [DateTime]::UtcNow
            $s = [int]($said - $t0).TotalSeconds
            Write-Host ("  {0}... {1}:{2:00} so far" -f $What, [int][math]::Floor($s / 60), ($s % 60))
        }
        $p.WaitForExit()
        return $p.ExitCode
    } finally { $env:LONGSHOT_CACHE = $had }
}

# --- An earlier kit's game (fix-update-unknown-longshot, player report #535: 0.13.7 -> 0.14.0 asked "Where is your
# Longshot?", took the old kit's hookshot\game for a Longshot "of an unknown version" and asked for the .nup the player had
# deleted long ago). A 0.13 (or older) kit built Longshot 3's game in its own hookshot\game, with the game's files
# unpacked there: romfs\ and the game's code as read, .longshot_exefs\ (ls32 nx2/make_game.py:3148). Longshot 4's builder
# takes such files as a dump folder (build.md: "--game is a .nup, or a folder with romfs/ and exefs/"), so an update
# from such a kit needs neither the .nup nor the Longshot question. A 0.14 kit is unzipped beside the old one (the
# 0.11.3-0.13.7 updaters never take 0.14.0, update.ps1), so the old kit is found through %LOCALAPPDATA%\OoT-Coop\kits.txt
# (start.ps1 Register-KitFolder: every kit since 0.11 adds itself), else through the folder the player pastes.

# The folder (the game's image dir, or the game folder) that holds an earlier game's unpacked files, or ''.
function Get-SquadalaV3GameFiles([string]$V3Game) {
    if (-not $V3Game) { return '' }
    try {
        if ((Get-Command Test-KitPathDrive -ErrorAction SilentlyContinue) -and -not (Test-KitPathDrive $V3Game)) { return '' }
        $dirs = @((Join-Path $V3Game 'bin'), $V3Game)
        foreach ($d in $dirs) {
            if ((Test-Path -LiteralPath (Join-Path $d 'romfs') -PathType Container) -and
                (Test-Path -LiteralPath (Join-Path $d '.longshot_exefs\main') -PathType Leaf)) { return [string]$d }
        }
    } catch { }
    return ''
}

# When the earlier game was last played (its newest save file, else its game's code): the newest kit's game first.
function Get-SquadalaV3Played([string]$V3Game) {
    $t = [DateTime]::MinValue
    try {
        foreach ($d in @((Join-Path $V3Game 'bin'), $V3Game)) {
            $s = Join-Path $d 'user\save'
            if (-not (Test-Path -LiteralPath $s -PathType Container)) { continue }
            foreach ($f in @(Get-ChildItem -LiteralPath $s -Recurse -File -Force -ErrorAction SilentlyContinue)) { if ($f.LastWriteTimeUtc -gt $t) { $t = $f.LastWriteTimeUtc } }
        }
        if ($t -eq [DateTime]::MinValue) {
            $files = Get-SquadalaV3GameFiles $V3Game
            if ($files) { $t = (Get-Item -LiteralPath (Join-Path $files '.longshot_exefs\main')).LastWriteTimeUtc }
        }
    } catch { }
    return $t
}

# An earlier game in a folder the player names: the game folder itself (...\Squadala files\hookshot\game, report #535),
# its hookshot folder, a kit folder (hookshot\game-folder.txt or hookshot\game: Get-KitHookshotGame) or a kit's top folder
# (the kit one folder down, "Squadala files"). @{ Game; Files } or $null.
function Get-SquadalaV3GameIn([string]$Path) {
    if (-not $Path) { return $null }
    try {
        if (-not (Test-Path -LiteralPath $Path -PathType Container)) { return $null }
        $games = @($Path, (Join-Path $Path 'game'))
        $kits = @($Path)
        $kits += @(Get-ChildItem -LiteralPath $Path -Directory -ErrorAction SilentlyContinue | Where-Object {
            Test-Path -LiteralPath (Join-Path $_.FullName 'hookshot') -PathType Container } | ForEach-Object { $_.FullName })
        foreach ($k in $kits) {
            $kg = if (Get-Command Get-KitHookshotGame -ErrorAction SilentlyContinue) { Get-KitHookshotGame $k } else { Join-Path $k 'hookshot\game' }
            $games += $kg
        }
        foreach ($g in $games) {
            $files = Get-SquadalaV3GameFiles $g
            if ($files) { return [pscustomobject]@{ Game = [string]$g; Files = $files } }
        }
    } catch { }
    return $null
}

# Every earlier kit's game on this PC with its files, the one played last first: this kit's own (a kit updated in place),
# then the kits started on this PC (kits.txt; a kit moved since or on a drive that is gone is not there: asked then).
function Find-SquadalaV3Games([string]$Kit) {
    $kits = @($Kit)
    $list = Join-Path (Get-LongshotLocalAppData) 'OoT-Coop\kits.txt'
    try { if (Test-Path -LiteralPath $list) { $kits += @(Get-Content -LiteralPath $list | ForEach-Object { "$_".Trim() } | Where-Object { $_ }) } } catch { }
    $out = @()
    $seen = @{}
    foreach ($k in $kits) {
        try {
            if ((Get-Command Test-KitPathDrive -ErrorAction SilentlyContinue) -and -not (Test-KitPathDrive $k)) { continue }
            $g = if (Get-Command Get-KitHookshotGame -ErrorAction SilentlyContinue) { Get-KitHookshotGame $k } else { Join-Path $k 'hookshot\game' }
            $files = Get-SquadalaV3GameFiles $g
            if (-not $files) { continue }
            $key = [System.IO.Path]::GetFullPath($files).TrimEnd('\').ToLowerInvariant()
            if ($seen[$key]) { continue }
            $seen[$key] = $true
            $out += [pscustomobject]@{ Game = [string]$g; Files = $files; Played = (Get-SquadalaV3Played $g) }
        } catch { }
    }
    return @($out | Sort-Object -Property Played -Descending)
}

# A path as compared (no \\?\ prefix, full, no trailing \), '' when it is none.
function Get-SquadalaPathKey([string]$Path) {
    if (-not $Path) { return '' }
    $p = $Path
    if ($p.StartsWith('\\?\')) { $p = $p.Substring(4) }
    try { return [System.IO.Path]::GetFullPath($p).TrimEnd('\').ToLowerInvariant() } catch { return $p.TrimEnd('\').ToLowerInvariant() }
}

# The dump folder Longshot 4 builds from: <home>\game-files\ with romfs and exefs as junctions to the earlier game's
# romfs\ and .longshot_exefs\ (nothing copied here; the builder copies the romfs into its game folder, hard links on one
# drive). The builder refuses a link INSIDE a dump's romfs or exefs, never the folder it is given (game-files checks.rs
# refuse_dump_links, called on romfs and on exefs: "The folder itself may be one"). A junction naming another game is
# made again; a real folder there is never touched. Returns the folder, or '' (said why).
function New-SquadalaV3GameDump([string]$SqHome, [string]$Files) {
    $dump = Join-Path $SqHome 'game-files'
    $want = @{ romfs = (Join-Path $Files 'romfs'); exefs = (Join-Path $Files '.longshot_exefs') }
    try {
        New-Item -ItemType Directory -Force -Path $dump | Out-Null
        foreach ($n in 'romfs', 'exefs') {
            $l = Join-Path $dump $n
            $it = Get-Item -LiteralPath $l -Force -ErrorAction SilentlyContinue
            if ($it) {
                if (-not $it.LinkType) { throw "$l is a folder of its own, not Squadala's link" }
                if ((Get-SquadalaPathKey "$(@($it.Target)[0])") -eq (Get-SquadalaPathKey $want[$n])) { continue }
                [System.IO.Directory]::Delete($l)   # (the junction only, never what it names)
            }
            New-Item -ItemType Junction -Path $l -Value $want[$n] | Out-Null
        }
        return $dump
    } catch {
        Write-Host "The game files of your earlier kit ($Files) could not be used: $($_.Exception.Message)" -ForegroundColor Yellow
        return ''
    }
}

# Is $Path a .nup package: Longshot 4's builder takes a file only when it starts with NUP 01 (ls41 builder
# game-files/src/nup.rs, "not_a_nup"), as the pack tool does (tools/puppet_pack/nup.py is_nup). Report Sammy-Sama 12-10
# (0.14.0): longshot.exe given at the game-file question passed (any file did), was stored in profile.json and given to
# the builder ("is not a .nup package") and the pack ("No folder ...longshot.exe").
function Test-SquadalaNupFile([string]$Path) {
    if (-not $Path) { return $false }
    $fs = $null
    try {
        if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $false }
        # (.NET opens a relative path from the process folder, not PowerShell's: the full path first)
        $full = (Resolve-Path -LiteralPath $Path).ProviderPath
        $fs = [System.IO.File]::Open($full, 'Open', 'Read', 'ReadWrite, Delete')
        $h = New-Object byte[] 4
        if ($fs.Read($h, 0, 4) -ne 4) { return $false }
        return ($h[0] -eq 0x4E -and $h[1] -eq 0x55 -and $h[2] -eq 0x50 -and $h[3] -eq 1)
    } catch { return $false } finally { if ($fs) { $fs.Dispose() } }
}

# The plain words for a file given or stored as the game that is no .nup (Test-SquadalaNupFile): what it is, and what
# the game file is.
function Get-SquadalaNotNupWords([string]$Path) {
    $name = Split-Path -Leaf $Path
    $what = if ($name -match '(?i)^longshot(launcher)?\.exe$' -or $Path -match '(?i)[\\/]LongshotLauncher-data[\\/]') { "that is Longshot's own program, not your game" }
            elseif ($name -match '(?i)\.(exe|dll|bat|cmd|lnk|ps1)$') { 'that is a program, not your game' }
            elseif ($name -match '(?i)\.(nsp|xci)$') { 'that is the Switch game itself, which Longshot cannot read' }
            elseif ($name -match '(?i)\.nup$') { 'it does not start like a .nup (damaged, or a download or copy that did not finish)' }
            else { 'it is not a .nup game file' }
    return "$Path is not your game file: $what. Your game file is the .nup your dumper wrote when you dumped the game: one big file (about 25 GB) whose name ends in .nup."
}

# Is $Game a game Longshot 4 can build from: a .nup file (Test-SquadalaNupFile), or a dump folder with romfs\ and
# exefs\main (through the dump's junctions: an earlier kit deleted since leaves them naming nothing).
function Test-SquadalaGameSource([string]$Game) {
    if (-not $Game) { return $false }
    try {
        if (Test-Path -LiteralPath $Game -PathType Leaf) { return (Test-SquadalaNupFile $Game) }
        return ((Test-Path -LiteralPath (Join-Path $Game 'romfs') -PathType Container) -and (Test-Path -LiteralPath (Join-Path $Game 'exefs\main') -PathType Leaf))
    } catch { return $false }
}

# Bytes the builder copies onto Squadala's drive from a dump on another drive (the game's unpacked files: about 24 GB,
# docs/setup.md "Before you start"); one on the same drive is hard-linked (nothing).
$script:SquadalaDumpCopyBytes = 26GB
function Get-SquadalaDumpCopyBytes([string]$SqHome, [string]$Game) {
    if (-not $Game -or (Test-Path -LiteralPath $Game -PathType Leaf)) { return 0 }
    try {
        $romfs = Join-Path $Game 'romfs'
        $it = Get-Item -LiteralPath $romfs -Force -ErrorAction Stop
        $from = if ($it.LinkType) { "$(@($it.Target)[0])" } else { $romfs }
        if ($from.StartsWith('\\?\')) { $from = $from.Substring(4) }
        $a = [System.IO.Path]::GetPathRoot([System.IO.Path]::GetFullPath($from))
        $b = [System.IO.Path]::GetPathRoot([System.IO.Path]::GetFullPath($SqHome))
        if ($a -ieq $b) { return 0 }
    } catch { }
    return $script:SquadalaDumpCopyBytes
}

# Where install.json, the finder and the question put the player's Longshot. $Remembered: install.json's folder.
# Asks once when none is found ("Where is your Longshot? (Enter = I don't have it)"); the answer is kept by the caller.
function Read-SquadalaLongshotFolder([string]$Tag = '4') {
    if (Get-Command Clear-KitKeysAhead -ErrorAction SilentlyContinue) { [void](Clear-KitKeysAhead) }
    # (owner 12-10, report #535: players pasted their earlier Squadala kit here; it is only for a Longshot 4 of their own, and
    # an earlier kit pasted anyway is still used as that kit: Get-SquadalaV3GameIn)
    Write-Host "Only if you already have your own Longshot $Tag build (installed yourself, not by Squadala): paste its folder (the one with Longshot.exe, or your Longshot launcher's folder)."
    Write-Host 'No Longshot of your own (an earlier Squadala kit is not one)? Press Enter with nothing typed to skip: Squadala brings its own.'
    Write-Host "Your Longshot $Tag folder (Enter = skip):"
    return (Read-SquadalaLine)
}

# The Squadala profile's game file (profile.json "game"; a relative one is the profile's, as the builder reads it,
# build.md:296), or '' when it names none. $Pj: the profile.json read (Read-LongshotJson).
function Get-SquadalaProfileGame([string]$ProfileDir, $Pj) {
    if (-not $Pj -or -not $Pj.game) { return '' }
    $g = [string]$Pj.game
    if (-not [System.IO.Path]::IsPathRooted($g)) { $g = Join-Path $ProfileDir $g }
    return $g
}

# The game file this start builds from. Every stored path is checked before it is used: $Stored (the Squadala
# profile's, Get-SquadalaProfileGame), else the found Longshot profile's ($Base.Game), else the .nup this kit remembers
# (hookshot\game-files.txt; start.ps1 Copy-KitGameFilesFrom puts an earlier kit's there), else the earlier kit's game
# files ($V3Files: Find-SquadalaV3Games / Get-SquadalaV3GameIn, named through New-SquadalaV3GameDump in $SqHome), else
# the question (Get-SquadalaGameFile) after one line saying why. A stored file that is gone (moved, renamed, its drive
# not there, a reinstall after an uninstall that kept the profile, an earlier kit deleted) is said and the next source
# is asked, so a dead path is never taken again; the caller stores the answer in the profile (Set-SquadalaProfileGame).
# '' when none is there.
# A good stored .nup: a newer .nup beside it, the kit or the kit's parent is asked about once (Find-SquadalaNewerGame).
# $Choose (Tools\Choose Game File.bat, Start Squadala.bat -ChooseGame): the PC's .nup files listed, or one dragged in
# (Select-SquadalaAnotherGame); nothing chosen keeps the stored one.
function Resolve-SquadalaGame([string]$Kit, [string]$Stored, $Base, [string]$V3Files = '', [string]$SqHome = '', [switch]$Choose) {
    if ($Choose) {
        $g = Select-SquadalaAnotherGame $Kit $SqHome $Stored
        if ($g) { return $g }
    }
    if ($Stored) {
        if (Test-SquadalaGameSource $Stored) {
            if (-not $Choose) { $g = Find-SquadalaNewerGame $Kit $SqHome $Stored; if ($g) { return $g } }
            return $Stored
        }
        # (a stored file that is no .nup, e.g. longshot.exe from 0.14.0's question, is said and dropped: the answer
        # below is stored in its place, Set-SquadalaProfileGame)
        if (Test-Path -LiteralPath $Stored -PathType Leaf) { Write-Host "Squadala's stored game file is wrong: $(Get-SquadalaNotNupWords $Stored)" -ForegroundColor Yellow }
        else { Write-Host "Your game file is not at $Stored any more (moved, renamed, or its drive is not there)." -ForegroundColor Yellow }
    }
    if ($Base -and $Base.Game -and (Test-SquadalaGameSource $Base.Game)) { return [string]$Base.Game }
    $g = Get-SquadalaNotedGame $Kit
    if ($g) { return [System.IO.Path]::GetFullPath($g) }
    $why = 'no Longshot 4 with your game, no .nup an earlier kit remembers, and no earlier kit''s built game was found on this PC'
    if ($V3Files -and $SqHome) {
        $d = New-SquadalaV3GameDump $SqHome $V3Files
        if ($d -and (Test-SquadalaGameSource $d)) {
            Write-Host "Your game is built from your earlier kit's game files ($V3Files): no .nup needed. Keep that kit folder (or your .nup) for later updates."
            return $d
        }
        $why = 'your earlier kit''s game files could not be used (said above)'
    }
    # (owner 12-10, 0.14.1: the PC is looked through before anyone is asked; the question only when nothing good is there)
    $g = Find-SquadalaGameOnPc $Kit $SqHome $Stored
    if ($g -and (Test-SquadalaGameSource $g)) { return [System.IO.Path]::GetFullPath($g) }
    if ($g) { Write-Host (Get-SquadalaNotNupWords $g) -ForegroundColor Yellow }
    Write-Host "Squadala needs your game file (.nup) once to build the game: $why." -ForegroundColor Yellow
    $g = Get-SquadalaGameFile $Kit
    if ($g -and (Test-SquadalaGameSource $g)) { return [System.IO.Path]::GetFullPath($g) }
    return ''
}

# The top-level member $Key of the JSON object in $Text: @{ Open (the object's '{'); At, End (its value's span; At -1:
# no such member) }, or $null when $Text holds no object.
function Find-SquadalaJsonMember([string]$Text, [string]$Key) {
    $n = $Text.Length
    $want = '"' + $Key + '"'
    $depth = 0; $open = -1; $i = 0
    while ($i -lt $n) {
        $c = $Text[$i]
        if ($c -eq '"') {
            $s = $i; $i++
            while ($i -lt $n -and $Text[$i] -ne '"') { if ($Text[$i] -eq '\') { $i++ }; $i++ }
            $i++
            if ($depth -eq 1 -and $Text.Substring($s, [math]::Min($i, $n) - $s) -eq $want) {
                $k = $i
                while ($k -lt $n -and " `t`r`n".Contains($Text[$k])) { $k++ }
                if ($k -lt $n -and $Text[$k] -eq ':') {
                    $vs = $k + 1
                    while ($vs -lt $n -and " `t`r`n".Contains($Text[$vs])) { $vs++ }
                    $ve = $vs
                    if ($ve -lt $n -and $Text[$ve] -eq '"') {
                        $ve++
                        while ($ve -lt $n -and $Text[$ve] -ne '"') { if ($Text[$ve] -eq '\') { $ve++ }; $ve++ }
                        $ve++
                    } else { while ($ve -lt $n -and -not ",}] `t`r`n".Contains($Text[$ve])) { $ve++ } }
                    if ($ve -gt $n) { return $null }
                    return [pscustomobject]@{ Open = $open; At = $vs; End = $ve }
                }
            }
            continue
        }
        if ($c -eq '{' -or $c -eq '[') { if ($depth -eq 0) { if ($c -ne '{') { return $null }; $open = $i }; $depth++ }
        elseif ($c -eq '}' -or $c -eq ']') { $depth--; if ($depth -eq 0) { break } }
        $i++
    }
    if ($open -lt 0) { return $null }
    return [pscustomobject]@{ Open = $open; At = -1; End = -1 }
}

# The Squadala profile's "game" set to $Game, as v4's own editors write profile.json (the same way as kit-paths.ps1
# Sync-KitOriginalProfile): under <profile>\.longshot-edit.lock, the new text to profile.json.bak first, then profile.json
# rewritten in place, the .bak removed; only the "game" value changes (put first in the object when it had none),
# every other byte is kept. '' when written, else the line to say (the game is still built from $Game this start).
function Set-SquadalaProfileGame([string]$ProfileDir, [string]$Game) {
    $file = Join-Path $ProfileDir 'profile.json'
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { return '' }
    $enc = New-Object System.Text.UTF8Encoding($false)
    $wait = if ($script:KitProfileLockWaitMs) { $script:KitProfileLockWaitMs } else { 2000 }
    $lock = $null
    try {
        $lock = [System.IO.File]::Open((Join-Path $ProfileDir '.longshot-edit.lock'), 'OpenOrCreate', 'ReadWrite', 'ReadWrite, Delete')
        $until = (Get-Date).AddMilliseconds($wait)
        $locked = $false
        while (-not $locked) {
            try { $lock.Lock(0, [long]::MaxValue); $locked = $true }
            catch [System.IO.IOException] {
                if ((Get-Date) -ge $until) { return "Squadala's profile is being changed by Longshot: the game file's new place is not stored yet (the next start asks again)." }
                Start-Sleep -Milliseconds 50
            }
        }
        $bytes = [System.IO.File]::ReadAllBytes($file)
        $bom = $bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF
        $text = $enc.GetString($bytes, $(if ($bom) { 3 } else { 0 }), $bytes.Length - $(if ($bom) { 3 } else { 0 }))
        $m = Find-SquadalaJsonMember $text 'game'
        if (-not $m) { return "Squadala's profile ($file) cannot be read: the game file's new place is not stored (the next start asks again)." }
        $v = ConvertTo-Json $Game
        if ($m.At -ge 0) { $next = $text.Substring(0, $m.At) + $v + $text.Substring($m.End) }
        else {
            $k = $m.Open + 1
            while ($k -lt $text.Length -and " `t`r`n".Contains($text[$k])) { $k++ }
            $sep = if ($k -lt $text.Length -and $text[$k] -eq '}') { '' } else { ', ' }
            $next = $text.Substring(0, $m.Open + 1) + '"game": ' + $v + $sep + $text.Substring($m.Open + 1)
        }
        $out = $enc.GetBytes($next)
        if ($bom) { $out = [byte[]](0xEF, 0xBB, 0xBF) + $out }
        $bak = "$file.bak"
        [System.IO.File]::WriteAllBytes($bak, $out)
        $fs = [System.IO.File]::Open($file, 'Open', 'ReadWrite', 'ReadWrite, Delete')
        try { $fs.Write($out, 0, $out.Length); $fs.SetLength($out.Length); $fs.Flush($true) } finally { $fs.Dispose() }
        Remove-Item -LiteralPath $bak -Force
        return ''
    } catch {
        return "The game file's new place could not be stored in Squadala's profile ($($_.Exception.Message)); its copy, if any, is $file.bak."
    } finally {
        if ($lock) { $lock.Dispose() }
    }
}

# The .nup this kit remembers (hookshot\game-files.txt) when it is still there, else ''.
function Get-SquadalaNotedGame([string]$Kit) {
    $note = Join-Path $Kit 'hookshot\game-files.txt'
    if (Test-Path -LiteralPath $note) {
        foreach ($l in Get-Content -LiteralPath $note) {
            $f = $l.Trim().Trim('"')
            if ($f -and $f -like '*.nup' -and (Test-SquadalaNupFile $f)) { return $f }
        }
    }
    return ''
}

# The game file found on this PC (kit-paths.ps1 Find-KitGameNupAnswer: the usual places, every drive, the right game
# only; several: picked from a list), checked by the kit's own dumpcheck.py with the pack's Python (Get-SquadalaPackPython
# fetches it once when it is not there yet: the build needs it anyway). '' when nothing good was found, the check cannot
# run (no Python, no dumpcheck.py: an unchecked file is never taken) or kit-paths.ps1 is not loaded; the caller asks then.
# $Remembered: the stored file that is gone (its name wins among several).
function Find-SquadalaGameOnPc([string]$Kit, [string]$SqHome, [string]$Remembered = '') {
    try {
        if (-not (Get-Command Find-KitGameNupAnswer -ErrorAction SilentlyContinue)) { return '' }
        $dc = Join-Path $Kit 'tools\puppet_pack\dumpcheck.py'
        if (-not (Test-Path -LiteralPath $dc -PathType Leaf)) { return '' }
        $py = if (Get-Command Get-SquadalaPackPython -ErrorAction SilentlyContinue) { Get-SquadalaPackPython $Kit $SqHome } else { '' }
        if (-not $py -or -not (Test-Path -LiteralPath $py -PathType Leaf)) { return '' }
        $user = if ($SqHome) { $SqHome } else { $Kit }
        $g = Find-KitGameNupAnswer $Remembered $Kit (New-KitNupCheck $py $dc $user)
        if ($g -and (Test-Path -LiteralPath $g -PathType Leaf)) { return $g }
    } catch { }
    return ''
}

# The Python the .nup check runs with when it is on this PC already (Get-SquadalaPackPython's places, nothing
# downloaded: no Python yet -> no new-file question, as before 0.14.1), else ''.
function Get-SquadalaPythonHere([string]$Kit, [string]$SqHome) {
    if ($script:SquadalaPackPython) { return $script:SquadalaPackPython }
    foreach ($p in @($(if ($SqHome) { Join-Path $SqHome 'python\python.exe' }), (Join-Path $Kit 'hookshot\tools\python\python.exe'))) {
        if ($p -and (Test-Path -LiteralPath $p -PathType Leaf)) { return $p }
    }
    return ''
}
# Where the new-file answers are kept (kit-paths.ps1 Request-KitNewerNup): Squadala home, so a kit moved keeps them.
function Get-SquadalaNupAnswersFile([string]$SqHome) { return (Join-Path $SqHome 'game-file-answers.txt') }

# A newer .nup beside the stored one, asked about once (kit-paths.ps1 Find-KitNewerNups / Request-KitNewerNup): its
# path when the player said yes, else ''. The look is names only; the check (dumpcheck.py) runs only on a new file.
function Find-SquadalaNewerGame([string]$Kit, [string]$SqHome, [string]$Stored, $ReadLine = $null, $Redirected = $null) {
    try {
        if (-not $SqHome -or -not (Test-Path -LiteralPath $Stored -PathType Leaf)) { return '' }
        if (-not (Get-Command Request-KitNewerNup -ErrorAction SilentlyContinue)) { return '' }
        $note = Get-SquadalaNupAnswersFile $SqHome
        if (@(Find-KitNewerNups $Stored $Kit $note).Count -eq 0) { return '' }
        $dc = Join-Path $Kit 'tools\puppet_pack\dumpcheck.py'
        $py = Get-SquadalaPythonHere $Kit $SqHome
        if (-not $py -or -not (Test-Path -LiteralPath $dc -PathType Leaf)) { return '' }
        $g = Request-KitNewerNup $Stored $Kit (New-KitNupCheck $py $dc $SqHome) $note 60 $ReadLine $Redirected
        if ($g -and (Test-SquadalaGameSource $g)) { return [System.IO.Path]::GetFullPath($g) }
    } catch { }
    return ''
}

# Choose Game File: the good .nup files on this PC (kit-paths.ps1 Find-KitGameNups) in a numbered list even when there is
# one, or another dragged in; none found: the drag-in question. The newer files beside the one chosen are noted as
# answered, so an older file chosen on purpose is not asked about at the next start. '' when nothing new was chosen
# (a window nobody sits at, no answer): the stored one stays. $ReadLine / $Redirected / $Check / $Places: tests.
function Select-SquadalaAnotherGame([string]$Kit, [string]$SqHome, [string]$Stored, $ReadLine = $null, $Redirected = $null, [scriptblock]$Check = $null, $Places = $null) {
    if ($null -eq $Redirected) { $Redirected = $true; try { $Redirected = [Console]::IsInputRedirected } catch { } }
    if ($Redirected -and -not $ReadLine) { Write-Host 'Choose Game File needs a window to answer in: nothing changed.' -ForegroundColor Yellow; return '' }
    Write-Host 'Choose another game file for Squadala.'
    if ($Stored) { Write-Host "  The one you use now: $Stored" }
    if (-not $Check -and (Get-Command New-KitNupCheck -ErrorAction SilentlyContinue)) {
        $dc = Join-Path $Kit 'tools\puppet_pack\dumpcheck.py'
        $py = if (Get-Command Get-SquadalaPackPython -ErrorAction SilentlyContinue) { Get-SquadalaPackPython $Kit $SqHome } else { Get-SquadalaPythonHere $Kit $SqHome }
        if ($py -and (Test-Path -LiteralPath $py -PathType Leaf) -and (Test-Path -LiteralPath $dc -PathType Leaf)) { $Check = New-KitNupCheck $py $dc $(if ($SqHome) { $SqHome } else { $Kit }) }
    }
    $g = ''
    if ($Check -and (Get-Command Find-KitGameNups -ErrorAction SilentlyContinue)) {
        Write-Host 'Looking for game files (.nup) on this PC...'
        $found = @()
        try { $found = @(Find-KitGameNups $Stored $Kit $Check $Places) } catch { }
        if ($found.Count -gt 0) { $g = Select-KitGameNup $found 0 $ReadLine $Redirected -List }
        else { Write-Host '  No other game file found on this PC.' }
    }
    if (-not $g) { $g = Read-SquadalaGameAnswer $ReadLine $Redirected }
    if (-not $g -or -not (Test-SquadalaGameSource $g)) { return '' }
    $g = [System.IO.Path]::GetFullPath($g)
    if ($Stored -and $g -ieq $Stored) { Write-Host '  That is the one you use now: nothing changed.'; return '' }
    if ($SqHome -and (Get-Command Find-KitNewerNups -ErrorAction SilentlyContinue)) {
        $note = Get-SquadalaNupAnswersFile $SqHome
        foreach ($f in @(Find-KitNewerNups $g $Kit $note)) { Add-KitNupAnswer $note $f }
    }
    Write-Host "  Using $g from now on: the game is built from it."
    return $g
}

# The game file when there is no Longshot profile to take it from: the 0.13 kit's remembered file
# (hookshot\game-files.txt), else asked once.
function Get-SquadalaGameFile([string]$Kit) {
    $f = Get-SquadalaNotedGame $Kit
    if ($f) { return $f }
    return (Read-SquadalaGameAnswer)
}

# One line typed, pasted or dragged in, read as the 0.13 start reads its questions (console-mode.ps1 Read-KitPath:
# keys typed before the question cleared, then key by key until Enter; quotes of a drag taken off; Enter alone with a
# file copied in Explorer takes that file). Not Read-Host: report #535 (0.14.0, hiddenblitz) shows the .nup question
# ending at once with nothing typed, and the start quitting ("Start Squadala again"): an Enter left in the window from
# the question before (row 87 had the same with the 0.13 start, which then moved to Read-TimedLine).
# $null = the console's (Read-KitPath, Read-Host when console-mode.ps1 is not there); tests give a scriptblock.
function Read-SquadalaLine($ReadLine = $null, [scriptblock]$Fits = $null) {
    if ($ReadLine) { return "$(& $ReadLine)".Trim().Trim('"') }
    if (-not (Get-Command Read-KitPath -ErrorAction SilentlyContinue)) {
        $cm = Join-Path $PSScriptRoot 'console-mode.ps1'
        if (Test-Path -LiteralPath $cm) { . $cm }
    }
    if (Get-Command Read-KitPath -ErrorAction SilentlyContinue) { return "$(Read-KitPath 0 $Fits)".Trim().Trim('"') }
    if (Get-Command Clear-KitKeysAhead -ErrorAction SilentlyContinue) { [void](Clear-KitKeysAhead) }
    return "$(Read-Host)".Trim().Trim('"')
}

# The game file asked for until one is given: an empty line, a path that is no file, or a file that is no .nup
# (longshot.exe, report Sammy-Sama 12-10; Test-SquadalaNupFile) is said and asked again (never the start's end with
# "Start Squadala again"). Input that is no console (a scripted start): asked once; '' unless a .nup came.
# $ReadLine / $Redirected: tests.
function Read-SquadalaGameAnswer($ReadLine = $null, $Redirected = $null) {
    if ($null -eq $Redirected) { $Redirected = $true; try { $Redirected = [Console]::IsInputRedirected } catch { } }
    for ($i = 0; ; $i++) {
        Write-Host 'Drag your game file (the .nup) into this window, then press Enter:'
        $line = Read-SquadalaLine $ReadLine { param($p) $p -like '*.nup' }
        if ($line -and (Test-SquadalaNupFile $line)) { return $line }
        if ($Redirected -or ($ReadLine -and $i -ge 20)) { return '' }
        if ($line -and (Test-Path -LiteralPath $line -PathType Leaf)) { Write-Host "$(Get-SquadalaNotNupWords $line) Drag that .nup into this window." -ForegroundColor Yellow }
        elseif ($line -and (Test-Path -LiteralPath $line -PathType Container)) { Write-Host "$line is a folder. Drag the .nup file itself (one big file whose name ends in .nup) into this window." -ForegroundColor Yellow }
        elseif ($line) { Write-Host "There is no file at $line. Drag the .nup file itself into this window." -ForegroundColor Yellow }
        else { Write-Host 'Nothing arrived. Drag the .nup file into this window (or paste its path), then press Enter. Close the window to stop.' -ForegroundColor Yellow }
    }
}

# The desktop shortcut "Squadala": runs this kit's Start Squadala.bat, never Longshot.exe (only the script sets
# LONGSHOT_CACHE and --profile; the program alone would play its default profile on its default cache).
function Set-SquadalaShortcut([string]$Kit) {
    try {
        $desk = if ($env:OOT_COOP_DESKTOP) { $env:OOT_COOP_DESKTOP } else { [Environment]::GetFolderPath('Desktop') }
        $s = (New-Object -ComObject WScript.Shell).CreateShortcut((Join-Path $desk 'Squadala.lnk'))
        $top = if (Get-Command Get-KitTop -ErrorAction SilentlyContinue) { Get-KitTop $Kit } else { $Kit }   # (kit-paths.ps1)
        $bat = Join-Path $top 'Start Squadala.bat'
        if ($s.TargetPath -ine $bat) {
            $s.TargetPath = $bat; $s.WorkingDirectory = $top
            $ico = Join-Path $Kit 'scripts\squadala.ico'
            if (Test-Path -LiteralPath $ico) { $s.IconLocation = $ico }
            $s.Save()
        }
    } catch { }
}

# The kit's own mods in the profile (design-v4-kit-mods P1): the folders under <profile>\mods the kit puts there, by
# folder name; Longshot names such a folder's row by its id (Get-KitModId: its mod.toml's, else local/<folder>). One source per name:
# the pack's folder is puppet-pack.ps1's (Get-SquadalaPackPaths); Character Select's is the pin's (kit-paths.ps1
# Get-KitCharacterSelectPin, P4), only when the copy there is the kit's (its stamp coop-charsel.txt): a copy the player
# put in by hand is theirs to switch.
function Get-SquadalaKitModFolders([string]$SqHome, [string]$ProfileDir, [string]$Kit = '') {
    $f = @(Split-Path -Leaf (Get-SquadalaPackPaths $SqHome $ProfileDir).Mod)
    if ($Kit -and (Get-Command Get-KitCharacterSelectPin -ErrorAction SilentlyContinue)) {
        $op = Get-KitCharacterSelectPin $Kit
        if ($op -and $op.folder -and (Test-Path -LiteralPath (Join-Path $ProfileDir "mods\$($op.folder)\coop-charsel.txt") -PathType Leaf)) { $f += [string]$op.folder }
    }
    return $f
}

# profile.json's entry for the manual mod <profile>\mods\$Folder: { On; Copied } (an entry without "on" is on, as
# Test-KitModListOff reads it), or $null when the list has none (or no readable profile.json). Its entry is the first
# whose "id" is exactly the folder's id (Get-KitModId; loader/mod.rs:1849): one for the folder under another id (a stale
# local/<folder>, or only its "path") is not Longshot's switch for it, so it is not taken here either.
function Get-SquadalaModEntry([string]$ProfileDir, [string]$Folder) {
    $pj = Join-Path $ProfileDir 'profile.json'
    if (-not (Test-Path -LiteralPath $pj -PathType Leaf)) { return $null }
    try { $j = [System.IO.File]::ReadAllText($pj) | ConvertFrom-Json } catch { return $null }
    $id = Get-KitModId (Join-Path $ProfileDir 'mods') $Folder
    foreach ($e in @($j.mods)) {
        if (-not $e) { continue }
        if ("$($e.id)" -ceq $id) {
            return [pscustomobject]@{ On = ($null -eq $e.on -or $e.on -eq $true); Copied = ($e.copied -eq $true) }
        }
    }
    return $null
}

# Runs $Exe (our Longshot.exe) with $Arguments and LONGSHOT_CACHE = $Cache, no window: { Code; Out } (its stdout).
function Invoke-SquadalaModTool([string]$Exe, [string[]]$Arguments, [string]$Cache) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $Exe
    $psi.Arguments = Join-SquadalaArgs $Arguments
    $psi.WorkingDirectory = Split-Path -Parent $Exe
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.EnvironmentVariables['LONGSHOT_CACHE'] = $Cache
    try { $p = [System.Diagnostics.Process]::Start($psi) }
    catch { return [pscustomobject]@{ Code = -1; Out = ''; Err = $_.Exception.Message } }
    $err = $p.StandardError.ReadToEndAsync()
    $out = $p.StandardOutput.ReadToEnd()
    $p.WaitForExit()
    return [pscustomobject]@{ Code = $p.ExitCode; Out = "$out"; Err = "$($err.Result)" }
}

# Switches the kit's own mods on in Longshot's list with Longshot's own command (design-v4-kit-mods P1, round 2 R1-R4):
# `Longshot.exe mod --profile <p> --output json enable <id>` (id: Get-KitModId, local/<folder> without a mod.toml; the builder's flags before the subcommand,
# main.rs split_mod_args; enable records first, then switches on under the profile lock: modtool service.rs Enable).
# The cause it mends: a folder the list does not name is entered OFF ("on": false, "copied": true) once
# mods_recorded is set (record.rs), so a pack switched in after a build stayed off and its ExeFS was not applied.
# Per folder in $Folders: absent folder -> nothing (enable of an unrecorded id is not_found); no entry, or an entry off
# with "copied" (Longshot's own record, never the player's choice) -> enable; on -> nothing; off without "copied" (the
# player switched it off) -> left off, said in one line. A failed enable (exit != 0; --output json's error.code) is
# one line with the player's hint; the start goes on without that mod and the next start tries again.
# $Failed (optional): folders whose enable failed this start, added to and skipped (one try, one line per start).
# Returns how many it switched on (the list changed: a build follows).
function Enable-SquadalaMods([string]$Exe, [string]$ProfileDir, [string]$Cache, [string[]]$Folders, [hashtable]$Failed = $null) {
    $on = 0
    foreach ($f in @($Folders)) {
        if (-not $f -or -not (Test-Path -LiteralPath (Join-Path $ProfileDir "mods\$f") -PathType Container)) { continue }
        if ($Failed -and $Failed.ContainsKey($f)) { continue }
        $name = if ($f -eq 'coop-puppet') { 'co-op pack' } else { $f }
        $e = Get-SquadalaModEntry $ProfileDir $f
        if ($e -and $e.On) { continue }
        if ($e -and -not $e.Copied) {
            Write-Host "  ${name}: left off (switched off in Squadala's Mods tab; switch it on there to have it in the game)." -ForegroundColor Yellow
            continue
        }
        $id = Get-KitModId (Join-Path $ProfileDir 'mods') $f
        $r = Invoke-SquadalaModTool $Exe @('mod', '--profile', $ProfileDir, '--output', 'json', 'enable', $id) $Cache
        if ($r.Code -eq 0) {
            $why = if ($e) { "it was off in Longshot's list" } else { "it was not in Longshot's list yet" }
            Write-Host "  ${name}: switched on ($why)" -ForegroundColor Green
            $on++
            continue
        }
        $code = ''; $text = ''
        foreach ($l in @("$($r.Out)" -split "`n")) {
            $t = $l.Trim()
            if (-not $t.StartsWith('{')) { continue }
            try { $j = $t | ConvertFrom-Json } catch { continue }
            if ($j.error) { $code = "$($j.error.code)"; $text = "$($j.error.text)" }
        }
        if ($Failed) { $Failed[$f] = $true }
        if (-not $code) { $code = "exit $($r.Code)" }
        if (-not $text) { $text = (("$($r.Err)" -split "`n" | Where-Object { $_.Trim() } | Select-Object -Last 1) -as [string]).Trim() }
        $hint = switch ($code) {
            'needs_trust' { 'accept it in the Mods tab' }
            'not_found' { 'its folder is missing: Start Squadala puts it back next start' }
            default { $text }
        }
        Write-Host "  ${f}: not switched on (${code}: ${text}). ${hint}" -ForegroundColor Yellow
    }
    return $on
}

# fix-native-tabs-cs (owner, 0.14.0-rc1 2026-12-08: an NPC pick on the Characters page said Snail's mod was needed):
# Longshot 4.1 builds a mod's ExeFS code only once the player accepted it, a mod of the emulators' layout too (no
# mod.toml: api loader/mod.rs plain_code_row; exefs.rs "not applied: it waits for the player to accept it"), so the code
# patch of the Character Select copy the kit installs for the player was never in the game. The kit accepts the code of
# ITS OWN copies ($Folders: Get-SquadalaKitModFolders, the pack's and Character Select's with the kit's stamp; a copy put
# in by hand is the player's to accept in the Mods tab) as a launcher that asked the player itself does (modtool
# cmd/allow.rs: `mod allow <id> --yes --sha256 <hash>`, no window, the yes bound to the code as it is now). The hash is
# Longshot's own: `mod --profile <p> --output json installed` gives each row's "trust" ("asks") and "sha256" (state.rs:
# a files row's code hash). Only folders with files in exefs\ are looked up; one line per id not accepted, the start goes
# on. Run before the build, so this build has the code. Player N's profile gets player 1's trust.json (local-coop.ps1
# Initialize-KitV4LocalProfile; a yes is bound to the copy's content, the same in player N's mirror). Returns how many.
# fix-owner5b-u3 (review CHANGES 1 of fix-native-tabs-cs): the yes is the kit's only for the code the kit itself put in
# its copy, not for whatever sits in the folder now (another .ips dropped into "mods\OoT Character Select\exefs" by
# hand, a tool or a mod manager would be trusted silently, the very thing Longshot's window is for). The SHA-256 of the
# kit's own code for $Folder, lower case: Character Select's pin code_sha256= (comma-separated; his release's .ips
# without his customizer, as Complete-KitCharacterSelectFolder writes it: moves with release=), the pack's the kit's
# charsel-native.ips (tools/puppet_pack/charsel/data, charsel_ui.write_code_patch copies it as it is; a test checks
# the two agree). @() when none is pinned: nothing is accepted by the kit.
$script:SquadalaPackCodeSha256 = 'e9e93e0b94d6946038455bc3767b149b479958fcfc17e3e381e41657cb691b5a'
function Get-SquadalaKitCodeHashes([string]$Kit, [string]$Folder) {
    if ($Folder -eq 'coop-puppet') { return @($script:SquadalaPackCodeSha256) }
    $bundled = Get-SquadalaBundledCodeHashes $Kit $Folder   # (a mod the kit carries whole: its own exefs files)
    if ($null -ne $bundled) { return $bundled }
    if (-not $Kit -or -not (Get-Command Get-KitCharacterSelectPin -ErrorAction SilentlyContinue)) { return @() }
    $op = Get-KitCharacterSelectPin $Kit
    if (-not $op -or "$($op.folder)" -ne $Folder) { return @() }
    return @("$($op.code_sha256)" -split ',' | ForEach-Object { $_.Trim().ToLowerInvariant() } | Where-Object { $_ -match '^[0-9a-f]{64}$' })
}
# The files under $Dir\exefs (any depth) whose SHA-256 is not one of $Hashes, by their name under exefs.
function Get-SquadalaForeignCode([string]$Dir, [string[]]$Hashes) {
    $ex = Join-Path $Dir 'exefs'
    $out = @()
    foreach ($f in @(Get-ChildItem -LiteralPath $ex -File -Recurse -Force -ErrorAction SilentlyContinue)) {
        $h = "$((Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash)".ToLowerInvariant()
        if (@($Hashes) -notcontains $h) { $out += $f.FullName.Substring($ex.Length).TrimStart('\') }
    }
    return $out
}
function Approve-SquadalaKitModCode([string]$Exe, [string]$ProfileDir, [string]$Cache, [string[]]$Folders, [string]$Kit = '') {
    $asking = @(@($Folders) | Where-Object { $_ -and @(Get-ChildItem -LiteralPath (Join-Path $ProfileDir "mods\$_\exefs") -File -ErrorAction SilentlyContinue).Count })
    if (-not $asking.Count) { return 0 }
    $r = Invoke-SquadalaModTool $Exe @('mod', '--profile', $ProfileDir, '--output', 'json', 'installed') $Cache
    $rows = $null
    foreach ($l in @("$($r.Out)" -split "`n")) {
        $t = $l.Trim()
        if (-not $t.StartsWith('{')) { continue }
        try { $j = $t | ConvertFrom-Json } catch { continue }
        if ($j.result -and $null -ne $j.result.mods) { $rows = @($j.result.mods) }
    }
    if ($r.Code -ne 0 -or $null -eq $rows) {
        Write-Host "  The code patches of the kit's mods could not be checked (Longshot.exe mod installed: exit $($r.Code)); if the Mods tab says one waits, accept it there." -ForegroundColor Yellow
        return 0
    }
    $done = 0
    foreach ($f in $asking) {
        $id = Get-KitModId (Join-Path $ProfileDir 'mods') $f
        $row = @($rows | Where-Object { $_ -and "$($_.id)" -ceq $id }) | Select-Object -First 1
        if (-not $row -or -not $row.trust -or $row.trust.asks -ne $true) { continue }
        $name = if ($f -eq 'coop-puppet') { 'co-op pack' } else { $f }
        $foreign = @(Get-SquadalaForeignCode (Join-Path $ProfileDir "mods\$f") (Get-SquadalaKitCodeHashes $Kit $f))
        if ($foreign.Count) {
            Write-Host "  ${name}: its code patch waits to be accepted, and its exefs has code the kit did not put there ($($foreign -join ', ')): the kit leaves it to you; accept it in the Mods tab only if you trust it." -ForegroundColor Yellow
            continue
        }
        $sha = "$($row.sha256)"
        if (-not $sha) {
            Write-Host "  ${name}: its code patch waits to be accepted and Longshot gave no hash of it: accept it in the Mods tab." -ForegroundColor Yellow
            continue
        }
        $a = Invoke-SquadalaModTool $Exe @('mod', '--profile', $ProfileDir, '--output', 'json', 'allow', $id, '--yes', '--sha256', $sha) $Cache
        if ($a.Code -eq 0) {
            Write-Host "  ${name}: its code patch accepted (the kit installed it), so it is in this build" -ForegroundColor Green
            $done++
            continue
        }
        $code = ''; $text = ''
        foreach ($l in @("$($a.Out)" -split "`n")) {
            $t = $l.Trim()
            if (-not $t.StartsWith('{')) { continue }
            try { $j = $t | ConvertFrom-Json } catch { continue }
            if ($j.error) { $code = "$($j.error.code)"; $text = "$($j.error.text)" }
        }
        if (-not $code) { $code = "exit $($a.Code)" }
        if (-not $text) { $text = (("$($a.Err)" -split "`n" | Where-Object { $_.Trim() } | Select-Object -Last 1) -as [string]).Trim() }
        Write-Host "  ${name}: its code patch was not accepted (${code}: ${text}). Accept it in the Mods tab." -ForegroundColor Yellow
    }
    return $done
}

# build-legacy-glitches-0144 (owner 0.15.0: "a legacy glitches mod made by Layz that i want to add"): the mods the kit
# carries whole, as their authors made them: <kit>\hookshot\mods\<folder>, each a manifest mod (a mod.toml asking for
# the permission exefs). Today one: Legacy Glitches by Layz (legacy-glitches: one ExeFS patch, a NOP at main+0x9d6b88).
# Each start puts the kit's copy into <profile>\mods\<folder> (Install-SquadalaBundledMods) and NEVER switches it on:
# Longshot enters a manifest folder it has not listed OFF (loader/mod.rs; Get-KitModTomlId), so it waits in the Mods tab
# until the player switches it on there; the player's switch is never written by the kit. Its code is accepted for the
# player like the kit's own mods (Approve-SquadalaKitModCode: only while every exefs file is the kit's, by SHA-256), so
# Longshot builds it in behind a switch whether it is on or off (docs/modding/unsafe.md "Switching without a build"):
# turning it on or off in the Mods tab then takes only a restart, no build. Its mod.toml says multiplayer = "local": each
# player's own choice in co-op (it changes only that player's own game code; co-op syncs what it leads to, not how).
# The folders the kit carries (those with a mod.toml), by name; @() for a kit without any.
function Get-SquadalaBundledMods([string]$Kit) {
    if (-not $Kit) { return @() }
    $root = Join-Path $Kit 'hookshot\mods'
    return @(Get-ChildItem -LiteralPath $root -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^[A-Za-z0-9][A-Za-z0-9._-]*$' -and (Test-Path -LiteralPath (Join-Path $_.FullName 'mod.toml') -PathType Leaf) } |
        ForEach-Object { $_.Name } | Sort-Object)
}
# The content stamp of a bundled mod's folder: SHA-256 (lower case) over "<file under it, '/'>:<its SHA-256>" lines in
# ordinal order, the kit's stamp file left out. '' for a folder that is not there.
$script:SquadalaBundledStampName = 'coop-bundled.txt'
function Get-SquadalaBundledStamp([string]$Dir) {
    if (-not (Test-Path -LiteralPath $Dir -PathType Container)) { return '' }
    $root = ([System.IO.Path]::GetFullPath($Dir)).TrimEnd('\') + '\'
    $rows = [System.Collections.Generic.List[string]]::new()
    foreach ($f in @(Get-ChildItem -LiteralPath $Dir -File -Recurse -Force -ErrorAction SilentlyContinue)) {
        if ($f.Name -eq $script:SquadalaBundledStampName -and ($f.DirectoryName.TrimEnd('\') + '\') -eq $root) { continue }
        $rows.Add("$($f.FullName.Substring($root.Length) -replace '\\', '/'):$("$((Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash)".ToLowerInvariant())")
    }
    $a = $rows.ToArray()
    [System.Array]::Sort($a, [System.StringComparer]::Ordinal)
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try { $h = $sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes(($a -join "`n") + "`n")) } finally { $sha.Dispose() }
    return (-join ($h | ForEach-Object { $_.ToString('x2') }))
}
# The SHA-256s of the kit's own exefs files for $Folder when it is a mod the kit carries, else $null (not one of them).
function Get-SquadalaBundledCodeHashes([string]$Kit, [string]$Folder) {
    if (-not $Folder -or @(Get-SquadalaBundledMods $Kit) -notcontains $Folder) { return $null }
    $ex = Join-Path $Kit "hookshot\mods\$Folder\exefs"
    return @(Get-ChildItem -LiteralPath $ex -File -Recurse -Force -ErrorAction SilentlyContinue |
        ForEach-Object { "$((Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash)".ToLowerInvariant() })
}
# Puts each mod the kit carries into <profile>\mods\<folder>, stamped (coop-bundled.txt: the kit copy's content stamp).
# A folder there without the stamp is the player's own copy: left as it is. One whose stamp is the kit's now: nothing
# (a file the player changed in it stays, and its code is then not accepted by the kit). Else (none yet, or an older
# kit's): made in mods\_<folder>.new (Longshot skips a folder starting with '_') and swapped in. profile.json is never
# written: a new folder is entered off by Longshot, a folder it lists keeps the player's switch. Never stops the start.
# Returns the folders that hold the kit's copy now (Approve-SquadalaKitModCode's for them).
function Install-SquadalaBundledMods([string]$Kit, [string]$ProfileDir) {
    $out = @()
    foreach ($f in @(Get-SquadalaBundledMods $Kit)) {
        $src = Join-Path $Kit "hookshot\mods\$f"
        $dst = Join-Path $ProfileDir "mods\$f"
        $stampFile = Join-Path $dst $script:SquadalaBundledStampName
        try {
            $want = Get-SquadalaBundledStamp $src
            if (Test-Path -LiteralPath $dst) {
                if (-not (Test-Path -LiteralPath $stampFile -PathType Leaf)) { continue }   # (the player's own copy)
                if ((Read-KitFirstLine $stampFile) -eq $want) { $out += $f; continue }
            }
            $new = Join-Path $ProfileDir "mods\_$f.new"
            if (Test-Path -LiteralPath $new) { Remove-Item -LiteralPath $new -Recurse -Force }
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $new) | Out-Null
            Copy-Item -LiteralPath $src -Destination $new -Recurse -Force
            [System.IO.File]::WriteAllText((Join-Path $new $script:SquadalaBundledStampName), "$want`n")
            $had = Test-Path -LiteralPath $dst
            if ($had) { Remove-Item -LiteralPath $dst -Recurse -Force }
            Move-Item -LiteralPath $new -Destination $dst
            $name = Get-SquadalaBundledName $dst $f
            Write-Host "  ${name}: $(if ($had) { 'updated' } else { 'added' }) in the Mods tab (off until you switch it on there)" -ForegroundColor Green
            $out += $f
        } catch {
            Write-Host "  ${f}: the kit's copy could not be put into the profile ($($_.Exception.Message)); the next start tries again." -ForegroundColor Yellow
        }
    }
    return $out
}
# A mod folder's mod.toml name (its first name = "..." line), else $Fallback.
function Get-SquadalaBundledName([string]$Dir, [string]$Fallback) {
    foreach ($l in @(Get-Content -LiteralPath (Join-Path $Dir 'mod.toml') -ErrorAction SilentlyContinue)) {
        if ($l -match '^\s*name\s*=\s*"([^"]+)"') { return $Matches[1] }
    }
    return $Fallback
}

# Character Select on Longshot 4 (design-v4-kit-mods P4): the 0.13 start's own step (kit-paths.ps1
# Invoke-KitCharacterSelectStep: asked once, the Characters page for every kit, the NPC characters on the player's yes,
# out after "Uninstall Character Select.bat", one copy) on the profile's mods folder, before the pack and the build so his
# ExeFS is in this build; Enable-SquadalaMods then switches the kit's copy on (Get-SquadalaKitModFolders). His tool's
# Python is the pack's (Get-SquadalaPackPython); the game RomFS it reads is taken out of the .nup only when a tool runs
# (kit-paths.ps1 Get-KitCharselRomfs) into <home>\downloads\charsel-romfs, removed here. Returns the mods folder when the
# step ran (Complete-SquadalaCharacterSelect after the build), else ''.
# $Exe/$Cache/$Failed (the start's): the kit's copy is switched on (Enable-SquadalaMods, its stamp's folder only:
# Get-SquadalaKitModFolders) inside the step, before its one-copy check and before the pack make reads which copy is on
# (build.py profile_mod_off). Without $Exe nothing is switched (the step's own tests).
function Invoke-SquadalaCharacterSelect([string]$Kit, [string]$SqHome, [string]$ProfileDir, [string]$Game, [string]$Exe = '', [string]$Cache = '', [hashtable]$Failed = $null) {
    if (-not (Get-Command Invoke-KitCharacterSelectStep -ErrorAction SilentlyContinue) -or -not (Get-KitCharacterSelectPin $Kit)) { return '' }
    $mods = Join-Path $ProfileDir 'mods'
    $tools = @{ Python = ''; Nup = $Game; RomfsDir = (Join-Path $SqHome 'downloads\charsel-romfs'); Why = '' }
    try {
        $py = if (Get-Command Get-SquadalaPackPython -ErrorAction SilentlyContinue) { Get-SquadalaPackPython $Kit $SqHome } else { '' }
        $tools.Python = if ($py) { $py } else { Join-Path $SqHome 'python\python.exe' }
        New-Item -ItemType Directory -Force -Path $mods | Out-Null
        # (run inside Invoke-KitCharacterSelectStep: $Exe, $ProfileDir, $Cache, $Failed and $SqHome are this function's)
        $enable = if ($Exe) { {
            param([string]$CsFolder)
            $kitCs = @(Get-SquadalaKitModFolders $SqHome $ProfileDir $Kit | Where-Object { $_ -ceq $CsFolder })
            if ($kitCs.Count) { [void](Enable-SquadalaMods $Exe $ProfileDir $Cache $kitCs $Failed) }
        } } else { $null }
        [void](Invoke-KitCharacterSelectStep $Kit '' 15 -ModsDir $mods -Tools $tools -Enable $enable)
    } catch {
        Write-Host "Character Select was not installed: $($_.Exception.Message). The game starts without it." -ForegroundColor Yellow
    } finally {
        foreach ($d in $tools.RomfsDir, "$($tools.RomfsDir).part") { if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force -ErrorAction SilentlyContinue } }
    }
    return $mods
}

# After the build (P4, as the 0.13 start: play.ps1 Restore-KitCharacterSelectStart / Confirm-KitCharacterSelect): built
# (code 0) -> the state kept for an undo goes; not built -> the mods folder goes back to what the game was built with,
# the player's answer stays and the next start tries again; 123 (another start is building) -> nothing touched.
function Complete-SquadalaCharacterSelect([string]$Kit, [string]$ModsDir, [int]$Code) {
    if (-not $ModsDir -or $Code -eq 123) { return }
    try {
        if ($Code -eq 0) { Confirm-KitCharacterSelect $Kit $ModsDir }
        elseif (Undo-KitCharacterSelect $Kit $ModsDir) { Write-Host 'Character Select: the game could not be built with it, so it is taken back out for now (the next start tries again).' -ForegroundColor Yellow }
    } catch { }
}

# Longshot's own `mod remove` for one manual mod: `Longshot.exe mod --profile <p> --output json remove <id>` (Get-KitModId:
# an OOTRR 0.9.1 seed's mod.toml id local/randomizer-<lower>, else local/<folder>; modtool service.rs remove: the entry
# AND its folder go). A folder with no entry (remove answers not_found for its id) leaves nothing stale in the list, so it is deleted here. '' when it is gone, else '<code>: <text>'.
function Remove-SquadalaModFolder([string]$Exe, [string]$ProfileDir, [string]$Cache, [string]$Folder) {
    $dir = Join-Path $ProfileDir "mods\$Folder"
    $r = Invoke-SquadalaModTool $Exe @('mod', '--profile', $ProfileDir, '--output', 'json', 'remove', (Get-KitModId (Join-Path $ProfileDir 'mods') $Folder)) $Cache
    $code = ''; $text = ''
    if ($r.Code -ne 0) {
        foreach ($l in @("$($r.Out)" -split "`n")) {
            $t = $l.Trim()
            if (-not $t.StartsWith('{')) { continue }
            try { $j = $t | ConvertFrom-Json } catch { continue }
            if ($j.error) { $code = "$($j.error.code)"; $text = "$($j.error.text)" }
        }
        if (-not $code) { $code = "exit $($r.Code)" }
        if (-not $text) { $text = (("$($r.Err)" -split "`n" | Where-Object { $_.Trim() } | Select-Object -Last 1) -as [string]).Trim() }
        if ($code -eq 'not_found' -and -not (Get-SquadalaModEntry $ProfileDir $Folder)) {
            Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction SilentlyContinue
            $code = ''
        }
    }
    if ($code) { return "${code}: $text" }
    if (Test-Path -LiteralPath $dir) { return 'its folder is still there' }
    return ''
}

# The randomizer on Longshot 4 (design-v4-kit-mods P3; 0.13 does the same in hookshot-build.ps1's module step):
# OOTRR (hookshot\OOTRR.txt) into <Squadala home>\tools\ootrr, where the module finds it (coop_rando.cpp FindOotrr);
# another release than the one there before: the seeds this PC can make again go with Longshot's `mod remove` (the game
# makes them again); seeds older than the other mods' size tables are built again in their own folders, from the
# profile's game file AFTER the build (Update-SquadalaRandoSeeds below). Runs before the build, while the game is closed.
function Invoke-SquadalaRandoStep([string]$Kit, [string]$SqHome, [string]$Exe, [string]$ProfileDir, [string]$Cache, [string]$Game) {
    $o = Install-KitOotrr $Kit $SqHome
    foreach ($l in $o.Lines) { Write-Host "  $l" -ForegroundColor $(if ($o.Ok -or $o.Why -eq 'offline') { 'Gray' } else { 'Yellow' }) }
    $mods = Join-Path $ProfileDir 'mods'
    if ($o.Ok -and $o.Had -and $o.Had -ne $o.Release) {
        # (run inside Remove-KitRandoSeeds: $Exe, $ProfileDir and $Cache are this function's)
        $remove = { param([string]$Name) Remove-SquadalaModFolder $Exe $ProfileDir $Cache $Name }
        foreach ($l in @(Remove-KitRandoSeeds $SqHome $o.Release $o.Had $mods $remove)) { Write-Host "  $l" }
    }
}

# Seeds older than the other mods' size tables built again in their own folders (entry and switch kept), from the
# profile's game file. Only once every size-table mod of this start is in place: the puppet pack made beside the build
# is switched in after it (Wait-SquadalaPackMake; Get-KitOtherSizeTables skips mods\_coop-puppet.new), and the
# Character Select step before it; compared earlier, a seed is built beside the old pack's table and the game aborts
# while it loads it (review fix-v4-kit-mods-p3 CHANGES 1; 0.13: hookshot-build.ps1, the pack step, then this). The build
# never reads the profile's mods (build.md "Excluded"), so this runs after it, before play, while the game is closed.
function Update-SquadalaRandoSeeds([string]$SqHome, [string]$ProfileDir, [string]$Game) {
    foreach ($l in @(Update-KitRandoSeeds $SqHome (Join-Path $SqHome 'tools\ootrr\ootrr.exe') (Join-Path $ProfileDir 'mods') $Game)) { Write-Host "  $l" }
}

# The whole start (OWNER LOOK 1-7): find, say, install (nothing old removed before the new is whole), build on the
# player's cache, play. Returns the exit code for start.ps1.
# -Repair (Start Squadala.bat -Repair, design 4.4 "Repair"): our program written again from the kit and, after the
# build, the builder's own `verify --profile <ours> --repair` (build.md: every file the build put in the game folder
# checked, a damaged one put back).
# How many games this v4 start opens (design-local-coop-layouts phase 2, Round 4). No -Ask (kit-mode autotest, a restart
# from the game's menu): OOT_COOP_LOCAL_PLAYERS 2-4, else 1, as before. -Ask: local-coop.ps1 Read-KitLocalPlayers, the
# same choice as the 0.13 start (play.ps1): OOT_COOP_LOCAL_PLAYERS answers outright, OOT_COOP_LOCAL_SETUP=1 opens the
# setup window, a key pressed while Squadala started (2-4, L, S) asks, L starts the saved setup. -Restart (the game's
# menu restarted one game, play.ps1 -RestartOf): 1, as the 0.13 start (play.ps1): one game restarts, whatever
# OOT_COOP_LOCAL_PLAYERS the old game had (a local session's games 2-4 restart on their own: CoopLocalStart::LocalSeat).
function Get-SquadalaV4LocalPlayers([string]$Kit, [switch]$Ask, [switch]$Restart) {
    if ($Restart) { return 1 }
    if (-not $Ask) {
        if ("$env:OOT_COOP_LOCAL_PLAYERS" -match '^[2-4]$') { return [int]$env:OOT_COOP_LOCAL_PLAYERS }
        return 1
    }
    . (Join-Path $PSScriptRoot 'local-coop.ps1')
    return [int](Read-KitLocalPlayers $Kit)
}

# $AskLocal: the kit's own start (play.ps1: no OOT_COOP_TEST_KIT, not a restart), Get-SquadalaV4LocalPlayers -Ask.
# $Restart: a restart from the game's menu (play.ps1 -RestartOf): one game, Get-SquadalaV4LocalPlayers -Restart.
# Your own Link's tunic files in the profile's co-op pack before the game reads its mods (kit-paths.ps1 Set-KitSelfTunic
# -Painted; the 0.13 start's Use-KitPuppetPack): green's own files (Tex/Angin_Tile_S_Alb, ...), on which the module
# paints your colour. The game's start merge needs that tile to give a mod's Link models (Character Select's) co-op's
# own tunic names (merge_tables.py merge_self_models, row 265); without it they name the game's shared tunic and your
# own colour never shows on your Link, while the others see it (owner5c symptom 2: the v4 start never ran this step).
# LICHII_COOP_SELF_TUNIC goes to the game as on 0.13. Returns the tunic put in, or ''.
function Set-SquadalaSelfTunic([string]$ProfileDir, [switch]$Quiet) {
    $packDir = Join-Path $ProfileDir 'mods\coop-puppet'
    $self = ''
    if ((Get-Command Set-KitSelfTunic -ErrorAction SilentlyContinue) -and (Test-Path -LiteralPath (Join-Path $packDir 'coop_puppet.json') -PathType Leaf)) {
        $want = if ($env:LICHII_COOP_TUNICS -match '^(0|off)$') { '' } else { $env:LICHII_COOP_COLOR }
        $self = Set-KitSelfTunic $packDir $want -Painted
    }
    if ($self) {
        $env:LICHII_COOP_SELF_TUNIC = $self
        if (-not $Quiet) { Write-Host "  Your Link: the $self tunic files in the co-op pack (your coop-options.ini color is painted on in the game)." }
    } elseif ($env:LICHII_COOP_SELF_TUNIC) { Remove-Item env:LICHII_COOP_SELF_TUNIC }
    # design-custom-models-0145: the model you wear (<profile>\coop-model.txt) goes to the game as LICHII_COOP_SKIN.
    if (Get-Command Set-KitCoopModelEnv -ErrorAction SilentlyContinue) { [void](Set-KitCoopModelEnv $ProfileDir) }
    return $self
}

# --- Where Squadala's home goes (fix-disk-path-follows-longshot-0142; Discord help post 12-11, v0.14.0: Longshot on E:,
# C: almost full, the first start filled C:). The builder hard-links the game's unpacked files from its cache into the
# game folder (<home>\longshot-<tag>\builds\) only when both are on one drive; across drives it copies them (about
# 26 GB). So the home goes on the drive of the build cache (the player's Longshot's), else of their Longshot, else of the
# kit; %LOCALAPPDATA%\Squadala only when that is the same drive (as 0.14.0) or SQUADALA_HOME names a place. A home put
# elsewhere is named in %LOCALAPPDATA%\Squadala-home.txt (longshot-find.ps1 Get-SquadalaHome), so every script finds it.

$script:SquadalaFirstBuildBytes = 26GB   # (the game's unpacked files: into a cold cache, or copied from a cache on another drive)
# (tests: a drive -> free bytes table instead of the real drives, e.g. @{ 'C:' = 1GB; 'E:' = 900GB })
$script:SquadalaTestFree = $null

# 'C:' for C:\x, '' when there is no drive letter (a network path: never compared, never moved to).
function Get-SquadalaDriveOf([string]$Path) {
    if (-not $Path) { return '' }
    try { $r = [System.IO.Path]::GetPathRoot([System.IO.Path]::GetFullPath($Path)) } catch { return '' }
    if ($r -match '^([A-Za-z]:)\\?$') { return $Matches[1].ToUpperInvariant() }
    return ''
}

# Free bytes on the drive of $Path, -1 when unknown.
function Get-SquadalaFreeBytes([string]$Path) {
    $d = if ($Path -match '^([A-Za-z]:)\\?$') { $Matches[1].ToUpperInvariant() } else { Get-SquadalaDriveOf $Path }
    if (-not $d) { return [long]-1 }
    if ($script:SquadalaTestFree) { if ($script:SquadalaTestFree.ContainsKey($d)) { return [long]$script:SquadalaTestFree[$d] } return [long]-1 }
    try { return [long](New-Object System.IO.DriveInfo("$d\")).AvailableFreeSpace } catch { return [long]-1 }
}

# The top folder of $Path's drive (E:\ for E:\Games\x).
function Get-SquadalaDriveTop([string]$Path) {
    try { return [System.IO.Path]::GetPathRoot([System.IO.Path]::GetFullPath($Path)) } catch { return '' }
}

# Has the builder cache $Cache been filled before (a first build there unpacks the game into it).
function Test-SquadalaCacheWarm([string]$Cache) {
    if (-not $Cache) { return $false }
    try { return [bool]((Test-Path -LiteralPath $Cache -PathType Container) -and @(Get-ChildItem -LiteralPath $Cache -Force -ErrorAction Stop | Select-Object -First 1).Count) } catch { return $false }
}

# The builder cache for a home: the player's Longshot's ($Base.Cache); else the one install.json kept when it is on the
# home's drive; else Longshot's per-user default when %LOCALAPPDATA% is on the home's drive (0.14.0's); else
# <home>\longshot-cache, so a home off C: never fills C: with the cache either.
function Get-SquadalaCacheFor($Base, [string]$SqHome, $Was = $null) {
    if ($Base -and $Base.Cache) { return [string]$Base.Cache }
    $d = Get-SquadalaDriveOf $SqHome
    if ($Was -and "$($Was.cache)" -and (Get-SquadalaDriveOf "$($Was.cache)") -eq $d) { return [string]$Was.cache }
    $default = Join-Path (Get-LongshotLocalAppData) 'Longshot\cache\longshot-builder'
    if ((Get-SquadalaDriveOf $default) -eq $d) { return $default }
    return (Join-Path $SqHome 'longshot-cache')
}

# The kit's top folder (the one with Start Squadala.bat): $Kit is its 'Squadala files' (clean layout) or the kit itself.
function Get-SquadalaKitTop([string]$Kit) {
    if ((Split-Path -Leaf $Kit) -ieq 'Squadala files') { return (Split-Path -Parent $Kit) }
    return $Kit
}

# The folder of the player's Longshot: <root> of a launcher's <root>\data\versions\<v>, else the version folder itself.
function Get-SquadalaLongshotRoot([string]$Version) {
    if (-not $Version) { return '' }
    if ($Version -match '^(.*)\\data\\versions\\[^\\]+\\?$') { return $Matches[1] }
    return $Version.TrimEnd('\')
}

# A folder the home may go to: missing, empty, or a Squadala home already (install.json).
function Test-SquadalaHomeFree([string]$Dir) {
    if (-not (Test-Path -LiteralPath $Dir)) { return $true }
    if (-not (Test-Path -LiteralPath $Dir -PathType Container)) { return $false }
    if (Test-Path -LiteralPath (Join-Path $Dir 'install.json')) { return $true }
    return (-not @(Get-ChildItem -LiteralPath $Dir -Force -ErrorAction SilentlyContinue).Count)
}

# Where the home should be, when not where it is: @{ Home; Drive; Why; Adopt } or $null (it stays: SQUADALA_HOME set,
# moved before, the wanted drive is %LOCALAPPDATA%'s, or no place there has room). $Current: Get-SquadalaHome.
# Adopt: the place is a Squadala home already (a move before, whose pointer is gone): it is named again, never copied
# over; such a place is taken only when $Current holds nothing of its own or only the spare copy a move left (MOVED.txt).
function Select-SquadalaHomePlace([string]$Kit, $Base, [string]$Current) {
    if ($env:SQUADALA_HOME) { return $null }
    $default = Get-SquadalaDefaultHome
    if ((Get-SquadalaPathKey $Current) -ne (Get-SquadalaPathKey $default)) { return $null }
    $top = Get-SquadalaKitTop $Kit
    $lsRoot = if ($Base) { Get-SquadalaLongshotRoot ([string]$Base.Version) } else { '' }
    if ($Base -and (Test-SquadalaCacheWarm ([string]$Base.Cache)) -and (Get-SquadalaDriveOf ([string]$Base.Cache))) {
        $anchor = [string]$Base.Cache; $why = "next to your Longshot's build cache"
    } elseif ($lsRoot -and (Get-SquadalaDriveOf $lsRoot)) {
        $anchor = $lsRoot; $why = 'next to your Longshot'
    } else {
        $anchor = $top; $why = 'next to the Squadala folder'
    }
    $want = Get-SquadalaDriveOf $anchor
    if (-not $want -or $want -eq (Get-SquadalaDriveOf $default)) { return $null }
    $free = Get-SquadalaFreeBytes $anchor
    if ($free -ge 0 -and $free -lt $script:SquadalaFreeBytes) { return $null }   # (no room there either: the check after says so)
    $tries = @()
    foreach ($d in @($top, $lsRoot)) {
        if (-not $d -or (Get-SquadalaDriveOf $d) -ne $want) { continue }
        $parent = Split-Path -Parent $d
        if ($parent) { $tries += Join-Path $parent 'Squadala-data' }
    }
    $dt = Get-SquadalaDriveTop $anchor
    if ($dt) { $tries += Join-Path $dt 'Squadala-data' }
    $own = @(Get-ChildItem -LiteralPath $Current -Force -ErrorAction SilentlyContinue | Where-Object { $_.Name -ne 'MOVED.txt' }).Count
    $spare = Test-Path -LiteralPath (Join-Path $Current 'MOVED.txt') -PathType Leaf
    foreach ($t in $tries) {
        if (-not (Test-SquadalaHomeFree $t)) { continue }
        $adopt = Test-Path -LiteralPath (Join-Path $t 'install.json') -PathType Leaf
        if ($adopt -and $own -and -not $spare) { continue }   # (two homes: neither is copied over the other)
        try {
            New-Item -ItemType Directory -Force -Path $t -ErrorAction Stop | Out-Null
            return @{ Home = $t; Drive = $want; Why = $why; Adopt = $adopt }
        } catch { }
    }
    return $null
}

# Names $Dir in %LOCALAPPDATA%\Squadala-home.txt (written beside, then moved over).
function Set-SquadalaHomePointer([string]$Dir) {
    $ptr = Get-SquadalaHomePointer
    [System.IO.File]::WriteAllText("$ptr.new", $Dir.TrimEnd('\') + [Environment]::NewLine, (New-Object System.Text.UTF8Encoding($false)))
    Move-Item -LiteralPath "$ptr.new" -Destination $ptr -Force
}

# Every file and folder under $Dir, folders before their content; a junction is listed, never walked into.
function Get-SquadalaTreeItems([string]$Dir, [string[]]$Skip = @()) {
    foreach ($e in @((New-Object System.IO.DirectoryInfo($Dir)).EnumerateFileSystemInfos())) {
        if ($Skip -contains (Get-SquadalaPathKey $e.FullName)) { continue }
        $e
        if ($e -is [System.IO.DirectoryInfo] -and -not ($e.Attributes -band [System.IO.FileAttributes]::ReparsePoint)) { Get-SquadalaTreeItems $e.FullName $Skip }
    }
}

# Empties $Dir (a copy this start made): files deleted, junctions removed as links only, never followed.
function Clear-SquadalaCopy([string]$Dir) {
    foreach ($e in @(Get-ChildItem -LiteralPath $Dir -Force -ErrorAction SilentlyContinue)) {
        try {
            if ($e.PSIsContainer -and ($e.Attributes -band [System.IO.FileAttributes]::ReparsePoint)) { [System.IO.Directory]::Delete($e.FullName, $false) }
            elseif ($e.PSIsContainer) { Clear-SquadalaCopy $e.FullName; [System.IO.Directory]::Delete($e.FullName, $false) }
            else { $e.Attributes = [System.IO.FileAttributes]::Normal; $e.Delete() }
        } catch { }
    }
}

# $Text with every $From path (case-insensitive) turned into $To, in plain and in JSON-escaped spelling.
function Convert-SquadalaHomePaths([string]$Text, [string]$From, [string]$To) {
    $Text = [regex]::Replace($Text, [regex]::Escape(($From -replace '\\', '\\')), ($To -replace '\\', '\\').Replace('$', '$$'), 'IgnoreCase')
    $Text = [regex]::Replace($Text, [regex]::Escape($From), $To.Replace('$', '$$'), 'IgnoreCase')
    return $Text
}

# Moves a home from $From (%LOCALAPPDATA%\Squadala) to $To (made empty by Select-SquadalaHomePlace). Copied, every file's
# size checked, then $To is named in Squadala-home.txt: all but the game folders (longshot-*\builds\, built again on the
# new drive from the cache there) and game-files\ (links only, made again). Paths of $From in install.json and the
# profiles' profile.json become $To's. Then, on $From, only what the start makes again goes (longshot-*, downloads,
# tools, pack, game-files: the 0.14.1 old-kit cleanup rule); the profiles (saves, settings, mods), install.json and
# anything else stay, with MOVED.txt saying where Squadala is now. Returns the lines to say; throws when the copy failed
# (nothing on $From removed and no pointer written then; $To is emptied again).
function Move-SquadalaHome([string]$From, [string]$To) {
    $From = $From.TrimEnd('\'); $To = $To.TrimEnd('\')
    $skip = @(Get-ChildItem -LiteralPath $From -Directory -Force -Filter 'longshot-*' -ErrorAction SilentlyContinue | ForEach-Object { Get-SquadalaPathKey (Join-Path $_.FullName 'builds') })
    $skip += Get-SquadalaPathKey (Join-Path $From 'game-files')
    $fromKey = Get-SquadalaPathKey $From
    $nl = [Environment]::NewLine
    $utf8 = New-Object System.Text.UTF8Encoding($false)
    $bytes = [long]0
    try {
        foreach ($e in @(Get-SquadalaTreeItems $From $skip)) {
            $rel = $e.FullName.Substring($From.Length).TrimStart('\')
            $dest = Join-Path $To $rel
            if ($e.Attributes -band [System.IO.FileAttributes]::ReparsePoint) {
                if ($e -is [System.IO.DirectoryInfo]) {
                    # (a junction the kit made, as local co-op's: made again, naming the new home when it named the old)
                    $target = "$(@((Get-Item -LiteralPath $e.FullName -Force).Target)[0])"
                    if ($target.StartsWith('\\?\')) { $target = $target.Substring(4) }
                    $tk = Get-SquadalaPathKey $target
                    if ($tk -eq $fromKey -or $tk.StartsWith($fromKey + '\')) { $target = Join-Path $To $target.Substring($From.Length).TrimStart('\') }
                    if (-not (Test-Path -LiteralPath $dest)) { New-Item -ItemType Junction -Path $dest -Value $target -ErrorAction Stop | Out-Null }
                }
                continue
            }
            if ($e -is [System.IO.DirectoryInfo]) { New-Item -ItemType Directory -Force -Path $dest -ErrorAction Stop | Out-Null; continue }
            Copy-Item -LiteralPath $e.FullName -Destination $dest -Force -ErrorAction Stop
            if ((New-Object System.IO.FileInfo($dest)).Length -ne $e.Length) { throw "$dest is not whole after the copy" }
            $bytes += $e.Length
        }
        $jsons = @(Join-Path $To 'install.json') + @(Get-ChildItem -LiteralPath $To -Directory -Force -Filter 'profile*' -ErrorAction SilentlyContinue | ForEach-Object { Join-Path $_.FullName 'profile.json' })
        foreach ($j in $jsons) {
            if (-not (Test-Path -LiteralPath $j -PathType Leaf)) { continue }
            $t = [System.IO.File]::ReadAllText($j)
            $n = Convert-SquadalaHomePaths $t $From $To
            if ($n -ne $t) { [System.IO.File]::WriteAllText($j, $n, $utf8) }
        }
        Set-SquadalaHomePointer $To
    } catch {
        $why = $_.Exception.Message
        Clear-SquadalaCopy $To
        throw "Squadala could not be moved to $($To): $why. Nothing was removed from $From."
    }
    $freed = [long]0
    foreach ($e in @(Get-ChildItem -LiteralPath $From -Force -ErrorAction SilentlyContinue)) {
        if ($e.PSIsContainer -and ($e.Name -like 'longshot-*' -or $e.Name -in @('downloads', 'tools', 'pack', 'game-files'))) { $freed += Remove-SquadalaTree $e.FullName }
    }
    $note = "Squadala now lives in $To (moved there on $([DateTime]::Now.ToString('yyyy-MM-dd')), the drive of your Longshot or of the Squadala folder).$nl" +
        "This folder keeps only your saves, settings and mods from before the move, as a spare copy. Squadala no longer uses it:$nl" +
        "once the game runs from $To, you can delete it.$nl"
    try { [System.IO.File]::WriteAllText((Join-Path $From 'MOVED.txt'), $note, $utf8) } catch { }
    return @(
        ("Squadala moved its folder from {0} to {1} ({2:N1} GB copied; your saves, settings and mods with it)." -f $From, $To, ($bytes / 1GB)),
        ("{0:N1} GB of old game files on {1} were removed; the game is built again on {2} (a few minutes). {3} keeps a spare copy of your saves, settings and mods: delete it once the game runs (MOVED.txt there says so)." -f ($freed / 1GB), (Get-SquadalaDriveOf $From), (Get-SquadalaDriveOf $To), $From)
    )
}

# The free-space check before the build writes the game: 4 GB on the home's drive, plus the game's unpacked files
# (about 26 GB) on the cache's drive when the cache is cold and on the home's when the cache is on another drive (the
# builder copies them). $Built: the game is built already (nothing big is written then). Returns '' when there is room,
# else the words to say.
function Test-SquadalaRoom([string]$SqHome, [string]$Cache, [bool]$Built = $false) {
    $hd = Get-SquadalaDriveOf $SqHome
    $cd = Get-SquadalaDriveOf $Cache
    $need = @{}
    if ($hd) { $need[$hd] = [double]$script:SquadalaFreeBytes }
    if (-not $Built) {
        if ($cd -and -not (Test-SquadalaCacheWarm $Cache)) { $need[$cd] = [double]$need[$cd] + $script:SquadalaFirstBuildBytes }
        if ($hd -and $cd -and $hd -ne $cd) { $need[$hd] = [double]$need[$hd] + $script:SquadalaFirstBuildBytes }
    }
    foreach ($d in @($need.Keys | Sort-Object)) {
        $free = Get-SquadalaFreeBytes $(if ($d -eq $hd) { $SqHome } else { $Cache })
        if ($free -lt 0 -or $free -ge $need[$d]) { continue }
        $what = if ($d -eq $hd -and $d -eq $cd) { "Squadala's folder ($SqHome) and Longshot's build cache ($Cache)" } elseif ($d -eq $hd) { "Squadala's folder ($SqHome)" } else { "Longshot's build cache ($Cache)" }
        $w = "Squadala needs about {0:N0} GB free on {1} for {2}; it has {3:N1} GB. Nothing was written." -f ($need[$d] / 1GB), $d, $what, ($free / 1GB)
        if ($d -eq $hd) { $w += ' Free some space there, or put Squadala on another drive: set SQUADALA_HOME to a folder there (docs/setup.md, "Choose another folder"), then start Squadala again.' }
        else { $w += ' Free some space there, then start Squadala again.' }
        return $w
    }
    return ''
}

# build-devlost-fault-map-0144 (patches-v4 0086, reports/rca-devlost-one-game-0144.md Diagnostic P2): the renderer's
# fault-address map runs only with RX_VK_FAULT_MAP=1, set for the start when one of the newest $SquadalaFaultMapRecords crash
# records of the game folder (Get-KitCrashPendingDir and its 'sent' sibling, any version) says the GPU device was lost: its 'reason:' line is
# 'device lost', or an unclean record says 'log_tail_device_lost: yes'. Only those lines are read (the record is data). A
# value of the player's own is kept. The Linux kit's problem_report.py devlost_recent is the same rule.
# fix-devlost-w5700-over-share-r2-0152 (row 2147: a start without the map after four losses, their records gone): such a record
# also leaves a mark in install.json (devlost_seen, kit-paths.ps1 Set-KitV4DevLostSeen; a sent one too, problem-send.ps1), and
# the map is on while the mark is under 60 days old; the records of every seat's game folder count (Get-SquadalaSeatGameDirs).
$script:SquadalaFaultMapRecords = 5
function Test-SquadalaDevLostRecent([string[]]$GameDirs) {
    $found = @{}
    foreach ($d in @($GameDirs | Where-Object { $_ })) {
        $pend = Get-KitCrashPendingDir $d
        foreach ($dir in @($pend, (Join-Path (Split-Path -Parent $pend) 'sent'))) {
            foreach ($f in @(Get-ChildItem -LiteralPath $dir -Filter '*.txt' -File -ErrorAction SilentlyContinue)) {
                if ($f.Name -match '^(crash|unclean)-\d{8}T\d{6}Z' -and -not $found.ContainsKey($f.Name)) { $found[$f.Name] = $f }
            }
        }
    }
    $newest = @($found.Values | Sort-Object { $_.Name -replace '^(crash|unclean)-', '' } | Select-Object -Last $script:SquadalaFaultMapRecords)
    foreach ($f in $newest) {
        $lines = @()
        try { $lines = @(Get-Content -LiteralPath $f.FullName -TotalCount 200 -ErrorAction Stop) } catch { continue }
        if (Test-KitDevLostRecordText $f.Name $lines) { return $true }
    }
    $false
}
# True when it set RX_VK_FAULT_MAP=1 (this process's environment: the game, and a local session's games, start from it)
function Set-SquadalaFaultMap([string[]]$GameDirs, [string]$SqHome = '') {
    $lost = Test-SquadalaDevLostRecent $GameDirs
    if ($lost -and $SqHome) { try { [void](Set-KitV4DevLostSeen $SqHome) } catch { } }
    if ($null -ne [Environment]::GetEnvironmentVariable('RX_VK_FAULT_MAP')) { return $false }
    if (-not $lost -and -not ($SqHome -and (Test-KitV4DevLostSeen $SqHome))) { return $false }
    $env:RX_VK_FAULT_MAP = '1'
    $true
}

# The game folders whose records count: $First's (player 1's), then every one beside it (<version>\builds\<name>: local co-op's
# games 2-4 have their own). Read off the disk, as the Linux kit does: asking the builder costs seconds a profile, at every start.
function Get-SquadalaSeatGameDirs($Install, $First) {
    $all = @(if ($First -and $First.GameDir) { $First.GameDir })
    if ($Install -and $Install.Version) {
        $all += @(Get-ChildItem -LiteralPath (Join-Path $Install.Version 'builds') -Directory -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName })
    }
    @($all | Select-Object -Unique)
}

function Invoke-SquadalaV4Start([string]$Kit, $Source, [switch]$Repair, [switch]$AskLocal, [switch]$Restart, [switch]$ChooseGame) {
    # (design-pack-parts-0144 phase 0: time lines of this start, puppet-pack.ps1 Write-SquadalaTimeLine)
    $startT0 = [DateTime]::UtcNow
    $timeLine = { param($What, $Since) if (Get-Command Write-SquadalaTimeLine -ErrorAction SilentlyContinue) { Write-SquadalaTimeLine $What $Since } }
    $sq = Get-SquadalaHome
    $was = Read-SquadalaInstallJson $sq
    $remembered = if ($was -and $was.longshot_from) { [string]$was.longshot_from } else { '' }
    $installs = @(Find-LongshotInstalls $remembered)
    # (fix-update-unknown-longshot, report #535: an earlier kit's game on this PC gives the saves and the game's files; with one
    # found the Longshot question is not asked: it is only for a Longshot 4 the finder missed)
    $v3 = @(Find-SquadalaV3Games $Kit)
    if (-not $v3 -and $remembered) { $r = Get-SquadalaV3GameIn $remembered; if ($r) { $v3 = @($r) } }   # (a 0.14.0 install.json that kept an old kit's game as its Longshot)
    $v3Game = if ($v3) { [string]$v3[0].Game } else { '' }
    $v3Files = if ($v3) { [string]$v3[0].Files } else { '' }
    if ($v3) { Write-Host "Found your earlier Squadala kit's game ($v3Game): your saves and its game files are used." }
    $asked = ''
    if (-not $installs -and -not $v3 -and -not ($was -and $was.longshot_none)) {
        $asked = Read-SquadalaLongshotFolder $Source.MadeFor.TrimStart('v')   # (the pin's tag, hookshot/PIN-v4: 4.2.0)
        if ($asked) {
            $r = Get-SquadalaV3GameIn $asked
            if ($r) {
                $v3Game = [string]$r.Game; $v3Files = [string]$r.Files
                Write-Host "That is an earlier Squadala kit's game ($v3Game), not a Longshot 4: your saves and its game files are used."
                $asked = ''
            } else {
                $installs = @(Find-LongshotIn $asked 'asked' (Get-LongshotLocalAppData))
                if (-not $installs) { Write-Host "No Longshot.exe in $asked. Squadala goes on with its own copy." -ForegroundColor Yellow }
            }
        }
    }
    $base = Select-LongshotBase $installs $Source.Bases
    $tag = $Source.MadeFor.TrimStart('v')
    if ($base -and (Test-LongshotKnown $base $Source.Bases)) {
        Write-Host "Found your Longshot $($base.Tag.TrimStart('v')). Squadala will be added next to it. Your Longshot is not changed."
    } elseif ($base) {
        $theirs = if ($base.Tag) { $base.Tag.TrimStart('v') } else { 'of an unknown version' }
        Write-Host "Your Longshot is $theirs. Squadala is made for Longshot $tag, so it uses its own copy. Your Longshot stays as it is."
    } else {
        Write-Host 'No Longshot found: Squadala brings what it needs.'
    }
    # (fix-disk-path-follows-longshot-0142: the home goes on the drive of the build cache / the Longshot / the kit, never
    # forced onto %LOCALAPPDATA%'s drive; an install there is moved once, Move-SquadalaHome)
    $place = Select-SquadalaHomePlace $Kit $base $sq
    if ($place) {
        if ($place.Adopt) {
            try { Set-SquadalaHomePointer $place.Home; Write-Host "Squadala uses its folder $($place.Home) again ($($place.Why)); $sq is left as it is." }
            catch { $place = $null }
        } elseif (@(Get-ChildItem -LiteralPath $sq -Force -ErrorAction SilentlyContinue | Where-Object { $_.Name -ne 'MOVED.txt' }).Count) {
            Write-Host "Moving Squadala's folder to $($place.Home), $($place.Why), so the game is not built on $(Get-SquadalaDriveOf $sq)..."
            try { foreach ($line in @(Move-SquadalaHome $sq $place.Home)) { Write-Host $line } }
            catch { Write-Host $_.Exception.Message -ForegroundColor Yellow; $place = $null }
        } else {
            try { Set-SquadalaHomePointer $place.Home; Write-Host "Squadala puts its game in $($place.Home), $($place.Why) (not on $(Get-SquadalaDriveOf $sq))." }
            catch { $place = $null }
        }
        if ($place) { $sq = $place.Home; $was = Read-SquadalaInstallJson $sq }
    }
    $versionDir = Join-Path $sq "longshot-$tag"
    $cache = Get-SquadalaCacheFor $base $sq $was
    # (room before anything is written: 4 GB beside Squadala, plus the game's unpacked files where the build puts them)
    $room = Test-SquadalaRoom $sq $cache ([bool](Get-ChildItem -LiteralPath (Join-Path $versionDir 'builds') -Force -ErrorAction SilentlyContinue | Select-Object -First 1))
    if ($room) { Write-Host $room -ForegroundColor Yellow; return 1 }
    try { New-Item -ItemType Directory -Force -Path $sq -ErrorAction Stop | Out-Null }
    catch { Write-Host "Squadala's folder $sq cannot be made ($($_.Exception.Message)). Is its drive there? Start Squadala again once it is." -ForegroundColor Yellow; return 1 }
    $drive = [System.IO.Path]::GetPathRoot([System.IO.Path]::GetFullPath($sq))

    $head = if ($base) { 'Making Squadala from your Longshot...' } else { 'Setting up Squadala...' }
    # (the list's install says its own lines: what it downloads and how big)
    if ($Source.Manifest) { Write-Host $head } else { Write-Host $head -NoNewline }
    try {
        $prog = Install-SquadalaV4Program $Source $versionDir $base $(if ($was -and "$($was.version_dir)" -eq $versionDir) { $was } else { $null }) -Force:$Repair
    } catch {
        if (-not $Source.Manifest) { Write-Host '' }
        Write-Host $_.Exception.Message -ForegroundColor Yellow
        return 1
    }
    $sha = $prog.Sha256
    $changed = $script:SquadalaProgramChanged
    if (-not $Source.Manifest) { Write-Host ' done' }
    $stamp = Get-SquadalaKitStamp $Kit
    # ("Updating" only when the kit's program differs from the one install.json says was installed: -Repair writing a
    # damaged program again from the same kit is no update)
    $words = Get-SquadalaUpdateWords $was $stamp ($changed -and [bool]$was -and "$($was.program_sha256)" -ne $sha)
    if ($words) { Write-Host $words }
    if ($Repair) { Write-Host 'Repair: Squadala''s game program was checked against this kit (and written again if it differed); the game folder is checked after the build.' }
    [void](Install-SquadalaModule $Kit $versionDir "$($was.version_dir)")
    $profileDir = Join-Path $sq 'profile'
    $pj = Read-LongshotJson (Join-Path $profileDir 'profile.json')
    $stored = Get-SquadalaProfileGame $profileDir $pj
    $game = Resolve-SquadalaGame $Kit $stored $base $v3Files $sq -Choose:($ChooseGame -and -not $Restart)
    if (-not $game) {
        Write-Host 'Squadala needs your game file (the .nup) to build the game. Start Squadala again and drag it into the window.' -ForegroundColor Yellow
        return 1
    }
    # (an earlier kit's game files on another drive: the builder copies them onto Squadala's drive, about 24 GB)
    $copyBytes = Get-SquadalaDumpCopyBytes $sq $game
    if ($copyBytes -and $stored -ne $game) {   # (once, when the build first takes them; a game built from them before has its copy)
        try {
            $free = (New-Object System.IO.DriveInfo($drive)).AvailableFreeSpace
            if ($free -lt ($script:SquadalaFreeBytes + $copyBytes)) {
                Write-Host ("Squadala copies your earlier kit's game files onto {0} for the build: it needs about {1:N0} GB free there (it has {2:N1} GB). Free some space, or drag your .nup in once it asks, then start Squadala again." -f $drive, (($script:SquadalaFreeBytes + $copyBytes) / 1GB), ($free / 1GB)) -ForegroundColor Yellow
                return 1
            }
        } catch { }
    }
    # (the saves: the earlier kit's game found above, else this kit's own game folder: a kit updated in place)
    if (-not $v3Game) { $v3Game = if (Get-Command Get-KitHookshotGame -ErrorAction SilentlyContinue) { Get-KitHookshotGame $Kit } else { '' } }
    $made = New-SquadalaProfile $profileDir $(if ($base) { $base.Profile } else { '' }) $game $v3Game
    # (a profile made before keeps the game file it named: a new one found or asked this start is stored in it, so the
    # next start reads the file that is there and asks nothing; Resolve-SquadalaGame)
    if (-not $made -and $stored -ne $game) {
        $w = Set-SquadalaProfileGame $profileDir $game
        if ($w) { Write-Host $w -ForegroundColor Yellow }
    }
    if ($made) {
        switch ($script:SquadalaSavesFrom) {
            'v3' { Write-Host 'Your saves from this kit''s 0.13 game were copied once into Squadala. That game folder keeps them too.' }
            'kept' { Write-Host 'Your Squadala saves kept by the last uninstall are used again.' }
            'longshot' { Write-Host "Your Longshot saves were copied once (from $($base.Profile)). Squadala keeps its own from now on." }
        }
        if ($base -and $base.Profile) { Write-Host "Your Longshot settings were copied once (from $($base.Profile))." }
    }
    $from = if ($base) { $base.Version } elseif ($asked) { $asked } else { '' }
    $record = @{
        v = 1; kit = $Kit; version_dir = $versionDir; program_sha256 = $sha; made_for = $Source.MadeFor
        base = $(if ($prog.Via -eq 'kit') { 'kit' } else { 'release' }); program_via = $prog.Via; windowed = ($prog.Via -ne 'kit')
        longshot_from = $from; longshot_none = (-not $base); longshot_tag = $(if ($base) { $base.Tag } else { '' })
        longshot_sha256 = $(if ($base) { $base.Sha256 } else { '' }); cache = $cache
        profile_from = $(if ($base) { $base.Profile } else { '' }); game = $game
        kit_version = $stamp.Version; module_sha256 = $stamp.Module
        # (the failed shader key the kit already tried once more: kept across starts, Get-SquadalaShaderRetry)
        shader_retry = $(if ($was -and $was.shader_retry) { [string]$was.shader_retry } else { '' })
    }
    # (design-v4-dlss P2: the upscalers whose license was asked, kept across starts; the answer is in the profile)
    $upsAsked = if (Get-Command Get-SquadalaUpscalersAsked -ErrorAction SilentlyContinue) { Get-SquadalaUpscalersAsked $was } else { @{} }
    $record.upscalers_asked = $upsAsked
    # (the fast check's sizes and times only once the game is built with this program: a build cut off checks again)
    Write-SquadalaInstallJson $sq $record
    Set-SquadalaShortcut $Kit

    $exe = Join-Path $versionDir 'Longshot.exe'
    $v4 = Get-KitV4Install $sq
    $built = $false
    $l = $null
    if ($v4) { $l = Get-KitV4Layout $v4 $profileDir -Fresh; $built = [bool]($l -and $l.Present) }
    Write-Host (Get-SquadalaBuildWords $versionDir $cache $built)
    # (a shader preparation that stopped last time: tried once more in this build, Get-SquadalaShaderRetry)
    $retry = Get-SquadalaShaderRetry $(if ($l) { $l.GameDir } else { '' }) $record.shader_retry -Restart:$Restart
    foreach ($line in $retry.Lines) { Write-Host $line -ForegroundColor Yellow }
    if ($retry.Action -eq 'retry') { $record.shader_retry = $retry.Key; Write-SquadalaInstallJson $sq $record }
    $env:OOT_COOP_KIT = $Kit
    # (after a lost GPU device, the renderer's fault-address map for this start: Test-SquadalaDevLostRecent)
    try { [void](Set-SquadalaFaultMap @(Get-SquadalaSeatGameDirs $v4 $l) $sq) } catch { }   # (never stops the start)
    # (Original game: profile.json in step before the builder reads it for the build and its stamp; kit-paths.ps1)
    $orig = Sync-KitV4OriginalGame $profileDir (Join-Path $versionDir 'squadala')
    if ($orig) { Write-Host $orig }
    $modsFailed = @{}
    $csMods = Invoke-SquadalaCharacterSelect $Kit $sq $profileDir $game $exe $cache $modsFailed   # (P4: before the pack and the build, his ExeFS in this build)
    [void](Invoke-SquadalaRandoStep $Kit $sq $exe $profileDir $cache $game)
    # The puppet pack beside the build (design-longshot4-install I6; puppet-pack.ps1): made from the same game file into
    # the profile's mods\_coop-puppet.new while the builder compiles; the game is started only once it is in place.
    $pack = $null
    if (Get-Command Start-SquadalaPackMake -ErrorAction SilentlyContinue) {
        # (fix-kit-download-part-race-0151: a make that could not start (a file another window moved or deleted under this
        # one, row 1942) is tried once more before this start goes on without a new pack)
        foreach ($try in 1, 2) {
            try { $pack = Start-SquadalaPackMake $Kit $sq $profileDir $game -Repair:$Repair; break }
            catch {
                if ($try -eq 1) { Write-Host "  The puppet pack could not be started ($($_.Exception.Message)): trying once more ..." -ForegroundColor Yellow; Start-Sleep -Seconds 2; continue }
                Write-Host "  The puppet pack could not be started: $($_.Exception.Message)" -ForegroundColor Yellow; $script:SquadalaPackWhy = "the make could not be started: $($_.Exception.Message)"
            }
        }
    }
    # (the kit's own mods on in Longshot's list before the build reads it, design-v4-kit-mods P1: a pack put back or
    # switched in by the make's start above is in place now; one being made goes in after the build, below)
    $kitMods = Get-SquadalaKitModFolders $sq $profileDir $Kit
    # (your own tunic files in the pack in place now, before the build and the game read its files)
    [void](Set-SquadalaSelfTunic $profileDir)
    [void](Enable-SquadalaMods $exe $profileDir $cache $kitMods $modsFailed)
    # (build-legacy-glitches-0144: the mods the kit carries whole put in, never switched on; their code accepted below)
    $bundledMods = @(Install-SquadalaBundledMods $Kit $profileDir)
    # (fix-native-tabs-cs: the code patches of the kit's own mods accepted before the build reads the trust)
    [void](Approve-SquadalaKitModCode $exe $profileDir $cache (@($kitMods) + $bundledMods) $Kit)
    # (design-v4-dlss P2: an upscaler the player's own Longshot builds with is asked once; a yes goes on THIS build as
    # the builder's own --upscaler <whole list> --accept-licenses <vendor>, which writes it into the profile)
    # (not on -Restart, the game's menu restart: its console may take no answer while the game is closed, so a question
    # there would stop the restart; nothing is recorded, the next plain start asks, as Get-SquadalaV4LocalPlayers -Restart)
    $upArgs = @()
    if (-not $Restart -and (Get-Command Get-SquadalaStartUpscalerArgs -ErrorAction SilentlyContinue)) {
        $upArgs = @(Get-SquadalaStartUpscalerArgs $Kit $base $profileDir $upsAsked)
        $record.upscalers_asked = $upsAsked
        Write-SquadalaInstallJson $sq $record
    }
    $began = [DateTime]::UtcNow
    if (Get-Command Get-SquadalaBuildBegan -ErrorAction SilentlyContinue) { $began = Get-SquadalaBuildBegan }
    $t0 = [DateTime]::UtcNow
    $code = Invoke-SquadalaBuilder $exe (@('build', '--profile', $profileDir, '--game', $game, '--output', 'user') + $upArgs) $cache 'Building' $pack
    & $timeLine 'build 1' $t0
    if ($pack -and -not $pack.Done) {
        if ($code -eq 0) { Write-Host '  The game is built; the puppet pack is still being made (the game starts when it is done).' }
        $t0 = [DateTime]::UtcNow
        [void](Wait-SquadalaPackMake $pack)
        & $timeLine 'pack wait after build 1' $t0
    }
    # (a pack the make switched in has none of your own tunic files yet: a make that ended DURING the build was switched
    # in by Invoke-SquadalaBuilder's Update-SquadalaPackMake (Complete-SquadalaPackMake, Done already), one that ended
    # after it by the wait above; so whenever a make ran, not only when it was still running after the build)
    if ($pack) { [void](Set-SquadalaSelfTunic $profileDir -Quiet) }
    # (fix-v4-pack-missing-0141: no whole pack now -> why, for the game's log; this start's games inherit it)
    if (Get-Command Set-SquadalaPackWhyEnv -ErrorAction SilentlyContinue) { Set-SquadalaPackWhyEnv $profileDir }
    # (the build records the list: a pack switched in after it began is entered off ("copied") by Longshot, so the
    # same rule runs again; when it switched a mod on, the game is built again with it, at most two builds a start)
    $t0 = [DateTime]::UtcNow
    $more = $code -eq 0 -and (Enable-SquadalaMods $exe $profileDir $cache $kitMods $modsFailed) -gt 0
    & $timeLine $(if ($more) { 'mods list (a mod switched on: build 2)' } else { 'mods list (unchanged: no build 2)' }) $t0
    if ($more) {
        Write-Host '  Putting the co-op pack into the game: Longshot builds once more (seconds to a few minutes; its window shows the progress).'
        [void](Approve-SquadalaKitModCode $exe $profileDir $cache (@($kitMods) + $bundledMods) $Kit)   # (a mod switched in after the first build: its code too)
        $t0 = [DateTime]::UtcNow
        $code = Invoke-SquadalaBuilder $exe @('build', '--profile', $profileDir, '--game', $game, '--output', 'user') $cache 'Building with the co-op pack'
        & $timeLine 'build 2' $t0
    }
    Complete-SquadalaCharacterSelect $Kit $csMods $code
    $shaders = Get-SquadalaShaderLines $cache
    if ($shaders) { Write-Host "  (the builder on the shaders: $($shaders -replace "`n", ' | '))" }
    $retryEnd = Get-SquadalaShaderRetryResult $(if ($l) { $l.GameDir } else { '' }) $retry.Action $code
    if ($retryEnd) { Write-Host $retryEnd }
    # (design-v4-dlss P2: what the build.log says of the upscalers; dropped or license not accepted -> asked again)
    # (not on 123: another start holds the profile, the build.log is that one's or an older one)
    if ($code -ne 123 -and (Get-Command Get-SquadalaUpscalerEvents -ErrorAction SilentlyContinue)) {
        $upEv = @(Get-SquadalaUpscalerEvents $cache @() $exe $began)   # (this start's build.log only)
        foreach ($e in $upEv) {
            Write-Host $e.Line -ForegroundColor Yellow
            if ($e.Code -notin @('download_failed', 'upscaler_left_out')) { $upsAsked.Remove($e.Name) }
        }
        $record.upscalers_asked = $upsAsked
        if ($upEv) { Write-SquadalaInstallJson $sq $record }
        $mine = @(Get-SquadalaUpscalers $profileDir)
        $builtIn = @($mine | Where-Object { $n = $_; (Test-SquadalaLicenseHeld $profileDir $n) -and -not ($upEv | Where-Object { $_.Name -eq $n }) })
        Write-Host ("  (upscalers: built in {0} | chosen {1})" -f $(if ($builtIn) { $builtIn -join ', ' } else { 'none' }), $(if ($mine) { $mine -join ', ' } else { 'none' }))
    }
    if ($code -eq 123) { Write-Host 'Squadala is already running (or building in another window).' -ForegroundColor Yellow; return 1 }
    if ($code -ne 0) {
        Write-Host "The game build did not finish (code $code). Longshot's window said why; its log is build.log in $cache\work." -ForegroundColor Yellow
        if (Test-Path -LiteralPath "$exe.previous") { Write-Host 'Squadala''s program from before this update is kept beside it until the new game is built.' }
        return 1
    }
    # (the pack and every other size-table mod in place now, the game not started: Update-SquadalaRandoSeeds above)
    Update-SquadalaRandoSeeds $sq $profileDir $game
    if (Complete-SquadalaProgram $versionDir) { Write-Host 'The new game is built: the program from before this update was removed.' }
    # (fix-update-disk-size-0141: the 0.13 build in the kit and older Squadala versions, only now that this game is built)
    $freedWords = Get-SquadalaFreedWords (Remove-SquadalaV3Build $Kit $game) (Remove-SquadalaOldVersions $sq $versionDir $Kit $game)
    if ($freedWords) { Write-Host $freedWords }
    $r = Get-SquadalaProgramRecord $prog.From $exe
    foreach ($k in $r.Keys) { $record[$k] = $r[$k] }
    Write-SquadalaInstallJson $sq $record
    if ($Repair) {
        $vc = Invoke-SquadalaBuilder $exe @('verify', '--profile', $profileDir, '--repair', '--output', 'user') $cache 'Checking the game folder'
        if ($vc -ne 0) { Write-Host "The game folder check did not finish (code $vc). Start Squadala.bat -Repair tries again." -ForegroundColor Yellow; return 1 }
        Write-Host 'Repair: the game folder was checked (a damaged file was put back).'
    }
    # (the places after the build: asked again, kit-paths.ps1 Get-KitV4Layout -Fresh; every game's stderr in its profile's run log)
    $v4 = Get-KitV4Install $sq
    $players = Get-SquadalaV4LocalPlayers $Kit -Ask:$AskLocal -Restart:$Restart
    if (-not $Restart) {   # (too little free memory for the games about to start: one line)
        try { . (Join-Path $PSScriptRoot 'start-checks.ps1'); Show-KitMemoryProblem ([math]::Max(1, $players)) } catch { }
    }
    & $timeLine 'start to game launch (the start merge runs in the game after this)' $startT0
    if ($players -ge 2) {
        . (Join-Path $PSScriptRoot 'local-coop.ps1')
        $games = @(Start-KitLocalCoopV4 $Kit $v4 $players)
        return $(if ($games.Count) { 0 } else { 1 })
    }
    Write-Host 'Starting Squadala. Host and Join are in the game''s menu.'
    [void](Start-KitV4Play (Get-KitV4Layout $v4 $profileDir -Fresh))
    return 0
}

