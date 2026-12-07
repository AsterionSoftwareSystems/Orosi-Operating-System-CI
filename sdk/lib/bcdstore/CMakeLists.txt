list(APPEND SOURCE
    bcdstore.c
    freeldr.c
    hive.c)

add_library(bcdstore STATIC ${SOURCE})
add_dependencies(bcdstore psdk)
