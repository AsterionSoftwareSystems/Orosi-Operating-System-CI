list(APPEND SOURCE
    svcdesk.c
    svcdesk.h)

add_library(svcdesk ${SOURCE})
target_include_directories(svcdesk PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
add_dependencies(svcdesk psdk)
