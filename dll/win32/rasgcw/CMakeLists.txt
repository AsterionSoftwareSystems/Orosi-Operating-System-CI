# PROJECT:     Orosi rasgcw.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for rasgcw.dll

add_rc_deps(rasgcw.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/7001.bmp)

add_library(rasgcw MODULE
    rasgcw.rc)

set_target_properties(rasgcw PROPERTIES LINKER_LANGUAGE C)
set_module_type(rasgcw win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(rasgcw xdk)
add_cd_file(TARGET rasgcw DESTINATION reactos/system32 FOR all)
