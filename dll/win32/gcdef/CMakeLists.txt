# PROJECT:     Orosi gcdef.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for gcdef.dll

add_rc_deps(gcdef.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/115.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/127.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/129.bmp)

add_library(gcdef MODULE
    gcdef.rc)

set_target_properties(gcdef PROPERTIES LINKER_LANGUAGE C)
set_module_type(gcdef win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(gcdef xdk)
add_cd_file(TARGET gcdef DESTINATION reactos/system32 FOR all)
