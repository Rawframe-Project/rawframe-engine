# Arm's ASTC encoder (astc-encoder), vendored at the exact revision
# docs/operations/dependencies.md records by tools/update_astcenc.sh. This
# file is ours; everything else in this directory is upstream's own,
# unchanged. Textures are encoded in cook tooling only, so no runtime closure
# links this.
#
# A cooked texture is the same bytes on every machine: the encoder is built
# with ISA invariance, which keeps its SIMD paths' results the scalar ones',
# without floating-point contraction, and the cook runs it on one thread.
# RAWFRAME_ASTCENC_ISA chooses the SIMD level, empty for this machine's
# baseline (SSE2 on x86-64, NEON on Arm64, none elsewhere); another level is
# for measuring that the bytes do not change with it.
set(RAWFRAME_ASTCENC_ISA "" CACHE STRING "astcenc's SIMD level: none, sse2, sse41, avx2 or neon; empty for the baseline")
set(rawframe_astcenc_isa "${RAWFRAME_ASTCENC_ISA}")
if(rawframe_astcenc_isa STREQUAL "")
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$" AND NOT EMSCRIPTEN)
        set(rawframe_astcenc_isa sse2)
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$" OR CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
        set(rawframe_astcenc_isa neon)
    else()
        set(rawframe_astcenc_isa none)
    endif()
endif()
file(GLOB rawframe_astcenc_sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/Source/astcenc_*.cpp)
add_library(rawframe_astcenc STATIC ${rawframe_astcenc_sources})
target_include_directories(rawframe_astcenc SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/Source)
set(rawframe_astcenc_levels ASTCENC_NEON=0 ASTCENC_SVE=0 ASTCENC_SSE=0 ASTCENC_AVX=0 ASTCENC_POPCNT=0 ASTCENC_F16C=0)
set(rawframe_astcenc_flags)
if(rawframe_astcenc_isa STREQUAL "sse2")
    set(rawframe_astcenc_levels ASTCENC_NEON=0 ASTCENC_SVE=0 ASTCENC_SSE=20 ASTCENC_AVX=0 ASTCENC_POPCNT=0 ASTCENC_F16C=0)
elseif(rawframe_astcenc_isa STREQUAL "sse41")
    set(rawframe_astcenc_levels ASTCENC_NEON=0 ASTCENC_SVE=0 ASTCENC_SSE=41 ASTCENC_AVX=0 ASTCENC_POPCNT=1 ASTCENC_F16C=0)
    set(rawframe_astcenc_flags -msse4.1 -mpopcnt)
elseif(rawframe_astcenc_isa STREQUAL "avx2")
    set(rawframe_astcenc_levels ASTCENC_NEON=0 ASTCENC_SVE=0 ASTCENC_SSE=41 ASTCENC_AVX=2 ASTCENC_POPCNT=1 ASTCENC_F16C=1)
    set(rawframe_astcenc_flags -mavx2 -mpopcnt -mf16c)
elseif(rawframe_astcenc_isa STREQUAL "neon")
    set(rawframe_astcenc_levels ASTCENC_NEON=1 ASTCENC_SVE=0 ASTCENC_SSE=0 ASTCENC_AVX=0 ASTCENC_POPCNT=0 ASTCENC_F16C=0)
elseif(NOT rawframe_astcenc_isa STREQUAL "none")
    message(FATAL_ERROR "RAWFRAME_ASTCENC_ISA must be empty, none, sse2, sse41, avx2 or neon")
endif()
target_compile_definitions(rawframe_astcenc PRIVATE ${rawframe_astcenc_levels} ASTCENC_ISA_INVARIANCE=1)
rawframe_gnu_options(rawframe_astcenc PRIVATE -ffp-contract=off -w ${rawframe_astcenc_flags})
if(MSVC AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    target_compile_options(rawframe_astcenc PRIVATE /fp:precise /fp:contract- /w)
endif()
set_target_properties(rawframe_astcenc PROPERTIES POSITION_INDEPENDENT_CODE ON)
