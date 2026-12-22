# Maul VFX, vendored at the exact revision docs/operations/dependencies.md
# records and built by its own CMake, unchanged: the simulation of particles,
# in portable C with no dependencies. Only the particles module links it;
# it draws nothing.
set(MAUL_VFX_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MAUL_VFX_BUILD_BENCH OFF CACHE BOOL "" FORCE)
set(MAUL_VFX_BUILD_SAMPLES OFF CACHE BOOL "" FORCE)
set(MAUL_VFX_INSTALL OFF CACHE BOOL "" FORCE)
set(MAUL_VFX_RHI OFF CACHE BOOL "" FORCE)
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/maul-vfx" "${CMAKE_BINARY_DIR}/third_party/maul-vfx" EXCLUDE_FROM_ALL)
