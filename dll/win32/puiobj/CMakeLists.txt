# PROJECT:     Orosi puiobj.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for puiobj.dll

add_rc_deps(puiobj.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/101.bmp)

add_library(puiobj MODULE
    puiobj.rc)

set_target_properties(puiobj PROPERTIES LINKER_LANGUAGE C)
set_module_type(puiobj win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(puiobj xdk)
add_cd_file(TARGET puiobj DESTINATION reactos/system32 FOR all)
