
spec2def(nsisvc.dll nsisvc.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    nsisvc.c
    precomp.h)

add_library(nsisvc MODULE
    ${SOURCE}
    nsisvc.rc
    ${CMAKE_CURRENT_BINARY_DIR}/nsisvc.def)

set_module_type(nsisvc win32dll UNICODE)
target_link_libraries(nsisvc wine)
add_importlibs(nsisvc advapi32 msvcrt kernel32 ntdll)
add_pch(nsisvc precomp.h SOURCE)
add_cd_file(TARGET nsisvc DESTINATION reactos/system32 FOR all)
