# PROJECT:     Orosi shacctprofile.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for shacctprofile.dll

add_rc_deps(shacctprofile.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1.bmp)

add_library(shacctprofile MODULE
    shacctprofile.rc)

set_target_properties(shacctprofile PROPERTIES LINKER_LANGUAGE C)
set_module_type(shacctprofile win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(shacctprofile xdk)
add_cd_file(TARGET shacctprofile DESTINATION reactos/system32 FOR all)
