
spec2def(objsel.dll objsel.spec)

list(APPEND SOURCE
    src/objsel.c
    src/picker_core.c
    src/picker_data.c
    src/picker_dialog.c)

add_library(objsel MODULE
    ${SOURCE}
    objsel.rc
    ${CMAKE_CURRENT_BINARY_DIR}/objsel.def)

set_module_type(objsel win32dll UNICODE)
target_include_directories(objsel PRIVATE src)
add_idl_reg_scripts(objsel registry objsel_classes.idl)
target_link_libraries(objsel uuid wine_dll_register)
add_importlibs(objsel comctl32 netapi32 oleaut32 ole32 advapi32 user32 gdi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET objsel DESTINATION reactos/system32 FOR all)
