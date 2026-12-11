# PROJECT:     LiberNT wdc.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for wdc.dll

add_library(wdc MODULE
    wdc.rc)

set_target_properties(wdc PROPERTIES LINKER_LANGUAGE C)
set_module_type(wdc win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(wdc xdk)
add_cd_file(TARGET wdc DESTINATION reactos/system32 FOR all)
