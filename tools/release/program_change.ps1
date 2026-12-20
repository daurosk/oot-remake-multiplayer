# tools/release/program_change.ps1 (row bs-17, design-build-seconds-0144 3.15): does a candidate change the game program
# every player runs? Dot-sourced by tools/dev/kit.ps1 and coord tools/publish.ps1, which print the one line.
#   Both builder lists there: their programs' SHA-256 decide (the kit compares the same value on the player's PC).
#   Else: the program's inputs between the previous release and the candidate. A workflow that compiles the Squadala
#   version into the program (LONGSHOT_VERSION=...-squadala-$v, before row bs-6) gives a new program at every release.
# "about 10 min": the whole first start after a program change on this PC (design M32, rc-0143-3: 10.5 min).

function Get-ProgramChangeText([bool]$Changed, [string]$Why) {
    if ($Changed) { return "this release changes the game program: every player rebuilds (about 10 min) [$Why]" }
    return "co-op files only [$Why]"
}

function Read-ProgramShas([string]$List) {   # 'windows-x64' / 'linux-x64' -> program SHA-256; $null when unreadable
    if (-not $List -or -not (Test-Path -LiteralPath $List -PathType Leaf)) { return $null }
    try { $m = Get-Content -LiteralPath $List -Raw | ConvertFrom-Json } catch { return $null }
    $h = @{}
    foreach ($p in 'windows-x64', 'linux-x64') {
        $sha = [string]$m.platforms.$p.full.sha256
        if (-not $sha) { return $null }
        $h[$p] = $sha
    }
    return $h
}

# The highest vX.Y.Z tag below $Tag (no -suffix tags); without $Tag the highest one. '' when there is none.
function Get-PrevReleaseTag([string]$Repo, [string]$Tag) {
    $all = @(& git.exe -C $Repo tag --list 'v*' | Where-Object { $_ -match '^v\d+\.\d+\.\d+$' } | Sort-Object { [version]$_.Substring(1) })
    if ($Tag -match '^v(\d+\.\d+\.\d+)') { $v = [version]$Matches[1]; $all = @($all | Where-Object { [version]$_.Substring(1) -lt $v }) }
    if ($all.Count) { return [string]$all[-1] }
    return ''
}

function Get-ProgramChangeLine([string]$Repo, [string]$PrevTag, [string]$Rev, [string]$PrevList, [string]$List) {
    $ErrorActionPreference = 'Continue'   # a rev without the workflow: git says so on stderr
    $old = Read-ProgramShas $PrevList; $new = Read-ProgramShas $List
    if ($old -and $new) {
        $diff = @('windows-x64', 'linux-x64' | Where-Object { $old[$_] -ne $new[$_] })
        if ($diff.Count) { return (Get-ProgramChangeText $true "new $($diff -join ' + ') program since $PrevTag") }
        return (Get-ProgramChangeText $false "the same program as $PrevTag")
    }
    $unknown = 'game program change NOT checked'
    if (-not $PrevTag) { return "$($unknown): no earlier release tag" }
    $changed = @(& git.exe -C $Repo diff --name-only $PrevTag $Rev -- hookshot/PIN-v4 hookshot/patches-v4 tools/squadala_ui_mod.py mods/squadala-ui tools/release/squadala_builder.py .github/workflows/squadala-builder.yml)
    if ($LASTEXITCODE) { $global:LASTEXITCODE = 0; return "$($unknown): git diff $PrevTag $Rev failed" }
    if ($changed.Count) { return (Get-ProgramChangeText $true "$($changed.Count) program input files changed since $PrevTag, e.g. $($changed[0])") }
    foreach ($r in $PrevTag, $Rev) {
        $wf = @(& git.exe -C $Repo show ($r + ':.github/workflows/squadala-builder.yml') 2>$null) -join ([string][char]10)
        $global:LASTEXITCODE = 0
        if ($wf -match 'LONGSHOT_VERSION=\$lstag-squadala-\$v\b') { return (Get-ProgramChangeText $true "the builder of $r compiles the Squadala version into the program") }
    }
    return (Get-ProgramChangeText $false "no program input changed since $PrevTag")
}
