# PROJECT:     Orosi cngcredui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for cngcredui.dll

add_rc_deps(cngcredui.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/101.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/102.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/103.bmp)

add_library(cngcredui MODULE
    cngcredui.rc)

set_target_properties(cngcredui PROPERTIES LINKER_LANGUAGE C)
set_module_type(cngcredui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(cngcredui xdk)
add_cd_file(TARGET cngcredui DESTINATION reactos/system32 FOR all)
