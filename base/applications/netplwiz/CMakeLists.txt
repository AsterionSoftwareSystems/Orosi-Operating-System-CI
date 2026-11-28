
add_rc_deps(netplwiz.rc ${REACTOS_SOURCE_DIR}/dll/cpl/usrmgr/resources/applet.ico)
add_executable(netplwiz_exe netplwiz.c netplwiz.rc)
set_target_properties(netplwiz_exe PROPERTIES OUTPUT_NAME "netplwiz" PDB_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_module_type(netplwiz_exe win32gui UNICODE)
add_importlibs(netplwiz_exe user32 msvcrt kernel32)
add_cd_file(TARGET netplwiz_exe DESTINATION reactos/system32 FOR all)
