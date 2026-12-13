# PROJECT:     Orosi raschapext.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for raschapext.dll

add_rc_deps(raschapext.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1678.bmp)

add_library(raschapext MODULE
    raschapext.rc)

set_target_properties(raschapext PROPERTIES LINKER_LANGUAGE C)
set_module_type(raschapext win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(raschapext xdk)
add_cd_file(TARGET raschapext DESTINATION reactos/system32 FOR all)
