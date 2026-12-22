# The C++ runtime of a module on msvcrt: libc++ is built against the UCRT headers, so its stdio
# calls arrive as __stdio_common_* and msvcrt_stdio_common answers them over msvcrt. The tests
# shared with cppstl17_apitest (stdio_common, lengths) must give the UCRT's results here too.
list(APPEND SOURCE
    lengths.cpp
    testlist.c)
# Under MSVC a module on msvcrt has STLport (C++03, no std::to_string) and no need for the shim
# (msvcrt_stdio_common exists for libc++, which is clang's): those two tests are clang-only here.
if(NOT MSVC)
    list(APPEND SOURCE stdio_common.cpp to_string.cpp)
endif()

add_executable(cppstl_apitest ${SOURCE})
set_property(TARGET cppstl_apitest PROPERTY CXX_STANDARD 17)
set_property(TARGET cppstl_apitest PROPERTY CXX_STANDARD_REQUIRED ON)
set_target_cpp_properties(cppstl_apitest WITH_EXCEPTIONS)
target_link_libraries(cppstl_apitest cppstl cpprt)
set_module_type(cppstl_apitest win32cui)
add_importlibs(cppstl_apitest msvcrt kernel32 ntdll)
add_dependencies(cppstl_apitest psdk)
add_rostests_file(TARGET cppstl_apitest)
