# PROJECT:     LiberNT miguiresource.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for miguiresource.dll

add_library(miguiresource MODULE
    miguiresource.rc)

set_target_properties(miguiresource PROPERTIES LINKER_LANGUAGE C)
set_module_type(miguiresource win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(miguiresource xdk)
add_cd_file(TARGET miguiresource DESTINATION reactos/system32 FOR all)
