# PROJECT:     Orosi networkexplorer.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for networkexplorer.dll (resource receiver, first stage)

add_rc_deps(networkexplorer.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/101.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/102.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/110.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/111.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/112.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/113.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/114.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/115.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/116.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/117.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/118.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/119.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/120.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/121.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/124.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/125.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/127.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/128.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/129.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/res/130.ico)

add_library(networkexplorer MODULE
    networkexplorer.rc)

set_target_properties(networkexplorer PROPERTIES LINKER_LANGUAGE C)
set_module_type(networkexplorer win32dll ENTRYPOINT 0 UNICODE)
add_cd_file(TARGET networkexplorer DESTINATION reactos/system32 FOR all)
