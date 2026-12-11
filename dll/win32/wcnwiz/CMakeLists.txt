# PROJECT:     LiberNT wcnwiz.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for wcnwiz.dll

add_library(wcnwiz MODULE
    wcnwiz.rc)

set_target_properties(wcnwiz PROPERTIES LINKER_LANGUAGE C)
set_module_type(wcnwiz win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(wcnwiz xdk)
add_cd_file(TARGET wcnwiz DESTINATION reactos/system32 FOR all)
