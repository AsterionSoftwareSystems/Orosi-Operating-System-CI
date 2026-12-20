
set(MSVCRT_DIR ${REACTOS_SOURCE_DIR}/dll/win32/msvcrt)

# A UCRT client built the way Wine builds it: the Wine CRT headers with _UCRT.
get_property(INCLUDE_DIRS DIRECTORY . PROPERTY INCLUDE_DIRECTORIES)
list(REMOVE_ITEM INCLUDE_DIRS "${REACTOS_SOURCE_DIR}/sdk/include/crt")
set_property(DIRECTORY . PROPERTY INCLUDE_DIRECTORIES ${INCLUDE_DIRS})
include_directories(${MSVCRT_DIR}/include)
include_directories(BEFORE ${REACTOS_SOURCE_DIR}/sdk/include/wine)

add_definitions(-D_MSVCR_VER=140 -D_UCRT -D__WINESRC__)

spec2def(vcruntime140.dll vcruntime140.spec ADD_IMPORTLIB)

add_library(vcruntime140 MODULE
    ${CMAKE_CURRENT_BINARY_DIR}/vcruntime140_stubs.c
    misc.c
    vcruntime140.rc
    ${CMAKE_CURRENT_BINARY_DIR}/vcruntime140.def)

set_module_type(vcruntime140 win32dll UNICODE ENTRYPOINT 0)
target_link_libraries(vcruntime140 wine)
add_importlibs(vcruntime140 ucrtbase kernel32 ntdll)
add_dependencies(vcruntime140 psdk)
add_cd_file(TARGET vcruntime140 DESTINATION reactos/system32 FOR all)
