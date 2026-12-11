
spec2def(filemgmt.dll filemgmt.spec)

list(APPEND SOURCE
    filemgmt.rc
    ${CMAKE_CURRENT_BINARY_DIR}/filemgmt.def)

add_library(filemgmt MODULE ${SOURCE})
set_module_type(filemgmt win32dll ENTRYPOINT 0)
add_dependencies(filemgmt psdk)
add_cd_file(TARGET filemgmt DESTINATION reactos/system32 FOR all)
