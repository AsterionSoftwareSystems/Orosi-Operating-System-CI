# PROJECT:     Orosi racpldlg.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for racpldlg.dll

add_rc_deps(racpldlg.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1001.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1002.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1003.png)

add_library(racpldlg MODULE
    racpldlg.rc)

set_target_properties(racpldlg PROPERTIES LINKER_LANGUAGE C)
set_module_type(racpldlg win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(racpldlg xdk)
add_cd_file(TARGET racpldlg DESTINATION reactos/system32 FOR all)
