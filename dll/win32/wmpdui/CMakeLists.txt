# PROJECT:     Orosi wmpdui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for wmpdui.dll (resource receiver, first stage)

add_rc_deps(wmpdui.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/101.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1011.bmp)

add_library(wmpdui MODULE
    wmpdui.rc)

set_target_properties(wmpdui PROPERTIES LINKER_LANGUAGE C)
set_module_type(wmpdui win32dll ENTRYPOINT 0 UNICODE)
add_cd_file(TARGET wmpdui DESTINATION reactos/system32 FOR all)
