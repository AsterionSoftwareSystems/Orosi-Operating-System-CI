# PROJECT:     Orosi npsmdesktopprovider.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for npsmdesktopprovider.dll

add_rc_deps(npsmdesktopprovider.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/9929.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/9930.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/9931.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/9932.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/9933.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/9934.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/9935.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/9936.bmp)

add_library(npsmdesktopprovider MODULE
    npsmdesktopprovider.rc)

set_target_properties(npsmdesktopprovider PROPERTIES LINKER_LANGUAGE C)
set_module_type(npsmdesktopprovider win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(npsmdesktopprovider xdk)
add_cd_file(TARGET npsmdesktopprovider DESTINATION reactos/system32 FOR all)
