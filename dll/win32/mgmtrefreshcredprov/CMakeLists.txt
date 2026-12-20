# PROJECT:     Orosi mgmtrefreshcredprov.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for mgmtrefreshcredprov.dll

add_rc_deps(mgmtrefreshcredprov.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/100.png)

add_library(mgmtrefreshcredprov MODULE
    mgmtrefreshcredprov.rc)

set_target_properties(mgmtrefreshcredprov PROPERTIES LINKER_LANGUAGE C)
set_module_type(mgmtrefreshcredprov win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(mgmtrefreshcredprov xdk)
add_cd_file(TARGET mgmtrefreshcredprov DESTINATION reactos/system32 FOR all)
