find_program(CHARMAP_PYTHON_EXECUTABLE NAMES python3 python REQUIRED NO_CMAKE_FIND_ROOT_PATH)

file(GLOB _charmap_locales CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/lang/*.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/classic/lang/*.rc)
file(GLOB _charmap_unicode CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/data/*.txt)
set(_charmap_gen ${CMAKE_CURRENT_BINARY_DIR}/generated)

# Unicode tables and locale dialogs are generated on the build host.
add_custom_command(
    OUTPUT ${_charmap_gen}/app.rc
    COMMAND ${CHARMAP_PYTHON_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/prepare.py ${_charmap_gen}
    DEPENDS
        ${CMAKE_CURRENT_SOURCE_DIR}/tools/prepare.py
        ${CMAKE_CURRENT_SOURCE_DIR}/tools/han.py
        ${CMAKE_CURRENT_SOURCE_DIR}/data/Unihan.zip
        ${CMAKE_CURRENT_SOURCE_DIR}/res/charmap.ico
        ${_charmap_locales}
        ${_charmap_unicode}
    VERBATIM)
set_source_files_properties(${_charmap_gen}/app.rc PROPERTIES GENERATED TRUE)

list(APPEND SOURCE
    charmap.cpp
    MainWindow.cpp
    Catalog.cpp
    precomp.h)

add_rc_deps(charmap.rc ${CMAKE_CURRENT_SOURCE_DIR}/app.manifest)
add_executable(charmap ${SOURCE} charmap.rc ${_charmap_gen}/app.rc)
set_module_type(charmap win32gui UNICODE)
set_target_properties(charmap PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
target_include_directories(charmap PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(charmap PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
set_target_cpp_properties(charmap WITH_EXCEPTIONS WITH_RTTI)
if(NOT MSVC)
    # The widl-generated dwrite headers redeclare overloads in derived interfaces
    target_compile_options(charmap PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-Wno-overloaded-virtual>")
endif()
target_link_libraries(charmap uuid cppstl cpprt atl_classes)
add_importlibs(charmap dwrite comctl32 advapi32 dwmapi uxtheme ole32 oleacc user32 gdi32 msvcrt kernel32 ntdll)
add_dependencies(charmap psdk)
add_cd_file(TARGET charmap DESTINATION reactos/system32 FOR all)
