
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl ${CMAKE_CURRENT_BINARY_DIR})
add_rpc_files(server ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/appinfo.idl)
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/wlsecdesk.idl)
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/wine/irpcss.idl)
spec2def(appinfo.dll appinfo.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    appinfo.c
    autoelev.c
    comact.c
    launch.c
    precomp.h)

add_library(appinfo MODULE
    ${SOURCE}
    appinfo.rc
    ${CMAKE_CURRENT_BINARY_DIR}/appinfo_s.c
    ${CMAKE_CURRENT_BINARY_DIR}/appinfo_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/wlsecdesk_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/irpcss_c.c
    ${CMAKE_CURRENT_BINARY_DIR}/appinfo.def)

set_module_type(appinfo win32dll UNICODE)
target_link_libraries(appinfo svcdesk til wine ${PSEH_LIB})
add_importlibs(appinfo userenv user32 win32u advapi32 bcrypt version wintrust crypt32 rpcrt4 msvcrt kernel32 ntdll)
add_pch(appinfo precomp.h SOURCE)
add_cd_file(TARGET appinfo DESTINATION reactos/system32 FOR all)
