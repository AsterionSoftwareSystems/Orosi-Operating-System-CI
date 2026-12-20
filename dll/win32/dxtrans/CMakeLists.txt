# PROJECT:     Orosi dxtrans.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for dxtrans.dll

add_rc_deps(dxtrans.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/200.bmp)

add_library(dxtrans MODULE
    dxtrans.rc)

set_target_properties(dxtrans PROPERTIES LINKER_LANGUAGE C)
set_module_type(dxtrans win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(dxtrans xdk)
add_cd_file(TARGET dxtrans DESTINATION reactos/system32 FOR all)
