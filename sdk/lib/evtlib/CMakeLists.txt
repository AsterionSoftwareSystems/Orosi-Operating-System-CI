
## FIXME: Make the library cross-compiling aware (like cmlib or inflib)

include_directories(${REACTOS_SOURCE_DIR}/sdk/lib/evtxlib)
add_library(evtlib evtlib.c)
add_dependencies(evtlib xdk)
