# PROJECT:     Orosi winsatapi.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for winsatapi.dll

add_rc_deps(winsatapi.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/211.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/212.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/221.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/222.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/111.png)

add_library(winsatapi MODULE
    winsatapi.rc)

set_target_properties(winsatapi PROPERTIES LINKER_LANGUAGE C)
set_module_type(winsatapi win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(winsatapi xdk)
add_cd_file(TARGET winsatapi DESTINATION reactos/system32 FOR all)
