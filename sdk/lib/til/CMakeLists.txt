list(APPEND SOURCE
    til.c
    til.h
    tildeny.h)

add_library(til ${SOURCE})
target_include_directories(til PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
add_dependencies(til psdk)
