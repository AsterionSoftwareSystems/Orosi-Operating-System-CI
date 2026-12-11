# PROJECT:     LiberNT netcenter.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for netcenter.dll

add_rc_deps(netcenter.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/14.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/15.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/16.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/17.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/18.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/19.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/22.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/27.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/28.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/8.ico)

add_library(netcenter MODULE
    netcenter.rc)

set_target_properties(netcenter PROPERTIES LINKER_LANGUAGE C)
set_module_type(netcenter win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(netcenter xdk)
add_cd_file(TARGET netcenter DESTINATION reactos/system32 FOR all)
