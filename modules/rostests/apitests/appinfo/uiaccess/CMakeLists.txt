
add_executable(appinfo_uiaccess uiaccess.c uiaccess.rc)
set_module_type(appinfo_uiaccess win32cui UNICODE)
add_importlibs(appinfo_uiaccess advapi32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET appinfo_uiaccess)

add_executable(appinfo_uiaccessra uiaccess.c uiaccessra.rc)
set_module_type(appinfo_uiaccessra win32cui UNICODE)
add_importlibs(appinfo_uiaccessra advapi32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET appinfo_uiaccessra)
