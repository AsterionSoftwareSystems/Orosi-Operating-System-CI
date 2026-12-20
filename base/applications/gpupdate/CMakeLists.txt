
add_executable(gpupdate gpupdate.c)
set_module_type(gpupdate win32cui UNICODE)
add_importlibs(gpupdate userenv msvcrt kernel32)
add_cd_file(TARGET gpupdate DESTINATION reactos/system32 FOR all)
