# PROJECT:     Orosi dxtmsft.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for dxtmsft.dll

add_rc_deps(dxtmsft.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/235.bmp)

add_library(dxtmsft MODULE
    dxtmsft.rc)

set_target_properties(dxtmsft PROPERTIES LINKER_LANGUAGE C)
set_module_type(dxtmsft win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(dxtmsft xdk)
add_cd_file(TARGET dxtmsft DESTINATION reactos/system32 FOR all)
