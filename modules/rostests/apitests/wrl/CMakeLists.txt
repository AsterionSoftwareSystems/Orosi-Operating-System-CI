
list(APPEND SOURCE
    ComPtr.cpp
    Implements.cpp
    testlist.c)

add_executable(wrl_apitest ${SOURCE})
target_link_libraries(wrl_apitest wine uuid cpprt)
set_target_cpp_properties(wrl_apitest WITH_EXCEPTIONS)
set_module_type(wrl_apitest win32cui)
add_importlibs(wrl_apitest ole32 msvcrt kernel32 ntdll)
add_dependencies(wrl_apitest psdk)
add_rostests_file(TARGET wrl_apitest)
