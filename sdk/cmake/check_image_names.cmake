# SPDX-License-Identifier: GPL-3.0-or-later
#
# cmake -DLIST=<image>.effective.lst -DNAMES=<names table> -P check_image_names.cmake
#
# Fails when the image lists a file that the names table spells differently. The table holds the
# name Windows gives each file this tree also ships, so a file that comes back in another case
# after a change to its target or its install rule is caught here rather than by a user comparing
# a directory listing.

if(NOT DEFINED LIST OR NOT DEFINED NAMES)
    message(FATAL_ERROR "check_image_names.cmake: LIST and NAMES are required")
endif()

file(STRINGS "${NAMES}" _names REGEX "^[^#].*=")
foreach(_line IN LISTS _names)
    string(FIND "${_line}" "=" _separator)
    string(SUBSTRING "${_line}" 0 ${_separator} _destination)
    math(EXPR _start "${_separator} + 1")
    string(SUBSTRING "${_line}" ${_start} -1 _name)
    string(TOLOWER "${_destination}" _key)
    string(MD5 _hash "${_key}")
    set(_name_${_hash} "${_name}")
endforeach()

file(STRINGS "${LIST}" _entries)
set(_wrong 0)
foreach(_entry IN LISTS _entries)
    string(FIND "${_entry}" "=" _separator)
    if(_separator LESS 1)
        continue()
    endif()
    string(SUBSTRING "${_entry}" 0 ${_separator} _destination)
    string(TOLOWER "${_destination}" _key)
    string(MD5 _hash "${_key}")
    if(DEFINED _name_${_hash})
        get_filename_component(_listed "${_destination}" NAME)
        if(NOT _listed STREQUAL _name_${_hash})
            message("${_destination}: Windows names it ${_name_${_hash}}")
            math(EXPR _wrong "${_wrong} + 1")
        endif()
    endif()
endforeach()

if(_wrong GREATER 0)
    message(FATAL_ERROR "${_wrong} file(s) in ${LIST} are not named as on Windows")
endif()
message(STATUS "check_image_names: every listed file in the names table is named as on Windows")
