# PROJECT:     Orosi usercpl.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for usercpl.dll

add_rc_deps(usercpl.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/5.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/7.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/8.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/9.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/10.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/11.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/12.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/13.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/14.png)

add_library(usercpl MODULE
    usercpl.rc)

set_target_properties(usercpl PROPERTIES LINKER_LANGUAGE C)
set_module_type(usercpl win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(usercpl xdk)
add_cd_file(TARGET usercpl DESTINATION reactos/system32 FOR all)
