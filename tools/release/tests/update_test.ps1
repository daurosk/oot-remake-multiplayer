# Tests for the kit updater (tools/release/kit/scripts/update.ps1 and Update.bat).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\update_test.ps1
# Unit tests of the version order, the release choice, the player's paths and the
# coop-options.ini merge, then whole updates of a small fake kit from a local fake release
# (no network): a good one, a damaged download, a file that cannot be replaced, and the
# one-file Update.bat. Exits 1 when a check fails.
$ErrorActionPreference = 'Stop'
$release = Split-Path -Parent $PSScriptRoot
$updater = Join-Path $release 'kit\scripts\update.ps1'
. $updater -NoRun

$failed = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}

# --- Versions
Check ((Compare-KitVersion 'v0.1.0-beta2' 'v0.1.0-beta10') -eq -1) 'beta2 is older than beta10'
Check ((Compare-KitVersion 'v0.1.0-beta10' 'v0.1.0-beta2') -eq 1) 'beta10 is newer than beta2'
Check ((Compare-KitVersion 'v0.1.0-beta2' 'v0.1.0') -eq -1) 'a test build is older than its release'
Check ((Compare-KitVersion 'v0.1.0' 'v0.1.1-beta1') -eq -1) 'v0.1.0 is older than v0.1.1-beta1'
Check ((Compare-KitVersion 'v0.2.0' 'v0.10.0') -eq -1) 'numbers compare as numbers'
Check ((Compare-KitVersion 'v0.1.0-beta2' 'v0.1.0-beta2') -eq 0) 'the same version'
Check ((Compare-KitVersion '' 'v0.1.0-beta1') -eq -1) 'a kit with no release is older than any release'
Check ((Compare-KitVersion 'v0.1.0-beta1' 'nightly') -eq 1) 'a tag that is no version counts as the oldest'
# The names from 0.10.1 on (SemVer: 0.<test number>.<hotfix>): newer than every old v0.1.0-<build> tag (such as
# the old test names, shaped as v0.1.0-beta10 here), and in order among themselves.
Check ((Compare-KitVersion 'v0.10.1' 'v0.1.0-beta10') -eq 1) 'v0.10.1 is newer than an old v0.1.0-<build> tag'
Check ((Compare-KitVersion 'v0.1.0-beta10' 'v0.10.1') -eq -1) 'an old v0.1.0-<build> tag is older than v0.10.1'
Check ((Compare-KitVersion 'v0.11.0' 'v0.10.1') -eq 1) 'v0.11.0 is newer than v0.10.1'
Check ((Compare-KitVersion 'v0.11.1' 'v0.11.0') -eq 1) 'a hotfix v0.11.1 is newer than v0.11.0'
# 0.12.0, the release after 0.11.12: newer than every 0.11.x (two-digit hotfix parts too), older than a later 0.12.x.
Check ((Compare-KitVersion 'v0.12.0' 'v0.11.12') -eq 1) 'v0.12.0 is newer than v0.11.12'
Check ((Compare-KitVersion 'v0.15.0' 'v0.14.3') -eq 1) 'v0.15.0 is newer than v0.14.3 (a minor bump, the 0.15.0 update)'
Check ((Compare-KitVersion 'v0.14.3' 'v0.15.0') -eq -1) 'v0.14.3 is older than v0.15.0'
Check ((Compare-KitVersion 'v0.15.1' 'v0.15.0') -eq 1) 'v0.15.1 is newer than v0.15.0'
Check ((Compare-KitVersion 'v0.11.12' 'v0.12.0') -eq -1) 'v0.11.12 is older than v0.12.0'
Check ((Compare-KitVersion 'v0.12.0' 'v0.11.99') -eq 1) 'v0.12.0 is newer than any v0.11.x'
Check ((Compare-KitVersion 'v0.12.0-test-1234abcd' 'v0.11.12') -eq 1) 'a v0.12.0 test kit is newer than v0.11.12'
Check ((Compare-KitVersion 'v0.13.0' 'v0.12.0') -eq 1) 'v0.13.0 is newer than v0.12.0'
$r0120 = Select-KitRelease @(
    [pscustomobject]@{ tag_name = 'v0.11.12'; draft = $false; html_url = 'p/v0.11.12'; assets = @(
        [pscustomobject]@{ name = 'Squadala-v0.11.12-windows.zip'; browser_download_url = 'dl/a'; size = 1 },
        [pscustomobject]@{ name = 'Squadala-v0.11.12-windows.zip.sha256'; browser_download_url = 'dl/b'; size = 1 }) },
    [pscustomobject]@{ tag_name = 'v0.12.0'; draft = $false; html_url = 'p/v0.12.0'; assets = @(
        [pscustomobject]@{ name = 'Squadala-v0.12.0-windows.zip'; browser_download_url = 'dl/c'; size = 1 },
        [pscustomobject]@{ name = 'Squadala-v0.12.0-windows.zip.sha256'; browser_download_url = 'dl/d'; size = 1 }) },
    [pscustomobject]@{ tag_name = 'v0.11.9'; draft = $false; html_url = 'p/v0.11.9'; assets = @(
        [pscustomobject]@{ name = 'Squadala-v0.11.9-windows.zip'; browser_download_url = 'dl/e'; size = 1 },
        [pscustomobject]@{ name = 'Squadala-v0.11.9-windows.zip.sha256'; browser_download_url = 'dl/f'; size = 1 }) })
Check ($r0120 -and $r0120.Tag -eq 'v0.12.0') 'the newest release of v0.11.12, v0.12.0 and v0.11.9 is v0.12.0'

$tmp = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-update-test-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
try {
    # --- VERSION.txt
    $vdir = Join-Path $tmp 'v'
    New-Item -ItemType Directory -Force -Path $vdir | Out-Null
    [System.IO.File]::WriteAllLines((Join-Path $vdir 'VERSION.txt'), [string[]]@('kit: oot-coop-v0.1.0-beta2 (release v0.1.0-beta2)', 'built: x'))
    Check ((Get-KitVersion $vdir) -eq 'v0.1.0-beta2') 'the version from a release kit''s VERSION.txt'
    [System.IO.File]::WriteAllLines((Join-Path $vdir 'VERSION.txt'), [string[]]@('kit: oot-coop-20261109-1805', 'built: x'))
    Check ((Get-KitVersion $vdir) -eq '') 'a dated test kit has no version'
    Check ((Get-KitVersion (Join-Path $tmp 'none')) -eq '') 'no VERSION.txt, no version'

    # --- Choosing the release
    function Rel($Tag, $Draft, [string[]]$Names) {
        [pscustomobject]@{ tag_name = $Tag; draft = $Draft; html_url = "page/$Tag";
            assets = @($Names | ForEach-Object { [pscustomobject]@{ name = $_; browser_download_url = "dl/$_"; size = 1 } }) }
    }
    $list = @(
        (Rel 'v0.1.0-beta2' $false @('oot-coop-v0.1.0-beta2.zip')),
        (Rel 'v0.1.0-beta10' $false @('oot-coop-v0.1.0-beta10.zip', 'oot-coop-v0.1.0-beta10.zip.sha256')),
        (Rel 'v0.1.0-beta3' $false @('oot-coop-v0.1.0-beta3.zip', 'oot-coop-v0.1.0-beta3.zip.sha256')),
        (Rel 'v9.0.0' $true @('oot-coop-v9.0.0.zip', 'oot-coop-v9.0.0.zip.sha256')),
        (Rel 'v0.2.0' $false @('Update.bat'))
    )
    $pick = Select-KitRelease $list
    Check ($pick.Tag -eq 'v0.1.0-beta10') 'the newest release with a zip and a checksum, drafts never'
    Check ($pick.Sum -eq 'dl/oot-coop-v0.1.0-beta10.zip.sha256') 'its checksum file'
    Check ($null -eq (Select-KitRelease @((Rel 'v0.1.0-beta2' $false @('oot-coop-v0.1.0-beta2.zip'))))) 'no release without a checksum'
    # From v0.11.0 the Windows kit is oot-coop-<tag>-windows.zip, and the same file goes up as oot-coop-<tag>.zip too
    # (make_kit_hookshot.ps1) for the kits up to v0.10.1, whose updater looks for that name only.
    $both = @('oot-coop-v0.11.0-windows.zip', 'oot-coop-v0.11.0-windows.zip.sha256', 'oot-coop-v0.11.0.zip', 'oot-coop-v0.11.0.zip.sha256',
              'oot-coop-v0.11.0-linux.zip', 'oot-coop-v0.11.0-linux.zip.sha256', 'Update.bat')
    $pick = Select-KitRelease @((Rel 'v0.10.1' $false @('oot-coop-v0.10.1.zip', 'oot-coop-v0.10.1.zip.sha256')), (Rel 'v0.11.0' $false $both))
    Check ($pick.Tag -eq 'v0.11.0' -and $pick.Zip -eq 'dl/oot-coop-v0.11.0-windows.zip' -and $pick.Sum -eq 'dl/oot-coop-v0.11.0-windows.zip.sha256') 'v0.11.0: the -windows zip is taken when both names are up'
    $pick = Select-KitRelease @((Rel 'v0.11.0' $false @('oot-coop-v0.11.0-windows.zip', 'oot-coop-v0.11.0-windows.zip.sha256', 'oot-coop-v0.11.0-linux.zip', 'oot-coop-v0.11.0-linux.zip.sha256')))
    Check ($pick.Tag -eq 'v0.11.0' -and $pick.Zip -eq 'dl/oot-coop-v0.11.0-windows.zip') 'a release with only the -windows zip is found'
    $pick = Select-KitRelease @((Rel 'v0.11.0' $false @('oot-coop-v0.11.0-windows.zip', 'oot-coop-v0.11.0.zip', 'oot-coop-v0.11.0.zip.sha256')))
    Check ($pick.Zip -eq 'dl/oot-coop-v0.11.0.zip' -and $pick.Sum -eq 'dl/oot-coop-v0.11.0.zip.sha256') 'a -windows zip with no checksum: the old name with its checksum instead'
    Check ($null -eq (Select-KitRelease @((Rel 'v0.11.0' $false @('oot-coop-v0.11.0-linux.zip', 'oot-coop-v0.11.0-linux.zip.sha256'))))) 'the Linux zip is never taken by the Windows updater'
    # What the v0.10.1 kits run (its Select-KitRelease, the exact name only): it sees v0.11.0 through the old name.
    $v0101 = Join-Path $release 'tests\fixtures\update-v0.10.1-select.ps1'
    if (Test-Path -LiteralPath $v0101) {
        $old = & { param($f, $l) . $f; Select-KitRelease $l } $v0101 @((Rel 'v0.10.1' $false @('oot-coop-v0.10.1.zip', 'oot-coop-v0.10.1.zip.sha256')), (Rel 'v0.11.0' $false $both))
        Check ($old.Tag -eq 'v0.11.0' -and $old.Zip -eq 'dl/oot-coop-v0.11.0.zip') 'the v0.10.1 updater finds v0.11.0 by oot-coop-v0.11.0.zip'
        $old = & { param($f, $l) . $f; Select-KitRelease $l } $v0101 @((Rel 'v0.11.0' $false @('oot-coop-v0.11.0-windows.zip', 'oot-coop-v0.11.0-windows.zip.sha256')))
        Check ($null -eq $old) 'the v0.10.1 updater cannot see a release with only the -windows zip (why the old name must go up too)'
    } else { Check $false "the v0.10.1 Select-KitRelease fixture is missing ($v0101)" }
    # From v0.11.3 the players' file is Squadala-<tag>-windows.zip, and the same file goes up as oot-coop-<tag>.zip
    # (no oot-coop-<tag>-windows.zip any more): the v0.10.1 updaters take only that name, the v0.11.0 to v0.11.2 ones
    # take it after oot-coop-<tag>-windows.zip.
    $sq = @('Squadala-v0.11.3-windows.zip', 'Squadala-v0.11.3-windows.zip.sha256', 'oot-coop-v0.11.3.zip', 'oot-coop-v0.11.3.zip.sha256',
            'Squadala-v0.11.3-linux.zip', 'Squadala-v0.11.3-linux.zip.sha256', 'oot-coop-v0.11.3-linux.zip', 'oot-coop-v0.11.3-linux.zip.sha256', 'Update.bat')
    $pick = Select-KitRelease @((Rel 'v0.11.2' $false $both), (Rel 'v0.11.3' $false $sq))
    Check ($pick.Tag -eq 'v0.11.3' -and $pick.Zip -eq 'dl/Squadala-v0.11.3-windows.zip' -and $pick.Sum -eq 'dl/Squadala-v0.11.3-windows.zip.sha256') 'v0.11.3: the Squadala- zip is taken when both names are up'
    $pick = Select-KitRelease @((Rel 'v0.11.3' $false @('Squadala-v0.11.3-windows.zip', 'Squadala-v0.11.3-windows.zip.sha256')))
    Check ($pick.Zip -eq 'dl/Squadala-v0.11.3-windows.zip') 'a release with only the Squadala- zip is found'
    $pick = Select-KitRelease @((Rel 'v0.11.3' $false @('Squadala-v0.11.3-windows.zip', 'oot-coop-v0.11.3.zip', 'oot-coop-v0.11.3.zip.sha256')))
    Check ($pick.Zip -eq 'dl/oot-coop-v0.11.3.zip') 'a Squadala- zip with no checksum: the old name with its checksum instead'
    Check ($null -eq (Select-KitRelease @((Rel 'v0.11.3' $false @('Squadala-v0.11.3-linux.zip', 'Squadala-v0.11.3-linux.zip.sha256'))))) 'the Squadala- Linux zip is never taken by the Windows updater'
    if (Test-Path -LiteralPath $v0101) {
        $old = & { param($f, $l) . $f; Select-KitRelease $l } $v0101 @((Rel 'v0.10.1' $false @('oot-coop-v0.10.1.zip', 'oot-coop-v0.10.1.zip.sha256')), (Rel 'v0.11.3' $false $sq))
        Check ($old.Tag -eq 'v0.11.3' -and $old.Zip -eq 'dl/oot-coop-v0.11.3.zip') 'the v0.10.1 updater finds v0.11.3 by oot-coop-v0.11.3.zip'
    }
    $v0112 = Join-Path $release 'tests\fixtures\update-v0.11.2-select.ps1'
    if (Test-Path -LiteralPath $v0112) {
        $old = & { param($f, $l) . $f; Select-KitRelease $l } $v0112 @((Rel 'v0.11.2' $false $both), (Rel 'v0.11.3' $false $sq))
        Check ($old.Tag -eq 'v0.11.3' -and $old.Zip -eq 'dl/oot-coop-v0.11.3.zip' -and $old.Sum -eq 'dl/oot-coop-v0.11.3.zip.sha256') 'the v0.11.2 updater finds v0.11.3 by oot-coop-v0.11.3.zip'
        $old = & { param($f, $l) . $f; Select-KitRelease $l } $v0112 @((Rel 'v0.11.3' $false @('Squadala-v0.11.3-windows.zip', 'Squadala-v0.11.3-windows.zip.sha256')))
        Check ($null -eq $old) 'the v0.11.2 updater cannot see a release with only the Squadala- zip (so it takes v0.11.3 first)'
    } else { Check $false "the v0.11.2 Select-KitRelease fixture is missing ($v0112)" }
    # From v0.11.4 a release has only the Squadala- names: the updaters up to v0.11.2 skip it and take v0.11.3 (the last
    # release with oot-coop-<tag>.zip), whose updater then takes v0.11.4; this one takes v0.11.4 straight.
    $r4 = @('Squadala-v0.11.4-windows.zip', 'Squadala-v0.11.4-windows.zip.sha256', 'Squadala-v0.11.4-linux.zip', 'Squadala-v0.11.4-linux.zip.sha256', 'Update.bat')
    $pick = Select-KitRelease @((Rel 'v0.11.3' $false $sq), (Rel 'v0.11.4' $false $r4))
    Check ($pick.Tag -eq 'v0.11.4' -and $pick.Zip -eq 'dl/Squadala-v0.11.4-windows.zip') 'v0.11.4 (Squadala- names only) is taken by this updater (the v0.11.3 one has the same Get-KitReleaseZip)'
    if (Test-Path -LiteralPath $v0112) {
        $old = & { param($f, $l) . $f; Select-KitRelease $l } $v0112 @((Rel 'v0.11.3' $false $sq), (Rel 'v0.11.4' $false $r4))
        Check ($old.Tag -eq 'v0.11.3' -and $old.Zip -eq 'dl/oot-coop-v0.11.3.zip') 'the v0.11.2 updater skips v0.11.4 (no oot-coop- zip) and takes v0.11.3'
    }
    if (Test-Path -LiteralPath $v0101) {
        $old = & { param($f, $l) . $f; Select-KitRelease $l } $v0101 @((Rel 'v0.11.3' $false $sq), (Rel 'v0.11.4' $false $r4))
        Check ($old.Tag -eq 'v0.11.3' -and $old.Zip -eq 'dl/oot-coop-v0.11.3.zip') 'the v0.10.1 updater skips v0.11.4 and takes v0.11.3'
    }
    # make_kit_hookshot.ps1 writes only the Squadala- names, and the kit has one start file (the whole path, with a real
    # kit: old_kit_update_test.ps1).
    $mk = [System.IO.File]::ReadAllText((Join-Path $release 'make_kit_hookshot.ps1'))
    Check ($mk.Contains('$name = if ($Release) { "Squadala-$Release" }') -and $mk.Contains('$zip = Join-Path $OutRoot "$name-windows.zip"') -and
           $mk.Contains('"$hash  $name-windows.zip`n"') -and -not $mk.Contains('oldName')) 'make_kit_hookshot.ps1 writes Squadala-<tag>-windows.zip with its .sha256, no oot-coop-<tag>.zip'
    Check ($mk.Contains("`$KitTop = @('Start Squadala.bat', 'Start Squadala Local Co-op.bat', 'collect-logs.cmd')") -and -not (Test-Path -LiteralPath (Join-Path $release 'kit\Start OoT Co-op.bat'))) 'make_kit_hookshot.ps1: the kit has one start file, Start Squadala.bat'

    # --- The player's files
    foreach ($p in 'emulator\user\config\coop.ini', 'emulator\user\keys\prod.keys', 'emulator\user\load\0400486024DEC000\coop-puppet\x',
                   'emulator/user/nand/system/save', 'logs\server.log', 'coop-options.ini', 'backup-v0.1.0-beta2\Host.bat') {
        Check (Test-KitPlayerPath $p) "the player's: $p"
    }
    foreach ($p in 'emulator\lichii.exe', 'Host.bat', 'scripts\play.ps1', 'emulator\userdata.dll', 'logs.txt', 'VERSION.txt') {
        Check (-not (Test-KitPlayerPath $p)) "the kit's: $p"
    }

    # --- coop-options.ini
    $mine = [string[]]@('# my notes', 'LICHII_COOP_PUPPET=0', '# LICHII_COOP_FAIRY=0', '')
    $new = [string[]]@('# --- On by default ---', '# The puppet', 'LICHII_COOP_PUPPET=1', '', '# Time of day follows the host. To turn it off:',
                       '# LICHII_COOP_TIME=0', '# No Navi:', '# LICHII_COOP_FAIRY=0', '# A new thing', 'LICHII_COOP_NEW=1')
    $m = Merge-KitOptions $mine $new 'v0.1.0-beta3'
    Check ($m[1] -eq 'LICHII_COOP_PUPPET=0') 'the player''s value is kept'
    Check (@($m | Where-Object { $_ -match 'LICHII_COOP_PUPPET' }).Count -eq 1) 'a switch the player has is not added again'
    Check (@($m | Where-Object { $_ -match 'LICHII_COOP_FAIRY' }).Count -eq 1) 'a switch the player has behind # is not added again'
    Check ($m -contains '# LICHII_COOP_TIME=0') 'a new switch is added behind #'
    Check ($m -contains 'LICHII_COOP_NEW=1') 'a new switch that is on in the template is added on, as the template has it'
    Check ($m -contains '# Time of day follows the host. To turn it off:') 'with its comment'
    Check (-not ($m -contains '# The puppet')) 'without the comment of a switch the player has'
    Check (-not ($m -contains '# No Navi:')) 'without the comment of a switch the player has behind #'
    # Row 309: an older kit's 'pvp = off' becomes on once, when the new template has the marker; after that the
    # player's own off stays off.
    $tpl = [string[]]@('# PvP', 'pvp = on', '# Leave it as it is.', 'options_migrated = 0121')
    $m = Merge-KitOptions ([string[]]@('# mine', 'pvp = off')) $tpl 'v0.13.0'
    Check ($m -contains 'pvp = on' -and -not ($m -contains 'pvp = off')) 'migration 0121: an older kit''s pvp = off becomes on'
    Check (@($m | Where-Object { $_ -match '^pvp' }).Count -eq 1 -and $m -contains 'options_migrated = 0121') 'migration 0121: one pvp line, the marker added'
    $later = [string[]]@($m | ForEach-Object { if ($_ -eq 'pvp = on') { 'pvp = off' } else { $_ } })
    $m2 = Merge-KitOptions $later $tpl 'v0.12.2'
    Check ($m2 -contains 'pvp = off' -and $m2.Count -eq $later.Count) 'migration 0121: once only (the player''s later off stays off)'
    # Row 438, 0.13.2: the native player on again: once (marker options_native_on = 0132), a '=0' / '=off' (0.13.0's
    # forced line) becomes '=1'; '=1' stays; a kit without the line gets the template's '=1'; after the marker a
    # player's own '=0' stays (once only); the old 0130 marker changes nothing.
    $tplN = [string[]]@('LICHII_COOP_NATIVE_PLAYER=1', 'options_migrated = 0121', 'options_native_on = 0132')
    foreach ($off in @('LICHII_COOP_NATIVE_PLAYER=0', 'LICHII_COOP_NATIVE_PLAYER = off')) {
        $n = Merge-KitOptions ([string[]]@('# mine', $off, 'options_migrated = 0121', 'options_migrated_native = 0130')) $tplN 'v0.13.2'
        Check ($n -contains 'LICHII_COOP_NATIVE_PLAYER=1' -and -not ($n -contains $off)) "migration 0132: $off becomes =1"
        Check (@($n | Where-Object { $_ -match 'NATIVE_PLAYER' }).Count -eq 1) "migration 0132: one native player line ($off)"
        Check ($n -contains 'options_native_on = 0132' -and $n -contains 'options_migrated_native = 0130') "migration 0132: the marker added, the old one kept ($off)"
    }
    $n = Merge-KitOptions ([string[]]@('# mine', 'LICHII_COOP_NATIVE_PLAYER=1')) $tplN 'v0.13.2'
    Check ($n -contains 'LICHII_COOP_NATIVE_PLAYER=1' -and @($n | Where-Object { $_ -match 'NATIVE_PLAYER' }).Count -eq 1) 'migration 0132: =1 stays'
    $n = Merge-KitOptions ([string[]]@('# mine')) $tplN 'v0.13.2'
    Check ($n -contains 'LICHII_COOP_NATIVE_PLAYER=1') 'migration 0132: an older kit without the line gets it on (=1)'
    $n2 = Merge-KitOptions ([string[]]@('LICHII_COOP_NATIVE_PLAYER=0', 'options_migrated = 0121', 'options_native_on = 0132')) $tplN 'v0.13.3'
    Check ($n2 -contains 'LICHII_COOP_NATIVE_PLAYER=0') 'migration 0132: once only (the player''s later 0 stays 0)'
    $n3 = Merge-KitOptions ([string[]]@('LICHII_COOP_NATIVE_PLAYER=0')) ([string[]]@('LICHII_COOP_NATIVE_PLAYER=1', 'options_migrated_native = 0130')) 'v0.13.0'
    Check ($n3 -contains 'LICHII_COOP_NATIVE_PLAYER=0') 'migration 0132: no 0132 marker in the template: the player''s line is never changed'
    $m3 = Merge-KitOptions ([string[]]@('pvp = off')) ([string[]]@('pvp = on')) 'v0.12.0'
    Check ($m3 -contains 'pvp = off') 'no marker in the template: the player''s line is never changed'
    $same = Merge-KitOptions $mine ([string[]]@('LICHII_COOP_PUPPET=1')) 'v0.1.0-beta3'
    Check ($same.Count -eq $mine.Count) 'nothing new, nothing added'
    # Any key, not only known names (an older updater knew a list and never added server_allow).
    $m = Merge-KitOptions ([string[]]@('auto_update = no', 'LICHII_COOP_PUPPET=1')) ([string[]]@('auto_update = ask', '# Who may join:',
        '# server_allow = 25.1.2.3', '# Shader libraries:', '# EDEN_NX2_GPL=0', 'some_new_key = 7')) 'v0.1.0-beta3'
    Check ($m -contains '# server_allow = 25.1.2.3' -and $m -contains '# Who may join:') 'server_allow is added with its comment'
    Check ($m -contains '# EDEN_NX2_GPL=0') 'an EDEN_NX2_ key is added'
    Check ($m -contains 'some_new_key = 7') 'a key of a name no updater knew is added'
    Check ($m[0] -eq 'auto_update = no' -and @($m | Where-Object { $_ -match 'auto_update' }).Count -eq 1) 'the player''s auto_update is kept, not added again'
    # The real template: an old file that has only some of its keys gets every one, loses none.
    $kitOptions = [System.IO.File]::ReadAllLines((Join-Path $release 'kit\coop-options.ini'))
    $old = [string[]]@('# my own note', 'auto_update = yes', 'LICHII_COOP_PUPPET=0', 'LICHII_COOP_OBJECTS=1')
    $m = Merge-KitOptions $old $kitOptions 'v0.1.0-beta3'
    $missing = @((Get-KitOptionNames $kitOptions).Keys | Where-Object { -not (Get-KitOptionNames $m).ContainsKey($_) })
    Check ($missing.Count -eq 0) "every key of the kit's coop-options.ini is in the merged file [$($missing -join ',')]"
    Check ((@($m)[0..3] -join '|') -eq ($old -join '|')) 'the player''s lines stay first and unchanged'
    foreach ($k in 'server_allow', 'server_bind', 'public_address_lookup', 'EDEN_NX2_GPL', 'pvp', 'color') {
        Check ((Get-KitOptionNames $kitOptions).ContainsKey($k)) "the kit's coop-options.ini names $k"
    }
    Check ($m -contains '# color = blue') 'an older kit gets the color line, behind #, so its colour stays its player number''s'
    Check (@($m | Where-Object { $_ -match '^# Each player''s Link wears a tunic' }).Count -eq 1) 'with its comment'
    $again = Merge-KitOptions $m $kitOptions 'v0.1.0-beta4'
    Check ($again.Count -eq $m.Count) 'merging twice adds nothing the second time'
    # The new kit's own merge is used when it has one.
    $nk = Join-Path $tmp 'newmerge'
    New-Item -ItemType Directory -Force -Path "$nk\scripts" | Out-Null
    [System.IO.File]::WriteAllText("$nk\scripts\update.ps1", "param([switch]`$NoRun)`r`nfunction Merge-KitOptions([string[]]`$Mine, [string[]]`$New, [string]`$Version) { return ,([string[]](@(`$Mine) + @('from the new kit'))) }`r`n")
    $m = Merge-KitOptionsWith $nk ([string[]]@('a=1', 'b=2')) ([string[]]@('c=3')) 'v0.1.0-beta3'
    Check (($m -join '|') -eq 'a=1|b=2|from the new kit') "the new kit's own Merge-KitOptions is used [$($m -join '|')]"
    Check ((Get-Command Merge-KitOptions).ScriptBlock.File -eq $updater) 'and it does not replace this updater''s own'
    [System.IO.File]::WriteAllText("$nk\scripts\update.ps1", "param([switch]`$NoRun)`r`nfunction Merge-KitOptions([string[]]`$Mine, [string[]]`$New, [string]`$Version) { return ,([string[]]@()) }`r`n")
    $m = Merge-KitOptionsWith $nk ([string[]]@('a=1')) ([string[]]@('c=3')) 'v0.1.0-beta3'
    Check (($m -join '|') -match '^a=1\|.*c=3$') "a new kit's merge that drops lines is not used [$($m -join '|')]"
    $m = Merge-KitOptionsWith (Join-Path $tmp 'none') ([string[]]@('a=1')) ([string[]]@('c=3')) 'v0.1.0-beta3'
    Check (($m -join '|') -match 'c=3$') 'no new kit script: this updater''s merge'
    # On start (-Status): keys from scripts\coop-options.default.ini an older update did not add.
    $sk = Join-Path $tmp 'startkit'
    New-Item -ItemType Directory -Force -Path "$sk\scripts" | Out-Null
    [System.IO.File]::WriteAllLines("$sk\scripts\coop-options.default.ini", $kitOptions)
    [System.IO.File]::WriteAllLines("$sk\coop-options.ini", $old)
    Check (Update-KitOptions $sk) 'a kit left short by an older updater is filled in'
    $now = [System.IO.File]::ReadAllLines("$sk\coop-options.ini")
    Check (@($now -match '^# server_allow = ').Count -eq 1 -and $now[1] -eq 'auto_update = yes') 'with server_allow, the player''s values kept'
    Check (-not (Update-KitOptions $sk)) 'and only once'
    Remove-Item -LiteralPath "$sk\coop-options.ini"
    Check ((Update-KitOptions $sk) -and (Test-Path -LiteralPath "$sk\coop-options.ini")) 'no coop-options.ini: the default one is written'
    Remove-Item -LiteralPath "$sk\scripts\coop-options.default.ini"
    Check (-not (Update-KitOptions $sk)) 'a kit without the default file is left alone'

    # --- Order, paths and addresses
    $order = Get-KitInstallOrder @('VERSION.txt', 'Host.bat', 'MANIFEST.txt', 'emulator\lichii.exe', 'scripts\play.ps1')
    Check ($order[-1] -eq 'VERSION.txt') 'VERSION.txt is written last'
    Check ($order[-2] -eq 'MANIFEST.txt') 'MANIFEST.txt just before it'
    Check ($order.Count -eq 5 -and $order[0] -eq 'emulator\lichii.exe' -and $order[1] -eq 'scripts\play.ps1' -and $order[2] -eq 'Host.bat') 'the rest: files in folders first, then the top launchers (stop-safe order, design-kit-cleanup R2 item 2)'
    foreach ($p in 'tools\gone.txt', 'emulator\old.dll', 'a/b.txt') { Check (Test-KitRelativePath $p) "a plain kit path: $p" }
    foreach ($p in '..\outside.txt', 'tools\..\..\x', 'C:\Windows\x', '\\server\share\x', '\root.txt', 'tools\.\x', 'a\\b', '') {
        Check (-not (Test-KitRelativePath $p)) "not a plain kit path: '$p'"
    }
    $ok = 'https://github.com/daurosk/oot-remake-multiplayer/releases/download/v0.1.0-beta3/oot-coop-v0.1.0-beta3.zip'
    Check (Test-KitDownloadUrl $ok 'daurosk/oot-remake-multiplayer') 'a download of this project''s releases'
    foreach ($u in 'https://github.com/someone/else/releases/download/v1/x.zip', 'http://github.com/daurosk/oot-remake-multiplayer/releases/download/v1/x.zip',
                   '\\server\share\x.zip', 'C:\x.zip', 'https://github.com/daurosk/oot-remake-multiplayer/releases/download/../../x',
                   'https://example.com/daurosk/oot-remake-multiplayer/releases/download/v1/x.zip') {
        Check (-not (Test-KitDownloadUrl $u 'daurosk/oot-remake-multiplayer')) "not fetched: $u"
    }
    # --- Whole updates of a fake kit
    function Write-File([string]$Path, [string]$Text) {
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
        [System.IO.File]::WriteAllText($Path, $Text)
    }
    function New-OldKit([string]$Dir) {
        Write-File "$Dir\VERSION.txt" "kit: oot-coop-v0.1.0-beta2 (release v0.1.0-beta2)`r`n"
        Write-File "$Dir\Host.bat" 'old host'
        Write-File "$Dir\emulator\lichii.exe" 'old exe'
        Write-File "$Dir\emulator\user\config\coop.ini" 'name = Saria'
        Write-File "$Dir\emulator\user\config\qt-config.ini" 'mine'
        Write-File "$Dir\emulator\user\keys\prod.keys" 'my keys'
        Write-File "$Dir\emulator\user\nand\user\save\0000\save.bin" 'my save'
        Write-File "$Dir\emulator\user\load\0400486024DEC000\coop-puppet\romfs\pack.bin" 'my pack'
        Write-File "$Dir\emulator\user\cache\shader\0100F2C0115B6000\vulkan.bin" 'old shaders'
        Write-File "$Dir\logs\server.log" 'my log'
        Write-File "$Dir\tools\gone.txt" 'a kit file the new kit drops'
        Write-File "$Dir\notes.txt" 'my own file'
        Write-File "$Dir\coop-options.ini" "LICHII_COOP_PUPPET=0`r`n"
        Write-File "$Dir\MANIFEST.txt" "# Files`r`nHost.bat`r`nemulator\lichii.exe`r`ntools\gone.txt`r`nVERSION.txt`r`n"
    }
    # --- The emulator a kit may bring
    Write-File "$tmp\exe\coop.exe" 'xx coop: loaded xx'
    Write-File "$tmp\exe\plain.exe" 'xx plain Fritchii xx'
    Write-File "$tmp\exe\updater.exe" 'xx coop: loaded xx Check for Updates... xx'
    Check ((Test-KitEmulator "$tmp\exe\coop.exe") -eq '') 'the co-op emulator may be installed'
    Check ((Test-KitEmulator "$tmp\exe\plain.exe") -match 'not the co-op build') 'a plain Fritchii is refused'
    Check ((Test-KitEmulator "$tmp\exe\updater.exe") -match 'own updater') 'an emulator with Fritchii''s updater is refused'
    Check ((Test-KitEmulator "$tmp\exe\none.exe") -match 'no emulator') 'a kit with no emulator is refused'
    $newKit = Join-Path $tmp 'src\oot-coop-v0.1.0-beta3'
    Write-File "$newKit\VERSION.txt" "kit: oot-coop-v0.1.0-beta3 (release v0.1.0-beta3)`r`n"
    Write-File "$newKit\Host.bat" 'new host'
    Write-File "$newKit\Update.bat" 'new updater'
    Write-File "$newKit\emulator\lichii.exe" 'new exe coop: loaded'
    Write-File "$newKit\emulator\user\config\coop.ini" 'name = '
    Write-File "$newKit\scripts\new.ps1" 'new script'
    # A verifier that would pass anything: the updater must never run the download's own.
    Write-File "$newKit\scripts\verify_kit.ps1" 'exit 0'
    Write-File "$newKit\coop-options.ini" "LICHII_COOP_PUPPET=1`r`n# Time of day. To turn it off:`r`n# LICHII_COOP_TIME=0`r`n"
    Write-File "$newKit\MANIFEST.txt" "# Files`r`nHost.bat`r`n"
    # The emulator's own folder as Fritchii v5.6+ ships it (qt.conf, Qt plugins).
    Write-File "$newKit\emulator\qt.conf" 'new qt.conf'
    Write-File "$newKit\emulator\plugins\platforms\qwindows.dll" 'new qwindows'
    Write-File "$newKit\emulator\Qt6Core.dll" 'new qt core'
    New-Item -ItemType Directory -Force -Path "$newKit\logs" | Out-Null
    $assets = Join-Path $tmp 'assets'
    New-Item -ItemType Directory -Force -Path $assets | Out-Null
    $zip = Join-Path $assets 'oot-coop-v0.1.0-beta3.zip'
    & "$env:SystemRoot\System32\tar.exe" -a -c -f $zip -C (Join-Path $tmp 'src') 'oot-coop-v0.1.0-beta3'
    if ($LASTEXITCODE -ne 0) { throw 'tar failed' }
    $hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
    [System.IO.File]::WriteAllText("$zip.sha256", "$hash  oot-coop-v0.1.0-beta3.zip`n")
    $bad = Join-Path $assets 'bad.sha256'
    [System.IO.File]::WriteAllText($bad, ('0' * 64) + "  oot-coop-v0.1.0-beta3.zip`n")
    function Write-List([string]$Path, [string]$Sum) {
        $json = ConvertTo-Json -Depth 5 @(
            @{ tag_name = 'v0.1.0-beta3'; draft = $false; html_url = 'local'; assets = @(
                @{ name = 'oot-coop-v0.1.0-beta3.zip'; browser_download_url = $zip; size = (Get-Item $zip).Length },
                @{ name = 'oot-coop-v0.1.0-beta3.zip.sha256'; browser_download_url = $Sum; size = 80 }) },
            @{ tag_name = 'v9.9.9'; draft = $true; html_url = 'local'; assets = @() }
        )
        [System.IO.File]::WriteAllText($Path, $json)
    }
    $good = Join-Path $tmp 'releases.json'; Write-List $good "$zip.sha256"
    $damaged = Join-Path $tmp 'releases-bad.json'; Write-List $damaged $bad
    function Read-File([string]$Path) { if (Test-Path -LiteralPath $Path) { [System.IO.File]::ReadAllText($Path) } else { '<none>' } }
    function Test-PlayerKept([string]$Kit, [string]$Run) {
        Check ((Read-File "$Kit\emulator\user\config\coop.ini") -eq 'name = Saria') "${Run}: coop.ini kept"
        Check ((Read-File "$Kit\emulator\user\config\qt-config.ini") -eq 'mine') "${Run}: settings kept"
        Check ((Read-File "$Kit\emulator\user\keys\prod.keys") -eq 'my keys') "${Run}: keys kept"
        Check ((Read-File "$Kit\emulator\user\nand\user\save\0000\save.bin") -eq 'my save') "${Run}: save kept"
        Check ((Read-File "$Kit\emulator\user\load\0400486024DEC000\coop-puppet\romfs\pack.bin") -eq 'my pack') "${Run}: puppet pack kept"
        Check ((Read-File "$Kit\logs\server.log") -eq 'my log') "${Run}: logs kept"
        Check ((Read-File "$Kit\notes.txt") -eq 'my own file') "${Run}: a file of the player's kept"
    }
    $ps = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'

    # A good update.
    $kit = Join-Path $tmp 'kit1'; New-OldKit $kit
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $kit -Yes -Api $good 2>&1
    Check ($LASTEXITCODE -eq 0) "update ran ($(($out | Select-Object -Last 2) -join ' / '))"
    Check ((Read-File "$kit\Host.bat") -eq 'new host') 'a kit file is replaced'
    Check ((Read-File "$kit\emulator\lichii.exe") -eq 'new exe coop: loaded') 'the emulator is replaced'
    Check ((Read-File "$kit\scripts\new.ps1") -eq 'new script') 'a new kit file is added'
    Check ((Read-File "$kit\Update.bat") -eq 'new updater') 'Update.bat is replaced too'
    Check (-not (Test-Path "$kit\tools\gone.txt")) 'a kit file the new kit dropped is removed'
    Check ((Get-KitVersion $kit) -eq 'v0.1.0-beta3') 'VERSION.txt names the new version'
    Test-PlayerKept $kit 'good update'
    $opts = [System.IO.File]::ReadAllLines("$kit\coop-options.ini")
    Check ($opts[0] -eq 'LICHII_COOP_PUPPET=0') 'coop-options.ini keeps the player''s value'
    Check ($opts -contains '# LICHII_COOP_TIME=0') 'coop-options.ini gains the new switch behind #'
    Check ((Read-File "$kit\backup-v0.1.0-beta2\Host.bat") -eq 'old host') 'the old Host.bat is in the backup'
    Check ((Read-File "$kit\backup-v0.1.0-beta2\tools\gone.txt") -eq 'a kit file the new kit drops') 'a removed file is in the backup'
    Check ((Read-File "$kit\backup-v0.1.0-beta2\coop-options.ini") -eq "LICHII_COOP_PUPPET=0`r`n") 'the old coop-options.ini is in the backup'
    Check (-not (Test-Path "$kit\emulator\user\cache\shader")) 'a new emulator: the shader cache is moved away'
    Check ((Read-File "$kit\backup-v0.1.0-beta2\emulator\user\cache\shader\0100F2C0115B6000\vulkan.bin") -eq 'old shaders') 'into the backup'
    Check (($out -join ' ') -match 'old shader cache was moved') 'and the player is told'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $kit -Yes -Api $good 2>&1
    Check ($LASTEXITCODE -eq 0 -and ($out -join ' ') -match 'newest version') 'a second run has nothing to do'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit (Join-Path $tmp 'no-kit') -Check -Api $good 2>&1
    Check ($LASTEXITCODE -eq 0) '-Check on a folder that is no kit stays quiet'

    # A damaged download changes nothing.
    $kit = Join-Path $tmp 'kit2'; New-OldKit $kit
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $kit -Yes -Api $damaged 2>&1
    Check ($LASTEXITCODE -ne 0 -and ($out -join ' ') -match 'damaged') 'a wrong SHA-256 stops the update'
    Check ((Read-File "$kit\Host.bat") -eq 'old host' -and (Read-File "$kit\emulator\lichii.exe") -eq 'old exe') 'and changes no file'
    Check (-not (Test-Path "$kit\backup-v0.1.0-beta2")) 'and leaves no backup'

    # The release signature: this kit's own scripts\verify_kit.ps1 (0 good, 1 bad, 2 cannot check).
    $env:OOT_COOP_VERIFY_NO_AUTH_CHECK = '1'
    function Set-Verifier([string]$Kit, [int]$Code, [string]$Say) {
        Write-File "$Kit\scripts\verify_kit.ps1" ("param([string]`$Zip, [string]`$Repo)`r`n" +
            "[System.IO.File]::WriteAllText('$Kit\verified.txt', `"`$Zip|`$Repo`")`r`nWrite-Host '$Say'`r`nexit $Code`r`n")
    }
    $skit = Join-Path $tmp 'kit-sig-bad'; New-OldKit $skit; Set-Verifier $skit 1 'FAIL: no valid attestation (test)'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $skit -Yes -Api $good 2>&1
    Check ($LASTEXITCODE -ne 0 -and ($out -join ' ') -match 'signature does not check') 'a zip whose signature fails is refused (the download''s own verifier is not used)'
    Check ((Read-File "$skit\Host.bat") -eq 'old host' -and (Read-File "$skit\emulator\lichii.exe") -eq 'old exe') 'and changes no file'
    Check (-not (Test-Path "$skit\backup-v0.1.0-beta2")) 'and leaves no backup'
    Check ((Read-File "$skit\verified.txt") -match 'oot-coop-v0\.1\.0-beta3\.zip\|daurosk/oot-remake-multiplayer$') 'the verifier got the downloaded zip and the repo'
    Check (($out -join ' ') -match 'verify_signature = no') 'and the player is told how to skip it'
    Add-Content -LiteralPath "$skit\coop-options.ini" -Value 'verify_signature = no'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $skit -Yes -Api $good 2>&1
    Check ($LASTEXITCODE -eq 0 -and (Read-File "$skit\Host.bat") -eq 'new host' -and ($out -join ' ') -match 'Signature check skipped') 'verify_signature = no: updated on the SHA-256 alone'
    Check ((Read-File "$skit\scripts\verify_kit.ps1") -eq 'exit 0') 'the new kit brings its verifier'
    $skit = Join-Path $tmp 'kit-sig-good'; New-OldKit $skit; Set-Verifier $skit 0 'OK (test)'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $skit -Yes -Api $good 2>&1
    Check ($LASTEXITCODE -eq 0 -and (Read-File "$skit\emulator\lichii.exe") -eq 'new exe coop: loaded' -and ($out -join ' ') -match 'Signature checked') 'a good signature: updated, emulator too, and said'
    Test-PlayerKept $skit 'signed update'
    $skit = Join-Path $tmp 'kit-sig-none'; New-OldKit $skit; Set-Verifier $skit 2 'Could not check the signature: no gh (test)'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $skit -Yes -Api $good 2>&1
    Check ($LASTEXITCODE -eq 0 -and (Read-File "$skit\Host.bat") -eq 'new host' -and ($out -join ' ') -match 'Signature not checked: Could not check') 'cannot check the signature: updated on the SHA-256, and said'
    # A kit folder with letters outside ANSI (a player's name): the verifier still runs, a failed check is still refused
    # (the signature process's own script was read as ANSI and named no verifier; that ended 'good')
    $skit = Join-Path $tmp ('kit-sig-' + [char]0x00E9 + [char]0x6F22); New-OldKit $skit; Set-Verifier $skit 1 'FAIL: no valid attestation (test)'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $skit -Yes -Api $good 2>&1
    Check ($LASTEXITCODE -ne 0 -and ($out -join ' ') -match 'signature does not check' -and (Read-File "$skit\Host.bat") -eq 'old host') 'a kit in a non-ANSI folder: a failed signature is still refused'
    Remove-Item Env:\OOT_COOP_VERIFY_NO_AUTH_CHECK
    # gh's login is asked only after a failed check (row speed-updates-0144: 'gh auth status' is a request of its own, ~10 s):
    # a good check never asks; a failed one with gh logged out is "not checked"; logged in, it is refused.
    $fakeGh = Join-Path $tmp 'fake-gh'; New-Item -ItemType Directory -Force -Path $fakeGh | Out-Null
    $oldPath = $env:PATH; $env:PATH = "$fakeGh;$env:PATH"
    function Set-FakeGh([int]$Code) { Write-File "$fakeGh\gh.bat" ("@echo off`r`necho asked>>`"$fakeGh\asked.txt`"`r`nexit /b $Code`r`n"); Remove-Item -LiteralPath "$fakeGh\asked.txt" -ErrorAction SilentlyContinue }
    try {
        Set-FakeGh 1
        $skit = Join-Path $tmp 'kit-sig-good-noauth'; New-OldKit $skit; Set-Verifier $skit 0 'OK (test)'
        $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $skit -Yes -Api $good 2>&1
        Check ($LASTEXITCODE -eq 0 -and ($out -join ' ') -match 'Signature checked' -and -not (Test-Path "$fakeGh\asked.txt")) 'a good signature: gh''s login never asked'
        Set-FakeGh 1
        $skit = Join-Path $tmp 'kit-sig-bad-loggedout'; New-OldKit $skit; Set-Verifier $skit 1 'FAIL: no valid attestation (test)'
        $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $skit -Yes -Api $good 2>&1
        Check ($LASTEXITCODE -eq 0 -and (Read-File "$skit\Host.bat") -eq 'new host' -and ($out -join ' ') -match 'not logged in' -and (Test-Path "$fakeGh\asked.txt")) 'a failed check with gh logged out: not checked, updated on the SHA-256, and said'
        Set-FakeGh 0
        $skit = Join-Path $tmp 'kit-sig-bad-loggedin'; New-OldKit $skit; Set-Verifier $skit 1 'FAIL: no valid attestation (test)'
        $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $skit -Yes -Api $good 2>&1
        Check ($LASTEXITCODE -ne 0 -and ($out -join ' ') -match 'signature does not check' -and (Read-File "$skit\Host.bat") -eq 'old host') 'a failed check with gh logged in: refused, nothing changed'
    } finally { $env:PATH = $oldPath }

    # -Check says a new version is out, and says so when it cannot read the list.
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $kit -Check -Api $good 2>&1
    Check (($out -join ' ') -match 'new version is out: v0\.1\.0-beta3') '-Check names the new version'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $kit -Check -Api (Join-Path $tmp 'missing.json') 2>&1
    Check ($LASTEXITCODE -eq 0 -and ($out -join ' ') -match 'Could not check') '-Check says when the list cannot be read'
    # A dated test kit (VERSION.txt with no release tag) is told nothing: no notice from -Check, no 'newer' from -Status.
    $dkit = Join-Path $tmp 'kit-dated'; New-OldKit $dkit
    Write-File "$dkit\VERSION.txt" "kit: oot-coop-20261109-1805`r`nbuilt: x`r`n"
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $dkit -Check -Api $good 2>&1
    Check ($LASTEXITCODE -eq 0 -and -not (($out -join ' ') -match 'new version')) 'a dated test kit: -Check says no new version'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $dkit -Status -Api $good 2>&1
    Check (($out -join ' ').Trim() -eq 'current') 'a dated test kit: -Status says current, not newer'

    # A file that cannot be replaced: everything is put back.
    $kit = Join-Path $tmp 'kit3'; New-OldKit $kit
    $lock = [System.IO.File]::Open("$kit\emulator\lichii.exe", 'Open', 'Read', 'None')
    try {
        $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $kit -Yes -Api $good 2>&1
    } finally { $lock.Dispose() }
    Check ($LASTEXITCODE -ne 0 -and ($out -join ' ') -match 'old files are back') "a failed copy is rolled back"
    Check ((Read-File "$kit\Host.bat") -eq 'old host') 'Host.bat is the old one again'
    Check ((Read-File "$kit\emulator\lichii.exe") -eq 'old exe') 'the emulator is the old one'
    Check ((Read-File "$kit\emulator\user\cache\shader\0100F2C0115B6000\vulkan.bin") -eq 'old shaders') 'the shader cache is back in place'
    Check (-not (Test-Path "$kit\scripts\new.ps1")) 'the new file is gone again'
    Check ((Get-KitVersion $kit) -eq 'v0.1.0-beta2') 'VERSION.txt is the old one'
    Test-PlayerKept $kit 'rolled back'

    # A damaged MANIFEST.txt never removes anything outside the kit or a folder.
    $kit = Join-Path $tmp 'kit5'; New-OldKit $kit
    Write-File "$tmp\outside.txt" 'outside the kit'
    Write-File "$kit\tools\folder\inside.txt" 'in a folder'
    Write-File "$kit\MANIFEST.txt" "..\outside.txt`r`n$tmp\outside.txt`r`ntools\folder`r`ntools\gone.txt`r`n"
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $kit -Yes -Api $good 2>&1
    Check ($LASTEXITCODE -eq 0) 'update with a damaged MANIFEST.txt ran'
    Check ((Read-File "$tmp\outside.txt") -eq 'outside the kit') 'a file outside the kit is not removed'
    Check ((Read-File "$kit\tools\folder\inside.txt") -eq 'in a folder') 'a folder is not removed'
    Check (-not (Test-Path "$kit\tools\gone.txt")) 'a plain listed file is removed'

    # An update that stopped half way (window closed, power cut): VERSION.txt is still the old
    # one, update-in-progress.txt is there, and the next run finishes it.
    $kit = Join-Path $tmp 'kit6'; New-OldKit $kit
    Write-File "$kit\Host.bat" 'new host'
    Write-File "$kit\update-in-progress.txt" 'Update.bat was updating this kit'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $kit -Check -Api $good 2>&1
    Check (($out -join ' ') -match 'did not finish') '-Check says an update did not finish'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $kit -Yes -Api $good 2>&1
    Check ($LASTEXITCODE -eq 0 -and ($out -join ' ') -match 'Updated to v0\.1\.0-beta3') 'the next run finishes a stopped update'
    Check ((Read-File "$kit\emulator\lichii.exe") -eq 'new exe coop: loaded') 'the emulator is the new one'
    Check (-not (Test-Path "$kit\update-in-progress.txt")) 'the marker is gone'
    Check ((Read-File "$kit\backup-v0.1.0-beta2\emulator\user\cache\shader\0100F2C0115B6000\vulkan.bin") -eq 'old shaders') 'a stopped update finished: the shader cache is in the backup'
    Check (-not (Test-Path "$kit\emulator\user\cache\shader")) 'and no longer in use'
    Test-PlayerKept $kit 'finished update'
    # Stopped after the shader cache was moved, before the exe was replaced: the rerun leaves it
    # in the first run's backup and says where it is.
    $kit = Join-Path $tmp 'kit11'; New-OldKit $kit
    New-Item -ItemType Directory -Force -Path "$kit\backup-v0.1.0-beta2\emulator\user\cache" | Out-Null
    Move-Item -LiteralPath "$kit\emulator\user\cache\shader" -Destination "$kit\backup-v0.1.0-beta2\emulator\user\cache\shader"
    Write-File "$kit\update-in-progress.txt" "Update.bat was updating this kit from v0.1.0-beta2 to v0.1.0-beta3. Run Update.bat again to finish it.`r`n"
    Check ((Get-KitUnfinishedFrom $kit) -eq 'v0.1.0-beta2') 'the marker names the version the update started from'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $kit -Yes -Api $good 2>&1
    Check ($LASTEXITCODE -eq 0 -and (Read-File "$kit\emulator\lichii.exe") -eq 'new exe coop: loaded') 'a stop after the shader move: the rerun finishes'
    Check ((Read-File "$kit\backup-v0.1.0-beta2\emulator\user\cache\shader\0100F2C0115B6000\vulkan.bin") -eq 'old shaders') 'the shader cache stays in the first backup'
    Check (-not (Test-Path "$kit\emulator\user\cache\shader")) 'and is not in use'
    Check (($out -join ' ') -match 'moved by the update that stopped, is in .*backup-v0\.1\.0-beta2\\emulator\\user\\cache\\shader') 'and the player is told where it is'
    # Stopped after VERSION.txt was written but before the marker went: done again too.
    $kit = Join-Path $tmp 'kit7'; New-OldKit $kit
    Write-File "$kit\VERSION.txt" "kit: oot-coop-v0.1.0-beta3 (release v0.1.0-beta3)`r`n"
    Write-File "$kit\update-in-progress.txt" 'Update.bat was updating this kit'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $kit -Yes -Api $good 2>&1
    Check ($LASTEXITCODE -eq 0 -and ($out -join ' ') -notmatch 'newest version' -and (Read-File "$kit\emulator\lichii.exe") -eq 'new exe coop: loaded') 'a marker with the new VERSION.txt is done again, not "newest"'
    Check (-not (Test-Path "$kit\update-in-progress.txt")) 'and the marker is gone'
    Check ((Read-File "$kit\backup-v0.1.0-beta3\emulator\user\cache\shader\0100F2C0115B6000\vulkan.bin") -eq 'old shaders') 'an old marker without "from": the shader cache is kept in a backup'
    # The same with a marker that names the old version: the backup is named after it.
    $kit = Join-Path $tmp 'kit12'; New-OldKit $kit
    Write-File "$kit\VERSION.txt" "kit: oot-coop-v0.1.0-beta3 (release v0.1.0-beta3)`r`n"
    Write-File "$kit\update-in-progress.txt" "Update.bat was updating this kit from v0.1.0-beta2 to v0.1.0-beta3. Run Update.bat again to finish it.`r`n"
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $kit -Yes -Api $good 2>&1
    Check ($LASTEXITCODE -eq 0 -and (Read-File "$kit\backup-v0.1.0-beta2\Host.bat") -eq 'old host') 'a redo with the new VERSION.txt backs up into backup-<old version>'
    Check ((Read-File "$kit\backup-v0.1.0-beta2\emulator\user\cache\shader\0100F2C0115B6000\vulkan.bin") -eq 'old shaders') 'the shader cache too'
    Check (-not (Test-Path "$kit\backup-v0.1.0-beta3")) 'no backup named after the new version'

    # A running emulator lets others read its exe but not write it: the backup works, the
    # write fails after other files were written, and everything is put back.
    $kit = Join-Path $tmp 'kit8'; New-OldKit $kit
    $lock = [System.IO.File]::Open("$kit\emulator\lichii.exe", 'Open', 'Read', 'Read')
    try {
        $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $kit -Yes -Api $good 2>&1
    } finally { $lock.Dispose() }
    Check ($LASTEXITCODE -ne 0 -and ($out -join ' ') -match 'old files are back') 'a write that fails half way is rolled back'
    Check ((Read-File "$kit\Host.bat") -eq 'old host') 'a file written before it is the old one again'
    Check ((Read-File "$kit\backup-v0.1.0-beta2\emulator\lichii.exe") -eq 'old exe') 'the locked file was backed up'
    Check ((Get-KitVersion $kit) -eq 'v0.1.0-beta2') 'VERSION.txt is the old one'
    Check (-not (Test-Path "$kit\update-in-progress.txt")) 'no marker after a clean rollback'
    Check (-not (Test-Path "$kit\scripts\new.ps1")) 'the new file is gone again'
    Check ((Read-File "$kit\emulator\user\cache\shader\0100F2C0115B6000\vulkan.bin") -eq 'old shaders') 'the shader cache is back after a write failed'
    Check (-not (Test-Path "$kit\backup-v0.1.0-beta2\emulator\user\cache\shader")) 'and not left in the backup'
    Test-PlayerKept $kit 'rolled back after a write'

    # A file held for a moment (an antivirus scanning the exe it just saw written): the write is tried again and the
    # update goes through (this flaked launch_test's update checks on a PC's first run).
    $kit = Join-Path $tmp 'kit8b'; New-OldKit $kit
    $held = Join-Path $tmp 'kit8b-held.txt'
    $holder = Start-Process -FilePath $ps -WindowStyle Hidden -PassThru -ArgumentList @('-NoProfile', '-Command',
        "`$f = [System.IO.File]::Open('$kit\emulator\lichii.exe', 'Open', 'Read', 'Read'); [System.IO.File]::WriteAllText('$held', 'x'); Start-Sleep -Milliseconds 1500; `$f.Dispose()")
    $until = (Get-Date).AddSeconds(30)
    while (-not (Test-Path -LiteralPath $held) -and (Get-Date) -lt $until) { Start-Sleep -Milliseconds 50 }
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $kit -Yes -Api $good 2>&1
    $code = $LASTEXITCODE
    $holder.WaitForExit(30000) | Out-Null
    Check ((Test-Path -LiteralPath $held) -and $code -eq 0 -and (Get-KitVersion $kit) -eq 'v0.1.0-beta3') "a file held for a moment: tried again, the update goes through [$(($out | Select-Object -Last 2) -join ' ')]"
    Check ((Read-File "$kit\emulator\lichii.exe") -ne 'old exe') 'and the held exe is the new one'

    # Same emulator (an update that keeps lichii.exe): the shader cache stays.
    $kit = Join-Path $tmp 'kit9'; New-OldKit $kit
    Copy-Item -LiteralPath "$newKit\emulator\lichii.exe" -Destination "$kit\emulator\lichii.exe" -Force
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $kit -Yes -Api $good 2>&1
    Check ($LASTEXITCODE -eq 0 -and ($out -join ' ') -match 'Updated to v0\.1\.0-beta3') 'an update with the same emulator ran'
    Check ((Read-File "$kit\emulator\user\cache\shader\0100F2C0115B6000\vulkan.bin") -eq 'old shaders') 'same emulator: the shader cache is kept'
    Check (-not (Test-Path "$kit\backup-v0.1.0-beta2\emulator\user\cache")) 'and not copied to the backup'
    Check (($out -join ' ') -notmatch 'shader') 'and nothing is said about it'
    # A new emulator and no shader cache yet: nothing to move, nothing said.
    $kit = Join-Path $tmp 'kit10'; New-OldKit $kit
    Remove-Item -LiteralPath "$kit\emulator\user\cache" -Recurse -Force
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $kit -Yes -Api $good 2>&1
    Check ($LASTEXITCODE -eq 0 -and ($out -join ' ') -notmatch 'shader') 'no shader cache: the update runs and says nothing about it'
    # Fritchii v5.6 -> v5.7: the whole emulator folder is the new one, a DLL
    # the old emulator had and the new one does not is gone, the shader cache is moved aside
    # (v5.7 prepares its shaders again), and the player's files stay.
    $kit = Join-Path $tmp 'kit-v57'; New-OldKit $kit
    Write-File "$kit\emulator\lichii.exe" 'Fritchii v5.6 coop: loaded'
    Write-File "$kit\emulator\qt.conf" 'old qt.conf'
    Write-File "$kit\emulator\plugins\platforms\qwindows.dll" 'old qwindows'
    Write-File "$kit\emulator\Qt6Core.dll" 'old qt core'
    Write-File "$kit\emulator\only-in-v56.dll" 'old dll'
    Write-File "$kit\MANIFEST.txt" "# Files`r`nHost.bat`r`nemulator\lichii.exe`r`nemulator\qt.conf`r`nemulator\plugins\platforms\qwindows.dll`r`nemulator\Qt6Core.dll`r`nemulator\only-in-v56.dll`r`nVERSION.txt`r`n"
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $kit -Yes -Api $good 2>&1
    Check ($LASTEXITCODE -eq 0) "v5.6 -> v5.7: the update ran ($(($out | Select-Object -Last 1) -join ' '))"
    Check ((Read-File "$kit\emulator\lichii.exe") -eq 'new exe coop: loaded') 'v5.6 -> v5.7: the emulator is the new one'
    Check ((Read-File "$kit\emulator\qt.conf") -eq 'new qt.conf') 'v5.6 -> v5.7: qt.conf is the new one'
    Check ((Read-File "$kit\emulator\plugins\platforms\qwindows.dll") -eq 'new qwindows') 'v5.6 -> v5.7: the Qt plugins are the new ones'
    Check ((Read-File "$kit\emulator\Qt6Core.dll") -eq 'new qt core') 'v5.6 -> v5.7: the DLLs are the new ones'
    Check (-not (Test-Path "$kit\emulator\only-in-v56.dll")) 'v5.6 -> v5.7: a DLL the new emulator does not have is gone'
    Check ((Read-File "$kit\backup-v0.1.0-beta2\emulator\only-in-v56.dll") -eq 'old dll') 'v5.6 -> v5.7: and kept in the backup'
    Check (-not (Test-Path "$kit\emulator\user\cache\shader")) 'v5.6 -> v5.7: the shader cache is moved aside'
    Check ((Read-File "$kit\backup-v0.1.0-beta2\emulator\user\cache\shader\0100F2C0115B6000\vulkan.bin") -eq 'old shaders') 'v5.6 -> v5.7: into the backup'
    Test-PlayerKept $kit 'v5.6 -> v5.7'
    Write-File "$tmp\exe\a.exe" 'build a'; Write-File "$tmp\exe\a2.exe" 'build a'; Write-File "$tmp\exe\b.exe" 'build b'
    Check (-not (Test-KitEmulatorChanged "$tmp\exe\a.exe" "$tmp\exe\a2.exe")) 'the same exe is the same emulator'
    Check (Test-KitEmulatorChanged "$tmp\exe\a.exe" "$tmp\exe\b.exe") 'another exe is another emulator'
    Check (Test-KitEmulatorChanged "$tmp\exe\missing.exe" "$tmp\exe\b.exe") 'no old exe counts as another emulator'
    # The one-file Update.bat, dropped into an old kit that has no scripts\update.ps1.
    $kit = Join-Path $tmp 'kit 4 (with spaces)'; New-OldKit $kit
    & (Join-Path $release 'make_update_bat.ps1') -Out "$kit\Update.bat"
    $spaced = Join-Path $tmp 'release list (with spaces)'
    New-Item -ItemType Directory -Force -Path $spaced | Out-Null
    Copy-Item $good (Join-Path $spaced 'releases.json')
    $out = cmd /c "`"$kit\Update.bat`" -Yes -Api `"$spaced\releases.json`" < NUL" 2>&1
    Check ($LASTEXITCODE -eq 0) "Update.bat ran ($(($out | Select-Object -Last 2) -join ' / '))"
    Check ((Read-File "$kit\emulator\lichii.exe") -eq 'new exe coop: loaded') 'Update.bat updated the kit'
    Check ((Read-File "$kit\Update.bat") -eq 'new updater') 'and replaced itself'
    Test-PlayerKept $kit 'Update.bat'

    # --- An update to a pre-release end to end, as testers met it: Host.bat's start check (-Status), then
    # -Launch while the host's server window from the last game is still open. The release
    # list is shaped like GitHub's: pre-releases, an Update.bat asset, '<hash>  name' sha256.
    $e2e = Join-Path $tmp 'e2e'
    $k7 = Join-Path $e2e 'oot-coop-v0.1.0-beta7'
    Write-File "$k7\VERSION.txt" "kit: oot-coop-v0.1.0-beta7 (release v0.1.0-beta7)`r`nbuilt: x`r`n"
    Write-File "$k7\Host.bat" 'beta7 host'
    Write-File "$k7\emulator\lichii.exe" 'beta7 exe coop: loaded'
    Write-File "$k7\emulator\user\config\coop.ini" 'name = Saria'
    Write-File "$k7\emulator\user\nand\user\save\0000\save.bin" 'my save'
    Write-File "$k7\coop-options.ini" "# beta7 options`r`nauto_update = ask`r`nLICHII_COOP_PUPPET=1`r`n"
    Write-File "$k7\MANIFEST.txt" "Host.bat`r`nemulator\lichii.exe`r`nVERSION.txt`r`n"
    Copy-Item -LiteralPath $updater -Destination (Join-Path (New-Item -ItemType Directory -Force -Path "$k7\scripts").FullName 'update.ps1')
    $src8 = Join-Path $e2e 'src'
    $k8 = Join-Path $src8 'oot-coop-v0.1.0-beta8'
    Write-File "$k8\VERSION.txt" "kit: oot-coop-v0.1.0-beta8 (release v0.1.0-beta8)`r`nbuilt: x`r`n"
    Write-File "$k8\Host.bat" 'beta8 host'
    Write-File "$k8\emulator\lichii.exe" 'beta8 exe coop: loaded'
    Write-File "$k8\MANIFEST.txt" "Host.bat`r`nemulator\lichii.exe`r`nscripts\update.ps1`r`nscripts\coop-options.default.ini`r`nVERSION.txt`r`n"
    New-Item -ItemType Directory -Force -Path "$k8\scripts", "$k8\emulator\user", "$k8\logs" | Out-Null
    Copy-Item -LiteralPath $updater -Destination "$k8\scripts\update.ps1"
    Copy-Item -LiteralPath (Join-Path $release 'kit\coop-options.ini') -Destination "$k8\coop-options.ini"
    Copy-Item -LiteralPath (Join-Path $release 'kit\coop-options.ini') -Destination "$k8\scripts\coop-options.default.ini"
    $rel8 = Join-Path $e2e 'assets'
    New-Item -ItemType Directory -Force -Path $rel8 | Out-Null
    $zip8 = Join-Path $rel8 'oot-coop-v0.1.0-beta8.zip'
    & "$env:SystemRoot\System32\tar.exe" -a -c -f $zip8 -C $src8 'oot-coop-v0.1.0-beta8'
    if ($LASTEXITCODE -ne 0) { throw 'tar failed' }
    [System.IO.File]::WriteAllText("$zip8.sha256", (Get-FileHash -LiteralPath $zip8 -Algorithm SHA256).Hash.ToLowerInvariant() + "  oot-coop-v0.1.0-beta8.zip`n")
    Write-File "$rel8\Update.bat" 'update bat'
    function Asset($Name, $Path) { @{ name = $Name; browser_download_url = $Path; size = (Get-Item $Path).Length } }
    $list8 = Join-Path $e2e 'releases.json'
    [System.IO.File]::WriteAllText($list8, (ConvertTo-Json -Depth 5 @(
        @{ tag_name = 'v0.1.0-beta8'; name = 'v0.1.0-beta8 (early test)'; draft = $false; prerelease = $true; html_url = 'local'; assets = @(
            (Asset 'oot-coop-v0.1.0-beta8.zip' $zip8), (Asset 'oot-coop-v0.1.0-beta8.zip.sha256' "$zip8.sha256"), (Asset 'Update.bat' "$rel8\Update.bat")) },
        @{ tag_name = 'v0.1.0-beta7'; name = 'v0.1.0-beta7 (early test)'; draft = $false; prerelease = $true; html_url = 'local'; assets = @(
            (Asset 'Update.bat' "$rel8\Update.bat")) })))
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File "$k7\scripts\update.ps1" -Status -Kit $k7 -Api $list8 2>&1
    Check ((($out | Where-Object { "$_".Trim() }) -join '|') -eq 'newer v0.1.0-beta8') "beta7 -> beta8: the start check finds the pre-release [$($out -join '|')]"
    # The host's server window from the last game: a stand-in coop_server.exe of this kit.
    Copy-Item -LiteralPath "$env:SystemRoot\System32\PING.EXE" -Destination (Join-Path (New-Item -ItemType Directory -Force -Path "$k7\server").FullName 'coop_server.exe')
    $srv = Start-Process -FilePath "$k7\server\coop_server.exe" -ArgumentList '-n', '120', '127.0.0.1' -WindowStyle Hidden -PassThru
    try {
        $out = & $ps -NoProfile -ExecutionPolicy Bypass -File "$k7\scripts\update.ps1" -Launch -Kit $k7 -Api $list8 2>&1
        Check ($LASTEXITCODE -eq 3) "beta7 -> beta8: -Launch updates and says start the new kit [$($LASTEXITCODE): $(($out | Select-Object -Last 2) -join ' / ')]"
        Check (($out -join ' ') -match "Stopping this kit's co-op server") 'beta7 -> beta8: the old server left running is stopped, and the player is told'
        Check ($srv.HasExited -or $srv.WaitForExit(5000)) 'beta7 -> beta8: and it is no longer running'
    } finally { if (-not $srv.HasExited) { Stop-Process -Id $srv.Id -Force -ErrorAction SilentlyContinue } }
    Check ((Get-KitVersion $k7) -eq 'v0.1.0-beta8') 'beta7 -> beta8: VERSION.txt names beta8'
    Check ((Read-File "$k7\Host.bat") -eq 'beta8 host' -and (Read-File "$k7\emulator\lichii.exe") -eq 'beta8 exe coop: loaded') 'beta7 -> beta8: the kit files are beta8''s'
    Check ((Read-File "$k7\emulator\user\nand\user\save\0000\save.bin") -eq 'my save' -and (Read-File "$k7\emulator\user\config\coop.ini") -eq 'name = Saria') 'beta7 -> beta8: save and name kept'
    $o8 = [System.IO.File]::ReadAllLines("$k7\coop-options.ini")
    Check ($o8[0] -eq '# beta7 options' -and $o8[1] -eq 'auto_update = ask') 'beta7 -> beta8: the player''s options stay first'
    foreach ($key in 'server_allow', 'server_bind', 'public_address_lookup', 'EDEN_NX2_GPL') {
        Check (@($o8 -match "^\s*#?\s*$key\s*=").Count -eq 1) "beta7 -> beta8: coop-options.ini gains $key once"
    }
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File "$k7\scripts\update.ps1" -Status -Kit $k7 -Api $list8 2>&1
    Check ((($out | Where-Object { "$_".Trim() }) -join '') -eq 'current') 'beta7 -> beta8: after it, the start check is quiet'
    # Failures say why and how to update by hand.
    $none = Join-Path $e2e 'no-such-list.json'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File "$k7\scripts\update.ps1" -Status -Kit $k7 -Api $none 2>&1
    Check ((($out -join ' ')) -match '^failed \S') "no answer: the start check says 'failed <why>' [$($out -join ' ')]"
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File "$k7\scripts\update.ps1" -Yes -Kit $k7 -Api $none 2>&1
    Check ($LASTEXITCODE -eq 1 -and ($out -join ' ') -match 'Update failed: \S' -and ($out -join ' ') -match 'To update by hand') 'no answer: Update.bat says why and the steps by hand'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File "$k7\scripts\update.ps1" -Check -Kit $k7 -Api $none 2>&1
    Check (($out -join ' ') -match 'Could not check') '-Check says it could not check'
    Check ((Get-KitErrorText 'The remote server returned an error: (403) Forbidden.') -match 'try again later') 'a refusal from GitHub is explained'
    # The emulator still running: not stopped, the update fails with what to do.
    $k9 = Join-Path $e2e 'kit-emu-running'
    New-OldKit $k9
    Copy-Item -LiteralPath "$env:SystemRoot\System32\PING.EXE" -Destination "$k9\emulator\lichii.exe" -Force
    $emuP = Start-Process -FilePath "$k9\emulator\lichii.exe" -ArgumentList '-n', '120', '127.0.0.1' -WindowStyle Hidden -PassThru
    try {
        $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Launch -Kit $k9 -Api $good 2>&1
        Check ($LASTEXITCODE -eq 1 -and ($out -join ' ') -match 'still running' -and ($out -join ' ') -match 'To update by hand') "emulator running: the update stops and says what to do [$(($out | Select-Object -First 3) -join ' / ')]"
        Check (-not $emuP.HasExited) 'emulator running: it is not stopped'
        Check ((Get-KitVersion $k9) -eq 'v0.1.0-beta2') 'emulator running: nothing changed'
    } finally { Stop-Process -Id $emuP.Id -Force -ErrorAction SilentlyContinue; $emuP.WaitForExit(5000) | Out-Null }
    # --- An emulator kit updated to a Hookshot-only kit (make_kit_hookshot.ps1): the emulator and its .bat files go
    # (to the backup), the player's emulator\user stays and is named, the desktop shortcut follows the new launcher.
    $hsSrc = Join-Path $tmp 'hsrc\oot-coop-v0.1.0-beta4'
    Write-File "$hsSrc\VERSION.txt" "kit: oot-coop-v0.1.0-beta4 (release v0.1.0-beta4)`r`nkind: hookshot`r`n"
    Write-File "$hsSrc\Start OoT Co-op.bat" 'new launcher'
    Write-File "$hsSrc\scripts\start.ps1" 'new start'
    Write-File "$hsSrc\hookshot\PIN" "repo=https://github.com/NotRexed/Hookshot`r`ncommit=$('a' * 40)`r`n"
    Write-File "$hsSrc\hookshot\hookshot_coop.dll" 'module'
    Write-File "$hsSrc\scripts\verify_kit.ps1" 'exit 0'
    Write-File "$hsSrc\coop-options.ini" "LICHII_COOP_PUPPET=1`r`n"
    Write-File "$hsSrc\MANIFEST.txt" "# Files`r`nStart OoT Co-op.bat`r`nscripts\start.ps1`r`nhookshot\PIN`r`nhookshot\hookshot_coop.dll`r`nVERSION.txt`r`n"
    $hsZip = Join-Path $assets 'oot-coop-v0.1.0-beta4.zip'
    & "$env:SystemRoot\System32\tar.exe" -a -c -f $hsZip -C (Join-Path $tmp 'hsrc') 'oot-coop-v0.1.0-beta4'
    if ($LASTEXITCODE -ne 0) { throw 'tar failed' }
    [System.IO.File]::WriteAllText("$hsZip.sha256", "$((Get-FileHash -LiteralPath $hsZip -Algorithm SHA256).Hash.ToLowerInvariant())  oot-coop-v0.1.0-beta4.zip`n")
    $hsList = Join-Path $tmp 'releases-hs.json'
    [System.IO.File]::WriteAllText($hsList, (ConvertTo-Json -Depth 5 @(
        @{ tag_name = 'v0.1.0-beta4'; draft = $false; html_url = 'local'; assets = @(
            @{ name = 'oot-coop-v0.1.0-beta4.zip'; browser_download_url = $hsZip; size = (Get-Item $hsZip).Length },
            @{ name = 'oot-coop-v0.1.0-beta4.zip.sha256'; browser_download_url = "$hsZip.sha256"; size = 80 }) })))
    Check (Test-KitFolder $hsSrc) 'a Hookshot-only kit is a kit folder'
    Check (-not (Test-KitFolder (Join-Path $tmp 'hsrc'))) 'its parent is not'
    Check ((Test-KitNewKit $hsSrc) -eq '') 'a Hookshot-only kit may be installed'
    # From v0.11.3 "Start Squadala.bat" (and "Start OoT Co-op.bat", its old name, a call of it); a kit up to v0.11.2 has only the old one.
    $sqSrc = Join-Path $tmp 'sq-new'
    Write-File "$sqSrc\Start Squadala.bat" 'new launcher'; Write-File "$sqSrc\scripts\start.ps1" 'x'
    Write-File "$sqSrc\hookshot\PIN" 'tag=x'; Write-File "$sqSrc\hookshot\hookshot_coop.dll" 'dll'
    Check ((Test-KitNewKit $sqSrc) -eq '' -and (Test-KitFolder $sqSrc)) 'a kit with only Start Squadala.bat may be installed and is a kit'
    Check ((Get-KitStartFile $sqSrc) -eq "$sqSrc\Start Squadala.bat") 'the start file: Start Squadala.bat'
    Remove-Item -LiteralPath "$sqSrc\Start Squadala.bat"
    Check ((Test-KitNewKit $sqSrc) -match 'Start Squadala\.bat' -and -not (Test-KitFolder $sqSrc)) 'a kit with no start file is refused'
    Write-File "$sqSrc\Start OoT Co-op.bat" 'old launcher'; Write-File "$sqSrc\Start Squadala.bat" 'new launcher'
    if (Test-Path -LiteralPath $v0112) {
        $r = & { param($f, $d) . $f; @((Test-KitNewKit $d), (Test-KitFolder $d)) } $v0112 $sqSrc
        Check ($r[0] -eq '' -and $r[1]) 'the v0.11.2 updater takes a v0.11.3 kit (it has Start OoT Co-op.bat too)'
    }
    Remove-Item -LiteralPath "$hsSrc\hookshot\hookshot_coop.dll"
    Check ((Test-KitNewKit $hsSrc) -match 'hookshot_coop\.dll') 'a Hookshot-only kit without the module is refused'
    Write-File "$hsSrc\hookshot\hookshot_coop.dll" 'module'
    $hk = Join-Path $tmp 'kit-to-hs'; New-OldKit $hk
    Write-File "$hk\Play-OoT-Coop.bat" 'old launcher'
    Write-File "$hk\MANIFEST.txt" "# Files`r`nHost.bat`r`nPlay-OoT-Coop.bat`r`nemulator\lichii.exe`r`ntools\gone.txt`r`nVERSION.txt`r`n"
    $desk = Join-Path $tmp 'desktop'
    New-Item -ItemType Directory -Force -Path $desk | Out-Null
    $sh = New-Object -ComObject WScript.Shell
    $lnk = $sh.CreateShortcut((Join-Path $desk 'Play OoT Co-op.lnk')); $lnk.TargetPath = "$hk\Play-OoT-Coop.bat"; $lnk.Save()
    $env:OOT_COOP_DESKTOP = $desk
    try { $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $hk -Yes -Api $hsList 2>&1 } finally { Remove-Item env:OOT_COOP_DESKTOP }
    $text = $out -join ' '
    Check ($LASTEXITCODE -eq 0 -and (Get-KitVersion $hk) -eq 'v0.1.0-beta4') "emulator kit -> Hookshot kit: updated [$(($out | Select-Object -Last 3) -join ' / ')]"
    Check (-not (Test-Path "$hk\emulator\lichii.exe") -and -not (Test-Path "$hk\Host.bat") -and -not (Test-Path "$hk\Play-OoT-Coop.bat")) 'emulator kit -> Hookshot kit: lichii.exe, Host.bat and Play-OoT-Coop.bat removed'
    Check ((Read-File "$hk\backup-v0.1.0-beta2\emulator\lichii.exe") -eq 'old exe') 'emulator kit -> Hookshot kit: the emulator is in the backup'
    Check ((Read-File "$hk\Start OoT Co-op.bat") -eq 'new launcher') 'emulator kit -> Hookshot kit: the new launcher is there'
    Test-PlayerKept $hk 'emulator kit -> Hookshot kit'
    Check ((Read-File "$hk\emulator\user\cache\shader\0100F2C0115B6000\vulkan.bin") -eq 'old shaders') 'emulator kit -> Hookshot kit: the shader cache is the player''s, left alone'
    Check ($text -match 'Longshot only' -and $text -match 'emulator.user' -and $text -match 'Start OoT Co-op\.bat') "emulator kit -> Longshot kit: says what went and what stayed [$text]"
    Check ($sh.CreateShortcut((Join-Path $desk 'Play OoT Co-op.lnk')).TargetPath -ieq "$hk\Start OoT Co-op.bat") 'emulator kit -> Hookshot kit: the desktop shortcut starts the new launcher'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $hk -Check -Api $hsList 2>&1
    Check ($LASTEXITCODE -eq 0 -and ($out -join ' ') -notmatch 'not a co-op kit') "a Hookshot-only kit can be updated again [$($out -join ' ')]"

    # --- revert-b: going back. Hookshot-only kits v0.10.1 (another Longshot commit), v0.11.0 (the kit), v0.11.1 and
    # v0.11.2 (other patches): the version an update replaces is kept in previous\, Revert.bat puts it back, the start
    # does not update straight back, Update.bat goes forward again, Update.bat -Version installs an older release.
    $rv = Join-Path $tmp 'revert'
    function New-HsKit([string]$Dir, [string]$Ver, [string]$Commit, [string]$Patch, [string[]]$Extra = @()) {
        Write-File "$Dir\VERSION.txt" "kit: oot-coop-$Ver (release $Ver)`r`nkind: hookshot`r`n"
        Write-File "$Dir\Start OoT Co-op.bat" "launcher $Ver"
        Write-File "$Dir\scripts\start.ps1" "start $Ver"
        Write-File "$Dir\scripts\update.ps1" "# updater of $Ver"
        Write-File "$Dir\Update.bat" "Update.bat of $Ver"
        Write-File "$Dir\hookshot\PIN" "runtime=Longshot`r`ncommit=$Commit`r`n"
        Write-File "$Dir\hookshot\TOOLS.txt" "release=v3.0.0-rc.3`r`nsource_commit=$Commit`r`n"
        Write-File "$Dir\hookshot\patches\0001-coop.patch" $Patch
        Write-File "$Dir\hookshot\hookshot_coop.dll" "module $Ver"
        foreach ($e in $Extra) { Write-File "$Dir\$e" "$e of $Ver" }
        $files = @(Get-KitFiles $Dir)
        Write-File "$Dir\MANIFEST.txt" ("# Files`r`nMANIFEST.txt`r`n" + (($files | ForEach-Object { "$_`r`n" }) -join ''))
    }
    $rvAssets = Join-Path $rv 'assets'
    function New-HsRelease([string]$Ver, [string]$Commit, [string]$Patch, [string[]]$Extra = @()) {
        $src = Join-Path $rv "src-$Ver"
        New-HsKit "$src\oot-coop-$Ver" $Ver $Commit $Patch $Extra
        # (the release's updater is this one: an update installs it, a revert must keep it)
        Copy-Item -LiteralPath $updater -Destination "$src\oot-coop-$Ver\scripts\update.ps1" -Force
        Write-File "$src\oot-coop-$Ver\coop-options.ini" "auto_update = ask`r`n"
        New-Item -ItemType Directory -Force -Path $rvAssets | Out-Null
        $z = Join-Path $rvAssets "oot-coop-$Ver-windows.zip"
        & "$env:SystemRoot\System32\tar.exe" -a -c -f $z -C $src "oot-coop-$Ver"
        if ($LASTEXITCODE -ne 0) { throw 'tar failed' }
        [System.IO.File]::WriteAllText("$z.sha256", "$((Get-FileHash -LiteralPath $z -Algorithm SHA256).Hash.ToLowerInvariant())  oot-coop-$Ver-windows.zip`n")
        return @{ tag_name = $Ver; draft = $false; html_url = 'local'; assets = @(
            @{ name = "oot-coop-$Ver-windows.zip"; browser_download_url = $z; size = (Get-Item $z).Length },
            @{ name = "oot-coop-$Ver-windows.zip.sha256"; browser_download_url = "$z.sha256"; size = 80 }) }
    }
    $c1 = 'a' * 40; $c0 = 'b' * 40
    $r0101 = New-HsRelease 'v0.10.1' $c0 'patch 0.10.1' @('scripts\only-0.10.1.ps1')
    $r0111 = New-HsRelease 'v0.11.1' $c1 'patch 0.11.1' @('scripts\new-in-0.11.1.ps1')
    $r0112 = New-HsRelease 'v0.11.2' $c1 'patch 0.11.2'
    $l1 = Join-Path $rv 'list-0.11.1.json'; [System.IO.File]::WriteAllText($l1, (ConvertTo-Json -Depth 5 @($r0111, $r0101)))
    $l2 = Join-Path $rv 'list-0.11.2.json'; [System.IO.File]::WriteAllText($l2, (ConvertTo-Json -Depth 5 @($r0112, $r0111, $r0101)))
    $rk = Join-Path $rv 'kit'
    New-HsKit $rk 'v0.11.0' $c1 'patch 0.11.0' @('scripts\gone-in-0.11.1.ps1')
    Write-File "$rk\coop-options.ini" "auto_update = yes`r`nmine = 1`r`n"
    Write-File "$rk\hookshot\game\save\slot_00\progress.sav" 'my save'
    Write-File "$rk\hookshot\game\coop.ini" 'name = Saria'
    Write-File "$rk\logs\start.log" 'my log'
    $playerKept = {
        param($What)
        Check ((Read-File "$rk\hookshot\game\save\slot_00\progress.sav") -eq 'my save' -and (Read-File "$rk\hookshot\game\coop.ini") -eq 'name = Saria' -and
            (Read-File "$rk\logs\start.log") -eq 'my log' -and (Read-File "$rk\coop-options.ini") -match 'mine = 1') "${What}: saves, the game, coop.ini, logs and coop-options.ini kept"
    }
    # 1. An update keeps the version it replaces, with nothing of the player's in it.
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $rk -Yes -Api $l1 2>&1
    $text = $out -join ' '
    Check ($LASTEXITCODE -eq 0 -and (Get-KitVersion $rk) -eq 'v0.11.1') "revert: 0.11.0 -> 0.11.1 updated [$(($out | Select-Object -Last 2) -join ' / ')]"
    $p0 = "$rk\previous\v0.11.0"
    Check ((Get-KitVersion $p0) -eq 'v0.11.0' -and (Read-File "$p0\scripts\start.ps1") -eq 'start v0.11.0' -and (Read-File "$p0\scripts\gone-in-0.11.1.ps1") -match 'v0.11.0' -and
        (Read-File "$p0\hookshot\patches\0001-coop.patch") -eq 'patch 0.11.0' -and (Read-File "$p0\scripts\update.ps1") -eq '# updater of v0.11.0') 'revert: the update kept 0.11.0''s own files in previous\v0.11.0'
    Check (-not (Test-Path "$p0\hookshot\game") -and -not (Test-Path "$p0\logs") -and -not (Test-Path "$p0\coop-options.ini") -and -not (Test-Path "$p0\backup-v0.11.0")) 'revert: and nothing of the player''s (game, saves, logs, coop-options.ini, backups)'
    Check (-not (Test-Path "$rk\previous\v0.11.0.part")) 'revert: no half-made folder left'
    Check ($text -match 'Changed your mind\? Update\.bat -Revert goes back to v0\.11\.0') "revert: the update says how to go back [$text]"
    Check ((Test-KitPlayerPath 'previous\v0.11.0\scripts\start.ps1') -and (Test-KitPlayerPath 'stay-on-version.txt')) 'revert: previous\ and stay-on-version.txt are never the kit''s files'
    & $playerKept 'revert, after the update'
    # 2. Revert.bat: back to 0.11.0, with the plain warning.
    Write-File "$rk\Revert.bat" ([System.IO.File]::ReadAllText((Join-Path $release 'kit\Tools\Revert.bat')))
    & (Join-Path $release 'make_update_bat.ps1') -Out "$rk\Update.bat"
    $updBat = [System.IO.File]::ReadAllText("$rk\Update.bat")
    $out = cmd.exe /c "$rk\Revert.bat -Api $l1 <NUL" 2>&1   # (the temp folder: no spaces)
    $text = $out -join ' '
    Check ((Get-KitVersion $rk) -eq 'v0.11.0') "revert: Revert.bat went back to 0.11.0 [$(($out | Select-Object -Last 4) -join ' / ')]"
    Check ($text -match 'SAME version' -and $text -match 'Tell your friends' -and $text -match 'Every player in a session needs the same version: v0\.11\.0') "revert: it says every player needs the same version, tell your friends [$text]"
    Check ((Read-File "$rk\scripts\start.ps1") -eq 'start v0.11.0' -and (Read-File "$rk\scripts\gone-in-0.11.1.ps1") -match 'v0.11.0' -and
        -not (Test-Path "$rk\scripts\new-in-0.11.1.ps1") -and (Read-File "$rk\hookshot\patches\0001-coop.patch") -eq 'patch 0.11.0') 'revert: 0.11.0''s files are back, 0.11.1''s own file is gone'
    Check ((Read-File "$rk\scripts\update.ps1") -eq [System.IO.File]::ReadAllText($updater) -and (Read-File "$rk\Update.bat") -eq $updBat -and (Test-Path "$rk\Revert.bat")) 'revert: the newer updater stays (scripts\update.ps1, Update.bat, Revert.bat)'
    Check ((Read-File "$rk\stay-on-version.txt") -match '(?m)^stay=v0\.11\.0\r?$' -and (Read-File "$rk\stay-on-version.txt") -match '(?m)^left=v0\.11\.1\r?$') 'revert: stay-on-version.txt says stay on 0.11.0, left 0.11.1'
    Check ((Get-KitVersion "$rk\previous\v0.11.1") -eq 'v0.11.1') 'revert: 0.11.1 is kept, to go forward again'
    Check ($text -match 'updates the co-op game for v0\.11\.0 \(a few minutes\)') "revert: other patches: the game is updated on the next start, said [$text]"
    & $playerKept 'revert, after Revert.bat'
    # 3. The start does not update straight back: only a release newer than the one left, and then it asks.
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File "$rk\scripts\update.ps1" -Status -Kit $rk -Api $l1 2>&1
    Check ((($out | Where-Object { "$_".Trim() }) -join '') -eq 'current') "revert: the start check is quiet about 0.11.1, the version left [$($out -join '|')]"
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File "$rk\scripts\update.ps1" -Check -Kit $rk -Api $l1 2>&1
    Check (($out -join ' ') -match 'You stay on v0\.11\.0 \(you went back from v0\.11\.1\)') "revert: -Check says the kit stays [$($out -join ' ')]"
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File "$rk\scripts\update.ps1" -Status -Kit $rk -Api $l2 2>&1
    Check ((($out | Where-Object { "$_".Trim() }) -join '|') -eq 'newer v0.11.2') "revert: a release newer than the one left is offered [$($out -join '|')]"
    $out = '' | & $ps -NoProfile -ExecutionPolicy Bypass -File "$rk\scripts\update.ps1" -Launch -Kit $rk -Api $l2 2>&1
    Check ($LASTEXITCODE -eq 0 -and (Get-KitVersion $rk) -eq 'v0.11.0' -and ($out -join ' ') -match 'went back to v0\.11\.0 on purpose' -and ($out -join ' ') -match 'Staying on') "revert: auto_update = yes still asks, no answer stays [$LASTEXITCODE $(($out | Select-Object -Last 2) -join ' / ')]"
    # 4. Update.bat goes forward again and forgets the stay.
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $rk -Yes -Api $l1 2>&1
    Check ($LASTEXITCODE -eq 0 -and (Get-KitVersion $rk) -eq 'v0.11.1' -and -not (Test-Path "$rk\stay-on-version.txt")) "revert: Update.bat goes forward to 0.11.1, the stay is gone [$(($out | Select-Object -Last 2) -join ' / ')]"
    Check ((Read-File "$rk\scripts\start.ps1") -eq 'start v0.11.1' -and (Test-Path "$rk\scripts\new-in-0.11.1.ps1") -and -not (Test-Path "$rk\scripts\gone-in-0.11.1.ps1")) 'revert: and 0.11.1''s files are back'
    $kept = @(Get-ChildItem -LiteralPath "$rk\previous" -Directory | ForEach-Object Name)
    Check ($kept.Count -eq 2 -and $kept -contains 'v0.11.0') "revert: the last 2 versions are kept [$($kept -join ', ')]"
    # 5. Update.bat -Version: an older release by its tag (another Longshot commit: the game is built again, said).
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $rk -Yes -Api $l1 -Version v0.10.1 2>&1
    $text = $out -join ' '
    Check ($LASTEXITCODE -eq 0 -and (Get-KitVersion $rk) -eq 'v0.10.1' -and (Test-Path "$rk\scripts\only-0.10.1.ps1") -and (Read-File "$rk\scripts\update.ps1") -eq [System.IO.File]::ReadAllText($updater)) "revert: -Version v0.10.1 installs that release, the updater stays [$(($out | Select-Object -Last 3) -join ' / ')]"
    Check ($text -match 'SHA-256 checked' -and $text -match 'same version' -and $text -match 'built again for v0\.10\.1') "revert: -Version checks the SHA-256, warns, says the game is built again [$text]"
    Check ((Read-File "$rk\stay-on-version.txt") -match '(?m)^stay=v0\.10\.1\r?$' -and (Read-File "$rk\stay-on-version.txt") -match '(?m)^left=v0\.11\.1\r?$') 'revert: and stays on 0.10.1'
    $kept = @(Get-ChildItem -LiteralPath "$rk\previous" -Directory | ForEach-Object Name)
    Check ($kept.Count -eq 2 -and $kept -contains 'v0.11.1') "revert: still 2 kept, 0.11.1 among them [$($kept -join ', ')]"
    & $playerKept 'revert, after -Version'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $rk -Yes -Api $l1 -Version v0.10.1 2>&1
    Check ($LASTEXITCODE -eq 0 -and ($out -join ' ') -match 'is v0\.10\.1 already') '-Version of the kit''s own version: nothing to do'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $rk -Yes -Api $l1 -Version v0.9.9 2>&1
    Check ($LASTEXITCODE -eq 1 -and ($out -join ' ') -match 'No release v0\.9\.9') '-Version of a release that does not exist: said, nothing changed'
    # 6. A kit an older updater updated (no previous\, only its backup-<version>\): Revert.bat uses the backup.
    $bk = Join-Path $rv 'kit-old-updater'
    New-HsKit $bk 'v0.11.1' $c1 'patch 0.11.1'
    New-HsKit "$bk\backup-v0.10.1" 'v0.10.1' $c0 'patch 0.10.1'
    Copy-Item -LiteralPath $updater -Destination "$bk\scripts\update.ps1" -Force
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File "$bk\scripts\update.ps1" -Kit $bk -Yes -Revert 2>&1
    Check ($LASTEXITCODE -eq 0 -and (Get-KitVersion $bk) -eq 'v0.10.1' -and (Read-File "$bk\hookshot\patches\0001-coop.patch") -eq 'patch 0.10.1') "revert: from the backup an older updater left [$(($out | Select-Object -Last 2) -join ' / ')]"
    Check (($out -join ' ') -match 'built again for v0\.10\.1') 'revert: another Longshot commit: the game is built again, said'
    # 7. Nothing kept: says how to get an older release.
    $nk2 = Join-Path $rv 'kit-nothing'
    New-HsKit $nk2 'v0.11.1' $c1 'patch 0.11.1'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $nk2 -Yes -Revert 2>&1
    Check ($LASTEXITCODE -eq 1 -and ($out -join ' ') -match 'Update\.bat -Version v0\.10\.1' -and (Get-KitVersion $nk2) -eq 'v0.11.1') "revert: nothing kept -> says Update.bat -Version, nothing changed [$($out -join ' ')]"
    # 7b. A backup-*\ that misses a file its MANIFEST.txt names (an update that failed while copying) is never gone back to.
    $pk = Join-Path $rv 'kit-partial-backup'
    New-HsKit $pk 'v0.11.1' $c1 'patch 0.11.1'
    New-HsKit "$pk\backup-v0.10.1" 'v0.10.1' $c0 'patch 0.10.1' @('scripts\only-0.10.1.ps1')
    Remove-Item -LiteralPath "$pk\backup-v0.10.1\scripts\only-0.10.1.ps1"
    Check (-not (Test-KitComplete "$pk\backup-v0.10.1") -and (Test-KitComplete "$rv\src-v0.10.1\oot-coop-v0.10.1")) 'revert: a backup missing a file of its MANIFEST.txt is not complete'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $pk -Yes -Revert 2>&1
    Check ($LASTEXITCODE -eq 1 -and (Get-KitVersion $pk) -eq 'v0.11.1') "revert: a partial backup is not gone back to [$(($out | Select-Object -Last 1) -join ' ')]"
    # 7c. A damaged or hand-edited VERSION.txt never names a folder: the update goes on, nothing outside previous\ goes.
    foreach ($bad in '..', '..\..', 'v0.1.0-..', 'v0.1.0.') { Check (-not (Test-KitSafeVersion $bad)) "a version that could be a path is refused: '$bad'" }
    Check (Test-KitSafeVersion 'v0.11.0-rc.1') 'a test build version is fine'
    Check ($(try { Remove-KitPreviousDir $rk $rv; $false } catch { $true }) -and (Test-Path $rv)) 'previous\ removal refuses a folder outside previous\'
    foreach ($bad in '..', '..\..') {
        $hk2 = Join-Path $rv "kit-hostile-$($bad.Length)\kit"
        New-HsKit $hk2 'v0.11.0' $c1 'patch 0.11.0'
        Write-File "$hk2\VERSION.txt" "kit: oot-coop-x (release $bad)`r`n"
        Write-File "$hk2\hookshot\game\save\slot_00\progress.sav" 'my save'
        Write-File "$(Split-Path -Parent $hk2)\beside-the-kit.txt" 'not the kit''s'
        $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $hk2 -Yes -Api $l1 2>&1
        Check ($LASTEXITCODE -eq 0 -and (Get-KitVersion $hk2) -eq 'v0.11.1') "VERSION.txt '(release $bad)': the update goes on [$(($out | Select-Object -Last 1) -join ' ')]"
        Check ((Read-File "$hk2\hookshot\game\save\slot_00\progress.sav") -eq 'my save' -and (Test-Path "$(Split-Path -Parent $hk2)\beside-the-kit.txt") -and
            (Test-Path "$hk2\Start OoT Co-op.bat") -and -not (Test-Path "$hk2\previous")) "VERSION.txt '(release $bad)': nothing deleted, nothing kept under that name"
    }
    # 8a. One start file (v0.11.4): "Start OoT Co-op.bat" (the name up to v0.11.3) goes, and every shortcut, Start menu
    # entry, taskbar pin and Steam entry that started it starts "Start Squadala.bat"; Revert.bat back to v0.11.3 or
    # v0.11.2 brings that version's files back, and the links follow the start file the kit has then.
    $one = Join-Path $tmp 'one-start'
    function New-SqKit([string]$Dir, [string]$Ver, [bool]$OldBat, [bool]$NewBat) {
        Write-File "$Dir\VERSION.txt" "kit: Squadala-$Ver (release $Ver)`r`nkind: hookshot`r`n"
        if ($OldBat) { Write-File "$Dir\Start OoT Co-op.bat" "old name of $Ver" }
        if ($NewBat) { Write-File "$Dir\Start Squadala.bat" "start of $Ver" }
        Write-File "$Dir\scripts\start.ps1" "start $Ver"
        Write-File "$Dir\hookshot\PIN" "runtime=Longshot`r`ncommit=$('c' * 40)`r`n"
        Write-File "$Dir\hookshot\TOOLS.txt" "release=v3.0.0-rc.5`r`nsource_commit=$('c' * 40)`r`n"
        Write-File "$Dir\hookshot\patches\0001-coop.patch" 'patch'
        Write-File "$Dir\hookshot\hookshot_coop.dll" "module $Ver"
        $files = @(Get-KitFiles $Dir)
        Write-File "$Dir\MANIFEST.txt" ("# Files`r`nMANIFEST.txt`r`n" + (($files | ForEach-Object { "$_`r`n" }) -join ''))
    }
    $oneAssets = Join-Path $one 'assets'
    New-Item -ItemType Directory -Force -Path $oneAssets | Out-Null
    $src = Join-Path $one 'src'
    New-SqKit "$src\Squadala-v0.11.4" 'v0.11.4' $false $true
    Copy-Item -LiteralPath $updater -Destination "$src\Squadala-v0.11.4\scripts\update.ps1" -Force
    $z = Join-Path $oneAssets 'Squadala-v0.11.4-windows.zip'
    & "$env:SystemRoot\System32\tar.exe" -a -c -f $z -C $src 'Squadala-v0.11.4'
    if ($LASTEXITCODE -ne 0) { throw 'tar failed' }
    [System.IO.File]::WriteAllText("$z.sha256", "$((Get-FileHash -LiteralPath $z -Algorithm SHA256).Hash.ToLowerInvariant())  Squadala-v0.11.4-windows.zip`n")
    # (the release as it goes up from v0.11.4: no oot-coop-* asset)
    $r0114 = @{ tag_name = 'v0.11.4'; draft = $false; html_url = 'local'; assets = @(
        @{ name = 'Squadala-v0.11.4-windows.zip'; browser_download_url = $z; size = (Get-Item $z).Length },
        @{ name = 'Squadala-v0.11.4-windows.zip.sha256'; browser_download_url = "$z.sha256"; size = 80 },
        @{ name = 'Update.bat'; browser_download_url = "$z.sha256"; size = 80 }) }
    $l4 = Join-Path $one 'list.json'; [System.IO.File]::WriteAllText($l4, (ConvertTo-Json -Depth 5 @($r0114)))
    # The player's places: a desktop, a Start menu with a folder, a taskbar pin, and a Steam with two users.
    $places = @("$one\desktop", "$one\startmenu", "$one\pinned")
    foreach ($p in $places) { New-Item -ItemType Directory -Force -Path $p | Out-Null }
    New-Item -ItemType Directory -Force -Path "$one\startmenu\Squadala" | Out-Null
    $steam = Join-Path $one 'steam'
    function New-Link([string]$Path, [string]$Target) { $l = $sh.CreateShortcut($Path); $l.TargetPath = $Target; $l.Save() }
    function Get-Link([string]$Path) { $sh.CreateShortcut($Path).TargetPath }
    function New-SteamList([string]$User, [string]$Target) {
        $f = Join-Path $steam "userdata\$User\config\shortcuts.vdf"
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $f) | Out-Null
        # (binary fields around the text: NUL and other bytes must come through as they are)
        $b = [byte[]](@(0, 0x73, 0x68, 0x6F, 0x72, 0x74, 0x63, 0x75, 0x74, 0x73, 0, 0, 0x30, 0, 1, 0x45, 0x78, 0x65, 0) +
            [System.Text.Encoding]::UTF8.GetBytes("`"$Target`"") + @(0, 2, 0xFF, 0xFE, 0x80, 0) +
            [System.Text.Encoding]::UTF8.GetBytes('Squadala') + @(0, 8, 8))
        [System.IO.File]::WriteAllBytes($f, $b)
        return $f
    }
    $env:OOT_COOP_SHORTCUT_DIRS = $places -join ';'
    $env:OOT_COOP_STEAM_DIR = $steam
    try {
        foreach ($from in 'v0.11.3', 'v0.11.2') {
            $k = Join-Path $one "kit-$from"
            # v0.11.3: both files (the old one a call of the new); v0.11.2: only the old one.
            New-SqKit $k $from $true ($from -eq 'v0.11.3')
            Write-File "$k\hookshot\game\save\slot_00\progress.sav" 'my save'
            Write-File "$k\coop-options.ini" "auto_update = ask`r`nmine = 1`r`n"
            Write-File "$k\Revert.bat" ([System.IO.File]::ReadAllText((Join-Path $release 'kit\Tools\Revert.bat')))
            Copy-Item -LiteralPath $updater -Destination "$k\scripts\update.ps1" -Force
            & (Join-Path $release 'make_update_bat.ps1') -Out "$k\Update.bat"
            $other = Join-Path $one "other-$from"; New-SqKit $other 'v0.11.3' $true $true
            New-Link "$one\desktop\Play Squadala.lnk" "$k\Start OoT Co-op.bat"
            New-Link "$one\startmenu\Squadala\My co-op.lnk" "$k\Start OoT Co-op.bat"
            New-Link "$one\pinned\Squadala.lnk" "$k\Start OoT Co-op.bat"
            New-Link "$one\desktop\Other kit.lnk" "$other\Start OoT Co-op.bat"
            $vdf = New-SteamList '111' "$k\Start OoT Co-op.bat"
            $vdfOther = New-SteamList '222' "$other\Start OoT Co-op.bat"
            $otherBytes = [System.IO.File]::ReadAllBytes($vdfOther)
            $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $k -Yes -Api $l4 2>&1
            $text = $out -join ' '
            Check ($LASTEXITCODE -eq 0 -and (Get-KitVersion $k) -eq 'v0.11.4') "one start file, $from -> v0.11.4: updated [$(($out | Select-Object -Last 3) -join ' / ')]"
            Check (-not (Test-Path "$k\Start OoT Co-op.bat") -and (Read-File "$k\Start Squadala.bat") -eq 'start of v0.11.4') "one start file, ${from}: Start OoT Co-op.bat is gone, Start Squadala.bat is v0.11.4's"
            Check ((Read-File "$k\hookshot\game\save\slot_00\progress.sav") -eq 'my save' -and (Read-File "$k\coop-options.ini") -match 'mine = 1') "one start file, ${from}: saves and coop-options.ini kept"
            Check ((Read-File "$k\previous\$from\Start OoT Co-op.bat") -eq "old name of $from") "one start file, ${from}: the old file is kept in previous\$from"
            $new = "$k\Start Squadala.bat"
            Check ((Get-Link "$one\desktop\Play Squadala.lnk") -ieq $new -and (Get-Link "$one\startmenu\Squadala\My co-op.lnk") -ieq $new -and
                (Get-Link "$one\pinned\Squadala.lnk") -ieq $new) "one start file, ${from}: the desktop, Start menu and taskbar shortcuts start Start Squadala.bat"
            Check ((Get-Link "$one\desktop\Other kit.lnk") -ieq "$other\Start OoT Co-op.bat") "one start file, ${from}: another kit's shortcut is left alone"
            $vb = [System.IO.File]::ReadAllBytes($vdf)
            $vt = [System.Text.Encoding]::GetEncoding(28591).GetString($vb)
            Check ($vt.Contains("`"$new`"") -and -not $vt.Contains('Start OoT Co-op.bat') -and $vb[0] -eq 0 -and $vb[-1] -eq 8 -and $vt.Contains([string][char]0xFF + [char]0xFE + [char]0x80)) "one start file, ${from}: the Steam entry starts Start Squadala.bat, its other bytes as they were"
            Check ((Test-Path "$vdf.before-squadala") -and ([System.IO.File]::ReadAllBytes($vdfOther).Length -eq $otherBytes.Length) -and
                -not (Test-Path "$vdfOther.before-squadala")) "one start file, ${from}: Steam's list kept as it was beside it; another kit's Steam entry untouched"
            Check ($text -match 'now starts "Start Squadala\.bat"' -and $text -match 'Steam entry') "one start file, ${from}: says which shortcuts moved [$text]"
            # Revert.bat: back to that version's own files; the links follow its start file.
            $out = cmd.exe /c "$k\Revert.bat -Api $l4 <NUL" 2>&1
            $text = $out -join ' '
            Check ((Get-KitVersion $k) -eq $from -and (Read-File "$k\Start OoT Co-op.bat") -eq "old name of $from") "one start file, Revert.bat back to ${from}: its Start OoT Co-op.bat is back [$(($out | Select-Object -Last 3) -join ' / ')]"
            Check ((Read-File "$k\hookshot\game\save\slot_00\progress.sav") -eq 'my save') "one start file, Revert.bat back to ${from}: the save kept"
            if ($from -eq 'v0.11.3') {
                Check ((Read-File "$k\Start Squadala.bat") -eq 'start of v0.11.3' -and (Get-Link "$one\desktop\Play Squadala.lnk") -ieq $new) 'one start file, back to v0.11.3: both start files, the shortcuts start Start Squadala.bat'
                & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $k -Tidy | Out-Null
                Check (Test-Path "$k\Start OoT Co-op.bat") 'one start file, back to v0.11.3: the start (-Tidy) keeps the old name its MANIFEST.txt lists'
            } else {
                $back = "$k\Start OoT Co-op.bat"
                Check (-not (Test-Path "$k\Start Squadala.bat") -and (Get-Link "$one\desktop\Play Squadala.lnk") -ieq $back -and (Get-Link "$one\pinned\Squadala.lnk") -ieq $back -and
                    [System.Text.Encoding]::GetEncoding(28591).GetString([System.IO.File]::ReadAllBytes($vdf)).Contains("`"$back`"")) "one start file, back to v0.11.2: Start Squadala.bat went, the shortcuts and Steam start Start OoT Co-op.bat again [$text]"
            }
            Remove-Item -LiteralPath "$one\desktop\*", "$one\pinned\*", "$one\startmenu\Squadala\*" -Force
        }
        # An updater up to v0.11.3 installs v0.11.4: it removes Start OoT Co-op.bat by its MANIFEST.txt and moves only
        # "Play Squadala" on the desktop. The new kit's first start (play.ps1 -NoUpdate: update.ps1 -Tidy) moves the rest.
        $k = Join-Path $one 'kit-by-old-updater'
        New-SqKit $k 'v0.11.4' $false $true
        Copy-Item -LiteralPath $updater -Destination "$k\scripts\update.ps1" -Force
        New-Link "$one\startmenu\Squadala\My co-op.lnk" "$k\Start OoT Co-op.bat"
        $vdf = New-SteamList '333' "$k\Start OoT Co-op.bat"
        $out = & $ps -NoProfile -ExecutionPolicy Bypass -File "$k\scripts\update.ps1" -Kit $k -Tidy 2>&1
        Check ($LASTEXITCODE -eq 0 -and (Get-Link "$one\startmenu\Squadala\My co-op.lnk") -ieq "$k\Start Squadala.bat" -and
            [System.Text.Encoding]::GetEncoding(28591).GetString([System.IO.File]::ReadAllBytes($vdf)).Contains("`"$k\Start Squadala.bat`"")) "one start file: -Tidy after an older updater moves the Start menu and Steam entries [$($out -join ' ')]"
        # A v0.11.4 kit that still has the old file (copied in by hand, or an install that never removed it): the start
        # moves its links and removes it; -Status (every start) does the same, silently.
        Write-File "$k\Start OoT Co-op.bat" 'old name'
        New-Link "$one\desktop\Play Squadala.lnk" "$k\Start OoT Co-op.bat"
        $st = & $ps -NoProfile -ExecutionPolicy Bypass -File "$k\scripts\update.ps1" -Kit $k -Status -Api $l4 2>&1
        Check (-not (Test-Path "$k\Start OoT Co-op.bat") -and (Get-Link "$one\desktop\Play Squadala.lnk") -ieq "$k\Start Squadala.bat" -and ($st -join '') -notmatch 'shortcut') "one start file: -Status removes a stray Start OoT Co-op.bat after moving its link, and prints only its status [$($st -join ' ')]"
        # The shortcut scan is bounded (0.11.9, row 196: a Desktop of project folders took 30 s to walk and -Status missed
        # play.ps1's 15 s): a shortcut 3 folders down is still moved, one 6 folders down is not looked at, and with
        # no time left (OOT_COOP_LINKS_SECONDS=0) none is.
        New-Item -ItemType Directory -Force "$one\startmenu\Squadala\a\b\c\d\e" | Out-Null
        New-Link "$one\startmenu\Squadala\a\b\Shallow.lnk" "$k\Gone.bat"
        New-Link "$one\startmenu\Squadala\a\b\c\d\e\Deep.lnk" "$k\Gone.bat"
        $env:OOT_COOP_LINKS_SECONDS = '0'
        $null = & $ps -NoProfile -ExecutionPolicy Bypass -File "$k\scripts\update.ps1" -Kit $k -Status -Api $l4 2>&1
        Remove-Item env:OOT_COOP_LINKS_SECONDS
        Check ((Get-Link "$one\startmenu\Squadala\a\b\Shallow.lnk") -ieq "$k\Gone.bat") 'one start file: -Status with no scan time left moves no shortcut'
        $null = & $ps -NoProfile -ExecutionPolicy Bypass -File "$k\scripts\update.ps1" -Kit $k -Status -Api $l4 2>&1
        Check ((Get-Link "$one\startmenu\Squadala\a\b\Shallow.lnk") -ieq "$k\Start Squadala.bat") 'one start file: -Status moves a shortcut 3 folders down'
        Check ((Get-Link "$one\startmenu\Squadala\a\b\c\d\e\Deep.lnk") -ieq "$k\Gone.bat") 'one start file: -Status does not walk 5 folders down'
        $upd = [System.IO.File]::ReadAllText($updater)
        Check ($upd -match "(?s)if \(\`$Status\) \{.*?WriteLine\(.*?'current'.*?Flush\(\).*?Update-KitStartLinks") 'update.ps1 -Status prints its line (flushed) before the shortcut scan'
        Check ($upd.Contains("else { 'current' }")) 'update.ps1 -Status says current when there is nothing to say (a cut-off check is then an answer, not a silence)'
        $playTxt = [System.IO.File]::ReadAllText((Join-Path $release 'kit\scripts\play.ps1'))
        Check ($playTxt -match '\$check\.Kill\(\)[\s\S]{0,700}\$partial') 'play.ps1 keeps a line -Status already printed when it stops a slow check'
        # play.ps1 with -NoUpdate runs -Tidy (the start right after an older updater).
        $play = [System.IO.File]::ReadAllText((Join-Path $release 'kit\scripts\play.ps1'))
        Check ($play -match 'if \(\$NoUpdate -and \(Test-Path \$updater\)\) \{[\s\S]{0,400}-Tidy') 'one start file: play.ps1 -NoUpdate runs update.ps1 -Tidy'
    } finally {
        Remove-Item env:OOT_COOP_SHORTCUT_DIRS, env:OOT_COOP_STEAM_DIR -ErrorAction SilentlyContinue
    }

    # 8. The game: same pin and patches, other patches, another commit.
    Check ((Get-KitGameChange $rk $rk) -eq 'same') 'game change: the same kit -> same'
    Check ((Get-KitGameChange "$rv\src-v0.11.1\oot-coop-v0.11.1" "$rv\src-v0.11.2\oot-coop-v0.11.2") -eq 'patches') 'game change: other patches -> patches'
    Check ((Get-KitGameChange "$rv\src-v0.11.1\oot-coop-v0.11.1" "$rv\src-v0.10.1\oot-coop-v0.10.1") -eq 'pin') 'game change: another Longshot commit-> pin'

    # 9. Update.bat repairs the game's co-op parts (player report 2026-11-19, Velvet: Update.bat "worked", the game's
    # tools\ootrr stayed broken, the randomizer did not work): after an update and when the kit is the newest already,
    # it runs the kit's OWN scripts\hookshot-build.ps1 -Repair (a stub here records the call).
    $gk = Join-Path $tmp 'repair-kit'
    New-HsKit $gk 'v0.11.2' $c1 'patch 0.11.2'
    $stub = "param([switch]`$Repair)`r`n[System.IO.File]::WriteAllText((Join-Path (Split-Path -Parent `$PSScriptRoot) 'repaired.txt'), ""repair=`$Repair"")`r`nWrite-Host 'repair stub ran'`r`nexit `$(if (Test-Path (Join-Path (Split-Path -Parent `$PSScriptRoot) 'fail.txt')) { 2 } else { 0 })`r`n"
    Write-File "$gk\scripts\hookshot-build.ps1" $stub
    Check ((Invoke-KitGameRepair $gk) -eq 0 -and (Read-File "$gk\repaired.txt") -eq 'repair=True') 'repair: the kit''s own hookshot-build.ps1 -Repair runs'
    Write-File "$gk\fail.txt" 'x'
    Check ((Invoke-KitGameRepair $gk) -eq 2) 'repair: its failure is passed on (and said), never thrown'
    Remove-Item -LiteralPath "$gk\fail.txt", "$gk\repaired.txt"
    Write-File "$gk\scripts\hookshot-build.ps1" "param([switch]`$PackOnly)`r`n[System.IO.File]::WriteAllText((Join-Path (Split-Path -Parent `$PSScriptRoot) 'repaired.txt'), 'old')`r`n"
    Check ((Invoke-KitGameRepair $gk) -eq 0 -and -not (Test-Path "$gk\repaired.txt")) 'repair: an older kit''s hookshot-build.ps1 (no -Repair) is not run'
    $ek = Join-Path $tmp 'repair-emu'
    New-Item -ItemType Directory -Force -Path "$ek\emulator" | Out-Null
    Check ((Invoke-KitGameRepair $ek) -eq 0) 'repair: a kit with no Longshot game has nothing to repair'
    # Longshot 4 kits (design-longshot4-install I4): no 0.13 game repair on them; their game change is the program's.
    $v4a = Join-Path $tmp 'v4-kit-a'
    Copy-Item -LiteralPath $gk -Destination $v4a -Recurse
    Remove-Item -LiteralPath "$v4a\repaired.txt" -ErrorAction SilentlyContinue
    Write-File "$v4a\longshot4\squadala-program.json" '{"made_for":"v4.0.0","bases":[]}'
    Write-File "$v4a\longshot4\Longshot.exe" 'program 1'
    Write-File "$v4a\scripts\longshot-install.ps1" '# install'
    Check ((Test-KitV4Kit $v4a) -and -not (Test-KitV4Kit $gk)) 'v4 kit: longshot4\squadala-program.json marks it'
    Check ((Invoke-KitGameRepair $v4a) -eq 0 -and -not (Test-Path "$v4a\repaired.txt")) 'repair: a Longshot 4 kit never runs the 0.13 hookshot-build.ps1 -Repair'
    $v4b = Join-Path $tmp 'v4-kit-b'
    Copy-Item -LiteralPath $v4a -Destination $v4b -Recurse
    Remove-Item -LiteralPath "$v4b\hookshot\PIN" -ErrorAction SilentlyContinue
    Check ((Test-KitNewKit $v4b) -eq '' -and (Test-KitFolder $v4b)) 'v4 kit: installable and a kit without hookshot\PIN (phase I6)'
    Check ((Get-KitGameChange $v4a $v4b) -eq 'same') 'game change: v4 -> v4, same program -> same (co-op files only)'
    Write-File "$v4b\longshot4\Longshot.exe" 'program 2'
    Check ((Get-KitGameChange $v4a $v4b) -eq 'program') 'game change: v4 -> v4, another program -> program'
    Check ((Get-KitGameChange $gk $v4b) -eq 'longshot4') 'game change: a 0.13 kit -> a v4 kit -> longshot4'
    Check ((Get-KitGameChangeText 'longshot4' 'v0.14.0') -match 'Longshot 4' -and (Get-KitGameChangeText 'program' 'v0.14.1') -match '3 minutes') 'game change texts for v4'
    # Whole Update.bat runs: the kit is the newest already -> still repaired; -Check, -Status and -Launch never repair.
    Write-File "$gk\scripts\hookshot-build.ps1" $stub
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $gk -Yes -Api $l2 2>&1
    Check ($LASTEXITCODE -eq 0 -and ($out -join ' ') -match 'newest version' -and ($out -join ' ') -match 'repair stub ran' -and
           (Read-File "$gk\repaired.txt") -eq 'repair=True') "repair: Update.bat on the newest kit still repairs the game [$(($out | Select-Object -Last 3) -join ' / ')]"
    Remove-Item -LiteralPath "$gk\repaired.txt"
    foreach ($flag in '-Check', '-Status') {
        $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $gk $flag -Api $l2 2>&1
        Check (-not (Test-Path "$gk\repaired.txt")) "repair: $flag does not repair"
    }
} finally {
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}

# QuickEdit off (issue #68): update.ps1 carries its own copy of console-mode.ps1's function (it runs alone from a temp
# file); the two must stay the same. Without a console window (CI, output redirected) it says $false and never throws.
$cmText = [System.IO.File]::ReadAllText((Join-Path $release 'kit\scripts\console-mode.ps1')) -replace '\r\n', "`n"
$upText = [System.IO.File]::ReadAllText($updater) -replace '\r\n', "`n"
$fn = $cmText.Substring($cmText.IndexOf('function Disable-KitQuickEdit'))
Check ($fn.Length -gt 100 -and $upText.Contains($fn)) 'QuickEdit: update.ps1 has the same Disable-KitQuickEdit as console-mode.ps1'
$qe = & $ps -NoProfile -ExecutionPolicy Bypass -Command ". '$(Join-Path $release 'kit\scripts\console-mode.ps1')'; Disable-KitQuickEdit; Disable-KitQuickEdit" 2>&1
Check ($LASTEXITCODE -eq 0 -and ($qe -join ',') -in 'False,False', 'True,True') "QuickEdit: no throw, twice in one session [$($qe -join ',')]"

# Row 505 case 3: a Steam folder on a drive that is gone now (update.ps1 runs alone, without kit-paths.ps1's Join-Path).
$free505 = [char[]](68..90) | Where-Object { -not (Get-PSDrive -Name "$_" -PSProvider FileSystem -ErrorAction SilentlyContinue) } | Select-Object -First 1
if ($free505) {
    $env:OOT_COOP_STEAM_DIR = "$($free505):\Steam"
    $r = $null; $threw = ''
    try { $r = @(Get-KitSteamLists) } catch { $threw = "$_" } finally { Remove-Item env:OOT_COOP_STEAM_DIR -ErrorAction SilentlyContinue }
    Check (-not $threw -and $r.Count -eq 0) "row 505: Steam on a gone drive -> no Steam lists, no throw [$threw]"
}

# fix-update-disk-size-0141: only the newest 2 backup-*\ stay (this update's always), at the top and in home.
$lbRoot = Join-Path ([System.IO.Path]::GetTempPath()) ('kit-lb-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
try {
    $i = 0
    foreach ($n in 'backup-v0.11.0', 'backup-v0.12.0', 'backup-v0.13.6', "$KitHomeName\backup-v0.13.7", "$KitHomeName\backup-v0.13.8") {
        $d = Join-Path $lbRoot $n
        New-Item -ItemType Directory -Force -Path $d | Out-Null
        [System.IO.File]::WriteAllText((Join-Path $d 'Host.bat'), 'x')
        (Get-Item -LiteralPath $d).LastWriteTime = (Get-Date).AddDays(-10 + $i); $i++
    }
    New-Item -ItemType Directory -Force -Path (Join-Path $lbRoot 'logs\backup-not-a-kit-one') | Out-Null
    # (this update's backup is the oldest by time here: it stays anyway)
    Limit-KitBackups $lbRoot (Join-Path $lbRoot 'backup-v0.11.0')
    $left = @(Get-ChildItem -LiteralPath $lbRoot -Directory -Filter 'backup-*' | ForEach-Object Name) -join ','
    Check ($left -eq 'backup-v0.11.0,backup-v0.13.6') "backups: top keeps this update's and the newest other ($left)"
    $leftH = @(Get-ChildItem -LiteralPath (Join-Path $lbRoot $KitHomeName) -Directory -Filter 'backup-*' | ForEach-Object Name) -join ','
    Check ($leftH -eq 'backup-v0.13.7,backup-v0.13.8') "backups: home's two stay ($leftH)"
    Check (Test-Path (Join-Path $lbRoot 'logs\backup-not-a-kit-one')) 'backups: only folders directly in the kit or home'
} finally {
    Remove-Item -LiteralPath $lbRoot -Recurse -Force -ErrorAction SilentlyContinue
}

# design-launcher-exe-0144 N2: the launcher window (Squadala.exe at the top) left open while Tools\Update.bat runs. A running
# exe cannot be written or deleted, only renamed: File.Replace renames the running image to "Squadala.exe~RF<hex>.TMP" and
# writes the new one (or Move-KitRunningExeAside: Squadala.exe.old-<n>); the next start (update.ps1 -Tidy, as play.ps1 runs
# it) deletes the old one once it no longer runs.
$lxRoot = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-launcher-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$lxRun = $null
try {
    function Write-LxFile([string]$Path, [string]$Text) {
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
        [System.IO.File]::WriteAllText($Path, $Text)
    }
    function Read-LxFile([string]$Path) { if (Test-Path -LiteralPath $Path) { [System.IO.File]::ReadAllText($Path) } else { '<none>' } }
    function New-LxKit([string]$Dir, [string]$Ver) {
        Write-LxFile "$Dir\VERSION.txt" "kit: Squadala-$Ver (release $Ver)`r`nkind: hookshot`r`n"
        Write-LxFile "$Dir\Start Squadala.bat" "start of $Ver"
        Write-LxFile "$Dir\scripts\start.ps1" "start $Ver"
        Write-LxFile "$Dir\hookshot\PIN" "runtime=Longshot`r`ncommit=$('c' * 40)`r`n"
        Write-LxFile "$Dir\hookshot\TOOLS.txt" "release=v3.0.0-rc.5`r`nsource_commit=$('c' * 40)`r`n"
        Write-LxFile "$Dir\hookshot\patches\0001-coop.patch" 'patch'
        Write-LxFile "$Dir\hookshot\hookshot_coop.dll" "module $Ver"
    }
    function Write-LxManifest([string]$Dir) {
        $files = @(Get-KitFiles $Dir)
        Write-LxFile "$Dir\MANIFEST.txt" ("# Files`r`nMANIFEST.txt`r`n" + (($files | ForEach-Object { "$_`r`n" }) -join ''))
    }
    # A small exe that runs until it is stopped (the launcher window, as far as the file system sees it).
    $csc = Join-Path ([Runtime.InteropServices.RuntimeEnvironment]::GetRuntimeDirectory()) 'csc.exe'
    $sleeper = Join-Path $lxRoot 'sleeper.exe'
    Write-LxFile "$lxRoot\sleeper.cs" 'class P { static void Main() { System.Threading.Thread.Sleep(180000); } }'
    & $csc /nologo /target:winexe "/out:$sleeper" "$lxRoot\sleeper.cs" | Out-Null
    $src = Join-Path $lxRoot 'src\Squadala-v0.15.0'
    New-LxKit $src 'v0.15.0'
    Write-LxFile "$src\Squadala.exe" 'new launcher'
    Write-LxManifest $src
    Copy-Item -LiteralPath $updater -Destination "$src\scripts\update.ps1" -Force
    $z = Join-Path $lxRoot 'Squadala-v0.15.0-windows.zip'
    & "$env:SystemRoot\System32\tar.exe" -a -c -f $z -C (Split-Path -Parent $src) 'Squadala-v0.15.0'
    if ($LASTEXITCODE -ne 0) { throw 'tar failed' }
    [System.IO.File]::WriteAllText("$z.sha256", "$((Get-FileHash -LiteralPath $z -Algorithm SHA256).Hash.ToLowerInvariant())  Squadala-v0.15.0-windows.zip`n")
    $rel = @{ tag_name = 'v0.15.0'; draft = $false; html_url = 'local'; assets = @(
        @{ name = 'Squadala-v0.15.0-windows.zip'; browser_download_url = $z; size = (Get-Item $z).Length },
        @{ name = 'Squadala-v0.15.0-windows.zip.sha256'; browser_download_url = "$z.sha256"; size = 80 }) }
    $lxList = Join-Path $lxRoot 'list.json'; [System.IO.File]::WriteAllText($lxList, (ConvertTo-Json -Depth 5 @($rel)))
    $k = Join-Path $lxRoot 'kit'
    New-LxKit $k 'v0.14.3'
    Copy-Item -LiteralPath $sleeper -Destination "$k\Squadala.exe"
    Write-LxManifest $k
    Copy-Item -LiteralPath $updater -Destination "$k\scripts\update.ps1" -Force
    $lxRun = Start-Process -FilePath "$k\Squadala.exe" -PassThru
    Start-Sleep -Milliseconds 500
    $locked = $false
    try { [System.IO.File]::OpenWrite("$k\Squadala.exe").Dispose() } catch { $locked = $true }
    Check ($locked -and -not $lxRun.HasExited) 'launcher N2: the running Squadala.exe cannot be written (the case under test)'
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $k -Yes -Api $lxList 2>&1
    Check ($LASTEXITCODE -eq 0 -and (Get-KitVersion $k) -eq 'v0.15.0') "launcher N2: the update over a running Squadala.exe goes through [$(($out | Select-Object -Last 3) -join ' / ')]"
    Check ((Read-LxFile "$k\Squadala.exe") -eq 'new launcher') 'launcher N2: Squadala.exe is the new one'
    function Get-LxAside([string]$Dir) { @(Get-ChildItem -LiteralPath $Dir -File -Force | Where-Object { $_.Name -match '(?i)^Squadala\.exe(\.old-\d+|~RF[0-9a-f]+\.TMP)$' } | ForEach-Object Name) }
    $aside = Get-LxAside $k
    Check ($aside.Count -eq 1 -and -not $lxRun.HasExited) "launcher N2: the running one was renamed aside and still runs [$aside]"
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $k -Tidy 2>&1
    Check ((Get-LxAside $k).Count -eq 1) 'launcher N2: -Tidy leaves an aside exe that still runs'
    Stop-Process -Id $lxRun.Id -Force -ErrorAction SilentlyContinue; $lxRun.WaitForExit(10000) | Out-Null
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $k -Tidy 2>&1
    Check ($LASTEXITCODE -eq 0 -and (Get-LxAside $k).Count -eq 0 -and (Read-LxFile "$k\Squadala.exe") -eq 'new launcher') "launcher N2: the next start's -Tidy deletes the aside exe [$(($out | Select-Object -Last 2) -join ' / ')]"
    # An update (or Revert) to a kit WITHOUT Squadala.exe (0.14.3) while the launcher runs: Remove-Item of a running exe
    # fails (access denied), so the whole update rolled back; Remove-KitGoneFile renames it aside instead.
    $src5 = Join-Path $lxRoot 'src5\Squadala-v0.15.1'
    New-LxKit $src5 'v0.15.1'
    Write-LxManifest $src5
    Copy-Item -LiteralPath $updater -Destination "$src5\scripts\update.ps1" -Force
    $z5 = Join-Path $lxRoot 'Squadala-v0.15.1-windows.zip'
    & "$env:SystemRoot\System32\tar.exe" -a -c -f $z5 -C (Split-Path -Parent $src5) 'Squadala-v0.15.1'
    if ($LASTEXITCODE -ne 0) { throw 'tar failed' }
    [System.IO.File]::WriteAllText("$z5.sha256", "$((Get-FileHash -LiteralPath $z5 -Algorithm SHA256).Hash.ToLowerInvariant())  Squadala-v0.15.1-windows.zip`n")
    $rel5 = @{ tag_name = 'v0.15.1'; draft = $false; html_url = 'local'; assets = @(
        @{ name = 'Squadala-v0.15.1-windows.zip'; browser_download_url = $z5; size = (Get-Item $z5).Length },
        @{ name = 'Squadala-v0.15.1-windows.zip.sha256'; browser_download_url = "$z5.sha256"; size = 80 }) }
    $lxList5 = Join-Path $lxRoot 'list5.json'; [System.IO.File]::WriteAllText($lxList5, (ConvertTo-Json -Depth 5 @($rel5)))
    Copy-Item -LiteralPath $sleeper -Destination "$k\Squadala.exe" -Force
    $lxRun = Start-Process -FilePath "$k\Squadala.exe" -PassThru; Start-Sleep -Milliseconds 500
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $k -Yes -Api $lxList5 2>&1
    Check ($LASTEXITCODE -eq 0 -and (Get-KitVersion $k) -eq 'v0.15.1' -and -not (Test-Path -LiteralPath "$k\Squadala.exe") -and (Test-Path -LiteralPath "$k\Squadala.exe.old-1") -and -not $lxRun.HasExited) "launcher N2: an update to a kit without Squadala.exe while it runs goes through, the running one aside [$(($out | Select-Object -Last 3) -join ' / ')]"
    Stop-Process -Id $lxRun.Id -Force -ErrorAction SilentlyContinue; $lxRun.WaitForExit(10000) | Out-Null
    $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $updater -Kit $k -Tidy 2>&1
    Check ((Get-LxAside $k).Count -eq 0) 'launcher N2: and the next -Tidy deletes it'
    # Move-KitRunningExeAside (where File.Replace fails all the same): the running exe goes to .old-1, the new one in.
    $m = Join-Path $lxRoot 'aside'; New-Item -ItemType Directory -Force -Path $m | Out-Null
    Copy-Item -LiteralPath $sleeper -Destination "$m\Squadala.exe"; Write-LxFile "$m\Squadala.exe.new" 'new'
    $lxRun = Start-Process -FilePath "$m\Squadala.exe" -PassThru; Start-Sleep -Milliseconds 500
    Check ((Move-KitRunningExeAside "$m\Squadala.exe.new" "$m\Squadala.exe") -and (Read-LxFile "$m\Squadala.exe") -eq 'new' -and (Test-Path -LiteralPath "$m\Squadala.exe.old-1")) 'launcher N2: Move-KitRunningExeAside puts the running exe aside as .old-1'
    Remove-KitOldExe $m
    Check (Test-Path -LiteralPath "$m\Squadala.exe.old-1") 'launcher N2: Remove-KitOldExe keeps one that runs'
    Stop-Process -Id $lxRun.Id -Force -ErrorAction SilentlyContinue; $lxRun.WaitForExit(10000) | Out-Null
    Remove-KitOldExe $m
    Check (-not (Test-Path -LiteralPath "$m\Squadala.exe.old-1") -and (Read-LxFile "$m\Squadala.exe") -eq 'new') 'launcher N2: and deletes it once it no longer runs'
    # (a plain file in the way still goes through File.Replace: no aside copy for a file that is not running)
    $p = Join-Path $lxRoot 'plain'; Write-LxFile "$p\a.exe" 'old'; Write-LxFile "$p\b.exe" 'new'
    Copy-KitFileAside "$p\b.exe" "$p\a.exe"
    Check ((Read-LxFile "$p\a.exe") -eq 'new' -and -not (Test-Path -LiteralPath "$p\a.exe.old-1")) 'launcher N2: an exe that is not running is replaced in place'
} finally {
    if ($lxRun -and -not $lxRun.HasExited) { Stop-Process -Id $lxRun.Id -Force -ErrorAction SilentlyContinue; $lxRun.WaitForExit(10000) | Out-Null }
    Remove-Item -LiteralPath $lxRoot -Recurse -Force -ErrorAction SilentlyContinue
}

# design-launcher-exe-0144 P2: this kit's shortcuts and Steam entries start "Squadala.exe --play" only once the exe ran on
# this PC (Squadala files\launcher-ok.txt names it); Squadala.exe gone (Revert.bat to a kit without it, an antivirus)
# sends them back to "Start Squadala.bat". Temp folders only (OOT_COOP_SHORTCUT_DIRS / OOT_COOP_STEAM_DIR).
$p2Root = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-links-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
try {
    function Write-P2File([string]$Path, [string]$Text) {
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
        [System.IO.File]::WriteAllText($Path, $Text)
    }
    $p2Sh = New-Object -ComObject WScript.Shell
    function New-P2Link([string]$Path, [string]$Target, [string]$Arguments = '') {
        $l = $p2Sh.CreateShortcut($Path); $l.TargetPath = $Target; $l.Arguments = $Arguments; $l.Save()
    }
    function Get-P2Link([string]$Path) { $l = $p2Sh.CreateShortcut($Path); return "$($l.TargetPath)|$($l.Arguments)|$($l.IconLocation)" }
    $p2Latin = [System.Text.Encoding]::GetEncoding(28591)
    # One Steam entry as Steam writes it: appid, AppName, Exe, StartDir, icon, ShortcutPath, LaunchOptions, IsHidden,
    # tags; $NoOptions: an entry without LaunchOptions (an older Steam / another tool).
    function Get-P2SteamEntry([int]$N, [string]$Exe, [string]$Options, [bool]$NoOptions) {
        $s = { param([string]$Name, [string]$Value) [char]1 + $Name + [char]0 + $p2Latin.GetString([System.Text.Encoding]::UTF8.GetBytes($Value)) + [char]0 }
        $e = [char]0 + "$N" + [char]0 + [char]2 + 'appid' + [char]0 + [char]0x9C + [char]0x08 + [char]0xFF + [char]0x80
        $e += (& $s 'AppName' 'Squadala') + (& $s 'Exe' """$Exe""") + (& $s 'StartDir' """$(Split-Path -Parent $Exe)\""") + (& $s 'icon' '') + (& $s 'ShortcutPath' '')
        if (-not $NoOptions) { $e += & $s 'LaunchOptions' $Options }
        return $e + [char]2 + 'IsHidden' + [char]0 + [char]0 + [char]0 + [char]0 + [char]0 + [char]0 + 'tags' + [char]0 + [char]8 + [char]8
    }
    function Get-P2Steam([string]$File) { $p2Latin.GetString([System.IO.File]::ReadAllBytes($File)) }
    function Get-P2Options([string]$Text, [string]$Exe) {
        $i = $Text.IndexOf("Exe$([char]0)""$Exe""$([char]0)", [StringComparison]::OrdinalIgnoreCase)
        if ($i -lt 0) { return '<no entry>' }
        $o = $Text.IndexOf("LaunchOptions$([char]0)", $i)
        if ($o -lt 0) { return '<none>' }
        $o += 14
        return $Text.Substring($o, $Text.IndexOf([char]0, $o) - $o)
    }
    $k = Join-Path $p2Root 'My kit'
    $h = Join-Path $k 'Squadala files'
    Write-P2File "$k\Start Squadala.bat" 'start'
    Write-P2File "$k\Start Squadala Local Co-op.bat" 'local'
    Write-P2File "$k\Squadala.exe" 'launcher'
    Write-P2File "$h\VERSION.txt" "kit: Squadala-v0.15.0 (release v0.15.0)`r`n"
    Write-P2File "$h\scripts\start.ps1" 'start'
    Write-P2File "$h\MANIFEST.txt" "# Files`r`nStart Squadala.bat`r`nSquadala.exe`r`n"
    $other = Join-Path $p2Root 'Other kit'
    Write-P2File "$other\Start Squadala.bat" 'start'
    $desk = Join-Path $p2Root 'desktop'; $menu = Join-Path $p2Root 'startmenu\Squadala'
    New-Item -ItemType Directory -Force -Path $desk, $menu | Out-Null
    $bat = "$k\Start Squadala.bat"; $exe = "$k\Squadala.exe"; $lbat = "$k\Start Squadala Local Co-op.bat"
    New-P2Link "$desk\Play.lnk" $bat
    New-P2Link "$menu\Repair.lnk" $bat '-Repair'
    New-P2Link "$desk\Local.lnk" $lbat '3'
    New-P2Link "$desk\Gone.lnk" "$k\Play-OoT-Coop.bat"
    New-P2Link "$desk\Other.lnk" "$other\Start Squadala.bat"
    $steam = Join-Path $p2Root 'steam'
    $vdf = Join-Path $steam 'userdata\111\config\shortcuts.vdf'
    $vdfText = [char]0 + 'shortcuts' + [char]0 + (Get-P2SteamEntry 0 $bat '-Repair' $false) + (Get-P2SteamEntry 1 "$other\Start Squadala.bat" '' $false) + [char]8 + [char]8
    Write-P2File $vdf ''; [System.IO.File]::WriteAllBytes($vdf, $p2Latin.GetBytes($vdfText))
    $vdf2 = Join-Path $steam 'userdata\222\config\shortcuts.vdf'
    $vdf2Text = [char]0 + 'shortcuts' + [char]0 + (Get-P2SteamEntry 0 $bat '' $true) + [char]8 + [char]8
    Write-P2File $vdf2 ''; [System.IO.File]::WriteAllBytes($vdf2, $p2Latin.GetBytes($vdf2Text))
    $env:OOT_COOP_SHORTCUT_DIRS = "$desk;$(Split-Path -Parent $menu)"
    $env:OOT_COOP_STEAM_DIR = $steam
    try {
        # No launcher-ok.txt: the exe never ran here (SmartScreen, Smart App Control, an antivirus): all stay on the .bat.
        # (a shortcut to a gone launcher goes to the start file as before: Start Squadala.bat while the exe never ran)
        $out = @(Update-KitStartLinks $k)
        Check (-not (Test-KitLauncherOk $k) -and ($out -join ' ') -eq 'The shortcut "Gone" now starts "Start Squadala.bat".' -and (Get-P2Link "$desk\Gone.lnk") -like "$bat||*" -and
            (Get-P2Link "$desk\Play.lnk") -like "$bat||*" -and (Get-P2Steam $vdf) -ceq $vdfText) "launcher P2: no launcher-ok.txt -> shortcuts and Steam stay on Start Squadala.bat [$out]"
        Write-P2File "$h\launcher-ok.txt" "ran`r`npc: SOME-OTHER-PC`r`n"
        $out = @(Update-KitStartLinks $k)
        Check (-not (Test-KitLauncherOk $k) -and $out.Count -eq 0 -and (Get-P2Link "$desk\Play.lnk") -like "$bat||*") 'launcher P2: launcher-ok.txt of another PC (a copied kit folder) -> nothing moves'
        New-P2Link "$desk\Gone.lnk" "$k\Play-OoT-Coop.bat"
        Write-P2File "$h\launcher-ok.txt" "ran`r`npc: $(Get-KitPcId)`r`n"
        Check ((Get-KitPcId) -match '^[0-9a-f]{16}$' -and (Get-KitPcId) -ne [Environment]::MachineName) 'launcher P2: Get-KitPcId is a 16-hex hash, not the PC name'
        Check (Test-KitLauncherOk $k) 'launcher P2: launcher-ok.txt naming this PC + the exe -> Test-KitLauncherOk'
        $out = @(Update-KitStartLinks $k)
        $text = $out -join ' '
        Check ((Get-P2Link "$desk\Play.lnk") -eq "$exe|--play|$exe,0") "launcher P2: the desktop shortcut starts Squadala.exe --play with its icon [$(Get-P2Link "$desk\Play.lnk")]"
        Check ((Get-P2Link "$menu\Repair.lnk") -like "$exe|--play -Repair|*") "launcher P2: a Start menu shortcut keeps its arguments after --play [$(Get-P2Link "$menu\Repair.lnk")]"
        Check ((Get-P2Link "$desk\Gone.lnk") -like "$exe|--play|*") 'launcher P2: a shortcut to a gone launcher (Play-OoT-Coop.bat) goes straight to Squadala.exe'
        Check ((Get-P2Link "$desk\Local.lnk") -like "$lbat|3|*" -and (Get-P2Link "$desk\Other.lnk") -like "$other\Start Squadala.bat||*") 'launcher P2: the Local Co-op shortcut and another kit''s stay as they are'
        $st = Get-P2Steam $vdf
        Check ($st.Contains("Exe$([char]0)""$exe""") -and (Get-P2Options $st $exe) -eq '--play -Repair' -and $st.Contains("""$other\Start Squadala.bat""") -and
            (Get-P2Options $st "$other\Start Squadala.bat") -eq '' -and $st.Contains("StartDir$([char]0)""$k\""") -and $st.Length -eq $vdfText.Length + ($exe.Length - $bat.Length) + 7 -and
            $st.Contains([string][char]0x9C + [char]0x08 + [char]0xFF + [char]0x80) -and (Test-Path -LiteralPath "$vdf.before-squadala")) "launcher P2: the Steam entry starts ""Squadala.exe"" --play -Repair, another kit's and the binary bytes as they were"
        $st2 = Get-P2Steam $vdf2
        Check ($st2.Contains("Exe$([char]0)""$exe""$([char]0)$([char]1)LaunchOptions$([char]0)--play$([char]0)") -and $st2.EndsWith([string][char]8 + [char]8 + [char]8 + [char]8)) 'launcher P2: a Steam entry without LaunchOptions gets "--play" right after its Exe'
        Check ($text -match 'shortcut "Play" now starts "Squadala\.exe"' -and $text -match 'Steam entry for this kit now starts "Squadala\.exe"') "launcher P2: says what moved [$text]"
        $before = Get-P2Steam $vdf
        $out = @(Update-KitStartLinks $k)
        Check ($out.Count -eq 0 -and (Get-P2Steam $vdf) -ceq $before -and (Get-P2Link "$menu\Repair.lnk") -like "$exe|--play -Repair|*") "launcher P2: the next start moves nothing again [$out]"
        # The launcher's own "Desktop shortcut" (Squadala.exe --play) and one the player made with --local 2.
        New-P2Link "$desk\Mine local.lnk" $exe '--local 2'
        # Revert.bat to a kit without Squadala.exe (its MANIFEST drops it, the updater removes it); launcher-ok.txt stays.
        Remove-Item -LiteralPath $exe -Force
        $out = @(Update-KitStartLinks $k)
        $text = $out -join ' '
        Check ((Get-P2Link "$desk\Play.lnk") -like "$bat||*" -and (Get-P2Link "$desk\Play.lnk") -notmatch 'Squadala\.exe') "launcher P2: Squadala.exe gone -> the desktop shortcut starts Start Squadala.bat again, no exe icon [$(Get-P2Link "$desk\Play.lnk")]"
        Check ((Get-P2Link "$menu\Repair.lnk") -like "$bat|-Repair|*" -and (Get-P2Link "$desk\Gone.lnk") -like "$bat||*") 'launcher P2: back to the .bat with their own arguments, --play dropped'
        Check ((Get-P2Link "$desk\Mine local.lnk") -like "$lbat|2|*") "launcher P2: a Squadala.exe --local 2 shortcut goes to Start Squadala Local Co-op.bat 2 [$(Get-P2Link "$desk\Mine local.lnk")]"
        $st = Get-P2Steam $vdf
        Check ($st.Contains("Exe$([char]0)""$bat""") -and -not $st.Contains('Squadala.exe') -and (Get-P2Options $st $bat) -eq '-Repair') "launcher P2: Steam back on Start Squadala.bat with -Repair [$(Get-P2Options $st $bat)]"
        $st2 = Get-P2Steam $vdf2
        Check ($st2.Contains("Exe$([char]0)""$bat""") -and (Get-P2Options $st2 $bat) -eq '') 'launcher P2: the Steam entry that had no LaunchOptions starts the .bat with none'
        Check ($text -match 'now starts "Start Squadala\.bat"') "launcher P2: says they went back [$text]"
        # Forward again (Update.bat): the exe is back and launcher-ok.txt was kept -> they follow it again.
        Write-P2File $exe 'launcher'
        $null = @(Update-KitStartLinks $k)
        Check ((Get-P2Link "$desk\Play.lnk") -eq "$exe|--play|$exe,0" -and (Get-P2Options (Get-P2Steam $vdf) $exe) -eq '--play -Repair') 'launcher P2: forward again -> Squadala.exe again'
        Check (Test-KitPlayerPath 'Squadala files\launcher-ok.txt') 'launcher P2: launcher-ok.txt is the player''s (never installed or removed by an update)'
        # An antivirus took the exe, launcher-ok.txt still there: back to the .bat (it works).
        Remove-Item -LiteralPath $exe -Force
        $null = @(Update-KitStartLinks $k)
        Check (-not (Test-KitLauncherOk $k) -and (Get-P2Link "$desk\Play.lnk") -like "$bat||*") 'launcher P2: exe taken by an antivirus -> back to the .bat'
    } finally {
        Remove-Item env:OOT_COOP_SHORTCUT_DIRS, env:OOT_COOP_STEAM_DIR -ErrorAction SilentlyContinue
    }
} finally {
    Remove-Item -LiteralPath $p2Root -Recurse -Force -ErrorAction SilentlyContinue
}

if ($failed) { Write-Host "$failed failed"; exit 1 }
Write-Host 'all passed'
