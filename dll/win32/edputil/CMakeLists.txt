# PROJECT:     Orosi edputil.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for edputil.dll

add_rc_deps(edputil.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1100.bmp)

add_library(edputil MODULE
    edputil.rc)

set_target_properties(edputil PROPERTIES LINKER_LANGUAGE C)
set_module_type(edputil win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(edputil xdk)
add_cd_file(TARGET edputil DESTINATION reactos/system32 FOR all)
