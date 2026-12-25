# tools/dev/kit.ps1: the Windows and Linux kits of a candidate from what is already built: no second build
# (design-dev-speed 3.4 item 2, row dev-speed-11).
#
#   Windows: the hookshot_coop.dll and coop_server.exe build-dev holds, ONLY when build-dev was built from the candidate's
#            code tree (tools/dev/code_tree.py: docs-only commits on top have the same hash) and ninja has nothing to do
#            for them (ninja -n: no compile, no link). Else it refuses and says how to get them (dev-build.ps1).
#            The kit: tools/release/make_kit_hookshot.ps1 of the candidate (wt-dev itself when it is at the candidate,
#            else a temporary worktree at it), fed the staged binaries.
#   Linux:   the artifact hookshot-linux-<code tree> of a Build with the same code tree (build.yml linux-longshot; gh run
#            download), never a second build; tools/release/make_kit_linux.sh of the candidate (git archive) in WSL.
#            No artifact: exit 3 (push the candidate to a branch whose Build runs linux-longshot, or -NoLinux).
#   (row bs-9) -LinuxFrom auto (default): the module kept for this code tree in kit-cache, else the artifact, else built in
#            WSL from the same sources (tools/release/make_kit_linux_module.sh in the distro -KitDistro, Ubuntu 22.04 like
#            CI's runner: g++-12, glibc 2.35, CI's flags and checks; the distro is made once, ~235 MB + apt). -LinuxFrom
#            artifact: as before this row (the artifact only, exit 3 without it); -LinuxFrom wsl: never the artifact.
#   Cache:   <OOT REMAKE>\kit-cache (env SQUADALA_KIT_CACHE): downloads\ (the Windows kit's zstd zip by SHA-256),
#            linux-zstd\ (the Linux kit's static zstd), linux-module\<code tree>\ (the Linux module and server, unstamped).
#            -NoCache: none of it is read or written (the undo switch: every part is made or fetched again, as before).
#   Times:   each step's seconds in the line "TIMES ..." and kit.json "steps"; make_kit_hookshot.ps1's own in "windows_kit_steps".
#   -Tag v0.14.1: the version text in the four binaries is re-stamped to the tag (tools/dev/version_slot.py, the slot of
#            coop/version.hpp), so the module tells other players its release with no compile.
#   Out:     <OOT REMAKE>\coop-kit\rc-<release digits>-kit-<sha8>\ (disk-gc's rc-* kits class): the zips, their .sha256,
#            Update.bat, bin\ (the staged binaries), kit.json (candidate, code tree, tag, versions, file hashes), kit.log.
#   Never publishes, tags, pushes or touches the owner's game.
#
#   tools\dev\kit.ps1 -Candidate <sha> -WhatIf                     # the plan only (seconds)
#   tools\dev\kit.ps1 -Candidate <sha> -Tag v0.14.1                # both kits, stamped v0.14.1
#   tools\dev\kit.ps1 -Candidate <sha> -NoLinux -CompareWith ..\coop-kit\rc-0141-1   # Windows only; file list vs an older kit
# Other worktree/build: -Worktree ..\wt-x -BuildDir ..\build-x. -Builders <squadala-builders.json> (default with -Tag:
# coord offline\builders-<Tag>\squadala-builders.json when it exists, else the local store's set of the candidate's patch
# train, tools\dev\store.py, row bs-8; OOT_STORE=off skips the store). -LinuxRun <run id>: that run's artifact.
# -SteamSdk <folder> (default: env SQUADALA_STEAM_SDK): the maintainer's copy of the Steamworks SDK's redistributable_bin,
# outside the repo (tools/release/steam_sdk.ps1): both kits take Steam's library from it; a -Tag kit (rc) stops without it.
# The plan says for players "co-op files only" or "this release changes the game program: ..." (row bs-17).
# Prints one line at the end: KIT <sha8> tree=<hash12> release=<name> windows=<zip> linux=<zip|-> total=<s>s out=<dir>
# Exit: 0 ok (or the plan), 1 usage, 2 build-dev does not hold the candidate's outputs, 3 no Linux artifact, 4 a kit
# script failed, 5 a build runs in build-dev.
param(
    [Parameter(Mandatory = $true)][ValidatePattern('^[A-Za-z0-9._/~^-]+$')][string]$Candidate,
    [ValidatePattern('^(v\d+\.\d+\.\d+([.-][A-Za-z0-9.]+)?)?$')][string]$Tag = '',
    [switch]$WhatIf,
    [switch]$NoLinux,
    [string]$LinuxRun = '',
    [ValidateSet('auto', 'artifact', 'wsl')][string]$LinuxFrom = 'auto',
    [switch]$NoCache,
    [ValidatePattern('^[A-Za-z0-9._-]+$')][string]$KitDistro = 'squadala-kit',
    [string]$Builders = '',
    [string]$CompareWith = '',
    [string]$Worktree = '',
    [string]$BuildDir = '',
    [string]$OutRoot = '',
    [string]$GhRepo = 'daurosk/oot-remake-multiplayer',
    [string]$Gh = '',
    [string]$Ninja = '',
    [string]$Python = '',
    [string]$Distro = '',
    [string]$SteamSdk = ''
)
$ErrorActionPreference = 'Continue'   # native tools write to stderr; every step checks its exit code
. (Join-Path $PSScriptRoot '..\release\kit_pack.ps1')   # Write-KitShellText
. (Join-Path $PSScriptRoot '..\release\program_change.ps1')   # Get-ProgramChangeLine
. (Join-Path $PSScriptRoot '..\release\steam_sdk.ps1')   # Get-SteamSdkDir, Find-SteamSdkFile, Get-SteamFileSha
$sw = [Diagnostics.Stopwatch]::StartNew()
$repoTop = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$Root = Split-Path -Parent $repoTop
$coord = Join-Path $Root 'coord-multiplayer'
$cacheRoot = if ($env:SQUADALA_KIT_CACHE) { [IO.Path]::GetFullPath($env:SQUADALA_KIT_CACHE) } else { Join-Path $Root 'kit-cache' }
$modSh = Join-Path $PSScriptRoot '..\release\make_kit_linux_module.sh'
# the WSL distro's root file system: Ubuntu 22.04 (CI's linux-longshot runs on ubuntu-22.04), pinned by date and SHA-256
$jammyUrl = 'https://cloud-images.ubuntu.com/wsl/releases/22.04/20240304/ubuntu-jammy-wsl-amd64-wsl.rootfs.tar.gz'
$jammySha = 'de9f6149da07b90350a3ccd94b4858b82fef71f0ec2982acb93de583c4c87585'
if (-not $Worktree) { $Worktree = Join-Path $Root 'wt-dev' }
$Worktree = [IO.Path]::GetFullPath($Worktree)
$wtName = Split-Path -Leaf $Worktree
if (-not $BuildDir) { $BuildDir = Join-Path $Root ('build-' + ($wtName -replace '^wt-', '')) }
$BuildDir = [IO.Path]::GetFullPath($BuildDir)
if (-not $Python) { $Python = Join-Path $Root 'tools-venv\Scripts\python.exe'; if (-not (Test-Path $Python)) { $Python = 'python' } }
$steamSdkDir = Get-SteamSdkDir $SteamSdk
if ($steamSdkDir) { $steamSdkDir = [IO.Path]::GetFullPath($steamSdkDir) }
if (-not $Gh) { $Gh = Join-Path $env:ProgramFiles 'GitHub CLI\gh.exe'; if (-not (Test-Path $Gh)) { $Gh = 'gh' } }
$ctPy = Join-Path $PSScriptRoot 'code_tree.py'
$slotPy = Join-Path $PSScriptRoot 'version_slot.py'
$NL = [string][char]10
$log = New-Object System.Collections.Generic.List[string]
function Say([string]$t) { Write-Host $t; $log.Add($t) }
$inv = [Globalization.CultureInfo]::InvariantCulture
$steps = New-Object System.Collections.Generic.List[string]; $script:stepLast = 0.0
function Step([string]$n) {   # closes the step that ran since the last one: "<name>=<seconds>s"
    $now = $sw.Elapsed.TotalSeconds; $steps.Add($n + '=' + ($now - $script:stepLast).ToString('F1', $inv) + 's'); $script:stepLast = $now
}
function Stop-Kit([int]$code, [string]$t) {
    Say "kit: $t"; if ($steps.Count) { Say ("TIMES " + ($steps -join ' ')) }
    Say ("KIT STOP exit {0} total={1:N1}s" -f $code, $sw.Elapsed.TotalSeconds); exit $code
}
function Get-Sha([string]$p) { (Get-FileHash -Algorithm SHA256 -LiteralPath $p).Hash.ToLowerInvariant() }
function ConvertTo-Wsl([string]$p) {
    $f = [IO.Path]::GetFullPath($p)
    if ($f -notmatch '^[A-Za-z]:\\') { throw "not a drive path: $f" }
    '/mnt/' + $f.Substring(0, 1).ToLowerInvariant() + ($f.Substring(2) -replace '\\', '/')
}
function Get-Trees([string[]]$revs) {   # code tree hashes (code_tree.py Tree), the revs side by side: 4-7 s each alone
    $pyc = 'import sys; from concurrent.futures import ThreadPoolExecutor as P; sys.path.insert(0, sys.argv[1]); import code_tree as c; ' +
           'print(chr(10).join(P(4).map(lambda r: c.Tree(sys.argv[2], r).code_tree(), sys.argv[3:])))'
    $t = @(& $Python -B -c $pyc $PSScriptRoot $Worktree @revs 2>$null)
    if ($LASTEXITCODE -or $t.Count -ne $revs.Count -or @($t | Where-Object { $_ -notmatch '^[0-9a-f]{40,64}$' }).Count) { return }
    return $t
}
function Read-Slot([string]$p) { $t = (& $Python -B $slotPy read $p 2>$null) -join ''; if ($LASTEXITCODE) { return '' }; return $t.Trim() }
function Drop-Lock { if ($script:lock) { $script:lock.Dispose(); $script:lock = $null; Remove-Item -LiteralPath $lockPath -Force -ErrorAction SilentlyContinue } }
function Test-ModuleDir([string]$d) {   # the module, the server and a SHA256SUMS that holds for both
    foreach ($n in 'hookshot_coop.so', 'coop_server', 'SHA256SUMS') { if (-not (Test-Path -LiteralPath (Join-Path $d $n))) { return $false } }
    $ok = @{}
    foreach ($l in Get-Content -LiteralPath (Join-Path $d 'SHA256SUMS')) {
        if ($l -match '^([0-9a-f]{64})\s+\*?(\S+)$') { if ((Get-Sha (Join-Path $d $Matches[2])) -ne $Matches[1]) { return $false }; $ok[$Matches[2]] = 1 }
    }
    return [bool]($ok['hookshot_coop.so'] -and $ok['coop_server'])   # (both named and both holding)
}
function Test-ModuleCache([string]$d) {   # a kept module, and one built in WSL only by this make_kit_linux_module.sh (its recipe is no part of the code tree key)
    if (-not (Test-ModuleDir $d)) { return $false }
    $s = @(Get-Content -LiteralPath (Join-Path $d 'SOURCE.txt') -ErrorAction SilentlyContinue)
    if (-not $s.Count -or "$($s[0])" -notlike 'built in WSL*') { return $true }
    return ($s -contains ('recipe ' + (Get-Sha $modSh)))
}
function Test-KitDistro { try { @((& wsl.exe -l -q 2>$null) | ForEach-Object { ("$_" -replace [char]0, '').Trim() }) -contains $KitDistro } catch { $false } }
function Initialize-KitDistro {   # once: Ubuntu 22.04 imported as -KitDistro under kit-cache\wsl, then make_kit_linux_module.sh setup
    $wd = Join-Path $cacheRoot 'wsl'
    if (-not (Test-KitDistro)) {
        New-Item -ItemType Directory -Force $wd | Out-Null
        $tgz = Join-Path $wd 'ubuntu-jammy-wsl-amd64-20240304.rootfs.tar.gz'
        if (-not (Test-Path -LiteralPath $tgz) -or (Get-Sha $tgz) -ne $jammySha) {
            Say "kit: WSL distro $($KitDistro): downloading Ubuntu 22.04 (~235 MB, once)"
            & curl.exe -fsSL --retry 3 -o $tgz $jammyUrl
            if ($LASTEXITCODE -or (Get-Sha $tgz) -ne $jammySha) { Remove-Item -LiteralPath $tgz -Force -ErrorAction SilentlyContinue; return "download of $jammyUrl failed or its SHA-256 differs" }
        }
        $o = (& wsl.exe --import $KitDistro (Join-Path $wd $KitDistro) $tgz --version 2 2>&1 | ForEach-Object { "$_" -replace [char]0, '' }) -join ' '
        if ($LASTEXITCODE) { return "wsl --import $KitDistro failed: $o" }
    }
    & wsl.exe -d $KitDistro -u root -e test -f /root/squadala-kit/READY
    if ($LASTEXITCODE) {
        Say "kit: WSL distro $($KitDistro): installing g++-12, ninja, CMake (once, a few minutes)"
        $setupLog = Join-Path $wd "$KitDistro-setup.log"
        & wsl.exe -d $KitDistro -u root -e bash (ConvertTo-Wsl $modSh) setup *> $setupLog
        if ($LASTEXITCODE) { return "make_kit_linux_module.sh setup failed (log $setupLog)" }
    }
    return ''
}

if (-not (Test-Path -LiteralPath (Join-Path $Worktree '.git'))) { Stop-Kit 1 "$Worktree is not a worktree (tools\dev\dev-build.ps1 -Ref <ref> makes wt-dev)" }

# ---------- the candidate and what build-dev holds ----------
$full = (& git -C $Worktree rev-parse --verify --quiet "$Candidate^{commit}" 2>$null)
if (-not $full) { & git -C $Worktree fetch -q origin 2>$null; $full = (& git -C $Worktree rev-parse --verify --quiet "$Candidate^{commit}" 2>$null) }
if (-not $full) { Stop-Kit 1 "$Candidate is no commit (fetched origin)" }
$full = "$full".Trim(); $sha8 = $full.Substring(0, 8)
$head = "$(& git -C $Worktree rev-parse HEAD)".Trim()
# the same git tree is the same code tree: one hash; else both (a docs-only commit on top has the same code tree)
$sameTree = "$(& git -C $Worktree rev-parse "$full^{tree}")" -eq "$(& git -C $Worktree rev-parse "$head^{tree}")"
$tt = @(if ($sameTree) { Get-Trees @($full) } else { Get-Trees @($full, $head) })
if (-not $tt.Count -or -not $tt[0] -or -not $tt[-1]) { Stop-Kit 1 'tools/dev/code_tree.py: no code tree hash' }
$tree = $tt[0]; $headTree = if ($sameTree) { $tree } else { $tt[1] }
$tree12 = $tree.Substring(0, 12)
Step 'code_tree'
$dirty = & git -C $Worktree status --porcelain --untracked-files=no
$descTag = "$(& git -C $Worktree describe --tags --abbrev=0 $full 2>$null)".Trim()
$release = if ($Tag) { $Tag } else { "dev-$sha8" }
$digits = ($(if ($Tag) { $Tag } else { $descTag })) -replace '[^0-9]', ''
if (-not $digits) { $digits = 'dev' }
if (-not $OutRoot) { $OutRoot = Join-Path $Root "coop-kit\rc-$digits-kit-$sha8" }
$OutRoot = [IO.Path]::GetFullPath($OutRoot)
if ($Tag -and -not $Builders) {
    $b = Join-Path $coord "offline\builders-$Tag\squadala-builders.json"
    if (Test-Path -LiteralPath $b) { $Builders = $b }
    else {   # row bs-8: the store's set of this train (same version, or a bs-6 list relisted to it); exit 3 = none
        $sd = @(& $Python -B (Join-Path $PSScriptRoot 'store.py') get builders --repo $Worktree --rev $full --version $Tag.TrimStart('v') 2>$null)
        if ($LASTEXITCODE -eq 0 -and $sd.Count -and (Test-Path -LiteralPath (Join-Path "$($sd[-1])".Trim() 'squadala-builders.json'))) {
            $Builders = Join-Path "$($sd[-1])".Trim() 'squadala-builders.json'
            Say "kit: builders from the local store: $Builders"
        }
    }
}
Say ("kit: candidate {0} code tree {1}; {2} at {3} (tree {4}){5}; build {6}" -f $sha8, $tree12, $wtName, $head.Substring(0, 9),
    $headTree.Substring(0, 12), $(if ($dirty) { ' WITH UNCOMMITTED CHANGES' } else { '' }), $BuildDir)
$refuse = ''
if ($headTree -ne $tree) {
    $refuse = "build-dev holds another code tree ($($headTree.Substring(0, 12)), $wtName at $($head.Substring(0, 9))) than the candidate ($tree12). Get its outputs first: tools\dev\dev-build.ps1 -Ref $sha8 -Targets hookshot_coop,coop_server,squadala-steam-link (or tools\dev\gate.ps1 -Ref $sha8 -Tier release), then run this again"
} elseif ($dirty) {
    $refuse = "$wtName has uncommitted changes: its outputs are not the candidate's. Commit or reset it, rebuild (tools\dev\dev-build.ps1), then run this again"
}
$dll = Join-Path $BuildDir 'hookshot\hookshot_coop.dll'
$srv = Join-Path $BuildDir 'server\coop_server.exe'
if (-not $refuse -and -not ((Test-Path -LiteralPath $dll) -and (Test-Path -LiteralPath $srv))) {
    $refuse = "$BuildDir has no hookshot\hookshot_coop.dll + server\coop_server.exe: tools\dev\dev-build.ps1 -Ref $sha8 -Targets hookshot_coop,coop_server,squadala-steam-link"
}
if (-not $refuse) {   # what really linked them, from the files themselves (CMakeCache can name another linker)
    . (Join-Path $PSScriptRoot 'linker.ps1')
    foreach ($bin in $dll, $srv) {
        $lv = Get-PeLinker $bin
        if (-not (Test-MsvcLinker $lv)) {
            $refuse = "$bin was linked by $(if ($lv) { "linker $lv" } else { 'no readable linker (not a PE file)' }), not link.exe 14.x (lld-link writes 14.0; a kit takes link.exe output only): tools\dev\dev-build.ps1 -Worktree $Worktree -BuildDir $BuildDir -Linker link -Targets hookshot_coop,coop_server,squadala-steam-link, then run this again"
            break
        }
    }
}
if (-not $refuse) {   # another build folder's binaries, or a panels build, must not go into a kit
    $cc = @(Get-Content -LiteralPath (Join-Path $BuildDir 'CMakeCache.txt') -ErrorAction SilentlyContinue)
    $of = ($cc -match '^CMAKE_HOME_DIRECTORY:' | Select-Object -First 1) -replace '^[^=]*=', ''
    if ($of -and [IO.Path]::GetFullPath($of).TrimEnd('\') -ne $Worktree.TrimEnd('\')) { $refuse = "$BuildDir was configured from $of, not $Worktree (give the matching -Worktree / -BuildDir)" }
    elseif ($cc -match '^COOP_DEBUG_PANELS:BOOL=(ON|1|TRUE|YES)$') { $refuse = "$BuildDir has COOP_DEBUG_PANELS on (the cheat panels are never in a kit): reconfigure it with -DCOOP_DEBUG_PANELS=OFF and rebuild" }
    elseif ($cc -match '^CMAKE_LINKER:[^=]*=.*lld-link') { $refuse = "$BuildDir links with lld-link (dev-build's fast local link; a kit takes link.exe output only): tools\dev\dev-build.ps1 -Worktree $Worktree -BuildDir $BuildDir -Linker link -Targets hookshot_coop,coop_server,squadala-steam-link, then run this again" }
}

# ---------- up to date: ninja has nothing to compile or link for them (a dry run; the version step alone may run) ----------
$lockPath = Join-Path $Root ("build-dev-" + ($wtName -replace '[^A-Za-z0-9_.-]', '_') + '.lock')   # dev-build.ps1's lock
$script:lock = $null
if (-not $refuse) {
    try { $script:lock = [IO.File]::Open($lockPath, 'OpenOrCreate', 'ReadWrite', 'None') } catch { Stop-Kit 5 "a build runs in $BuildDir ($lockPath); run this again when it is done" }
    if (-not $Ninja) {
        $Ninja = (Get-Command ninja -ErrorAction SilentlyContinue).Source
        if (-not $Ninja) {   # dev-build.ps1's cached MSVC environment names VS's own ninja
            $envFile = Join-Path $Root 'sccache-dev\vcvars64.env'
            if (Test-Path $envFile) { foreach ($l in Get-Content $envFile) { if ($l -like 'Path=*') { $env:Path = $l.Substring(5) } } }
            $Ninja = (Get-Command ninja -ErrorAction SilentlyContinue).Source
        }
        if (-not $Ninja) { Drop-Lock; Stop-Kit 1 'ninja not found (winget install Ninja-build.Ninja)' }
    }
    # ninja -n on build.ninja stops at CMake's glob check (always dirty, restat only in a real run: "Re-running CMake").
    # So a copy of build.ninja without that one input: its regeneration edge still runs when a CMake input is newer.
    # (Not seen: a source added to a CONFIGURE_DEPENDS glob with no other CMake input changed; the tree check above
    # already holds the sources equal.)
    $chk = Join-Path $BuildDir '.kit-check.ninja'
    $bn = [IO.File]::ReadAllText((Join-Path $BuildDir 'build.ninja'))
    $bn = $bn -replace '(?m)(: RERUN_CMAKE) [^|]*?cmake\.verify_globs \|', '$1 |'
    # The version step always runs, and a dry run cannot see that it left version.cpp as it was (restat): every build
    # would read as stale (compile + links). So in the copy it writes no version.cpp: the file on disk is a source.
    [IO.File]::WriteAllText($chk, [regex]::Replace($bn, '(?m)^build [^\r\n]*: CUSTOM_COMMAND', {
        param($m) $m.Value -replace ' (\$\{cmake_ninja_workdir\})?coop[\\/]coop_version[\\/]version\.cpp(?=[ :])', '' }))
    $dry = @(& $Ninja -C $BuildDir -f '.kit-check.ninja' -n build.ninja hookshot_coop coop_server squadala-steam-link 2>&1 | ForEach-Object { "$_" })
    $dryRc = $LASTEXITCODE
    Remove-Item -LiteralPath $chk -Force -ErrorAction SilentlyContinue
    $work = @($dry | Where-Object { $_ -match '^\[\d+/\d+\] ' -and $_ -notmatch 'co-op version' })
    if ($dryRc) { $refuse = "ninja -n in $BuildDir failed: $(($dry | Select-Object -Last 3) -join ' | ')" }
    elseif ($work.Count) {
        $refuse = "build-dev's outputs are older than $wtName's sources ($($work.Count) steps to run, first: $($work[0])): tools\dev\dev-build.ps1 -Targets hookshot_coop,coop_server,squadala-steam-link, then run this again"
    }
    Say ("kit: ninja -n: {0} steps besides the version step (outputs current: {1})" -f $work.Count, $(if ($work.Count -or $dryRc) { 'NO' } else { 'yes' }))
    Step 'ninja_check'
}
$verBuilt = if (Test-Path -LiteralPath $dll) { Read-Slot $dll } else { '' }
$verSrv = if (Test-Path -LiteralPath $srv) { Read-Slot $srv } else { '' }
if (-not $refuse -and $Tag -and (-not $verBuilt -or -not $verSrv)) {
    $refuse = "-Tag: build-dev's outputs have no co-op version slot (built before row dev-speed-11): rebuild them (tools\dev\dev-build.ps1)"
}
if ($refuse) {
    Drop-Lock
    if (-not $WhatIf) { Stop-Kit 2 $refuse }
    Say "kit: REFUSED: $refuse"
}

# ---------- Linux: the artifact of a Build with this code tree ----------
$artName = "hookshot-linux-$tree"
$art = $null; $artWhy = ''
$linSrc = ''   # where the Linux module comes from: cache | artifact | wsl
$modCache = Join-Path $cacheRoot "linux-module\$tree"
if (-not $NoLinux) {
    if ($LinuxRun) { $LinuxFrom = 'artifact' }
    if (-not $NoCache -and $LinuxFrom -ne 'artifact' -and (Test-ModuleCache $modCache)) { $linSrc = 'cache' }
    elseif ($LinuxFrom -eq 'wsl') { }
    elseif ($LinuxRun) { $art = [pscustomobject]@{ run = $LinuxRun; created = '?'; branch = '?' } }
    else {
        $raw = (& $Gh api "repos/$GhRepo/actions/artifacts?name=$artName&per_page=20" 2>&1) -join $NL
        if ($LASTEXITCODE) { $artWhy = "gh api failed: $((($raw -split $NL) | Select-Object -First 2) -join ' ')" }
        else {
            # only this repo's own runs: a fork's pull request can upload any binaries under this name (the tree hash is public)
            $a = @(($raw | ConvertFrom-Json).artifacts | Where-Object { -not $_.expired -and $_.workflow_run.repository_id -and
                $_.workflow_run.head_repository_id -eq $_.workflow_run.repository_id } | Sort-Object created_at -Descending)
            if ($a.Count) { $art = [pscustomobject]@{ run = [string]$a[0].workflow_run.id; created = $a[0].created_at; branch = $a[0].workflow_run.head_branch } }
            else { $artWhy = "no artifact $($artName.Substring(0, 30))... on $GhRepo (none built for this code tree, or expired after 14 days)" }
        }
    }
    if (-not $linSrc) { $linSrc = if ($art) { 'artifact' } elseif ($LinuxFrom -ne 'artifact') { 'wsl' } else { '' } }
    Step 'linux_lookup'
}

# ---------- the plan ----------
$srcMode = if ($head -eq $full) { "$wtName itself (at the candidate)" } else { "a temporary worktree at $sha8 (same code tree as $wtName)" }
Say "PLAN kit $release of $sha8 (code tree $tree12) -> $OutRoot"
Say ("  windows: {0} ({1}) + {2}; version '{3}'{4}; make_kit_hookshot.ps1 from {5}" -f $dll, $(if (Test-Path -LiteralPath $dll) { (Get-Item $dll).LastWriteTime.ToString('yyyy-MM-dd HH:mm') } else { 'missing' }), (Split-Path -Leaf $srv), $verBuilt,
    $(if ($Tag) { " -> stamped '$Tag'" } else { ' (as built)' }), $srcMode)
if ($NoLinux) { Say '  linux:   skipped (-NoLinux)' }
elseif ($linSrc -eq 'artifact') { Say ("  linux:   artifact of run {0} ({1}, {2}) -> make_kit_linux.sh in WSL{3}" -f $art.run, $art.branch, $art.created, $(if ($Tag) { "; stamped '$Tag'" } else { '' })) }
elseif ($linSrc -eq 'cache') { Say ("  linux:   kept for code tree {0} in {1} -> make_kit_linux.sh in WSL{2}" -f $tree12, $modCache, $(if ($Tag) { "; stamped '$Tag'" } else { '' })) }
elseif ($linSrc -eq 'wsl') {
    Say ("  linux:   built in WSL ({0}{1}; {2}) -> make_kit_linux.sh in WSL{3}" -f $KitDistro, $(if (Test-KitDistro) { '' } else { ', made first: ~235 MB + apt, once' }),
        $(if ($artWhy) { $artWhy } else { "-LinuxFrom $LinuxFrom" }), $(if ($Tag) { "; stamped '$Tag'" } else { '' }))
}
else { Say "  linux:   NONE: $artWhy" }
Say ("  cache:   {0}" -f $(if ($NoCache) { 'off (-NoCache)' } else { $cacheRoot }))
Say ("  builders: {0}" -f $(if ($Builders) { $Builders } else { 'NONE: no kit (the kits are Longshot 4 only, design-longshot4-install I6: give -Builders, or -Tag with a stored list)' }))
Say '  compiles: none (no ninja build, no cl.exe; the kit scripts only copy, stamp and zip)'
$prevTag = Get-PrevReleaseTag $Worktree $Tag   # row bs-17: the cost for players, before the go
$prevList = if ($prevTag) { Join-Path $coord "offline\builders-$prevTag\squadala-builders.json" } else { '' }
Say ('  program: ' + (Get-ProgramChangeLine $Worktree $prevTag $full $prevList $Builders))
$exitPlan = if ($refuse) { 2 } elseif (-not $Builders -or (-not $NoLinux -and -not $linSrc)) { 3 } else { 0 }
if ($WhatIf) {
    Drop-Lock
    Say ("TIMES " + ($steps -join ' '))
    Say ("KIT PLAN {0} tree={1} release={2} exit={3} total={4:N1}s (-WhatIf: nothing made)" -f $sha8, $tree12, $release, $exitPlan, $sw.Elapsed.TotalSeconds)
    exit $exitPlan
}
if (-not $Builders) { Stop-Kit 3 'kit: no squadala-builders.json: the kits are Longshot 4 only (design-longshot4-install I6). Give -Builders, or -Tag with a stored list.' }
if ($exitPlan -eq 3) { Drop-Lock; Stop-Kit 3 "no Linux module for code tree $tree12 ($artWhy). Run the Build on a branch at the candidate (linux-longshot uploads $($artName.Substring(0, 30))...), give -LinuxRun <id>, -LinuxFrom auto|wsl (built in WSL), or -NoLinux" }

# ---------- stage the binaries (under build-dev's lock: no build changes them mid-copy) ----------
if (Test-Path -LiteralPath $OutRoot) {
    if (-not (Test-Path -LiteralPath (Join-Path $OutRoot 'kit.json'))) { Drop-Lock; Stop-Kit 1 "$OutRoot exists and is not a kit.ps1 folder (no kit.json): not touching it" }
    Remove-Item -LiteralPath $OutRoot -Recurse -Force
}
$winBin = Join-Path $OutRoot 'bin\windows'; $linBin = Join-Path $OutRoot 'bin\linux'
New-Item -ItemType Directory -Force $winBin | Out-Null
Copy-Item -LiteralPath $dll, $srv -Destination $winBin
Drop-Lock
$sDll = Join-Path $winBin 'hookshot_coop.dll'; $sSrv = Join-Path $winBin 'coop_server.exe'
if ((Get-Sha $sDll) -ne (Get-Sha $dll) -or (Get-Sha $sSrv) -ne (Get-Sha $srv)) { Stop-Kit 4 'the staged binaries differ from build-dev (changed while copying?)' }
[IO.File]::WriteAllText((Join-Path $OutRoot 'kit.json'), '{"state": "making"}')   # marks the folder as ours for a re-run
Say ("kit: staged the Windows binaries ({0:N1}s)" -f $sw.Elapsed.TotalSeconds)
Step 'stage_windows'
$linNote = ''

if (-not $NoLinux) {
    New-Item -ItemType Directory -Force $linBin | Out-Null
    if ($linSrc -eq 'artifact') {
        $dl = (& $Gh run download $art.run -R $GhRepo -n $artName -D $linBin 2>&1) -join ' '
        if ($LASTEXITCODE) { Stop-Kit 3 "gh run download $($art.run) -n $($artName.Substring(0, 30))... failed: $dl" }
        $linNote = "of run $($art.run)"
    } elseif ($linSrc -eq 'cache') {
        Copy-Item -Path (Join-Path $modCache '*') -Destination $linBin
        $linNote = "kept for code tree $tree12 ($(@(Get-Content -LiteralPath (Join-Path $modCache 'SOURCE.txt') -ErrorAction SilentlyContinue)[0]))"
    } else {   # built in WSL from the candidate's sources (make_kit_linux_module.sh: CI's flags and checks)
        $why = Initialize-KitDistro
        if ($why) { Stop-Kit 3 "WSL distro $($KitDistro): $why" }
        $mtar = Join-Path $OutRoot 'module-src.tar'
        & git -C $Worktree archive --format=tar -o $mtar $full
        if ($LASTEXITCODE) { Stop-Kit 4 "git archive $sha8 failed" }
        # the pinned library sources build-dev used (its CMakeCache), as the Linux kit's licences below
        $bc = Get-Content -LiteralPath (Join-Path $BuildDir 'CMakeCache.txt')
        $depArgs = foreach ($n in 'ENET', 'FMT', 'MONOCYPHER', 'DOCTEST') {
            $d = ($bc | Where-Object { $_ -like ('FETCHCONTENT_SOURCE_DIR_' + $n + ':*') } | Select-Object -First 1) -replace '^[^=]*=', ''
            if (-not $d -or -not (Test-Path -LiteralPath $d)) { $d = Join-Path $BuildDir ('_deps\' + $n.ToLowerInvariant() + '-src') }
            if (Test-Path -LiteralPath $d) { $n + '=' + (ConvertTo-Wsl $d) }
        }
        $modLog = Join-Path $OutRoot 'make_kit_linux_module.log'
        & wsl.exe -d $KitDistro -u root -e bash (ConvertTo-Wsl $modSh) build (ConvertTo-Wsl $mtar) (ConvertTo-Wsl $linBin) @depArgs *> $modLog
        $rcMod = $LASTEXITCODE
        Remove-Item -LiteralPath $mtar -Force -ErrorAction SilentlyContinue
        if ($rcMod) { Get-Content $modLog -Tail 15 | ForEach-Object { Say "  $_" }; Stop-Kit 4 "make_kit_linux_module.sh (WSL $KitDistro) exit $rcMod (log $(Split-Path -Leaf $modLog))" }
        $linNote = "built in WSL $KitDistro ($((Get-Content $modLog | Where-Object { $_ -like 'make_kit_linux_module: built*' } | Select-Object -Last 1) -replace '^make_kit_linux_module: ', ''))"
    }
    if (-not (Test-ModuleDir $linBin)) { Stop-Kit 4 "the Linux module $linNote has no hookshot_coop.so, coop_server or a SHA256SUMS that holds for them" }
    if ($linSrc -ne 'cache' -and -not $NoCache) {   # kept for this code tree, unstamped (whole or not at all)
        $tmpC = "$modCache.tmp-$PID"
        Remove-Item -LiteralPath $tmpC -Recurse -Force -ErrorAction SilentlyContinue
        New-Item -ItemType Directory -Force $tmpC | Out-Null
        Copy-Item -Path (Join-Path $linBin '*') -Destination $tmpC
        [IO.File]::WriteAllText((Join-Path $tmpC 'SOURCE.txt'), "$linNote; candidate $full; $((Get-Date).ToUniversalTime().ToString('o'))$NL" + $(if ($linSrc -eq 'wsl') { 'recipe ' + (Get-Sha $modSh) + $NL } else { '' }))
        if (Test-Path -LiteralPath $modCache) { Remove-Item -LiteralPath $modCache -Recurse -Force }
        try { Rename-Item -LiteralPath $tmpC -NewName (Split-Path -Leaf $modCache) -ErrorAction Stop } catch { Remove-Item -LiteralPath $tmpC -Recurse -Force -ErrorAction SilentlyContinue }
    }
    Remove-Item -LiteralPath (Join-Path $linBin 'SOURCE.txt') -Force -ErrorAction SilentlyContinue
    Say ("kit: Linux binaries {0}, SHA256SUMS ok ({1:N1}s)" -f $linNote, $sw.Elapsed.TotalSeconds)
    Step "linux_module_$linSrc"
}
$verLinux = if ($NoLinux) { '' } else { Read-Slot (Join-Path $linBin 'hookshot_coop.so') }
if ($Tag) {
    $files = @($sDll, $sSrv) + $(if ($NoLinux) { @() } else { @((Join-Path $linBin 'hookshot_coop.so'), (Join-Path $linBin 'coop_server')) })
    foreach ($f in $files) {
        $o = (& $Python -B $slotPy stamp $f $Tag 2>&1) -join ' '
        if ($LASTEXITCODE) { Stop-Kit 4 "stamping $f failed: $o" }
    }
    Say "kit: version text stamped '$Tag' in $($files.Count) binaries (no compile)"
    Step 'stamp'
}

# ---------- the Windows kit: make_kit_hookshot.ps1 of the candidate ----------
$tmpWt = ''
$src = $Worktree
if ($head -ne $full) {
    $tmpWt = Join-Path $Root "wt-kit-$sha8"
    if (Test-Path -LiteralPath $tmpWt) { & git -C $Worktree worktree remove --force $tmpWt 2>$null; Remove-Item -LiteralPath $tmpWt -Recurse -Force -ErrorAction SilentlyContinue }
    & git -C $Worktree worktree add -q --detach $tmpWt $full 2>&1 | Out-Null
    if ($LASTEXITCODE) { Stop-Kit 4 "git worktree add $tmpWt $sha8 failed" }
    $src = $tmpWt
}
$rcWin = 0; $rcLin = 0; $winSteps = ''
try {
    $mk = Join-Path $src 'tools\release\make_kit_hookshot.ps1'
    $mkArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $mk, '-Release', $release, '-BuildDir', $BuildDir,
                '-HookshotDll', $sDll, '-ServerExe', $sSrv, '-OutRoot', $OutRoot)
    if ($Builders) { $mkArgs += @('-Builders', $Builders) }
    # Steam's library from the SDK folder (the candidate's script takes -SteamSdk from build-kit-steam-libs-0144 on)
    if ($steamSdkDir -and (Test-Path -LiteralPath $mk) -and (Select-String -LiteralPath $mk -Pattern '[string]$SteamSdk' -SimpleMatch -Quiet)) { $mkArgs += @('-SteamSdk', $steamSdkDir) }
    # the candidate's script takes -CacheDir from row bs-9 on (an older one downloads its zstd zip again)
    if (-not $NoCache -and (Test-Path -LiteralPath $mk) -and (Select-String -LiteralPath $mk -Pattern '[string]$CacheDir' -SimpleMatch -Quiet)) { $mkArgs += @('-CacheDir', (Join-Path $cacheRoot 'downloads')) }
    $winLog = Join-Path $OutRoot 'make_kit_hookshot.log'
    & powershell @mkArgs *> $winLog
    $rcWin = $LASTEXITCODE
    Say ("kit: make_kit_hookshot.ps1 exit {0} ({1:N1}s, log {2})" -f $rcWin, $sw.Elapsed.TotalSeconds, (Split-Path -Leaf $winLog))
    if ($rcWin) { Get-Content $winLog -Tail 15 | ForEach-Object { Say "  $_" } }
    $winSteps = (Get-Content $winLog -ErrorAction SilentlyContinue | Where-Object { $_ -like 'Kit step times: *' } | Select-Object -Last 1) -replace '^Kit step times: ', ''
    if ($winSteps) { Say "  make_kit_hookshot.ps1 steps: $winSteps" }
    Step 'windows_kit'

    # ---------- the Linux kit: make_kit_linux.sh of the candidate (git archive) in WSL ----------
    # (the Linux kit is Longshot 4 only, design-longshot4-install I3: make_kit_linux.sh needs the builder list; none -> no Linux kit, said)
    if (-not $rcWin -and -not $NoLinux -and -not $Builders) { Say '  linux:   no Linux kit (no squadala-builders.json: the Linux kit is Longshot 4 only)' }
    if (-not $rcWin -and -not $NoLinux -and $Builders) {
        $tar = Join-Path $OutRoot 'src.tar'
        & git -C $Worktree archive --format=tar -o $tar $full
        if ($LASTEXITCODE) { Stop-Kit 4 "git archive $sha8 failed" }
        # the licences: ENet's and fmt's sources build-dev used (its CMakeCache), in a CMakeCache WSL can read
        $cache = Get-Content -LiteralPath (Join-Path $BuildDir 'CMakeCache.txt')
        $lic = Join-Path $OutRoot 'linux-licenses'
        New-Item -ItemType Directory -Force $lic | Out-Null
        $licLines = foreach ($n in 'ENET', 'FMT') {
            $d = ($cache | Where-Object { $_ -like ('FETCHCONTENT_SOURCE_DIR_' + $n + ':*') } | Select-Object -First 1) -replace '^[^=]*=', ''
            if (-not $d -or -not (Test-Path -LiteralPath $d)) { $d = Join-Path $BuildDir ('_deps\' + $n.ToLowerInvariant() + '-src') }
            'FETCHCONTENT_SOURCE_DIR_' + $n + ':PATH=' + (ConvertTo-Wsl $d)
        }
        Write-KitShellText (Join-Path $lic 'CMakeCache.txt') $licLines
        $sh = Join-Path $OutRoot 'linux-kit.sh'
        [IO.File]::WriteAllText($sh, ((@(
            'set -euo pipefail',
            'tarf=$1 bin=$2 lic=$3 rel=$4 commit=$5 dest=$6 cache=$7 builders=${8:-} sdk=${9:-}',
            't=$(mktemp -d)',
            'trap ''rm -rf "$t"'' EXIT',
            'mkdir "$t/src" "$t/bin"',
            'tar -xf "$tarf" -C "$t/src"',
            'install -m 755 "$bin/hookshot_coop.so" "$bin/coop_server" "$t/bin/"',
            'args=(--module "$t/bin/hookshot_coop.so" --server "$t/bin/coop_server" --licenses "$lic" --release "$rel" --out "$t/out" --commit "$commit")',
            '# (the Steam link, design-steam-relay-0144 phase 3: in the module artifact from then on)',
            'if [[ -f $bin/squadala-steam-link ]] && grep -q -- "--steam-link)" "$t/src/tools/release/make_kit_linux.sh"; then install -m 755 "$bin/squadala-steam-link" "$t/bin/"; args+=(--steam-link "$t/bin/squadala-steam-link"); fi',
            'if [[ -n $builders ]]; then args+=(--builders "$builders"); fi',
            '# (Steam''s library from the SDK folder: the candidate''s make_kit_linux.sh takes --steam-sdk from build-kit-steam-libs-0144 on)',
            'if [[ -n $sdk ]] && grep -q -- "--steam-sdk)" "$t/src/tools/release/make_kit_linux.sh"; then args+=(--steam-sdk "$sdk"); fi',
            '# (the candidate''s make_kit_linux.sh takes --cache from row bs-9 on)',
            'if [[ $cache != - ]] && grep -q -- "--cache)" "$t/src/tools/release/make_kit_linux.sh"; then args+=(--cache "$cache"); fi',
            'bash "$t/src/tools/release/make_kit_linux.sh" "${args[@]}"',
            'cp "$t/out"/Squadala-*-linux.zip "$t/out"/Squadala-*-linux*.sha256 "$dest/"') -join $NL) + $NL))
        $wa = @()
        if ($Distro) { $wa += @('-d', $Distro) }
        $zc = Join-Path $cacheRoot 'linux-zstd'
        if (-not $NoCache) { New-Item -ItemType Directory -Force $zc | Out-Null }
        $wa += @('-e', 'bash', (ConvertTo-Wsl $sh), (ConvertTo-Wsl $tar), (ConvertTo-Wsl $linBin), (ConvertTo-Wsl $lic), $release, $full, (ConvertTo-Wsl $OutRoot),
                 $(if ($NoCache) { '-' } else { ConvertTo-Wsl $zc }))
        if ($Builders) { $wa += (ConvertTo-Wsl $Builders) }
        if ($steamSdkDir) { $wa += (ConvertTo-Wsl $steamSdkDir) }
        $linLog = Join-Path $OutRoot 'make_kit_linux.log'
        & wsl.exe @wa *> $linLog
        $rcLin = $LASTEXITCODE
        Say ("kit: make_kit_linux.sh (WSL) exit {0} ({1:N1}s, log {2})" -f $rcLin, $sw.Elapsed.TotalSeconds, (Split-Path -Leaf $linLog))
        if ($rcLin) { Get-Content $linLog -Tail 15 | ForEach-Object { Say "  $_" } }
        Step 'linux_kit'
        Remove-Item -LiteralPath $tar, $sh -Force -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath $lic -Recurse -Force -ErrorAction SilentlyContinue
    }
} finally {
    if ($tmpWt) { & git -C $Worktree worktree remove --force $tmpWt 2>$null; Remove-Item -LiteralPath $tmpWt -Recurse -Force -ErrorAction SilentlyContinue }
}

# ---------- kit.json, the file list against an older kit, the end line ----------
$winZip = Join-Path $OutRoot "Squadala-$release-windows.zip"
$linZip = Join-Path $OutRoot "Squadala-$release-linux.zip"
function Zip-Info([string]$z) { if (Test-Path -LiteralPath $z) { @((Split-Path -Leaf $z), (Get-Sha $z)) } else { @('', '') } }
$wi = Zip-Info $winZip; $li = Zip-Info $linZip
$j = [ordered]@{
    candidate = $full; code_tree = $tree; tag = $Tag; release = $release
    built_from = $head; build_dir = $BuildDir; version_built = $verBuilt; version_server_built = $verSrv; version_linux_built = $verLinux
    version_kit = $(if ($Tag) { $Tag } else { $verBuilt }); compiles = 'none'
    windows = [ordered]@{ zip = $wi[0]; zip_sha256 = $wi[1]; hookshot_coop_dll = (Get-Sha $sDll); coop_server_exe = (Get-Sha $sSrv); exit = $rcWin }
    linux = $null
    builders = $Builders; seconds = [math]::Round($sw.Elapsed.TotalSeconds, 1); made = (Get-Date).ToUniversalTime().ToString('o')
    steps = ''; windows_kit_steps = $winSteps; cache = $(if ($NoCache) { 'off' } else { $cacheRoot })
}
# Steam's library the kits took from the SDK folder (their SHA-256; each kit's VERSION.txt and Steamworks-SDK-NOTICE.txt say it too)
$j.steam_sdk = [ordered]@{ given = [bool]$steamSdkDir
    steam_api64_dll = $(if ($f = Find-SteamSdkFile $steamSdkDir 'win64') { Get-SteamFileSha $f } else { '' })
    libsteam_api_so = $(if ($f = Find-SteamSdkFile $steamSdkDir 'linux64') { Get-SteamFileSha $f } else { '' }) }
if (-not $NoLinux) {
    $j.linux = [ordered]@{ source = $linSrc; from = $linNote; run = $(if ($art) { $art.run } else { $null }); artifact = $artName; zip = $li[0]; zip_sha256 = $li[1]
        hookshot_coop_so = (Get-Sha (Join-Path $linBin 'hookshot_coop.so')); coop_server = (Get-Sha (Join-Path $linBin 'coop_server')); exit = $rcLin }
}
Step 'kit_json'
$j.steps = $steps -join ' '
[IO.File]::WriteAllText((Join-Path $OutRoot 'kit.json'), ($j | ConvertTo-Json -Depth 5), (New-Object Text.UTF8Encoding $false))

if ($CompareWith) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    function Get-ZipNames([string]$z) {   # entry names without the top folder (Squadala-<release>[-linux]/), files only
        $za = [IO.Compression.ZipFile]::OpenRead($z)
        try { @($za.Entries | Where-Object { $_.Name } | ForEach-Object { ($_.FullName -replace '\\', '/') -replace '^[^/]+/', '' } | Sort-Object -Unique) } finally { $za.Dispose() }
    }
    foreach ($kind in 'windows', 'linux') {
        $new = if ($kind -eq 'windows') { $winZip } else { $linZip }
        $old = Get-ChildItem -LiteralPath $CompareWith -Filter "*-$kind.zip" -File -ErrorAction SilentlyContinue | Select-Object -First 1
        if (-not (Test-Path -LiteralPath $new) -or -not $old) { Say "compare $($kind): skipped (no zip on one side)"; continue }
        $a = Get-ZipNames $old.FullName; $b = Get-ZipNames $new
        $gone = @($a | Where-Object { $b -notcontains $_ }); $added = @($b | Where-Object { $a -notcontains $_ })
        if (-not $gone.Count -and -not $added.Count) { Say "compare $($kind): SAME file list as $($old.Name) ($($b.Count) names)" }
        else { Say ("compare {0}: DIFFERS from {1}: {2} only there ({3}), {4} only here ({5})" -f $kind, $old.Name, $gone.Count, (($gone | Select-Object -First 8) -join ', '), $added.Count, (($added | Select-Object -First 8) -join ', ')) }
    }
}
$end = ("KIT {0} tree={1} release={2} windows={3} linux={4} total={5:N1}s out={6}" -f $sha8, $tree12, $release,
    $(if ($wi[0]) { $wi[0] } else { 'FAILED' }), $(if ($NoLinux) { '-' } elseif ($li[0]) { $li[0] } else { 'FAILED' }), $sw.Elapsed.TotalSeconds, $OutRoot)
Say ("TIMES " + ($steps -join ' '))
Say $end
[IO.File]::WriteAllLines((Join-Path $OutRoot 'kit.log'), [string[]]$log)
if ($rcWin -or $rcLin -or -not $wi[0] -or (-not $NoLinux -and -not $li[0])) { exit 4 }
exit 0
