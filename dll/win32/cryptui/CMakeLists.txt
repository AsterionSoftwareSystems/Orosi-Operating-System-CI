
spec2def(cryptui.dll cryptui.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    main.c
    ${CMAKE_CURRENT_BINARY_DIR}/cryptui_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/cryptui.def)

add_rc_deps(cryptui.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/cert.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/certerror.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/certheader.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/certwarning.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/certwatermark.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/checks.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/smallicons.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/305.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/306.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/307.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/308.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/309.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/311.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/315.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/316.bmp)

add_library(cryptui MODULE ${SOURCE} cryptui.rc)
set_module_type(cryptui win32dll)
target_compile_definitions(cryptui PRIVATE _WINE)
target_link_libraries(cryptui uuid wine oldnames wine_dll_register)
add_delay_importlibs(cryptui urlmon wintrust)
add_importlibs(cryptui user32 ole32 crypt32 gdi32 advapi32 comctl32 comdlg32 msvcrt kernel32 ntdll)
add_cd_file(TARGET cryptui DESTINATION reactos/system32 FOR all)
set_wine_module_FIXME(cryptui) # CORE-5743: No ARRAY_SIZE macro
