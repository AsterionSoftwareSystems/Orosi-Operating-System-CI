# PROJECT:     LiberNT l2nacp.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for l2nacp.dll

add_library(l2nacp MODULE
    l2nacp.rc)

set_target_properties(l2nacp PROPERTIES LINKER_LANGUAGE C)
set_module_type(l2nacp win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(l2nacp xdk)
add_cd_file(TARGET l2nacp DESTINATION reactos/system32 FOR all)
