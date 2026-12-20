# SPDX-License-Identifier: MIT
# squadala-steam-link: its own program under its own licence (LICENSE, MIT). It links nothing of the GPL co-op code
# and no Steam code: Steam's library is loaded at run time (steam_flat.cpp). See README.md.
add_library(squadala_steam_link_core STATIC
  code.cpp
  find_dll.cpp
  link.cpp
  selftest.cpp
  steam_flat.cpp
  udp.cpp
  udp_steam.cpp
)
target_include_directories(squadala_steam_link_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(squadala_steam_link_core PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(squadala_steam_link_core PRIVATE /W4 /permissive- /utf-8)
  target_compile_definitions(squadala_steam_link_core PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
else()
  target_compile_options(squadala_steam_link_core PRIVATE -Wall -Wextra -Wpedantic)
endif()
if(WIN32)
  target_link_libraries(squadala_steam_link_core PUBLIC ws2_32 winmm advapi32)
else()
  target_link_libraries(squadala_steam_link_core PUBLIC ${CMAKE_DL_LIBS})
endif()

add_executable(squadala-steam-link main.cpp)
target_link_libraries(squadala-steam-link PRIVATE squadala_steam_link_core)
# Steam reads steam_appid.txt from the working folder; the program also sets SteamAppId=480 itself.
add_custom_command(TARGET squadala-steam-link POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/steam_appid.txt
          $<TARGET_FILE_DIR:squadala-steam-link>/steam_appid.txt)

if(COOP_BUILD_TESTS AND TARGET doctest::doctest)
  add_executable(steam_link_tests tests/steam_link_test.cpp)
  target_link_libraries(steam_link_tests PRIVATE squadala_steam_link_core doctest::doctest)
  if(COMMAND coop_add_doctests)
    coop_add_doctests(steam_link_tests)
  else()
    add_test(NAME steam_link_tests COMMAND steam_link_tests)
  endif()
endif()
