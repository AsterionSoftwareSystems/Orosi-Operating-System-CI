
list(APPEND SOURCE
    itemdlg_ofn.c
    testlist.c)

add_executable(comdlg32_apitest ${SOURCE})
set_module_type(comdlg32_apitest win32cui)
add_importlibs(comdlg32_apitest comdlg32 comctl32 shlwapi user32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET comdlg32_apitest)
