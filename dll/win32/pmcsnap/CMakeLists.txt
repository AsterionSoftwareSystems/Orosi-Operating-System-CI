# PROJECT:     Orosi pmcsnap.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for pmcsnap.dll

add_rc_deps(pmcsnap.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/120.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/121.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/122.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/123.bmp)

add_library(pmcsnap MODULE
    pmcsnap.rc)

set_target_properties(pmcsnap PROPERTIES LINKER_LANGUAGE C)
set_module_type(pmcsnap win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(pmcsnap xdk)
add_cd_file(TARGET pmcsnap DESTINATION reactos/system32 FOR all)
