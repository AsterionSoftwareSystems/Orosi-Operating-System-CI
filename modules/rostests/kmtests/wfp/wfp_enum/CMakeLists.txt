
include_directories(../../include)

list(APPEND WFPENUM_DRV_SOURCE
    ../../kmtest_drv/kmtest_standalone.c
    wfp_enum.c)

add_library(wfpenum_drv MODULE ${WFPENUM_DRV_SOURCE})
set_module_type(wfpenum_drv kernelmodedriver)
target_link_libraries(wfpenum_drv kmtest_printf ${PSEH_LIB})
add_importlibs(wfpenum_drv fwpkclnt ndis ntoskrnl hal)
target_compile_definitions(wfpenum_drv PRIVATE KMT_STANDALONE_DRIVER NDIS630)
add_rostests_file(TARGET wfpenum_drv)
