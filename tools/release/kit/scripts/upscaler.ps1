# "NVIDIA DLSS.bat", "AMD FSR 4.bat" and "Intel XeSS.bat" (Tools\) run this: Squadala's game built again with that
# upscaler through Longshot 4's own builder (--upscaler + --accept-licenses, kept in player 1's Squadala profile.json;
# scripts\upscalers-v4.ps1, design-v4-dlss P1). The license is asked once. Off again: -NoDlss, -NoFsr4, -NoXess.
# (Up to 0.14.3 the .bat files ran hookshot-build.ps1, whose v4 branch this was; the 0.13 build went with
# design-longshot4-install I6.)
param(
    [switch]$Dlss,
    [switch]$NoDlss,
    [switch]$Fsr4,
    [switch]$NoFsr4,
    [switch]$Xess,
    [switch]$NoXess,
    [string]$DlssSdk = ''
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$kit = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'kit-paths.ps1')
Set-KitTls
foreach ($f in 'longshot-find.ps1', 'longshot-install.ps1') { if (Test-Path -LiteralPath (Join-Path $PSScriptRoot $f)) { . (Join-Path $PSScriptRoot $f) } }
$v4Source = if (Get-Command Get-SquadalaProgramSource -ErrorAction SilentlyContinue) { Get-SquadalaProgramSource $kit } else { $null }
if (-not $v4Source) {
    Write-Host 'This kit has no Squadala Longshot 4 program (scripts\squadala-builders.json). Get the newest kit from https://github.com/daurosk/oot-remake-multiplayer/releases.' -ForegroundColor Yellow
    exit 1
}
if ($DlssSdk) {
    Write-Host '-DlssSdk is not used on Longshot 4: its builder downloads NVIDIA''s files itself. Run "NVIDIA DLSS.bat" without it.' -ForegroundColor Yellow
    exit 1
}
$switches = @(
    @{ Name = 'dlss'; On = $Dlss; Off = $NoDlss }, @{ Name = 'fsr4'; On = $Fsr4; Off = $NoFsr4 }, @{ Name = 'xess'; On = $Xess; Off = $NoXess }
) | Where-Object { $_.On -or $_.Off }
if (-not $switches) { Write-Host 'Nothing to do: give -Dlss, -Fsr4 or -Xess (or -NoDlss, -NoFsr4, -NoXess).' -ForegroundColor Yellow; exit 1 }
. (Join-Path $PSScriptRoot 'upscalers-v4.ps1')
$code = 0
foreach ($s in $switches) {
    $c = @(Set-SquadalaUpscaler $kit $s.Name -Off:([bool]$s.Off))[-1]
    if ($c) { $code = [int]$c }
}
exit $code
