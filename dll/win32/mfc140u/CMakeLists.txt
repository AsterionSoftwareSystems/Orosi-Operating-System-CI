# PROJECT:     LiberNT mfc140u.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for mfc140u.dll

add_library(mfc140u MODULE
    mfc140u.rc)

set_target_properties(mfc140u PROPERTIES LINKER_LANGUAGE C)
set_module_type(mfc140u win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(mfc140u xdk)
add_cd_file(TARGET mfc140u DESTINATION reactos/system32 FOR all)
