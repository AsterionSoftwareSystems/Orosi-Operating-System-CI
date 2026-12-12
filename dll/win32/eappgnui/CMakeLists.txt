# PROJECT:     Orosi eappgnui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for eappgnui.dll

add_rc_deps(eappgnui.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1678.bmp)

add_library(eappgnui MODULE
    eappgnui.rc)

set_target_properties(eappgnui PROPERTIES LINKER_LANGUAGE C)
set_module_type(eappgnui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(eappgnui xdk)
add_cd_file(TARGET eappgnui DESTINATION reactos/system32 FOR all)
