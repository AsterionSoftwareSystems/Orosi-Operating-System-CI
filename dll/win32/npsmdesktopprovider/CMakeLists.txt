# PROJECT:     LiberNT npsmdesktopprovider.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for npsmdesktopprovider.dll

add_library(npsmdesktopprovider MODULE
    npsmdesktopprovider.rc)

set_target_properties(npsmdesktopprovider PROPERTIES LINKER_LANGUAGE C)
set_module_type(npsmdesktopprovider win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(npsmdesktopprovider xdk)
add_cd_file(TARGET npsmdesktopprovider DESTINATION reactos/system32 FOR all)
