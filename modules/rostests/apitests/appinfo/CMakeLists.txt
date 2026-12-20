
add_subdirectory(autoelev)
add_subdirectory(uiaccess)

include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl ${CMAKE_CURRENT_BINARY_DIR})
add_rpc_files(client ${REACTOS_SOURCE_DIR}/sdk/include/reactos/idl/appinfo.idl)

list(APPEND SOURCE
    Elevation.c
    ManifestLevel.c)

list(APPEND PCH_SKIP_SOURCE
    testlist.c
    ${CMAKE_CURRENT_BINARY_DIR}/appinfo_c.c)

add_executable(appinfo_apitest
    ${SOURCE}
    ${PCH_SKIP_SOURCE})

target_link_libraries(appinfo_apitest til wine ${PSEH_LIB})
set_module_type(appinfo_apitest win32cui)
add_importlibs(appinfo_apitest advapi32 bcrypt version netapi32 shell32 user32 userenv rpcrt4 msvcrt kernel32 ntdll)
add_pch(appinfo_apitest precomp.h "${PCH_SKIP_SOURCE}")
add_dependencies(appinfo_apitest appinfo_autoelev appinfo_uiaccess appinfo_uiaccessra)
add_rostests_file(TARGET appinfo_apitest)
