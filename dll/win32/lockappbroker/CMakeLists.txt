# PROJECT:     LiberNT lockappbroker.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for lockappbroker.dll

add_library(lockappbroker MODULE
    lockappbroker.rc)

set_target_properties(lockappbroker PROPERTIES LINKER_LANGUAGE C)
set_module_type(lockappbroker win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(lockappbroker xdk)
add_cd_file(TARGET lockappbroker DESTINATION reactos/system32 FOR all)
