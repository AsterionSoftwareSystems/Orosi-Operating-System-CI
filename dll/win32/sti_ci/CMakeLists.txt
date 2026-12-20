# PROJECT:     Orosi sti_ci.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for sti_ci.dll

add_rc_deps(sti_ci.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1001.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1010.bmp)

add_library(sti_ci MODULE
    sti_ci.rc)

set_target_properties(sti_ci PROPERTIES LINKER_LANGUAGE C)
set_module_type(sti_ci win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(sti_ci xdk)
add_cd_file(TARGET sti_ci DESTINATION reactos/system32 FOR all)
