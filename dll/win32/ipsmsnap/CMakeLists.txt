# PROJECT:     Orosi ipsmsnap.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for ipsmsnap.dll

add_rc_deps(ipsmsnap.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/216.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/217.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/NTBANNER.GIF
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/SRVR.BMP
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/SRVRROLL.BMP
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/TOOL.BMP
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/TOOLROLL.BMP
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/WLCM.BMP
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/WLCMROLL.BMP
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/NTBANNER.GIF
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/SRVR.BMP
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/SRVRROLL.BMP
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/TOOL.BMP
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/TOOLROLL.BMP
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/WLCM.BMP
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/WLCMROLL.BMP)

add_library(ipsmsnap MODULE
    ipsmsnap.rc)

set_target_properties(ipsmsnap PROPERTIES LINKER_LANGUAGE C)
set_module_type(ipsmsnap win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(ipsmsnap xdk)
add_cd_file(TARGET ipsmsnap DESTINATION reactos/system32 FOR all)
