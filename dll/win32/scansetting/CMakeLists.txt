# PROJECT:     Orosi scansetting.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for scansetting.dll

add_rc_deps(scansetting.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/103.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/105.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/106.bmp)

add_library(scansetting MODULE
    scansetting.rc)

set_target_properties(scansetting PROPERTIES LINKER_LANGUAGE C)
set_module_type(scansetting win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(scansetting xdk)
add_cd_file(TARGET scansetting DESTINATION reactos/system32 FOR all)
