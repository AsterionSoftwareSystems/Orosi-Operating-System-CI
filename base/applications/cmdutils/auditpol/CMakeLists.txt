
add_executable(auditpol auditpol.cpp auditpol.rc)
set_module_type(auditpol win32cui UNICODE)
target_link_libraries(auditpol cppstl17 cpprt)
add_importlibs(auditpol advapi32 user32 kernel32 ucrtbase)
add_cd_file(TARGET auditpol DESTINATION reactos/system32 FOR all)
