# PROJECT:     Orosi epdapix.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for epdapix.dll

add_rc_deps(epdapix.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/30994.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/30996.bmp)

add_library(epdapix MODULE
    epdapix.rc)

set_target_properties(epdapix PROPERTIES LINKER_LANGUAGE C)
set_module_type(epdapix win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(epdapix xdk)
add_cd_file(TARGET epdapix DESTINATION reactos/system32 FOR all)
