# PROJECT:     LiberNT webcheck.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for webcheck.dll

add_library(webcheck MODULE
    webcheck.rc)

set_target_properties(webcheck PROPERTIES LINKER_LANGUAGE C)
set_module_type(webcheck win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(webcheck xdk)
add_cd_file(TARGET webcheck DESTINATION reactos/system32 FOR all)
