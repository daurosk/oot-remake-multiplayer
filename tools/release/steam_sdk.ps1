# Steam's library in the kits (owner 2026-12-17, design-direct-connection-0144 section 7 Q1): the release kits carry Valve's
# Steamworks API library, steam_api64.dll (Windows kit) and libsteam_api.so (Linux kit), taken unchanged from the
# Steamworks SDK's redistributable_bin. The files come from ONE folder outside the repo, the maintainer's copy of the SDK's
# redistributable_bin (win64\steam_api64.dll, linux64\libsteam_api.so): -SteamSdk <folder> or the environment variable
# SQUADALA_STEAM_SDK. The repo holds no Valve file (tools/check_content.py refuses one). Used by make_kit_hookshot.ps1 and
# tools/dev/kit.ps1; tested by tests/steam_sdk_test.ps1.

$SteamSdkEnvName = 'SQUADALA_STEAM_SDK'
$SteamAgreementUrl = 'https://partner.steamgames.com/documentation/sdk_access_agreement'

# The SDK folder: the one given, else SQUADALA_STEAM_SDK, else ''.
function Get-SteamSdkDir([string]$Given) {
    if ($Given) { return $Given }
    return [string][Environment]::GetEnvironmentVariable($SteamSdkEnvName)
}

# A release or rc kit (its name is a version tag, v1.2.3...) must carry Steam's library; -TestKit makes any kit a test kit.
function Test-SteamReleaseKit([string]$Release, [bool]$TestKit = $false) {
    return (-not $TestKit) -and ($Release -match '^v\d+\.\d+\.\d+')
}

# The library of one platform (win64: steam_api64.dll, linux64: libsteam_api.so) in an SDK folder: its redistributable_bin
# (win64\, linux64\), the SDK's top (sdk\redistributable_bin\...), or the file itself in the folder. '' when none.
function Find-SteamSdkFile([string]$Dir, [ValidateSet('win64', 'linux64')][string]$Platform) {
    if (-not $Dir -or -not (Test-Path -LiteralPath $Dir -PathType Container)) { return '' }
    $name = if ($Platform -eq 'win64') { 'steam_api64.dll' } else { 'libsteam_api.so' }
    foreach ($rel in "$Platform\$name", "redistributable_bin\$Platform\$name", "sdk\redistributable_bin\$Platform\$name", $name) {
        $p = Join-Path $Dir $rel
        if (Test-Path -LiteralPath $p -PathType Leaf) { return (Resolve-Path -LiteralPath $p).Path }
    }
    return ''
}

# Valve's Authenticode signature on steam_api64.dll: Valid only when Windows trusts the signature and its signer is Valve.
# Returns Valve (bool), Status (Windows' word), Signer (the certificate's CN, or '').
function Get-SteamApiSignature([string]$Path) {
    $s = Get-AuthenticodeSignature -LiteralPath $Path
    $subject = if ($s.SignerCertificate) { [string]$s.SignerCertificate.Subject } else { '' }
    $cn = if ($subject -match '(?:^|,\s*)CN="?([^",]+)') { $Matches[1].Trim() } else { '' }
    $org = if ($subject -match '(?:^|,\s*)O="?([^",]+)') { $Matches[1].Trim() } else { '' }
    return [pscustomobject]@{
        Valve  = ([string]$s.Status -eq 'Valid') -and ($org -match '^Valve( Corp(oration)?\.?)?$')
        Status = [string]$s.Status
        Signer = $(if ($cn) { $cn } else { $org })
    }
}

function Get-SteamFileSha([string]$Path) { (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }

# The kit's notice for Steam's library (licenses\Steamworks-SDK-NOTICE.txt): whose it is, under what, who loads it, and the
# SHA-256 of the file in the kit (and of the SDK's other platform file, when the SDK folder has it: both from one SDK).
function Get-SteamNoticeLines([string]$KitFile, [string]$Sha, [string]$Signer, [string]$OtherName = '', [string]$OtherSha = '') {
    $lines = @(
        "Steamworks API library ($(Split-Path -Leaf $KitFile))",
        '',
        "$KitFile is Valve Corporation's Steamworks API library, from the Steamworks SDK's redistributable files,",
        'unchanged. Copyright Valve Corporation. It is shipped under the Steamworks SDK Access Agreement',
        "($SteamAgreementUrl), not under the GPL-3.0 of the co-op code.",
        'Only the separate program squadala-steam-link (MIT, squadala-steam-link-MIT.txt) loads it; the GPL co-op code',
        'never does and talks to the Steam link only over 127.0.0.1. Steam is a trademark of Valve Corporation.',
        'Without this file (a virus checker removed it, say) the Steam link uses the copy of an installed Spacewar',
        "(Steam's free App 480), as kits without it always did.",
        '',
        "$KitFile  sha256 $Sha$(if ($Signer) { "  (Authenticode: $Signer)" })")
    if ($OtherName -and $OtherSha) { $lines += "$OtherName (the same SDK's other platform file)  sha256 $OtherSha" }
    return [string[]]$lines
}
