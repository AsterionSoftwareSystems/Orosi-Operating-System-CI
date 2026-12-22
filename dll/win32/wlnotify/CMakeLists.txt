
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl)
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/sens.idl)
spec2def(wlnotify.dll wlnotify.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    scard.c
    schedsvc.c
    senssvc.c
    termserv.c
    wlballoon.c
    wlnotify.c
    precomp.h)

add_library(wlnotify MODULE
    ${SOURCE}
    wlnotify.rc
    ${CMAKE_CURRENT_BINARY_DIR}/sens_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/wlnotify.def)

set_module_type(wlnotify win32dll UNICODE ENTRYPOINT DllMain 12)
target_link_libraries(wlnotify wine ${PSEH_LIB})
add_importlibs(wlnotify advapi32 rpcrt4 kernel32 ntdll)
add_pch(wlnotify precomp.h SOURCE)
add_cd_file(TARGET wlnotify DESTINATION reactos/system32 FOR all)
