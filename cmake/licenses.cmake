# The license texts of what is built into each program. Beside each program
# lies `<program>.licenses.txt`: a section for each library its link reaches,
# with the library's own texts from third_party/. rawframe-export joins those
# of the programs it lays out into an exported game's LICENSES.txt.
#
# A folder of third_party/ that no notice below reads from, a text that is
# not there, a library that docs/operations/dependencies.md does not list,
# a vendored library linked without a notice, and a notice whose library no
# program of a full tree has each stop the configure.

# Declares a library's notice.
#
#   rawframe_notice("FreeType" TARGETS maul_ui_freetype FILES freetype/LICENSE.TXT freetype/docs/FTL.TXT)
#
# The name is the one that starts its row in dependencies.md, TARGETS are what
# brings it into a program, and FILES are its texts, under third_party/. An
# engine module is a target too, for data compiled into it.
#
# PARTS is the folder of a library that holds code of others which FILES leave
# out. Their texts are the library's own LICENSES/ where it has one, else those in
# cmake/licenses/<folder>/, which stand in for it until a pin brings it: that pin
# stops the configure until they are gone. No check finds a part that nobody
# named, so a new pin is looked through for more of the kind.
function(rawframe_notice name)
    cmake_parse_arguments(arg "" "PARTS" "TARGETS;FILES" ${ARGN})
    if(arg_PARTS)
        set(vendored "${PROJECT_SOURCE_DIR}/third_party")
        set(ours "${PROJECT_SOURCE_DIR}/cmake/licenses/${arg_PARTS}")
        if(EXISTS "${vendored}/${arg_PARTS}/LICENSES" AND EXISTS "${ours}")
            message(FATAL_ERROR "${name} brings LICENSES/ of its own now: see that it names all that "
                                "cmake/licenses/${arg_PARTS} does, and delete that folder")
        endif()
        file(GLOB parts CONFIGURE_DEPENDS RELATIVE "${vendored}" "${vendored}/${arg_PARTS}/LICENSES/*" "${ours}/*")
        if(NOT parts)
            message(FATAL_ERROR "no text of what ${name} holds of others is in ${arg_PARTS}/LICENSES")
        endif()
        list(APPEND arg_FILES ${parts})
    endif()
    string(MAKE_C_IDENTIFIER "${name}" key)
    set_property(GLOBAL APPEND PROPERTY RAWFRAME_NOTICES "${key}")
    set_property(GLOBAL PROPERTY "RAWFRAME_NOTICE_NAME_${key}" "${name}")
    set_property(GLOBAL PROPERTY "RAWFRAME_NOTICE_FILES_${key}" "${arg_FILES}")
    set_property(GLOBAL PROPERTY "RAWFRAME_NOTICE_TARGETS_${key}" "${arg_TARGETS}")
    foreach(target IN LISTS arg_TARGETS)
        set_property(GLOBAL APPEND PROPERTY "RAWFRAME_NOTICES_OF_${target}" "${key}")
    endforeach()
endfunction()

# What the engine's own code follows of others.
rawframe_notice("Rawframe Engine" TARGETS rawframe_base FILES ../LICENSE PARTS engine)
rawframe_notice("Kest" TARGETS rawframe_kest_vendor FILES kest/LICENSE PARTS kest)
rawframe_notice("Maul2D" TARGETS rawframe_maul2d_vendor rawframe_maul2d_cpu FILES maul2d/LICENSE PARTS maul2d)
rawframe_notice("Maul3D" TARGETS rawframe_maul3d_vendor rawframe_maul3d_cpu FILES maul3d/LICENSE PARTS maul3d)
rawframe_notice("Maul Unicode" TARGETS maul-unicode maul-unicode-harfbuzz FILES maul-unicode/LICENSE PARTS maul-unicode)
rawframe_notice("Maul Window" TARGETS maul-window FILES maul-window/LICENSE PARTS maul-window)
rawframe_notice("Maul RHI" TARGETS maul-rhi FILES maul-rhi/LICENSE maul-rhi/khronos/LICENSES/MIT.txt
                maul-rhi/directx/LICENSE PARTS maul-rhi)
rawframe_notice("Maul UI" TARGETS maul-ui FILES maul-ui/LICENSE PARTS maul-ui)
rawframe_notice("Maul Tween" TARGETS maul-tween FILES maul-tween/LICENSE PARTS maul-tween)
rawframe_notice("Maul Nav" TARGETS maul-nav FILES maul-nav/LICENSE PARTS maul-nav)
rawframe_notice("Maul Audio" TARGETS maul-audio FILES maul-audio/LICENSE PARTS maul-audio)
rawframe_notice("Maul VFX" TARGETS maul-vfx FILES maul-vfx/LICENSE)
rawframe_notice("Maul Anim" TARGETS maul-anim maul-anim_cpu FILES maul-anim/LICENSE PARTS maul-anim)
rawframe_notice("FreeType" TARGETS maul_ui_freetype FILES freetype/LICENSE.TXT freetype/docs/FTL.TXT
                PARTS freetype)
rawframe_notice("HarfBuzz" TARGETS maul_ui_harfbuzz FILES harfbuzz/COPYING harfbuzz/src/ms-use/COPYING)
rawframe_notice("OpenType Sanitizer" TARGETS rawframe_ots FILES ots/LICENSE)
rawframe_notice("miniaudio" TARGETS rawframe_miniaudio_vendor rawframe_audio_import_decoders FILES miniaudio/LICENSE)
# MsQuic holds OpenSSL inside it.
rawframe_notice("MsQuic" TARGETS msquic::msquic FILES msquic/LICENSE msquic/THIRD-PARTY-NOTICES)
if(WIN32)
    rawframe_notice("XDP for Windows" TARGETS msquic::msquic FILES msquic/submodules/xdp-for-windows/LICENSE)
endif()
rawframe_notice("OpenSSL" TARGETS msquic::msquic openssl::crypto openssl::ssl FILES openssl/LICENSE.txt)
rawframe_notice("Opus" TARGETS rawframe_opus_vendor FILES opus/COPYING PARTS opus)
rawframe_notice("Zstandard" TARGETS rawframe_zstd_common rawframe_zstd_decompress rawframe_zstd_compress FILES zstd/LICENSE)
rawframe_notice("Wuffs" TARGETS rawframe_wuffs FILES wuffs/LICENSE)
rawframe_notice("bc7enc_rdo" TARGETS rawframe_bc7enc FILES bc7enc/LICENSE)
rawframe_notice("astc-encoder" TARGETS rawframe_astcenc FILES astcenc/LICENSE.txt)
rawframe_notice("etcpak" TARGETS rawframe_etcpak FILES etcpak/LICENSE.txt)
rawframe_notice("meshoptimizer" TARGETS rawframe_meshoptimizer FILES meshoptimizer/LICENSE.md)
rawframe_notice("cgltf" TARGETS rawframe_cgltf FILES cgltf/LICENSE PARTS cgltf)
# Its loader, with JsonCpp inside, is built where OpenXR's runtimes are.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR WIN32)
    set(rawframe_openxr_programs TARGETS rawframe_openxr_loader)
endif()
rawframe_notice("OpenXR SDK" ${rawframe_openxr_programs} FILES openxr/LICENSE openxr/src/external/jsoncpp/LICENSE)
# The Unicode Consortium's tables: the locales' in the engine, the
# characters' in Maul Unicode.
rawframe_notice("CLDR" TARGETS rawframe_localization maul-unicode FILES cldr/LICENSE)
# Studio's own fonts.
rawframe_notice("IBM Plex" TARGETS rawframe_studio FILES ../modules/studio/fonts/IBMPlex-LICENSE.txt)
# What Studio's package carries as programs (tools/package_studio.sh); Slang
# comes with its own texts.
rawframe_notice("Shader tools" FILES shader-tools/DXC-LICENSE.txt shader-tools/SPIRV-Cross-LICENSE.txt
                shader-tools/SPIRV-Tools-LICENSE.txt)
# The web client's C library, which comes with the toolchain.
if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
    rawframe_notice("wasi-libc" TARGETS rawframe_host_web_client FILES wasi-libc/COPYRIGHT)
else()
    rawframe_notice("wasi-libc" FILES wasi-libc/COPYRIGHT)
endif()

# Every target a program's link reaches, itself first, by a library linked or by
# another's objects taken in. Generator expressions are taken apart rather than
# evaluated, so one that is left out in this configuration counts too.
function(rawframe_link_closure out target)
    set(reached "")
    set(waiting ${target})
    while(waiting)
        list(POP_FRONT waiting each)
        if(NOT TARGET "${each}")
            continue()
        endif()
        get_target_property(real ${each} ALIASED_TARGET)
        if(real)
            set(each ${real})
        endif()
        if(each IN_LIST reached)
            continue()
        endif()
        list(APPEND reached ${each})
        foreach(property LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
            get_target_property(links ${each} ${property})
            if(links)
                string(REGEX REPLACE "\\$<[A-Za-z_]*:|[>,]" ";" links "${links}")
                list(APPEND waiting ${links})
            endif()
        endforeach()
        get_target_property(sources ${each} SOURCES)
        string(REGEX MATCHALL "TARGET_OBJECTS:[^>]*" objects "${sources}")
        list(TRANSFORM objects REPLACE "TARGET_OBJECTS:" "")
        list(APPEND waiting ${objects})
    endwhile()
    set(${out} "${reached}" PARENT_SCOPE)
endfunction()

# Writes each program's file, once every target is declared.
function(rawframe_write_licenses)
    set(vendored "${PROJECT_SOURCE_DIR}/third_party")
    file(READ "${PROJECT_SOURCE_DIR}/docs/operations/dependencies.md" listed)
    get_property(notices GLOBAL PROPERTY RAWFRAME_NOTICES)
    set(read_from "")
    foreach(key IN LISTS notices)
        get_property(name GLOBAL PROPERTY "RAWFRAME_NOTICE_NAME_${key}")
        get_property(files GLOBAL PROPERTY "RAWFRAME_NOTICE_FILES_${key}")
        string(FIND "${listed}" "\n| ${name} " row)
        if(row EQUAL -1)
            message(FATAL_ERROR "docs/operations/dependencies.md has no row for ${name}, which cmake/licenses.cmake names")
        endif()
        set(section "=== ${name} ===\n")
        foreach(file IN LISTS files)
            if(NOT EXISTS "${vendored}/${file}")
                message(FATAL_ERROR "the license text of ${name} is not at third_party/${file} (cmake/licenses.cmake)")
            endif()
            set_property(DIRECTORY "${PROJECT_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${vendored}/${file}")
            file(READ "${vendored}/${file}" text)
            string(STRIP "${text}" text)
            string(APPEND section "\n${text}\n")
            string(REGEX REPLACE "/.*" "" folder "${file}")
            list(APPEND read_from "${folder}")
            list(APPEND keys_of_${folder} "${key}")
        endforeach()
        set(section_${key} "${section}")
    endforeach()
    file(GLOB folders RELATIVE "${vendored}" "${vendored}/*")
    foreach(folder IN LISTS folders)
        if(IS_DIRECTORY "${vendored}/${folder}" AND NOT folder IN_LIST read_from)
            message(FATAL_ERROR "third_party/${folder} has no notice in cmake/licenses.cmake")
        endif()
    endforeach()

    set(had "")
    get_property(programs GLOBAL PROPERTY RAWFRAME_PROGRAMS)
    foreach(program IN LISTS programs)
        rawframe_link_closure(reached ${program})
        set(wanted "")
        set(headers "")
        foreach(each IN LISTS reached)
            get_property(of GLOBAL PROPERTY "RAWFRAME_NOTICES_OF_${each}")
            list(APPEND wanted ${of})
            get_target_property(kind ${each} TYPE)
            get_target_property(place ${each} SOURCE_DIR)
            get_target_property(built ${each} IMPORTED_LOCATION)
            string(FIND "${place}/" "${vendored}/" inside)
            if(NOT of AND (inside EQUAL 0 OR built) AND NOT kind STREQUAL "INTERFACE_LIBRARY")
                message(FATAL_ERROR "${program} links ${each}, which has no notice in cmake/licenses.cmake")
            endif()
            # Headers are built into whoever includes them, with no library to link.
            get_target_property(own ${each} INCLUDE_DIRECTORIES)
            get_target_property(given ${each} INTERFACE_INCLUDE_DIRECTORIES)
            string(REGEX MATCHALL "${vendored}/[^/;>]+" folders "${own};${given}")
            list(TRANSFORM folders REPLACE ".*/" "")
            foreach(folder IN LISTS folders)
                list(APPEND headers "${each}|${folder}")
            endforeach()
        endforeach()
        foreach(pair IN LISTS headers)
            string(REGEX REPLACE ".*\\|" "" folder "${pair}")
            string(REGEX REPLACE "\\|.*" "" each "${pair}")
            set(told FALSE)
            foreach(key IN LISTS keys_of_${folder})
                if(key IN_LIST wanted)
                    set(told TRUE)
                endif()
            endforeach()
            if(NOT told)
                message(FATAL_ERROR "${program} takes the headers of third_party/${folder} by ${each}, which no "
                                    "notice in cmake/licenses.cmake names among its TARGETS")
            endif()
        endforeach()
        list(APPEND had ${wanted})
        set(text "")
        foreach(key IN LISTS notices)
            if(key IN_LIST wanted)
                string(APPEND text "${section_${key}}\n")
            endif()
        endforeach()
        file(CONFIGURE OUTPUT "${PROJECT_BINARY_DIR}/licenses/${program}.txt" CONTENT "@text@" @ONLY NEWLINE_STYLE LF)
        file(GENERATE OUTPUT "$<TARGET_FILE:${program}>.licenses.txt"
             INPUT "${PROJECT_BINARY_DIR}/licenses/${program}.txt" NEWLINE_STYLE LF)
    endforeach()

    # A library that the way through the links misses would be in no list, and
    # nobody would be told. A tree for another system builds only its client.
    if(NOT CMAKE_CROSSCOMPILING)
        foreach(key IN LISTS notices)
            get_property(targets GLOBAL PROPERTY "RAWFRAME_NOTICE_TARGETS_${key}")
            if(targets AND NOT key IN_LIST had)
                get_property(name GLOBAL PROPERTY "RAWFRAME_NOTICE_NAME_${key}")
                message(FATAL_ERROR "no program has ${name}, which cmake/licenses.cmake gives a notice by ${targets}")
            endif()
        endforeach()
    endif()
endfunction()
