# PROJECT:     Orosi wlidcredprov.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for wlidcredprov.dll

add_rc_deps(wlidcredprov.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/101.bmp)

add_library(wlidcredprov MODULE
    wlidcredprov.rc)

set_target_properties(wlidcredprov PROPERTIES LINKER_LANGUAGE C)
set_module_type(wlidcredprov win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(wlidcredprov xdk)
add_cd_file(TARGET wlidcredprov DESTINATION reactos/system32 FOR all)
