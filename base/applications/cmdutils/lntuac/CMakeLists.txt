
add_executable(lntuac lntuac.c lntuac.rc)
set_module_type(lntuac win32cui UNICODE)
add_importlibs(lntuac advapi32 msvcrt kernel32)
add_cd_file(TARGET lntuac DESTINATION reactos/system32 FOR all)
