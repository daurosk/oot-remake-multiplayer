# Tests for the module taken from the green CI Build (tools/release/ci_module.ps1), with a fake gh.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\ci_module_test.ps1
# Exits 1 when a check fails.
$ErrorActionPreference = 'Stop'
. (Join-Path (Split-Path -Parent $PSScriptRoot) 'ci_module.ps1')

$failed = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}

$sha = 'af49748f8db945992c31d80f6fa77c478d412b64'
$utf8 = [System.Text.UTF8Encoding]::new($false)
$tmp = Join-Path ([System.IO.Path]::GetTempPath()) ('oot-coop-ci-module-test-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Force -Path $tmp | Out-Null

# What msvc-hook.yml's artifact step lays out, into $Dir.
function Write-Artifact([string]$Dir, [string]$Commit, [string]$DllText = 'MZ module', [switch]$WrongHash) {
    New-Item -ItemType Directory -Force -Path (Join-Path $Dir 'hookshot'), (Join-Path $Dir 'server') | Out-Null
    [System.IO.File]::WriteAllText((Join-Path $Dir 'hookshot\hookshot_coop.dll'), $DllText, $utf8)
    [System.IO.File]::WriteAllText((Join-Path $Dir 'server\coop_server.exe'), 'MZ server', $utf8)
    $dh = (Get-FileHash -LiteralPath (Join-Path $Dir 'hookshot\hookshot_coop.dll') -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($WrongHash) { $dh = '0' * 64 }
    $sh = (Get-FileHash -LiteralPath (Join-Path $Dir 'server\coop_server.exe') -Algorithm SHA256).Hash.ToLowerInvariant()
    [System.IO.File]::WriteAllText((Join-Path $Dir 'ci-module.txt'),
        "commit=$Commit`nrun_id=77`nhookshot_coop.dll_sha256=$dh`ncoop_server.exe_sha256=$sh`n", $utf8)
}

# A fake gh: run list answers $List; run download lays out an artifact (or fails); every call is recorded.
function New-FakeGh([string]$List, [int]$DlCode = 0, [string]$DlCommit = $sha, [switch]$WrongHash) {
    $rec = New-Object System.Collections.ArrayList; $script:calls = $rec
    $l = $List; $c = $DlCode; $dc = $DlCommit; $wh = [bool]$WrongHash
    return {
        param([string[]]$GhArgs)
        [void]$rec.Add(($GhArgs -join ' '))
        if ($GhArgs[1] -eq 'list') { return @{ Code = 0; Text = $l } }
        if ($c -ne 0) { return @{ Code = $c; Text = "no valid artifacts found to download`n" } }
        $d = $GhArgs[[array]::IndexOf($GhArgs, '-D') + 1]
        Write-Artifact $d $dc -WrongHash:$wh
        return @{ Code = 0; Text = '' }
    }.GetNewClosure()
}

$green = "[{`"conclusion`":`"success`",`"databaseId`":46782990471,`"headSha`":`"$sha`"}]"
try {
    # --- a green Build with the artifact
    $out = Join-Path $tmp 'm1'
    $m = Get-CiModule -Commit $sha -Out $out -Invoke (New-FakeGh $green)
    Check ($m.Ok -and -not $m.Cached) 'a green Build with its artifact gives the module'
    Check ($m.RunId -eq '46782990471') 'the run id is the green Build''s'
    Check ((Test-Path -LiteralPath $m.Dll) -and (Test-Path -LiteralPath $m.Server)) 'dll and server are in the build-folder layout'
    Check ($calls.Count -eq 2) 'one run list and one download, nothing else'
    Check ($calls[0] -match '--commit ' + $sha -and $calls[0] -match '--status success') 'only green runs of this commit are asked for'
    Check ($calls[1] -match "-n hookshot-module-win-$sha") 'the artifact of this commit is downloaded'
    Check (-not (Test-Path -LiteralPath "$out.part")) 'no .part folder is left'

    # --- the same folder again: no gh call
    $m2 = Get-CiModule -Commit $sha -Out $out -Invoke (New-FakeGh '[]')
    Check ($m2.Ok -and $m2.Cached -and $calls.Count -eq 0) 'a verified folder of the same commit is used again with no gh call'

    # --- a folder of another commit is not used again
    $other = '1111111111111111111111111111111111111111'
    $m3 = Get-CiModule -Commit $other -Out $out -Invoke (New-FakeGh '[]')
    Check ((-not $m3.Ok) -and $m3.Why -match 'no green' -and $calls.Count -eq 1) 'another commit''s folder is not taken; no green run -> a reason, no download'

    # --- no green Build (running, red or none): reason, never a wait
    $m4 = Get-CiModule -Commit $sha -Out (Join-Path $tmp 'm4') -Invoke (New-FakeGh '[]')
    Check ((-not $m4.Ok) -and $m4.Why -match 'no green' -and $calls.Count -eq 1) 'no green run: a reason after one call'
    $red = "[{`"conclusion`":`"failure`",`"databaseId`":5,`"headSha`":`"$sha`"}]"
    $m5 = Get-CiModule -Commit $sha -Out (Join-Path $tmp 'm5') -Invoke (New-FakeGh $red)
    Check ((-not $m5.Ok) -and $m5.Why -match 'no green') 'a red run is not taken even when listed'

    # --- the artifact is missing (an older Build without the step, or expired)
    $m6 = Get-CiModule -Commit $sha -Out (Join-Path $tmp 'm6') -Invoke (New-FakeGh $green -DlCode 1)
    Check ((-not $m6.Ok) -and $m6.Why -match 'no artifact hookshot-module-win-' -and $m6.Why -match 'exit 1') 'a missing artifact gives a reason with gh''s exit'
    Check (-not (Test-Path -LiteralPath (Join-Path $tmp 'm6.part'))) 'a failed download leaves no .part folder'

    # --- an artifact that does not check out
    $m7 = Get-CiModule -Commit $sha -Out (Join-Path $tmp 'm7') -Invoke (New-FakeGh $green -WrongHash)
    Check ((-not $m7.Ok) -and $m7.Why -match 'SHA-256' -and -not (Test-Path -LiteralPath (Join-Path $tmp 'm7'))) 'a hash that does not match is refused, nothing kept'
    $m8 = Get-CiModule -Commit $sha -Out (Join-Path $tmp 'm8') -Invoke (New-FakeGh $green -DlCommit $other)
    Check ((-not $m8.Ok) -and $m8.Why -match 'not ' + $sha) 'an artifact of another commit is refused'

    # --- a kept good folder is not replaced by a bad download
    $keep = Join-Path $tmp 'm9'
    Write-Artifact $keep $other
    $m9 = Get-CiModule -Commit $sha -Out $keep -Invoke (New-FakeGh $green -WrongHash)
    Check ((-not $m9.Ok) -and ((Read-CiModuleInfo $keep)['commit'] -eq $other)) 'the folder is only replaced by a verified artifact'

    # --- bad input
    Check (-not (Get-CiModule -Commit 'af49748f8' -Out (Join-Path $tmp 'x') -Invoke (New-FakeGh $green)).Ok) 'a short sha is refused (a full commit id only)'
    Check (-not (Get-CiModule -Commit $sha -Out (Join-Path $tmp 'y') -Invoke (New-FakeGh 'HTTP 403: rate limit')).Ok) 'gh output that is not JSON is a reason, not a throw'
} finally {
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
if ($failed) { Write-Host "$failed check(s) failed"; exit 1 }
Write-Host 'all ci_module checks passed'
