# PROJECT:     Orosi discoveryoverlay.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for discoveryoverlay.dll

add_rc_deps(discoveryoverlay.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/205.bmp)

add_library(discoveryoverlay MODULE
    discoveryoverlay.rc)

set_target_properties(discoveryoverlay PROPERTIES LINKER_LANGUAGE C)
set_module_type(discoveryoverlay win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(discoveryoverlay xdk)
add_cd_file(TARGET discoveryoverlay DESTINATION reactos/system32 FOR all)
