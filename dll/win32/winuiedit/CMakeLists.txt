# PROJECT:     Orosi winuiedit.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for winuiedit.dll

add_rc_deps(winuiedit.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/125.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/126.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/127.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2100.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2101.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2102.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2103.bmp)

add_library(winuiedit MODULE
    winuiedit.rc)

set_target_properties(winuiedit PROPERTIES LINKER_LANGUAGE C)
set_module_type(winuiedit win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(winuiedit xdk)
add_cd_file(TARGET winuiedit DESTINATION reactos/system32 FOR all)
