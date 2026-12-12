# PROJECT:     Orosi apds.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for apds.dll

add_rc_deps(apds.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/ALERTSET_WARNING.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/EXPCOL_IMGS.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/HH_PPEIC.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/INFO.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/SEARCHBOXIMAGE.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/TOP_OF_PAGE_ARROW.PNG)

add_library(apds MODULE
    apds.rc)

set_target_properties(apds PROPERTIES LINKER_LANGUAGE C)
set_module_type(apds win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(apds xdk)
add_cd_file(TARGET apds DESTINATION reactos/system32 FOR all)
