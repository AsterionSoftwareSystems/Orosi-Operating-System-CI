# PROJECT:     LiberNT fsquirt.exe resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for fsquirt.exe

add_rc_deps(fsquirt.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/107.ico)

add_library(fsquirt MODULE
    fsquirt.rc)

set_target_properties(fsquirt PROPERTIES LINKER_LANGUAGE C)
set_module_type(fsquirt win32gui ENTRYPOINT 0 UNICODE)
add_dependencies(fsquirt xdk)
add_cd_file(TARGET fsquirt DESTINATION reactos/system32 FOR all)
