# PROJECT:     LiberNT srchadmin.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for srchadmin.dll

add_library(srchadmin MODULE
    srchadmin.rc)

set_target_properties(srchadmin PROPERTIES LINKER_LANGUAGE C)
set_module_type(srchadmin win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(srchadmin xdk)
add_cd_file(TARGET srchadmin DESTINATION reactos/system32 FOR all)
