# PROJECT:     Orosi diagcpl.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for diagcpl.dll

add_rc_deps(diagcpl.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/512.bmp)

add_library(diagcpl MODULE
    diagcpl.rc)

set_target_properties(diagcpl PROPERTIES LINKER_LANGUAGE C)
set_module_type(diagcpl win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(diagcpl xdk)
add_cd_file(TARGET diagcpl DESTINATION reactos/system32 FOR all)
