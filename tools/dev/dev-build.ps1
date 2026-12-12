# tools/dev/dev-build.ps1: the one way to configure, build and test a worktree on this PC (design-dev-speed 3.1).
#
# Standing folders (never deleted by disk-gc, listed in coord DISK-KEEP.txt):
#   <OOT REMAKE>\wt-dev      git worktree of the integration head (detached; -Ref moves it)
#   <OOT REMAKE>\build-dev   Ninja, Release, tests on
#   <OOT REMAKE>\sccache-dev local compiler cache shared by every worktree on the PC
#
# Any other worktree: -Worktree <path> [-BuildDir <path>] (default build dir = <OOT REMAKE>\build-<worktree name minus wt->).
# Every compile goes through sccache. Paths are made relative to the worktree and build dir (SCCACHE_BASEDIRS),
# so a NEW worktree compiles only the files no worktree has compiled before.
# Hence no compile definition may hold an absolute path: it hashes the same in every worktree, and the object served
# would carry the first worktree's path (tools/tests/test_no_baked_paths.py; tests/coop_test_paths.cpp reads them at run time).
#
# Examples
#   tools\dev\dev-build.ps1 -Ref origin/release-0140                 # move wt-dev, incremental build of everything
#   tools\dev\dev-build.ps1 -Targets hookshot_coop,coop_server       # module + server only
#   tools\dev\dev-build.ps1 -Test                                    # build + ctest -j 8
#   tools\dev\dev-build.ps1 -Worktree ..\wt-fix-x -Test               # a fixer's worktree, own build dir, shared cache
# -Jobs: build jobs when given (else ninja's default). -TestJobs: ctest -j, default min(8, -Jobs or logical CPUs):
# 32 test processes per gate, several gates at once, exhausts the desktop heap (0xc0000142 popups).
# Prints one line at the end: DEV-BUILD <worktree> <sha> build=<s>s test=<s>s total=<s>s sccache=<hits>/<requests>
# Exit: 0 ok, 1 usage/worktree, 2 configure, 3 build, 4 test, 5 lock busy.
param(
    [string]$Ref = '',
    [string]$Worktree = '',
    [string]$BuildDir = '',
    [string[]]$Targets = @(),
    [switch]$Test,
    [int]$Jobs = 0,
    [int]$TestJobs = 0,
    [string]$TestArgs = '',
    [switch]$Reconfigure,
    [switch]$Quiet,
    [int]$LockWaitSec = 1800
)
$ErrorActionPreference = 'Continue'   # native tools write to stderr; every step checks its exit code
$sw = [Diagnostics.Stopwatch]::StartNew()
$repoTop = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$Root = Split-Path -Parent $repoTop                       # ...\OOT REMAKE
$mainRepo = Join-Path $Root 'oot-remake-multiplayer'
if (-not $Worktree) { $Worktree = Join-Path $Root 'wt-dev' }
$Worktree = [IO.Path]::GetFullPath($Worktree)
$wtName = Split-Path -Leaf $Worktree
if (-not $BuildDir) { $BuildDir = Join-Path $Root ('build-' + ($wtName -replace '^wt-', '')) }
$BuildDir = [IO.Path]::GetFullPath($BuildDir)
$Targets = @($Targets | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })   # -File passes 'a,b' as one string
$buildJobs = $Jobs
if ($Jobs -le 0) { $Jobs = [Environment]::ProcessorCount }
if ($TestJobs -le 0) { $TestJobs = [Math]::Min(8, $Jobs) }
function Say($t) { if (-not $Quiet) { Write-Host $t } }

# ---------- worktree ----------
if (-not (Test-Path -LiteralPath (Join-Path $Worktree '.git'))) {
    if (-not $Ref) { Write-Host "dev-build: $Worktree is not a worktree; give -Ref to create it"; exit 1 }
    & git -C $mainRepo fetch -q origin 2>$null
    & git -C $mainRepo worktree add -q --detach $Worktree $Ref
    if ($LASTEXITCODE) { Write-Host "dev-build: git worktree add $Ref failed"; exit 1 }
} elseif ($Ref) {
    $dirty = & git -C $Worktree status --porcelain --untracked-files=no
    if ($dirty) { Write-Host "dev-build: $Worktree has uncommitted changes; not moving it to $Ref"; exit 1 }
    & git -C $Worktree fetch -q origin 2>$null
    & git -C $Worktree checkout -q --detach $Ref
    if ($LASTEXITCODE) { Write-Host "dev-build: checkout $Ref failed"; exit 1 }
}
$sha = (& git -C $Worktree rev-parse --short=9 HEAD).Trim()

# ---------- lock (one build per build dir; disk-gc pauses its gated classes while a build-*.lock exists) ----------
$lockPath = Join-Path $Root ("build-dev-" + ($wtName -replace '[^A-Za-z0-9_.-]', '_') + '.lock')
$scStarted = $false; $lock = $null; $deadline = (Get-Date).AddSeconds($LockWaitSec)
while (-not $lock) {
    try { $lock = [IO.File]::Open($lockPath, 'OpenOrCreate', 'ReadWrite', 'None') }
    catch { if ((Get-Date) -gt $deadline) { Write-Host "dev-build: $lockPath busy for $LockWaitSec s"; exit 5 }; Start-Sleep -Milliseconds 500 }
}
try {
    $w = New-Object IO.StreamWriter($lock); $w.Write("pid $PID $sha $(Get-Date -Format o)"); $w.Flush()

    # ---------- MSVC environment (vcvars64 once, cached for 7 days next to the cache) ----------
    $cacheDir = Join-Path $Root 'sccache-dev'
    New-Item -ItemType Directory -Force $cacheDir | Out-Null
    $envFile = Join-Path $cacheDir 'vcvars64.env'
    if (-not (Test-Path $envFile) -or ((Get-Date) - (Get-Item $envFile).LastWriteTime).TotalDays -gt 7) {
        $vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        $bat = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
        $tmpBat = Join-Path $cacheDir 'vcvars-dump.bat'
        Set-Content -Encoding ascii $tmpBat "@call `"$bat`" >nul`r`n@set"
        & cmd /c $tmpBat | Set-Content -Encoding utf8 $envFile
    }
    foreach ($l in Get-Content $envFile) { $i = $l.IndexOf('='); if ($i -gt 0) { [Environment]::SetEnvironmentVariable($l.Substring(0, $i), $l.Substring($i + 1), 'Process') } }

    # ---------- sccache: one local cache, paths relative to this worktree + build dir ----------
    $sc = (Get-Command sccache -ErrorAction SilentlyContinue).Source
    if (-not $sc) { $sc = @(Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages\Mozilla.sccache*\*\sccache.exe" -ErrorAction SilentlyContinue)[0].FullName }
    if (-not $sc) { Write-Host 'dev-build: sccache missing (winget install --id Mozilla.sccache -e)'; exit 1 }
    $env:SCCACHE_DIR = $cacheDir
    $env:SCCACHE_CACHE_SIZE = '40G'
    $env:SCCACHE_BASEDIRS = "$Worktree;$BuildDir"
    # The server reads its config at start: one server per worktree (own port), all on the same cache folder.
    $h = 0; foreach ($c in $Worktree.ToLowerInvariant().ToCharArray()) { $h = ($h * 31 + [int]$c) % 2000 }
    $env:SCCACHE_SERVER_PORT = [string](42260 + $h)
    $env:SCCACHE_IDLE_TIMEOUT = '3600'
    # No direct mode (12-10, ntr-p1-frame-2): with SCCACHE_BASEDIRS it served another worktree's object for a source
    # whose header differed there (client.cpp / race.cpp built against wt-ocarina-songs-p1's messages.hpp: link
    # errors on coop::protocol's variant). The preprocessed-output key sees every header's real content.
    $env:SCCACHE_DIRECT = 'false'
    # A server indexes the cache folder when it starts and does not see entries other servers write later (12-10: a
    # server left running missed every entry a newer worktree build wrote). So each run starts a fresh server and stops it.
    & $sc --stop-server *> $null
    & $sc --start-server *> $null
    & $sc --zero-stats *> $null
    $scStarted = $true

    # ---------- dependency sources: one shared copy per pinned commit (same absolute path in every build, so cached) ----------
    $depsRoot = Join-Path $Root 'dev-deps'
    $depArgs = @(); $depKeys = @()
    $declFiles = @(Get-ChildItem (Join-Path $Worktree 'cmake') -Filter *.cmake -ErrorAction SilentlyContinue) + @(Get-Item (Join-Path $Worktree 'hookshot\CMakeLists.txt') -ErrorAction SilentlyContinue)
    foreach ($f in $declFiles) {
        $txt = Get-Content -Raw $f.FullName
        foreach ($m in [regex]::Matches($txt, '(?s)FetchContent_Declare\(\s*(\w+)\s+GIT_REPOSITORY\s+(\S+)\s+GIT_TAG\s+([0-9a-f]{40})')) {
            $name = $m.Groups[1].Value; $url = $m.Groups[2].Value; $tag = $m.Groups[3].Value
            $dst = Join-Path $depsRoot ("$name-" + $tag.Substring(0, 12))
            if (-not (Test-Path (Join-Path $dst '.dev-deps-ok'))) {
                if (Test-Path $dst) { Remove-Item -Recurse -Force $dst }
                New-Item -ItemType Directory -Force $dst | Out-Null
                & git -C $dst init -q; & git -C $dst fetch -q --depth 1 $url $tag; & git -C $dst checkout -q FETCH_HEAD
                if ($LASTEXITCODE) { Write-Host "dev-build: fetch of $name $tag failed"; exit 2 }
                Set-Content (Join-Path $dst '.dev-deps-ok') $tag
            }
            $depArgs += "-DFETCHCONTENT_SOURCE_DIR_$($name.ToUpper())=$($dst -replace '\\', '/')"
            $depKeys += "$name=$tag"
        }
    }
    $depStamp = Join-Path $BuildDir 'dev-deps.txt'
    $depText = ($depKeys | Sort-Object) -join "`n"
    $depsChanged = -not (Test-Path $depStamp) -or ((Get-Content -Raw $depStamp).Trim() -ne $depText.Trim())

    # ---------- configure (new build dir, changed dependency pins, or -Reconfigure) ----------
    $cfgLog = "$BuildDir-cfg.log"
    if ($Reconfigure -or $depsChanged -or -not (Test-Path (Join-Path $BuildDir 'build.ninja'))) {
        $scF = $sc -replace '\\', '/'
        $cm = @('-S', $Worktree, '-B', $BuildDir, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DCOOP_BUILD_TESTS=ON',
                "-DCMAKE_C_COMPILER_LAUNCHER=$scF", "-DCMAKE_CXX_COMPILER_LAUNCHER=$scF") + $depArgs
        $t0 = $sw.Elapsed.TotalSeconds
        & cmake @cm *> $cfgLog
        if ($LASTEXITCODE) { Write-Host "dev-build: configure failed, see $cfgLog"; exit 2 }
        Set-Content $depStamp $depText
        Say ("configure {0:N1} s" -f ($sw.Elapsed.TotalSeconds - $t0))
    }

    # ---------- build ----------
    $buildLog = "$BuildDir-build.log"
    $t0 = $sw.Elapsed.TotalSeconds
    $na = @('-C', $BuildDir) + $(if ($buildJobs -gt 0) { @('-j', $buildJobs) }) + $Targets
    & ninja @na *> $buildLog
    $buildRc = $LASTEXITCODE
    $buildS = $sw.Elapsed.TotalSeconds - $t0
    $st = (& $sc --show-stats --stats-format json 2>$null) -join '' | ConvertFrom-Json -ErrorAction SilentlyContinue
    $req = 0; $hit = 0
    if ($st) { $req = [int]$st.stats.compile_requests; foreach ($p in $st.stats.cache_hits.counts.PSObject.Properties) { $hit += [int]$p.Value } }
    if ($buildRc) { Get-Content $buildLog -Tail 30 | Write-Host; Write-Host "dev-build: build failed, see $buildLog"; exit 3 }
    Say ("build {0:N1} s (sccache hits {1}/{2})" -f $buildS, $hit, $req)

    # ---------- test ----------
    $testS = 0
    if ($Test) {
        $testLog = "$BuildDir-test.log"
        $t0 = $sw.Elapsed.TotalSeconds
        $ta = @('--test-dir', $BuildDir, '--output-on-failure', '--interactive-debug-mode', '0', '-j', $TestJobs) + @($TestArgs -split ' ' | Where-Object { $_ })
        # No Windows hard-error boxes (they take focus from the owner's game): ctest and every test exe inherit this process's
        # error mode, so an exe that cannot start (0xc0000142, a missing DLL) or crashes just returns its exit code.
        # 0x8003 = SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX
        $k32 = Add-Type -Name ErrMode -Namespace Coop -PassThru -MemberDefinition '[DllImport("kernel32.dll")] public static extern uint SetErrorMode(uint mode);'
        $prevMode = $k32::SetErrorMode(0x8003)
        [void]$k32::SetErrorMode($prevMode -bor 0x8003)
        # ctest does NOT hand this on to tests (they start with mode 0): --interactive-debug-mode 0 above gives them 0x0003.
        Say "ctest -j $TestJobs"
        & ctest @ta *> $testLog
        $testRc = $LASTEXITCODE
        $testS = $sw.Elapsed.TotalSeconds - $t0
        $sum = (Select-String -Path $testLog -Pattern 'tests passed' | Select-Object -Last 1).Line
        if ($testRc) { Get-Content $testLog -Tail 30 | Write-Host; Write-Host "dev-build: tests failed, see $testLog"; exit 4 }
        Say ("test {0:N1} s: {1}" -f $testS, $sum)
    }
    Write-Host ("DEV-BUILD {0} {1} build={2:N1}s test={3:N1}s total={4:N1}s sccache={5}/{6}" -f $wtName, $sha, $buildS, $testS, $sw.Elapsed.TotalSeconds, $hit, $req)
} finally {
    if ($scStarted) { & $sc --stop-server *> $null }
    if ($lock) { $lock.Dispose(); Remove-Item -LiteralPath $lockPath -Force -ErrorAction SilentlyContinue }
}
