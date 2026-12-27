
include_directories(../../include)

list(APPEND WFPIDENT_DRV_SOURCE
    ../../kmtest_drv/kmtest_standalone.c
    wfp_ident.c)

add_library(wfpident_drv MODULE ${WFPIDENT_DRV_SOURCE})
set_module_type(wfpident_drv kernelmodedriver)
target_link_libraries(wfpident_drv kmtest_printf ${PSEH_LIB})
add_importlibs(wfpident_drv fwpkclnt ndis ntoskrnl hal)
target_compile_definitions(wfpident_drv PRIVATE KMT_STANDALONE_DRIVER NDIS630)
add_rostests_file(TARGET wfpident_drv)
