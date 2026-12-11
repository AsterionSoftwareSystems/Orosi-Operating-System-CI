# PROJECT:     LiberNT uireng.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for uireng.dll

add_library(uireng MODULE
    uireng.rc)

set_target_properties(uireng PROPERTIES LINKER_LANGUAGE C)
set_module_type(uireng win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(uireng xdk)
add_cd_file(TARGET uireng DESTINATION reactos/system32 FOR all)
