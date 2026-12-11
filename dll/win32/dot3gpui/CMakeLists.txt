# PROJECT:     LiberNT dot3gpui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for dot3gpui.dll

add_library(dot3gpui MODULE
    dot3gpui.rc)

set_target_properties(dot3gpui PROPERTIES LINKER_LANGUAGE C)
set_module_type(dot3gpui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(dot3gpui xdk)
add_cd_file(TARGET dot3gpui DESTINATION reactos/system32 FOR all)
