# PROJECT:     Orosi tpmcompc.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for tpmcompc.dll

add_rc_deps(tpmcompc.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/501.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/502.bmp)

add_library(tpmcompc MODULE
    tpmcompc.rc)

set_target_properties(tpmcompc PROPERTIES LINKER_LANGUAGE C)
set_module_type(tpmcompc win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(tpmcompc xdk)
add_cd_file(TARGET tpmcompc DESTINATION reactos/system32 FOR all)
