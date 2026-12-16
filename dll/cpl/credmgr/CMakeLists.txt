
spec2def(credmgr.cpl credmgr.spec)
file(GLOB credmgr_rc_deps lang/*.rc)
add_rc_deps(credmgr.rc ${credmgr_rc_deps} ${CMAKE_CURRENT_SOURCE_DIR}/../main/resources/lock_key.ico)

add_library(credmgr MODULE
    credmgr.c
    credmgr.rc
    ${CMAKE_CURRENT_BINARY_DIR}/credmgr.def)

set_module_type(credmgr cpl UNICODE)
add_importlibs(credmgr advapi32 secur32 credui shell32 comctl32 user32 gdi32 msvcrt kernel32)
add_cd_file(TARGET credmgr DESTINATION reactos/system32 FOR all)
