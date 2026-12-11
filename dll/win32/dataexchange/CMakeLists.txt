# PROJECT:     LiberNT dataexchange.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for dataexchange.dll

add_library(dataexchange MODULE
    dataexchange.rc)

set_target_properties(dataexchange PROPERTIES LINKER_LANGUAGE C)
set_module_type(dataexchange win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(dataexchange xdk)
add_cd_file(TARGET dataexchange DESTINATION reactos/system32 FOR all)
