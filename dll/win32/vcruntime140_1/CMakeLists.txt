
set(MSVCRT_DIR ${REACTOS_SOURCE_DIR}/dll/win32/msvcrt)

remove_definitions(-D_CRT_NON_CONFORMING_SWPRINTFS)

get_property(INCLUDE_DIRS DIRECTORY . PROPERTY INCLUDE_DIRECTORIES)
list(REMOVE_ITEM INCLUDE_DIRS "${REACTOS_SOURCE_DIR}/sdk/include/crt")
set_property(DIRECTORY . PROPERTY INCLUDE_DIRECTORIES ${INCLUDE_DIRS})
include_directories(${MSVCRT_DIR}/include ${MSVCRT_DIR})
include_directories(BEFORE ${REACTOS_SOURCE_DIR}/sdk/include/wine)

add_definitions(
    -D_CRTIMP=
    -D_MSVCR_VER=140
    -D_UCRT
    -DARRAY_SIZE=_countof
    -DI64_MIN=_I64_MIN
    -DI64_MAX=_I64_MAX
    -DUI64_MAX=_UI64_MAX)

spec2def(vcruntime140_1.dll vcruntime140_1.spec)

list(APPEND SOURCE
    ${MSVCRT_DIR}/except_x86_64.c
    ${MSVCRT_DIR}/handler4.c
    main.c)

if(MSVC)
    add_asm_files(vcruntime140_1_asm ${MSVCRT_DIR}/amd64/except_x86_64.s)
    list(APPEND SOURCE ${vcruntime140_1_asm})
endif()

add_library(vcruntime140_1 MODULE
    ${CMAKE_CURRENT_BINARY_DIR}/vcruntime140_1_stubs.c
    ${SOURCE}
    vcruntime140_1.rc
    ${CMAKE_CURRENT_BINARY_DIR}/vcruntime140_1.def)

set_module_type(vcruntime140_1 win32dll ENTRYPOINT DllMain 12)
target_link_libraries(vcruntime140_1 wine)
add_importlibs(vcruntime140_1 vcruntime140 ucrtbase kernel32 ntdll)
add_dependencies(vcruntime140_1 psdk)
add_cd_file(TARGET vcruntime140_1 DESTINATION reactos/system32 FOR all)
