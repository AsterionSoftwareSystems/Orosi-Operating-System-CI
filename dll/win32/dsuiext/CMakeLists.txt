# PROJECT:     LiberNT dsuiext.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for dsuiext.dll

add_rc_deps(dsuiext.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4096.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4097.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4098.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4099.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4100.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4102.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4106.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4108.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4110.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4111.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4112.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4113.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4114.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4115.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4116.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4117.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4118.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4119.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4120.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4121.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4122.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4123.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4124.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4125.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4126.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4127.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4128.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4129.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4130.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4131.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4132.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4133.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4134.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4135.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4136.ico \
    ${CMAKE_CURRENT_SOURCE_DIR}/res/4137.ico)

add_library(dsuiext MODULE
    dsuiext.rc)

set_target_properties(dsuiext PROPERTIES LINKER_LANGUAGE C)
set_module_type(dsuiext win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(dsuiext xdk)
add_cd_file(TARGET dsuiext DESTINATION reactos/system32 FOR all)
