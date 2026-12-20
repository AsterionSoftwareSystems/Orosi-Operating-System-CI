# PROJECT:     Orosi authfwgp.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for authfwgp.dll (resource-only module; the Windows snap-in code is not part of Orosi)

add_rc_deps(authfwgp.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/102.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/103.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/104.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/111.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/112.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/113.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/120.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/121.bmp)

add_library(authfwgp MODULE
    authfwgp.rc)

set_target_properties(authfwgp PROPERTIES LINKER_LANGUAGE C)
set_module_type(authfwgp win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(authfwgp xdk)
add_cd_file(TARGET authfwgp DESTINATION reactos/system32 FOR all)
