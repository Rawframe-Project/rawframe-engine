# Maul Anim, vendored at the exact revision docs/operations/dependencies.md
# records and built by its own CMake, unchanged: clips sampled, poses blended,
# limbs solved, springs and skins, in portable C with no dependencies. The
# animation and springs modules link it, and the linker takes of it what those
# call.
# Every backend gives the same bits. On x86-64 it is AVX2 with FMA, as Maul2D's
# and Maul3D's are (#1782), on arm64 NEON, which every one has, and on the web
# plain code until its builds have vector instructions (#1606).
set(MAUL_ANIM_SIMD auto CACHE STRING "" FORCE)
set(MAUL_ANIM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MAUL_ANIM_BUILD_BENCH OFF CACHE BOOL "" FORCE)
set(MAUL_ANIM_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/maul-anim" "${CMAKE_BINARY_DIR}/third_party/maul-anim" EXCLUDE_FROM_ALL)
