# Mesh import: glTF 2.0 sources cooked into the runtime's mesh.
# Import tooling only; no client or server closure may depend on it, and
# the parser it holds is trusted only with an author's own files.
rawframe_module(NAME mesh_import
    SOURCES src/import.cpp src/levels.cpp src/materials.cpp
    DEPS mesh material animation_import result base
)
target_link_libraries(rawframe_mesh_import PRIVATE rawframe_cgltf rawframe_meshoptimizer)

rawframe_module_tests(NAME mesh_import SOURCES tests/import_test.cpp)
rawframe_module_fuzz(NAME mesh_import TARGET import RUNS 20000 MAX_LEN 8192 SEEDS tests/seeds SOURCES tests/fuzz_import.cpp)
