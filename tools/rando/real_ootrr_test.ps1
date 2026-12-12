# tools/rando/real_ootrr_test.ps1 <coop_tests.exe, or the build folder>: the real OOTRR round trip through the module's RunProgram on
# Windows (design-rando-settings-menu-0143 F8, phase 1). Downloads the pinned OOTRR (tools/release/kit/hookshot/OOTRR.txt:
# url, windows file, its SHA-256), unpacks it into a temp folder and runs coop_tests' case "rando tool: the real OOTRR
# through RunProgram" with COOP_REAL_OOTRR naming it. Fails on any download, checksum or test failure, and when the case
# did not run. Never skipped. Linux: real_ootrr_test.sh.
param([Parameter(Mandatory = $true)][string]$Exe)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
function Fail($t) { Write-Output "real_ootrr_test: FAIL: $t"; exit 1 }
if (Test-Path -LiteralPath $Exe -PathType Container) {
    $found = @(Get-ChildItem -LiteralPath $Exe -Recurse -File -Filter 'coop_tests.exe')
    if ($found.Count -lt 1) { Fail "no coop_tests.exe under $Exe" }
    $Exe = $found[0].FullName
}
if (-not (Test-Path -LiteralPath $Exe -PathType Leaf)) { Fail "no coop_tests program at $Exe" }
$pin = @{}
foreach ($l in Get-Content -LiteralPath (Join-Path $PSScriptRoot '..\release\kit\hookshot\OOTRR.txt')) {
    if ($l -match '^([a-z_0-9]+)=(.*)$') { $pin[$Matches[1]] = $Matches[2].Trim() }
}
foreach ($k in 'url', 'windows', 'windows_sha256', 'release') { if (-not $pin[$k]) { Fail "OOTRR.txt has no $k=" } }
$tmp = Join-Path ([IO.Path]::GetTempPath()) ('real-ootrr-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $tmp | Out-Null
try {
    $zip = Join-Path $tmp $pin['windows']
    try { Invoke-WebRequest -UseBasicParsing -Uri ($pin['url'].TrimEnd('/') + '/' + $pin['windows']) -OutFile $zip }
    catch { Fail "download of $($pin['windows']) failed: $($_.Exception.Message)" }
    $got = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($got -ne $pin['windows_sha256'].ToLowerInvariant()) { Fail "$($pin['windows']) SHA-256 $got, OOTRR.txt pins $($pin['windows_sha256'])" }
    Expand-Archive -LiteralPath $zip -DestinationPath (Join-Path $tmp 'x')
    $ootrr = @(Get-ChildItem -LiteralPath (Join-Path $tmp 'x') -Recurse -File -Filter 'ootrr.exe')
    if ($ootrr.Count -ne 1) { Fail "$($pin['windows']) has $($ootrr.Count) ootrr.exe" }
    $env:COOP_REAL_OOTRR = $ootrr[0].FullName
    $out = & $Exe '--test-case=rando tool: the real OOTRR*' 2>&1 | Out-String
    $code = $LASTEXITCODE
    Remove-Item Env:COOP_REAL_OOTRR
    Write-Output (($out -split "`n") | Select-Object -Last 8)
    if ($code -ne 0) { Write-Output $out; Fail 'the case failed' }
    if ($out -notmatch 'test cases: +1 \| +1 passed') { Fail 'the case did not run' }
    Write-Output "real_ootrr_test: OK: $($pin['release']) through RunProgram (schema, fixture request, kit strings round trip)"
} finally {
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
