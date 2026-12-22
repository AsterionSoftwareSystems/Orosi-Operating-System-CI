spec2def(credprovhost.dll credprovhost.spec ADD_IMPORTLIB)

add_library(credprovhost MODULE
    credprovhost.cpp
    credprovhost.rc
    ${CMAKE_CURRENT_BINARY_DIR}/credprovhost.def)

set_module_type(credprovhost win32dll)
set_property(TARGET credprovhost PROPERTY CXX_STANDARD 20)
set_property(TARGET credprovhost PROPERTY CXX_STANDARD_REQUIRED ON)
set_target_cpp_properties(credprovhost WITH_EXCEPTIONS)
# windef.h min/max macros would break the C++ standard headers
target_compile_definitions(credprovhost PRIVATE NOMINMAX)
target_link_libraries(credprovhost cppstl17 cpprt uuid wine)
add_importlibs(credprovhost ole32 advapi32 ucrtbase kernel32 ntdll)
add_dependencies(credprovhost psdk)
add_cd_file(TARGET credprovhost DESTINATION reactos/system32 FOR all)
