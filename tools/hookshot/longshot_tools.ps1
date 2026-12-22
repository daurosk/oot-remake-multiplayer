# Longshot's own Windows build tools for CI's drop-in proof (hookshot/dropin/test.ps1): the windows-x64 llvm-mingw and
# Python of the tools.lock of the release in tools\release\kit\hookshot\TOOLS.txt (the pack tool's and the kits' pin),
# from the co-op mirror first, then Longshot's servers, each checked against its SHA-256 (the kit's Get-KitDownload). No
# Longshot source and no patches (design-v3-to-v4-test-move-0145 P2-A): the compile proof of the patched Longshot is the
# Squadala builder's real build of hookshot/patches-v4.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\hookshot\longshot_tools.ps1 [-Cache <folder>] [-Work <folder>]
#
# -Cache keeps the downloads (CI: actions/cache keyed by TOOLS.txt). The tools are unpacked into <Work>\tools\<folder>
# (their tools.lock folder). Last line: "toolchain <llvm-mingw bin>, python <python.exe>"; under GitHub Actions the two
# paths also go to GITHUB_ENV as LONGSHOT_TOOLCHAIN and LONGSHOT_PYTHON. Exit 1 with one "longshot_tools: ..." line on
# any download, checksum or layout failure.
param(
    [string]$Cache = '',
    [string]$Work = ''
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
. (Join-Path $repo 'tools\release\kit\scripts\kit-paths.ps1')   # (Get-KitDownload, Set-KitTls)
Set-KitTls
function Fail([string]$message) { Write-Host "longshot_tools: $message"; exit 1 }
function Read-KeyFile([string]$Path) {
    $map = @{}
    foreach ($line in Get-Content -LiteralPath $Path) {
        if ($line -match '^\s*([A-Za-z0-9_]+)\s*=\s*(.+?)\s*$') { $map[$Matches[1]] = $Matches[2] }
    }
    return $map
}
function Expand-Zip([string]$Zip, [string]$To, [string]$Member = '') {
    New-Item -ItemType Directory -Force -Path $To | Out-Null
    $tarArgs = @('-x', '-f', $Zip, '-C', $To)
    if ($Member) { $tarArgs += @("--strip-components=$(@($Member -split '/').Count)", "$Member/") }
    & "$env:SystemRoot\System32\tar.exe" @tarArgs
    if ($LASTEXITCODE -ne 0) { Fail "unpacking $(Split-Path -Leaf $Zip) failed (tar $LASTEXITCODE)" }
}

$temp = if ($env:RUNNER_TEMP) { $env:RUNNER_TEMP } else { [System.IO.Path]::GetTempPath() }
if (-not $Cache) { $Cache = Join-Path $temp 'longshot-dl' }
if (-not $Work) { $Work = Join-Path $temp 'longshot-tools' }
New-Item -ItemType Directory -Force -Path $Cache | Out-Null

$toolsPin = Read-KeyFile (Join-Path $repo 'tools\release\kit\hookshot\TOOLS.txt')
foreach ($k in 'repo', 'release', 'lock_sha256', 'mirror') { if (-not $toolsPin[$k]) { Fail "TOOLS.txt has no $k=" } }
if ($toolsPin.repo -notmatch '^https://git\.magicbean\.dev/[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+?(\.git)?$') { Fail "TOOLS.txt: repo=$($toolsPin.repo) is not a git.magicbean.dev repository" }
$repoUrl = $toolsPin.repo -replace '\.git$', ''
$mirror = "$($toolsPin.mirror)".TrimEnd('/')

# tools.lock, then the two tools in it
$lock = Join-Path $Cache "tools-$($toolsPin.release).lock"
$why = Get-KitDownload @("$mirror/tools.lock", "$repoUrl/releases/download/$($toolsPin.release)/tools.lock") $lock $toolsPin.lock_sha256 @()
if ($why) { Fail "download of tools.lock failed: $why" }
$wanted = @('llvm-mingw', 'python')
$parts = @{}
foreach ($line in Get-Content -LiteralPath $lock) {
    $f = $line.Trim() -split '\s+'
    if ($f[0] -ne 'tool' -or $f.Count -lt 9 -or $f[3] -ne 'windows-x64' -or $wanted -notcontains $f[1]) { continue }
    if ($f[6] -notmatch '^LongshotBuilder/tools/([A-Za-z0-9_.-]+)$') { Fail "tools.lock puts $($f[1]) outside LongshotBuilder/tools: $($f[6])" }
    $sha = $f[4].ToLowerInvariant()
    $parts[$f[1]] = [pscustomobject]@{ Sha = $sha; Folder = $Matches[1]; Prefix = $f[7]
                                       Urls = @("$mirror/$sha-$($f[1]).zip") + @($f[8..($f.Count - 1)] | Where-Object { $_ -match '^https://' })
                                       File = (Join-Path $Cache "$($f[1])-$($sha.Substring(0, 12)).zip") }
}
foreach ($n in $wanted) {
    if (-not $parts[$n]) { Fail "tools.lock of $($toolsPin.release) has no windows-x64 $n" }
    $why = Get-KitDownload $parts[$n].Urls $parts[$n].File $parts[$n].Sha @()
    if ($why) { Fail "download of $(Split-Path -Leaf $parts[$n].File) failed: $why" }
}

# CI restores the newest older cache when TOOLS.txt changed (build.yml restore-keys) and saves this folder under the new key:
# drop what the pin no longer names, or every bump would carry all older toolchains along
if ($env:GITHUB_ACTIONS -eq 'true') {
    $keep = @($lock) + @($wanted | ForEach-Object { $parts[$_].File }) | ForEach-Object { Split-Path -Leaf $_ }
    foreach ($old in @(Get-ChildItem -LiteralPath $Cache -File | Where-Object { $keep -notcontains $_.Name })) {
        Write-Host "dropping $($old.Name) from the cache: not in $($toolsPin.release)"
        Remove-Item -LiteralPath $old.FullName -Force
    }
}

# unpacked as the kit lays them out: each tool in its tools.lock folder
$tools = Join-Path $Work 'tools'
if (Test-Path -LiteralPath $Work) { Remove-Item -LiteralPath $Work -Recurse -Force }
foreach ($n in $wanted) {
    $member = if ($parts[$n].Prefix -eq '-') { '' } else { $parts[$n].Prefix.TrimEnd('/') }
    Expand-Zip $parts[$n].File (Join-Path $tools $parts[$n].Folder) $member
}
$cc = @(Get-ChildItem -LiteralPath (Join-Path $tools $parts['llvm-mingw'].Folder) -Recurse -Depth 2 -Filter 'x86_64-w64-mingw32-clang.exe' -File)
$py = Join-Path $tools "$($parts['python'].Folder)\python.exe"
if ($cc.Count -ne 1) { Fail "want one x86_64-w64-mingw32-clang.exe in $($parts['llvm-mingw'].Folder), found $($cc.Count)" }
if (-not (Test-Path -LiteralPath $py)) { Fail "no $py after unpacking" }
$bin = $cc[0].DirectoryName
if ($env:GITHUB_ENV) {
    Add-Content -LiteralPath $env:GITHUB_ENV -Value "LONGSHOT_TOOLCHAIN=$bin" -Encoding utf8
    Add-Content -LiteralPath $env:GITHUB_ENV -Value "LONGSHOT_PYTHON=$py" -Encoding utf8
}
Write-Host "toolchain $bin, python $py"
