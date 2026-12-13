# PROJECT:     Orosi miracastreceiver.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for miracastreceiver.dll

add_rc_deps(miracastreceiver.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/DEFAULTWIDICURSORIMAGE.png)

add_library(miracastreceiver MODULE
    miracastreceiver.rc)

set_target_properties(miracastreceiver PROPERTIES LINKER_LANGUAGE C)
set_module_type(miracastreceiver win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(miracastreceiver xdk)
add_cd_file(TARGET miracastreceiver DESTINATION reactos/system32 FOR all)
