# PROJECT:     Orosi keymgr.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for keymgr.dll

add_rc_deps(keymgr.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/452.bmp)

add_library(keymgr MODULE
    keymgr.rc)

set_target_properties(keymgr PROPERTIES LINKER_LANGUAGE C)
set_module_type(keymgr win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(keymgr xdk)
add_cd_file(TARGET keymgr DESTINATION reactos/system32 FOR all)
