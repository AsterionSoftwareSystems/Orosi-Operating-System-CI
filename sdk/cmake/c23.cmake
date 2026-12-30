# PROJECT:     LiberNT build system
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Per-module opt-in to C23 and the C23 feature probe
# COPYRIGHT:   Copyright 2026 Leeway Open Software
#

include(CheckCSourceCompiles)
include(${REACTOS_SOURCE_DIR}/sdk/cmake/c23-modules.cmake)

set(OROSI_C23_FEATURES nullptr bool constexpr typeof attributes embed static_assert digit_separators auto
    fallthrough noreturn empty_init binary_literals alignas thread_local)
set(OROSI_C23_REQUIRED_FEATURES typeof attributes static_assert digit_separators)

set(_OROSI_C23_PROBE_nullptr "int *orosi_c23_p = nullptr;")
set(_OROSI_C23_PROBE_bool "bool orosi_c23_b = true; bool orosi_c23_c = false;")
set(_OROSI_C23_PROBE_constexpr "constexpr int orosi_c23_k = 4; static int orosi_c23_a[orosi_c23_k];")
set(_OROSI_C23_PROBE_typeof "static int orosi_c23_x; static typeof(orosi_c23_x) orosi_c23_y; static typeof_unqual(const int) orosi_c23_z;")
set(_OROSI_C23_PROBE_attributes "[[nodiscard]] int orosi_c23_f(void); [[deprecated]] void orosi_c23_g(void); [[maybe_unused]] static int orosi_c23_u;")
set(_OROSI_C23_PROBE_embed "static const unsigned char orosi_c23_d[] = {\n#embed __FILE__\n};")
set(_OROSI_C23_PROBE_static_assert "static_assert(1);")
set(_OROSI_C23_PROBE_digit_separators "static int orosi_c23_n = 1'000'000;")
set(_OROSI_C23_PROBE_auto "void orosi_c23_h(void) { auto orosi_c23_v = 1.5; _Static_assert(sizeof(orosi_c23_v) == sizeof(double), \"auto\"); }")
set(_OROSI_C23_PROBE_fallthrough "int orosi_c23_s(int x) { switch (x) { case 0: x++; [[fallthrough]]; case 1: return x; } return 0; }")
set(_OROSI_C23_PROBE_noreturn "[[noreturn]] void orosi_c23_q(void);")
set(_OROSI_C23_PROBE_empty_init "int orosi_c23_e(void) { int a[2] = {}; return a[0]; }")
set(_OROSI_C23_PROBE_binary_literals "static int orosi_c23_b2 = 0b1010;")
set(_OROSI_C23_PROBE_alignas "static alignas(16) int orosi_c23_al; static int orosi_c23_als = alignof(int);")
set(_OROSI_C23_PROBE_thread_local "static thread_local int orosi_c23_tl;")

function(orosi_c23_flag OUT_VAR)
    if(CMAKE_C_COMPILER_ID STREQUAL "MSVC")
        set(${OUT_VAR} "/std:clatest" PARENT_SCOPE)
    elseif(CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC" AND CMAKE_C_COMPILER_VERSION VERSION_LESS 18)
        # clang-cl before 18 accepts the gnu2x spelling only.
        set(${OUT_VAR} "/clang:-std=gnu2x" PARENT_SCOPE)
    elseif(CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        set(${OUT_VAR} "/clang:-std=gnu23" PARENT_SCOPE)
    elseif((CMAKE_C_COMPILER_ID MATCHES "Clang" AND CMAKE_C_COMPILER_VERSION VERSION_LESS 18)
           OR (CMAKE_C_COMPILER_ID STREQUAL "GNU" AND CMAKE_C_COMPILER_VERSION VERSION_LESS 14))
        # Before clang 18 and GCC 14 the C23 mode is spelled gnu2x.
        set(${OUT_VAR} "-std=gnu2x" PARENT_SCOPE)
    else()
        set(${OUT_VAR} "-std=gnu23" PARENT_SCOPE)
    endif()
endfunction()

function(orosi_c23_probe)
    orosi_c23_flag(_flag)
    unset(CMAKE_C_STANDARD)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    set(CMAKE_REQUIRED_FLAGS "${_flag}")
    set(CMAKE_REQUIRED_QUIET TRUE)
    set(_have)
    set(_missing)
    foreach(_feature ${OROSI_C23_FEATURES})
        check_c_source_compiles("${_OROSI_C23_PROBE_${_feature}}\nint orosi_c23_probe_${_feature}(void) { return 0; }\n" OROSI_C23_HAS_${_feature})
        if(OROSI_C23_HAS_${_feature})
            list(APPEND _have ${_feature})
        else()
            list(APPEND _missing ${_feature})
        endif()
    endforeach()
    message(STATUS "C23 (${CMAKE_C_COMPILER_ID} ${CMAKE_C_COMPILER_VERSION}, ${_flag}): supported: ${_have}; missing: ${_missing}")
    set(_required_missing)
    foreach(_feature ${OROSI_C23_REQUIRED_FEATURES})
        if(NOT OROSI_C23_HAS_${_feature})
            list(APPEND _required_missing ${_feature})
        endif()
    endforeach()
    set(OROSI_C23_REQUIRED_MISSING "${_required_missing}" PARENT_SCOPE)
endfunction()

function(set_module_c_standard _module _standard)
    if(NOT _standard STREQUAL "23")
        message(FATAL_ERROR "set_module_c_standard(${_module} ${_standard}): only 23 is supported")
    endif()
    if(NOT TARGET ${_module})
        message(FATAL_ERROR "OROSI_C23_MODULES: '${_module}' is not a target of this build")
    endif()
    if(OROSI_C23_REQUIRED_MISSING)
        message(FATAL_ERROR "OROSI_C23_MODULES: ${_module} asks for C23, but ${CMAKE_C_COMPILER_ID} ${CMAKE_C_COMPILER_VERSION} lacks the required C23 features: ${OROSI_C23_REQUIRED_MISSING}")
    endif()
    orosi_c23_flag(_flag)
    set_property(TARGET ${_module} PROPERTY C_STANDARD)
    set_property(TARGET ${_module} APPEND PROPERTY COMPILE_OPTIONS $<$<COMPILE_LANGUAGE:C>:${_flag}>)
    message(STATUS "C23: ${_module}")
endfunction()

# Per-source opt-in, for new C files inside a target that is not C23 as a whole:
# set_source_c_standard(23 <file>...) compiles just those files with the C23 flag. Use it
# instead of a raw -std= option, so every C23 file goes through the same flag and probe.
function(set_source_c_standard _standard)
    if(NOT _standard STREQUAL "23")
        message(FATAL_ERROR "set_source_c_standard(${_standard}): only 23 is supported")
    endif()
    if(OROSI_C23_REQUIRED_MISSING)
        message(FATAL_ERROR "set_source_c_standard: ${ARGN} ask for C23, but ${CMAKE_C_COMPILER_ID} ${CMAKE_C_COMPILER_VERSION} lacks the required C23 features: ${OROSI_C23_REQUIRED_MISSING}")
    endif()
    orosi_c23_flag(_flag)
    set_property(SOURCE ${ARGN} APPEND PROPERTY COMPILE_OPTIONS ${_flag})
endfunction()

function(orosi_apply_c23_modules)
    foreach(_module ${OROSI_C23_MODULES})
        set_module_c_standard(${_module} 23)
    endforeach()
endfunction()

# Kernel C is C23 by default (owner rule 2026-12-29): the kernel and the HAL compile with the
# C23 subset GCC and clang both accept. A target leaves through OROSI_C23_KERNEL_EXCLUDE; the
# whole set leaves with -DOROSI_C23_KERNEL=OFF. A compiler that lacks the required features
# keeps the targets at the global standard and says so, so that build still works.
option(OROSI_C23_KERNEL "Compile the kernel and the HAL as C23" ON)
set(OROSI_C23_KERNEL_TARGETS ntoskrnl hal halcommon lib_hal_generic lib_hal_acpi lib_hal_smp lib_hal_apic)
set(OROSI_C23_KERNEL_EXCLUDE "" CACHE STRING "Kernel targets that stay at the global C standard")

function(orosi_apply_c23_kernel)
    if(NOT OROSI_C23_KERNEL)
        message(STATUS "C23 kernel: off (OROSI_C23_KERNEL=OFF)")
        return()
    endif()
    if(OROSI_C23_REQUIRED_MISSING)
        message(STATUS "C23 kernel: kept at the global standard, ${CMAKE_C_COMPILER_ID} ${CMAKE_C_COMPILER_VERSION} lacks: ${OROSI_C23_REQUIRED_MISSING}")
        return()
    endif()
    foreach(_module ${OROSI_C23_KERNEL_TARGETS})
        if(_module IN_LIST OROSI_C23_KERNEL_EXCLUDE)
            message(STATUS "C23 kernel: ${_module} excluded (OROSI_C23_KERNEL_EXCLUDE)")
        elseif(NOT TARGET ${_module})
            # A renamed or misspelt target would otherwise drop out of C23 without a sign.
            message(STATUS "C23 kernel: ${_module} skipped, no such target in this configuration")
        else()
            set_module_c_standard(${_module} 23)
        endif()
    endforeach()
endfunction()

# The C standard a compiler really applies: compile one probe as the global setting does
# (C_STANDARD 99 with extensions) and one with the C23 flag, and read __STDC_VERSION__
# back out of the object, as CMake reads its own compiler id. The configure output then
# states the standard in effect for C23 targets and for the rest, per compiler.
# Reads __STDC_VERSION__ back with compile-only checks, so it works for cross toolchains and
# for LTO objects, whose bytes cannot be searched for a string.
function(_orosi_stdc_version _out _name)
    set(_dir ${CMAKE_BINARY_DIR}/CMakeFiles/orosi_stdc)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    set(_v "other")
    foreach(_cand none 199409L 199901L 201112L 201710L 202000L 202311L 202312L)
        if(_cand STREQUAL "none")
            set(_test "#ifdef __STDC_VERSION__\n#error set\n#endif\n")
        else()
            set(_test "#if !defined(__STDC_VERSION__) || __STDC_VERSION__ != ${_cand}\n#error no\n#endif\n")
        endif()
        file(WRITE ${_dir}/${_name}_${_cand}.c "${_test}int orosi_stdc_probe;\n")
        try_compile(_ok ${_dir}/${_name}_${_cand} SOURCES ${_dir}/${_name}_${_cand}.c ${ARGN})
        if(_ok)
            set(_v ${_cand})
            break()
        endif()
    endforeach()
    set(${_out} "${_v}" PARENT_SCOPE)
endfunction()

function(orosi_stdc_report)
    orosi_c23_flag(_flag)
    _orosi_stdc_version(_global global C_STANDARD 99 C_EXTENSIONS ON)
    _orosi_stdc_version(_c23 c23 COMPILE_DEFINITIONS ${_flag})
    message(STATUS "C standard in effect (${CMAKE_C_COMPILER_ID} ${CMAKE_C_COMPILER_VERSION}): global setting __STDC_VERSION__=${_global}; C23 targets (${_flag}) __STDC_VERSION__=${_c23}")
endfunction()

orosi_c23_probe()
orosi_stdc_report()
