# LiberNTUpdateSvc: the SYSTEM-only online servicing broker for TIL operations.
# This target is intentionally not installed by the ISO until the servicing
# bootstrap has staged and self-tested the service binary.

include_directories(${REACTOS_SOURCE_DIR}/base/system/servicing/libservicing)

add_executable(LiberNTUpdateSvc service.c)
set_module_type(LiberNTUpdateSvc win32cui UNICODE)
target_link_libraries(LiberNTUpdateSvc libservicing)
add_importlibs(LiberNTUpdateSvc advapi32 crypt32 wintrust msvcrt kernel32 ntdll)

add_executable(liberntupdate_service_apitest apitest.c)
set_module_type(liberntupdate_service_apitest win32cui UNICODE)
target_link_libraries(liberntupdate_service_apitest libservicing)
add_importlibs(liberntupdate_service_apitest advapi32 wintrust msvcrt kernel32 ntdll)
