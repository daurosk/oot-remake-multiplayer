# Monocypher 4.0.2 (Loup Vaillant and others; BSD-2-Clause or CC0-1.0, the
# user's choice), fetched at a fixed commit and never copied into the tree.
# Used for the traffic encryption (coop/protocol traffic_crypto): X25519,
# BLAKE2b and XChaCha20-Poly1305; the optional Ed25519 (official_mark) for the
# official public game's signed mark. No crypto primitive is our own.
include(FetchContent)

FetchContent_Declare(monocypher
  GIT_REPOSITORY https://github.com/LoupVaillant/Monocypher.git
  GIT_TAG        0d85f98c9d9b0227e42cf795cb527dff372b40a4 # 4.0.2
  # It has no CMakeLists: this only fetches; the one file is built below.
  SOURCE_SUBDIR  no-cmake-here
)
FetchContent_MakeAvailable(monocypher)

add_library(monocypher STATIC "${monocypher_SOURCE_DIR}/src/monocypher.c"
  "${monocypher_SOURCE_DIR}/src/optional/monocypher-ed25519.c")   # Ed25519 + SHA-512: the official game's mark
target_include_directories(monocypher SYSTEM PUBLIC "${monocypher_SOURCE_DIR}/src"
                           "${monocypher_SOURCE_DIR}/src/optional")
set_target_properties(monocypher PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
  target_compile_options(monocypher PRIVATE /w)
else()
  target_compile_options(monocypher PRIVATE -w)
endif()
# Under ThreadSanitizer the library is built plain and optimized: it has no threads or shared state of its own, and
# Argon2 (16 MiB, 3 passes: the PC id, player_id.cpp) instrumented in CI's Debug tsan build took ~1.3 s a part (WSL;
# 320 ms at -O2, 50 ms plain -O2), so every Host in the tsan job waited seconds before "hosting" and the host menu
# tests ran out of time on a loaded runner (fix-tsan-host-menu-0144). Our code around it stays instrumented.
# The Debug asan build has the same cost at -O0: optimized there too, its checks stay on.
if(COOP_TSAN)
  target_compile_options(monocypher PRIVATE -O2 -fno-sanitize=thread)
elseif(COOP_SANITIZE)
  target_compile_options(monocypher PRIVATE -O2)
endif()
