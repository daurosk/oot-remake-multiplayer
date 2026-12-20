# Tests for the kit's Squadala builder install (tools/release/kit/scripts/longshot-delta.ps1, design-longshot4-install I2).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\longshot_delta_test.ps1 [-Zstd <zstd.exe>]
#       [-Stock <longshot-builder-v4.0.0-windows-x64.exe> -Manifest <squadala-builders.json> -Files <folder>]
# -Zstd: the zstd that applies deltas (the kit's; default: SQUADALA_TEST_ZSTD, else zstd on the PATH; none: the delta
# cases are skipped and said). -Stock/-Manifest/-Files: CI's real files (the squadala-builder workflow): the stock
# release program, made windowed as Longshot's fetch installs it, turned into ours by the manifest's delta, whose
# result must be the manifest's full file. -Prior: the folder squadala_builder.py prior filled (prior.txt + the earlier
# Squadala programs, row bs-14): each one the manifest has a delta from, put in a version folder windowed as the kit left
# it, must become ours by that delta. Exits 1 when a check fails.
param([string]$Zstd = '', [string]$Stock = '', [string]$Manifest = '', [string]$Files = '', [string]$Prior = '')
$ErrorActionPreference = 'Stop'
. (Join-Path (Split-Path -Parent $PSScriptRoot) 'kit\scripts\longshot-delta.ps1')

$failed = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}
function Get-FileSha([string]$Path) { (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }
function New-Pe([int]$Size, [int]$Seed, [int]$Subsystem = 3) {
    $b = New-Object byte[] $Size
    (New-Object System.Random $Seed).NextBytes($b)
    $b[0] = 0x4D; $b[1] = 0x5A
    [BitConverter]::GetBytes([int]0x80).CopyTo($b, 0x3C)
    $b[0x80] = 0x50; $b[0x81] = 0x45; $b[0x82] = 0; $b[0x83] = 0
    [BitConverter]::GetBytes([uint16]0x20B).CopyTo($b, 0x80 + 24)
    [BitConverter]::GetBytes([uint16]$Subsystem).CopyTo($b, 0x80 + 24 + 68)
    return , $b
}
# A downloader over a local folder, as Get-KitDownload answers: '' when $To is there with $Sha256.
$server = $null
$fetch = {
    param($Url, $To, $Sha256)
    $name = $Url.Substring($Url.LastIndexOf('/') + 1)
    $src = Join-Path $script:server $name
    if (-not (Test-Path -LiteralPath $src)) { return "404 $name" }
    Copy-Item -LiteralPath $src -Destination $To -Force
    if ((Get-FileSha $To) -ne $Sha256) { Remove-Item -LiteralPath $To -Force; return "SHA-256 differs for $name" }
    return ''
}
$quiet = { param($Line) $script:said += $Line }

# --- The PE subsystem swap and the released bytes
$c = New-Pe 4096 1 3
$sha = Get-SquadalaBytesSha256 $c
$w = [byte[]]$c.Clone()
Check ((Set-SquadalaPeSubsystem $w 2) -eq 3) 'a console program made windowed says it was a console one'
Check ((Get-SquadalaBytesSha256 $w) -ne $sha) 'the windowed program differs from the released one'
$threw = $false; try { Set-SquadalaPeSubsystem (New-Pe 4096 1 9) 2 | Out-Null } catch { $threw = $true }
Check $threw 'a subsystem that is neither 2 nor 3 is refused'
$threw = $false; try { Set-SquadalaPeSubsystem ([byte[]](1..200)) 2 | Out-Null } catch { $threw = $true }
Check $threw 'a file that is not a PE image is refused'

$tmp = Join-Path ([System.IO.Path]::GetTempPath()) ('squadala-delta-test-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
try {
    $wf = Join-Path $tmp 'windowed.exe'
    [System.IO.File]::WriteAllBytes($wf, $w)
    $back = Get-SquadalaReleasedBytes $wf $sha
    Check ($back -and (Get-SquadalaBytesSha256 $back) -eq $sha) 'a windowed program gives the released bytes back (install.rs as_released)'
    Check ($null -eq (Get-SquadalaReleasedBytes $wf ('0' * 64))) 'another SHA-256: no released bytes'

    if (-not $Zstd) { $Zstd = $env:SQUADALA_TEST_ZSTD }
    if (-not $Zstd) { $z = Get-Command zstd -ErrorAction SilentlyContinue; if ($z) { $Zstd = $z.Source } }
    if (-not $Zstd -or -not (Test-Path -LiteralPath $Zstd)) {
        Write-Host 'skip the delta cases: no zstd (give -Zstd or SQUADALA_TEST_ZSTD)'
    } else {
        # --- A fake release: stock (console, released) and ours (it with a few bytes changed), a delta, a manifest.
        $script:server = Join-Path $tmp 'server'
        New-Item -ItemType Directory -Force -Path $script:server | Out-Null
        $stockBytes = New-Pe (3MB) 7 3
        $stockSha = Get-SquadalaBytesSha256 $stockBytes
        $ours = [byte[]]$stockBytes.Clone()
        for ($i = 100000; $i -lt 100064; $i++) { $ours[$i] = 0x53 }
        $oursSha = Get-SquadalaBytesSha256 $ours
        $stockFile = Join-Path $tmp 'stock-released.exe'
        [System.IO.File]::WriteAllBytes($stockFile, $stockBytes)
        $fullName = 'squadala-builder-0.14.0-windows-x64.exe'
        $deltaName = 'squadala-builder-0.14.0-windows-x64-from-v4.0.0.zst'
        [System.IO.File]::WriteAllBytes((Join-Path $script:server $fullName), $ours)
        & $Zstd -19 --long=31 -q -f "--patch-from=$stockFile" (Join-Path $script:server $fullName) -o (Join-Path $script:server $deltaName)
        Check ($LASTEXITCODE -eq 0) 'the fake delta is made'
        $dfile = Join-Path $script:server $deltaName
        $m = [pscustomobject]@{
            v = 1; version = '0.14.0'; url = 'https://example.invalid/'; decode = @('-d', '--long=31')
            platforms = [pscustomobject]@{ 'windows-x64' = [pscustomobject]@{
                program = 'Longshot.exe'
                full = [pscustomobject]@{ name = $fullName; size = $ours.Length; sha256 = $oursSha }
                deltas = [pscustomobject]@{ $stockSha = [pscustomobject]@{ base = 'v4.0.0'; name = $deltaName; size = (Get-Item $dfile).Length; sha256 = (Get-FileSha $dfile) } }
            } }
        }
        # Their Longshot: the stock program as Longshot's fetch installs it (windowed).
        $theirs = Join-Path $tmp 'Longshot\data\versions\v4.0.0\Longshot.exe'
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $theirs) | Out-Null
        $tw = [byte[]]$stockBytes.Clone(); [void](Set-SquadalaPeSubsystem $tw 2)
        [System.IO.File]::WriteAllBytes($theirs, $tw)
        $theirsBefore = Get-FileSha $theirs

        # 1. By delta.
        $out = Join-Path $tmp 'home\longshot-4.0.0'
        $script:said = @()
        $r = Install-SquadalaBuilder -Manifest $m -OutDir $out -Zstd $Zstd -Base $theirs -BaseSha256 $stockSha -Platform 'windows-x64' -Download $fetch -Say $quiet
        $prog = Join-Path $out 'Longshot.exe'
        Check ($r.Via -eq 'delta' -and $r.BaseTag -eq 'v4.0.0') 'a player with stock v4.0.0 gets ours by the delta'
        Check ($r.Downloaded -lt 100KB) "the download is the delta's size ($($r.Downloaded) bytes), not the full file's"
        $pb = [System.IO.File]::ReadAllBytes($prog)
        Check ((Get-SquadalaBytesSha256 $pb) -ne $oursSha -and $null -ne (Get-SquadalaReleasedBytes $prog $oursSha)) 'ours is installed windowed, and is the released file once turned back'
        Check ($r.Sha256 -eq $oursSha -and $r.Windowed) 'the result names the released SHA-256 and windowed (install.json keeps them)'
        Check ((Get-FileSha $theirs) -eq $theirsBefore) "the player's Longshot program is byte for byte as it was"
        Check (-not (Test-Path -LiteralPath (Join-Path $out '.squadala-fetch')) -and -not (Test-Path -LiteralPath "$prog.new")) 'no staging file is left'
        Check (($script:said -join ' ') -match 'made from your Longshot v4.0.0') 'the player is told the download is a small one from their Longshot'

        # 2. Present: nothing downloaded.
        $r = Install-SquadalaBuilder -Manifest $m -OutDir $out -Zstd $Zstd -Base $theirs -BaseSha256 $stockSha -Platform 'windows-x64' -Download { throw 'no download expected' } -Say $quiet
        Check ($r.Via -eq 'present' -and $r.Downloaded -eq 0) 'a program already in place is kept, nothing downloaded'

        # 3. Their program changed since it was installed: the full file.
        $out3 = Join-Path $tmp 'home3'
        $changed = Join-Path $tmp 'changed.exe'
        $cb = [byte[]]$tw.Clone(); $cb[5000] = $cb[5000] -bxor 1
        [System.IO.File]::WriteAllBytes($changed, $cb)
        $script:said = @()
        $r = Install-SquadalaBuilder -Manifest $m -OutDir $out3 -Zstd $Zstd -Base $changed -BaseSha256 $stockSha -Platform 'windows-x64' -Download $fetch -Say $quiet
        Check ($r.Via -eq 'full' -and $null -ne (Get-SquadalaReleasedBytes (Join-Path $out3 'Longshot.exe') $oursSha)) 'a changed Longshot program: the full file, still ours'
        Check (($script:said -join ' ') -match 'whole file instead') 'the player is told why the whole file is downloaded'

        # 4. A delta that does not give the released file (a wrong manifest SHA-256): the full file.
        $bad = $m | ConvertTo-Json -Depth 8 | ConvertFrom-Json
        $badDelta = Join-Path $script:server 'other.zst'
        [System.IO.File]::WriteAllBytes((Join-Path $tmp 'other.bin'), (New-Pe (1MB) 9 3))
        & $Zstd -q -f "--patch-from=$stockFile" --long=31 (Join-Path $tmp 'other.bin') -o $badDelta
        $bad.platforms.'windows-x64'.deltas.$stockSha.name = 'other.zst'
        $bad.platforms.'windows-x64'.deltas.$stockSha.sha256 = Get-FileSha $badDelta
        $out4 = Join-Path $tmp 'home4'
        $r = Install-SquadalaBuilder -Manifest $bad -OutDir $out4 -Zstd $Zstd -Base $theirs -BaseSha256 $stockSha -Platform 'windows-x64' -Download $fetch -Say $quiet
        Check ($r.Via -eq 'full' -and $null -ne (Get-SquadalaReleasedBytes (Join-Path $out4 'Longshot.exe') $oursSha)) 'a delta whose result is not the released file falls back to the full file'

        # 5. An unknown Longshot version (no delta from it): the full file, said in those words.
        $out5 = Join-Path $tmp 'home5'
        $script:said = @()
        $r = Install-SquadalaBuilder -Manifest $m -OutDir $out5 -Zstd $Zstd -Base $theirs -BaseSha256 ('c' * 64) -Platform 'windows-x64' -Download $fetch -Say $quiet
        Check ($r.Via -eq 'full') 'an unknown Longshot version: the full file'
        Check (($script:said -join ' ') -match 'downloads its own copy' -and ($script:said -join ' ') -match 'stays as it is') 'the player is told their Longshot stays as it is'

        # 6. No Longshot at all, and the download fails: an error, and the program that was there is untouched.
        $out6 = Join-Path $tmp 'home6'
        New-Item -ItemType Directory -Force -Path $out6 | Out-Null
        [System.IO.File]::WriteAllBytes((Join-Path $out6 'Longshot.exe'), [byte[]](1, 2, 3))
        $threw = $false
        try { Install-SquadalaBuilder -Manifest $m -OutDir $out6 -Zstd $Zstd -Platform 'windows-x64' -Download { param($u, $t, $s) 'offline' } -Say $quiet | Out-Null } catch { $threw = $_.Exception.Message -match 'could not be downloaded' }
        Check $threw 'a download that fails everywhere stops with a plain error'
        Check (([System.IO.File]::ReadAllBytes((Join-Path $out6 'Longshot.exe')) -join ',') -eq '1,2,3') 'the program that was there is not replaced by a failed install'

        # --- Row bs-14: a delta from the program Squadala installed before (its version folder), tried first.
        $prevBytes = [byte[]]$stockBytes.Clone()
        for ($i = 200000; $i -lt 200064; $i++) { $prevBytes[$i] = 0x50 }
        $prevSha = Get-SquadalaBytesSha256 $prevBytes
        $prevFile = Join-Path $tmp 'prev-released.exe'
        [System.IO.File]::WriteAllBytes($prevFile, $prevBytes)
        $ownName = 'squadala-builder-0.14.0-windows-x64-from-squadala-0.13.9.zst'
        & $Zstd -19 --long=31 -q -f "--patch-from=$prevFile" (Join-Path $script:server $fullName) -o (Join-Path $script:server $ownName)
        Check ($LASTEXITCODE -eq 0) 'the fake delta from an earlier Squadala program is made'
        $ownFile = Join-Path $script:server $ownName
        $m2 = $m | ConvertTo-Json -Depth 8 | ConvertFrom-Json
        $m2.platforms.'windows-x64'.deltas | Add-Member -NotePropertyName $prevSha -NotePropertyValue ([pscustomobject]@{ base = 'squadala-0.13.9'; name = $ownName; size = (Get-Item $ownFile).Length; sha256 = (Get-FileSha $ownFile) })
        $pw = [byte[]]$prevBytes.Clone(); [void](Set-SquadalaPeSubsystem $pw 2)

        # 7. The earlier Squadala program (windowed, as the kit left it) in the version folder: its delta, not the stock one.
        $out7 = Join-Path $tmp 'home7\longshot-4.0.0'
        New-Item -ItemType Directory -Force -Path $out7 | Out-Null
        [System.IO.File]::WriteAllBytes((Join-Path $out7 'Longshot.exe'), $pw)
        $script:said = @()
        $r = Install-SquadalaBuilder -Manifest $m2 -OutDir $out7 -Zstd $Zstd -Base $theirs -BaseSha256 $stockSha -Platform 'windows-x64' -Download $fetch -Say $quiet
        Check ($r.Via -eq 'delta' -and $r.BaseTag -eq 'squadala-0.13.9') 'an update from an earlier Squadala program is made from it (bs-14)'
        Check ($r.Downloaded -eq (Get-Item $ownFile).Length) "the download is that delta's size ($($r.Downloaded) bytes)"
        Check ($null -ne (Get-SquadalaReleasedBytes (Join-Path $out7 'Longshot.exe') $oursSha)) 'the result is ours, windowed'
        Check ($null -ne (Get-SquadalaReleasedBytes (Join-Path $out7 'Longshot.exe.previous') $prevSha)) 'the earlier program is kept as .previous'
        Check (($script:said -join ' ') -match 'made from your Squadala 0\.13\.9') 'the player is told it is made from their Squadala'
        Check ((Get-FileSha $theirs) -eq $theirsBefore) "the player's Longshot program is byte for byte as it was"

        # 8. Only <program>.previous is an earlier Squadala program (the program itself is damaged): its delta.
        $out8 = Join-Path $tmp 'home8'
        New-Item -ItemType Directory -Force -Path $out8 | Out-Null
        [System.IO.File]::WriteAllBytes((Join-Path $out8 'Longshot.exe'), [byte[]](1, 2, 3))
        [System.IO.File]::WriteAllBytes((Join-Path $out8 'Longshot.exe.previous'), $pw)
        $r = Install-SquadalaBuilder -Manifest $m2 -OutDir $out8 -Zstd $Zstd -Platform 'windows-x64' -Download $fetch -Say $quiet
        Check ($r.Via -eq 'delta' -and $r.BaseTag -eq 'squadala-0.13.9') 'the program a game was last built with (.previous) is a base too'

        # 9. The earlier program's delta fails (wrong file listed): the stock delta, as today.
        $m3 = $m2 | ConvertTo-Json -Depth 8 | ConvertFrom-Json
        $m3.platforms.'windows-x64'.deltas.$prevSha.name = 'other.zst'
        $m3.platforms.'windows-x64'.deltas.$prevSha.sha256 = Get-FileSha $badDelta
        $out9 = Join-Path $tmp 'home9'
        New-Item -ItemType Directory -Force -Path $out9 | Out-Null
        [System.IO.File]::WriteAllBytes((Join-Path $out9 'Longshot.exe'), $pw)
        $script:said = @()
        $r = Install-SquadalaBuilder -Manifest $m3 -OutDir $out9 -Zstd $Zstd -Base $theirs -BaseSha256 $stockSha -Platform 'windows-x64' -Download $fetch -Say $quiet
        Check ($r.Via -eq 'delta' -and $r.BaseTag -eq 'v4.0.0' -and $null -ne (Get-SquadalaReleasedBytes (Join-Path $out9 'Longshot.exe') $oursSha)) 'a failed delta from the earlier program goes on to the stock delta'
        Check (($script:said -join ' ') -match 'did not work') 'the player is told the first small download did not work'

        # 10. The same without a Longshot: the whole file.
        $out10 = Join-Path $tmp 'home10'
        New-Item -ItemType Directory -Force -Path $out10 | Out-Null
        [System.IO.File]::WriteAllBytes((Join-Path $out10 'Longshot.exe'), $pw)
        $r = Install-SquadalaBuilder -Manifest $m3 -OutDir $out10 -Zstd $Zstd -Platform 'windows-x64' -Download $fetch -Say $quiet
        Check ($r.Via -eq 'full' -and $null -ne (Get-SquadalaReleasedBytes (Join-Path $out10 'Longshot.exe') $oursSha)) 'a failed delta from the earlier program and no Longshot: the whole file'

        # --- CI: the real stock program and our release files.
        if ($Stock -and $Manifest -and $Files) {
            $rm = Read-SquadalaBuilders $Manifest
            $rp = $rm.platforms.'windows-x64'
            $real = Join-Path $tmp 'real\Longshot.exe'
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $real) | Out-Null
            $sb = [System.IO.File]::ReadAllBytes($Stock); $realSha = Get-SquadalaBytesSha256 $sb
            Check ($null -ne (Find-SquadalaDelta $rm 'windows-x64' $realSha)) "the manifest has a delta from the stock release ($realSha)"
            [void](Set-SquadalaPeSubsystem $sb 2); [System.IO.File]::WriteAllBytes($real, $sb); $sb = $null
            $script:server = $Files
            $outR = Join-Path $tmp 'real-home\longshot-4.0.0'
            $r = Install-SquadalaBuilder -Manifest $rm -OutDir $outR -Zstd $Zstd -Base $real -BaseSha256 $realSha -Platform 'windows-x64' -Download $fetch -Say { param($l) Write-Host "  said: $l" }
            Check ($r.Via -eq 'delta') "the real stock program (PIN-v4's first base) becomes ours by the delta ($([Math]::Round($r.Downloaded / 1MB, 1)) MB of $([Math]::Round($rp.full.size / 1MB, 1)) MB)"
            Check ($null -ne (Get-SquadalaReleasedBytes (Join-Path $outR 'Longshot.exe') $rp.full.sha256)) 'the result is the released Squadala builder (made windowed)'
            # (bs-14) each earlier Squadala program the list has a delta from, windowed in a version folder
            $pl = if ($Prior) { Join-Path $Prior 'prior.txt' } else { '' }
            if ($pl -and (Test-Path -LiteralPath $pl)) {
                foreach ($line in @(Get-Content -LiteralPath $pl | Where-Object { $_ -match '^windows-x64 ' })) {
                    $f = -split $line
                    if (-not (Find-SquadalaDelta $rm 'windows-x64' $f[2])) { Write-Host "skip $($f[1]): the list has no delta from it"; continue }
                    $outP = Join-Path $tmp "prior-$($f[1])\longshot-4.1.0"
                    New-Item -ItemType Directory -Force -Path $outP | Out-Null
                    $pb = [System.IO.File]::ReadAllBytes((Join-Path $Prior $f[3])); [void](Set-SquadalaPeSubsystem $pb 2)
                    [System.IO.File]::WriteAllBytes((Join-Path $outP 'Longshot.exe'), $pb); $pb = $null
                    $r = Install-SquadalaBuilder -Manifest $rm -OutDir $outP -Zstd $Zstd -Platform 'windows-x64' -Download $fetch -Say { param($l) Write-Host "  said: $l" }
                    Check ($r.Via -eq 'delta' -and $r.BaseTag -eq $f[1]) "Squadala $($f[1]) in its version folder becomes ours by its delta ($([Math]::Round($r.Downloaded / 1MB, 1)) MB of $([Math]::Round($rp.full.size / 1MB, 1)) MB)"
                    Check ($null -ne (Get-SquadalaReleasedBytes (Join-Path $outP 'Longshot.exe') $rp.full.sha256)) "from $($f[1]): the released Squadala builder"
                }
            }
        }
    }
} finally {
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
if ($failed) { Write-Host "$failed check(s) failed"; exit 1 }
Write-Host 'all checks passed'
