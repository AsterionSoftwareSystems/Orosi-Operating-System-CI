# PROJECT:     LiberNT racpldlg.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for racpldlg.dll

add_library(racpldlg MODULE
    racpldlg.rc)

set_target_properties(racpldlg PROPERTIES LINKER_LANGUAGE C)
set_module_type(racpldlg win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(racpldlg xdk)
add_cd_file(TARGET racpldlg DESTINATION reactos/system32 FOR all)
