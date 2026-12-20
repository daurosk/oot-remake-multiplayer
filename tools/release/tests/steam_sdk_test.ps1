# Steam's library in the kits (tools/release/steam_sdk.ps1; owner 2026-12-17, design-direct-connection-0144 section 7 Q1):
# the SDK folder (given or SQUADALA_STEAM_SDK) and its layouts, which kit is a release kit, Valve's signature (a stand-in
# and a file Microsoft signed are both refused), the notice, and make_kit_hookshot.ps1's use of them. Stand-in files only:
# the repo holds no Valve file.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\steam_sdk_test.ps1
$ErrorActionPreference = 'Stop'
$release = Split-Path -Parent $PSScriptRoot
. (Join-Path $release 'steam_sdk.ps1')
$fails = 0
$oks = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { $script:oks++ } else { $script:fails++; Write-Host "FAIL: $What" -ForegroundColor Red }
}
function Write-File([string]$Path, [string]$Text) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    [System.IO.File]::WriteAllText($Path, $Text)
}
$root = Join-Path ([System.IO.Path]::GetTempPath()) ('ssdk-' + [guid]::NewGuid().ToString('N').Substring(0, 6))
$envWas = $env:SQUADALA_STEAM_SDK
try {
    # --- the SDK folder: the one given, else the environment variable ---
    $env:SQUADALA_STEAM_SDK = 'C:\from-env'
    Check ((Get-SteamSdkDir 'D:\given') -eq 'D:\given') 'Get-SteamSdkDir: the folder given wins'
    Check ((Get-SteamSdkDir '') -eq 'C:\from-env') 'Get-SteamSdkDir: else SQUADALA_STEAM_SDK'
    $env:SQUADALA_STEAM_SDK = $null
    Check ((Get-SteamSdkDir '') -eq '') 'Get-SteamSdkDir: none -> empty'

    # --- which kit must carry the library ---
    foreach ($r in 'v0.15.0', 'v0.15.0-rc2', 'v1.0.0') { Check (Test-SteamReleaseKit $r) "release kit: $r" }
    foreach ($r in '', 'dev-1a2b3c4d', 'ci-1a2b3c4d', 'local', 'v0.14') { Check (-not (Test-SteamReleaseKit $r)) "test kit: '$r'" }
    Check (-not (Test-SteamReleaseKit 'v0.15.0' $true)) 'test kit: v0.15.0 with -TestKit'

    # --- the SDK's layouts: redistributable_bin itself, its parent, the SDK top, the file alone ---
    $layouts = @{ 'a' = 'win64'; 'b' = 'redistributable_bin\win64'; 'c' = 'sdk\redistributable_bin\win64'; 'd' = '' }
    foreach ($k in $layouts.Keys) {
        $d = Join-Path $root "sdk-$k"
        Write-File (Join-Path (Join-Path $d $layouts[$k]) 'steam_api64.dll') "win $k"
        Write-File (Join-Path (Join-Path $d ($layouts[$k] -replace 'win64', 'linux64')) 'libsteam_api.so') "linux $k"
        $w = Find-SteamSdkFile $d 'win64'; $l = Find-SteamSdkFile $d 'linux64'
        Check ($w -and [IO.File]::ReadAllText($w) -eq "win $k") "Find-SteamSdkFile win64 in layout '$($layouts[$k])'"
        Check ($l -and [IO.File]::ReadAllText($l) -eq "linux $k") "Find-SteamSdkFile linux64 in layout '$($layouts[$k])'"
    }
    New-Item -ItemType Directory -Force (Join-Path $root 'empty') | Out-Null
    Check ((Find-SteamSdkFile (Join-Path $root 'empty') 'win64') -eq '') 'Find-SteamSdkFile: an SDK folder without the file -> empty'
    Check ((Find-SteamSdkFile (Join-Path $root 'nowhere') 'win64') -eq '') 'Find-SteamSdkFile: no such folder -> empty'
    Check ((Find-SteamSdkFile '' 'linux64') -eq '') 'Find-SteamSdkFile: no folder given -> empty'

    # --- Valve's signature: a stand-in is not signed; a file Microsoft signed is signed, but not by Valve ---
    $stand = Join-Path $root 'sdk-a\win64\steam_api64.dll'
    $s = Get-SteamApiSignature $stand
    Check (-not $s.Valve -and $s.Status -ne 'Valid') "a stand-in steam_api64.dll is refused (status $($s.Status))"
    $ms = Join-Path $env:SystemRoot 'System32\kernel32.dll'
    if (Test-Path -LiteralPath $ms) {
        $m = Get-SteamApiSignature $ms
        Check (-not $m.Valve) "a file signed by another company is refused ($($m.Status), $($m.Signer))"
    }
    Check ((Get-SteamFileSha $stand) -eq (Get-FileHash -LiteralPath $stand -Algorithm SHA256).Hash.ToLowerInvariant()) 'Get-SteamFileSha: lower-case SHA-256'

    # --- the notice ---
    $n = (Get-SteamNoticeLines 'hookshot\steam_api64.dll' ('ab' * 32) 'Valve' 'linux64/libsteam_api.so' ('cd' * 32)) -join "`n"
    Check ($n.Contains($SteamAgreementUrl) -and $n.Contains('Steamworks SDK Access Agreement')) 'notice: names the Steamworks SDK Access Agreement and its address'
    Check ($n.Contains('squadala-steam-link') -and $n.Contains('MIT') -and $n.Contains('127.0.0.1')) 'notice: only the separate MIT Steam link loads it'
    Check ($n.Contains("hookshot\steam_api64.dll  sha256 $('ab' * 32)  (Authenticode: Valve)") -and $n.Contains("sha256 $('cd' * 32)")) 'notice: both SHA-256 values'
    Check (-not ((Get-SteamNoticeLines 'x' ('ab' * 32) '') -join "`n").Contains('other platform')) 'notice: no other line without the second file'

    # --- make_kit_hookshot.ps1 uses them: its parameters and the release-kit stops (the whole script needs a build) ---
    $mkPath = Join-Path $release 'make_kit_hookshot.ps1'
    $mk = [IO.File]::ReadAllText($mkPath)
    $ast = [System.Management.Automation.Language.Parser]::ParseFile($mkPath, [ref]$null, [ref]$null)
    $params = @($ast.ParamBlock.Parameters | ForEach-Object { $_.Name.VariablePath.UserPath })
    Check ($params -contains 'SteamSdk' -and $params -contains 'TestKit' -and $params -contains 'SteamApi') 'make_kit_hookshot.ps1: -SteamSdk, -TestKit, -SteamApi'
    Check ($mk.Contains(". (Join-Path `$here 'steam_sdk.ps1')")) 'make_kit_hookshot.ps1 dot-sources steam_sdk.ps1'
    Check ($mk.Contains('Test-SteamReleaseKit $Release $TestKit.IsPresent') -and $mk.Contains('Get-SteamApiSignature $SteamApi')) 'make_kit_hookshot.ps1: release kit and signature checked'
    $throws = @($ast.FindAll({ param($x) $x -is [System.Management.Automation.Language.ThrowStatementAst] }, $true) | ForEach-Object { $_.Extent.Text })
    Check (@($throws | Where-Object { $_ -like '*Release kit*no steam_api64.dll*' }).Count -eq 1) 'make_kit_hookshot.ps1: a release kit without steam_api64.dll stops'
    Check (@($throws | Where-Object { $_ -like '*Release kit*no squadala-steam-link.exe*' }).Count -eq 1) 'make_kit_hookshot.ps1: a release kit without the Steam link stops'
    Check (@($throws | Where-Object { $_ -like '*Release kit*$why*' }).Count -eq 1) 'make_kit_hookshot.ps1: a release kit with a library Valve did not sign stops'
    Check ($mk.Contains("'Steamworks-SDK-NOTICE.txt'") -and $mk.Contains('steam_api64.dll: $($steamLib.Sha)')) 'make_kit_hookshot.ps1: the notice file and the VERSION.txt SHA-256 line'
} finally {
    $env:SQUADALA_STEAM_SDK = $envWas
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host "steam_sdk_test: $oks ok, $fails failed"
if ($fails) { exit 1 }
