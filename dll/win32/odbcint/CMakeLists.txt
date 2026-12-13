# PROJECT:     Orosi odbcint.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for odbcint.dll

add_rc_deps(odbcint.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1538.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1539.bmp)

add_library(odbcint MODULE
    odbcint.rc)

set_target_properties(odbcint PROPERTIES LINKER_LANGUAGE C)
set_module_type(odbcint win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(odbcint xdk)
add_cd_file(TARGET odbcint DESTINATION reactos/system32 FOR all)
