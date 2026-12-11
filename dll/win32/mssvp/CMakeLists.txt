# PROJECT:     LiberNT mssvp.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for mssvp.dll

add_rc_deps(mssvp.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/500.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/501.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/502.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/503.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/504.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/505.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/506.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/507.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/508.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/509.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/510.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/511.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/512.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/513.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/514.ico)

add_library(mssvp MODULE
    mssvp.rc)

set_target_properties(mssvp PROPERTIES LINKER_LANGUAGE C)
set_module_type(mssvp win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(mssvp xdk)
add_cd_file(TARGET mssvp DESTINATION reactos/system32 FOR all)
