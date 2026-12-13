# PROJECT:     Orosi dsquery.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for dsquery.dll

add_rc_deps(dsquery.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/150.avi
    ${CMAKE_CURRENT_SOURCE_DIR}/res/154.avi)

add_library(dsquery MODULE
    dsquery.rc)

set_target_properties(dsquery PROPERTIES LINKER_LANGUAGE C)
set_module_type(dsquery win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(dsquery xdk)
add_cd_file(TARGET dsquery DESTINATION reactos/system32 FOR all)
