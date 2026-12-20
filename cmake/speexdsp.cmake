# SpeexDSP 1.2.1 (Jean-Marc Valin, Xiph.Org Foundation and others; BSD-3-Clause),
# fetched at a fixed commit and never copied into the tree. Only its acoustic
# echo canceller (MDF: mdf.c with its FFT, fftwrap.c + smallft.c) is built, in
# floating point, for the voice chat's echo cancel (coop/voice echo.cpp,
# design-voice-echo-cancel-0143). Its preprocessor, resampler and jitter
# buffer are not built.
include(FetchContent)

FetchContent_Declare(speexdsp
  GIT_REPOSITORY https://github.com/xiph/speexdsp.git
  GIT_TAG        1b28a0f61bc31162979e1f26f3981fc3637095c8 # SpeexDSP-1.2.1
  # Its build is autotools: this only fetches; the three files are built below.
  SOURCE_SUBDIR  no-cmake-here
)
FetchContent_MakeAvailable(speexdsp)

add_library(speexdsp_aec STATIC
  "${speexdsp_SOURCE_DIR}/libspeexdsp/mdf.c"
  "${speexdsp_SOURCE_DIR}/libspeexdsp/fftwrap.c"
  "${speexdsp_SOURCE_DIR}/libspeexdsp/smallft.c")
# speexdsp_config_types.h (ours: what its configure would write) first.
target_include_directories(speexdsp_aec SYSTEM PUBLIC "${CMAKE_CURRENT_LIST_DIR}/speexdsp"
                           "${speexdsp_SOURCE_DIR}/include")
target_include_directories(speexdsp_aec PRIVATE "${speexdsp_SOURCE_DIR}/libspeexdsp")
target_compile_definitions(speexdsp_aec PRIVATE FLOATING_POINT USE_SMALLFT EXPORT=)
set_target_properties(speexdsp_aec PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
  target_compile_options(speexdsp_aec PRIVATE /w)
else()
  target_compile_options(speexdsp_aec PRIVATE -w)
  find_library(SPEEXDSP_LIBM m)
  if(SPEEXDSP_LIBM)
    target_link_libraries(speexdsp_aec PRIVATE ${SPEEXDSP_LIBM})
  endif()
endif()
