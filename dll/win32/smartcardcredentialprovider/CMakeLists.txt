# PROJECT:     LiberNT smartcardcredentialprovider.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for smartcardcredentialprovider.dll

add_library(smartcardcredentialprovider MODULE
    smartcardcredentialprovider.rc)

set_target_properties(smartcardcredentialprovider PROPERTIES LINKER_LANGUAGE C)
set_module_type(smartcardcredentialprovider win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(smartcardcredentialprovider xdk)
add_cd_file(TARGET smartcardcredentialprovider DESTINATION reactos/system32 FOR all)
