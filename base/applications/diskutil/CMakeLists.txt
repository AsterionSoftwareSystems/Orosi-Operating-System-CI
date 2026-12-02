
list(APPEND SOURCE
    confirm.cpp
    firstaid.cpp
    main.cpp
    model.cpp
    theme.cpp
    views.cpp
    app.h)

file(GLOB diskutil_rc_deps res/*.* lang/*.rc)
add_rc_deps(diskutil.rc ${diskutil_rc_deps})
add_executable(diskutil ${SOURCE} diskutil.rc)
set_property(TARGET diskutil PROPERTY CXX_STANDARD 17)
set_property(TARGET diskutil PROPERTY CXX_STANDARD_REQUIRED ON)
set_module_type(diskutil win32gui UNICODE)
target_link_libraries(diskutil orostor cppstl cpprt uuid)
add_importlibs(diskutil setupapi cfgmgr32 fmifs bcrypt shell32 user32 gdi32 gdiplus comctl32 dwmapi uxtheme ole32 advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET diskutil DESTINATION reactos/system32 FOR all)
