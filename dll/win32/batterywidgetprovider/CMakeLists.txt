# PROJECT:     LiberNT batterywidgetprovider.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for batterywidgetprovider.dll

add_library(batterywidgetprovider MODULE
    batterywidgetprovider.rc)

set_target_properties(batterywidgetprovider PROPERTIES LINKER_LANGUAGE C)
set_module_type(batterywidgetprovider win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(batterywidgetprovider xdk)
add_cd_file(TARGET batterywidgetprovider DESTINATION reactos/system32 FOR all)
