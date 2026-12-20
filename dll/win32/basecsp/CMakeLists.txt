# PROJECT:     Orosi basecsp.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for basecsp.dll

add_rc_deps(basecsp.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/134.bmp)

add_library(basecsp MODULE
    basecsp.rc)

set_target_properties(basecsp PROPERTIES LINKER_LANGUAGE C)
set_module_type(basecsp win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(basecsp xdk)
add_cd_file(TARGET basecsp DESTINATION reactos/system32 FOR all)
