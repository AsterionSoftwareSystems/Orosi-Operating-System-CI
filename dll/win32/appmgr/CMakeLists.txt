# PROJECT:     Orosi appmgr.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for appmgr.dll (resource-only module; the Windows snap-in code is not part of Orosi)

add_rc_deps(appmgr.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/202.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/203.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/207.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/219.bmp)

add_library(appmgr MODULE
    appmgr.rc)

set_target_properties(appmgr PROPERTIES LINKER_LANGUAGE C)
set_module_type(appmgr win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(appmgr xdk)
add_cd_file(TARGET appmgr DESTINATION reactos/system32 FOR all)
