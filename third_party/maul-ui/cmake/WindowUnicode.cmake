# Whether Maul Window may be linked into a program beside Maul UI's Maul
# Unicode. Maul Unicode only grows within a major release, and a change
# of results moves MUNI_RESULTS_VERSION, so a Window built and tested with
# an earlier release of the same major runs with ours as it did with its
# own. One built with a later release may call what ours lacks, and one
# of another major may meet an API that changed.
#
#   maul_ui_window_unicode_problem(<out> <window> <window-results> <ui> <ui-results>)
#
# Sets <out> to why the two cannot be linked together, or to the empty
# string. <window-results> is the results version Maul Window records, or
# empty where it records none, and then only the versions are compared.
# Used by cmake/Window.cmake and test/test_window_unicode.cmake.

function(maul_ui_window_unicode_problem out window window_results ui ui_results)
    string(REGEX MATCH "^[0-9]+" window_major "${window}")
    string(REGEX MATCH "^[0-9]+" ui_major "${ui}")
    if(window_major STREQUAL "" OR ui_major STREQUAL "")
        set(problem "a Maul Unicode version is not a version: '${window}', '${ui}'")
    elseif(NOT window_major EQUAL ui_major)
        set(problem "Maul Unicode ${window} is of another major release than ${ui}")
    elseif(window VERSION_GREATER ui)
        set(problem "Maul Unicode ${window} is newer than ${ui}, which may lack what it calls")
    elseif(NOT window_results STREQUAL "" AND NOT window_results EQUAL ui_results)
        set(problem "Maul Unicode results version ${window_results} differs from ${ui_results}")
    else()
        set(problem "")
    endif()
    set(${out} "${problem}" PARENT_SCOPE)
endfunction()
