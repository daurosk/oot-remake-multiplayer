# tools/dev/tests/kit_test.ps1: tools/dev/kit.ps1's refusals and its stamping, on a fake repo, build dir, ninja and gh
# (no compiler, no network, no kit made). Row dev-speed-11.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\dev\tests\kit_test.ps1
# Exit 0 = every case passed.
$ErrorActionPreference = 'Stop'
$kit = (Resolve-Path (Join-Path $PSScriptRoot '..\kit.ps1')).Path
$slotPy = (Resolve-Path (Join-Path $PSScriptRoot '..\version_slot.py')).Path
$root = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $kit)))
$py = Join-Path $root 'tools-venv\Scripts\python.exe'; if (-not (Test-Path $py)) { $py = 'python' }
$t = Join-Path ([IO.Path]::GetTempPath()) ("kit-test-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$repo = Join-Path $t ('wt-kittest-' + (Split-Path -Leaf $t).Substring(9));   # (a name of its own: build-dev's lock is named for it, and two runs at once must not share it)
 $build = Join-Path $t 'build'; $out = Join-Path $t 'out'
$fail = New-Object System.Collections.Generic.List[string]
$CRLF = [string][char]13 + [char]10
$env:SQUADALA_KIT_CACHE = Join-Path $t 'cache'   # (row bs-9: the kit cache of this test only)
function Check([string]$name, [bool]$ok, [string]$detail = '') { if ($ok) { Write-Host "ok   $name" } else { Write-Host "FAIL $name $detail"; $fail.Add($name) } }
function Invoke-RepoGit { & git.exe -C $repo @args 2>&1 | Out-Null; if ($LASTEXITCODE) { throw "git $args failed" } }
function Slot([string]$text) {   # a fake binary with a co-op version slot (coop/version.hpp)
    $b = New-Object byte[] 600
    $s = [Text.Encoding]::ASCII.GetBytes('@@COOP-VERSION-SLOT@@' + $text)
    [Array]::Copy($s, 0, $b, 200, $s.Length)
    # a PE header, linked by link.exe 14.44 (kit.ps1 reads it): MZ, e_lfanew = 64, PE, major, minor
    $b[0] = 0x4D; $b[1] = 0x5A; $b[60] = 64; $b[64] = 0x50; $b[65] = 0x45; $b[90] = 14; $b[91] = 44
    return , $b
}
function Write-Cmd([string]$path, [string[]]$lines) { [IO.File]::WriteAllText($path, ((@('@echo off') + $lines) -join $CRLF) + $CRLF) }
# (the kits are Longshot 4 only, design-longshot4-install I6: every run gets a stand-in builder list unless -NoBuilders)
function Run-Kit([string[]]$kitArgs, [switch]$NoBuilders) {
    if (-not $NoBuilders -and $kitArgs -notcontains '-Builders') { $kitArgs += @('-Builders', $fakeBuilders) }
    $o = & powershell -NoProfile -ExecutionPolicy Bypass -File $kit -Worktree $repo -BuildDir $build -OutRoot $out -Python $py @kitArgs 2>&1 | Out-String
    return @{ code = $LASTEXITCODE; out = $o }
}
try {
    New-Item -ItemType Directory -Force $repo, (Join-Path $build 'hookshot'), (Join-Path $build 'server') | Out-Null
    Invoke-RepoGit init -q
    Set-Content -LiteralPath (Join-Path $repo 'a.txt') '1'
    Invoke-RepoGit add a.txt; Invoke-RepoGit -c user.name=t -c user.email=t@example.invalid commit -q -m A
    $a = "$(& git -C $repo rev-parse HEAD)".Trim()
    Set-Content -LiteralPath (Join-Path $repo 'a.txt') '2'
    Invoke-RepoGit -c user.name=t -c user.email=t@example.invalid commit -q -a -m B
    $b = "$(& git -C $repo rev-parse HEAD)".Trim()
    Invoke-RepoGit checkout -q --detach $a
    [IO.File]::WriteAllBytes((Join-Path $build 'hookshot\hookshot_coop.dll'), (Slot 'v1.0.0-1-gabc'))
    [IO.File]::WriteAllBytes((Join-Path $build 'server\coop_server.exe'), (Slot 'v1.0.0-1-gabc'))
    [IO.File]::WriteAllText((Join-Path $build 'build.ninja'), 'rule x' + $CRLF + '  command = x' + $CRLF)
    [IO.File]::WriteAllText((Join-Path $build 'CMakeCache.txt'), '')
    $nOk = Join-Path $t 'ninja-ok.cmd'; Write-Cmd $nOk @('echo ninja: Entering directory', 'echo [0/1] co-op version (git describe)')
    $nOld = Join-Path $t 'ninja-old.cmd'; Write-Cmd $nOld @('echo [1/2] Building CXX object a.obj', 'echo [2/2] Linking CXX shared module hookshot_coop.dll')
    $fakeBuilders = Join-Path $t 'squadala-builders.json'; [IO.File]::WriteAllText($fakeBuilders, '{"v": 1}')
    $ghNone = Join-Path $t 'gh-none.ps1'; [IO.File]::WriteAllText($ghNone, 'Write-Output ''{"total_count":0,"artifacts":[]}''; exit 0')

    $r = Run-Kit @('-Candidate', $b, '-Ninja', $nOk, '-Gh', $ghNone)
    Check 'tree mismatch refused (exit 2, names dev-build.ps1)' ($r.code -eq 2 -and $r.out -match 'another code tree' -and $r.out -match 'dev-build\.ps1 -Ref') $r.out

    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOld, '-Gh', $ghNone)
    Check 'stale outputs refused (exit 2: ninja has work)' ($r.code -eq 2 -and $r.out -match 'older than' -and $r.out -match '2 steps') $r.out

    # CMake's version step as build.ninja has it: in the check copy it writes no version.cpp, else a dry run (no restat)
    # would read every finished build as stale
    $nGen = Join-Path $t 'ninja-gen.cmd'
    Write-Cmd $nGen @('findstr /R /C:"version\.cpp.*CUSTOM_COMMAND" "%~2\.kit-check.ninja" >nul && (echo [1/1] Building CXX object version.cpp.obj) || echo ninja: no work to do.')
    $gen = 'build coop\CMakeFiles\coop_version_text coop\coop_version\version.cpp | ${cmake_ninja_workdir}coop\CMakeFiles\coop_version_text ${cmake_ninja_workdir}coop\coop_version\version.cpp: CUSTOM_COMMAND'
    [IO.File]::WriteAllText((Join-Path $build 'build.ninja'), $gen + $CRLF)
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nGen, '-Gh', $ghNone, '-NoLinux', '-WhatIf')
    Check 'the version step alone does not make outputs stale' ($r.code -eq 0 -and $r.out -match 'outputs current: yes') $r.out

    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghNone, '-LinuxFrom', 'artifact')
    Check 'missing Linux artifact (exit 3, nothing made)' ($r.code -eq 3 -and $r.out -match 'no artifact hookshot-linux' -and -not (Test-Path $out)) $r.out

    $ghFork = Join-Path $t 'gh-fork.ps1'; [IO.File]::WriteAllText($ghFork, 'Write-Output ''{"artifacts":[{"expired":false,"created_at":"2026-01-02","workflow_run":{"id":7,"repository_id":1,"head_repository_id":2,"head_branch":"dev"}}]}''; exit 0')   # (.ps1: a .cmd cuts the URL at its &)
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghFork, '-WhatIf', '-LinuxFrom', 'artifact')
    Check 'a fork run''s artifact is never taken (exit 3)' ($r.code -eq 3 -and $r.out -match 'linux:   NONE: no artifact') $r.out
    $ghOwn = Join-Path $t 'gh-own.ps1'; [IO.File]::WriteAllText($ghOwn, 'Write-Output ''{"artifacts":[{"expired":false,"created_at":"2026-01-02","workflow_run":{"id":7,"repository_id":1,"head_repository_id":1,"head_branch":"dev"}}]}''; exit 0')
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghOwn, '-WhatIf')
    Check 'this repo''s own run''s artifact is taken (exit 0)' ($r.code -eq 0 -and $r.out -match 'artifact of run 7 ') $r.out

    foreach ($case in @(@('CMAKE_HOME_DIRECTORY:INTERNAL=C:/elsewhere', 'configured from', 'a build folder of another source folder'),
                        @('COOP_DEBUG_PANELS:BOOL=ON', 'COOP_DEBUG_PANELS', 'a build with the debug panels'),
                        @('CMAKE_LINKER:FILEPATH=C:/Program Files/LLVM/bin/lld-link.exe', 'lld-link', 'a build linked with lld-link'))) {
        [IO.File]::WriteAllText((Join-Path $build 'CMakeCache.txt'), $case[0] + $CRLF)
        $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghNone, '-NoLinux', '-WhatIf')
        Check "$($case[2]) refused (exit 2)" ($r.code -eq 2 -and $r.out -match $case[1]) $r.out
    }
    [IO.File]::WriteAllText((Join-Path $build 'CMakeCache.txt'), 'CMAKE_HOME_DIRECTORY:INTERNAL=' + ($repo -replace '\\', '/') + $CRLF)

    # the built file itself says who linked it, whatever CMakeCache names (a tree first built with lld)
    $dllPath = Join-Path $build 'hookshot\hookshot_coop.dll'; $srvPath = Join-Path $build 'server\coop_server.exe'
    $lldBin = Slot 'v1.0.0-1-gabc'; $lldBin[91] = 0
    foreach ($case in @(@($dllPath, $lldBin, 'linker 14\.0', 'a module linked by lld-link'),
                        @($srvPath, $lldBin, 'linker 14\.0', 'a server linked by lld-link'),
                        @($dllPath, (New-Object byte[] 600), 'not a PE file', 'a module that is no PE file'))) {
        [IO.File]::WriteAllBytes($case[0], $case[1])
        $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghNone, '-NoLinux', '-WhatIf')
        Check "$($case[3]) refused (exit 2)" ($r.code -eq 2 -and $r.out -match $case[2]) $r.out
        [IO.File]::WriteAllBytes($case[0], (Slot 'v1.0.0-1-gabc'))
    }

    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghNone, '-WhatIf', '-LinuxFrom', 'artifact')
    Check '-WhatIf prints the plan, exit as the run would (3)' ($r.code -eq 3 -and $r.out -match 'program: ' -and $r.out -match 'PLAN kit dev-' -and $r.out -match 'KIT PLAN' -and $r.out -match 'compiles: none' -and -not (Test-Path $out)) $r.out
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghNone, '-NoLinux', '-WhatIf') -NoBuilders
    Check 'no builder list: the plan says no kit (Longshot 4 only), exit 3' ($r.code -eq 3 -and $r.out -match 'builders: NONE: no kit') $r.out
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghNone, '-NoLinux') -NoBuilders
    Check 'no builder list: no kit made (exit 3, says why)' ($r.code -eq 3 -and $r.out -match 'the kits are Longshot 4 only') $r.out

    $r = Run-Kit @('-Candidate', $b, '-Ninja', $nOk, '-Gh', $ghNone, '-WhatIf')
    Check '-WhatIf on a refused candidate still prints the plan (exit 2)' ($r.code -eq 2 -and $r.out -match 'REFUSED' -and $r.out -match 'KIT PLAN') $r.out

    # ---------- row bs-9: where the Linux module comes from, the kit cache, the step times ----------
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghNone, '-WhatIf', '-KitDistro', 'kittest-none')
    Check 'no artifact, -LinuxFrom auto: built in WSL (plan exit 0, distro made first)' ($r.code -eq 0 -and $r.out -match 'linux:   built in WSL \(kittest-none, made first' -and $r.out -match 'TIMES code_tree=') $r.out
    $tree = "$(& $py -B -c 'import sys; sys.path.insert(0, sys.argv[1]); import code_tree as c; print(c.Tree(sys.argv[2], sys.argv[3]).code_tree())' (Split-Path -Parent $kit) $repo $a)".Trim()
    $mc = Join-Path $env:SQUADALA_KIT_CACHE "linux-module\$tree"
    New-Item -ItemType Directory -Force $mc | Out-Null
    [IO.File]::WriteAllBytes((Join-Path $mc 'hookshot_coop.so'), (Slot 'v1.0.0-1-gabc'))
    [IO.File]::WriteAllBytes((Join-Path $mc 'coop_server'), (Slot 'v1.0.0-1-gabd'))
    $sums = foreach ($n in 'hookshot_coop.so', 'coop_server') { (Get-FileHash -Algorithm SHA256 (Join-Path $mc $n)).Hash.ToLowerInvariant() + '  ' + $n }
    [IO.File]::WriteAllText((Join-Path $mc 'SHA256SUMS'), ($sums -join [char]10) + [char]10)
    [IO.File]::WriteAllText((Join-Path $mc 'SOURCE.txt'), 'built in WSL test' + [char]10 + 'recipe 0000' + [char]10)
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghOwn, '-WhatIf')
    Check 'a module built in WSL by another make_kit_linux_module.sh is not taken' ($r.code -eq 0 -and $r.out -match 'artifact of run 7 ' -and $r.out -notmatch 'kept for code tree') $r.out
    $modShSha = (Get-FileHash -Algorithm SHA256 (Join-Path (Split-Path -Parent $kit) '..\release\make_kit_linux_module.sh')).Hash.ToLowerInvariant()
    [IO.File]::WriteAllText((Join-Path $mc 'SOURCE.txt'), 'built in WSL test' + [char]10 + 'recipe ' + $modShSha + [char]10)
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghOwn, '-WhatIf')
    Check 'a module kept for the code tree is taken before the artifact' ($r.code -eq 0 -and $r.out -match 'linux:   kept for code tree') $r.out
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghOwn, '-WhatIf', '-NoCache')
    Check '-NoCache: the kept module is not taken (the artifact, as before)' ($r.code -eq 0 -and $r.out -match 'artifact of run 7 ' -and $r.out -match 'cache:   off') $r.out
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghOwn, '-WhatIf', '-LinuxFrom', 'artifact')
    Check '-LinuxFrom artifact: the kept module is not taken' ($r.code -eq 0 -and $r.out -match 'artifact of run 7 ') $r.out
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghNone, '-Tag', 'v1.2.3')
    $kj = if (Test-Path (Join-Path $out 'kit.json')) { Get-Content -Raw (Join-Path $out 'kit.json') | ConvertFrom-Json } else { $null }
    $lv = if (Test-Path (Join-Path $out 'bin\linux\hookshot_coop.so')) { "$(& $py -B $slotPy read (Join-Path $out 'bin\linux\hookshot_coop.so'))".Trim() } else { '' }
    $cv = "$(& $py -B $slotPy read (Join-Path $mc 'hookshot_coop.so'))".Trim()
    Check 'a run takes the kept module, stamps the copy, never the cache' ($r.code -eq 4 -and $r.out -match 'Linux binaries kept for code tree' -and $lv -eq 'v1.2.3' -and $cv -eq 'v1.0.0-1-gabc' -and $kj.linux.source -eq 'cache') "linux '$lv' cache '$cv' $($r.out)"
    Check 'step times in the log and kit.json' ($r.out -match 'TIMES code_tree=[0-9.]+s ninja_check=[0-9.]+s linux_lookup=[0-9.]+s stage_windows=[0-9.]+s linux_module_cache=[0-9.]+s stamp=' -and "$($kj.steps)" -match 'linux_module_cache=') $r.out
    $bad = Join-Path $env:SQUADALA_KIT_CACHE 'linux-module\bad'
    Copy-Item -LiteralPath $mc -Destination $bad -Recurse
    Add-Content -LiteralPath (Join-Path $mc 'coop_server') 'x'
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghNone, '-WhatIf', '-KitDistro', 'kittest-none')
    Check 'a kept module whose SHA256SUMS fails is not taken' ($r.code -eq 0 -and $r.out -match 'linux:   built in WSL' -and $r.out -notmatch 'kept for code tree') $r.out
    # an artifact's module is kept for its code tree (whole, with where it came from)
    Remove-Item -LiteralPath $mc -Recurse -Force
    $art = Join-Path $t 'art'; New-Item -ItemType Directory -Force $art | Out-Null
    Copy-Item -Path (Join-Path $bad '*') -Destination $art -Exclude 'SOURCE.txt'
    $ghDl = Join-Path $t 'gh-dl.ps1'
    [IO.File]::WriteAllText($ghDl, ('if ($args[0] -eq ''run'') { $d = $args[[array]::IndexOf($args, ''-D'') + 1]; New-Item -ItemType Directory -Force $d | Out-Null; Copy-Item -Path ''' + $art + '\*'' -Destination $d; exit 0 }' + $CRLF +
        'Write-Output ''{"artifacts":[{"expired":false,"created_at":"2026-01-02","workflow_run":{"id":7,"repository_id":1,"head_repository_id":1,"head_branch":"dev"}}]}''; exit 0'))
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghDl)
    Check 'an artifact''s module is kept for its code tree' ($r.code -eq 4 -and $r.out -match 'Linux binaries of run 7' -and (Test-Path (Join-Path $mc 'SHA256SUMS')) -and (Get-Content (Join-Path $mc 'SOURCE.txt') -Raw) -match '^of run 7') $r.out
    Remove-Item -LiteralPath $mc -Recurse -Force
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghDl, '-NoCache')
    Check '-NoCache: an artifact''s module is not kept' ($r.code -eq 4 -and $r.out -match 'Linux binaries of run 7' -and -not (Test-Path $mc)) $r.out

    $lockPath = Join-Path $root ('build-dev-' + (Split-Path -Leaf $repo) + '.lock')
    $held = [IO.File]::Open($lockPath, 'OpenOrCreate', 'ReadWrite', 'None')
    try { $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghNone) } finally { $held.Dispose(); Remove-Item -LiteralPath $lockPath -Force -ErrorAction SilentlyContinue }
    Check 'a build holding build-dev''s lock: exit 5' ($r.code -eq 5 -and $r.out -match 'a build runs') $r.out

    # -Tag: the staged copies are stamped, build-dev's files are not; make_kit_hookshot.ps1 is missing in the fake repo (exit 4)
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghNone, '-NoLinux', '-Tag', 'v1.2.3')
    $staged = Join-Path $out 'bin\windows\hookshot_coop.dll'
    $sv = if (Test-Path $staged) { "$(& $py -B $slotPy read $staged)".Trim() } else { '' }
    $bv = "$(& $py -B $slotPy read (Join-Path $build 'hookshot\hookshot_coop.dll'))".Trim()
    Check '-Tag stamps the staged dll, not build-dev''s' ($sv -eq 'v1.2.3' -and $bv -eq 'v1.0.0-1-gabc' -and $r.out -match "stamped 'v1.2.3' in 2 binaries") "staged '$sv' build '$bv' $($r.out)"
    Check 'a kit script failing: exit 4, kit.json written' ($r.code -eq 4 -and (Test-Path (Join-Path $out 'kit.json'))) $r.out

    # a re-run replaces its own folder; a folder that is not a kit.ps1 folder is never touched
    Remove-Item -LiteralPath (Join-Path $out 'kit.json') -Force
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghNone, '-NoLinux')
    Check 'an out folder without kit.json is not touched (exit 1)' ($r.code -eq 1 -and $r.out -match 'not touching it' -and (Test-Path $staged)) $r.out
    Remove-Item -LiteralPath $out -Recurse -Force

    $noSlot = Slot ''; [Array]::Clear($noSlot, 200, 100)
    [IO.File]::WriteAllBytes((Join-Path $build 'server\coop_server.exe'), $noSlot)
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghNone, '-NoLinux', '-Tag', 'v1.2.3')
    Check '-Tag on outputs without a version slot refused (exit 2)' ($r.code -eq 2 -and $r.out -match 'no co-op version slot') $r.out

    # make_kit_hookshot.ps1 reads the build's options (enemy forms) for a staged module too
    . (Join-Path (Split-Path -Parent (Split-Path -Parent $kit)) 'release\kit_pack.ps1')
    $stagedDll = Join-Path $out 'bin\windows\hookshot_coop.dll'
    Check 'a staged module takes -BuildDir''s CMakeCache' ((Find-KitBuildCache $stagedDll $build) -eq (Join-Path $build 'CMakeCache.txt'))
    Check 'a module in its build takes that build''s CMakeCache' ((Find-KitBuildCache (Join-Path $build 'hookshot\hookshot_coop.dll') $t) -eq (Join-Path $build 'CMakeCache.txt'))
    $shText = Join-Path $t 'licences.txt'
    Write-KitShellText $shText @('A:PATH=/mnt/c/a b', 'B:PATH=/mnt/c/b')
    Check 'the Linux kit''s licence CMakeCache has LF ends only' ([IO.File]::ReadAllText($shText) -ceq ("A:PATH=/mnt/c/a b" + [char]10 + "B:PATH=/mnt/c/b" + [char]10))

    # row bs-17: the line about the game program (tools/release/program_change.ps1)
    . (Join-Path (Split-Path -Parent (Split-Path -Parent $kit)) 'release\program_change.ps1')
    function List-Of([string]$name, [string]$win, [string]$lin) {
        $f = Join-Path $t $name
        [IO.File]::WriteAllText($f, "{`"platforms`":{`"windows-x64`":{`"full`":{`"sha256`":`"$win`"}},`"linux-x64`":{`"full`":{`"sha256`":`"$lin`"}}}}")
        return $f
    }
    $l1 = List-Of 'l1.json' 'aa' 'bb'
    $line = Get-ProgramChangeLine $repo 'v1.0.0' $b $l1 (List-Of 'l2.json' 'aa' 'bb')
    Check 'the same programs: co-op files only' ($line -like 'co-op files only*') $line
    $line = Get-ProgramChangeLine $repo 'v1.0.0' $b $l1 (List-Of 'l3.json' 'aa' 'cc')
    Check 'another program: every player rebuilds' ($line -like 'this release changes the game program: every player rebuilds*linux-x64*') $line
    Invoke-RepoGit tag v1.0.0 $a; Invoke-RepoGit tag v1.1.0-rc1 $b
    Check 'previous release: highest vX.Y.Z below the tag, no suffix tags' ((Get-PrevReleaseTag $repo 'v1.2.0') -eq 'v1.0.0' -and (Get-PrevReleaseTag $repo 'v1.0.0') -eq '')
    $line = Get-ProgramChangeLine $repo 'v1.0.0' $b '' ''
    Check 'no lists, no program input changed: co-op files only' ($line -like 'co-op files only*') $line
    Invoke-RepoGit checkout -q --detach $b
    New-Item -ItemType Directory -Force (Join-Path $repo 'hookshot\patches-v4'), (Join-Path $repo '.github\workflows') | Out-Null
    Set-Content -LiteralPath (Join-Path $repo 'hookshot\patches-v4\0001.patch') 'p'
    Invoke-RepoGit add hookshot; Invoke-RepoGit -c user.name=t -c user.email=t@example.invalid commit -q -m patch
    $line = Get-ProgramChangeLine $repo 'v1.0.0' 'HEAD' '' ''
    Check 'no lists, a patch changed: every player rebuilds' ($line -like 'this release changes*0001.patch*') $line
    Set-Content -LiteralPath (Join-Path $repo '.github\workflows\squadala-builder.yml') 'echo "LONGSHOT_VERSION=$lstag-squadala-$v"'
    Invoke-RepoGit add .github; Invoke-RepoGit -c user.name=t -c user.email=t@example.invalid commit -q -m wf
    Invoke-RepoGit tag v1.3.0
    $line = Get-ProgramChangeLine $repo 'v1.3.0' 'HEAD' '' ''
    Check 'no lists, version compiled into the program: every player rebuilds' ($line -like 'this release changes*compiles the Squadala version*') $line

    Set-Content -LiteralPath (Join-Path $repo 'a.txt') 'dirty'
    $r = Run-Kit @('-Candidate', $a, '-Ninja', $nOk, '-Gh', $ghNone, '-NoLinux')
    Check 'uncommitted changes in the worktree refused (exit 2)' ($r.code -eq 2 -and $r.out -match 'uncommitted changes') $r.out
} finally {
    Remove-Item -LiteralPath $t -Recurse -Force -ErrorAction SilentlyContinue
}
if ($fail.Count) { Write-Host "KIT TEST FAIL ($($fail.Count)): $($fail -join '; ')"; exit 1 }
Write-Host 'KIT TEST PASS (tree mismatch, stale outputs, missing artifact exit 3, -WhatIf plan, lock exit 5, -Tag stamps staged copies only, kit script exit 4, foreign out folder, no slot, dirty worktree; bs-9: Linux module from WSL / kept cache / artifact, -NoCache, step times)'
exit 0
