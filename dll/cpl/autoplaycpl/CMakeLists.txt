
spec2def(autoplaycpl.cpl autoplaycpl.spec)
file(GLOB autoplaycpl_rc_deps lang/*.rc)
add_rc_deps(autoplaycpl.rc ${autoplaycpl_rc_deps} ${CMAKE_CURRENT_SOURCE_DIR}/../../win32/autoplay/res/1.ico)

add_library(autoplaycpl MODULE
    autoplaycpl.c
    autoplaycpl.rc
    ${CMAKE_CURRENT_BINARY_DIR}/autoplaycpl.def)

set_module_type(autoplaycpl cpl UNICODE)
add_importlibs(autoplaycpl advapi32 comctl32 shlwapi user32 gdi32 msvcrt kernel32)
add_cd_file(TARGET autoplaycpl DESTINATION reactos/system32 FOR all)
