# PROJECT:     Orosi facecredentialprovider.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for facecredentialprovider.dll

add_rc_deps(facecredentialprovider.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1001.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/1101.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/1101.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/1101.svg)

add_library(facecredentialprovider MODULE
    facecredentialprovider.rc)

set_target_properties(facecredentialprovider PROPERTIES LINKER_LANGUAGE C)
set_module_type(facecredentialprovider win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(facecredentialprovider xdk)
add_cd_file(TARGET facecredentialprovider DESTINATION reactos/system32 FOR all)
