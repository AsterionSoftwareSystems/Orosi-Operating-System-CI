
spec2def(troubleshoot.cpl troubleshoot.spec)
file(GLOB troubleshoot_rc_deps lang/*.rc)
add_rc_deps(troubleshoot.rc ${troubleshoot_rc_deps} ${CMAKE_CURRENT_SOURCE_DIR}/../hdwwiz/resources/search.ico)

add_library(troubleshoot MODULE
    troubleshoot.c
    troubleshoot.rc
    ${CMAKE_CURRENT_BINARY_DIR}/troubleshoot.def)

set_module_type(troubleshoot cpl UNICODE)
target_link_libraries(troubleshoot uuid)
add_importlibs(troubleshoot iphlpapi winspool shell32 advapi32 ole32 comctl32 user32 msvcrt kernel32)
add_cd_file(TARGET troubleshoot DESTINATION reactos/system32 FOR all)
