# Squadala on the player's Longshot 4 (design-longshot4-install, phase I1, Windows; reports/design-longshot4-install.md).
# Dot-source it (with longshot-find.ps1, coop-ini.ps1, kit-paths.ps1) and call Invoke-SquadalaV4Start, or the steps one by one (tests).
#
# The ONE mechanism (design section 2): Squadala is a version folder of its own, <Squadala home>\longshot-<tag>\ with
# OUR Longshot.exe (v4.1.0 + hookshot/patches-v4), its own profile (<home>\profile, seeded once from the player's), and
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
#   { Exe; MadeFor ('v4.1.0', PIN-v4 tag); Bases (released SHA-256s of the Longshot it is made from, PIN-v4) }
# The release's list of Squadala's program (longshot-delta.ps1: Read-SquadalaBuilders, Install-SquadalaBuilder).
$script:SquadalaDeltaScript = Join-Path $PSScriptRoot 'longshot-delta.ps1'
if (Test-Path -LiteralPath $script:SquadalaDeltaScript) { . $script:SquadalaDeltaScript }

# Where Squadala's program comes from: $null when this kit has none (the 0.13 start then).
#   { Exe (the kit-carried longshot4\Longshot.exe, or $null); MadeFor ('v4.1.0'); Bases (released SHA-256s of the Longshot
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
    if ($p.deltas) { $bases = @($p.deltas.PSObject.Properties | ForEach-Object { $_.Name.ToLowerInvariant() }) }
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
    if ($had -and -not (Test-Path -LiteralPath $prev)) {
        # (the last program a game was built with is kept beside until the new game is built. A .previous that is
        # already there is that program, from an update whose build never finished: it is kept, and the program over
        # which the new one is written now was never built with)
        Move-Item -LiteralPath $to -Destination $prev -Force
    }
    $script:SquadalaProgramChanged = $true
    Move-Item -LiteralPath $new -Destination $to -Force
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

# After a good build: the program before an update (Longshot.exe.previous) is not needed any more. True when one went.
function Complete-SquadalaProgram([string]$VersionDir) {
    $prev = Join-Path $VersionDir 'Longshot.exe.previous'
    if (-not (Test-Path -LiteralPath $prev)) { return $false }
    try { Remove-Item -LiteralPath $prev -Force -ErrorAction Stop; return $true } catch { return $false }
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

# The co-op module's one home, <version>\squadala\ (patch-v4 0027: two folders above the game program, whichever
# builds\<name>\ the builder plays): hookshot_coop.dll and the runtime DLLs the kit carries beside it, the window icon,
# coop.ini (made from the template when there is none) and coop-options.ini (the kit's, when there is none),
# coop-kit.txt (this kit's folder: the module's FindKit). Returns the folder.
function Install-SquadalaModule([string]$Kit, [string]$VersionDir) {
    $home_ = Join-Path $VersionDir 'squadala'
    New-Item -ItemType Directory -Force -Path $home_ | Out-Null
    $hs = Join-Path $Kit 'hookshot'
    $module = Join-Path $hs 'hookshot_coop.dll'
    if (-not (Test-Path -LiteralPath $module)) { throw "No hookshot\hookshot_coop.dll in this kit ($Kit): co-op cannot be put in." }
    Get-ChildItem -LiteralPath $hs -Filter '*.dll' -File | Copy-Item -Destination $home_ -Force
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

# Where install.json, the finder and the question put the player's Longshot. $Remembered: install.json's folder.
# Asks once when none is found ("Where is your Longshot? (Enter = I don't have it)"); the answer is kept by the caller.
function Read-SquadalaLongshotFolder {
    if (Get-Command Clear-KitKeysAhead -ErrorAction SilentlyContinue) { [void](Clear-KitKeysAhead) }
    $line = Read-Host 'Where is your Longshot? Paste its folder (the one with Longshot.exe, or your Longshot launcher''s folder). (Enter = I don''t have it)'
    return ($line.Trim().Trim('"'))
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
# profile's, Get-SquadalaProfileGame), else the found Longshot profile's ($Base.Game), else the 0.13 kit's remembered
# file or the question (Get-SquadalaGameFile). A stored file that is gone (moved, renamed, its drive not there, a
# reinstall after an uninstall that kept the profile) is said and the next source is asked, so a dead path is never
# taken again; the caller stores the answer in the profile (Set-SquadalaProfileGame). '' when none is there.
function Resolve-SquadalaGame([string]$Kit, [string]$Stored, $Base) {
    if ($Stored) {
        if (Test-Path -LiteralPath $Stored) { return $Stored }
        Write-Host "Your game file is not at $Stored any more (moved, renamed, or its drive is not there)." -ForegroundColor Yellow
    }
    if ($Base -and $Base.Game -and (Test-Path -LiteralPath $Base.Game)) { return [string]$Base.Game }
    $g = Get-SquadalaGameFile $Kit
    if ($g -and (Test-Path -LiteralPath $g)) { return [System.IO.Path]::GetFullPath($g) }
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

# The game file when there is no Longshot profile to take it from: the 0.13 kit's remembered file
# (hookshot\game-files.txt), else asked once.
function Get-SquadalaGameFile([string]$Kit) {
    $note = Join-Path $Kit 'hookshot\game-files.txt'
    if (Test-Path -LiteralPath $note) {
        foreach ($l in Get-Content -LiteralPath $note) {
            $f = $l.Trim().Trim('"')
            if ($f -and $f -like '*.nup' -and (Test-Path -LiteralPath $f -PathType Leaf)) { return $f }
        }
    }
    if (Get-Command Clear-KitKeysAhead -ErrorAction SilentlyContinue) { [void](Clear-KitKeysAhead) }
    $line = Read-Host 'Drag your game file (the .nup) into this window, then press Enter'
    return ($line.Trim().Trim('"'))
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
function Approve-SquadalaKitModCode([string]$Exe, [string]$ProfileDir, [string]$Cache, [string[]]$Folders) {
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
function Invoke-SquadalaV4Start([string]$Kit, $Source, [switch]$Repair, [switch]$AskLocal, [switch]$Restart) {
    $sq = Get-SquadalaHome
    $was = Read-SquadalaInstallJson $sq
    $remembered = if ($was -and $was.longshot_from) { [string]$was.longshot_from } else { '' }
    $installs = @(Find-LongshotInstalls $remembered)
    $asked = ''
    if (-not $installs -and -not ($was -and $was.longshot_none)) {
        $asked = Read-SquadalaLongshotFolder
        if ($asked) {
            $installs = @(Find-LongshotIn $asked 'asked' (Get-LongshotLocalAppData))
            if (-not $installs) { Write-Host "No Longshot.exe in $asked. Squadala goes on with its own copy." -ForegroundColor Yellow }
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
    # (4 GB free before anything is written)
    New-Item -ItemType Directory -Force -Path $sq | Out-Null
    $drive = [System.IO.Path]::GetPathRoot([System.IO.Path]::GetFullPath($sq))
    try {
        $free = (New-Object System.IO.DriveInfo($drive)).AvailableFreeSpace
        if ($free -lt $script:SquadalaFreeBytes) {
            Write-Host ("Squadala needs about 4 GB free on {0} (it has {1:N1} GB). Free some space, then start Squadala again." -f $drive, ($free / 1GB)) -ForegroundColor Yellow
            return 1
        }
    } catch { }

    $versionDir = Join-Path $sq "longshot-$tag"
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
    [void](Install-SquadalaModule $Kit $versionDir)
    $profileDir = Join-Path $sq 'profile'
    $pj = Read-LongshotJson (Join-Path $profileDir 'profile.json')
    $stored = Get-SquadalaProfileGame $profileDir $pj
    $game = Resolve-SquadalaGame $Kit $stored $base
    if (-not $game) {
        Write-Host 'Squadala needs your game file (the .nup) to build the game. Start Squadala again and drag it into the window.' -ForegroundColor Yellow
        return 1
    }
    $v3Game = if (Get-Command Get-KitHookshotGame -ErrorAction SilentlyContinue) { Get-KitHookshotGame $Kit } else { '' }
    $made = New-SquadalaProfile $profileDir $(if ($base) { $base.Profile } else { '' }) $game $v3Game
    # (a profile made before keeps the game file it named: a new one found or asked this start is stored in it, so the
    # next start reads the file that is there and asks nothing; Resolve-SquadalaGame)
    if (-not $made -and $stored -ne $game) {
        $w = Set-SquadalaProfileGame $profileDir $game
        if ($w) { Write-Host $w -ForegroundColor Yellow }
    }
    if ($made) {
        switch ($script:SquadalaSavesFrom) {
            'v3' { Write-Host 'Your saves from this kit''s 0.13 game were copied once into Squadala. That game folder is left as it is.' }
            'kept' { Write-Host 'Your Squadala saves kept by the last uninstall are used again.' }
            'longshot' { Write-Host "Your Longshot saves were copied once (from $($base.Profile)). Squadala keeps its own from now on." }
        }
        if ($base -and $base.Profile) { Write-Host "Your Longshot settings were copied once (from $($base.Profile))." }
    }
    $cache = if ($base) { $base.Cache } else { Join-Path (Get-LongshotLocalAppData) 'Longshot\cache\longshot-builder' }
    $from = if ($base) { $base.Version } elseif ($asked) { $asked } else { '' }
    $record = @{
        v = 1; kit = $Kit; version_dir = $versionDir; program_sha256 = $sha; made_for = $Source.MadeFor
        base = $(if ($prog.Via -eq 'kit') { 'kit' } else { 'release' }); program_via = $prog.Via; windowed = ($prog.Via -ne 'kit')
        longshot_from = $from; longshot_none = (-not $base); longshot_tag = $(if ($base) { $base.Tag } else { '' })
        longshot_sha256 = $(if ($base) { $base.Sha256 } else { '' }); cache = $cache
        profile_from = $(if ($base) { $base.Profile } else { '' }); game = $game
        kit_version = $stamp.Version; module_sha256 = $stamp.Module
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
    if ($v4) { $l = Get-KitV4Layout $v4 $profileDir -Fresh; $built = [bool]($l -and $l.Present) }
    Write-Host (Get-SquadalaBuildWords $versionDir $cache $built)
    $env:OOT_COOP_KIT = $Kit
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
        try { $pack = Start-SquadalaPackMake $Kit $sq $profileDir $game }
        catch { Write-Host "  The puppet pack could not be started: $($_.Exception.Message)" -ForegroundColor Yellow }
    }
    # (the kit's own mods on in Longshot's list before the build reads it, design-v4-kit-mods P1: a pack put back or
    # switched in by the make's start above is in place now; one being made goes in after the build, below)
    $kitMods = Get-SquadalaKitModFolders $sq $profileDir $Kit
    [void](Enable-SquadalaMods $exe $profileDir $cache $kitMods $modsFailed)
    # (fix-native-tabs-cs: the code patches of the kit's own mods accepted before the build reads the trust)
    [void](Approve-SquadalaKitModCode $exe $profileDir $cache $kitMods)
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
    $code = Invoke-SquadalaBuilder $exe (@('build', '--profile', $profileDir, '--game', $game, '--output', 'user') + $upArgs) $cache 'Building' $pack
    if ($pack -and -not $pack.Done) {
        if ($code -eq 0) { Write-Host '  The game is built; the puppet pack is still being made (the game starts when it is done).' }
        [void](Wait-SquadalaPackMake $pack)
    }
    # (the build records the list: a pack switched in after it began is entered off ("copied") by Longshot, so the
    # same rule runs again; when it switched a mod on, the game is built again with it, at most two builds a start)
    if ($code -eq 0 -and (Enable-SquadalaMods $exe $profileDir $cache $kitMods $modsFailed) -gt 0) {
        Write-Host '  Putting the co-op pack into the game: Longshot builds once more (seconds to a few minutes; its window shows the progress).'
        [void](Approve-SquadalaKitModCode $exe $profileDir $cache $kitMods)   # (a mod switched in after the first build: its code too)
        $code = Invoke-SquadalaBuilder $exe @('build', '--profile', $profileDir, '--game', $game, '--output', 'user') $cache 'Building with the co-op pack'
    }
    Complete-SquadalaCharacterSelect $Kit $csMods $code
    $shaders = Get-SquadalaShaderLines $cache
    if ($shaders) { Write-Host "  (the builder on the shaders: $($shaders -replace "`n", ' | '))" }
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
    if ($players -ge 2) {
        . (Join-Path $PSScriptRoot 'local-coop.ps1')
        $games = @(Start-KitLocalCoopV4 $Kit $v4 $players)
        return $(if ($games.Count) { 0 } else { 1 })
    }
    Write-Host 'Starting Squadala. Host and Join are in the game''s menu.'
    [void](Start-KitV4Play (Get-KitV4Layout $v4 $profileDir -Fresh))
    return 0
}

