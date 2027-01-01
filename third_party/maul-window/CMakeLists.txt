cmake_minimum_required(VERSION 3.25)

# The library's identity. The family's CMake modules and tools read these.
set(MAUL_LIBRARY maul-window)
set(MAUL_API_PREFIX mwin)
set(MAUL_MACRO_PREFIX MWIN)
set(MAUL_TITLE "Maul Window")
set(MAUL_PREFIX MAUL_WINDOW)

# The oldest macOS the backend runs on, unless the build or
# the project including the library asks for another; the compiler then
# refuses a later API used without a check. A toolchain file says its
# own (the iOS simulator's, cmake/ios-simulator.cmake, iOS 15).
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET
   AND NOT CMAKE_TOOLCHAIN_FILE)
    if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
        set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0" CACHE STRING "The oldest iOS to run on")
    else()
        set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "The oldest macOS to run on")
    endif()
endif()

include(cmake/ReadVersion.cmake)
maul_read_version(${CMAKE_CURRENT_SOURCE_DIR}/include/maul-window/base.h MWIN MAUL_VERSION)
project(maul-window
    VERSION ${MAUL_VERSION}
    DESCRIPTION "Windows, input, gamepads and platform services"
    LANGUAGES C)

option(MAUL_WINDOW_BUILD_TESTS "Build the test suites" ${PROJECT_IS_TOP_LEVEL})
option(MAUL_WINDOW_BUILD_BENCH "Build the benchmarks" ${PROJECT_IS_TOP_LEVEL})
option(MAUL_WINDOW_BUILD_SAMPLES "Build the samples" ${PROJECT_IS_TOP_LEVEL})
option(MAUL_WINDOW_BUILD_SHARED "Build a shared library instead of a static one" OFF)
option(MAUL_WINDOW_INSTALL "Generate install rules" ${PROJECT_IS_TOP_LEVEL})
option(MAUL_WINDOW_WERROR "Treat compiler warnings as errors" OFF)
option(MAUL_WINDOW_SANITIZE "Instrument with AddressSanitizer and UBSan" OFF)
option(MAUL_WINDOW_TSAN "Instrument with ThreadSanitizer" OFF)
option(MAUL_WINDOW_COVERAGE "Instrument for gcov coverage" OFF)
option(MAUL_WINDOW_FUZZ "Build the libFuzzer targets (Clang, with the test backend)" OFF)
option(MAUL_WINDOW_TEST_BACKEND "Build the headless test backend (mwin_backendTest)" ${MAUL_WINDOW_BUILD_TESTS})
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(MAUL_WINDOW_LINUX ON)
else()
    set(MAUL_WINDOW_LINUX OFF)
endif()
option(MAUL_WINDOW_WAYLAND "Build the Wayland backend" ${MAUL_WINDOW_LINUX})
option(MAUL_WINDOW_X11 "Build the X11 backend" ${MAUL_WINDOW_LINUX})
option(MAUL_WINDOW_WIN32 "Build the Win32 backend" ${WIN32})
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set(MAUL_WINDOW_MACOS_DEFAULT ON)
else()
    set(MAUL_WINDOW_MACOS_DEFAULT OFF)
endif()
option(MAUL_WINDOW_MACOS "Build the macOS backend" ${MAUL_WINDOW_MACOS_DEFAULT})
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(MAUL_WINDOW_IOS_DEFAULT ON)
else()
    set(MAUL_WINDOW_IOS_DEFAULT OFF)
endif()
option(MAUL_WINDOW_IOS "Build the iOS backend" ${MAUL_WINDOW_IOS_DEFAULT})
if(CMAKE_SYSTEM_NAME STREQUAL "Android")
    set(MAUL_WINDOW_ANDROID_DEFAULT ON)
else()
    set(MAUL_WINDOW_ANDROID_DEFAULT OFF)
endif()
option(MAUL_WINDOW_ANDROID "Build the Android backend" ${MAUL_WINDOW_ANDROID_DEFAULT})
# The web: Emscripten's, or a plain WebAssembly toolchain's.
if(EMSCRIPTEN OR CMAKE_SYSTEM_NAME STREQUAL "WASI")
    set(MAUL_WINDOW_WEB_DEFAULT ON)
else()
    set(MAUL_WINDOW_WEB_DEFAULT OFF)
endif()
option(MAUL_WINDOW_WEB "Build the web backend" ${MAUL_WINDOW_WEB_DEFAULT})
option(MAUL_WINDOW_GAMEPAD "Build the gamepad component" ON)

# Maul Unicode validates every string that crosses the library: the
# installed package when there is one, otherwise the pinned release,
# built and installed along. It comes before the family modules below,
# whose copies then serve this project. The version is also in the cache,
# so a project that builds Maul Window from source (add_subdirectory or
# FetchContent) can read the one it is built and tested with.
set(MAUL_WINDOW_UNICODE_VERSION 1.3.1)
set(MAUL_WINDOW_UNICODE_VERSION ${MAUL_WINDOW_UNICODE_VERSION}
    CACHE INTERNAL "the Maul Unicode version Maul Window is built and tested with")
find_package(maul-unicode ${MAUL_WINDOW_UNICODE_VERSION} CONFIG QUIET)
if(NOT maul-unicode_FOUND)
    include(FetchContent)
    set(MAUL_UNICODE_INSTALL ${MAUL_WINDOW_INSTALL})
    if(MAUL_WINDOW_BUILD_SHARED)
        # Its static library goes into ours.
        set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    endif()
    FetchContent_Declare(maul-unicode
        GIT_REPOSITORY https://github.com/Rawframe-Project/maul-unicode.git
        GIT_TAG v${MAUL_WINDOW_UNICODE_VERSION}
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(maul-unicode)
endif()

# Every executable (tests, benchmarks, tools) lands in the top of the
# build tree, so scripts and CI find them in one place.
if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR})
endif()

include(GNUInstallDirs)
include(cmake/CompilerFlags.cmake)
include(cmake/Library.cmake)
include(cmake/Testing.cmake)

if(MAUL_WINDOW_BUILD_SHARED)
    set(MAUL_LIBRARY_KIND SHARED)
else()
    set(MAUL_LIBRARY_KIND STATIC)
endif()
add_library(maul-window ${MAUL_LIBRARY_KIND}
    src/allocator.c
    src/base.c
    src/clipboard.c
    src/clipboard_data.c
    src/context.c
    src/device_motion.c
    src/dialog.c
    src/drop.c
    src/edid.c
    src/file_list.c
    src/accessibility.c
    src/caption.c
    src/chrome.c
    src/icon.c
    src/cursor.c
    src/input.c
    src/key_reach.c
    src/message_box.c
    src/monitor.c
    src/native.c
    src/pad.c
    src/preedit_fit.c
    src/queue.c
    src/selection_reads.c
    src/services.c
    src/system.c
    src/text.c
    src/uri_list.c
    src/utf8.c
    src/window.c)
# Linux's message box runs zenity or kdialog, and its services xdg-open
# and the session bus (libdbus-1, opened at run time); posix_spawn is
# POSIX.
if(MAUL_WINDOW_WAYLAND OR MAUL_WINDOW_X11)
    set(MWIN_POSIX_SOURCES src/dbus_api.c src/linux_bus.c src/linux_dialog.c src/linux_inhibit.c
        src/linux_languages.c src/linux_locale.c src/linux_power.c src/linux_services.c
        src/linux_settings.c src/linux_time_zone.c src/linux_zenity.c src/posix_message_box.c)
    target_sources(maul-window PRIVATE ${MWIN_POSIX_SOURCES})
    set_source_files_properties(${MWIN_POSIX_SOURCES} PROPERTIES
        COMPILE_DEFINITIONS _POSIX_C_SOURCE=200809L)
endif()
if(MAUL_WINDOW_TEST_BACKEND)
    target_sources(maul-window PRIVATE src/backend_test.c src/backend_test_pads.c
        src/backend_test_services.c src/backend_test_text.c)
    target_compile_definitions(maul-window PRIVATE MAUL_WINDOW_TEST_BACKEND)
endif()
# The gamepad component: its functions, and the backends' gamepad code.
if(MAUL_WINDOW_GAMEPAD)
    target_sources(maul-window PRIVATE src/gamepad.c)
    target_compile_definitions(maul-window PRIVATE MAUL_WINDOW_GAMEPAD)
    # The pads a runtime lists and reads: Windows.Gaming.Input's and
    # GameController's (macOS and iOS), and a test's stand-in on every
    # platform.
    if(MAUL_WINDOW_WIN32 OR MAUL_WINDOW_MACOS OR MAUL_WINDOW_IOS OR MAUL_WINDOW_TEST_BACKEND)
        target_sources(maul-window PRIVATE src/pad_tracker.c)
    endif()
endif()
maul_configure_library(maul-window)
target_link_libraries(maul-window PRIVATE maul-unicode::maul-unicode)
if(NOT WIN32)
    target_link_libraries(maul-window PRIVATE m)
    set(MAUL_PKG_LIBS_PRIVATE "-lm")
endif()
if(MAUL_WINDOW_WAYLAND OR MAUL_WINDOW_X11)
    include(cmake/Xkb.cmake)
endif()
if(MAUL_WINDOW_WAYLAND)
    include(cmake/Wayland.cmake)
endif()
if(MAUL_WINDOW_X11)
    include(cmake/X11.cmake)
endif()
if(MAUL_WINDOW_WIN32)
    include(cmake/Win32.cmake)
endif()
if(MAUL_WINDOW_MACOS)
    include(cmake/MacOS.cmake)
endif()
if(MAUL_WINDOW_IOS)
    include(cmake/IOS.cmake)
endif()
if(MAUL_WINDOW_ANDROID)
    include(cmake/Android.cmake)
endif()
if(MAUL_WINDOW_WEB)
    include(cmake/Web.cmake)
endif()
# The installed package names the Maul Unicode version too, before it
# looks for it, so that a program reads it even when its own differs.
set(MAUL_PACKAGE_DEPENDENCIES
    "set(maul-window_UNICODE_VERSION ${MAUL_WINDOW_UNICODE_VERSION})
find_dependency(maul-unicode ${MAUL_WINDOW_UNICODE_VERSION})")
set(MAUL_PKG_REQUIRES_PRIVATE "maul-unicode >= ${MAUL_WINDOW_UNICODE_VERSION}")

if(MAUL_WINDOW_BUILD_TESTS)
    enable_testing()
    # The Linux backends' tests reach a display server of the build's own:
    # an Xvfb, and a headless weston with the Wayland backend, which the
    # display fixture starts before them and stops after
    # (tools/test_display.sh). The display number comes from the build
    # directory, so two build trees never share one; the stand-in
    # compositors put their sockets in the same runtime directory.
    #
    # A server that is not installed is a platform missing: the tests get
    # an empty DISPLAY or WAYLAND_DISPLAY in its place, and skip.
    if(MAUL_WINDOW_WAYLAND OR MAUL_WINDOW_X11)
        set(MWIN_TEST_RUNTIME ${PROJECT_BINARY_DIR}/rt)
        file(MAKE_DIRECTORY ${MWIN_TEST_RUNTIME})
        file(CHMOD ${MWIN_TEST_RUNTIME} DIRECTORY_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
        string(SHA1 hash ${PROJECT_BINARY_DIR})
        string(SUBSTRING ${hash} 0 3 hash)
        math(EXPR MWIN_TEST_DISPLAY "200 + 0x${hash} % 400")
        find_program(MWIN_XVFB Xvfb)
        find_program(MWIN_WESTON weston)
        set(MWIN_TEST_X11 "")
        set(MWIN_TEST_WAYLAND "")
        set(compositor "")
        if(MWIN_XVFB)
            set(MWIN_TEST_X11 :${MWIN_TEST_DISPLAY})
            if(MAUL_WINDOW_WAYLAND AND MWIN_WESTON)
                set(MWIN_TEST_WAYLAND wayland-mwin)
                set(compositor wayland)
            endif()
        endif()
        add_test(NAME display_start COMMAND ${PROJECT_SOURCE_DIR}/tools/test_display.sh start
                 ${MWIN_TEST_RUNTIME} ${MWIN_TEST_DISPLAY} ${compositor})
        add_test(NAME display_stop COMMAND ${PROJECT_SOURCE_DIR}/tools/test_display.sh stop
                 ${MWIN_TEST_RUNTIME})
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(display_start PROPERTIES FIXTURES_SETUP display SKIP_RETURN_CODE 77
                                                      LABELS integration)
        set_tests_properties(display_stop PROPERTIES FIXTURES_CLEANUP display LABELS integration)
        # The fixture signals only what it started, on a display of its own,
        # outside the range the build trees' displays come from.
        math(EXPR display ${MWIN_TEST_DISPLAY}+400)
        add_test(NAME display_fixture
                 COMMAND ${PROJECT_SOURCE_DIR}/test/test_display_fixture.sh
                         ${PROJECT_SOURCE_DIR}/tools/test_display.sh
                         ${PROJECT_BINARY_DIR}/rt-fixture ${display})
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(display_fixture PROPERTIES SKIP_RETURN_CODE 77 LABELS integration)
    endif()
    # mwin_display_tests(<tests>): tests that need the display fixture. Both
    # buses are named where none listens, so no test reaches the machine's
    # own; the tests that need a bus start one of their own.
    function(mwin_display_tests)
        set_property(TEST ${ARGN} APPEND PROPERTY FIXTURES_REQUIRED display)
        set_property(TEST ${ARGN} APPEND PROPERTY ENVIRONMENT DISPLAY=${MWIN_TEST_X11}
                     XDG_RUNTIME_DIR=${MWIN_TEST_RUNTIME} WAYLAND_DISPLAY=${MWIN_TEST_WAYLAND}
                     DBUS_SESSION_BUS_ADDRESS=unix:path=${MWIN_TEST_RUNTIME}/no-bus
                     DBUS_SYSTEM_BUS_ADDRESS=unix:path=${MWIN_TEST_RUNTIME}/no-bus)
        set_property(TEST ${ARGN} APPEND PROPERTY LABELS integration)
    endfunction()
    # mwin_integration_tests(<tests>): tests that drive a real window
    # system, device, simulator or browser. They stay out of the
    # changed-files check (tools/check.sh changed).
    function(mwin_integration_tests)
        set_property(TEST ${ARGN} APPEND PROPERTY LABELS integration)
    endfunction()
    maul_add_test(base)
    # The touches ios_touch takes from its taps, checked on every platform.
    maul_add_test(tap_touches)
    # A program reads the Maul Unicode version from an installed package
    # and from a Maul Window it builds from source. Run where the build can
    # run CMake itself: not when cross-compiling.
    if(MAUL_WINDOW_INSTALL AND NOT CMAKE_CROSSCOMPILING)
        add_test(NAME unicode_version
                 COMMAND ${CMAKE_COMMAND} -DSOURCE=${PROJECT_SOURCE_DIR}
                         -DBINARY=${PROJECT_BINARY_DIR}
                         -DEXPECTED=${MAUL_WINDOW_UNICODE_VERSION}
                         -DGENERATOR=${CMAKE_GENERATOR} -DTOOLSET=${CMAKE_GENERATOR_TOOLSET}
                         -DPLATFORM=${CMAKE_GENERATOR_PLATFORM} -DCOMPILER=${CMAKE_C_COMPILER}
                         -DCONFIG=$<CONFIG>
                         -P ${PROJECT_SOURCE_DIR}/test/test_unicode_version.cmake)
        set_tests_properties(unicode_version PROPERTIES LABELS package)
    endif()
    # The guide's opening program, built only, since it waits for its user
    # to close the window.
    maul_add_test(guide_hello MANUAL)
    if(MAUL_WINDOW_TEST_BACKEND)
        maul_add_test(window)
        maul_add_test(input)
        maul_add_test(lifecycle)
        # Calls from inside the allocator; with the gamepad component, a
        # gamepad's setter among them.
        maul_add_test(busy)
        if(TARGET test_busy AND MAUL_WINDOW_GAMEPAD)
            target_compile_definitions(test_busy PRIVATE MWIN_TEST_GAMEPAD)
        endif()
        # Getters called from the free hook while a payload is replaced.
        maul_add_test(free_hook)
        # What a failed call leaves in its outputs; with the gamepad
        # component, the gamepad's calls among them.
        maul_add_test(outputs)
        if(TARGET test_outputs AND MAUL_WINDOW_GAMEPAD)
            target_compile_definitions(test_outputs PRIVATE MWIN_TEST_GAMEPAD)
        endif()
        # Kinds below their range; with the gamepad component, a test
        # gamepad's button and axis among them.
        maul_add_test(kinds)
        if(TARGET test_kinds AND MAUL_WINDOW_GAMEPAD)
            target_compile_definitions(test_kinds PRIVATE MWIN_TEST_GAMEPAD)
        endif()
        maul_add_test(monitor)
        maul_add_test(system)
        maul_add_test(device_motion)
        maul_add_test(ime)
        maul_add_test(properties)
        maul_add_test(clipboard)
        maul_add_test(clipboard_data)
        maul_add_test(drop)
        maul_add_test(services)
        maul_add_test(dialog)
        # The Wayland frame's caption, as plain pixels.
        maul_add_test(caption WHITEBOX)
        maul_add_test(icon WHITEBOX)
        maul_add_test(cursor WHITEBOX)
        # Destroys read back from the free hook; the cursor through its
        # slot, which no public getter reads.
        maul_add_test(destroy_hook WHITEBOX)
        # A run's teardown read back from the free hook, the cursor
        # through its slot.
        maul_add_test(teardown_hook WHITEBOX)
        maul_add_test(owned)
        maul_add_test(chrome WHITEBOX)
        maul_add_test(accessibility WHITEBOX)
        maul_add_test(key_reach WHITEBOX)
    maul_add_test(edid WHITEBOX)
        maul_add_test(text WHITEBOX)
        if(TARGET test_text)
            # utf8.h names Maul Unicode's units of text.
            target_link_libraries(test_text PRIVATE maul-unicode::maul-unicode)
        endif()
        maul_add_test(file_list WHITEBOX)
        maul_add_test(selection WHITEBOX)
        # Android's pointers as records, on every platform: elsewhere the test
        # builds the backend's translator itself.
        maul_add_test(android_motion WHITEBOX)
        if(TARGET test_android_motion AND NOT MAUL_WINDOW_ANDROID)
            target_sources(test_android_motion PRIVATE ${PROJECT_SOURCE_DIR}/src/android_motion.c)
        endif()
        # The names of Android's document copies, on every platform.
        maul_add_test(android_name WHITEBOX)
        if(TARGET test_android_name AND NOT MAUL_WINDOW_ANDROID)
            target_sources(test_android_name PRIVATE ${PROJECT_SOURCE_DIR}/src/android_name.c)
            target_link_libraries(test_android_name PRIVATE maul-unicode::maul-unicode)
        endif()
        # The input scope each purpose sets on Windows, on every platform.
        maul_add_test(win32_scope WHITEBOX)
        if(TARGET test_win32_scope AND NOT MAUL_WINDOW_WIN32)
            target_sources(test_win32_scope PRIVATE ${PROJECT_SOURCE_DIR}/src/win32_scope.c)
        endif()
        # Windows' languages handed to the context, on every platform.
        maul_add_test(win32_locales WHITEBOX)
        if(TARGET test_win32_locales AND NOT MAUL_WINDOW_WIN32)
            target_sources(test_win32_locales PRIVATE ${PROJECT_SOURCE_DIR}/src/win32_locales.c)
            target_link_libraries(test_win32_locales PRIVATE maul-unicode::maul-unicode)
        endif()
        if(MAUL_WINDOW_GAMEPAD)
            maul_add_test(gamepad)
            # The runtime pads' tracking against a stand-in runtime.
            maul_add_test(pad_tracker WHITEBOX)
            # Android's gamepad layouts as records, on every platform.
            maul_add_test(android_pad_map WHITEBOX)
            if(TARGET test_android_pad_map AND NOT MAUL_WINDOW_ANDROID)
                target_sources(test_android_pad_map PRIVATE
                    ${PROJECT_SOURCE_DIR}/src/android_pad_map.c)
            endif()
        endif()
    endif()
    if(MAUL_WINDOW_WAYLAND)
        # Against the display fixture's weston.
        maul_add_test(wayland POSIX)
        target_compile_definitions(test_wayland PRIVATE _POSIX_C_SOURCE=200809L)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(wayland PROPERTIES SKIP_RETURN_CODE 77)
        mwin_display_tests(wayland)
        mwin_add_wayland_server_test(wayland_input)
        mwin_add_wayland_server_test(wayland_clipboard)
        mwin_add_wayland_server_test(wayland_clipboard_data)
        mwin_add_wayland_server_test(wayland_drop)
        mwin_add_wayland_server_test(wayland_services)
        mwin_add_wayland_server_test(wayland_icon)
        mwin_add_wayland_server_test(wayland_owned)
        mwin_add_wayland_server_test(wayland_pen)
        mwin_add_wayland_server_test(wayland_chrome)
        mwin_add_wayland_server_test(wayland_focus)
        mwin_add_wayland_server_test(wayland_monitor)
        mwin_add_wayland_server_test(wayland_monitor_facts)
        mwin_add_wayland_server_test(wayland_states)
        # Requests of two windows in any order, against a late shell.
        mwin_add_wayland_server_test(wayland_order)
        mwin_add_wayland_server_test(wayland_text)
        mwin_add_wayland_server_test(wayland_seat)
        mwin_add_wayland_server_test(wayland_theme)
        mwin_add_wayland_server_test(wayland_frame)
        # The pipes other clients write into, read against their limits.
        maul_add_test(wayland_pipe WHITEBOX POSIX)
        if(TARGET test_wayland_pipe)
            target_compile_definitions(test_wayland_pipe PRIVATE _POSIX_C_SOURCE=200809L)
        endif()
    endif()
    if(MAUL_WINDOW_X11)
        # Against the display fixture's Xvfb.
        maul_add_test(x11 POSIX)
        target_compile_definitions(test_x11 PRIVATE _POSIX_C_SOURCE=200809L)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(x11 PROPERTIES SKIP_RETURN_CODE 77)
        # Drives the X server through XTEST, which the test links.
        pkg_check_modules(MWIN_TEST_XCB REQUIRED IMPORTED_TARGET xcb xcb-xtest xcb-xfixes
                          xcb-xinput)
        maul_add_test(x11_input POSIX)
        target_compile_definitions(test_x11_input PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_input PRIVATE PkgConfig::MWIN_TEST_XCB)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(x11_input PROPERTIES SKIP_RETURN_CODE 77)
        # The library's own message box, answered by the test's own
        # connection where neither zenity nor kdialog is on PATH.
        maul_add_test(x11_message_box POSIX)
        target_compile_definitions(test_x11_message_box PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_message_box PRIVATE PkgConfig::MWIN_TEST_XCB)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(x11_message_box PROPERTIES SKIP_RETURN_CODE 77)
        # Another client of the test's own connection shares CLIPBOARD.
        maul_add_test(x11_clipboard POSIX)
        target_compile_definitions(test_x11_clipboard PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_clipboard PRIVATE PkgConfig::MWIN_TEST_XCB)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(x11_clipboard PROPERTIES SKIP_RETURN_CODE 77)
        # Its data and PRIMARY likewise.
        maul_add_test(x11_clipboard_data POSIX)
        target_compile_definitions(test_x11_clipboard_data PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_clipboard_data PRIVATE PkgConfig::MWIN_TEST_XCB)
        # Window icons read back by the test's own connection.
        maul_add_test(x11_icon POSIX)
        target_compile_definitions(test_x11_icon PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_icon PRIVATE PkgConfig::MWIN_TEST_XCB)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(x11_icon PROPERTIES SKIP_RETURN_CODE 77)
        # A drag source of the test's own connection, by XDND.
        maul_add_test(x11_drop POSIX)
        target_compile_definitions(test_x11_drop PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_drop PRIVATE PkgConfig::MWIN_TEST_XCB)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(x11_drop PROPERTIES SKIP_RETURN_CODE 77)
        # Reads at the edges of the clipboard's limit.
        maul_add_test(x11_clipboard_limits POSIX)
        target_compile_definitions(test_x11_clipboard_limits PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_clipboard_limits PRIVATE PkgConfig::MWIN_TEST_XCB)
        # Readers of large texts, more than are served at once.
        maul_add_test(x11_clipboard_readers POSIX)
        target_compile_definitions(test_x11_clipboard_readers PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_clipboard_readers PRIVATE PkgConfig::MWIN_TEST_XCB)
        # Window manager hints and states read back and set.
        maul_add_test(x11_hints POSIX)
        target_compile_definitions(test_x11_hints PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_hints PRIVATE PkgConfig::MWIN_TEST_XCB)
        # The mode of a hidden window, given by a window manager on an Xvfb
        # the test starts for itself.
        maul_add_test(x11_hidden_mode POSIX)
        target_compile_definitions(test_x11_hidden_mode PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_hidden_mode PRIVATE PkgConfig::MWIN_TEST_XCB)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(x11_hidden_mode PROPERTIES SKIP_RETURN_CODE 77)
        mwin_integration_tests(x11_hidden_mode)
        # Every pair of what such a window is asked in one frame.
        maul_add_test(x11_asks POSIX)
        target_compile_definitions(test_x11_asks PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_asks PRIVATE PkgConfig::MWIN_TEST_XCB)
        # The backend's list of what it asks a window manager for, x11_ask.h.
        target_include_directories(test_x11_asks PRIVATE ${PROJECT_SOURCE_DIR}/src)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(x11_asks PROPERTIES SKIP_RETURN_CODE 77)
        mwin_integration_tests(x11_asks)
        # Requests of two windows in any order, against a late window manager.
        maul_add_test(x11_order POSIX)
        target_compile_definitions(test_x11_order PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_order PRIVATE PkgConfig::MWIN_TEST_XCB)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(x11_order PROPERTIES SKIP_RETURN_CODE 77)
        mwin_integration_tests(x11_order)
        # What a window manager is late with, step by step.
        maul_add_test(x11_late POSIX)
        target_compile_definitions(test_x11_late PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_late PRIVATE PkgConfig::MWIN_TEST_XCB)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(x11_late PROPERTIES SKIP_RETURN_CODE 77)
        mwin_integration_tests(x11_late)
        # A window hidden in or out of a mode comes back where it was.
        maul_add_test(x11_place POSIX)
        target_compile_definitions(test_x11_place PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_place PRIVATE PkgConfig::MWIN_TEST_XCB)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(x11_place PROPERTIES SKIP_RETURN_CODE 77)
        mwin_integration_tests(x11_place)
        # Occlusion by a window of the test's own connection.
        maul_add_test(x11_visibility POSIX)
        target_compile_definitions(test_x11_visibility PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_visibility PRIVATE PkgConfig::MWIN_TEST_XCB)
        # Owned windows and popups read back by the test's own connection.
        maul_add_test(x11_owned POSIX)
        target_compile_definitions(test_x11_owned PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_owned PRIVATE PkgConfig::MWIN_TEST_XCB)
        # Custom chrome driven through XTEST, read back from the root window.
        maul_add_test(x11_chrome POSIX)
        target_compile_definitions(test_x11_chrome PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_chrome PRIVATE PkgConfig::MWIN_TEST_XCB)
        # Monitors set and deleted through RandR by the test's own connection.
        pkg_check_modules(MWIN_TEST_RANDR REQUIRED IMPORTED_TARGET xcb xcb-randr)
        maul_add_test(x11_monitor POSIX)
        target_compile_definitions(test_x11_monitor PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_monitor PRIVATE PkgConfig::MWIN_TEST_RANDR)
        # The facts an output's properties give.
        maul_add_test(x11_monitor_facts POSIX)
        target_compile_definitions(test_x11_monitor_facts PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_monitor_facts PRIVATE PkgConfig::MWIN_TEST_RANDR m)
        # Fullscreen on a RandR monitor, against a stand-in window manager.
        maul_add_test(x11_fullscreen POSIX)
        target_compile_definitions(test_x11_fullscreen PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_fullscreen PRIVATE PkgConfig::MWIN_TEST_RANDR)
        # The wheel movement of scroll valuators.
        maul_add_test(x11_scroll WHITEBOX)
        # Which devices are pens, and the records their events make.
        maul_add_test(x11_pen WHITEBOX)
        # Which devices are touch screens, and the records their touches
        # make.
        maul_add_test(x11_touch WHITEBOX)
        # The scale of Xft.dpi.
        maul_add_test(x11_resources WHITEBOX)
        # The X server's replies and events read within their bytes, on
        # replies built by hand and libxcb's accessors, with no server.
        # A shared build makes no white-box test.
        maul_add_test(x11_reply WHITEBOX)
        if(TARGET test_x11_reply)
            target_include_directories(test_x11_reply SYSTEM PRIVATE ${MWIN_XCB_INCLUDE_DIRS})
            # hygiene: exit 77 is a machine without the XCB libraries, which CI's image has
            set_tests_properties(x11_reply PROPERTIES SKIP_RETURN_CODE 77)
        endif()
        # The tests that move the X server's focus or pointer, own its
        # selections or cover others' windows take turns.
        set_tests_properties(x11 x11_input x11_clipboard x11_clipboard_data
                             x11_clipboard_limits x11_clipboard_readers x11_hints x11_icon
                             x11_drop x11_owned x11_chrome x11_monitor x11_monitor_facts
                             x11_fullscreen x11_visibility PROPERTIES
                             # hygiene: exit 77 is a missing platform, and CI fails any skipped test
                             SKIP_RETURN_CODE 77
                             RESOURCE_LOCK x11-focus)
        mwin_display_tests(x11 x11_input x11_message_box x11_clipboard x11_clipboard_data
                           x11_clipboard_limits x11_clipboard_readers x11_hints x11_icon x11_drop
                           x11_owned x11_chrome x11_monitor x11_monitor_facts x11_fullscreen
                           x11_visibility)
    endif()
    if(MAUL_WINDOW_WAYLAND OR MAUL_WINDOW_X11)
        # Stand-ins for zenity and kdialog on PATH.
        maul_add_test(message_box POSIX)
        target_compile_definitions(test_message_box PRIVATE _POSIX_C_SOURCE=200809L)
        # Linux input event codes as key codes.
        maul_add_test(evdev WHITEBOX)
        # The text a key types, against libxkbcommon's own answer, which
        # the test links.
        pkg_check_modules(MWIN_TEST_XKB REQUIRED IMPORTED_TARGET xkbcommon)
        maul_add_test(xkb_keyboard WHITEBOX)
        if(TARGET test_xkb_keyboard)
            target_link_libraries(test_xkb_keyboard PRIVATE PkgConfig::MWIN_TEST_XKB)
            # hygiene: exit 77 is a missing platform, and CI fails any skipped test
            set_tests_properties(xkb_keyboard PROPERTIES SKIP_RETURN_CODE 77)
        endif()
        # A gamepad's battery from a sysfs tree of the test's own.
        if(MAUL_WINDOW_GAMEPAD)
            maul_add_test(linux_battery WHITEBOX)
            if(TARGET test_linux_battery)
                target_compile_definitions(test_linux_battery PRIVATE _POSIX_C_SOURCE=200809L)
            endif()
        endif()
        # The preferred locales the environment names.
        maul_add_test(linux_locale WHITEBOX)
        if(TARGET test_linux_locale)
            target_compile_definitions(test_linux_locale PRIVATE _POSIX_C_SOURCE=200809L)
        endif()
        # The time zone from TZ and a folder of the test's own in place of
        # /etc, watched.
        maul_add_test(linux_time_zone WHITEBOX POSIX)
        if(TARGET test_linux_time_zone)
            target_compile_definitions(test_linux_time_zone PRIVATE _POSIX_C_SOURCE=200809L)
        endif()
    endif()
    if(MAUL_WINDOW_X11)
        # xdg-open on PATH and a session bus of the test's own; X11, and
        # Wayland where there is a compositor too.
        maul_add_test(linux_services POSIX)
        target_compile_definitions(test_linux_services PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_linux_services PRIVATE ${CMAKE_DL_LIBS})
        # Keeping awake over a session bus of the test's own.
        maul_add_test(linux_awake POSIX)
        target_compile_definitions(test_linux_awake PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_linux_awake PRIVATE ${CMAKE_DL_LIBS})
        # File dialogs through a portal of the test's own, and zenity.
        maul_add_test(linux_dialog POSIX)
        target_compile_definitions(test_linux_dialog PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_linux_dialog PRIVATE ${CMAKE_DL_LIBS})
        # The bus's pump over a session bus of the test's own, no display.
        maul_add_test(linux_bus WHITEBOX POSIX)
        if(TARGET test_linux_bus)
            target_compile_definitions(test_linux_bus PRIVATE _POSIX_C_SOURCE=200809L)
            target_link_libraries(test_linux_bus PRIVATE ${CMAKE_DL_LIBS})
            # hygiene: exit 77 is a missing platform, and CI fails any skipped test
            set_tests_properties(linux_bus PROPERTIES SKIP_RETURN_CODE 77)
            if(MAUL_WINDOW_TSAN)
                set_property(TEST linux_bus APPEND PROPERTY
                    ENVIRONMENT "TSAN_OPTIONS=suppressions=${PROJECT_SOURCE_DIR}/test/tsan.supp")
            endif()
        endif()
        # The desktop's look and motion through a portal of the test's own.
        maul_add_test(linux_settings POSIX)
        target_compile_definitions(test_linux_settings PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_linux_settings PRIVATE ${CMAKE_DL_LIBS})
        # The power through a portal and UPower of the test's own.
        maul_add_test(linux_power POSIX)
        target_compile_definitions(test_linux_power PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_linux_power PRIVATE ${CMAKE_DL_LIBS})
        # The desktop's languages through AccountsService of the test's own
        # and a configuration folder of its own.
        maul_add_test(linux_languages POSIX)
        target_compile_definitions(test_linux_languages PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_linux_languages PRIVATE ${CMAKE_DL_LIBS})
        # Input methods through Fcitx 5 and IBus of the test's own.
        maul_add_test(x11_ime POSIX)
        target_compile_definitions(test_x11_ime PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_x11_ime PRIVATE ${CMAKE_DL_LIBS} PkgConfig::MWIN_TEST_XCB)
        set(MWIN_BUS_TESTS linux_services linux_awake linux_dialog linux_settings linux_power
            linux_languages x11_ime)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(${MWIN_BUS_TESTS} PROPERTIES SKIP_RETURN_CODE 77)
        mwin_display_tests(${MWIN_BUS_TESTS})
        # It moves the X server's focus, as the X11 tests do.
        set_tests_properties(x11_ime PROPERTIES RESOURCE_LOCK x11-focus)
        if(MAUL_WINDOW_TSAN)
            set_property(TEST ${MWIN_BUS_TESTS} APPEND PROPERTY
                ENVIRONMENT "TSAN_OPTIONS=suppressions=${PROJECT_SOURCE_DIR}/test/tsan.supp")
        endif()
    endif()
    if((MAUL_WINDOW_WAYLAND OR MAUL_WINDOW_X11) AND MAUL_WINDOW_GAMEPAD)
        # Numbered controls through their mapping.
        maul_add_test(pad_map WHITEBOX)
        # Windows' HID gamepads' numbering and reports, as plain values.
        maul_add_test(hid_controls WHITEBOX)
        if(TARGET test_hid_controls)
            target_sources(test_hid_controls PRIVATE ${PROJECT_SOURCE_DIR}/src/hid_controls.c)
        endif()
        # A motion device's identity, factors, reports and times, as plain
        # values.
        maul_add_test(linux_motion_events WHITEBOX)
        # An evdev reader's steps after the kernel drops events, as plain
        # values.
        maul_add_test(linux_evdev_drop WHITEBOX)
        # Makes virtual gamepads through /dev/uinput, labeled uinput: a
        # container without the device leaves them out.
        maul_add_test(linux_gamepad POSIX)
        target_compile_definitions(test_linux_gamepad PRIVATE _GNU_SOURCE)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(linux_gamepad PROPERTIES SKIP_RETURN_CODE 77 RESOURCE_LOCK uinput)
        # Which devices become gamepads, how they are read, rumble refused
        # and the gamepad limit, through /dev/uinput too.
        maul_add_test(linux_pad_devices POSIX)
        target_compile_definitions(test_linux_pad_devices PRIVATE _GNU_SOURCE)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(linux_pad_devices PROPERTIES SKIP_RETURN_CODE 77 RESOURCE_LOCK uinput)
        set(pads linux_gamepad linux_pad_devices)
        # Where both backends are built, the X11 one too, Wayland's
        # display hidden; the pads of one run would be the other's.
        if(MAUL_WINDOW_WAYLAND AND MAUL_WINDOW_X11)
            add_test(NAME linux_gamepad_x11 COMMAND test_linux_gamepad)
            # hygiene: exit 77 is a missing platform, and CI fails any skipped test
            set_tests_properties(linux_gamepad_x11 PROPERTIES SKIP_RETURN_CODE 77
                                 ENVIRONMENT_MODIFICATION "WAYLAND_DISPLAY=unset:"
                                 LABELS linux_gamepad RESOURCE_LOCK uinput)
            list(APPEND pads linux_gamepad_x11)
        endif()
        mwin_display_tests(${pads})
        set_property(TEST ${pads} APPEND PROPERTY LABELS uinput)
    endif()
    if(MAUL_WINDOW_WEB)
        # Runs in headless Chrome through puppeteer, which the runner
        # finds through MWIN_NODE_MODULES: skipped without it. Without
        # Emscripten a test is a reactor whose main the runner calls, with
        # its imports beside it.
        function(mwin_add_web_test name)
            maul_add_test(${name} MANUAL WHITEBOX)
            add_test(NAME ${name} COMMAND node ${PROJECT_SOURCE_DIR}/test/web_runner.cjs
                     $<TARGET_FILE:test_${name}>)
            # hygiene: exit 77 is a missing platform, and CI fails any skipped test
            set_tests_properties(${name} PROPERTIES SKIP_RETURN_CODE 77 LABELS "${name};integration")
            if(NOT EMSCRIPTEN)
                target_link_options(test_${name} PRIVATE -mexec-model=reactor -Wl,--stack-first -Wl,--export-table
                                    -Wl,--export=main)
                mwin_web_glue(test_${name}_glue ${PROJECT_BINARY_DIR}/test_${name}.mjs test/test_${name}.c)
                add_dependencies(test_${name} test_${name}_glue)
            endif()
        endfunction()
        mwin_add_web_test(web)
        mwin_add_web_test(web_input)
        mwin_add_web_test(web_host)
        mwin_add_web_test(web_ime)
        mwin_add_web_test(web_lifecycle)
        if(MAUL_WINDOW_GAMEPAD)
            mwin_add_web_test(web_gamepad)
        endif()
        mwin_add_web_test(web_clipboard)
        mwin_add_web_test(web_services)
        mwin_add_web_test(web_drop)
        mwin_add_web_test(web_locales)
        mwin_add_web_test(web_time_zone)
        mwin_add_web_test(web_power)
        mwin_add_web_test(web_records)
        mwin_add_web_test(web_device_motion)
    endif()
    if(MAUL_WINDOW_MACOS)
        # Needs the session's window server, which CI's macOS runners have.
        maul_add_test(macos)
        if(MAUL_WINDOW_GAMEPAD)
            maul_add_test(macos_gamepad)
        endif()
        maul_add_test(macos_services)
        target_link_libraries(test_macos_services PRIVATE "-framework CoreFoundation"
                              "-framework IOKit")
        # Objective-C, to make the NSEvents AppKit would deliver and call
        # the view as an input method would.
        foreach(name macos_input macos_ime macos_pen macos_drop macos_dialog macos_system
                     macos_owned macos_chrome macos_access macos_occlusion macos_frames)
            add_executable(test_${name} test/test_${name}.m)
            target_link_libraries(test_${name} PRIVATE maul-window "-framework AppKit"
                                  "-framework Carbon" "-framework UniformTypeIdentifiers")
            maul_apply_flags(test_${name})
            set_target_properties(test_${name} PROPERTIES OBJC_STANDARD 23
                                  OBJC_STANDARD_REQUIRED ON OBJC_EXTENSIONS OFF)
            target_compile_options(test_${name} PRIVATE -fno-objc-arc)
            add_test(NAME ${name} COMMAND test_${name})
            set_tests_properties(${name} PROPERTIES LABELS ${name})
        endforeach()
        target_link_libraries(test_macos_occlusion PRIVATE "-framework IOKit")
        set(MWIN_MACOS_TESTS macos macos_input macos_ime macos_pen macos_services macos_drop
            macos_dialog macos_system macos_owned macos_chrome macos_access macos_occlusion
            macos_frames)
        if(MAUL_WINDOW_GAMEPAD)
            list(APPEND MWIN_MACOS_TESTS macos_gamepad)
        endif()
        set_tests_properties(${MWIN_MACOS_TESTS} PROPERTIES TIMEOUT 60)
        mwin_integration_tests(${MWIN_MACOS_TESTS})
    endif()
    if(MAUL_WINDOW_ANDROID AND DEFINED ENV{ANDROID_HOME})
        # Applications in the emulator, built by tools/build_android_app.sh
        # without Gradle and run by tools/run_android_app.sh.
        set(MWIN_ANDROID_TESTS android android_input android_cursor android_ime android_ime_purpose
            android_keyboard android_pad android_services android_clipboard android_dialog android_drop
            android_system android_access android_pad_ds4 android_touch android_config)
        # The one application that declares configChanges, as a program
        # may: a turn, the night mode and the font scale come to the
        # library's onConfigurationChanged instead of a new activity.
        set(MWIN_ANDROID_CHANGES_android_config
            "orientation|screenSize|screenLayout|smallestScreenSize|uiMode|fontScale")
        foreach(name ${MWIN_ANDROID_TESTS})
            set(package maul.window.tests.${name})
            add_library(test_${name} SHARED test/test_${name}.c)
            target_link_libraries(test_${name} PRIVATE maul-window android)
            target_compile_definitions(test_${name} PRIVATE MWIN_TEST_PACKAGE="${package}")
            maul_apply_flags(test_${name})
            file(GLOB_RECURSE MWIN_JAVA_SOURCES ${PROJECT_SOURCE_DIR}/java/*.java
                 ${PROJECT_SOURCE_DIR}/test/android/java/*.java
                 ${PROJECT_SOURCE_DIR}/test/android/res/*.xml)
            add_custom_command(OUTPUT ${PROJECT_BINARY_DIR}/test_${name}.apk
                COMMAND ${CMAKE_COMMAND} -E env ANDROID_HOME=$ENV{ANDROID_HOME}
                        ${PROJECT_SOURCE_DIR}/tools/build_android_app.sh
                        ${PROJECT_BINARY_DIR}/test_${name}.apk $<TARGET_FILE:test_${name}>
                        ${package} ${ANDROID_ABI} ${MWIN_ANDROID_CHANGES_${name}}
                DEPENDS test_${name} ${MWIN_JAVA_SOURCES}
                        ${PROJECT_SOURCE_DIR}/test/android/AndroidManifest.xml
                        ${PROJECT_SOURCE_DIR}/java/proguard-rules.pro
                        ${PROJECT_SOURCE_DIR}/test/android/proguard-rules.pro
                        ${PROJECT_SOURCE_DIR}/tools/build_android_app.sh
                VERBATIM)
            add_custom_target(test_${name}_apk ALL DEPENDS ${PROJECT_BINARY_DIR}/test_${name}.apk)
            # A failed run's whole log goes beside ctest's own, which CI
            # keeps when the job fails.
            add_test(NAME ${name} COMMAND ${PROJECT_SOURCE_DIR}/tools/run_android_app.sh
                     ${PROJECT_BINARY_DIR}/test_${name}.apk ${package}
                     ${PROJECT_BINARY_DIR}/Testing/Temporary/logcat-${name}.txt)
            set_tests_properties(${name} PROPERTIES TIMEOUT 240 RESOURCE_LOCK emulator
                                 LABELS "${name};integration")
        endforeach()
        # Intermittent in the Android 15 emulator: an explored finger not
        # heard (issue #230).
        maul_quarantine(android_access)
        # Intermittent in the Android 15 emulator: every clipboard write and
        # read failing for a whole run (issue #256).
        maul_quarantine(android_clipboard)
    endif()
    if(MAUL_WINDOW_IOS)
        # Applications in the simulator, run by tools/run_ios_app.sh; ios_input,
        # ios_keys and ios_ime hand the view touches, recognizers, presses, text
        # and compositions as UIKit would; ios_touch has idb touch the window
        # through the system. ios_scenes needs an iPad, where CI runs it.
        set(MWIN_IOS_TESTS ios ios_input ios_keys ios_ime ios_services ios_drop ios_dialog
            ios_system ios_touch ios_scenes)
        if(MAUL_WINDOW_GAMEPAD)
            list(APPEND MWIN_IOS_TESTS ios_gamepad)
        endif()
        foreach(name ${MWIN_IOS_TESTS})
            string(REPLACE "_" "-" bundle ${name})
            add_executable(test_${name} MACOSX_BUNDLE test/test_${name}.m)
            target_link_libraries(test_${name} PRIVATE maul-window "-framework UIKit")
            maul_apply_flags(test_${name})
            set_target_properties(test_${name} PROPERTIES OBJC_STANDARD 23
                OBJC_STANDARD_REQUIRED ON OBJC_EXTENSIONS OFF
                MACOSX_BUNDLE_INFO_PLIST ${PROJECT_SOURCE_DIR}/test/ios/Info.plist.in
                MACOSX_BUNDLE_GUI_IDENTIFIER org.maul.window.test.${bundle}
                MACOSX_BUNDLE_BUNDLE_NAME test_${name}
                MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
                MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION})
            target_compile_options(test_${name} PRIVATE -fno-objc-arc)
            add_test(NAME ${name} COMMAND ${PROJECT_SOURCE_DIR}/tools/run_ios_app.sh
                     $<TARGET_BUNDLE_DIR:test_${name}>)
            # The runner waits a minute at most for an install still going on
            # and three for the test, and says which of them ran out; the
            # rest is for its installs and launches.
            set_tests_properties(${name} PROPERTIES TIMEOUT 320 RESOURCE_LOCK simulator
                                 FIXTURES_REQUIRED ios_simulator LABELS "${name};integration")
        endforeach()
        # A device's first install and launch of a test application, paid
        # before the tests so that their time is their own.
        add_test(NAME ios_warm_up COMMAND ${PROJECT_SOURCE_DIR}/tools/warm_ios_simulator.sh
                 $<TARGET_BUNDLE_DIR:test_ios>)
        set_tests_properties(ios_warm_up PROPERTIES TIMEOUT 300 RESOURCE_LOCK simulator
                             FIXTURES_SETUP ios_simulator LABELS "ios;integration")
        if(MAUL_WINDOW_GAMEPAD)
            target_link_libraries(test_ios_gamepad PRIVATE "-framework GameController")
        endif()
        target_link_libraries(test_ios_services PRIVATE "-framework CoreMotion")
    endif()
    if(MAUL_WINDOW_WIN32)
        maul_add_test(win32)
        target_link_libraries(test_win32 PRIVATE user32 shcore dwmapi)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(win32 PROPERTIES SKIP_RETURN_CODE 77)
        # Reads the window's pixels from the screen.
        maul_add_test(win32_background)
        target_link_libraries(test_win32_background PRIVATE user32 gdi32)
        # Drives the desktop through SendInput.
        maul_add_test(win32_input)
        target_link_libraries(test_win32_input PRIVATE user32)
        # Injects touch and pen: skipped where Windows cannot (wine).
        maul_add_test(win32_pointer)
        target_link_libraries(test_win32_pointer PRIVATE user32)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(win32_pointer PROPERTIES SKIP_RETURN_CODE 77)
        if(MAUL_WINDOW_GAMEPAD AND MAUL_WINDOW_TEST_BACKEND)
            # The XInput gamepads against a stand-in for XInput.
            maul_add_test(win32_gamepad WHITEBOX)
            # Generic gamepads against a stand-in for Raw Input and the HID
            # parser, and their numbering and reports as plain values.
            maul_add_test(win32_hid WHITEBOX)
            maul_add_test(hid_controls WHITEBOX)
            # Windows.Gaming.Input itself, where the system has it.
            maul_add_test(win32_wgi WHITEBOX)
            target_link_libraries(test_win32_wgi PRIVATE ole32)
        endif()
        # Composes through the input context: skipped with no input method.
        maul_add_test(win32_ime)
        target_link_libraries(test_win32_ime PRIVATE user32 imm32)
        # hygiene: exit 77 is a missing platform, and CI fails any skipped test
        set_tests_properties(win32_ime PROPERTIES SKIP_RETURN_CODE 77)
        # Changes the user's settings for a moment, and puts them back.
        maul_add_test(win32_system)
        target_link_libraries(test_win32_system PRIVATE user32 advapi32 dwmapi)
        # What Windows reports, read without its settings.
        maul_add_test(win32_system_facts WHITEBOX)
        # What Windows tells of a monitor, read without one.
        maul_add_test(win32_monitor_facts WHITEBOX)
        # A composition shaped without an input method.
        maul_add_test(win32_ime_text WHITEBOX)
        # One desktop: the focus, the pointer and the settings are not
        # shared.
        # The drop target driven as OLE would, and WM_DROPFILES.
        maul_add_test(win32_drop WHITEBOX)
        target_link_libraries(test_win32_drop PRIVATE user32 ole32 shell32 uuid)
        # The system clipboard, shared by the whole desktop.
        maul_add_test(win32_clipboard)
        target_link_libraries(test_win32_clipboard PRIVATE user32)
        # Keeps the display awake, and points http at itself for a moment.
        maul_add_test(win32_services)
        target_link_libraries(test_win32_services PRIVATE user32 advapi32 shell32)
        # Window icons read back from Windows.
        maul_add_test(win32_icon)
        target_link_libraries(test_win32_icon PRIVATE user32 gdi32)
        # The program's own icon on a window given none.
        maul_add_test(win32_class_icon)
        target_sources(test_win32_class_icon PRIVATE ${PROJECT_SOURCE_DIR}/test/win32_class_icon.rc)
        target_link_libraries(test_win32_class_icon PRIVATE user32 gdi32)
        # The common item dialog, driven from the program's frames.
        maul_add_test(win32_dialog)
        target_link_libraries(test_win32_dialog PRIVATE user32)
        # A question of Windows' over that dialog, which nobody answers.
        maul_add_test(win32_dialog_prompt)
        target_link_libraries(test_win32_dialog_prompt PRIVATE user32)
        # Owned windows and popups placed against their owners.
        maul_add_test(win32_owned)
        target_link_libraries(test_win32_owned PRIVATE user32)
        # Custom chrome and hit regions read back from Windows.
        maul_add_test(win32_chrome)
        target_link_libraries(test_win32_chrome PRIVATE user32)
        # The touch keyboard shown and hidden through the window's InputPane.
        maul_add_test(win32_touch_keyboard WHITEBOX)
        target_link_libraries(test_win32_touch_keyboard PRIVATE user32 uuid)
        # Styles, limits, ratio and opacity read back from Windows.
        maul_add_test(win32_window_props)
        target_link_libraries(test_win32_window_props PRIVATE user32)
        # A window made hidden, shown as its def asked.
        maul_add_test(win32_hidden_mode)
        target_link_libraries(test_win32_hidden_mode PRIVATE user32)
        # A dialog whose owner is minimized and comes back.
        maul_add_test(win32_owner_minimized)
        target_link_libraries(test_win32_owner_minimized PRIVATE user32)
        # A window the user minimizes from each mode, and each it is asked for.
        maul_add_test(win32_minimized)
        target_link_libraries(test_win32_minimized PRIVATE user32)
        # A fullscreen window as its monitor changes its resolution, which the
        # test changes for a moment, on GitHub's machines alone.
        maul_add_test(win32_resolution)
        target_link_libraries(test_win32_resolution PRIVATE user32)
        # hygiene: exit 77 is a display that is the user's own, and CI fails any skipped test
        set_tests_properties(win32_resolution PROPERTIES SKIP_RETURN_CODE 77)
        # A new scale that leaves a window its pixels.
        maul_add_test(win32_scale)
        target_link_libraries(test_win32_scale PRIVATE user32)
        # A program's own Raw Input registrations, given back.
        maul_add_test(win32_raw_input)
        target_link_libraries(test_win32_raw_input PRIVATE user32)
        # A program stopped, and a window destroyed, while Windows sizes it.
        maul_add_test(win32_size_move)
        target_link_libraries(test_win32_size_move PRIVATE user32)
        # Message boxes answered from a second thread.
        maul_add_test(win32_message_box)
        target_link_libraries(test_win32_message_box PRIVATE user32)
        # The accessibility root handed to UI Automation.
        maul_add_test(win32_accessibility)
        target_link_libraries(test_win32_accessibility PRIVATE user32 ole32 oleaut32 uuid)
        set_tests_properties(win32 win32_background win32_input win32_pointer win32_ime win32_system
                             win32_clipboard win32_drop win32_services win32_dialog win32_owned
                             win32_chrome win32_touch_keyboard win32_message_box
                             win32_window_props win32_size_move win32_dialog_prompt
                             win32_hidden_mode win32_owner_minimized win32_raw_input
                             win32_minimized win32_resolution win32_scale
                             PROPERTIES RESOURCE_LOCK desktop)
        mwin_integration_tests(win32 win32_background win32_input win32_pointer win32_ime win32_system
                               win32_clipboard win32_services win32_dialog win32_owned
                               win32_chrome win32_message_box win32_window_props win32_icon
                               win32_class_icon win32_accessibility win32_size_move
                               win32_dialog_prompt win32_hidden_mode win32_owner_minimized
                               win32_raw_input win32_minimized win32_resolution win32_scale)
    endif()
    maul_add_header_tests()
    # The program defines mwinAndroidMain; the library only declares it.
    maul_add_exports_test(PROGRAM mwinAndroidMain)
endif()

# The fuzz targets: test/fuzz_<area>.c, run as fuzz_<area> <corpus dir>,
# over the parsers of bytes other programs and devices hand the library.
if(MAUL_WINDOW_FUZZ)
    if(NOT MAUL_WINDOW_TEST_BACKEND)
        message(FATAL_ERROR "The fuzz targets run on the test backend: set MAUL_WINDOW_TEST_BACKEND")
    endif()
    # The library is instrumented too: its coverage guides libFuzzer, and
    # the sanitizers watch its code, not only the targets'. Undefined
    # behavior stops the run as a crash would, as in the sanitizer cells;
    # by default UBSan only prints it, and libFuzzer goes on.
    target_compile_options(maul-window PRIVATE -fsanitize=fuzzer-no-link,address,undefined
                                               -fno-sanitize-recover=all)
    target_link_options(maul-window PUBLIC -fsanitize=address,undefined)
    # The web backend's records and Android's motion translator run on the
    # host too (web_records, android_motion).
    set(MWIN_FUZZ_AREAS android_motion edid payload preedit web_records)
    if(MAUL_WINDOW_WAYLAND OR MAUL_WINDOW_X11)
        list(APPEND MWIN_FUZZ_AREAS locale)
    endif()
    if(MAUL_WINDOW_X11)
        # The bus target reaches the input method too, which only X11 has.
        list(APPEND MWIN_FUZZ_AREAS linux_bus scroll x11_drop x11_pointers x11_selection)
    endif()
    if(MAUL_WINDOW_WAYLAND)
        list(APPEND MWIN_FUZZ_AREAS wayland_offer wayland_text)
    endif()
    if(MAUL_WINDOW_GAMEPAD AND (MAUL_WINDOW_WAYLAND OR MAUL_WINDOW_X11))
        list(APPEND MWIN_FUZZ_AREAS battery hid linux_motion pad)
    endif()
    foreach(area ${MWIN_FUZZ_AREAS})
        add_executable(fuzz_${area} test/fuzz_${area}.c)
        target_link_libraries(fuzz_${area} PRIVATE maul-window maul-unicode::maul-unicode)
        # The targets reach the library's own functions.
        target_include_directories(fuzz_${area} PRIVATE ${PROJECT_SOURCE_DIR}/src)
        maul_apply_flags(fuzz_${area})
        target_compile_options(fuzz_${area} PRIVATE -fsanitize=fuzzer,address,undefined
                                                    -fno-sanitize-recover=all)
        target_link_options(fuzz_${area} PRIVATE -fsanitize=fuzzer,address,undefined)
        # A broken promise's line names its file by the repository's path
        # (test/fuzz_expect.h), not the machine's.
        target_compile_options(fuzz_${area} PRIVATE -fmacro-prefix-map=${PROJECT_SOURCE_DIR}/=)
    endforeach()
    if(MAUL_WINDOW_WAYLAND OR MAUL_WINDOW_X11)
        target_compile_definitions(fuzz_payload PRIVATE MAUL_WINDOW_ZENITY)
    endif()
    # The web backend's C files, built for the host with its page's
    # functions declared weak (web_js.h); the message box is left out, as
    # the host's own is in the library.
    target_sources(fuzz_web_records PRIVATE src/backend_web.c src/web_clipboard.c
                   src/web_cursor.c src/web_drop.c src/web_input.c src/web_motion.c
                   src/web_page.c src/web_services.c src/web_text.c src/web_window.c)
    # Android's pointers as the contract's records, built for the host.
    target_sources(fuzz_android_motion PRIVATE src/android_motion.c)
    # Windows' HID gamepads' numbering and reports, built for the host.
    if(TARGET fuzz_hid)
        target_sources(fuzz_hid PRIVATE src/hid_controls.c)
    endif()
    if(MAUL_WINDOW_X11)
        target_include_directories(fuzz_scroll SYSTEM PRIVATE ${MWIN_XCB_INCLUDE_DIRS})
        target_include_directories(fuzz_x11_pointers SYSTEM PRIVATE ${MWIN_XCB_INCLUDE_DIRS})
        target_include_directories(fuzz_x11_selection SYSTEM PRIVATE ${MWIN_XCB_INCLUDE_DIRS})
        target_include_directories(fuzz_x11_drop SYSTEM PRIVATE ${MWIN_XCB_INCLUDE_DIRS})
        target_compile_definitions(fuzz_x11_selection PRIVATE _POSIX_C_SOURCE=200809L)
        target_compile_definitions(fuzz_x11_drop PRIVATE _POSIX_C_SOURCE=200809L)
        target_compile_definitions(fuzz_linux_bus PRIVATE _POSIX_C_SOURCE=200809L)
    endif()
    if(MAUL_WINDOW_WAYLAND)
        # The backend's headers, with the protocols generated for it.
        target_include_directories(fuzz_wayland_offer SYSTEM PRIVATE ${MWIN_PROTOCOL_OUT}
                                   ${MWIN_WAYLAND_INCLUDE_DIR})
        target_compile_definitions(fuzz_wayland_offer PRIVATE _POSIX_C_SOURCE=200809L)
        target_include_directories(fuzz_wayland_text SYSTEM PRIVATE ${MWIN_PROTOCOL_OUT}
                                   ${MWIN_WAYLAND_INCLUDE_DIR})
        target_compile_definitions(fuzz_wayland_text PRIVATE _POSIX_C_SOURCE=200809L)
    endif()
endif()

if(MAUL_WINDOW_BUILD_SAMPLES)
    add_subdirectory(samples)
endif()

if(MAUL_WINDOW_BUILD_BENCH AND EXISTS ${PROJECT_SOURCE_DIR}/bench/bench_main.c)
    add_subdirectory(bench)
endif()

if(MAUL_WINDOW_INSTALL)
    include(cmake/Install.cmake)
endif()
