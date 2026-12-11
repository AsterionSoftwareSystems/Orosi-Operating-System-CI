# PROJECT:     LiberNT webauthn.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for webauthn.dll

add_library(webauthn MODULE
    webauthn.rc)

set_target_properties(webauthn PROPERTIES LINKER_LANGUAGE C)
set_module_type(webauthn win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(webauthn xdk)
add_cd_file(TARGET webauthn DESTINATION reactos/system32 FOR all)
