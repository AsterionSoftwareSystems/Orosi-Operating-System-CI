
# conutils_ucrt in a C++17 UCRT module: one C runtime, and ConStream output reaches a pipe intact.
list(APPEND SOURCE
    stream.cpp
    testlist.c)

add_executable(conutils_ucrt_apitest ${SOURCE})
set_property(TARGET conutils_ucrt_apitest PROPERTY CXX_STANDARD 17)
set_property(TARGET conutils_ucrt_apitest PROPERTY CXX_STANDARD_REQUIRED ON)
set_target_cpp_properties(conutils_ucrt_apitest WITH_EXCEPTIONS)
target_link_libraries(conutils_ucrt_apitest conutils_ucrt cppstl17 cpprt)
set_module_type(conutils_ucrt_apitest win32cui)
# conutils needs UNICODE; the apitest entry point stays main (module-type UNICODE would make it wmain)
target_compile_definitions(conutils_ucrt_apitest PRIVATE UNICODE _UNICODE)
add_importlibs(conutils_ucrt_apitest ucrtbase kernel32 ntdll)
add_dependencies(conutils_ucrt_apitest psdk)
add_rostests_file(TARGET conutils_ucrt_apitest)
