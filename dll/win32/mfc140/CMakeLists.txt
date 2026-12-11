# PROJECT:     LiberNT mfc140.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for mfc140.dll

add_library(mfc140 MODULE
    mfc140.rc)

set_target_properties(mfc140 PROPERTIES LINKER_LANGUAGE C)
set_module_type(mfc140 win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(mfc140 xdk)
add_cd_file(TARGET mfc140 DESTINATION reactos/system32 FOR all)
