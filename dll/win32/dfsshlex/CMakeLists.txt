# PROJECT:     Orosi dfsshlex.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for dfsshlex.dll

add_rc_deps(dfsshlex.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/200.bmp)

add_library(dfsshlex MODULE
    dfsshlex.rc)

set_target_properties(dfsshlex PROPERTIES LINKER_LANGUAGE C)
set_module_type(dfsshlex win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(dfsshlex xdk)
add_cd_file(TARGET dfsshlex DESTINATION reactos/system32 FOR all)
