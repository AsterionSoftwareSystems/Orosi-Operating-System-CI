include_directories(../include)

add_library(fsrtlsectorinfo_drv MODULE
    ../kmtest_drv/kmtest_standalone.c
    FsRtlSectorInfo_drv.c)
set_module_type(fsrtlsectorinfo_drv kernelmodedriver)
target_link_libraries(fsrtlsectorinfo_drv kmtest_printf ${PSEH_LIB})
add_importlibs(fsrtlsectorinfo_drv ntoskrnl hal)
target_compile_definitions(fsrtlsectorinfo_drv PRIVATE KMT_STANDALONE_DRIVER)
add_rostests_file(TARGET fsrtlsectorinfo_drv)
