# PROJECT:     Orosi msctfuimanager.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for msctfuimanager.dll

add_rc_deps(msctfuimanager.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/16150.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/16151.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/16156.jpg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/16157.jpg)

add_library(msctfuimanager MODULE
    msctfuimanager.rc)

set_target_properties(msctfuimanager PROPERTIES LINKER_LANGUAGE C)
set_module_type(msctfuimanager win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(msctfuimanager xdk)
add_cd_file(TARGET msctfuimanager DESTINATION reactos/system32 FOR all)
