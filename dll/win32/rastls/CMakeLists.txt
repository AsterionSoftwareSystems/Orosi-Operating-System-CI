# PROJECT:     Orosi rastls.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for rastls.dll

add_rc_deps(rastls.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/119.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/121.bmp)

add_library(rastls MODULE
    rastls.rc)

set_target_properties(rastls PROPERTIES LINKER_LANGUAGE C)
set_module_type(rastls win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(rastls xdk)
add_cd_file(TARGET rastls DESTINATION reactos/system32 FOR all)
