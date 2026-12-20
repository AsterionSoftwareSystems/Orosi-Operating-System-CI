
spec2def(mmcndmgr.dll mmcndmgr.spec)

list(APPEND SOURCE
    mmcndmgr.rc
    ${CMAKE_CURRENT_BINARY_DIR}/mmcndmgr.def)

add_library(mmcndmgr MODULE ${SOURCE})
set_module_type(mmcndmgr win32dll ENTRYPOINT 0)
add_dependencies(mmcndmgr psdk)
add_cd_file(TARGET mmcndmgr DESTINATION reactos/system32 FOR all)
