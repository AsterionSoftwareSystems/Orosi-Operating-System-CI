
# The C++ runtime model: a cppstl17 module is a UCRT module. std::ifstream and the C stdio
# functions position the same FILE, and atexit handlers run when the executable exits. The
# tests shared with cppstl_apitest run here against ucrtbase.dll itself.
list(APPEND SOURCE
    atexit.cpp
    stdio.cpp
    ../cppstl/lengths.cpp
    ../cppstl/stdio_common.cpp
    ../cppstl/to_string.cpp
    testlist.c)

add_executable(cppstl17_apitest ${SOURCE})
set_property(TARGET cppstl17_apitest PROPERTY CXX_STANDARD 20)
set_property(TARGET cppstl17_apitest PROPERTY CXX_STANDARD_REQUIRED ON)
set_target_cpp_properties(cppstl17_apitest WITH_EXCEPTIONS)
target_link_libraries(cppstl17_apitest cppstl17 cpprt)
set_module_type(cppstl17_apitest win32cui)
add_importlibs(cppstl17_apitest ucrtbase kernel32 ntdll)
add_dependencies(cppstl17_apitest psdk)
add_rostests_file(TARGET cppstl17_apitest)
