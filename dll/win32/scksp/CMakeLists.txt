# PROJECT:     Orosi scksp.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for scksp.dll

add_rc_deps(scksp.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/134.bmp)

add_library(scksp MODULE
    scksp.rc)

set_target_properties(scksp PROPERTIES LINKER_LANGUAGE C)
set_module_type(scksp win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(scksp xdk)
add_cd_file(TARGET scksp DESTINATION reactos/system32 FOR all)
