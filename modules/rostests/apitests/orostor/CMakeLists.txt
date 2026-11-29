
list(APPEND SOURCE
    Broker.cpp
    Images.cpp
    Model.cpp
    Snapshot.cpp
    Vhdx.cpp
    testlist.c)

add_executable(orostor_apitest ${SOURCE})
set_property(TARGET orostor_apitest PROPERTY CXX_STANDARD 17)
target_link_libraries(orostor_apitest orostor cppstl cpprt)
set_module_type(orostor_apitest win32cui)
add_importlibs(orostor_apitest setupapi cfgmgr32 fmifs bcrypt ole32 advapi32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET orostor_apitest)
