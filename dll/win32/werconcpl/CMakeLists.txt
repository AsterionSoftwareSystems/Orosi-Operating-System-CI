# PROJECT:     LiberNT werconcpl.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for werconcpl.dll

add_library(werconcpl MODULE
    werconcpl.rc)

set_target_properties(werconcpl PROPERTIES LINKER_LANGUAGE C)
set_module_type(werconcpl win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(werconcpl xdk)
add_cd_file(TARGET werconcpl DESTINATION reactos/system32 FOR all)
