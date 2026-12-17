
add_executable(icacls icacls.cpp icacls.rc)
set_module_type(icacls win32cui UNICODE)
target_link_libraries(icacls conutils cppstl17 cpprt)
add_importlibs(icacls advapi32 msvcrt kernel32)
add_cd_file(TARGET icacls DESTINATION reactos/system32 FOR all)
