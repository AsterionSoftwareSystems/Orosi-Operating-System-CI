# PROJECT:     LiberNT uiribbon.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for uiribbon.dll

add_library(uiribbon MODULE
    uiribbon.rc)

set_target_properties(uiribbon PROPERTIES LINKER_LANGUAGE C)
set_module_type(uiribbon win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(uiribbon xdk)
add_cd_file(TARGET uiribbon DESTINATION reactos/system32 FOR all)
