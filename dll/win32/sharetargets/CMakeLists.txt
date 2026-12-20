# PROJECT:     Orosi sharetargets.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for sharetargets.dll

add_rc_deps(sharetargets.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/102.png)

add_library(sharetargets MODULE
    sharetargets.rc)

set_target_properties(sharetargets PROPERTIES LINKER_LANGUAGE C)
set_module_type(sharetargets win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(sharetargets xdk)
add_cd_file(TARGET sharetargets DESTINATION reactos/system32 FOR all)
