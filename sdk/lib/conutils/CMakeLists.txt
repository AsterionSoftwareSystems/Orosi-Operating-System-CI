
list(APPEND SOURCE
    # instream.c
    outstream.c
    pager.c
    screen.c
    stream.c
    utils.c
    # conutils.h
    )

add_library(conutils STATIC ${SOURCE})
# add_pch(conutils conutils.h SOURCE)
add_dependencies(conutils xdk)
target_include_directories(conutils INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(conutils ${PSEH_LIB})
add_importlibs(conutils msvcrt kernel32)

# The same library for modules on the UCRT (ucrtbase, cppstl17): a consumer must not inherit
# libmsvcrt, or it imports two C runtimes. Same sources and public headers as conutils.
add_library(conutils_ucrt STATIC ${SOURCE})
add_dependencies(conutils_ucrt xdk)
target_include_directories(conutils_ucrt BEFORE PRIVATE ${REACTOS_SOURCE_DIR}/sdk/include/ucrt)
target_compile_definitions(conutils_ucrt PRIVATE CONUTILS_UCRT)
target_include_directories(conutils_ucrt INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(conutils_ucrt ${PSEH_LIB})
add_importlibs(conutils_ucrt ucrtbase kernel32)
