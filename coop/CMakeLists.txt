# The wire protocol: plain bytes in, plain structs out. No ENet, so the
# server, the client, Lichii and the recomp can all share it.
add_library(coop_protocol STATIC
  protocol/src/codec.cpp
  protocol/src/join_password.cpp
  protocol/src/mod_world.cpp
  protocol/src/official_mark.cpp
  protocol/src/os_random.cpp
  protocol/src/player_id.cpp
  protocol/src/path_probe.cpp
  protocol/src/race.cpp
  protocol/src/spawn_guard.cpp
  protocol/src/heroes_villains.cpp
  protocol/src/traffic_crypto.cpp
)
target_include_directories(coop_protocol PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/protocol/include")
target_link_libraries(coop_protocol PRIVATE monocypher coop_warnings)
if(WIN32)
  target_link_libraries(coop_protocol PRIVATE bcrypt)  # BCryptGenRandom (os_random.cpp)
endif()

# The client over ENet that the test tool, Lichii and the recomp use.
add_library(coop_net STATIC
  net/src/clock.cpp
  net/src/client.cpp
  net/src/link_end.cpp
  net/src/pc_id.cpp
  net/src/traffic.cpp
  net/src/lanes.cpp
  net/src/peer_links.cpp
  net/src/path_pair.cpp
  net/src/sync_switches.cpp
)
target_include_directories(coop_net PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/net/include")
target_link_libraries(coop_net PUBLIC coop_protocol PRIVATE enet coop_warnings)
if(WIN32)
  target_link_libraries(coop_net PRIVATE advapi32)   # RegGetValueW (pc_id.cpp: the MachineGuid)
endif()

# The co-op library: protocol and networking, filled in by later stage 0 steps.
add_library(coop STATIC
  src/version.cpp
)
target_include_directories(coop PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(coop PUBLIC enet coop_protocol coop_net PRIVATE coop_warnings)

# The co-op version text (coop/version.hpp version_text()): one generated file, written by cmake/coop_version.cmake
# from git describe on every build and only when the text changes. Its own library, linked only by the module, the
# server and the emulator's core, so a new commit or tag recompiles one small file and relinks those (no test relinks);
# tools/dev/kit.ps1 -Tag re-stamps the text in the built files with no compile at all (design-dev-speed 3.4).
set(_coop_version_cpp "${CMAKE_CURRENT_BINARY_DIR}/coop_version/version.cpp")
add_custom_target(coop_version_text
  COMMAND "${CMAKE_COMMAND}" "-DCOOP_GIT_DIR=${CMAKE_CURRENT_SOURCE_DIR}/.." "-DCOOP_VERSION_OUT=${_coop_version_cpp}"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/coop_version.cmake"
  BYPRODUCTS "${_coop_version_cpp}"
  COMMENT "co-op version (git describe)"
  VERBATIM)
add_library(coop_version STATIC "${_coop_version_cpp}")
add_dependencies(coop_version coop_version_text)
target_include_directories(coop_version PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")

# Presence: where to draw the other players, from their decoded messages.
# No sockets and no game, so Lichii and the recomp can both call it.
add_library(coop_presence STATIC
  presence/src/presence.cpp
)
target_include_directories(coop_presence PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/presence/include")
target_link_libraries(coop_presence PUBLIC coop_protocol PRIVATE coop_warnings)

# Host: reads the local player from guest memory (through an interface the
# emulator implements) and builds PLAYER_SAMPLE and PLAYER_STATUS. No sockets.
add_library(coop_host STATIC
  host/src/flags.cpp
  host/src/flag_census.cpp
  host/src/flag_digest.cpp
  host/src/flag_watcher.cpp
  host/src/game_flags.cpp
  host/src/game_flag_events.cpp
  host/src/game_items.cpp
  host/src/key_item_tally.cpp
  host/src/lent_keys.cpp
  host/src/lent_pouch.cpp
  host/src/map_drop_log.cpp
  host/src/notify.cpp
  host/src/one_way_keeper.cpp
  host/src/progress_drops.cpp
  host/src/game_memory.cpp
  host/src/player_reader.cpp
  host/src/as_vars.cpp
  host/src/sampler.cpp
  host/src/save_transfer.cpp
  host/src/session.cpp
)
target_include_directories(coop_host PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/host/include")
# Session (session.hpp) ties the client, the sampler, the flag watcher and
# presence together, so the host library also links those two.
target_link_libraries(coop_host PUBLIC coop_protocol coop_net coop_presence PRIVATE coop_warnings)

# Overlay: the other players as markers with name tags, as a plain draw list.
# No rendering and no game addresses; the caller hands over the camera.
add_library(coop_overlay STATIC
  overlay/src/overlay.cpp
  overlay/src/map_icons.cpp
)
target_include_directories(coop_overlay PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/overlay/include")
# Header only: the scene rules (coop/host/scene.hpp), so a marker shows in the
# same places as a puppet.
target_include_directories(coop_overlay PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/host/include")
target_link_libraries(coop_overlay PUBLIC coop_presence PRIVATE coop_warnings)

# Proximity voice chat (docs/voice.md): jitter buffer, talk gate, 3D
# placement and the mixer of the others' voices. No sockets, no audio device,
# no codec of its own (the game hands Opus in): Hookshot's module and the
# tests both use it.
add_library(coop_voice STATIC
  voice/src/echo.cpp
  voice/src/engine.cpp
  voice/src/gate.cpp
  voice/src/jitter.cpp
  voice/src/spatial.cpp
)
target_include_directories(coop_voice PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/voice/include")
target_link_libraries(coop_voice PUBLIC coop_protocol PRIVATE speexdsp_aec coop_warnings)
