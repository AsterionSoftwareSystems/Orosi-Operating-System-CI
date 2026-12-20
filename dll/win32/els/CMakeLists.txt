# PROJECT:     Orosi els.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for els.dll

add_rc_deps(els.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_TOOLBAR.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/100.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/101.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/102.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/309.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/310.bmp)

add_library(els MODULE
    els.rc)

set_target_properties(els PROPERTIES LINKER_LANGUAGE C)
set_module_type(els win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(els xdk)
add_cd_file(TARGET els DESTINATION reactos/system32 FOR all)
