# PROJECT:     LiberNT authenticatefam_securefp_ui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for authenticatefam_securefp_ui.dll

add_library(authenticatefam_securefp_ui MODULE
    authenticatefam_securefp_ui.rc)

set_target_properties(authenticatefam_securefp_ui PROPERTIES LINKER_LANGUAGE C)
set_module_type(authenticatefam_securefp_ui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(authenticatefam_securefp_ui xdk)
add_cd_file(TARGET authenticatefam_securefp_ui DESTINATION reactos/system32 FOR all)
