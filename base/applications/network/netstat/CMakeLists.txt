
add_executable(netstat netstat.c netstat.rc)
set_module_type(netstat win32cui UNICODE)
target_include_directories(netstat PRIVATE ${REACTOS_SOURCE_DIR}/sdk/include)
target_link_libraries(netstat conutils uuid)
add_importlibs(netstat ws2_32 snmpapi iphlpapi nsi msvcrt kernel32 ntdll)
add_cd_file(TARGET netstat DESTINATION reactos/system32 FOR all)
