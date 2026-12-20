
spec2def(uexfat.dll uexfat.spec)

list(APPEND SOURCE
    uexfat.c
    uexfat.rc
    ${CMAKE_CURRENT_BINARY_DIR}/uexfat.def)

add_library(uexfat MODULE ${SOURCE})
set_module_type(uexfat nativedll)
target_link_libraries(uexfat exfatlib)
add_importlibs(uexfat ntdll)
add_cd_file(TARGET uexfat DESTINATION reactos/system32 FOR all)
