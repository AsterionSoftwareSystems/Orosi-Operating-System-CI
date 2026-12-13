# PROJECT:     Orosi mdminst.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for mdminst.dll

add_rc_deps(mdminst.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/101.bmp)

add_library(mdminst MODULE
    mdminst.rc)

set_target_properties(mdminst PROPERTIES LINKER_LANGUAGE C)
set_module_type(mdminst win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(mdminst xdk)
add_cd_file(TARGET mdminst DESTINATION reactos/system32 FOR all)
