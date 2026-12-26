# A Host driven from a window's frames, with the window's raw input lent
# as the player's devices: what a desktop client and a page run.
# Only where there are windows.
if(NOT TARGET rawframe_input_window)
    return()
endif()

rawframe_module(NAME window_host SOURCES src/window_host.cpp src/asides.cpp src/clipboard.cpp src/cursor.cpp src/icon.cpp
    DEPS host world_kest world_tooling view input_kest input_window input window ui texture composition execution result base)
rawframe_module_tests(NAME window_host SOURCES tests/window_host_test.cpp)
if(APPLE AND TEST window_host)
    # https://github.com/Rawframe-Project/rawframe-engine/issues/726
    set_tests_properties(window_host PROPERTIES LABELS quarantined)
endif()
