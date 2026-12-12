# PROJECT:     Orosi daotpcredentialprovider.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for daotpcredentialprovider.dll

add_rc_deps(daotpcredentialprovider.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2000.bmp)

add_library(daotpcredentialprovider MODULE
    daotpcredentialprovider.rc)

set_target_properties(daotpcredentialprovider PROPERTIES LINKER_LANGUAGE C)
set_module_type(daotpcredentialprovider win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(daotpcredentialprovider xdk)
add_cd_file(TARGET daotpcredentialprovider DESTINATION reactos/system32 FOR all)
