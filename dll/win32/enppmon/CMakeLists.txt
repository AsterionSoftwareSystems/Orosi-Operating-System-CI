# PROJECT:     Orosi enppmon.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for enppmon.dll

add_rc_deps(enppmon.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/30994.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/30996.bmp)

add_library(enppmon MODULE
    enppmon.rc)

set_target_properties(enppmon PROPERTIES LINKER_LANGUAGE C)
set_module_type(enppmon win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(enppmon xdk)
add_cd_file(TARGET enppmon DESTINATION reactos/system32 FOR all)
