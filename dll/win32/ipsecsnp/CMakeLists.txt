# PROJECT:     Orosi ipsecsnp.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for ipsecsnp.dll

add_rc_deps(ipsecsnp.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/202.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/203.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/216.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/217.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/228.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/230.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/231.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/232.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/233.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/234.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/235.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/236.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/237.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/238.bmp)

add_library(ipsecsnp MODULE
    ipsecsnp.rc)

set_target_properties(ipsecsnp PROPERTIES LINKER_LANGUAGE C)
set_module_type(ipsecsnp win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(ipsecsnp xdk)
add_cd_file(TARGET ipsecsnp DESTINATION reactos/system32 FOR all)
