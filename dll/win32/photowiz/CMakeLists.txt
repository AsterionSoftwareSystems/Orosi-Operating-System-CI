# PROJECT:     LiberNT photowiz.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for photowiz.dll

add_library(photowiz MODULE
    photowiz.rc)

set_target_properties(photowiz PROPERTIES LINKER_LANGUAGE C)
set_module_type(photowiz win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(photowiz xdk)
add_cd_file(TARGET photowiz DESTINATION reactos/system32 FOR all)
