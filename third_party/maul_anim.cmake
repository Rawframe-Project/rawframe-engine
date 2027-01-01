# Maul Anim, vendored at the exact revision docs/operations/dependencies.md
# records and built by its own CMake, unchanged: here the springs of hair, tails
# and skirts alone, in portable C with no dependencies. Only the springs module
# links it, and the linker takes of it what those call.
# Its plain backend, since the other on x86-64 is for AVX2, which no player is asked
# to have; a chain of joints is stepped one after the other anyhow.
set(MAUL_ANIM_SIMD scalar CACHE STRING "" FORCE)
set(MAUL_ANIM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MAUL_ANIM_BUILD_BENCH OFF CACHE BOOL "" FORCE)
set(MAUL_ANIM_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/maul-anim" "${CMAKE_BINARY_DIR}/third_party/maul-anim" EXCLUDE_FROM_ALL)
