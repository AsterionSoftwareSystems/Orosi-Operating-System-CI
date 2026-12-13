# PROJECT:     Orosi mfc42u.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for mfc42u.dll

add_rc_deps(mfc42u.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/26567.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/32384.bmp)

add_library(mfc42u MODULE
    mfc42u.rc)

set_target_properties(mfc42u PROPERTIES LINKER_LANGUAGE C)
set_module_type(mfc42u win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(mfc42u xdk)
add_cd_file(TARGET mfc42u DESTINATION reactos/system32 FOR all)
