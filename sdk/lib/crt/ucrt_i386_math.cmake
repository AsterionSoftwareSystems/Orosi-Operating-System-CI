
# The x86 UCRT exports none of the float math entry points (ceilf, floorf, sqrtf, fmodf,
# sinf and the rest of the -arch=!i386 lines in ucrtbase.spec): corecrt_math.h defines them
# inline over the double functions, and ucrtbase.dll on Windows x86 matches that. libc++
# reaches them through the compiler builtins instead of the header, so a C++ module on
# ucrtbase needs out-of-line copies, as msvcrtex gives the modules on msvcrt.
if(ARCH STREQUAL "i386" AND CMAKE_C_COMPILER_ID STREQUAL "Clang" AND NOT MSVC)
    list(APPEND UCRT_I386_MATH_SOURCE
        math/acosf.c
        math/asinf.c
        math/atan2f.c
        math/atanf.c
        math/cosf.c
        math/coshf.c
        math/expf.c
        math/fabsf.c
        math/fmodf.c
        math/log10f.c
        math/logf.c
        math/modff.c
        math/sinf.c
        math/sinhf.c
        math/tanf.c
        math/tanhf.c
        math/i386/sqrtf.c)
    list(APPEND UCRT_I386_MATH_ASM_SOURCE
        math/i386/ceilf.S
        math/i386/floorf.S)

    set_source_files_properties(${UCRT_I386_MATH_ASM_SOURCE} PROPERTIES COMPILE_DEFINITIONS "_DLL")
    add_asm_files(ucrt_i386_math_asm ${UCRT_I386_MATH_ASM_SOURCE})

    add_library(ucrt_i386_math STATIC ${UCRT_I386_MATH_SOURCE} ${ucrt_i386_math_asm})
    target_compile_definitions(ucrt_i386_math PRIVATE _DLL)
    if(LTCG)
        target_compile_options(ucrt_i386_math PRIVATE -fno-lto)
    endif()
    add_dependencies(ucrt_i386_math psdk asm)
endif()
