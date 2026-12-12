# PROJECT:     Orosi miguiresource.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for miguiresource.dll

add_rc_deps(miguiresource.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/501.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/502.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/503.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/601.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/602.bmp)

add_library(miguiresource MODULE
    miguiresource.rc)

set_target_properties(miguiresource PROPERTIES LINKER_LANGUAGE C)
set_module_type(miguiresource win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(miguiresource xdk)
add_cd_file(TARGET miguiresource DESTINATION reactos/system32 FOR all)
