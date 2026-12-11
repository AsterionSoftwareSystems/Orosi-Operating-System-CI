# PROJECT:     LiberNT mshtmler.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for mshtmler.dll

add_library(mshtmler MODULE
    mshtmler.rc)

set_target_properties(mshtmler PROPERTIES LINKER_LANGUAGE C)
set_module_type(mshtmler win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(mshtmler xdk)
add_cd_file(TARGET mshtmler DESTINATION reactos/system32 FOR all)
