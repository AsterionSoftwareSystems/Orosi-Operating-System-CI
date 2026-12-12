# PROJECT:     Orosi certenrollui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for certenrollui.dll

add_rc_deps(certenrollui.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/202.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/203.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/204.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/205.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/206.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/207.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/208.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/209.bmp)

add_library(certenrollui MODULE
    certenrollui.rc)

set_target_properties(certenrollui PROPERTIES LINKER_LANGUAGE C)
set_module_type(certenrollui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(certenrollui xdk)
add_cd_file(TARGET certenrollui DESTINATION reactos/system32 FOR all)
