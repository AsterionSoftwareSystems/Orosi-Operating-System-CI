
list(APPEND SOURCE
    command.cpp
    inventory.cpp
    version.cpp
    testlist.c)

add_executable(orosi_software_apitest ${SOURCE})
set_property(TARGET orosi_software_apitest PROPERTY CXX_STANDARD 20)
set_property(TARGET orosi_software_apitest PROPERTY CXX_STANDARD_REQUIRED ON)
set_target_cpp_properties(orosi_software_apitest WITH_EXCEPTIONS WITH_RTTI)
target_include_directories(orosi_software_apitest PRIVATE ${REACTOS_SOURCE_DIR}/sdk/lib/orosi_software/src)
target_link_libraries(orosi_software_apitest orosi_software cppstl17 cpprt)
set_module_type(orosi_software_apitest win32cui)
add_importlibs(orosi_software_apitest shell32 user32 bcrypt advapi32 ucrtbase kernel32 ntdll)
add_dependencies(orosi_software_apitest psdk)
add_rostests_file(TARGET orosi_software_apitest)

add_executable(orosi_sw_drive drive.cpp)
set_property(TARGET orosi_sw_drive PROPERTY CXX_STANDARD 20)
set_property(TARGET orosi_sw_drive PROPERTY CXX_STANDARD_REQUIRED ON)
set_target_cpp_properties(orosi_sw_drive WITH_EXCEPTIONS WITH_RTTI)
target_link_libraries(orosi_sw_drive orosi_software cppstl17 cpprt)
set_module_type(orosi_sw_drive win32cui UNICODE)
add_importlibs(orosi_sw_drive shell32 user32 bcrypt advapi32 ucrtbase kernel32 ntdll)
add_dependencies(orosi_sw_drive psdk)
add_rostests_file(TARGET orosi_sw_drive)
