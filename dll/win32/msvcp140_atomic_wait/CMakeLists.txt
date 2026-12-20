
set(MSVCRT_DIR ${REACTOS_SOURCE_DIR}/dll/win32/msvcrt)

# A UCRT client built the way Wine builds it: the Wine CRT headers with _UCRT.
get_property(INCLUDE_DIRS DIRECTORY . PROPERTY INCLUDE_DIRECTORIES)
list(REMOVE_ITEM INCLUDE_DIRS "${REACTOS_SOURCE_DIR}/sdk/include/crt")
set_property(DIRECTORY . PROPERTY INCLUDE_DIRECTORIES ${INCLUDE_DIRS})
include_directories(${MSVCRT_DIR}/include)
include_directories(BEFORE ${REACTOS_SOURCE_DIR}/sdk/include/wine)

add_definitions(-D_MSVCR_VER=140 -D_UCRT -D__WINESRC__)

spec2def(msvcp140_atomic_wait.dll msvcp140_atomic_wait.spec)

add_library(msvcp140_atomic_wait MODULE
    ${CMAKE_CURRENT_BINARY_DIR}/msvcp140_atomic_wait_stubs.c
    main.c
    msvcp140_atomic_wait.rc
    ${CMAKE_CURRENT_BINARY_DIR}/msvcp140_atomic_wait.def)

set_module_type(msvcp140_atomic_wait win32dll UNICODE ENTRYPOINT 0)
target_link_libraries(msvcp140_atomic_wait wine)
add_importlibs(msvcp140_atomic_wait msvcp140 ucrtbase kernelbase kernel32 ntdll)
add_dependencies(msvcp140_atomic_wait psdk)
add_cd_file(TARGET msvcp140_atomic_wait DESTINATION reactos/system32 FOR all)
