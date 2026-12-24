# meshoptimizer's simplifier, vendored at the exact revision
# docs/operations/dependencies.md records by tools/update_meshoptimizer.sh.
# This file is ours; everything else in this directory is upstream's own,
# unchanged. Meshes are simplified in cook tooling only, so no runtime closure
# links this.
#
# It computes with sums, products, quotients and square roots alone, so with
# no contraction a cooked mesh is the same bytes on every machine.
add_library(rawframe_meshoptimizer STATIC ${CMAKE_CURRENT_SOURCE_DIR}/src/allocator.cpp
                                          ${CMAKE_CURRENT_SOURCE_DIR}/src/simplifier.cpp)
target_include_directories(rawframe_meshoptimizer SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
rawframe_gnu_options(rawframe_meshoptimizer PRIVATE -ffp-contract=off -w)
set_target_properties(rawframe_meshoptimizer PROPERTIES POSITION_INDEPENDENT_CODE ON)
