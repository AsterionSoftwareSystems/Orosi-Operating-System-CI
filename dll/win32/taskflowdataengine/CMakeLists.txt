# PROJECT:     Orosi taskflowdataengine.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for taskflowdataengine.dll

add_rc_deps(taskflowdataengine.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4.png)

add_library(taskflowdataengine MODULE
    taskflowdataengine.rc)

set_target_properties(taskflowdataengine PROPERTIES LINKER_LANGUAGE C)
set_module_type(taskflowdataengine win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(taskflowdataengine xdk)
add_cd_file(TARGET taskflowdataengine DESTINATION reactos/system32 FOR all)
