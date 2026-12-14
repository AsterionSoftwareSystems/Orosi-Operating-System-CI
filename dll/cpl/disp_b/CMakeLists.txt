spec2def(disp_b.cpl disp_b.spec)
file(GLOB disp_b_rc_deps res/*.* lang/*.rc)
add_rc_deps(disp_b.rc ${disp_b_rc_deps})

add_library(disp_b MODULE
    disp_b.c
    cpwin.c
    thumbgrid.c
    disp_b.rc
    ${CMAKE_CURRENT_BINARY_DIR}/disp_b.def)

set_module_type(disp_b cpl UNICODE)
target_link_libraries(disp_b leewaydisplay_static)
add_importlibs(disp_b user32 gdi32 comctl32 gdiplus shell32 ole32 advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET disp_b DESTINATION reactos/system32 FOR all)
