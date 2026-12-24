# Writes a header with a digest for each of the cook's importers: of all that
# decides what it makes of a source, so a cooked artifact is taken from the
# cache until one of these changes, and by any build that has the same:
#
#   - the importer's own file, and what it includes of the cook beside it;
#   - the cook's frame: every file of its module that is no importer's;
#   - every module whose headers it includes and every library those link, by
#     the build's own link graph: all files of their folders but the tests,
#     the sources the build compiles of them, and the options and
#     definitions each is compiled with;
#   - the compiler, its version, its flags and what it compiles for.
#
# Run by the build, whenever one of those files changes or a folder of theirs
# gains or loses one (the depfile names both). An importer cannot leave out a
# module: it reaches none it does not include.
#
#   cmake -DROOT=<repository> -DBUILD=<build tree> -DGRAPH=<file>
#         -DOUTPUT=<header> -DDEPFILE=<file> -P importer_digests.cmake
#
# With -DAGAINST=<header> in place of OUTPUT and DEPFILE it writes nothing and
# fails where that header holds other digests, or where one of those files was
# written since they were taken, though it says the same again: what was
# compiled in between may have read another.
#
# GRAPH is written by rawframe_importer_digests (cmake/rawframe.cmake), a line
# each: `build <text>`, `target <name> <folder>,... <target>,...` and
# `sources <name> <text>`; GRAPH.C
# and GRAPH.CXX beside it hold lines `options <name> <text>`.
cmake_minimum_required(VERSION 3.28)

# When the digests were begun: what is written from here on is newer.
if(NOT DEFINED AGAINST)
    file(TOUCH "${OUTPUT}.begun")
endif()

set(COOK "modules/cook")
file(STRINGS "${GRAPH}" lines)
file(STRINGS "${GRAPH}.CXX" options)
file(STRINGS "${GRAPH}.C" c_options)
list(APPEND lines ${options} ${c_options})
set(build "")
foreach(line IN LISTS lines)
    # The same in every tree, wherever it lies.
    string(REPLACE "${BUILD}/" "" line "${line}")
    string(REPLACE "${ROOT}/" "" line "${line}")
    if(line MATCHES "^build (.*)$")
        string(APPEND build "${CMAKE_MATCH_1}\n")
    elseif(line MATCHES "^target ([^ ]+) ([^ ]*) ([^ ]*)$")
        set(name "${CMAKE_MATCH_1}")
        string(REPLACE "," ";" folders_${name} "${CMAKE_MATCH_2}")
        string(REPLACE "," ";" links_${name} "${CMAKE_MATCH_3}")
    elseif(line MATCHES "^(options|sources) ([^ ]+) (.*)$")
        string(APPEND options_${CMAKE_MATCH_2} " ${CMAKE_MATCH_3}")
    endif()
endforeach()
set(depends "${GRAPH}" "${GRAPH}.C" "${GRAPH}.CXX")

# The files of a folder but its tests, in order, and the folders they lie in
# noted for the depfile.
function(files_of folder out)
    file(GLOB_RECURSE found LIST_DIRECTORIES true RELATIVE "${ROOT}" "${ROOT}/${folder}/*")
    list(FILTER found EXCLUDE REGEX "^${folder}/(.*/)?tests(/|$)")
    list(SORT found)
    set(files "")
    set(seen "${ROOT}/${folder}")
    foreach(each IN LISTS found)
        list(APPEND seen "${ROOT}/${each}")
        if(NOT IS_DIRECTORY "${ROOT}/${each}")
            list(APPEND files "${each}")
        endif()
    endforeach()
    set(${out} "${files}" PARENT_SCOPE)
    set(depends "${depends};${seen}" PARENT_SCOPE)
endfunction()

function(digest_of_files out)
    set(told "")
    foreach(each IN LISTS ARGN)
        file(SHA256 "${ROOT}/${each}" digest)
        string(APPEND told "${each} ${digest}\n")
    endforeach()
    string(SHA256 digest "${told}")
    set(${out} "${digest}" PARENT_SCOPE)
endfunction()

# The cook's own files: an importer's, or the frame's.
files_of("${COOK}" cook_files)
set(importers "")
set(frame "")
foreach(each IN LISTS cook_files)
    set(identities "")
    if(each MATCHES "/src/[^/]*\\.cpp$")
        file(STRINGS "${ROOT}/${each}" named REGEX "identity = \"rawframe\\.[a-z0-9_]+\"")
        foreach(line IN LISTS named)
            string(REGEX MATCH "identity = \"(rawframe\\.[a-z0-9_]+)\"" _ "${line}")
            list(APPEND identities "${CMAKE_MATCH_1}")
        endforeach()
    endif()
    if(identities)
        list(APPEND importers "${each}")
        set(identities_${each} "${identities}")
    else()
        list(APPEND frame "${each}")
    endif()
endforeach()
digest_of_files(frame_digest ${frame})

# A file of the cook: the modules it includes, and what it includes of the
# cook itself, each header with the source beside it of the same name.
foreach(each IN LISTS cook_files)
    if(NOT each MATCHES "\\.(cpp|h)$")
        continue()
    endif()
    set(modules_${each} "")
    set(inside_${each} "")
    file(STRINGS "${ROOT}/${each}" includes REGEX "^#include \"")
    foreach(line IN LISTS includes)
        if(line MATCHES "\"rawframe/cook/([a-z0-9_]+)\\.h\"")
            list(APPEND inside_${each} "${COOK}/include/rawframe/cook/${CMAKE_MATCH_1}.h" "${COOK}/src/${CMAKE_MATCH_1}.cpp")
        elseif(line MATCHES "\"rawframe/([a-z0-9_]+)/")
            list(APPEND modules_${each} "rawframe_${CMAKE_MATCH_1}")
        elseif(line MATCHES "\"([a-z0-9_]+)\\.h\"")
            list(APPEND inside_${each} "${COOK}/src/${CMAKE_MATCH_1}.h" "${COOK}/src/${CMAKE_MATCH_1}.cpp")
        endif()
    endforeach()
endforeach()

set(table "")
set(count 0)
foreach(importer IN LISTS importers)
    # Its files of the cook, and the modules they include.
    set(todo "${importer}")
    set(own "")
    set(targets "")
    while(todo)
        list(POP_FRONT todo each)
        if(each IN_LIST own OR NOT each IN_LIST cook_files)
            continue()
        endif()
        list(APPEND own "${each}")
        list(APPEND targets ${modules_${each}})
        list(APPEND todo ${inside_${each}})
    endwhile()
    # All those link.
    set(todo "${targets}")
    set(targets "")
    while(todo)
        list(POP_FRONT todo each)
        if(each IN_LIST targets)
            continue()
        endif()
        if(NOT DEFINED folders_${each})
            message(FATAL_ERROR "importer_digests: ${importer} includes ${each}, which rawframe_cook does not link")
        endif()
        list(APPEND targets "${each}")
        list(APPEND todo ${links_${each}})
    endwhile()
    list(SORT targets)
    list(SORT own)
    digest_of_files(digest ${own})
    set(told "${build}${frame_digest}\n${digest}\n")
    set(folders "")
    foreach(each IN LISTS targets)
        string(APPEND told "${each} ${options_${each}}\n")
        list(APPEND folders ${folders_${each}})
    endforeach()
    list(REMOVE_DUPLICATES folders)
    list(SORT folders)
    foreach(folder IN LISTS folders)
        if(NOT DEFINED folder_digest_${folder})
            files_of("${folder}" files)
            digest_of_files(folder_digest_${folder} ${files})
        endif()
        string(APPEND told "${folder} ${folder_digest_${folder}}\n")
    endforeach()
    string(SHA256 digest "${told}")
    foreach(identity IN LISTS identities_${importer})
        string(APPEND table "    ImporterDigest{\"${identity}\",\n                   \"${digest}\"},\n")
        math(EXPR count "${count} + 1")
    endforeach()
    list(JOIN folders " " folders)
    message(VERBOSE "${importer}: ${folders}")
endforeach()

if(DEFINED AGAINST)
    file(READ "${AGAINST}" told)
    string(FIND "${told}" "${table}" found)
    set(changed "")
    if(found EQUAL -1)
        set(changed "a source")
    endif()
    list(REMOVE_DUPLICATES depends)
    foreach(each IN LISTS depends)
        if("${each}" IS_NEWER_THAN "${AGAINST}.begun")
            set(changed "${each}")
        endif()
    endforeach()
    if(changed)
        # The next build takes them anew, also where the file was written while
        # they were taken, which a build does not notice by itself.
        file(REMOVE "${AGAINST}")
        message(FATAL_ERROR "A source of an importer changed while this was built: build again. (${changed})")
    endif()
    return()
endif()

file(CONFIGURE OUTPUT "${OUTPUT}" CONTENT
"#pragma once

// Written by cmake/importer_digests.cmake.

#include <array>
#include <string_view>

namespace rawframe::cook {

struct ImporterDigest {
    std::string_view identity;
    std::string_view digest;
};

inline constexpr std::array<ImporterDigest, ${count}> kImporterDigests = {
${table}};

} // namespace rawframe::cook
" @ONLY)
list(REMOVE_DUPLICATES depends)
list(TRANSFORM depends REPLACE " " "\\\\ ")
list(JOIN depends " \\\n  " depends)
string(REPLACE " " "\\ " output "${OUTPUT}")
file(WRITE "${DEPFILE}" "${output}: \\\n  ${depends}\n")
