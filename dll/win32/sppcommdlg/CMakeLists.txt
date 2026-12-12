# PROJECT:     Orosi sppcommdlg.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for sppcommdlg.dll

add_rc_deps(sppcommdlg.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/701.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/703.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/704.bmp)

add_library(sppcommdlg MODULE
    sppcommdlg.rc)

set_target_properties(sppcommdlg PROPERTIES LINKER_LANGUAGE C)
set_module_type(sppcommdlg win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(sppcommdlg xdk)
add_cd_file(TARGET sppcommdlg DESTINATION reactos/system32 FOR all)
