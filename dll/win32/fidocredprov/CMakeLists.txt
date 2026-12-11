# PROJECT:     LiberNT fidocredprov.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for fidocredprov.dll

add_library(fidocredprov MODULE
    fidocredprov.rc)

set_target_properties(fidocredprov PROPERTIES LINKER_LANGUAGE C)
set_module_type(fidocredprov win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(fidocredprov xdk)
add_cd_file(TARGET fidocredprov DESTINATION reactos/system32 FOR all)
