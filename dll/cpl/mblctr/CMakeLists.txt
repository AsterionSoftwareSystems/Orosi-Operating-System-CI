
spec2def(mblctr.cpl mblctr.spec)
file(GLOB mblctr_rc_deps lang/*.rc)
add_rc_deps(mblctr.rc ${mblctr_rc_deps} ${CMAKE_CURRENT_SOURCE_DIR}/../powercfg/resources/acdc.ico)

add_library(mblctr MODULE
    mblctr.c
    volume.c
    mblctr.rc
    ${CMAKE_CURRENT_BINARY_DIR}/mblctr.def)

set_module_type(mblctr cpl UNICODE)
target_link_libraries(mblctr uuid)
add_importlibs(mblctr powrprof ole32 comctl32 user32 msvcrt kernel32)
add_cd_file(TARGET mblctr DESTINATION reactos/system32 FOR all)
