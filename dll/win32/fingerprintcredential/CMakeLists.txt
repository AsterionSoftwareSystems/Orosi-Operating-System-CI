# PROJECT:     Orosi fingerprintcredential.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for fingerprintcredential.dll

add_rc_deps(fingerprintcredential.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1001.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/1024.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/1024.svg
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/1024.svg)

add_library(fingerprintcredential MODULE
    fingerprintcredential.rc)

set_target_properties(fingerprintcredential PROPERTIES LINKER_LANGUAGE C)
set_module_type(fingerprintcredential win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(fingerprintcredential xdk)
add_cd_file(TARGET fingerprintcredential DESTINATION reactos/system32 FOR all)
