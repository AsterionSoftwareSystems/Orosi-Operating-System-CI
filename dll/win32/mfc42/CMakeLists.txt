# PROJECT:     Orosi mfc42.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for mfc42.dll

add_rc_deps(mfc42.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/26567.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/32384.bmp)

add_library(mfc42 MODULE
    mfc42.rc)

set_target_properties(mfc42 PROPERTIES LINKER_LANGUAGE C)
set_module_type(mfc42 win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(mfc42 xdk)
add_cd_file(TARGET mfc42 DESTINATION reactos/system32 FOR all)
