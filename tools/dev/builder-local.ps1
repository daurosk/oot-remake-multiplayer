# builder-local.ps1 (row bs-7, design-build-seconds-0144 3.7): tools/dev/builder-local.sh run in WSL from Windows, then the
# workflow's kit-decode check on this PC: the kit's own zstd.exe and longshot-delta.ps1 turn the real stock Windows program
# into ours (tools/release/tests/longshot_delta_test.ps1), as the GitHub job kit-decode does.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\dev\builder-local.ps1 [-Platform both|windows-x64|linux-x64]
#       [-Version V] [-Out <store>] [-Dirty] [-Force] [-NoDecode] [-Key] [-Distro Ubuntu-24.04] [-Jobs N]
# -Key: print "<key16> <key> <set folder>" for these inputs and stop (nothing is built).
# Prints the set's folder (OOT REMAKE\store\squadala-builder\<key16>) last. Exit 1 when the build or the check fails.
# Undo: do not run it; the GitHub workflow (squadala-builder.yml) is unchanged and stays the second source.
param([string]$Platform = 'both', [string]$Version = '', [string]$Out = '', [switch]$Dirty, [switch]$Force,
      [switch]$NoDecode, [switch]$Key, [string]$Distro = 'Ubuntu-24.04', [int]$Jobs = 0)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $Out) { $Out = Join-Path (Split-Path $repo -Parent) 'store' }
New-Item -ItemType Directory -Force -Path $Out | Out-Null
function ConvertTo-WslPath([string]$Path) {
    $p = (Resolve-Path $Path).Path
    $r = (& wsl.exe -d $Distro -- wslpath -u ($p -replace '\\', '/')) -join ''
    if ($LASTEXITCODE -or -not $r) { throw "wslpath failed for $p" }
    return $r.Trim()
}
$wrepo = ConvertTo-WslPath $repo
$wout = ConvertTo-WslPath $Out
# The inputs with Windows git (seconds; WSL's git over /mnt/c takes minutes): HEAD, or with -Dirty the working tree as
# git would commit it (git stash create: tracked files and staged new ones), as the paths builder-local.sh names.
$paths = @(& wsl.exe -d $Distro -- bash "$wrepo/tools/dev/builder-local.sh" --print-inputs | ForEach-Object { $_.Trim() } | Where-Object { $_ })
if ($LASTEXITCODE -or -not $paths) { throw 'builder-local.sh --print-inputs failed' }
$commit = (& git -C $repo rev-parse HEAD).Trim()
$treeish = 'HEAD'
if ($Dirty) { $st = (& git -C $repo stash create) -join ''; if ($st.Trim()) { $treeish = $st.Trim() } }
$tmp = Join-Path $Out 'tmp'
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$tar = Join-Path $tmp "inputs-$PID.tar"
& git -C $repo archive --format=tar -o $tar $treeish -- @paths
if ($LASTEXITCODE) { throw 'git archive failed' }
$a = @("$wrepo/tools/dev/builder-local.sh", '--platform', $Platform, '--out', $wout, '--inputs', (ConvertTo-WslPath $tar), '--commit', $commit)
if ($Version) { $a += @('--version', $Version) }
if ($Dirty) { $a += '--dirty' }
if ($Force) { $a += '--force' }
if ($Jobs -gt 0) { $a += @('--jobs', "$Jobs") }
if ($Key) { $a += '--key' }
# (SQB_PRIOR_SEED: Windows folders holding earlier Squadala programs, ';'-separated; SQ_PRIOR_RELEASES: how many)
foreach ($v in 'SQB_PRIOR_SEED/l', 'SQ_PRIOR_RELEASES') {
    if ((Get-Item "env:$($v.Split('/')[0])" -ErrorAction SilentlyContinue) -and ($env:WSLENV -split ':') -notcontains $v) {
        $env:WSLENV = (@($env:WSLENV, $v) | Where-Object { $_ }) -join ':'
    }
}
$sw = [Diagnostics.Stopwatch]::StartNew()
try { $lines = & wsl.exe -d $Distro -- bash @a; $code = $LASTEXITCODE } finally { Remove-Item -Force $tar -ErrorAction SilentlyContinue }
if ($code) { Write-Host "builder-local: the WSL build failed (exit $code)"; exit 1 }
if ($Key) {
    $f = ($lines | Select-Object -Last 1).Trim() -split ' ', 3
    '{0} {1} {2}' -f $f[0], $f[1], ((& wsl.exe -d $Distro -- wslpath -w $f[2]) -join '').Trim()
    exit 0
}
$wset = ($lines | Select-Object -Last 1).Trim()
$set = ((& wsl.exe -d $Distro -- wslpath -w $wset) -join '').Trim()
Write-Host ("builder-local: WSL part {0:N0} s -> {1}" -f $sw.Elapsed.TotalSeconds, $set)

if (-not $NoDecode -and $Platform -ne 'linux-x64') {
    # The kit's zstd.exe (PIN-v4 zstd-windows-x64), kept in the store per its SHA-256
    $py = Join-Path (Split-Path $repo -Parent) 'tools-venv\Scripts\python.exe'
    if (-not (Test-Path $py)) { $py = 'python' }
    $sqb = Join-Path $repo 'tools\release\squadala_builder.py'
    $pin = Join-Path $repo 'hookshot\PIN-v4'
    $z = (& $py -I $sqb zstd-pin --pin $pin --platform windows-x64).Split(' ')
    $zdir = Join-Path $Out ('tools\zstd-' + $z[1].Substring(0, 12))
    $zexe = Join-Path $zdir $z[2]
    if (-not (Test-Path $zexe)) {
        New-Item -ItemType Directory -Force -Path $zdir | Out-Null
        $zip = Join-Path $zdir 'zstd.zip'
        Invoke-WebRequest -UseBasicParsing -Uri $z[0] -OutFile $zip
        if ((Get-FileHash $zip -Algorithm SHA256).Hash.ToLowerInvariant() -ne $z[1]) { Remove-Item $zip; throw 'zstd zip: SHA-256 differs from PIN-v4' }
        Expand-Archive $zip -DestinationPath $zdir -Force
        Remove-Item $zip
    }
    # The stock Windows program the WSL build fetched (its bases folder)
    $root = ((& wsl.exe -d $Distro -- bash -c 'echo "${SQB_LOCAL_ROOT:-$HOME/sqb-local}"') -join '').Trim()
    $bases = ((& wsl.exe -d $Distro -- wslpath -w "$root/windows-x64/bases") -join '').Trim()
    $first = ((& $py -I $sqb bases --pin $pin --platform windows-x64) | Select-Object -First 1).Split(' ')[3]
    $files = Join-Path $set 'windows-x64'
    $test = Join-Path $repo 'tools\release\tests\longshot_delta_test.ps1'
    & powershell -NoProfile -ExecutionPolicy Bypass -File $test -Zstd $zexe -Stock (Join-Path $bases $first) -Manifest (Join-Path $files 'squadala-builders.json') -Files $files -Prior (((& wsl.exe -d $Distro -- wslpath -w "$root/windows-x64/prior") -join '').Trim())
    if ($LASTEXITCODE) { Write-Host 'builder-local: kit decode check FAILED'; exit 1 }
    Write-Host 'builder-local: kit decode check passed'
}
# Row bs-8: the set into the store as kind 'builders' (store\builders\<key>\<version>\, what kit.ps1 and coord's
# fetch-builders read first), keyed by the commit's builder inputs. Not for -Dirty (the bytes are not that commit's),
# not for one platform (a set has both), not when OOT_STORE=off or this checkout has no tools\dev\store.py.
$storePy = Join-Path $repo 'tools\dev\store.py'
if ($Dirty -or $Platform -ne 'both' -or $env:OOT_STORE -eq 'off' -or -not (Test-Path $storePy)) {
    Write-Host 'builder-local: not put in the store (-Dirty, one platform, OOT_STORE=off or no store.py)'
} else {
    $py = Join-Path (Split-Path $repo -Parent) 'tools-venv\Scripts\python.exe'
    if (-not (Test-Path $py)) { $py = 'python' }
    $flat = Join-Path $tmp "put-$PID"
    Remove-Item -Recurse -Force $flat -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force -Path $flat | Out-Null
    try {
        Copy-Item (Join-Path $set 'squadala-builders.json') $flat
        foreach ($p in 'windows-x64', 'linux-x64') {
            Get-ChildItem -File (Join-Path $set $p) -Filter 'squadala-builder-*' | ForEach-Object {
                New-Item -ItemType HardLink -Path (Join-Path $flat $_.Name) -Target $_.FullName | Out-Null
            }
        }
        & $py -I $storePy put builders --dir $flat --repo $repo --rev $commit
        if ($LASTEXITCODE) { Write-Host 'builder-local: store put FAILED'; exit 1 }
    } finally { Remove-Item -Recurse -Force $flat -ErrorAction SilentlyContinue }
}
Write-Host ("builder-local: done in {0:N0} s" -f $sw.Elapsed.TotalSeconds)
$set
