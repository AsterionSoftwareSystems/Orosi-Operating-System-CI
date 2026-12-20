# PROJECT:     Orosi webcamui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for webcamui.dll

add_rc_deps(webcamui.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/300.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/310.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/311.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/390.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/405.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/410.png)

add_library(webcamui MODULE
    webcamui.rc)

set_target_properties(webcamui PROPERTIES LINKER_LANGUAGE C)
set_module_type(webcamui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(webcamui xdk)
add_cd_file(TARGET webcamui DESTINATION reactos/system32 FOR all)
