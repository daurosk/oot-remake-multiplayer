# Expand-KitZip (kit-paths.ps1, and its copy in update.ps1): every zip the kit unpacks on Windows, by .NET only
# (fix-kit-no-tar-exe-0144, row 1790: a PC without System32\tar.exe threw 'not recognized' and the start made no
# puppet pack). Run with tar.exe out of reach: SystemRoot and PATH point at an empty folder while the helper runs.
$ErrorActionPreference = 'Stop'
$scripts = Join-Path $PSScriptRoot '..\kit\scripts'
$fails = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:fails++ }
}
function Get-Fn([string]$File, [string]$Name) {
    $ast = [System.Management.Automation.Language.Parser]::ParseFile((Join-Path $scripts $File), [ref]$null, [ref]$null)
    $f = @($ast.FindAll({ param($a) $a -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $a.Name -eq $Name }, $true))
    if ($f.Count -ne 1) { throw "$File has $($f.Count) $Name" }
    return $f[0].Extent.Text
}
foreach ($n in 'Get-KitZipError', 'Expand-KitZip') {
    $a = Get-Fn 'kit-paths.ps1' $n
    Check ($a -eq (Get-Fn 'update.ps1' $n)) "update.ps1's $n is kit-paths.ps1's"
    . ([scriptblock]::Create($a))
}
# No tar.exe left in a Windows kit script's code (comments may name it; collect-logs.cmd's last-resort zip of
# windows-checks.txt is a .cmd line, not an unpack).
$tarLines = @(Get-ChildItem -LiteralPath $scripts -Filter *.ps1 | ForEach-Object {
    $f = $_.Name; Get-Content -LiteralPath $_.FullName | Where-Object { $_ -match 'tar\.exe' -and $_ -notmatch '^\s*#' } | ForEach-Object { "${f}: $_" } })
Check ($tarLines.Count -eq 0) "no tar.exe in the kit's .ps1 code [$($tarLines -join ' | ')]"

Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$root = Join-Path ([System.IO.Path]::GetTempPath()) ('kit-zip-test-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Force -Path $root | Out-Null
function New-Zip([string]$Path, [string[]]$Names) {
    $z = [System.IO.Compression.ZipFile]::Open($Path, [System.IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($n in $Names) {
            $e = $z.CreateEntry($n)
            if (-not $n.EndsWith('/') -and -not $n.EndsWith('\')) { $w = New-Object System.IO.StreamWriter($e.Open()); $w.Write("data of $n"); $w.Dispose() }
        }
    } finally { $z.Dispose() }
    return $Path
}
$saveRoot = $env:SystemRoot; $savePath = $env:PATH
$noTar = Join-Path $root 'no-windows'
New-Item -ItemType Directory -Force -Path $noTar | Out-Null
function X { param($Zip, $Dest, $Member = '', $Strip = 0)
    $env:SystemRoot = $script:noTar; $env:PATH = $script:noTar
    try { return (Expand-KitZip $Zip $Dest $Member $Strip) } finally { $env:SystemRoot = $script:saveRoot; $env:PATH = $script:savePath }
}
try {
    Check (-not (Test-Path -LiteralPath "$noTar\System32\tar.exe")) 'tar.exe is out of reach while the helper runs'
    # Character Select's zip: member folder + strip (kit-paths.ps1 zip_folder / tool_folder).
    $cs = New-Zip "$root\cs.zip" @('CS-v1/', 'CS-v1/INSTALL.txt', 'CS-v1/mods/OoT Character Select/romfs/a.txt', 'CS-v1/mods/OoT Character Select/exefs/main.npdm', 'CS-v1/mods/OoT Character Select/empty/', 'CS-v1/mods/OoT Character Selectx/no.txt', 'CS-v1/tool/player.py')
    $d = "$root\cs"
    $why = X $cs $d 'CS-v1/mods/OoT Character Select' 3
    $got = @(Get-ChildItem -LiteralPath $d -Recurse -Force | ForEach-Object { $_.FullName.Substring($d.Length + 1) } | Sort-Object)
    Check ($why -eq '' -and ($got -join ',') -eq 'empty,exefs,exefs\main.npdm,romfs,romfs\a.txt' -and (Get-Content -Raw -LiteralPath "$d\romfs\a.txt") -eq 'data of CS-v1/mods/OoT Character Select/romfs/a.txt') "member + strip: only that folder, its parts dropped [$why] [$($got -join ',')]"
    $why = X $cs "$root\tool" 'CS-v1/tool' 2
    Check ($why -eq '' -and (Test-Path -LiteralPath "$root\tool\player.py")) "tool folder member + strip [$why]"
    $why = X $cs "$root\nomember" 'CS-v1/nothere' 2
    Check ($why -match 'has no CS-v1/nothere/' -and -not (Test-Path -LiteralPath "$root\nomember\*")) "a member not in the zip -> why [$why]"
    # OOTRR's zip: one folder, strip 1; Compress-Archive's '\' names (Windows PowerShell 5.1) read the same.
    $or = New-Zip "$root\ootrr.zip" @('OOTRR-1-windows-x64\ootrr.exe', 'OOTRR-1-windows-x64\docs\README.md')
    $why = X $or "$root\ootrr" '' 1
    Check ($why -eq '' -and (Test-Path -LiteralPath "$root\ootrr\ootrr.exe") -and (Test-Path -LiteralPath "$root\ootrr\docs\README.md")) "'\' names + strip 1 [$why]"
    # The puppet pack's Python: no member, the zip's root (the test's own Compress-Archive zip too).
    $py = New-Zip "$root\py.zip" @('python.exe', 'Lib/os.py')
    $why = X $py "$root\py"
    Check ($why -eq '' -and (Test-Path -LiteralPath "$root\py\python.exe") -and (Test-Path -LiteralPath "$root\py\Lib\os.py")) "whole zip, no member [$why]"
    # Zip-slip: an entry leaving the folder fails the whole unpack before anything is written.
    foreach ($bad in @('top/../../evil.txt', '../evil.txt', '..\evil.txt', '/abs/evil.txt', 'C:/evil.txt', 'top/C:evil.txt')) {
        $sz = New-Zip "$root\slip-$([Guid]::NewGuid().ToString('N').Substring(0, 6)).zip" @('top/first.txt', $bad)
        $sd = "$root\slip-out\in"
        $why = X $sz $sd
        $wrote = @(Get-ChildItem -LiteralPath "$root\slip-out" -Recurse -File -ErrorAction SilentlyContinue).Count + @(Get-ChildItem -LiteralPath $root -Filter evil.txt -Recurse -ErrorAction SilentlyContinue).Count
        Check ($why -match 'outside its folder' -and $wrote -eq 0) "zip-slip '$bad' refused, nothing written [$why]"
        Remove-Item -LiteralPath "$root\slip-out" -Recurse -Force -ErrorAction SilentlyContinue
    }
    # Only a fresh folder; a damaged zip says so.
    New-Item -ItemType Directory -Force -Path "$root\full" | Out-Null
    Set-Content -LiteralPath "$root\full\mine.txt" 'mine'
    $why = X $py "$root\full"
    Check ($why -match 'not empty' -and -not (Test-Path -LiteralPath "$root\full\python.exe")) "a folder with files in it -> why, nothing written [$why]"
    Set-Content -LiteralPath "$root\bad.zip" 'not a zip'
    $why = X "$root\bad.zip" "$root\badout"
    Check ($why -match 'not a readable zip') "not a zip -> why [$why]"
} finally {
    $env:SystemRoot = $saveRoot; $env:PATH = $savePath
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}
if ($fails) { Write-Host "$fails FAILED"; exit 1 }
Write-Host 'kit_zip_test: all passed'
