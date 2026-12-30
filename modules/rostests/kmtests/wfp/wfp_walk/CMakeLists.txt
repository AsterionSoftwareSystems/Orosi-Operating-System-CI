
include_directories(../../include)

list(APPEND WFPWALK_DRV_SOURCE
    ../../kmtest_drv/kmtest_standalone.c
    wfp_walk.c)

add_library(wfpwalk_drv MODULE ${WFPWALK_DRV_SOURCE})
set_module_type(wfpwalk_drv kernelmodedriver)
target_link_libraries(wfpwalk_drv kmtest_printf ${PSEH_LIB})
add_importlibs(wfpwalk_drv fwpkclnt ndis ntoskrnl hal)
target_compile_definitions(wfpwalk_drv PRIVATE KMT_STANDALONE_DRIVER NDIS630)
add_rostests_file(TARGET wfpwalk_drv)

# Second process for the redirect cases
add_executable(wfpwalk_child wfp_walk_child.c)
set_module_type(wfpwalk_child win32cui UNICODE)
add_importlibs(wfpwalk_child ws2_32 msvcrt kernel32)
add_rostests_file(TARGET wfpwalk_child)
