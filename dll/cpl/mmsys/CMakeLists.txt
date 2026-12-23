
spec2def(mmsys.cpl mmsys.spec)

list(APPEND SOURCE
    mmsys.c
    sounddevices.cpp
    communications.c
    sounds.c
    speakervolume.c
    volume.c
    audio.c
    voice.c
    dark.c
    mmsys.h)

file(GLOB mmsys_rc_deps resources/*.*)
add_rc_deps(mmsys.rc ${mmsys_rc_deps})

add_library(mmsys MODULE
    ${SOURCE}
    mmsys.rc
    ${CMAKE_CURRENT_BINARY_DIR}/mmsys.def)

set_property(TARGET mmsys PROPERTY CXX_STANDARD 20)
set_property(TARGET mmsys PROPERTY CXX_STANDARD_REQUIRED ON)
set_module_type(mmsys cpl UNICODE)
target_link_libraries(mmsys cppstl cpprt uuid)
add_importlibs(mmsys ole32 user32 comctl32 uxtheme devmgr gdi32 winmm advapi32 shell32 setupapi shlwapi comdlg32 msvcrt kernel32 ntdll)
add_cd_file(TARGET mmsys DESTINATION reactos/system32 FOR all)
