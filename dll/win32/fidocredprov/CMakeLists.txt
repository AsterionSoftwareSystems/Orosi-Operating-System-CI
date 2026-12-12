# PROJECT:     Orosi fidocredprov.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for fidocredprov.dll

add_rc_deps(fidocredprov.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/100.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/128.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/128.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/128.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/101.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/120.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/121.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/122.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/123.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/124.png)

add_library(fidocredprov MODULE
    fidocredprov.rc)

set_target_properties(fidocredprov PROPERTIES LINKER_LANGUAGE C)
set_module_type(fidocredprov win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(fidocredprov xdk)
add_cd_file(TARGET fidocredprov DESTINATION reactos/system32 FOR all)
