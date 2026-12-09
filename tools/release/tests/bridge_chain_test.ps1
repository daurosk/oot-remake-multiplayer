# The bridge chain (design-kit-cleanup K5): the REAL published v0.13.7 kit updates with its own updater to a fresh 0.13.8 kit
# (make_kit_hookshot.ps1 of this branch), and that kit's updater (the bridge) takes a clean 0.14.0 kit (make_kit_hookshot.ps1 of
# integrate-0140-v4): the top ends clean, the player's files are kept, Revert goes back to 0.13.8 and forward again. No network,
# nothing published, no game run.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\bridge_chain_test.ps1 -OldZip <Squadala-v0.13.7-windows.zip> -Dir138 <folder with the 0.13.8 release assets> -Dir140 <folder with the 0.14.0 release assets>
param(
    [Parameter(Mandatory)][string]$OldZip,
    [Parameter(Mandatory)][string]$Dir138,
    [Parameter(Mandatory)][string]$Dir140,
    [string]$Work = ''
)
$ErrorActionPreference = 'Stop'
$failed = 0
$nl = [string][char]13 + [char]10
function Check([bool]$Ok, [string]$What) { if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ } }
$tar = Join-Path $env:SystemRoot 'System32\tar.exe'
$ps = Join-Path $PSHOME 'powershell.exe'
$own = -not $Work
if ($own) { $Work = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-bridge-' + [Guid]::NewGuid().ToString('N').Substring(0, 8)) }
New-Item -ItemType Directory -Force -Path $Work | Out-Null
$savedApi = $env:OOT_COOP_UPDATE_API
function New-List([string]$Path, [object[]]$Releases) {   # [@{Tag; Dir}] -> a GitHub-shaped release list file
    $rel = @(foreach ($r in $Releases) {
        $assets = @(Get-ChildItem -LiteralPath $r.Dir -File | ForEach-Object { [pscustomobject]@{ name = $_.Name; browser_download_url = $_.FullName; size = $_.Length } })
        [pscustomobject]@{ tag_name = $r.Tag; draft = $false; html_url = "page/$($r.Tag)"; assets = $assets }
    })
    [System.IO.File]::WriteAllText($Path, (ConvertTo-Json -InputObject $rel -Depth 6))
}
function Get-Ver([string]$Dir) { ([System.IO.File]::ReadAllLines((Join-Path $Dir 'VERSION.txt'))[0]) }
function Get-TopNames([string]$K) { (@(Get-ChildItem -LiteralPath $K -Force | ForEach-Object Name) | Sort-Object) -join ', ' }
$kept = 'hookshot\game\bin\longshot.exe', 'hookshot\game\bin\coop.ini', 'hookshot\work\build\obj.o', 'logs\coop.log', 'emulator\user\keys\prod.keys'
try {
    $play = Join-Path $Work 'player folder'   # (a space in the path, as a player's)
    New-Item -ItemType Directory -Force -Path $play | Out-Null
    & $tar -x -f $OldZip -C $play
    $kit = @(Get-ChildItem -LiteralPath $play -Directory)[0].FullName
    Check ((Get-Ver $kit) -match 'v0\.13\.7') 'the old kit is the real 0.13.7'
    foreach ($p in $kept) { $f = Join-Path $kit $p; New-Item -ItemType Directory -Force -Path (Split-Path $f) | Out-Null; [System.IO.File]::WriteAllText($f, "mine $p") }
    $opt = Join-Path $kit 'coop-options.ini'
    [System.IO.File]::WriteAllText($opt, ([System.IO.File]::ReadAllText($opt) -replace '(?m)^pvp = off', 'pvp = on') + "ZZ_mine = 1" + $nl + "verify_signature = no" + $nl)
    function Test-Kept([string]$K, [string]$Where) {
        foreach ($p in $kept) {
            $f = Join-Path $K $p
            Check ((Test-Path -LiteralPath $f) -and [System.IO.File]::ReadAllText($f) -eq "mine $p") "$Where kept: $p"
        }
        $o = Get-ChildItem -LiteralPath $K -Filter 'coop-options.ini' -Recurse -File | Select-Object -First 1
        Check ($o -and ([System.IO.File]::ReadAllText($o.FullName) -match '(?m)^pvp = on') -and ([System.IO.File]::ReadAllText($o.FullName) -match 'ZZ_mine = 1')) "$Where kept: coop-options.ini values"
    }
    # --- 1. 0.13.7 -> 0.13.8 with the REAL 0.13.7 updater (run from a copy, as its play.ps1 does)
    $l1 = Join-Path $Work 'list1.json'; New-List $l1 @(@{ Tag = 'v0.13.8'; Dir = $Dir138 })
    $env:OOT_COOP_UPDATE_API = $l1
    $copy = Join-Path $Work 'old-update.ps1'; Copy-Item -LiteralPath (Join-Path $kit 'scripts\update.ps1') -Destination $copy
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $copy -Kit $kit -Launch 2>&1 | ForEach-Object { "$_" }
    Check ($LASTEXITCODE -eq 3 -and (Get-Ver $kit) -match 'v0\.13\.8') "0.13.7 -> 0.13.8 by the real 0.13.7 updater [$LASTEXITCODE $(Get-Ver $kit)]"
    Check (Test-Path -LiteralPath (Join-Path $kit 'scripts\kit-layout.ps1')) '0.13.8 carries scripts\kit-layout.ps1'
    Check ((Get-TopNames $kit) -match 'Revert\.bat' -and (Test-Path (Join-Path $kit 'Start Squadala.bat'))) '0.13.8 keeps the old layout (Start Squadala.bat, Revert.bat at the top)'
    Test-Kept $kit '0.13.8'
    # --- 2. 0.13.8 -> clean 0.14.0 with 0.13.8's own updater (a release list that has both)
    $l2 = Join-Path $Work 'list2.json'; New-List $l2 @(@{ Tag = 'v0.14.0'; Dir = $Dir140 }, @{ Tag = 'v0.13.8'; Dir = $Dir138 })
    $env:OOT_COOP_UPDATE_API = $l2
    $copy2 = Join-Path $Work 'bridge-update.ps1'; Copy-Item -LiteralPath (Join-Path $kit 'scripts\update.ps1') -Destination $copy2
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $copy2 -Kit $kit -Status 2>&1 | ForEach-Object { "$_" }
    Check ((($out -join ' ').Trim()) -match 'newer v0\.14\.0') "the 0.13.8 updater sees the clean 0.14.0 (no <zip>.sha256) [$($out -join ' ')]"
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $copy2 -Kit $kit -Launch 2>&1 | ForEach-Object { "$_" }
    $code = $LASTEXITCODE
    $h = Join-Path $kit 'Squadala files'
    Check ($code -eq 3 -and (Test-Path -LiteralPath $h) -and (Get-Ver $h) -match 'v0\.14\.0') "0.13.8 -> 0.14.0 by the bridge updater [$code] $($out | Select-Object -Last 3)"
    Check ((Get-TopNames $kit) -eq 'collect-logs.cmd, Squadala files, Start Squadala Local Co-op.bat, Start Squadala.bat, Tools') "the top is clean [$(Get-TopNames $kit)]"
    Check (-not (Test-Path (Join-Path $kit 'update-in-progress.txt')) -and -not (Test-Path (Join-Path $h 'update-in-progress.txt'))) 'no unfinished-update marker'
    Check (Test-Path -LiteralPath (Join-Path $h 'scripts\play.ps1')) 'the post-update launch target scripts\play.ps1 exists in the home'
    Test-Kept $h '0.14.0'
    # --- 3. Revert to 0.13.8 (the clean kit's updater), then forward again
    $ErrorActionPreference = 'Continue'   # (a player's Revert: Tools\Revert.bat, as old_kit_update_test.ps1)
    $out = cmd /c ('"' + (Join-Path $kit 'Tools\Revert.bat') + '" -Yes < NUL') 2>&1 | ForEach-Object { "$_" }
    $ErrorActionPreference = 'Stop'
    Check ($LASTEXITCODE -eq 0 -and (Get-Ver $kit) -match 'v0\.13\.8' -and (Test-Path (Join-Path $kit 'scripts\update.ps1')) -and -not (Test-Path (Join-Path $kit 'Tools\Revert.bat')) -and -not (Test-Path (Join-Path $kit 'Squadala files'))) "Revert to 0.13.8: old layout again [$LASTEXITCODE $(Get-Ver $kit) upd=$(Test-Path (Join-Path $kit 'scripts\update.ps1')) tools=$(Test-Path (Join-Path $kit 'Tools')) top=$(Get-TopNames $kit)] $($out | Select-Object -Last 2)"
    Test-Kept $kit 'reverted'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File (Join-Path $kit 'scripts\update.ps1') -Kit $kit -Yes 2>&1 | ForEach-Object { "$_" }
    Check ($LASTEXITCODE -eq 0 -and (Test-Path (Join-Path $kit 'Squadala files\VERSION.txt')) -and (Get-Ver (Join-Path $kit 'Squadala files')) -match 'v0\.14\.0') "forward again to 0.14.0 [$LASTEXITCODE] $($out | Select-Object -Last 2)"
    Test-Kept (Join-Path $kit 'Squadala files') 'forward again'
} finally {
    $env:OOT_COOP_UPDATE_API = $savedApi
    if ($own) { Remove-Item -LiteralPath $Work -Recurse -Force -ErrorAction SilentlyContinue }
}
if ($failed) { Write-Host "$failed check(s) failed"; exit 1 }
Write-Host 'all passed'
