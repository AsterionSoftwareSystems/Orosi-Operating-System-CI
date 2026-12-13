# PROJECT:     Orosi workfoldersshell.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for workfoldersshell.dll

add_rc_deps(workfoldersshell.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/115.bmp)

add_library(workfoldersshell MODULE
    workfoldersshell.rc)

set_target_properties(workfoldersshell PROPERTIES LINKER_LANGUAGE C)
set_module_type(workfoldersshell win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(workfoldersshell xdk)
add_cd_file(TARGET workfoldersshell DESTINATION reactos/system32 FOR all)
