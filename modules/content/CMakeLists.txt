# Resources and verified content: typed identity,
# manifests, the catalog, and bytes read and verified before anyone sees
# them. Headless; no decoded assets, importers, or cookers here.
rawframe_module(NAME content
    SOURCES src/build_manifest.cpp src/catalog.cpp src/composition_record.cpp src/frame.cpp src/identity.cpp src/library.cpp src/manifest.cpp src/named_path.cpp src/product.cpp src/reads_ahead.cpp src/sidecar.cpp src/directory.cpp src/source.cpp src/store.cpp
    DEPS signature document execution result base
)
# Zstandard's decoder, for Build chunks, linked privately so no
# header above this module can include it.
target_link_libraries(rawframe_content PRIVATE rawframe_zstd_decompress)

rawframe_module_tests(NAME content SOURCES tests/catalog_test.cpp tests/store_test.cpp)
rawframe_module_fuzz(NAME content TARGET records RUNS 10000 SEEDS tests/seeds SOURCES tests/fuzz_content.cpp)
if(TARGET rawframe_content_tests)
    # The tests make Zstandard frames, good and bad, for a Build to hold,
    # and sign the Builds they make.
    target_link_libraries(rawframe_content_tests PRIVATE rawframe_zstd_compress openssl::crypto)
endif()
