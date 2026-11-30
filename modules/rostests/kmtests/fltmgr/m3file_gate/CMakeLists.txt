include_directories(../../include)

list(APPEND M3FILE_GATE_DRV_SOURCE
    ../../kmtest_drv/kmtest_standalone.c
    m3file_gate.c)

add_library(m3filegate_drv MODULE ${M3FILE_GATE_DRV_SOURCE})
set_module_type(m3filegate_drv kernelmodedriver)
target_link_libraries(m3filegate_drv kmtest_printf ${PSEH_LIB})
add_importlibs(m3filegate_drv fltmgr ntoskrnl hal)
target_compile_definitions(m3filegate_drv PRIVATE KMT_STANDALONE_DRIVER)
add_rostests_file(TARGET m3filegate_drv)
