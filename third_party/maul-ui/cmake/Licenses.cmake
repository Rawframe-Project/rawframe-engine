# The license texts of the libraries built into this one, each in a folder
# of its own under share/licenses/maul-ui, beside the library's own, which
# cmake/Install.cmake installs. Included after it.

set(mui_licenses ${CMAKE_INSTALL_DATADIR}/licenses/${PROJECT_NAME})
set(mui_built_in maul-tween)
if(MAUL_UI_TEXT)
    list(APPEND mui_built_in maul-unicode)
    if(NOT MAUL_UI_TEXT_SYSTEM_LIBRARIES)
        install(FILES ${maul_ui_freetype_SOURCE_DIR}/LICENSE.TXT
            ${maul_ui_freetype_SOURCE_DIR}/docs/FTL.TXT DESTINATION ${mui_licenses}/freetype)
        install(FILES ${maul_ui_harfbuzz_SOURCE_DIR}/COPYING DESTINATION ${mui_licenses}/harfbuzz)
    endif()
endif()
foreach(library IN LISTS mui_built_in)
    install(FILES ${${library}_SOURCE_DIR}/LICENSE DESTINATION ${mui_licenses}/${library})
    if(EXISTS ${${library}_SOURCE_DIR}/LICENSES)
        install(DIRECTORY ${${library}_SOURCE_DIR}/LICENSES/ DESTINATION ${mui_licenses}/${library})
    endif()
endforeach()
