# Provider-neutral networking: the generation-1
# application wire protocol first. Knows nothing of the World.
rawframe_module(NAME network
    SOURCES src/admission.cpp src/close.cpp src/conditions.cpp src/session.cpp src/wire.cpp
    DEPS composition execution diagnostics result base
)

# Peers are held to one engine version (engineFingerprint).
set_source_files_properties(src/admission.cpp PROPERTIES
    COMPILE_DEFINITIONS "RAWFRAME_ENGINE_VERSION=\"${PROJECT_VERSION}\"")

rawframe_module_tests(NAME network SOURCES tests/admission_test.cpp tests/conditions_test.cpp tests/wire_test.cpp)
rawframe_module_fuzz(NAME network TARGET wire SOURCES tests/fuzz_wire.cpp)
