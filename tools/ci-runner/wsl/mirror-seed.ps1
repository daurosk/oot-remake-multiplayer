# Fills (or refreshes) the WSL runners' git mirror and installs squadala-checkout (CI LOCAL, bs-10; docs/ci-runner.md,
# "Git mirror"). Run as the owner, NOT elevated, from a checkout of this repo; install-wsl.ps1 calls it after setup.sh.
# Does not restart the distro and does not touch the runners, so it is safe while jobs run:
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\ci-runner\wsl\mirror-seed.ps1
# 1. copies git-mirror.sh + squadala-checkout.sh in over stdin; squadala-checkout -> /opt/squadala-ci/bin (root-owned);
# 2. a bundle of this clone's origin/* branches and tags, piped in, seeds /var/cache/squadala-git/repo.git locally
#    (seconds, instead of a whole-repo fetch from GitHub at ~100 KB/s);
# 3. git-mirror.sh then fetches only what is new from GitHub.
# -NoSeed: skip 2 (the mirror then fills from GitHub, slowly). Undo: COOP_GIT_MIRROR=off (repo variable).
param(
    [string]$Distro = 'squadala-ci',
    [switch]$NoSeed
)
$ErrorActionPreference = 'Stop'
$wsl = Join-Path $env:WINDIR 'System32\wsl.exe'
$src = $PSScriptRoot

function Invoke-WslStdin([string]$Arguments, [byte[]]$Bytes) {
    # Binary-safe stdin, BOM-less (as install-wsl.ps1: a UTF-8 BOM before the data broke tar on 2026-11-27).
    $psi = New-Object Diagnostics.ProcessStartInfo
    $psi.FileName = $wsl; $psi.Arguments = $Arguments
    $psi.UseShellExecute = $false; $psi.RedirectStandardInput = $true
    $oldIn = $null
    try { $oldIn = [Console]::InputEncoding; [Console]::InputEncoding = New-Object Text.UTF8Encoding $false } catch { }
    try { $p = [Diagnostics.Process]::Start($psi) } finally { if ($oldIn) { try { [Console]::InputEncoding = $oldIn } catch { } } }
    $p.StandardInput.BaseStream.Write($Bytes, 0, $Bytes.Length)
    $p.StandardInput.Close()
    $p.WaitForExit()
    return $p.ExitCode
}

# 1. The two scripts (CRLF stripped: a Windows checkout may have them with CRLF).
foreach ($f in 'git-mirror.sh', 'squadala-checkout.sh') {
    $bytes = [IO.File]::ReadAllBytes((Join-Path $src $f))
    $code = Invoke-WslStdin "-d $Distro -u root -- sh -c `"mkdir -p /opt/squadala-ci/src && cat > /opt/squadala-ci/src/$f && sed -i 's/\r$//' /opt/squadala-ci/src/$f`"" $bytes
    if ($code -ne 0) { throw "copy of $f into $Distro failed ($code)." }
}
& $wsl -d $Distro -u root -- install -o root -g root -m 755 /opt/squadala-ci/src/squadala-checkout.sh /opt/squadala-ci/bin/squadala-checkout
if ($LASTEXITCODE -ne 0) { throw 'install of squadala-checkout failed.' }

# 2. Seed bundle from this clone (only when the mirror has no branches yet).
$seed = ''
$empty = (& $wsl -d $Distro -u root -- sh -c 'git -c safe.directory=* -C /var/cache/squadala-git/repo.git for-each-ref --count=1 refs/heads 2>/dev/null | grep -q . || echo EMPTY') -join ''
if (-not $NoSeed -and $empty -match 'EMPTY') {
    $git = (Get-Command git -ErrorAction Stop).Source
    $repo = (& $git -C $src rev-parse --show-toplevel).Trim()
    & $git -C $repo fetch -q origin
    if ($LASTEXITCODE -ne 0) { Write-Warning 'git fetch origin failed here; seeding from the refs this clone has.' }
    $bundle = Join-Path $env:TEMP "squadala-mirror-$PID.bundle"
    & $git -C $repo bundle create -q $bundle --exclude=refs/remotes/origin/HEAD --remotes=origin --tags
    if ($LASTEXITCODE -ne 0) { throw 'git bundle failed.' }
    $bytes = [IO.File]::ReadAllBytes($bundle); Remove-Item $bundle
    "seed bundle: $([math]::Round($bytes.Length / 1MB, 1)) MB"
    $code = Invoke-WslStdin "-d $Distro -u root -- sh -c `"mkdir -p /var/cache/squadala-git && cat > /var/cache/squadala-git/seed.bundle`"" $bytes
    $bytes = $null
    if ($code -ne 0) { throw "copy of the seed bundle failed ($code)." }
    $seed = '/var/cache/squadala-git/seed.bundle'
}

# 3. Mirror: create/config, seed, then fetch what is new from GitHub.
& $wsl -d $Distro -u root -- bash /opt/squadala-ci/src/git-mirror.sh $seed
if ($LASTEXITCODE -ne 0) { throw "git-mirror.sh failed ($LASTEXITCODE)." }
"Git mirror ready. Jobs check out from it unless the repo variable COOP_GIT_MIRROR is off (docs/ci-runner.md)."
