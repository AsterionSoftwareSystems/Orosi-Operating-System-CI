# PROJECT:     Orosi enppui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for enppui.dll

add_rc_deps(enppui.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3010.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/30994.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/30996.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3000.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3002.png)

add_library(enppui MODULE
    enppui.rc)

set_target_properties(enppui PROPERTIES LINKER_LANGUAGE C)
set_module_type(enppui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(enppui xdk)
add_cd_file(TARGET enppui DESTINATION reactos/system32 FOR all)
