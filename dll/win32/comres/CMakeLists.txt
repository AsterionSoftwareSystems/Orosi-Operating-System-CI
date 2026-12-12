# PROJECT:     Orosi comres.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for comres.dll

add_rc_deps(comres.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2360.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2855.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2856.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2857.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2858.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2859.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2860.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2861.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2862.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2863.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2864.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2865.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2866.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2867.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2868.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2869.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2870.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/808.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/809.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/802.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/803.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/806.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/807.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1115.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2361.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2362.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2363.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2364.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2365.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2366.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2367.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2368.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2369.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2370.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/2371.bmp)

add_library(comres MODULE
    comres.rc)

set_target_properties(comres PROPERTIES LINKER_LANGUAGE C)
set_module_type(comres win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(comres xdk)
add_cd_file(TARGET comres DESTINATION reactos/system32 FOR all)
