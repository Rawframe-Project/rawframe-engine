# The build tool: packaging's process entry over
# rawframe.build. No runtime closure contains it.
rawframe_host(NAME build_tool OUTPUT rawframe-build
    SOURCES src/main.cpp
    DEPS build install release signature content document result base
)
target_compile_definitions(rawframe_host_build_tool PRIVATE RAWFRAME_ENGINE_VERSION="${PROJECT_VERSION}")

if(RAWFRAME_BUILD_TESTS)
    # A bad argument is a usage error, not a crash.
    add_test(NAME build_usage COMMAND rawframe_host_build_tool)
    set_tests_properties(build_usage PROPERTIES WILL_FAIL TRUE)
    # The same tool as an engine to come has it, for the tests of a channel that
    # serves the folders of two engines (runners_updated).
    add_executable(rawframe_build_tool_to_come src/main.cpp)
    rawframe_windows_program(rawframe_build_tool_to_come)
    target_link_libraries(rawframe_build_tool_to_come PRIVATE rawframe_policy
        $<TARGET_PROPERTY:rawframe_host_build_tool,LINK_LIBRARIES>)
    target_compile_definitions(rawframe_build_tool_to_come PRIVATE RAWFRAME_ENGINE_VERSION="99.0.0")
endif()
