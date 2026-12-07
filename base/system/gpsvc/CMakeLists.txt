
spec2def(gpsvc.dll gpsvc.spec)

add_library(gpsvc MODULE
    gpsvc.c
    gpsvc.rc
    ${CMAKE_CURRENT_BINARY_DIR}/gpsvc.def)

set_module_type(gpsvc win32dll UNICODE)
add_importlibs(gpsvc gpedit userenv advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET gpsvc DESTINATION reactos/system32 FOR all)
