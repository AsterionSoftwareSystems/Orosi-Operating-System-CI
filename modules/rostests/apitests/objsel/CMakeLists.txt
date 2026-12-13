
list(APPEND SOURCE
    InvokeDialog.c
    testlist.c)

add_executable(objsel_apitest ${SOURCE})
target_link_libraries(objsel_apitest wine uuid ${PSEH_LIB})
set_module_type(objsel_apitest win32cui)
add_importlibs(objsel_apitest ole32 oleaut32 advapi32 user32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET objsel_apitest)
