
spec2def(es.dll eventsystem.spec)

add_library(es MODULE
    eventsystem.cpp
    eventsystem.rc
    ${CMAKE_CURRENT_BINARY_DIR}/es.def)

set_module_type(es win32dll UNICODE)
set_entrypoint(es DllMain 12)
add_importlibs(es advapi32 kernel32)
add_cd_file(TARGET es DESTINATION reactos/system32 FOR all)
