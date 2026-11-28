# The Perl choice a Windows configure makes before building OpenSSL, with
# two stand-in perls, one that loads the module and one that does not:
# refused with a message naming RAWFRAME_PERL, then heard when the
# variable is set and the same tree configured again, and a -D value kept
# over the variable.
#
#   cmake -DRAWFRAME_SOURCE=<source> -DWORK=<scratch> -P windows_perl_test.cmake

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/perls")
if(CMAKE_HOST_WIN32)
    set(good "${WORK}/perls/good.cmd")
    set(bad "${WORK}/perls/bad.cmd")
    file(WRITE "${good}" "@exit /b 0\r\n")
    file(WRITE "${bad}" "@exit /b 2\r\n")
else()
    set(good "${WORK}/perls/good")
    set(bad "${WORK}/perls/bad")
    file(WRITE "${good}" "#!/bin/sh\nexit 0\n")
    file(WRITE "${bad}" "#!/bin/sh\nexit 2\n")
    file(CHMOD "${good}" "${bad}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
endif()

# Configures the one tree with RAWFRAME_PERL set to `perl`, and the further
# arguments, expecting it to pass or not and its output to hold `expected`.
function(configure perl passes expected)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env "RAWFRAME_PERL=${perl}" "${CMAKE_COMMAND}"
                -S "${CMAKE_CURRENT_LIST_DIR}" -B "${WORK}/tree" "-DRAWFRAME_SOURCE=${RAWFRAME_SOURCE}" ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE output)
    string(REPLACE "\n" " " flat "${output}")
    if((passes AND NOT result EQUAL 0) OR (NOT passes AND result EQUAL 0))
        message(FATAL_ERROR "configuring with `${perl}` ${ARGN}: exit ${result}\n${output}")
    endif()
    string(FIND "${flat}" "${expected}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "configuring with `${perl}` ${ARGN} did not say `${expected}`:\n${output}")
    endif()
endfunction()

configure("${bad}" FALSE "RAWFRAME_PERL")
configure("${good}" TRUE "perl: ${good}")
configure("${good}" FALSE "RAWFRAME_PERL" "-DRAWFRAME_PERL=${bad}")
configure("${good}" TRUE "perl: ${good}" "-URAWFRAME_PERL")
