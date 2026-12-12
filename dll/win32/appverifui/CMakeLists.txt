# PROJECT:     Orosi appverifui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for appverifui.dll

add_rc_deps(appverifui.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3002.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3003.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3004.bmp)

add_library(appverifui MODULE
    appverifui.rc)

set_target_properties(appverifui PROPERTIES LINKER_LANGUAGE C)
set_module_type(appverifui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(appverifui xdk)
add_cd_file(TARGET appverifui DESTINATION reactos/system32 FOR all)
