# PROJECT:     LiberNT autoplay.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for autoplay.dll

add_rc_deps(autoplay.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1.ico)

add_library(autoplay MODULE
    autoplay.rc)

set_target_properties(autoplay PROPERTIES LINKER_LANGUAGE C)
set_module_type(autoplay win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(autoplay xdk)
add_cd_file(TARGET autoplay DESTINATION reactos/system32 FOR all)
