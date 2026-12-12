# PROJECT:     Orosi webauthn.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for webauthn.dll

add_rc_deps(webauthn.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/96.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/96.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/96.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/97.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/97.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/97.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/98.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/98.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/98.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/99.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/99.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/99.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/100.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/100.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/100.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/128.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/128.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/128.svg)

add_library(webauthn MODULE
    webauthn.rc)

set_target_properties(webauthn PROPERTIES LINKER_LANGUAGE C)
set_module_type(webauthn win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(webauthn xdk)
add_cd_file(TARGET webauthn DESTINATION reactos/system32 FOR all)
