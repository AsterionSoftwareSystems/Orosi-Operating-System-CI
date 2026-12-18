list(APPEND SOURCE
    AccessCheck.c
    ContextGroups.c
    testlist.c)

add_executable(authz_apitest ${SOURCE})
target_link_libraries(authz_apitest wine ${PSEH_LIB})
set_module_type(authz_apitest win32cui)
add_importlibs(authz_apitest authz advapi32 netapi32 msvcrt kernel32 ntdll)
add_pch(authz_apitest "${REACTOS_SOURCE_DIR}/modules/rostests/apitests/apitest.h" SOURCE)
add_rostests_file(TARGET authz_apitest)
