# Builds the puppet Link packs from this PC's own copy of the game into the kit's
# emulator (a LayeredFS mod in the emulator's load folder). Nothing from the game is in
# the kit: the packs are made here, from your game's .nup file (read directly, no keys
# needed) or a RomFS dump, and stay on this PC.
# Usage: make-puppet-pack.cmd                          finds the .nup or dump, else asks
#        make-puppet-pack.cmd -Romfs <.nup or folder>  no questions
param([string]$Romfs = '')
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'kit-paths.ps1')
$kit = Split-Path -Parent $PSScriptRoot
$user = Join-Path $kit 'emulator\user'
$tool = Join-Path $kit 'tools\puppet_pack\build.py'
if (-not (Test-Path $tool)) { Write-Host "Not found: $tool"; exit 1 }

# A copied kit must write into its own load folder, not the first copy's.
$fixed = Repair-KitPaths $user
if ($fixed) { Write-Host "This kit was copied: pointed $($fixed -join ', ') at $user" }

# Python: the one in the kit, else the PC's own.
$python = $null
$bundled = Join-Path $kit 'python\python.exe'
if (Test-Path $bundled) { $python = @($bundled) }
elseif (Get-Command py.exe -ErrorAction SilentlyContinue) { $python = @('py.exe', '-3') }
elseif (Get-Command python.exe -ErrorAction SilentlyContinue) { $python = @('python.exe') }
if (-not $python) {
    Write-Host 'No Python found. Install Python 3 from python.org, then in a Command Prompt:'
    Write-Host '  py -m pip install zstandard numpy   (numpy: the character voices; without it they are silent)'
    exit 1
}
$exe = $python[0]; $pre = @($python | Select-Object -Skip 1)
# Windows PowerShell stops on a native program's error output under 'Stop'; this one
# is expected (no zstandard), so let it through.
$ErrorActionPreference = 'Continue'
& $exe @pre -c 'import zstandard' 2>$null
$ErrorActionPreference = 'Stop'
if ($LASTEXITCODE -ne 0) {
    Write-Host 'Python is missing the zstandard package. In a Command Prompt:'
    Write-Host "  $($python -join ' ') -m pip install zstandard"
    exit 1
}
# numpy only makes the character voices from your game's own clips (docs/puppet.md); the pack itself needs only
# zstandard (as in 0.11.12). Without numpy, try pip once (short time limit: an offline PC must not wait); else the
# pack is made anyway and those characters are silent (build.py: voices.silent(), never Link's clips, never a stop).
$ErrorActionPreference = 'Continue'
& $exe @pre -c 'import numpy' 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host 'Python is missing the numpy package (it makes the character voices). Trying pip ...'
    & $exe @pre -m pip install --user --disable-pip-version-check --retries 1 --timeout 15 numpy *>$null
    & $exe @pre -c 'import numpy' 2>$null
    if ($LASTEXITCODE -ne 0) {
        Write-Host 'numpy could not be installed: the pack is made, and Character Select''s characters are silent.'
        Write-Host "  For their voices, in a Command Prompt: $($python -join ' ') -m pip install numpy, then run make-puppet-pack.cmd again."
    }
}
$ErrorActionPreference = 'Stop'

# The game check: finds the game's .nup in the emulator's game list folders, else the
# emulator's RomFS dump, and says, one line per problem, what is wrong and what to do.
$check = Join-Path $kit 'tools\puppet_pack\dumpcheck.py'
function Test-Dump([string[]]$More) {
    $out = & $exe @pre -I $check --user-dir $user @More
    $code = $LASTEXITCODE
    $found = $null
    foreach ($line in $out) {
        if ($line -like 'romfs=*') { $found = $line.Substring(6) } else { Write-Host $line }
    }
    return @{ Code = $code; Romfs = $found }
}

if (-not $Romfs) {
    $r = Test-Dump @()
    if ($r.Code -eq 0) {
        $Romfs = $r.Romfs
        Write-Host "Found the game files: $Romfs"
    } else {
        Write-Host ''
        Write-Host "Type (or drag in here) your game's .nup file, or the folder of a RomFS dump (the one that holds Pack, Model, AS, RSDB and System); press Enter to stop."
        $answer = Read-Host 'Game .nup or romfs folder'
        if (-not $answer) { exit 1 }
        $Romfs = $answer.Trim().Trim('"')
    }
}
$r = Test-Dump @('--romfs', $Romfs)
if ($r.Code -ne 0) { Write-Host 'Fix it as above, then run make-puppet-pack.cmd again.'; exit 1 }
$Romfs = $r.Romfs

# The longest file it writes; Python (and the emulator) cannot use paths past 259
# characters unless Windows long paths are on.
$loadDir = Get-KitLoadDir $user
$longest = Join-Path $loadDir '0400486024DEC000\coop-puppet\romfs\System\Resource\ResourceSizeTable.Product.111.Nin_Ounce_NVN2.rsizetable.zs.tmp'
if ($longest.Length -gt 259) {
    Write-Host "The kit folder is too deep for Windows ($($longest.Length) characters in the longest path, 259 at most)."
    Write-Host 'Move the kit to a shorter folder, for example C:\Squadala, and run this again.'
    exit 1
}

Write-Host "Building the puppet packs into $loadDir ..."
# --enemy-forms: enemy forms are on from 0.14.0 (kit-paths.ps1 Get-KitPackArgs has it too).
# --voice-cache (row 490): the Character Select voices made once are kept in hookshot\voice-cache (no MANIFEST names it,
# so an update keeps it) and put back instead of made again.
& $exe @pre -I $tool --romfs $Romfs --user-dir $user --enemy-forms --voice-cache (Join-Path $kit 'hookshot\voice-cache')
if ($LASTEXITCODE -ne 0) { Write-Host "The pack build failed ($LASTEXITCODE)."; exit 1 }
Write-Host 'Done. Start Host.bat or Join.bat; the emulator log shows "LayeredFS patches applied" when it loads the game.'
