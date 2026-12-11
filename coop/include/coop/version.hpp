#pragma once

#include <cstddef>
#include <cstdint>

namespace coop {

// The co-op version: `git describe --tags --always --dirty` of the build ("v0.14.0-374-g5a5d6c70d"), the tag alone in a
// release kit ("v0.14.1": tools/dev/kit.ps1 -Tag re-stamps it), "unknown" without git. Library coop_version: one
// generated file, version.cpp (cmake/coop_version.cmake), so a new version costs one small compile and the links.
const char* version_text();
// version.cpp's slot: the marker "@@COOP-VERSION-SLOT@@", then the text, NUL-padded (tools/dev/version_slot.py).
inline constexpr std::size_t kVersionSlotBytes = 128;
inline constexpr std::size_t kVersionMarkerBytes = 21;

// Placeholder until coop/protocol lands. Returns the linked ENet version
// packed as ENET_VERSION_CREATE(major, minor, patch).
std::uint32_t enet_linked_version();

// Calls enet_initialize and enet_deinitialize. True when ENet starts.
bool enet_starts();

}  // namespace coop
