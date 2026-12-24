# tools/dev/tests/linker_test.ps1: tools/dev/linker.ps1 (a changed dev-build -Linker reaches the ninja rules).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\dev\tests\linker_test.ps1
# Exit 0 = every case passed. No compiler, no cmake.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\linker.ps1')
$t = Join-Path ([IO.Path]::GetTempPath()) ("linker-test-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$fail = 0
function Check([string]$name, [bool]$ok) { if ($ok) { Write-Host "ok   $name" } else { Write-Host "FAIL $name"; $script:fail++ } }
try {
    $d = Join-Path $t 'CMakeFiles\3.31.0'
    New-Item -ItemType Directory -Force $d | Out-Null
    $cxx = Join-Path $d 'CMakeCXXCompiler.cmake'; $rc = Join-Path $d 'CMakeRCCompiler.cmake'
    $lld = 'C:/Program Files/LLVM/bin/lld-link.exe'; $msvc = 'C:\VS\bin\Hostx64\x64\link.exe'
    [IO.File]::WriteAllText($cxx, "set(CMAKE_AR `"lib.exe`")`nset(CMAKE_LINKER `"$lld`")`nset(CMAKE_MT `"mt.exe`")`n")
    [IO.File]::WriteAllText($rc, "set(CMAKE_RC_COMPILER `"rc.exe`")`n")
    Check 'an lld tree is stale for link' (Test-BuildLinkerStale $t $false)
    Check 'an lld tree is current for lld' (-not (Test-BuildLinkerStale $t $true))
    Set-BuildLinker $t $msvc
    Check 'link written, forward slashes, the other lines kept' ([IO.File]::ReadAllText($cxx) -ceq "set(CMAKE_AR `"lib.exe`")`nset(CMAKE_LINKER `"C:/VS/bin/Hostx64/x64/link.exe`")`nset(CMAKE_MT `"mt.exe`")`n")
    Check 'a file without the line is left alone' ([IO.File]::ReadAllText($rc) -ceq "set(CMAKE_RC_COMPILER `"rc.exe`")`n")
    Check 'then current for link, stale for lld' ((-not (Test-BuildLinkerStale $t $false)) -and (Test-BuildLinkerStale $t $true))
    Set-BuildLinker $t $lld
    Check 'and back to lld' (-not (Test-BuildLinkerStale $t $true))
    Check 'a new build dir is never stale' (-not (Test-BuildLinkerStale (Join-Path $t 'none') $true))
    Check 'MSVC 14.44 accepted; lld 14.0 and no PE refused' ((Test-MsvcLinker '14.44') -and -not (Test-MsvcLinker '14.0') -and -not (Test-MsvcLinker ''))
    Check 'a text file is no PE' ((Get-PeLinker $cxx) -eq '')
} finally { Remove-Item -LiteralPath $t -Recurse -Force -ErrorAction SilentlyContinue }
if ($fail) { Write-Host "LINKER TEST FAIL ($fail)"; exit 1 }
Write-Host 'LINKER TEST PASS'
