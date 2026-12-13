# PROJECT:     Orosi hptcpmui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for hptcpmui.dll

add_rc_deps(hptcpmui.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/108.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/109.bmp)

add_library(hptcpmui MODULE
    hptcpmui.rc)

set_target_properties(hptcpmui PROPERTIES LINKER_LANGUAGE C)
set_module_type(hptcpmui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(hptcpmui xdk)
add_cd_file(TARGET hptcpmui DESTINATION reactos/system32 FOR all)
