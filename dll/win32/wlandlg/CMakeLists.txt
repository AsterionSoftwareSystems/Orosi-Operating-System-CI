# PROJECT:     Orosi wlandlg.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for wlandlg.dll

add_rc_deps(wlandlg.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/503.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/504.bmp)

add_library(wlandlg MODULE
    wlandlg.rc)

set_target_properties(wlandlg PROPERTIES LINKER_LANGUAGE C)
set_module_type(wlandlg win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(wlandlg xdk)
add_cd_file(TARGET wlandlg DESTINATION reactos/system32 FOR all)
