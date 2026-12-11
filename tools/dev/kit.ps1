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
# coord offline\builders-<Tag>\squadala-builders.json when it exists). -LinuxRun <run id>: that run's artifact.
# Prints one line at the end: KIT <sha8> tree=<hash12> release=<name> windows=<zip> linux=<zip|-> total=<s>s out=<dir>
# Exit: 0 ok (or the plan), 1 usage, 2 build-dev does not hold the candidate's outputs, 3 no Linux artifact, 4 a kit
# script failed, 5 a build runs in build-dev.
param(
    [Parameter(Mandatory = $true)][ValidatePattern('^[A-Za-z0-9._/~^-]+$')][string]$Candidate,
    [ValidatePattern('^(v\d+\.\d+\.\d+([.-][A-Za-z0-9.]+)?)?$')][string]$Tag = '',
    [switch]$WhatIf,
    [switch]$NoLinux,
    [string]$LinuxRun = '',
    [string]$Builders = '',
    [string]$CompareWith = '',
    [string]$Worktree = '',
    [string]$BuildDir = '',
    [string]$OutRoot = '',
    [string]$GhRepo = 'daurosk/oot-remake-multiplayer',
    [string]$Gh = '',
    [string]$Ninja = '',
    [string]$Python = '',
    [string]$Distro = ''
)
$ErrorActionPreference = 'Continue'   # native tools write to stderr; every step checks its exit code
$sw = [Diagnostics.Stopwatch]::StartNew()
$repoTop = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$Root = Split-Path -Parent $repoTop
$coord = Join-Path $Root 'coord-multiplayer'
if (-not $Worktree) { $Worktree = Join-Path $Root 'wt-dev' }
$Worktree = [IO.Path]::GetFullPath($Worktree)
$wtName = Split-Path -Leaf $Worktree
if (-not $BuildDir) { $BuildDir = Join-Path $Root ('build-' + ($wtName -replace '^wt-', '')) }
$BuildDir = [IO.Path]::GetFullPath($BuildDir)
if (-not $Python) { $Python = Join-Path $Root 'tools-venv\Scripts\python.exe'; if (-not (Test-Path $Python)) { $Python = 'python' } }
if (-not $Gh) { $Gh = Join-Path $env:ProgramFiles 'GitHub CLI\gh.exe'; if (-not (Test-Path $Gh)) { $Gh = 'gh' } }
$ctPy = Join-Path $PSScriptRoot 'code_tree.py'
$slotPy = Join-Path $PSScriptRoot 'version_slot.py'
$NL = [string][char]10
$log = New-Object System.Collections.Generic.List[string]
function Say([string]$t) { Write-Host $t; $log.Add($t) }
function Stop-Kit([int]$code, [string]$t) { Say "kit: $t"; Say ("KIT STOP exit {0} total={1:N1}s" -f $code, $sw.Elapsed.TotalSeconds); exit $code }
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
    if ($LASTEXITCODE -or $t.Count -ne $revs.Count -or @($t | Where-Object { $_ -notmatch '^[0-9a-f]{40,64}$' }).Count) { return $null }
    return $t
}
function Read-Slot([string]$p) { $t = (& $Python -B $slotPy read $p 2>$null) -join ''; if ($LASTEXITCODE) { return '' }; return $t.Trim() }
function Drop-Lock { if ($script:lock) { $script:lock.Dispose(); $script:lock = $null; Remove-Item -LiteralPath $lockPath -Force -ErrorAction SilentlyContinue } }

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
if (-not $tt.Count) { Stop-Kit 1 'tools/dev/code_tree.py: no code tree hash' }
$tree = $tt[0]; $headTree = if ($sameTree) { $tree } else { $tt[1] }
$tree12 = $tree.Substring(0, 12)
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
}
Say ("kit: candidate {0} code tree {1}; {2} at {3} (tree {4}){5}; build {6}" -f $sha8, $tree12, $wtName, $head.Substring(0, 9),
    $headTree.Substring(0, 12), $(if ($dirty) { ' WITH UNCOMMITTED CHANGES' } else { '' }), $BuildDir)
$refuse = ''
if ($headTree -ne $tree) {
    $refuse = "build-dev holds another code tree ($($headTree.Substring(0, 12)), $wtName at $($head.Substring(0, 9))) than the candidate ($tree12). Get its outputs first: tools\dev\dev-build.ps1 -Ref $sha8 -Targets hookshot_coop,coop_server (or tools\dev\gate.ps1 -Ref $sha8 -Tier release), then run this again"
} elseif ($dirty) {
    $refuse = "$wtName has uncommitted changes: its outputs are not the candidate's. Commit or reset it, rebuild (tools\dev\dev-build.ps1), then run this again"
}
$dll = Join-Path $BuildDir 'hookshot\hookshot_coop.dll'
$srv = Join-Path $BuildDir 'server\coop_server.exe'
if (-not $refuse -and -not ((Test-Path -LiteralPath $dll) -and (Test-Path -LiteralPath $srv))) {
    $refuse = "$BuildDir has no hookshot\hookshot_coop.dll + server\coop_server.exe: tools\dev\dev-build.ps1 -Ref $sha8 -Targets hookshot_coop,coop_server"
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
    [IO.File]::WriteAllText($chk, ($bn -replace '(?m)(: RERUN_CMAKE) [^|]*?cmake\.verify_globs \|', '$1 |'))
    $dry = @(& $Ninja -C $BuildDir -f '.kit-check.ninja' -n build.ninja hookshot_coop coop_server 2>&1 | ForEach-Object { "$_" })
    $dryRc = $LASTEXITCODE
    Remove-Item -LiteralPath $chk -Force -ErrorAction SilentlyContinue
    $work = @($dry | Where-Object { $_ -match '^\[\d+/\d+\] ' -and $_ -notmatch 'co-op version' })
    if ($dryRc) { $refuse = "ninja -n in $BuildDir failed: $(($dry | Select-Object -Last 3) -join ' | ')" }
    elseif ($work.Count) {
        $refuse = "build-dev's outputs are older than $wtName's sources ($($work.Count) steps to run, first: $($work[0])): tools\dev\dev-build.ps1 -Targets hookshot_coop,coop_server, then run this again"
    }
    Say ("kit: ninja -n: {0} steps besides the version step (outputs current: {1})" -f $work.Count, $(if ($work.Count -or $dryRc) { 'NO' } else { 'yes' }))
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
if (-not $NoLinux) {
    if ($LinuxRun) { $art = [pscustomobject]@{ run = $LinuxRun; created = '?'; branch = '?' } }
    else {
        $raw = (& $Gh api "repos/$GhRepo/actions/artifacts?name=$artName&per_page=20" 2>&1) -join $NL
        if ($LASTEXITCODE) { $artWhy = "gh api failed: $((($raw -split $NL) | Select-Object -First 2) -join ' ')" }
        else {
            $a = @(($raw | ConvertFrom-Json).artifacts | Where-Object { -not $_.expired } | Sort-Object created_at -Descending)
            if ($a.Count) { $art = [pscustomobject]@{ run = [string]$a[0].workflow_run.id; created = $a[0].created_at; branch = $a[0].workflow_run.head_branch } }
            else { $artWhy = "no artifact $($artName.Substring(0, 30))... on $GhRepo (none built for this code tree, or expired after 14 days)" }
        }
    }
}

# ---------- the plan ----------
$srcMode = if ($head -eq $full) { "$wtName itself (at the candidate)" } else { "a temporary worktree at $sha8 (same code tree as $wtName)" }
Say "PLAN kit $release of $sha8 (code tree $tree12) -> $OutRoot"
Say ("  windows: {0} ({1}) + {2}; version '{3}'{4}; make_kit_hookshot.ps1 from {5}" -f $dll, $(if (Test-Path -LiteralPath $dll) { (Get-Item $dll).LastWriteTime.ToString('yyyy-MM-dd HH:mm') } else { 'missing' }), (Split-Path -Leaf $srv), $verBuilt,
    $(if ($Tag) { " -> stamped '$Tag'" } else { ' (as built)' }), $srcMode)
if ($NoLinux) { Say '  linux:   skipped (-NoLinux)' }
elseif ($art) { Say ("  linux:   artifact of run {0} ({1}, {2}) -> make_kit_linux.sh in WSL{3}" -f $art.run, $art.branch, $art.created, $(if ($Tag) { "; stamped '$Tag'" } else { '' })) }
else { Say "  linux:   NONE: $artWhy" }
Say ("  builders: {0}" -f $(if ($Builders) { $Builders } else { 'none (a kit without the Squadala builder list)' }))
Say '  compiles: none (no ninja build, no cl.exe; the kit scripts only copy, stamp and zip)'
$exitPlan = if ($refuse) { 2 } elseif (-not $NoLinux -and -not $art) { 3 } else { 0 }
if ($WhatIf) {
    Drop-Lock
    Say ("KIT PLAN {0} tree={1} release={2} exit={3} total={4:N1}s (-WhatIf: nothing made)" -f $sha8, $tree12, $release, $exitPlan, $sw.Elapsed.TotalSeconds)
    exit $exitPlan
}
if ($exitPlan -eq 3) { Drop-Lock; Stop-Kit 3 "no Linux module for code tree $tree12 ($artWhy). Run the Build on a branch at the candidate (linux-longshot uploads $($artName.Substring(0, 30))...), give -LinuxRun <id>, or -NoLinux" }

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

if (-not $NoLinux) {
    New-Item -ItemType Directory -Force $linBin | Out-Null
    $dl = (& $Gh run download $art.run -R $GhRepo -n $artName -D $linBin 2>&1) -join ' '
    if ($LASTEXITCODE) { Stop-Kit 3 "gh run download $($art.run) -n $($artName.Substring(0, 30))... failed: $dl" }
    foreach ($n in 'hookshot_coop.so', 'coop_server', 'SHA256SUMS') { if (-not (Test-Path -LiteralPath (Join-Path $linBin $n))) { Stop-Kit 3 "the artifact of run $($art.run) has no $n" } }
    foreach ($l in Get-Content -LiteralPath (Join-Path $linBin 'SHA256SUMS')) {
        if ($l -match '^([0-9a-f]{64})\s+\*?(\S+)$' -and (Get-Sha (Join-Path $linBin $Matches[2])) -ne $Matches[1]) { Stop-Kit 4 "$($Matches[2]) differs from the artifact's SHA256SUMS" }
    }
    Say ("kit: Linux binaries of run {0}, SHA256SUMS ok ({1:N1}s)" -f $art.run, $sw.Elapsed.TotalSeconds)
}
$verLinux = if ($NoLinux) { '' } else { Read-Slot (Join-Path $linBin 'hookshot_coop.so') }
if ($Tag) {
    $files = @($sDll, $sSrv) + $(if ($NoLinux) { @() } else { @((Join-Path $linBin 'hookshot_coop.so'), (Join-Path $linBin 'coop_server')) })
    foreach ($f in $files) {
        $o = (& $Python -B $slotPy stamp $f $Tag 2>&1) -join ' '
        if ($LASTEXITCODE) { Stop-Kit 4 "stamping $f failed: $o" }
    }
    Say "kit: version text stamped '$Tag' in $($files.Count) binaries (no compile)"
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
$rcWin = 0; $rcLin = 0
try {
    $mk = Join-Path $src 'tools\release\make_kit_hookshot.ps1'
    $mkArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $mk, '-Release', $release, '-BuildDir', $BuildDir,
                '-HookshotDll', $sDll, '-ServerExe', $sSrv, '-OutRoot', $OutRoot)
    if ($Builders) { $mkArgs += @('-Builders', $Builders) }
    $winLog = Join-Path $OutRoot 'make_kit_hookshot.log'
    & powershell @mkArgs *> $winLog
    $rcWin = $LASTEXITCODE
    Say ("kit: make_kit_hookshot.ps1 exit {0} ({1:N1}s, log {2})" -f $rcWin, $sw.Elapsed.TotalSeconds, (Split-Path -Leaf $winLog))
    if ($rcWin) { Get-Content $winLog -Tail 15 | ForEach-Object { Say "  $_" } }

    # ---------- the Linux kit: make_kit_linux.sh of the candidate (git archive) in WSL ----------
    if (-not $rcWin -and -not $NoLinux) {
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
        [IO.File]::WriteAllLines((Join-Path $lic 'CMakeCache.txt'), [string[]]$licLines)
        $sh = Join-Path $OutRoot 'linux-kit.sh'
        [IO.File]::WriteAllText($sh, ((@(
            'set -euo pipefail',
            'tarf=$1 bin=$2 lic=$3 rel=$4 commit=$5 dest=$6 builders=${7:-}',
            't=$(mktemp -d)',
            'trap ''rm -rf "$t"'' EXIT',
            'mkdir "$t/src" "$t/bin"',
            'tar -xf "$tarf" -C "$t/src"',
            'install -m 755 "$bin/hookshot_coop.so" "$bin/coop_server" "$t/bin/"',
            'args=(--module "$t/bin/hookshot_coop.so" --server "$t/bin/coop_server" --licenses "$lic" --release "$rel" --out "$t/out" --commit "$commit")',
            'if [[ -n $builders ]]; then args+=(--builders "$builders"); fi',
            'bash "$t/src/tools/release/make_kit_linux.sh" "${args[@]}"',
            'cp "$t/out"/Squadala-*-linux.zip "$t/out"/Squadala-*-linux*.sha256 "$dest/"') -join $NL) + $NL))
        $wa = @()
        if ($Distro) { $wa += @('-d', $Distro) }
        $wa += @('-e', 'bash', (ConvertTo-Wsl $sh), (ConvertTo-Wsl $tar), (ConvertTo-Wsl $linBin), (ConvertTo-Wsl $lic), $release, $full, (ConvertTo-Wsl $OutRoot))
        if ($Builders) { $wa += (ConvertTo-Wsl $Builders) }
        $linLog = Join-Path $OutRoot 'make_kit_linux.log'
        & wsl.exe @wa *> $linLog
        $rcLin = $LASTEXITCODE
        Say ("kit: make_kit_linux.sh (WSL) exit {0} ({1:N1}s, log {2})" -f $rcLin, $sw.Elapsed.TotalSeconds, (Split-Path -Leaf $linLog))
        if ($rcLin) { Get-Content $linLog -Tail 15 | ForEach-Object { Say "  $_" } }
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
}
if (-not $NoLinux) {
    $j.linux = [ordered]@{ run = $art.run; artifact = $artName; zip = $li[0]; zip_sha256 = $li[1]
        hookshot_coop_so = (Get-Sha (Join-Path $linBin 'hookshot_coop.so')); coop_server = (Get-Sha (Join-Path $linBin 'coop_server')); exit = $rcLin }
}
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
Say $end
[IO.File]::WriteAllLines((Join-Path $OutRoot 'kit.log'), [string[]]$log)
if ($rcWin -or $rcLin -or -not $wi[0] -or (-not $NoLinux -and -not $li[0])) { exit 4 }
exit 0
