# PROJECT:     Orosi pnpui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for pnpui.dll

add_rc_deps(pnpui.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/103.bmp)

add_library(pnpui MODULE
    pnpui.rc)

set_target_properties(pnpui PROPERTIES LINKER_LANGUAGE C)
set_module_type(pnpui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(pnpui xdk)
add_cd_file(TARGET pnpui DESTINATION reactos/system32 FOR all)
