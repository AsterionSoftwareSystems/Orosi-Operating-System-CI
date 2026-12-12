add_rc_deps(bootux.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/1053.bmp)

add_library(bootux MODULE
    bootux.rc)

set_target_properties(bootux PROPERTIES LINKER_LANGUAGE C)
set_module_type(bootux win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(bootux xdk)
add_cd_file(TARGET bootux DESTINATION reactos/system32 FOR all)
