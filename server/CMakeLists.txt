# The co-op relay server (stage 0 step 3). The rules are in a library so the
# tests can drive them without a network; the program is a thin ENet loop.
add_library(coop_server_lib STATIC
  session.cpp
  ban_list.cpp
  known_players.cpp
  player_id.cpp
  heroes_villains.cpp
  world.cpp
  enet_server.cpp
  options.cpp
  relay.cpp
  relay_link.cpp
  relay_wire.cpp
  room_list_json.cpp
  upnp.cpp
  pcp.cpp
  nat_codes.cpp
  stun.cpp
  punch.cpp
  local_net.cpp
  join_helper.cpp
  host_service.cpp
  test_delay.cpp
  console_out.cpp
)
target_include_directories(coop_server_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
# session.cpp holds so many functions that MSVC runs out of object sections (C1128) without /bigobj (it crossed the
# limit with design-perma-ban-0144 Phase 3; session_test.cpp and the module have it already).
if(MSVC)
  target_compile_options(coop_server_lib PRIVATE /bigobj)
endif()
find_package(Threads REQUIRED)
target_link_libraries(coop_server_lib PUBLIC coop_protocol coop_net enet Threads::Threads PRIVATE monocypher coop_warnings)

add_executable(coop_server main.cpp)
target_link_libraries(coop_server PRIVATE coop_server_lib coop_version coop_warnings)   # coop_version: --version
# local_net.cpp: the network cards' addresses and routers (GetAdaptersAddresses).
if(WIN32)
  target_link_libraries(coop_server_lib PUBLIC iphlpapi)
endif()
