add_library(leewayui_static STATIC
    ribbon.cpp
    frame.cpp
    theme.cpp
    dpi.cpp
    aureline_icons.cpp
    tabstrip.cpp
    print.cpp
    gamestats.cpp
    gamesave.cpp
    gameanim.cpp
    gameshell.cpp
)

target_include_directories(leewayui_static PUBLIC
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/sdk/include>
)

add_definitions(-DUNICODE -D_UNICODE)

set_target_properties(leewayui_static PROPERTIES
    CXX_STANDARD 14
    FOLDER "Libraries"
)

add_dependencies(leewayui_static psdk)

# MSVC only exposes the C++ headers (<new>, <string>, ...) to targets that link cppstl;
# clang adds them globally, and its cppstl would pull a second CRT into the C consumers.
if(MSVC)
    target_link_libraries(leewayui_static cppstl)
endif()

# leewayui_static calls uxtheme (IsThemeActive, SetWindowTheme). A static library cannot carry
# import libraries, so every consumer module must list `uxtheme` in its add_importlibs().

foreach(_icon_dir common viewer)
    file(GLOB _icon_files ${CMAKE_CURRENT_SOURCE_DIR}/icons/${_icon_dir}/*.ico)
    foreach(_icon ${_icon_files})
        add_cd_file(FILE ${_icon} DESTINATION reactos/system32/icons/${_icon_dir} FOR all)
    endforeach()
endforeach()
