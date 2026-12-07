
list(APPEND SOURCE
    brand.c
    brand.h
    osinfo.c
    winver.c
    winver_p.h)

add_executable(winver_classic ${SOURCE} winver.rc)
add_pch(winver_classic winver_p.h SOURCE)
set_module_type(winver_classic win32gui UNICODE)
add_importlibs(winver_classic advapi32 user32 shell32 comctl32 msvcrt kernel32)
add_cd_file(TARGET winver_classic DESTINATION reactos/system32/orosi_platform FOR all)
