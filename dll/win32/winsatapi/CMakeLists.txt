# PROJECT:     LiberNT winsatapi.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for winsatapi.dll

add_library(winsatapi MODULE
    winsatapi.rc)

set_target_properties(winsatapi PROPERTIES LINKER_LANGUAGE C)
set_module_type(winsatapi win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(winsatapi xdk)
add_cd_file(TARGET winsatapi DESTINATION reactos/system32 FOR all)
