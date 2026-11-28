# The Perl OpenSSL's Configure runs with on Windows. It needs a Windows Perl
# with its core modules: Git's perl lacks Locale::Maketext::Simple and fails
# deep in OpenSSL's log, so the choice is checked before the long build
# starts.
#
# rawframe_windows_perl(<variable>) sets <variable> to the first of
# -DRAWFRAME_PERL=, the RAWFRAME_PERL environment variable,
# C:/Strawberry/perl/bin/perl.exe and a perl on the path, and stops
# configure, naming RAWFRAME_PERL, when that one cannot load the module.
# Nothing it finds is cached, so a developer who sets the variable after a
# refusal configures the same tree again and it is heard.
function(rawframe_windows_perl variable)
    if(NOT "$CACHE{RAWFRAME_PERL}" STREQUAL "")
        set(perl "$CACHE{RAWFRAME_PERL}")
    elseif(NOT "$ENV{RAWFRAME_PERL}" STREQUAL "")
        set(perl "$ENV{RAWFRAME_PERL}")
    else()
        find_program(perl NAMES perl PATHS "C:/Strawberry/perl/bin" NO_DEFAULT_PATH NO_CACHE)
        if(NOT perl)
            find_program(perl NAMES perl NO_CACHE)
        endif()
    endif()
    set(result 1)
    if(perl)
        execute_process(COMMAND "${perl}" -MLocale::Maketext::Simple -e 1
                        RESULT_VARIABLE result OUTPUT_QUIET ERROR_QUIET)
    endif()
    if(NOT result EQUAL 0)
        message(FATAL_ERROR
            "OpenSSL's Configure needs a Windows Perl with Locale::Maketext::Simple (Strawberry Perl has it; "
            "Git's perl does not). Found `${perl}`. Set the environment variable RAWFRAME_PERL, or "
            "-DRAWFRAME_PERL=, to its perl.exe, for example C:/Strawberry/perl/bin/perl.exe.")
    endif()
    set(${variable} "${perl}" PARENT_SCOPE)
endfunction()
