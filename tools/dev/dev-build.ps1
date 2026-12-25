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
#   tools\dev\dev-build.ps1 -Test                                    # build + tools\dev\run_tests.py -j 8 (bs-1)
#   tools\dev\dev-build.ps1 -Worktree ..\wt-fix-x -Test               # a fixer's worktree, own build dir, shared cache
# -Test runs tools/dev/run_tests.py (doctest cases in shards balanced by time, the other ctest tests beside; -TestArgs
# '-tc <doctest wildcard>' replaces ctest's -R). COOP_CTEST_DISCOVER=1 = the old way: one ctest test per case, ctest.
# -Jobs: build jobs when given (else ninja's default). -TestJobs: test processes, default min(8, -Jobs or logical CPUs):
# 32 test processes per gate, several gates at once, exhausts the desktop heap (0xc0000142 popups).
# bs-5 (design-build-seconds-0144 3.5), each part off with -Legacy or COOP_DEV_BUILD_LEGACY=1 (exactly the old behaviour):
#   -Linker auto|lld|link (env COOP_DEV_LINKER): auto = lld-link (LLVM) for every build dir except <OOT REMAKE>\build-dev,
#     whose outputs go into kits (kit.ps1) and the owner's game (patch-owner.ps1): that one, CI and releases keep link.exe.
#   Warm sccache server: left running (idle 1200 s) and reused when its stamp (<build>-sccache.txt) matches, nothing is
#     configured, no cache-hit jobs are taken and HEAD is within 20 files of the sha it started at. A server does not see
#     entries other servers wrote after it started, so moves, new build dirs and cache-hit runs start a fresh one.
#   -HitJobs N (env COOP_DEV_HIT_JOBS, 0 = off): a CLEAN worktree whose tree was fully built before on this PC
#     (<sccache-dev>\built-trees.txt: tree, compiler, dependency pins) builds with N jobs when N > -Jobs: every compile is a
#     cache hit, which only preprocesses. Only with 20 GB + 2 GB per job of free commit (an evicted entry compiles for real).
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
    [int]$LockWaitSec = 1800,
    [ValidateSet('', 'auto', 'lld', 'link')][string]$Linker = '',
    [int]$HitJobs = -1,
    [switch]$Legacy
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
if ($env:COOP_DEV_BUILD_LEGACY -eq '1') { $Legacy = $true }
if (-not $Linker) { $Linker = if ($env:COOP_DEV_LINKER -in @('auto', 'lld', 'link')) { $env:COOP_DEV_LINKER } else { 'auto' } }
if ($HitJobs -lt 0) { $HitJobs = if ($env:COOP_DEV_HIT_JOBS -match '^\d+$') { [int]$env:COOP_DEV_HIT_JOBS } else { 16 } }
if ($Legacy) { $Linker = 'link'; $HitJobs = 0 }
if ($Linker -eq 'auto') { $Linker = if ($BuildDir -ieq (Join-Path $Root 'build-dev')) { 'link' } else { 'lld' } }
. (Join-Path $PSScriptRoot 'linker.ps1')
$lld = ''
if ($Linker -eq 'lld') {
    $lld = @((Join-Path $env:ProgramFiles 'LLVM\bin\lld-link.exe'), (Get-Command lld-link.exe -ErrorAction SilentlyContinue).Source) |
        Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -First 1
    if (-not $lld) { Say 'dev-build: lld-link not found (winget install LLVM.LLVM); linking with link.exe'; $Linker = 'link' }
}
function Test-Port([int]$p) {
    $c = New-Object Net.Sockets.TcpClient
    try { $a = $c.BeginConnect('127.0.0.1', $p, $null, $null); return ($a.AsyncWaitHandle.WaitOne(300) -and $c.Connected) } catch { return $false } finally { $c.Close() }
}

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
$fullSha = (& git -C $Worktree rev-parse HEAD).Trim()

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
    foreach ($l in [IO.File]::ReadAllLines($envFile)) { $i = $l.IndexOf('='); if ($i -gt 0) { [Environment]::SetEnvironmentVariable($l.Substring(0, $i), $l.Substring($i + 1), 'Process') } }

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
    # One ctest test per doctest PROGRAM (bs-1): no 21 s listing script after a test relink; tools/dev/run_tests.py
    # runs the cases in balanced shards. Undo: COOP_CTEST_DISCOVER=1 (one ctest test per case, plain ctest, as before).
    # In the stamp, so a build dir made with the other setting configures again once.
    $discover = if ($env:COOP_CTEST_DISCOVER -eq '1') { 'ON' } else { 'OFF' }
    $depArgs += "-DCOOP_CTEST_DISCOVER=$discover"
    $depKeys += "ctest_discover=$discover"
    $depStamp = Join-Path $BuildDir 'dev-deps.txt'
    $depText = ($depKeys | Sort-Object) -join "`n"
    $depsChanged = -not (Test-Path $depStamp) -or ((Get-Content -Raw $depStamp).Trim() -ne $depText.Trim())

    # ---------- linker stamp: a build dir that changes linker configures again (link keeps the old stamp text) ----------
    $cacheLinker = (@(Get-Content -LiteralPath (Join-Path $BuildDir 'CMakeCache.txt') -ErrorAction SilentlyContinue) -match '^CMAKE_LINKER:' | Select-Object -First 1)
    $msvcLink = Join-Path $env:VCToolsInstallDir 'bin\Hostx64\x64\link.exe'
    $linkerStale = Test-BuildLinkerStale $BuildDir ($Linker -eq 'lld')
    $linkerArg = @()
    if ($Linker -eq 'lld') { $linkerArg = @("-DCMAKE_LINKER:FILEPATH=$($lld -replace '\\', '/')") }
    elseif ($linkerStale -or $cacheLinker -match 'lld-link') { $linkerArg = @("-DCMAKE_LINKER:FILEPATH=$($msvcLink -replace '\\', '/')") }
    $needCfg = $Reconfigure -or $depsChanged -or $linkerStale -or -not (Test-Path (Join-Path $BuildDir 'build.ninja')) -or
        (($Linker -eq 'lld') -ne [bool]($cacheLinker -match 'lld-link'))

    # ---------- cache-hit jobs: a clean worktree whose tree was fully built before on this PC ----------
    $treesFile = Join-Path $cacheDir 'built-trees.txt'
    $clean = (-not $Legacy) -and -not (& git -C $Worktree status --porcelain --untracked-files=no)
    $hitKey = if ($clean) { "$((& git -C $Worktree rev-parse 'HEAD^{tree}').Trim())|$env:VCToolsVersion|$(($depKeys | Sort-Object) -join ',')" } else { '' }
    $hitRun = $false
    if ($HitJobs -gt 0 -and $buildJobs -gt 0 -and $HitJobs -gt $buildJobs -and $clean -and (Test-Path $treesFile) -and
        (Select-String -LiteralPath $treesFile -SimpleMatch -Pattern $hitKey -Quiet)) {
        # an entry evicted from the 40 GB cache compiles for real: keep 20 GB free commit + 2 GB per job (memory rule)
        $freeGb = [int]((Get-CimInstance Win32_OperatingSystem -ErrorAction SilentlyContinue).FreeVirtualMemory / 1MB)
        if ($freeGb -ge 20 + 2 * $HitJobs) {
            Say "jobs $buildJobs -> $HitJobs (this tree was built before on this PC: every compile is a cache hit)"
            $buildJobs = $HitJobs; $hitRun = $true
        } else { Say "jobs stay $buildJobs (free commit $freeGb GB, $HitJobs cache-hit jobs want $(20 + 2 * $HitJobs) GB)" }
    }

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
    $env:SCCACHE_IDLE_TIMEOUT = $(if ($Legacy) { '3600' } else { '1200' })
    # No direct mode (12-10, ntr-p1-frame-2): with SCCACHE_BASEDIRS it served another worktree's object for a source
    # whose header differed there (client.cpp / race.cpp built against wt-ocarina-songs-p1's messages.hpp: link
    # errors on coop::protocol's variant). The preprocessed-output key sees every header's real content.
    $env:SCCACHE_DIRECT = 'false'
    # A server indexes the cache folder when it starts and does not see entries other servers write later (12-10: a
    # server left running missed every entry a newer worktree build wrote). So a run that may need other worktrees' entries
    # (configure, cache-hit jobs, a move of more than 20 files) starts a fresh server; -Legacy always does and stops it.
    $scStamp = "$BuildDir-sccache.txt"
    $scKey = "$sc|$cacheDir|$env:SCCACHE_SERVER_PORT|$env:SCCACHE_BASEDIRS|direct=$env:SCCACHE_DIRECT|idle=$env:SCCACHE_IDLE_TIMEOUT"
    $warm = $false
    if (-not $Legacy -and -not $needCfg -and -not $hitRun -and (Test-Path -LiteralPath $scStamp)) {
        $s = @(Get-Content -LiteralPath $scStamp -ErrorAction SilentlyContinue)
        if ($s.Count -ge 2 -and $s[0] -eq $scKey) {
            $near = $s[1] -eq $fullSha
            if (-not $near) { $d = @(& git -C $Worktree diff --name-only $s[1] HEAD 2>$null); $near = ($LASTEXITCODE -eq 0) -and $d.Count -le 20 }
            $warm = $near -and (Test-Port ([int]$env:SCCACHE_SERVER_PORT))
        }
    }
    if ($warm) { Say 'sccache: warm server reused' }
    else {
        & $sc --stop-server *> $null
        & $sc --start-server *> $null
        if (-not $Legacy) { Set-Content -LiteralPath $scStamp @($scKey, $fullSha) } else { Remove-Item -LiteralPath $scStamp -Force -ErrorAction SilentlyContinue }
    }
    & $sc --zero-stats *> $null
    $scStarted = $Legacy

    # ---------- configure (new build dir, changed dependency pins, or -Reconfigure) ----------
    $cfgLog = "$BuildDir-cfg.log"
    if ($needCfg) {
        $scF = $sc -replace '\\', '/'
        $cm = @('-S', $Worktree, '-B', $BuildDir, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DCOOP_BUILD_TESTS=ON',
                "-DCMAKE_C_COMPILER_LAUNCHER=$scF", "-DCMAKE_CXX_COMPILER_LAUNCHER=$scF") + $linkerArg + $depArgs
        $t0 = $sw.Elapsed.TotalSeconds
        if ($linkerStale) { Set-BuildLinker $BuildDir $(if ($Linker -eq 'lld') { $lld } else { $msvcLink }) }
        & cmake @cm *> $cfgLog
        if ($LASTEXITCODE) { Write-Host "dev-build: configure failed, see $cfgLog"; exit 2 }
        Set-Content $depStamp $depText
        Say ("configure {0:N1} s (linker {1})" -f ($sw.Elapsed.TotalSeconds - $t0), $Linker)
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
    if (-not $Legacy -and $clean -and $Targets.Count -eq 0 -and -not $hitRun) {   # remember a fully built clean tree (cache-hit jobs)
        try {
            $known = @(Get-Content -LiteralPath $treesFile -ErrorAction SilentlyContinue)
            if ($known -notcontains $hitKey) {
                $known = @($known + $hitKey | Select-Object -Last 1000)
                Set-Content -LiteralPath $treesFile $known
            }
        } catch { }
    }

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
        $py = Join-Path $Root 'tools-venv\Scripts\python.exe'
        $runner = Join-Path $Worktree 'tools\dev\run_tests.py'
        if ($discover -eq 'OFF' -and (Test-Path $py) -and (Test-Path $runner)) {
            # (no python: ctest still runs each doctest program whole, in one process)
            $ra = @('-B', $runner, '--build-dir', $BuildDir, '--jobs', $TestJobs) + @($TestArgs -split ' ' | Where-Object { $_ })
            Say "run_tests.py --jobs $TestJobs"
            & $py @ra *> $testLog
        } else {
            Say "ctest -j $TestJobs"
            & ctest @ta *> $testLog
        }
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
