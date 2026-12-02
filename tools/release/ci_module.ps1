# The Hookshot module (hookshot_coop.dll + coop_server.exe) of one commit, taken from the green CI Build of that commit
# instead of built again on this PC (rebuild-speed-ac, workflow-design-fable option C: about 4.4 min a lane prep, and
# the lanes and kits then run the exact bytes CI built with the shipping compiler).
#
# Where it comes from: .github/workflows/msvc-hook.yml (called by Build on main, integrate-*, release-* and tags)
# uploads the artifact hookshot-module-win-<commit>, laid out as a build folder make_kit_hookshot.ps1 -BuildDir reads:
#   hookshot\hookshot_coop.dll, server\coop_server.exe, _deps\fmt-src\LICENSE*, _deps\enet-src\LICENSE*, ci-module.txt
#
#   . tools\release\ci_module.ps1
#   $m = Get-CiModule -Commit <40-hex sha> -Out <folder>
#   $m.Ok   : $true -> $m.Dir (the build folder), $m.Dll, $m.Server, $m.RunId; $false -> $m.Why says why (build it here)
#
# Exactly ONE `gh run list` and at most ONE `gh run download` per call; no waiting, no polling: a Build that is not
# finished or not green, or a missing artifact, is a reason to build locally, never something to wait for.
# A folder already holding this commit's verified artifact is used again with no gh call at all.
# -Invoke: tests only ({ param([string[]]$GhArgs) ... return @{ Code = 0; Text = '...' } }).

$script:CiModuleArtifactPrefix = 'hookshot-module-win-'

function Read-CiModuleInfo([string]$Dir) {
    $info = @{}
    $f = Join-Path $Dir 'ci-module.txt'
    if (-not (Test-Path -LiteralPath $f -PathType Leaf)) { return $null }
    foreach ($line in [System.IO.File]::ReadAllLines($f)) {
        if ($line -match '^([A-Za-z0-9_.]+)=(.*)$') { $info[$Matches[1]] = $Matches[2].Trim() }
    }
    return $info
}

# '' when $Dir holds $Commit's module as ci-module.txt describes it (both files there, both SHA-256 as written), else why not.
function Test-CiModuleDir([string]$Dir, [string]$Commit) {
    $info = Read-CiModuleInfo $Dir
    if (-not $info) { return "no ci-module.txt in $Dir" }
    if ($info['commit'] -ne $Commit) { return "ci-module.txt is of commit '$($info['commit'])', not $Commit" }
    foreach ($rel in 'hookshot\hookshot_coop.dll', 'server\coop_server.exe') {
        $p = Join-Path $Dir $rel
        if (-not (Test-Path -LiteralPath $p -PathType Leaf)) { return "no $rel in the artifact" }
        $want = "$($info[(Split-Path -Leaf $rel) + '_sha256'])".ToLowerInvariant()
        $have = (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant()
        if (-not $want -or $want -ne $have) { return "$rel SHA-256 $have is not ci-module.txt's '$want'" }
    }
    return ''
}

function Get-CiModule {
    param(
        [Parameter(Mandatory = $true)][string]$Commit,
        [Parameter(Mandatory = $true)][string]$Out,
        [string]$Slug = 'daurosk/oot-remake-multiplayer',
        [string]$Gh = 'C:\Program Files\GitHub CLI\gh.exe',
        [string]$Workflow = 'build.yml',
        [scriptblock]$Invoke = $null
    )
    $r = [pscustomobject]@{ Ok = $false; Dir = $Out; Dll = ''; Server = ''; RunId = ''; Why = ''; Cached = $false }
    if ($Commit -notmatch '^[0-9a-f]{40}$') { $r.Why = "not a full commit id: '$Commit'"; return $r }
    if (-not $Invoke) {
        if (-not (Test-Path -LiteralPath $Gh -PathType Leaf)) { $r.Why = "no GitHub CLI at $Gh"; return $r }
        $Invoke = {
            param([string[]]$GhArgs)
            $text = & $Gh @GhArgs 2>&1 | Out-String
            return @{ Code = $LASTEXITCODE; Text = $text }
        }
    }
    # Kept from an earlier prep of the same commit: no gh call.
    if (-not (Test-CiModuleDir $Out $Commit)) {
        $info = Read-CiModuleInfo $Out
        $r.Ok = $true; $r.Cached = $true; $r.RunId = "$($info['run_id'])"
        $r.Dll = Join-Path $Out 'hookshot\hookshot_coop.dll'; $r.Server = Join-Path $Out 'server\coop_server.exe'
        return $r
    }
    # 1. The green Build of this commit (one call).
    $list = & $Invoke @('run', 'list', '-R', $Slug, '--workflow', $Workflow, '--commit', $Commit, '--status', 'success',
        '--limit', '5', '--json', 'databaseId,headSha,conclusion')
    if ($list.Code -ne 0) { $r.Why = "gh run list exit $($list.Code): $("$($list.Text)".Trim())"; return $r }
    try { $runs = @("$($list.Text)" | ConvertFrom-Json) } catch { $r.Why = "gh run list printed no JSON: $("$($list.Text)".Trim())"; return $r }
    $run = @($runs | Where-Object { $_ -and $_.headSha -eq $Commit -and $_.conclusion -eq 'success' } | Select-Object -First 1)
    if (-not $run.Count) { $r.Why = "no green (finished, success) $Workflow run of $($Commit.Substring(0, 9))"; return $r }
    $r.RunId = "$($run[0].databaseId)"
    # 2. Its module artifact (one call), into a new folder next to -Out; -Out is replaced only by a verified one.
    $part = "$Out.part"
    if (Test-Path -LiteralPath $part) { Remove-Item -LiteralPath $part -Recurse -Force }
    $name = $script:CiModuleArtifactPrefix + $Commit
    $dl = & $Invoke @('run', 'download', $r.RunId, '-R', $Slug, '-n', $name, '-D', $part)
    if ($dl.Code -ne 0) {
        $last = @("$($dl.Text)" -split "`r?`n" | Where-Object { $_.Trim() } | Select-Object -Last 1)
        $r.Why = "no artifact $name on Build $($r.RunId) (gh run download exit $($dl.Code)$(if ($last.Count) { ': ' + $last[0].Trim() }))"
        if (Test-Path -LiteralPath $part) { Remove-Item -LiteralPath $part -Recurse -Force -ErrorAction SilentlyContinue }
        return $r
    }
    $bad = Test-CiModuleDir $part $Commit
    if ($bad) {
        $r.Why = "artifact $name of Build $($r.RunId) does not check out: $bad"
        Remove-Item -LiteralPath $part -Recurse -Force -ErrorAction SilentlyContinue
        return $r
    }
    if (Test-Path -LiteralPath $Out) { Remove-Item -LiteralPath $Out -Recurse -Force }
    [System.IO.Directory]::Move($part, $Out)
    $r.Ok = $true
    $r.Dll = Join-Path $Out 'hookshot\hookshot_coop.dll'; $r.Server = Join-Path $Out 'server\coop_server.exe'
    return $r
}
