# The co-op version text in a built module or server (coop/version.hpp's slot), read and re-stamped with no compile:
# the PowerShell twin of tools/dev/version_slot.py for the kit scripts (make_kit_hookshot.ps1 needs no Python).
# The slot: the marker "@@COOP-VERSION-SLOT@@", then the text, NUL-padded to 128 bytes in all (kVersionSlotBytes).
# A kit named for a release (-Release v1.2.3...) stamps its copies of the module and the server with that name
# (fix-release-version-stamp-0144): cmake/coop_version.cmake writes `git describe` when the candidate is BUILT, before its
# tag exists, so the built files say v<previous>-N-g<sha> (the 0.14.3 kits told every host and player they were v0.14.2).
$KitSlotMarker = '@@COOP-VERSION-SLOT@@'   # (coop/version.hpp kVersionMarkerBytes = 21)
$KitSlotBytes = 128                        # (coop/version.hpp kVersionSlotBytes)
$KitSlotRoom = $KitSlotBytes - $KitSlotMarker.Length - 1   # the text, then at least one NUL

# The offset of the one slot's text in Data; throws for none, two, or one that runs past the end.
function Get-KitVersionSlotOffset([byte[]]$Data) {
    $s = [System.Text.Encoding]::GetEncoding(28591).GetString($Data)   # (Latin-1: one char per byte, offsets kept)
    $at = $s.IndexOf($KitSlotMarker, [System.StringComparison]::Ordinal)
    if ($at -lt 0) { throw 'no co-op version slot (built before row dev-speed-11, or not the module or the server)' }
    if ($s.IndexOf($KitSlotMarker, $at + 1, [System.StringComparison]::Ordinal) -ge 0) { throw 'more than one co-op version slot' }
    $start = $at + $KitSlotMarker.Length
    if ($start + $KitSlotRoom + 1 -gt $Data.Length) { throw 'the co-op version slot runs past the end of the file' }
    return $start
}

function Get-KitVersionSlotText([byte[]]$Data) {
    $start = Get-KitVersionSlotOffset $Data
    $end = [Array]::IndexOf($Data, [byte]0, $start, $KitSlotRoom + 1)
    if ($end -lt 0) { throw 'the co-op version slot has no end' }
    return [System.Text.Encoding]::ASCII.GetString($Data, $start, $end - $start)
}

# The version text of a file ('' when it has no slot or cannot be read).
function Get-KitVersionSlot([string]$Path) {
    try { return Get-KitVersionSlotText ([System.IO.File]::ReadAllBytes($Path)) } catch { return '' }
}

# Stamps Text into the file's slot (in place, the file's length kept); returns the text read back. Throws for a file
# with no slot or a text version_slot.py would refuse.
function Set-KitVersionSlot([string]$Path, [string]$Text) {
    if ($Text -cnotmatch ('^[A-Za-z0-9._+-]{1,' + $KitSlotRoom + '}$')) { throw "version text '$Text': 1-$KitSlotRoom of A-Z a-z 0-9 . _ + -" }
    $data = [System.IO.File]::ReadAllBytes($Path)
    try { $start = Get-KitVersionSlotOffset $data } catch { throw "$($Path): $($_.Exception.Message)" }
    $t = [System.Text.Encoding]::ASCII.GetBytes($Text)
    [Array]::Copy($t, 0, $data, $start, $t.Length)
    [Array]::Clear($data, $start + $t.Length, $KitSlotRoom + 1 - $t.Length)
    [System.IO.File]::WriteAllBytes($Path, $data)
    return Get-KitVersionSlotText $data
}

# A kit whose name is a release (v1.2.3, v1.2.3-rc1, v1.2.3-test-<sha8>) says that name in its binaries; a dev or CI kit
# ('', dev-<sha8>, ci-<sha8>) keeps the text it was built with.
function Test-KitVersionStamp([string]$Release) { return $Release -match '^v\d+\.\d+\.\d+' }
