# PROJECT:     LiberNT edgehtml.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for edgehtml.dll

add_library(edgehtml MODULE
    edgehtml.rc)

set_target_properties(edgehtml PROPERTIES LINKER_LANGUAGE C)
set_module_type(edgehtml win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(edgehtml xdk)
add_cd_file(TARGET edgehtml DESTINATION reactos/system32 FOR all)
