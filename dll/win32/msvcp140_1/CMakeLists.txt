
set(MSVCP90_DIR ${REACTOS_SOURCE_DIR}/dll/win32/msvcp90)

set(MSVCRT_DIR ${REACTOS_SOURCE_DIR}/dll/win32/msvcrt)

# A UCRT client built the way Wine builds it: the Wine CRT headers with _UCRT.
get_property(INCLUDE_DIRS DIRECTORY . PROPERTY INCLUDE_DIRECTORIES)
list(REMOVE_ITEM INCLUDE_DIRS "${REACTOS_SOURCE_DIR}/sdk/include/crt")
set_property(DIRECTORY . PROPERTY INCLUDE_DIRECTORIES ${INCLUDE_DIRS})
include_directories(${MSVCRT_DIR}/include)
include_directories(BEFORE ${REACTOS_SOURCE_DIR}/sdk/include/wine)
include_directories(${MSVCP90_DIR})

add_definitions(-D_MSVCR_VER=140 -D_UCRT -D_MSVCP_VER=140 -D__WINESRC__)

spec2def(msvcp140_1.dll msvcp140_1.spec)

list(APPEND SOURCE msvcp140_1.c)

if(MSVC)
    if(ARCH STREQUAL "i386")
        add_definitions(-D__ASM_USE_THISCALL_WRAPPER -D__ASM_EXTERN_THISCALL_WRAPPER)
        list(APPEND ASM_SOURCE i386/cpp_vtables.s i386/thiscall.s)
    elseif(ARCH STREQUAL "amd64")
        list(APPEND ASM_SOURCE amd64/cpp_vtables.s)
    endif()
    add_asm_files(msvcp140_1_asm ${ASM_SOURCE})
    list(APPEND SOURCE ${msvcp140_1_asm})
endif()

add_library(msvcp140_1 MODULE
    ${CMAKE_CURRENT_BINARY_DIR}/msvcp140_1_stubs.c
    ${SOURCE}
    msvcp140_1.rc
    ${CMAKE_CURRENT_BINARY_DIR}/msvcp140_1.def)

set_module_type(msvcp140_1 win32dll ENTRYPOINT DllMain 12)
target_link_libraries(msvcp140_1 wine)
add_importlibs(msvcp140_1 ucrtbase kernel32 ntdll)
add_dependencies(msvcp140_1 psdk)
add_cd_file(TARGET msvcp140_1 DESTINATION reactos/system32 FOR all)
