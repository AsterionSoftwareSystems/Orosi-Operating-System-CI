# PROJECT:     Orosi mmres.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for mmres.dll

add_rc_deps(mmres.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3004.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3010.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3011.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3012.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3013.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3014.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3015.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3016.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3017.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3018.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3019.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3020.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3021.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3030.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3031.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3050.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3051.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3052.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/240.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/241.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/242.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/243.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/246.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/247.png)

add_library(mmres MODULE
    mmres.rc)

set_target_properties(mmres PROPERTIES LINKER_LANGUAGE C)
set_module_type(mmres win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(mmres xdk)
add_cd_file(TARGET mmres DESTINATION reactos/system32 FOR all)
