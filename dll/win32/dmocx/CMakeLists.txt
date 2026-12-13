# PROJECT:     Orosi dmocx.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for dmocx.dll

add_rc_deps(dmocx.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1.bmp)

add_library(dmocx MODULE
    dmocx.rc)

set_target_properties(dmocx PROPERTIES LINKER_LANGUAGE C)
set_module_type(dmocx win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(dmocx xdk)
add_cd_file(TARGET dmocx DESTINATION reactos/system32 FOR all)
