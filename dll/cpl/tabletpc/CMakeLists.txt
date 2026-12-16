
spec2def(tabletpc.cpl tabletpc.spec)
file(GLOB tabletpc_rc_deps lang/*.rc)
add_rc_deps(tabletpc.rc ${tabletpc_rc_deps} ${CMAKE_CURRENT_SOURCE_DIR}/../desk/resources/applet.ico)

add_library(tabletpc MODULE
    tabletpc.c
    tabletpc.rc
    ${CMAKE_CURRENT_BINARY_DIR}/tabletpc.def)

set_module_type(tabletpc cpl UNICODE)
add_importlibs(tabletpc comctl32 user32 msvcrt kernel32)
add_cd_file(TARGET tabletpc DESTINATION reactos/system32 FOR all)
