# PROJECT:     Orosi ddputils.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for ddputils.dll

add_rc_deps(ddputils.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_APPICON_16X.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_APPICON_32X.bmp)

add_library(ddputils MODULE
    ddputils.rc)

set_target_properties(ddputils PROPERTIES LINKER_LANGUAGE C)
set_module_type(ddputils win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(ddputils xdk)
add_cd_file(TARGET ddputils DESTINATION reactos/system32 FOR all)
