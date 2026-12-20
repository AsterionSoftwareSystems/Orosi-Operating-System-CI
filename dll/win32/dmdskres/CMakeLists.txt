
spec2def(dmdskres.dll dmdskres.spec)

list(APPEND SOURCE
    dmdskres.rc
    ${CMAKE_CURRENT_BINARY_DIR}/dmdskres.def)

add_library(dmdskres MODULE ${SOURCE})
set_module_type(dmdskres win32dll ENTRYPOINT 0)
add_dependencies(dmdskres psdk)
add_cd_file(TARGET dmdskres DESTINATION reactos/system32 FOR all)
