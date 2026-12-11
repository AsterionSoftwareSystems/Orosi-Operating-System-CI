# PROJECT:     LiberNT windows.sharedpc.credentialprovider.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for windows.sharedpc.credentialprovider.dll

add_library(windows_sharedpc_credentialprovider MODULE
    windows_sharedpc_credentialprovider.rc)

set_target_properties(windows_sharedpc_credentialprovider PROPERTIES LINKER_LANGUAGE C)
set_module_type(windows_sharedpc_credentialprovider win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(windows_sharedpc_credentialprovider xdk)
add_cd_file(TARGET windows_sharedpc_credentialprovider DESTINATION reactos/system32 FOR all)
