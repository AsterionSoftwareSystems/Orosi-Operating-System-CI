# PROJECT:     LiberNT spwizimg.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for spwizimg.dll

add_library(spwizimg MODULE
    spwizimg.rc)

set_target_properties(spwizimg PROPERTIES LINKER_LANGUAGE C)
set_module_type(spwizimg win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(spwizimg xdk)
add_cd_file(TARGET spwizimg DESTINATION reactos/system32 FOR all)
