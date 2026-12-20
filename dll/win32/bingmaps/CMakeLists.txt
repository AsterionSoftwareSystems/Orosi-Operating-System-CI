# PROJECT:     Orosi bingmaps.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for bingmaps.dll

add_rc_deps(bingmaps.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/201.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/202.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/300.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/301.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/302.png)

add_library(bingmaps MODULE
    bingmaps.rc)

set_target_properties(bingmaps PROPERTIES LINKER_LANGUAGE C)
set_module_type(bingmaps win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(bingmaps xdk)
add_cd_file(TARGET bingmaps DESTINATION reactos/system32 FOR all)
