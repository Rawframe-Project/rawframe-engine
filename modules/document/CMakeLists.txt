# Authored documents: the canonicalization profile, JSON read
# strictly and written one way, and a source file's line endings.
rawframe_module(NAME document
    SOURCES src/json.cpp src/record.cpp src/source_text.cpp
    DEPS result base
)

rawframe_module_tests(NAME document SOURCES tests/json_test.cpp tests/record_test.cpp tests/source_text_test.cpp)
rawframe_module_fuzz(NAME document TARGET json SOURCES tests/fuzz_json.cpp)
