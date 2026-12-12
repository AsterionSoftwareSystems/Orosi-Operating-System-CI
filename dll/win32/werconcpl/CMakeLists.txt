# PROJECT:     Orosi werconcpl.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for werconcpl.dll

add_rc_deps(werconcpl.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/3.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/7.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/8.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/9.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/10.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/11.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/BACKGROUND_GRADIENT.JPG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/BACKGROUND_GRADIENT.JPG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/BACKGROUND_GRADIENT.JPG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/BULLET.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/BULLET.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/BULLET.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/en-US/INFOICON.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-MX/INFOICON.PNG
    ${CMAKE_CURRENT_SOURCE_DIR}/res/es-ES/INFOICON.PNG)

add_library(werconcpl MODULE
    werconcpl.rc)

set_target_properties(werconcpl PROPERTIES LINKER_LANGUAGE C)
set_module_type(werconcpl win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(werconcpl xdk)
add_cd_file(TARGET werconcpl DESTINATION reactos/system32 FOR all)
