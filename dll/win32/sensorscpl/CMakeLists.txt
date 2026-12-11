# PROJECT:     LiberNT sensorscpl.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for sensorscpl.dll

add_rc_deps(sensorscpl.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1000.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1001.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1002.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1003.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1004.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1005.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1006.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1007.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1008.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1009.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1010.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1011.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1012.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1013.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1014.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1015.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1016.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1017.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/50.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/51.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/52.ico)

add_library(sensorscpl MODULE
    sensorscpl.rc)

set_target_properties(sensorscpl PROPERTIES LINKER_LANGUAGE C)
set_module_type(sensorscpl win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(sensorscpl xdk)
add_cd_file(TARGET sensorscpl DESTINATION reactos/system32 FOR all)
