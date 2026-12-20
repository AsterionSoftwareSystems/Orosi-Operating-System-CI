# PROJECT:     Orosi dskquoui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for dskquoui.dll

add_rc_deps(dskquoui.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1046.avi)

add_library(dskquoui MODULE
    dskquoui.rc)

set_target_properties(dskquoui PROPERTIES LINKER_LANGUAGE C)
set_module_type(dskquoui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(dskquoui xdk)
add_cd_file(TARGET dskquoui DESTINATION reactos/system32 FOR all)
