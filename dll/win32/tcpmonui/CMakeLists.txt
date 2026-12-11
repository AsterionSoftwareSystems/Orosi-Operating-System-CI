# PROJECT:     LiberNT tcpmonui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for tcpmonui.dll

add_library(tcpmonui MODULE
    tcpmonui.rc)

set_target_properties(tcpmonui PROPERTIES LINKER_LANGUAGE C)
set_module_type(tcpmonui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(tcpmonui xdk)
add_cd_file(TARGET tcpmonui DESTINATION reactos/system32 FOR all)
