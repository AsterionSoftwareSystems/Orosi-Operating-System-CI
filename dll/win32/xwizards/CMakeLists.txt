# PROJECT:     LiberNT xwizards.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for xwizards.dll

add_rc_deps(xwizards.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/10000.ico)

add_library(xwizards MODULE
    xwizards.rc)

set_target_properties(xwizards PROPERTIES LINKER_LANGUAGE C)
set_module_type(xwizards win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(xwizards xdk)
add_cd_file(TARGET xwizards DESTINATION reactos/system32 FOR all)
