# PROJECT:     Orosi ngccredprov.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for ngccredprov.dll

add_rc_deps(ngccredprov.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1000.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1001.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1002.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1003.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/1016.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/1016.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/1016.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/1017.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/1017.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/1017.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/1018.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/1018.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/1018.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/1019.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/1019.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/1019.svg)

add_library(ngccredprov MODULE
    ngccredprov.rc)

set_target_properties(ngccredprov PROPERTIES LINKER_LANGUAGE C)
set_module_type(ngccredprov win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(ngccredprov xdk)
add_cd_file(TARGET ngccredprov DESTINATION reactos/system32 FOR all)
