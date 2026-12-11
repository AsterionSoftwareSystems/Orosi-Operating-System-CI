# PROJECT:     LiberNT wiashext.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for wiashext.dll

add_rc_deps(wiashext.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/100.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/101.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/102.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/104.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/105.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/106.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/107.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/108.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/109.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/110.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/111.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/112.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/113.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/114.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/115.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/116.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/117.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/118.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/119.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/120.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/130.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/131.ico)

add_library(wiashext MODULE
    wiashext.rc)

set_target_properties(wiashext PROPERTIES LINKER_LANGUAGE C)
set_module_type(wiashext win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(wiashext xdk)
add_cd_file(TARGET wiashext DESTINATION reactos/system32 FOR all)
