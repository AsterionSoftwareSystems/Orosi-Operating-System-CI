# PROJECT:     LiberNT wiadefui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for wiadefui.dll

add_library(wiadefui MODULE
    wiadefui.rc)

set_target_properties(wiadefui PROPERTIES LINKER_LANGUAGE C)
set_module_type(wiadefui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(wiadefui xdk)
add_cd_file(TARGET wiadefui DESTINATION reactos/system32 FOR all)
