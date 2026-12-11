# PROJECT:     LiberNT accessibilitycpl.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for accessibilitycpl.dll

add_rc_deps(accessibilitycpl.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/320.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/321.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/322.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/323.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/324.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/325.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/326.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/327.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/328.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/329.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/338.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/340.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/401.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/402.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/403.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/404.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/405.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/406.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/407.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/408.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/409.ico)

add_library(accessibilitycpl MODULE
    accessibilitycpl.rc)

set_target_properties(accessibilitycpl PROPERTIES LINKER_LANGUAGE C)
set_module_type(accessibilitycpl win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(accessibilitycpl xdk)
add_cd_file(TARGET accessibilitycpl DESTINATION reactos/system32 FOR all)
