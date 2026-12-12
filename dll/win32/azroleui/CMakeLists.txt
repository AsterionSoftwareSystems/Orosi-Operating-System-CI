# PROJECT:     Orosi azroleui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for azroleui.dll (resource-only module; the Windows snap-in code is not part of Orosi)

add_rc_deps(azroleui.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/103.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/104.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/180.bmp)

add_library(azroleui MODULE
    azroleui.rc)

set_target_properties(azroleui PROPERTIES LINKER_LANGUAGE C)
set_module_type(azroleui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(azroleui xdk)
add_cd_file(TARGET azroleui DESTINATION reactos/system32 FOR all)
