# PROJECT:     Orosi wvc.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for wvc.dll

add_rc_deps(wvc.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1002.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1000.gif
    ${CMAKE_CURRENT_SOURCE_DIR}/res/11002.gif
    ${CMAKE_CURRENT_SOURCE_DIR}/res/11005.gif)

add_library(wvc MODULE
    wvc.rc)

set_target_properties(wvc PROPERTIES LINKER_LANGUAGE C)
set_module_type(wvc win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(wvc xdk)
add_cd_file(TARGET wvc DESTINATION reactos/system32 FOR all)
