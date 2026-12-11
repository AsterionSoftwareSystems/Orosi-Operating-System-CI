# PROJECT:     LiberNT mfc140ud.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for mfc140ud.dll

add_library(mfc140ud MODULE
    mfc140ud.rc)

set_target_properties(mfc140ud PROPERTIES LINKER_LANGUAGE C)
set_module_type(mfc140ud win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(mfc140ud xdk)
add_cd_file(TARGET mfc140ud DESTINATION reactos/system32 FOR all)
