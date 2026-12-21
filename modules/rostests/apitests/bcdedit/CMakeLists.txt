
list(APPEND SOURCE
    bcdedit.c
    testlist.c)

add_executable(bcdedit_apitest ${SOURCE})
set_module_type(bcdedit_apitest win32cui)
add_importlibs(bcdedit_apitest msvcrt kernel32)
add_rostests_file(TARGET bcdedit_apitest)
