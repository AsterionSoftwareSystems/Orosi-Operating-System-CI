# PROJECT:     Orosi dmdlgs.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for dmdlgs.dll

add_rc_deps(dmdlgs.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/104.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/105.bmp)

add_library(dmdlgs MODULE
    dmdlgs.rc)

set_target_properties(dmdlgs PROPERTIES LINKER_LANGUAGE C)
set_module_type(dmdlgs win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(dmdlgs xdk)
add_cd_file(TARGET dmdlgs DESTINATION reactos/system32 FOR all)
