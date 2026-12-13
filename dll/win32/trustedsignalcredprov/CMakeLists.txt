# PROJECT:     Orosi trustedsignalcredprov.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for trustedsignalcredprov.dll

add_rc_deps(trustedsignalcredprov.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/100.png)

add_library(trustedsignalcredprov MODULE
    trustedsignalcredprov.rc)

set_target_properties(trustedsignalcredprov PROPERTIES LINKER_LANGUAGE C)
set_module_type(trustedsignalcredprov win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(trustedsignalcredprov xdk)
add_cd_file(TARGET trustedsignalcredprov DESTINATION reactos/system32 FOR all)
