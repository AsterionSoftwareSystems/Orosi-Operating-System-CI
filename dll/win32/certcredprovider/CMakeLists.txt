# PROJECT:     Orosi certcredprovider.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for certcredprovider.dll

add_rc_deps(certcredprovider.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/101.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/103.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/104.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/105.bmp)

add_library(certcredprovider MODULE
    certcredprovider.rc)

set_target_properties(certcredprovider PROPERTIES LINKER_LANGUAGE C)
set_module_type(certcredprovider win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(certcredprovider xdk)
add_cd_file(TARGET certcredprovider DESTINATION reactos/system32 FOR all)
