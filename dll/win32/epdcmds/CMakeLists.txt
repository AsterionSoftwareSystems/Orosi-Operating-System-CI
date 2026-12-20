# PROJECT:     Orosi epdcmds.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for epdcmds.dll

add_rc_deps(epdcmds.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/30994.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/30996.bmp)

add_library(epdcmds MODULE
    epdcmds.rc)

set_target_properties(epdcmds PROPERTIES LINKER_LANGUAGE C)
set_module_type(epdcmds win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(epdcmds xdk)
add_cd_file(TARGET epdcmds DESTINATION reactos/system32 FOR all)
