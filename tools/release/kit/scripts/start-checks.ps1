# The checks "Start Squadala.bat" (start.ps1) runs before the game starts, one function each, so
# tools/release/tests/launch_test.ps1 can try each case without a game. Each says what is wrong in
# plain words; start.ps1 decides what to do about it.

# What one game takes (docs/play-lan.md: "Each copy takes about 10 GB of RAM").
$script:KitGameMemoryGB = 10

# Windows' memory now, in bytes: @{ Ram; Limit (commit limit: RAM + page file); Free (of that limit) }; $null when it
# cannot be read. GlobalMemoryStatusEx without Add-Type or WMI (either adds up to a second to a start).
function Get-KitMemoryStatus {
    $block = [IntPtr]::Zero
    try {
        if (-not $global:KitMemoryType) {
            $assembly = [AppDomain]::CurrentDomain.DefineDynamicAssembly((New-Object System.Reflection.AssemblyName 'KitMemory'), [System.Reflection.Emit.AssemblyBuilderAccess]::Run)
            $type = $assembly.DefineDynamicModule('KitMemory').DefineType('KitMemory', 'Public')
            $method = $type.DefinePInvokeMethod('GlobalMemoryStatusEx', 'kernel32.dll', 'Public, Static', 'Standard', [bool], [type[]]@([IntPtr]), 'Winapi', 'Auto')
            $method.SetImplementationFlags('PreserveSig')
            $global:KitMemoryType = $type.CreateType()
        }
        $block = [System.Runtime.InteropServices.Marshal]::AllocHGlobal(64)   # (MEMORYSTATUSEX; TotalPhys 8, TotalPageFile 24, AvailPageFile 32)
        [System.Runtime.InteropServices.Marshal]::WriteInt32($block, 64)
        if (-not $global:KitMemoryType::GlobalMemoryStatusEx($block)) { return $null }
        $read = { param($at) [double][System.Runtime.InteropServices.Marshal]::ReadInt64($block, $at) }
        return @{ Ram = (& $read 8); Limit = (& $read 24); Free = (& $read 32) }
    } catch { return $null }
    finally { if ($block -ne [IntPtr]::Zero) { [System.Runtime.InteropServices.Marshal]::FreeHGlobal($block) } }
}

# What can still be given out now; $null when unread. KIT_FREE_MEMORY_GB: tests.
function Get-KitFreeMemory {
    if ($env:KIT_FREE_MEMORY_GB) { return [double]$env:KIT_FREE_MEMORY_GB * 1GB }
    $m = Get-KitMemoryStatus
    if ($m) { return $m.Free }
    return $null
}

# The most the page file may grow to, in bytes. By hand: its maximum sizes. Sized by Windows: 3 x RAM or 4 GB,
# whichever is more, and at most an eighth of its drive (Microsoft, "page files": system-managed size).
function Get-KitPageFileLimit([string[]]$Entries, [bool]$ByHand, [double]$Ram, [double]$DriveSize) {
    if (-not $ByHand) { return [math]::Min([math]::Max(3 * $Ram, 4GB), $DriveSize / 8) }
    $sum = [double]0
    foreach ($e in @($Entries)) { if ("$e" -match '\s(\d+)\s*$') { $sum += [double]$Matches[1] * 1MB } }
    return $sum
}

# The page file as set in Windows: @{ ByHand (fixed sizes, or none at all); Drive ('C:'); DriveFree (bytes);
# Room (bytes it may still grow by, the drive's free space not counted in) }.
# $Entries: the PagingFiles setting, "<path> <initial MB> <maximum MB>" each (no sizes, or 0 0: Windows sizes it).
function Get-KitPageFile([string[]]$Entries = $null, [string[]]$Existing = $null) {
    if ($null -eq $Entries) {
        $key = Get-ItemProperty -LiteralPath 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management' -ErrorAction Stop
        $Entries = @($key.PagingFiles); $Existing = @($key.ExistingPageFiles)
    }
    $set = @($Entries | Where-Object { $_ })
    $managed = @($set | Where-Object { $_ -notmatch '\s[1-9]\d*\s+\d+\s*$' -and $_ -notmatch '\s\d+\s+[1-9]\d*\s*$' })
    $drive = $env:SystemDrive
    foreach ($path in @($Existing) + $set) {
        if ("$path" -match '([A-Za-z]:)\\') { $drive = $Matches[1].ToUpperInvariant(); break }
    }
    $byHand = ($managed.Count -eq 0)
    $free = $null
    $room = 0
    try {
        $info = New-Object System.IO.DriveInfo $drive
        $free = $info.AvailableFreeSpace
        $m = Get-KitMemoryStatus
        if ($m) { $room = [math]::Max(0, (Get-KitPageFileLimit $set $byHand $m.Ram $info.TotalSize) - ($m.Limit - $m.Ram)) }
    } catch { }
    @{ ByHand = $byHand; Drive = $drive; DriveFree = $free; Room = $room }
}

# '' or one line: less memory free now than $Players games need, counting what the page file may still grow by on
# its drive (Windows grows it by itself before a game would close). Warn only, never a stop.
function Get-KitMemoryProblem([int]$Players, $Free = (Get-KitFreeMemory), [scriptblock]$PageFile = { Get-KitPageFile }) {
    if ($Players -lt 1 -or $null -eq $Free) { return '' }
    $need = [double]$Players * $script:KitGameMemoryGB * 1GB
    if ($Free -ge $need) { return '' }
    $todo = 'close other programs'
    try {
        $file = & $PageFile
        $grow = [double]$file.Room
        $full = $null -ne $file.DriveFree -and $file.DriveFree -lt $grow
        if ($full) { $grow = [double]$file.DriveFree }
        $Free += $grow
        if ($Free -ge $need) { return '' }
        if ($file.ByHand) { $todo += ', or let Windows manage the page file (it is set by hand)' }
        elseif ($full) { $todo += ", or free space on drive $($file.Drive) (too full for the page file to grow)" }
    } catch { }
    $games = if ($Players -eq 1) { '1 game' } else { "$Players games" }
    "Not enough free memory for $games (about $($Players * $script:KitGameMemoryGB) GB needed, $([math]::Floor($Free / 1GB)) GB free: RAM + page file). The game may close: $todo."
}

function Show-KitMemoryProblem([int]$Players) {
    $line = Get-KitMemoryProblem $Players
    if ($line) { Write-Host $line -ForegroundColor Yellow }
}

# True when the kit runs from inside a zip: Windows unpacks a file started from an open zip into a
# temp folder (Temp1_<name>.zip, or a folder named like the zip) and runs it from there.
function Test-KitInZip([string]$Kit, [string]$Temp = $env:TEMP) {
    $full = [System.IO.Path]::GetFullPath($Kit).TrimEnd('\')
    foreach ($part in $full.Split('\')) {
        if ($part -match '(?i)\.zip$' -or $part -match '(?i)^Temp\d+_') { return $true }
    }
    if ($Temp) {
        $t = [System.IO.Path]::GetFullPath($Temp).TrimEnd('\') + '\'
        if (($full + '\').StartsWith($t, [StringComparison]::OrdinalIgnoreCase)) { return $true }
    }
    return $false
}

# The OneDrive folders of this user (Desktop and Documents are often in one).
function Get-KitOneDriveRoots {
    @($env:OneDrive, $env:OneDriveConsumer, $env:OneDriveCommercial) | Where-Object { $_ } | Sort-Object -Unique
}

# Why this folder is a bad place for the game build, or '':
#   'onedrive' inside OneDrive (it would upload the 60 GB the build writes, and its online-only files break it)
#   'unicode'  letters outside plain ASCII in the path (Hookshot's build tools cannot take them)
#   'long'     a path so long the build's deep folders pass Windows' 260-letter limit (over 80 letters; set for a 0.13
#              kit that builds the game in itself. start.ps1 passes the top, the folder the player picked, for every layout)
# Spaces are fine (the test kits ran in "OOT REMAKE\coop-kit\...").
function Get-KitPathProblem([string]$Kit, [string[]]$OneDriveRoots = @(Get-KitOneDriveRoots)) {
    $full = [System.IO.Path]::GetFullPath($Kit).TrimEnd('\')
    foreach ($root in $OneDriveRoots) {
        $r = [System.IO.Path]::GetFullPath($root).TrimEnd('\')
        if (($full + '\').StartsWith($r + '\', [StringComparison]::OrdinalIgnoreCase)) { return 'onedrive' }
    }
    if ($full -match '\\OneDrive( - [^\\]+)?(\\|$)') { return 'onedrive' }
    if ($full -match '[^\x20-\x7E]') { return 'unicode' }
    if ($full.Length -gt 80) { return 'long' }
    return ''
}

function Get-KitPathProblemText([string]$Problem) {
    switch ($Problem) {
        'onedrive' { 'This folder is in OneDrive. The game build writes about 60 GB, which OneDrive would try to upload, and OneDrive''s online-only files break the build.' }
        'unicode' { 'This folder''s path has letters the game build cannot handle (only plain A-Z letters, digits and spaces work).' }
        'long' { 'This folder''s path is too long for the game build (Windows allows 260 letters, and the build goes many folders deep).' }
        'readonly' { 'This folder cannot be written to without administrator rights (for example under Program Files).' }
        default { '' }
    }
}

# True when this user can write in the kit folder (no admin rights needed or used).
function Test-KitWritable([string]$Kit) {
    $probe = Join-Path $Kit ('logs\write-test-' + [Guid]::NewGuid().ToString('N').Substring(0, 8) + '.tmp')
    try {
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $probe) -ErrorAction Stop | Out-Null
        [System.IO.File]::WriteAllText($probe, 'ok')
        Remove-Item -LiteralPath $probe -Force -ErrorAction SilentlyContinue
        return $true
    } catch { return $false }
}

# A short folder for the kit when this one cannot be used: C:\Squadala (a new name when that one is taken
# by something else), else C:\Users\Public\Squadala. Both are plain ASCII and outside OneDrive.
function Get-KitMoveTarget([string[]]$Bases = @("$env:SystemDrive\Squadala", "$env:SystemDrive\Users\Public\Squadala")) {
    foreach ($base in $Bases) {
        for ($i = 1; $i -le 9; $i++) {
            $d = if ($i -eq 1) { $base } else { "$base-$i" }
            if (-not (Test-Path -LiteralPath $d)) { return $d }
            if (-not @(Get-ChildItem -LiteralPath $d -Force -ErrorAction SilentlyContinue)) { return $d }
        }
    }
    return ''
}

# The kit's own files (MANIFEST.txt) that are not there. A missing .exe or .dll is most often an
# antivirus quarantine; anything else a damaged unpack.
function Get-KitMissingFiles([string]$Kit) {
    $manifest = Join-Path $Kit 'MANIFEST.txt'
    if (-not (Test-Path -LiteralPath $manifest)) { return @() }
    $lines = @(Get-Content -LiteralPath $manifest | Where-Object { $_ -and $_ -notmatch '^#' })
    # (a clean kit's MANIFEST.txt, in its home "Squadala files", is TOP-relative: "Squadala files\scripts\start.ps1",
    # "Tools\Revert.bat"; design-kit-cleanup K2)
    $base = [System.IO.Path]::GetFullPath($Kit).TrimEnd('\')
    if ((Split-Path -Leaf $base) -ieq 'Squadala files' -and @($lines | Where-Object { $_ -like 'Squadala files\*' }).Count) { $base = Split-Path -Parent $base }
    # An update that was stopped half way (update.ps1 update-in-progress.txt, at the top): MANIFEST.txt is still the old
    # version's while some of its files are gone already; the update check of this start finishes it (play.ps1).
    if (Test-Path -LiteralPath (Join-Path $base 'update-in-progress.txt')) { return @() }
    # (Squadala.exe, the launcher window, is never needed to start: Get-KitLauncherGone says it in one line)
    @($lines | Where-Object { $_ -ine 'Squadala.exe' -and -not (Test-Path -LiteralPath (Join-Path $base $_)) })
}

# Squadala.exe (design-launcher-exe-0144) listed in MANIFEST.txt but gone (an antivirus took it): one line, the start goes
# on ("Start Squadala.bat" is the same start). '' when it is there or not listed.
function Get-KitLauncherGone([string]$Kit) {
    $manifest = Join-Path $Kit 'MANIFEST.txt'
    if (-not (Test-Path -LiteralPath $manifest)) { return '' }
    if (-not @(Get-Content -LiteralPath $manifest | Where-Object { $_ -ieq 'Squadala.exe' }).Count) { return '' }
    $base = Split-Path -Parent ([System.IO.Path]::GetFullPath($Kit).TrimEnd('\'))
    if (Test-Path -LiteralPath (Join-Path $base 'Squadala.exe')) { return '' }
    return 'Squadala.exe is gone from this kit (most likely your antivirus took it): "Start Squadala.bat" starts the same way.'
}

function Get-KitMissingFilesText([string[]]$Missing) {
    $bin = @($Missing | Where-Object { $_ -match '(?i)\.(exe|dll)$' })
    $first = ($Missing | Select-Object -First 3) -join ', '
    if ($bin) {
        return @(
            "Your antivirus has most likely removed a file of this kit: $first.",
            'Windows Security: Virus & threat protection > Protection history: restore it, and add this kit''s folder under',
            '"Exclusions". Or unzip the kit again. Then start "Start Squadala.bat" again.')
    }
    return @("Files of this kit are missing ($first): the unzip did not finish. Unzip the kit again, then start ""Start Squadala.bat"".")
}

# The Visual C++ runtime the co-op module and the server need: the DLLs not in the kit's hookshot\ folder
# nor in Windows (a kit ships them; an antivirus or a partial unzip may lose them).
function Get-KitMissingRuntime([string]$Kit, [string]$System32 = "$env:SystemRoot\System32") {
    @('vcruntime140.dll', 'vcruntime140_1.dll', 'msvcp140.dll') | Where-Object {
        -not (Test-Path -LiteralPath (Join-Path $Kit "hookshot\$_")) -and -not (Test-Path -LiteralPath (Join-Path $System32 $_))
    }
}

# A built game whose files are gone (coop-built-from.txt is there, longshot.exe or the co-op module is not):
# an antivirus took them. Said, not rebuilt (a rebuild is 45 minutes and would be taken again).
function Get-KitGameQuarantined([string]$Game) {
    if (-not (Test-Path -LiteralPath (Join-Path $Game 'coop-built-from.txt'))) { return '' }
    $exe = Get-KitHookshotExe $Game -Old
    if (-not $exe) { return 'longshot.exe' }
    if (-not (Test-Path -LiteralPath (Join-Path (Split-Path -Parent $exe) 'hookshot_coop.dll'))) { return 'hookshot_coop.dll' }
    return ''
}

# One start at a time per kit folder: a second double-click while the first window is still busy (an
# update, the first game build) gets $null. The mutex goes when its window closes.
function Enter-KitStartLock([string]$Kit) {
    $full = [System.IO.Path]::GetFullPath($Kit).TrimEnd('\').ToLowerInvariant()
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $id = -join ($sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes($full)) | Select-Object -First 8 | ForEach-Object { $_.ToString('x2') })
    $created = $false
    $m = New-Object System.Threading.Mutex($true, "Local\OoT-Coop-Start-$id", [ref]$created)
    if ($created) { return $m }
    try { if ($m.WaitOne(0)) { return $m } } catch [System.Threading.AbandonedMutexException] { return $m }
    $m.Dispose()
    return $null
}

# Is $Dir a kit folder that is there now (its VERSION.txt)? $false, never a throw, for a folder on a drive that is gone.
function Test-KitListedKit([string]$Dir) {
    try {
        if (-not $Dir -or ($Dir -match '^([A-Za-z]):' -and -not (Get-PSDrive -Name $Matches[1] -PSProvider FileSystem -ErrorAction SilentlyContinue))) { return $false }
        return [bool](Test-Path -LiteralPath ([System.IO.Path]::Combine($Dir, 'VERSION.txt')) -PathType Leaf)
    } catch { return $false }
}

# The kit folders started on this PC (one per line in ListFile), this one added. Returns the others still there.
function Register-KitFolder([string]$ListFile, [string]$Kit) {
    $full = [System.IO.Path]::GetFullPath($Kit).TrimEnd('\')
    $all = @()
    if (Test-Path -LiteralPath $ListFile) { $all = @(Get-Content -LiteralPath $ListFile | Where-Object { $_ }) }
    # (row 505: a line on a drive that is gone now, e.g. an unplugged USB drive E:, or one that is no path at all, is
    # dropped, never stops the start: Join-Path throws on a missing drive, so the list was never rewritten and every start
    # and build after it read that line again)
    $others = @($all | Where-Object { $_ -ine $full } | Where-Object { Test-KitListedKit $_ } | Sort-Object -Unique)
    try {
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $ListFile) | Out-Null
        [System.IO.File]::WriteAllLines($ListFile, [string[]](@($others) + $full))
    } catch { }
    return $others
}

# The kit's name line in VERSION.txt ("kit: Squadala-<version> ...", oot-coop-<version> up to v0.11.2), or ''.
function Get-KitName([string]$Kit) {
    if (-not (Test-KitListedKit $Kit)) { return '' }   # (row 505: another kit's folder whose drive is gone: no throw)
    $v = [System.IO.Path]::Combine($Kit, 'VERSION.txt')
    $line = "$(Get-Content -LiteralPath $v -TotalCount 1)"
    if ($line -match '^kit:\s*(\S+)') { return $Matches[1] }
    return ''
}

# The game file another kit on this PC was built from, for a new kit that has none yet, so the new kit
# asks no question. Returns the path taken, or ''.
function Copy-KitGameFilesFrom([string]$Kit, [string[]]$Others) {
    $mine = Join-Path $Kit 'hookshot\game-files.txt'
    if (Test-Path -LiteralPath $mine) { return '' }
    foreach ($o in $Others) {
        if (-not (Test-KitListedKit $o)) { continue }   # (row 505: a kit whose drive is gone is skipped)
        $theirs = [System.IO.Path]::Combine($o, 'hookshot\game-files.txt')
        if (-not (Test-Path -LiteralPath $theirs)) { continue }
        $g = "$(Get-Content -LiteralPath $theirs -TotalCount 1)".Trim()
        if ($g -and (Test-Path -LiteralPath $g)) {
            try {
                New-Item -ItemType Directory -Force -Path (Split-Path -Parent $mine) | Out-Null
                [System.IO.File]::WriteAllText($mine, "$g`n")
                return $g
            } catch { return '' }
        }
    }
    return ''
}
