# PROJECT:     Orosi wincredui.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for wincredui.dll

add_rc_deps(wincredui.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1101.bmp)

add_library(wincredui MODULE
    wincredui.rc)

set_target_properties(wincredui PROPERTIES LINKER_LANGUAGE C)
set_module_type(wincredui win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(wincredui xdk)
add_cd_file(TARGET wincredui DESTINATION reactos/system32 FOR all)
