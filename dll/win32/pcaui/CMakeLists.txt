# PROJECT:     Orosi pcaui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for pcaui.dll

add_rc_deps(pcaui.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/101.bmp)

add_library(pcaui MODULE
    pcaui.rc)

set_target_properties(pcaui PROPERTIES LINKER_LANGUAGE C)
set_module_type(pcaui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(pcaui xdk)
add_cd_file(TARGET pcaui DESTINATION reactos/system32 FOR all)
