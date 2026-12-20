# PROJECT:     Orosi cryptuiwizard.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for cryptuiwizard.dll

add_rc_deps(cryptuiwizard.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/313.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/314.bmp)

add_library(cryptuiwizard MODULE
    cryptuiwizard.rc)

set_target_properties(cryptuiwizard PROPERTIES LINKER_LANGUAGE C)
set_module_type(cryptuiwizard win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(cryptuiwizard xdk)
add_cd_file(TARGET cryptuiwizard DESTINATION reactos/system32 FOR all)
