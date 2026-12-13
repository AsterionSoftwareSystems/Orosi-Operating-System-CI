add_executable(plasvc plasvc.c plasvc.rc)
set_module_type(plasvc win32cui UNICODE)
add_importlibs(plasvc pdh advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET plasvc DESTINATION reactos/system32 FOR all)
add_registry_inf(plasvc_reg.inf)

# The service must not act on objects other users can control: the regression the VM legs run as an administrator.
# It creates and removes C:\plasec-* and C:\PerfLogs, so it travels with the tests (rostests payload), not in the OS.
add_executable(plasec_tests plasec_tests.c)
set_module_type(plasec_tests win32cui UNICODE)
add_importlibs(plasec_tests shlwapi advapi32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET plasec_tests)
