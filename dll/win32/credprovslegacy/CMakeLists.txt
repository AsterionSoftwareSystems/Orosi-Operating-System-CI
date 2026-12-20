# PROJECT:     Orosi credprovslegacy.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for credprovslegacy.dll

add_rc_deps(credprovslegacy.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/17000.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/17542.bmp)

add_library(credprovslegacy MODULE
    credprovslegacy.rc)

set_target_properties(credprovslegacy PROPERTIES LINKER_LANGUAGE C)
set_module_type(credprovslegacy win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(credprovslegacy xdk)
add_cd_file(TARGET credprovslegacy DESTINATION reactos/system32 FOR all)
