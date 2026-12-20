# PROJECT:     Orosi rastlsext.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for rastlsext.dll

add_rc_deps(rastlsext.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/119.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/121.bmp)

add_library(rastlsext MODULE
    rastlsext.rc)

set_target_properties(rastlsext PROPERTIES LINKER_LANGUAGE C)
set_module_type(rastlsext win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(rastlsext xdk)
add_cd_file(TARGET rastlsext DESTINATION reactos/system32 FOR all)
