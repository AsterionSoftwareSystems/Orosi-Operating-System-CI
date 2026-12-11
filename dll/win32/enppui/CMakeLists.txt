# PROJECT:     LiberNT enppui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for enppui.dll

add_library(enppui MODULE
    enppui.rc)

set_target_properties(enppui PROPERTIES LINKER_LANGUAGE C)
set_module_type(enppui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(enppui xdk)
add_cd_file(TARGET enppui DESTINATION reactos/system32 FOR all)
