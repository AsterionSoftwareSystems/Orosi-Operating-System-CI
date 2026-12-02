
add_executable(appinfo_autoelev autoelev.c autoelev.rc)
set_module_type(appinfo_autoelev win32cui UNICODE)
add_importlibs(appinfo_autoelev advapi32 msvcrt kernel32)
add_rostests_file(TARGET appinfo_autoelev)
