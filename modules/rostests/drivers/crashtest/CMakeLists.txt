
add_library(crashtest MODULE crashtest_drv.c)
set_module_type(crashtest kernelmodedriver)
target_link_libraries(crashtest wdmsec)
add_importlibs(crashtest ntoskrnl hal)
add_rostests_file(TARGET crashtest)

add_executable(crashctl crashctl.c)
set_module_type(crashctl win32cui UNICODE)
add_importlibs(crashctl advapi32 msvcrt kernel32)
add_rostests_file(TARGET crashctl)
