cmake_minimum_required(VERSION 3.24)

project(oot_coop VERSION 0.0.1 LANGUAGES C CXX)

option(COOP_BUILD_TESTS "Build the unit tests" ON)
option(COOP_BUILD_PROGRAMS "Build the server and tools/coop_test" ON)
option(COOP_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer (GCC or Clang)" OFF)
option(COOP_TSAN "Build with ThreadSanitizer (GCC or Clang; not with COOP_SANITIZE)" OFF)
# The Hookshot module builds lichii/hook as the emulator does: on Windows, with MSVC (the
# emulator's own compiler for that code). Its tests run everywhere (tests/hookshot).
if(WIN32 AND MSVC)
  set(_coop_hookshot_default ON)
else()
  set(_coop_hookshot_default OFF)
endif()
option(COOP_BUILD_HOOKSHOT "Build hookshot_coop, the co-op module for Hookshot (docs/hookshot.md)" ${_coop_hookshot_default})
if(COOP_SANITIZE OR COOP_TSAN)
  set(COOP_BUILD_HOOKSHOT OFF)  # a shared module with sanitizers adds nothing the tests do not check
endif()
if(COOP_BUILD_HOOKSHOT AND NOT WIN32)
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)  # the static co-op libraries go into a shared module
endif()

# No build machine folders in the programs (the server goes into the kit).
include(cmake/trim_paths.cmake)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Warnings for our own targets only; fetched code keeps its own flags.
add_library(coop_warnings INTERFACE)
if(MSVC)
  target_compile_options(coop_warnings INTERFACE /W4 /permissive- /utf-8)
else()
  target_compile_options(coop_warnings INTERFACE -Wall -Wextra -Wpedantic)
  # GCC's maybe-uninitialized is unreliable for std::optional (GCC bug 80635): at -O2 its inlining loses the engaged
  # flag and reports a disengaged optional's unread bytes, at whichever of our ~120 conditional optionals the inliner
  # happens to pick (gcc 13.3 on Ubuntu 24.04 flags ones GitHub's gcc does not). It stays a warning, so the log still
  # shows it, but -Werror no longer stops the build on it: the same rule lichii/hook/core.cmake has for the emulator.
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(coop_warnings INTERFACE -Wno-error=maybe-uninitialized)
  endif()
endif()
# windows.h (pulled in by ENet, sockets and the hook layer) defines min and max as macros, which breaks every
# std::min(...) / std::max(...) / numeric_limits<T>::max() in a file that sees it (MSVC C2589). One rule for all our
# targets instead of a guard per header or (std::min) per call (PR #315's session_test.cpp hit it).
if(WIN32)
  target_compile_definitions(coop_warnings INTERFACE NOMINMAX)
endif()

# Sanitizers apply to everything, ENet included, so its memory is checked too.
if(COOP_SANITIZE)
  if(MSVC)
    message(FATAL_ERROR "COOP_SANITIZE is for GCC or Clang")
  endif()
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined
                      -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=address,undefined)
endif()

# ThreadSanitizer cannot be combined with ASan, so it is its own build.
if(COOP_TSAN)
  if(MSVC)
    message(FATAL_ERROR "COOP_TSAN is for GCC or Clang")
  endif()
  if(COOP_SANITIZE)
    message(FATAL_ERROR "COOP_TSAN and COOP_SANITIZE cannot be on together")
  endif()
  add_compile_options(-fsanitize=thread -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=thread)
endif()

# The emulator brings its own ENet target (the same v1.3.18); use that one
# when it is there, so the two do not clash. It sets the include path itself.
if(TARGET enet)
  if(WIN32)
    target_link_libraries(enet INTERFACE ws2_32 winmm)
  endif()
else()
  include(cmake/enet.cmake)
endif()

# Traffic encryption (cmake/monocypher.cmake).
if(NOT TARGET monocypher)
  include(cmake/monocypher.cmake)
endif()

# The voice chat's echo cancel (cmake/speexdsp.cmake).
if(NOT TARGET speexdsp_aec)
  include(cmake/speexdsp.cmake)
endif()

add_subdirectory(coop)
if(COOP_BUILD_HOOKSHOT)
  add_subdirectory(hookshot)
endif()
# The Hookshot module runs the server in the game (hosting from its menu): it needs coop_server_lib.
if(COOP_BUILD_PROGRAMS OR COOP_BUILD_HOOKSHOT)
  add_subdirectory(server)
  add_subdirectory(tools/coop_test)
endif()

if(COOP_BUILD_TESTS)
  enable_testing()
  include(cmake/doctest.cmake)
  add_subdirectory(tests)
endif()
# squadala-steam-link (MIT, its own program; steam_link/README.md): after the tests, so its own tests find doctest.
if(COOP_BUILD_PROGRAMS)
  add_subdirectory(steam_link)
endif()
