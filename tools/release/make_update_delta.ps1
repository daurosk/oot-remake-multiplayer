# The changed-files update of a release (design-build-seconds-0144 3.11, row bs-13): one small zip per platform that takes a
# kit of the PREVIOUS release to this one, beside the whole zip (which stays the fallback and what older updaters take).
#
#   make_update_delta.ps1 -Kit <new kit folder, the whole zip's top folder> -BaseZip <previous release's whole zip>
#                         -Out <...-from-<prev>.zip> [-Sum <...-from-<prev>.sha256>]
#
# The zip holds FILES.sha256 at its root ("# from <prev> to <tag>", then "<sha256>  <path>" for EVERY file of the new
# whole kit, the path inside its top folder with '/') and the top folder with every directory of the new kit and only
# the files that are new, whose SHA-256 differs from the previous zip's, or that are named coop-options.ini (the
# player's own copy always differs; the updater merges it as today). The updater (scripts\update.ps1, update.sh) builds
# the whole new kit from it and the player's identical files, checks every file against FILES.sha256 and otherwise
# downloads the whole zip. make_kit_linux.sh does the same in bash (--delta-from).
param(
    [Parameter(Mandatory = $true)][string]$Kit,
    [Parameter(Mandatory = $true)][string]$BaseZip,
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Sum = ''
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$Kit = [System.IO.Path]::GetFullPath($Kit).TrimEnd('\')
$Out = [System.IO.Path]::GetFullPath($Out)
$name = Split-Path -Leaf $Kit
$sha = [System.Security.Cryptography.SHA256]::Create()
function Get-Hex([byte[]]$B) { return ([BitConverter]::ToString($B) -replace '-', '').ToLowerInvariant() }

# The previous whole zip: SHA-256 of each file, by its path inside the top folder.
$base = @{}
$baseTop = ''
$za = [System.IO.Compression.ZipFile]::OpenRead([System.IO.Path]::GetFullPath($BaseZip))
try {
    foreach ($e in $za.Entries) {
        $full = $e.FullName.Replace('\', '/')
        if ($full.EndsWith('/')) { continue }
        $i = $full.IndexOf('/')
        if ($i -lt 1) { continue }
        if (-not $baseTop) { $baseTop = $full.Substring(0, $i) }
        $s = $e.Open()
        try { $base[$full.Substring($i + 1).ToLowerInvariant()] = Get-Hex $sha.ComputeHash($s) } finally { $s.Dispose() }
    }
} finally { $za.Dispose() }
if (-not $base.Count) { throw "$BaseZip holds no kit" }
$from = if ($baseTop -match '^Squadala-(v\d[0-9A-Za-z.-]*?)(-linux)?$') { $Matches[1] } else { throw "$BaseZip has no Squadala-<tag> top folder ($baseTop)" }
$to = if ($name -match '^Squadala-(v\d[0-9A-Za-z.-]*?)(-linux)?$') { $Matches[1] } else { throw "$Kit is not a Squadala-<tag> folder" }

$stage = Join-Path (Split-Path -Parent $Out) ('.delta-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
try {
    $st = Join-Path $stage $name
    New-Item -ItemType Directory -Force -Path $st | Out-Null
    foreach ($d in Get-ChildItem -LiteralPath $Kit -Recurse -Directory -Force) {
        New-Item -ItemType Directory -Force -Path (Join-Path $st $d.FullName.Substring($Kit.Length + 1)) | Out-Null
    }
    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add("# from $from to $to")
    $n = 0; $bytes = 0L
    foreach ($f in @(Get-ChildItem -LiteralPath $Kit -Recurse -File -Force | Sort-Object FullName)) {
        $rel = $f.FullName.Substring($Kit.Length + 1)
        $relU = $rel.Replace('\', '/')
        $h = Get-Hex $sha.ComputeHash([System.IO.File]::ReadAllBytes($f.FullName))
        $lines.Add("$h  $relU")
        if ($base[$relU.ToLowerInvariant()] -ceq $h -and $f.Name -ine 'coop-options.ini') { continue }
        Copy-Item -LiteralPath $f.FullName -Destination (Join-Path $st $rel)
        $n++; $bytes += $f.Length
    }
    [System.IO.File]::WriteAllText((Join-Path $stage 'FILES.sha256'), (($lines -join "`n") + "`n"), (New-Object System.Text.UTF8Encoding($false)))
    if (Test-Path -LiteralPath $Out) { Remove-Item -LiteralPath $Out -Force }
    & "$env:SystemRoot\System32\tar.exe" -a -c -f $Out -C $stage 'FILES.sha256' $name
    if ($LASTEXITCODE -ne 0) { throw "tar failed ($LASTEXITCODE)" }
} finally {
    Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
}
$hash = (Get-FileHash -LiteralPath $Out -Algorithm SHA256).Hash.ToLowerInvariant()
if ($Sum) { [System.IO.File]::WriteAllText($Sum, "$hash  $(Split-Path -Leaf $Out)`n", [System.Text.Encoding]::ASCII) }
Write-Host ('Changed files from {0}: {1} of {2} files ({3:N1} MB), zip {4} ({5:N2} MB), SHA-256 {6}' -f $from, $n, ($lines.Count - 1), ($bytes / 1MB), $Out, ((Get-Item $Out).Length / 1MB), $hash)
