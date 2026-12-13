# The checks "Start Squadala.bat" (start.ps1) runs before the game starts, one function each, so
# tools/release/tests/launch_test.ps1 can try each case without a game. Each says what is wrong in
# plain words; start.ps1 decides what to do about it.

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
    @($lines | Where-Object { -not (Test-Path -LiteralPath (Join-Path $base $_)) })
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
# Memory (issue 242, bot-tracker row 893: games closed with under 1 GB of memory left; the game's own warning,
# lichii/hook/coop_mem_probe.h, comes a minute before it closes). Said once before the games start, never a stop.
# The need per game is the docs' own figure (docs/play-lan.md: "Each copy takes about 10 GB of RAM"; the Linux twin
# is lib.sh kit_memory_problem): change it there too.
$script:KitMemoryPerGameGB = 10

# What Get-KitMemoryProblem needs, read on this PC, or $null: FreeMB (the commit Windows can still give: RAM + page
# file, what running games, a second kit's included, already hold is taken off), RamMB, and each page file (Drive, NowMB,
# MaxMB the most it may grow to, ByHand: sizes set by hand). Win32_OperatingSystem takes about 1 s, so play.ps1 runs
# this in the background from its start (Start-KitMemoryRead) and takes the answer when the games start.
$script:KitMemoryRead = {
    try {
        $os = Get-CimInstance Win32_OperatingSystem -ErrorAction Stop
        $ram = [double]$os.TotalVisibleMemorySize / 1KB
        $now = @{}
        foreach ($u in @(Get-CimInstance Win32_PageFileUsage -ErrorAction SilentlyContinue)) {
            if ($u.Name) { $now[$u.Name.Substring(0, 1).ToUpperInvariant()] = [double]$u.AllocatedBaseSize }
        }
        $lines = @((Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management' -ErrorAction Stop).PagingFiles)
        $files = @()
        foreach ($l in $lines) {
            # "C:\pagefile.sys 4096 8192" set by hand; "C:\pagefile.sys 0 0" or no sizes: Windows sizes it;
            # "?:\pagefile.sys": Windows manages every drive's (then the drives Win32_PageFileUsage names)
            $p = "$l".Trim() -split '\s+'
            if (-not $p[0]) { continue }
            $min = if ($p.Count -gt 1) { [double]$p[1] } else { 0 }
            $max = if ($p.Count -gt 2) { [double]$p[2] } else { 0 }
            $byHand = ($min -gt 0 -or $max -gt 0)
            $drives = if ($p[0].StartsWith('?')) { @($now.Keys) } else { @($p[0].Substring(0, 1).ToUpperInvariant()) }
            if (-not $drives.Count) { $drives = @("$env:SystemDrive".Substring(0, 1)) }
            foreach ($d in $drives) {
                $di = New-Object System.IO.DriveInfo $d
                $files += @{ Drive = $d; NowMB = $(if ($now.ContainsKey($d)) { $now[$d] } else { $min }); MaxMB = $(if ($byHand) { [math]::Max($min, $max) } else { 0 })
                    ByHand = $byHand; DriveFreeMB = [double]$di.AvailableFreeSpace / 1MB; DriveSizeMB = [double]$di.TotalSize / 1MB }
            }
        }
        @{ FreeMB = [double]$os.FreeVirtualMemory / 1KB; RamMB = $ram; PageFiles = $files }
    } catch { $null }
}
function Start-KitMemoryRead {
    try { $ps = [powershell]::Create().AddScript($script:KitMemoryRead.ToString()); return @{ PS = $ps; Handle = $ps.BeginInvoke() } } catch { return $null }
}
# The answer of Start-KitMemoryRead, waited for $WaitMs at most (the start is never held up longer), else $null.
function Receive-KitMemoryRead($Read, [int]$WaitMs = 200) {
    if (-not $Read) { return $null }
    try {
        if (-not $Read.Handle.AsyncWaitHandle.WaitOne($WaitMs)) { return $null }
        $out = @($Read.PS.EndInvoke($Read.Handle))
        $Read.PS.Dispose()
        if ($out.Count -and $out[-1] -is [hashtable]) { return $out[-1] } else { return $null }
    } catch { return $null }
}

# '' when this PC has the memory for $Games games now, else one line: what is free, what they need, what to do. A page
# file may still grow (Windows: up to 3 x RAM or 4 GB, at most an eighth of its drive; by hand: to its maximum), as
# far as its drive has room: that counts as free. No reading ($null): ''.
function Get-KitMemoryProblem([int]$Games, $Memory) {
    try {
        if (-not $Memory -or $null -eq $Memory.FreeMB -or $Games -lt 1) { return '' }
        $free = [double]$Memory.FreeMB
        $tight = ''   # (a drive whose free space stops a page file growing)
        $byHand = $false
        $files = @($Memory.PageFiles | Where-Object { $_ })
        foreach ($f in $files) {
            if ($f.ByHand) { $byHand = $true; $cap = [double]$f.MaxMB }
            else { $cap = [math]::Min([math]::Max(3 * [double]$Memory.RamMB, 4096), [double]$f.DriveSizeMB / 8) }
            $room = [math]::Max(0, $cap - [double]$f.NowMB)
            if ($room -gt [double]$f.DriveFreeMB) { $room = [math]::Max(0, [double]$f.DriveFreeMB); if (-not $f.ByHand -and -not $tight) { $tight = $f.Drive } }
            $free += $room
        }
        $needGB = $Games * $script:KitMemoryPerGameGB
        if ($free -ge $needGB * 1024) { return '' }
        $what = if (-not $files.Count) { ', or turn the page file on: let Windows manage its size (Windows search: "View advanced system settings", Performance Settings, Advanced, Virtual memory)' }
            elseif ($byHand) { ', or let Windows manage the page file size (Windows search: "View advanced system settings", Performance Settings, Advanced, Virtual memory)' }
            elseif ($tight) { ", or free space on drive $($tight): the page file grows there" }
            else { '' }
        $need = if ($Games -eq 1) { '1 game needs' } else { "$Games games need" }
        return ('Low memory: this PC has about {0:N1} GB free (RAM + page file); {1} about {2} GB, so a game may close. Close other programs{3}.' -f ($free / 1024), $need, $needGB, $what)
    } catch { return '' }
}
