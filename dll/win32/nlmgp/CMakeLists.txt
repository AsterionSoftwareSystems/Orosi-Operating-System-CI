# PROJECT:     LiberNT nlmgp.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for nlmgp.dll

add_library(nlmgp MODULE
    nlmgp.rc)

set_target_properties(nlmgp PROPERTIES LINKER_LANGUAGE C)
set_module_type(nlmgp win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(nlmgp xdk)
add_cd_file(TARGET nlmgp DESTINATION reactos/system32 FOR all)
