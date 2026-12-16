
add_executable(cmdkey cmdkey.c cmdkey.rc)
set_module_type(cmdkey win32cui UNICODE)
target_link_libraries(cmdkey conutils)
add_importlibs(cmdkey advapi32 crypt32 msvcrt kernel32)
add_cd_file(TARGET cmdkey DESTINATION reactos/system32 FOR all)
