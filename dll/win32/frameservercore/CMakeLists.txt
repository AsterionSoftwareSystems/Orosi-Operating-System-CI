# PROJECT:     Orosi frameservercore.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for frameservercore.dll

add_rc_deps(frameservercore.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/300.bmp)

add_library(frameservercore MODULE
    frameservercore.rc)

set_target_properties(frameservercore PROPERTIES LINKER_LANGUAGE C)
set_module_type(frameservercore win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(frameservercore xdk)
add_cd_file(TARGET frameservercore DESTINATION reactos/system32 FOR all)
