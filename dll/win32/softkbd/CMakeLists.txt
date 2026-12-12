# PROJECT:     Orosi softkbd.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for softkbd.dll

add_rc_deps(softkbd.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_ALT.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_ALTGR.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_APPS.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_BACK.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_CAPITAL.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_CLOSE.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_CONTROL.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_DELETE.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_DOWN.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_ESC.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_ICON.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_JPNBACK.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_JPNRETURN.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_LEFT.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_RETURN.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_RIGHT.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_SHIFT.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_TAB.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_UP.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/IDB_WINLOGO.bmp)

add_library(softkbd MODULE
    softkbd.rc)

set_target_properties(softkbd PROPERTIES LINKER_LANGUAGE C)
set_module_type(softkbd win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(softkbd xdk)
add_cd_file(TARGET softkbd DESTINATION reactos/system32 FOR all)
