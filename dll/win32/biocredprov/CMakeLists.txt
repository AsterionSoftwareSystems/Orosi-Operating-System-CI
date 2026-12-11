# PROJECT:     LiberNT biocredprov.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for biocredprov.dll

add_library(biocredprov MODULE
    biocredprov.rc)

set_target_properties(biocredprov PROPERTIES LINKER_LANGUAGE C)
set_module_type(biocredprov win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(biocredprov xdk)
add_cd_file(TARGET biocredprov DESTINATION reactos/system32 FOR all)
