# PROJECT:     Orosi diagperf.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for diagperf.dll (resource-only module; the Windows snap-in code is not part of Orosi)

add_rc_deps(diagperf.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/300.bmp)

add_library(diagperf MODULE
    diagperf.rc)

set_target_properties(diagperf PROPERTIES LINKER_LANGUAGE C)
set_module_type(diagperf win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(diagperf xdk)
add_cd_file(TARGET diagperf DESTINATION reactos/system32 FOR all)
