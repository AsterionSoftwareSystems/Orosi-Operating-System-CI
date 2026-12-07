# The Wine-derived C cryptdlg (Maarten Lankhorst, Juan Lang; LGPL-2.1-or-later),
# superseded by the C++ module in the parent directory. Kept as an Orosi platform
# component: cryptdlg_classic.dll in system32\orosi_platform. Nothing imports it
# and setup does not register it.

spec2def(cryptdlg_classic.dll cryptdlg.spec)

list(APPEND CLASSIC_SOURCE
    main.c
    ${CMAKE_CURRENT_BINARY_DIR}/cryptdlg_classic_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/cryptdlg_classic.def)

add_library(cryptdlg_classic MODULE ${CLASSIC_SOURCE} cryptdlg.rc)
set_module_type(cryptdlg_classic win32dll)
target_compile_definitions(cryptdlg_classic PRIVATE _CRYPTDLG_)
target_link_libraries(cryptdlg_classic wine)
add_importlibs(cryptdlg_classic advapi32 user32 crypt32 cryptui wintrust msvcrt kernel32 ntdll)
add_cd_file(TARGET cryptdlg_classic DESTINATION reactos/system32/orosi_platform FOR all)
set_wine_module(cryptdlg_classic)
