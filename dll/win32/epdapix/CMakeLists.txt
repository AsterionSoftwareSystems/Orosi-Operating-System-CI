# PROJECT:     LiberNT epdapix.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for epdapix.dll

add_library(epdapix MODULE
    epdapix.rc)

set_target_properties(epdapix PROPERTIES LINKER_LANGUAGE C)
set_module_type(epdapix win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(epdapix xdk)
add_cd_file(TARGET epdapix DESTINATION reactos/system32 FOR all)
