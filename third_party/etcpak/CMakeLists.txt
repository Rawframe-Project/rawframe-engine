# etcpak's ETC2 and EAC compression, vendored at the exact revision
# docs/operations/dependencies.md records by tools/update_etcpak.sh. This file
# is ours; everything else in this directory is upstream's own, unchanged.
# Textures are encoded in cook tooling only, so no runtime closure links
# this.
#
# Built scalar on every machine: no SSE4.1 or AVX2 flags reach it, and Arm's
# NEON macro is taken away, so a cooked texture is the same bytes whatever the
# machine's SIMD.
add_library(rawframe_etcpak STATIC ${CMAKE_CURRENT_SOURCE_DIR}/ProcessRGB.cpp ${CMAKE_CURRENT_SOURCE_DIR}/Tables.cpp
                                   ${CMAKE_CURRENT_SOURCE_DIR}/Dither.cpp ${CMAKE_CURRENT_SOURCE_DIR}/Decode.cpp
                                   ${CMAKE_CURRENT_SOURCE_DIR}/bcdec.c)
target_include_directories(rawframe_etcpak SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
rawframe_gnu_options(rawframe_etcpak PRIVATE -ffp-contract=off -w -U__ARM_NEON -U__SSE4_1__ -U__AVX2__ -U__AVX__)
# Its Windows build includes <Windows.h>, whose min and max macros would
# take std::min and std::max.
if(WIN32)
    target_compile_definitions(rawframe_etcpak PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
set_target_properties(rawframe_etcpak PROPERTIES POSITION_INDEPENDENT_CODE ON)
