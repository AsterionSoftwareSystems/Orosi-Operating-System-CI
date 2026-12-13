# PROJECT:     Orosi esxwdt00.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for esxwdt00.dll

add_rc_deps(esxwdt00.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/102.bmp)

add_library(esxwdt00 MODULE
    esxwdt00.rc)

set_target_properties(esxwdt00 PROPERTIES LINKER_LANGUAGE C)
set_module_type(esxwdt00 win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(esxwdt00 xdk)
add_cd_file(TARGET esxwdt00 DESTINATION reactos/system32 FOR all)
