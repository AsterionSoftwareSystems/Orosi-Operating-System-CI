
spec2def(pentouch.cpl pentouch.spec)
file(GLOB pentouch_rc_deps lang/*.rc)
add_rc_deps(pentouch.rc ${pentouch_rc_deps} ${CMAKE_CURRENT_SOURCE_DIR}/../main/resources/mouse_pointer.ico)

add_library(pentouch MODULE
    pentouch.c
    pentouch.rc
    ${CMAKE_CURRENT_BINARY_DIR}/pentouch.def)

set_module_type(pentouch cpl UNICODE)
add_importlibs(pentouch advapi32 comctl32 user32 gdi32 msvcrt kernel32)
add_cd_file(TARGET pentouch DESTINATION reactos/system32 FOR all)
