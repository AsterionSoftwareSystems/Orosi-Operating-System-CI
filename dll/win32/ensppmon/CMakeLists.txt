# PROJECT:     Orosi ensppmon.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for ensppmon.dll

add_rc_deps(ensppmon.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/30994.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/30996.bmp)

add_library(ensppmon MODULE
    ensppmon.rc)

set_target_properties(ensppmon PROPERTIES LINKER_LANGUAGE C)
set_module_type(ensppmon win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(ensppmon xdk)
add_cd_file(TARGET ensppmon DESTINATION reactos/system32 FOR all)
