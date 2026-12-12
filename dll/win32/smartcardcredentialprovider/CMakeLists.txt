# PROJECT:     Orosi smartcardcredentialprovider.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for smartcardcredentialprovider.dll

add_rc_deps(smartcardcredentialprovider.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/901.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1901.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/1904.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/1904.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/1904.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/1905.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/1905.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/1905.svg)

add_library(smartcardcredentialprovider MODULE
    smartcardcredentialprovider.rc)

set_target_properties(smartcardcredentialprovider PROPERTIES LINKER_LANGUAGE C)
set_module_type(smartcardcredentialprovider win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(smartcardcredentialprovider xdk)
add_cd_file(TARGET smartcardcredentialprovider DESTINATION reactos/system32 FOR all)
