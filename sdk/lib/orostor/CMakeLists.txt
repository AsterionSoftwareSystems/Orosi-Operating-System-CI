
list(APPEND SOURCE
    bench.cpp
    broker.cpp
    firstaid.cpp
    catalog.cpp
    health.cpp
    images.cpp
    layout.cpp
    mountops.cpp
    partops.cpp
    vdisk.cpp
    vhdx.cpp
    volops.cpp
    watcher.cpp
    orobroker.h
    orostor.h
    ostorint.h)

add_library(orostor ${SOURCE})
set_property(TARGET orostor PROPERTY CXX_STANDARD 17)
set_property(TARGET orostor PROPERTY CXX_STANDARD_REQUIRED ON)
target_include_directories(orostor INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(orostor cppstl)
add_dependencies(orostor xdk psdk)
