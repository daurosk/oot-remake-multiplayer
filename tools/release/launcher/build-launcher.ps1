# Builds Squadala.exe, the kit's launcher window (design-launcher-exe-0144), from Squadala.cs beside this file with the
# in-box .NET Framework 4.x C# compiler (csc.exe in every Windows 10/11's Framework64\v4.0.30319: no SDK, no download).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\launcher\build-launcher.ps1 -Out <dir>\Squadala.exe [-Release v0.15.0]
# The kit's icon (kit\assets\squadala.ico) is the exe's icon; art\art-*.png are in it as resources (the window's pictures: the
# owner's own drawing cut into its fairies and its sprout, nothing else). Squadala.manifest: asInvoker, DPI aware.
# -Release: the kit's tag; its numbers are the exe's version (0.0.0.0 for a test kit). Throws (exit 1) when csc.exe
# is missing or the build fails: make_kit_hookshot.ps1 never makes a kit without its launcher.
param(
    [Parameter(Mandatory)][string]$Out,
    [string]$Release = ''
)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$assets = Join-Path (Split-Path -Parent $here) 'kit\assets'
$csc = Join-Path ([Runtime.InteropServices.RuntimeEnvironment]::GetRuntimeDirectory()) 'csc.exe'
if (-not (Test-Path -LiteralPath $csc)) { $csc = Join-Path $env:SystemRoot 'Microsoft.NET\Framework64\v4.0.30319\csc.exe' }
if (-not (Test-Path -LiteralPath $csc)) { throw 'No csc.exe (the .NET Framework 4.x C# compiler) on this PC: Squadala.exe cannot be built.' }
$ver = '0.0.0.0'
if ($Release -match '^v?(\d+)\.(\d+)\.(\d+)') { $ver = "$($Matches[1]).$($Matches[2]).$($Matches[3]).0" }
$inf = if ($Release) { $Release } else { 'test build' }
$Out = [System.IO.Path]::GetFullPath($Out)
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Out) | Out-Null
$tmp = Join-Path ([System.IO.Path]::GetTempPath()) ('squadala-launcher-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
try {
    $info = Join-Path $tmp 'Version.cs'
    [System.IO.File]::WriteAllLines($info, [string[]]@(
        "[assembly: System.Reflection.AssemblyVersion(""$ver"")]",
        "[assembly: System.Reflection.AssemblyFileVersion(""$ver"")]",
        "[assembly: System.Reflection.AssemblyInformationalVersion(""$inf"")]"))
    $a = @('/nologo', '/target:winexe', '/platform:anycpu', '/optimize+', '/langversion:5', "/out:$Out",
        "/win32icon:$(Join-Path $assets 'squadala.ico')", "/win32manifest:$(Join-Path $here 'Squadala.manifest')",
        '/r:System.dll', '/r:System.Drawing.dll', '/r:System.Windows.Forms.dll', '/r:System.Web.Extensions.dll', (Join-Path $here 'Squadala.cs'), $info)
    # the window's pictures: the owner's drawing cut into its parts (art\art-<name>.png), each a resource by its file name
    foreach ($png in @(Get-ChildItem -LiteralPath (Join-Path $here 'art') -Filter 'art-*.png' | Sort-Object Name)) { $a += "/resource:$($png.FullName),$($png.Name)" }
    $o = & $csc @a 2>&1
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $Out)) { throw "Squadala.exe did not build (csc exit $LASTEXITCODE): $($o -join ' ')" }
} finally { Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue }
Write-Host "Squadala.exe: $Out ($ver)"
