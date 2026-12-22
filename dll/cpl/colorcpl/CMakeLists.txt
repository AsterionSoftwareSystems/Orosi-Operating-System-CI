
spec2def(colorcpl.cpl colorcpl.spec)
file(GLOB colorcpl_rc_deps lang/*.rc)
add_rc_deps(colorcpl.rc ${colorcpl_rc_deps} ${CMAKE_CURRENT_SOURCE_DIR}/../desk/resources/applet.ico)

add_library(colorcpl MODULE
    colorcpl.c
    colorcpl.rc
    ${CMAKE_CURRENT_BINARY_DIR}/colorcpl.def)

set_module_type(colorcpl cpl UNICODE)
add_importlibs(colorcpl mscms comdlg32 comctl32 shell32 winspool gdi32 user32 advapi32 msvcrt kernel32)
add_cd_file(TARGET colorcpl DESTINATION reactos/system32 FOR all)
