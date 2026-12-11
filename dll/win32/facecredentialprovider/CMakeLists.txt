# PROJECT:     LiberNT facecredentialprovider.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for facecredentialprovider.dll

add_library(facecredentialprovider MODULE
    facecredentialprovider.rc)

set_target_properties(facecredentialprovider PROPERTIES LINKER_LANGUAGE C)
set_module_type(facecredentialprovider win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(facecredentialprovider xdk)
add_cd_file(TARGET facecredentialprovider DESTINATION reactos/system32 FOR all)
