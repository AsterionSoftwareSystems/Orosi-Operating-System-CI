# PROJECT:     LiberNT mfc140d.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for mfc140d.dll

add_library(mfc140d MODULE
    mfc140d.rc)

set_target_properties(mfc140d PROPERTIES LINKER_LANGUAGE C)
set_module_type(mfc140d win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(mfc140d xdk)
add_cd_file(TARGET mfc140d DESTINATION reactos/system32 FOR all)
