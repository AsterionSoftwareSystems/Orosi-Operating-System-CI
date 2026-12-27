
include_directories(../../include)

list(APPEND WFPVALUES_DRV_SOURCE
    ../../kmtest_drv/kmtest_standalone.c
    wfp_values.c)

add_library(wfpvalues_drv MODULE ${WFPVALUES_DRV_SOURCE})
set_module_type(wfpvalues_drv kernelmodedriver)
target_link_libraries(wfpvalues_drv kmtest_printf ${PSEH_LIB})
add_importlibs(wfpvalues_drv fwpkclnt ndis ntoskrnl hal)
target_compile_definitions(wfpvalues_drv PRIVATE KMT_STANDALONE_DRIVER NDIS630)
add_rostests_file(TARGET wfpvalues_drv)
