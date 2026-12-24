# PROJECT:     LiberNT build system
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Reproducible build of one Rust user-mode executable (cmake -P script)
# COPYRIGHT:   Copyright 2026 Leeway Open Software
#
# Called by add_rust_executable() (rust.cmake).
# Inputs (-D): RUSTUP TOOLCHAIN RUST_TARGET LLVM_OBJDUMP MANIFEST_DIR CRATE WORK_DIR OUTPUT
#              [RESOURCE_RC RC_COMPILER] [CLANG LLVM_AR] [ALLOWED_DLLS]
# ALLOWED_DLLS is a comma separated list of lowercase DLL names without the
# extension; any other import fails the build.
# The C runtime is linked statically, so the program needs nothing beside it.

cmake_minimum_required(VERSION 3.17)

foreach(_v RUSTUP TOOLCHAIN RUST_TARGET LLVM_OBJDUMP MANIFEST_DIR CRATE WORK_DIR OUTPUT)
    if("${${_v}}" STREQUAL "")
        message(FATAL_ERROR "rust-build-exe: ${_v} is not set")
    endif()
endforeach()

function(run _what)
    execute_process(COMMAND ${ARGN} WORKING_DIRECTORY "${_dir}" RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
    if(NOT _rc EQUAL 0 OR _out MATCHES "will be ignored")
        message(FATAL_ERROR "rust-build-exe: ${_what} failed (${_rc}):\n${_out}")
    endif()
endfunction()

set(_target_dir "${WORK_DIR}/target")
file(MAKE_DIRECTORY "${_target_dir}" "${WORK_DIR}/cargo-home")

# The workspace root: the shared crates are beside the crate
get_filename_component(_root "${MANIFEST_DIR}" DIRECTORY)
set(_flags -Csymbol-mangling-version=v0 -Ctarget-feature=+crt-static)
file(TO_NATIVE_PATH "${_root}" _root_native)
file(TO_NATIVE_PATH "${_target_dir}" _target_native)
foreach(_pair "${_root}=/rust" "${_root_native}=/rust" "${_target_dir}=/rust-target" "${_target_native}=/rust-target")
    list(APPEND _flags "--remap-path-prefix=${_pair}")
endforeach()

if(RUST_TARGET MATCHES "windows-msvc")
    list(APPEND _flags -Ccontrol-flow-guard=yes -Clink-arg=/Brepro)
elseif(RUST_TARGET MATCHES "^i686-")
    # The 32-bit gcc of RosBE unwinds in another way than the standard library of Rust, so clang links this one.
    # The library asks for libgcc_eh, which is libunwind here.
    set(_libs "${WORK_DIR}/libs")
    file(MAKE_DIRECTORY "${_libs}")
    file(WRITE "${_libs}/frame.c" "void __register_frame_info(void){} void __deregister_frame_info(void){}\n")
    set(_dir "${_libs}")
    run("compiling the stubs" "${CLANG}" --target=i686-w64-mingw32 -c frame.c -o frame.o)
    file(REMOVE "${_libs}/libgcc_eh.a" "${_libs}/libgcc.a" "${_libs}/libpthread.a")
    run("libgcc_eh" "${LLVM_AR}" crs libgcc_eh.a frame.o)
    run("libgcc" "${LLVM_AR}" crs libgcc.a)
    run("libpthread" "${LLVM_AR}" crs libpthread.a)
    list(APPEND _flags "-Clinker=${CLANG}" -Clink-arg=--target=i686-w64-mingw32 "-L${_libs}" -Clink-arg=-l:libunwind.a)
endif()

if(RESOURCE_RC)
    get_filename_component(_dir "${RESOURCE_RC}" DIRECTORY)
    if(RUST_TARGET MATCHES "windows-msvc")
        set(_res "${WORK_DIR}/${CRATE}.res")
        file(TO_NATIVE_PATH "${_res}" _res_native)
        file(TO_NATIVE_PATH "${RESOURCE_RC}" _rc_native)
        run("the resource compiler" "${RC_COMPILER}" /nologo /fo "${_res_native}" "${_rc_native}")
    else()
        set(_res "${WORK_DIR}/${CRATE}-res.o")
        set(_format pe-x86-64)
        if(RUST_TARGET MATCHES "^i686-")
            set(_format pe-i386)
        endif()
        run("windres" "${RC_COMPILER}" -F ${_format} -O coff -o "${_res}" "${RESOURCE_RC}")
    endif()
    list(APPEND _flags "-Clink-arg=${_res}")
endif()

foreach(_tool cargo rustc)
    execute_process(COMMAND "${RUSTUP}" which --toolchain "${TOOLCHAIN}" ${_tool}
                    OUTPUT_VARIABLE _${_tool} OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "rust-build-exe: ${_tool} of toolchain ${TOOLCHAIN} not found")
    endif()
endforeach()

# Flags are separated by the character 0x1F in this variable, so paths may contain spaces
string(ASCII 31 _separator)
string(REPLACE ";" "${_separator}" _flags "${_flags}")
set(ENV{CARGO_ENCODED_RUSTFLAGS} "${_flags}")
set(ENV{RUSTC} "${_rustc}")
set(ENV{CARGO_HOME} "${WORK_DIR}/cargo-home")
set(ENV{CARGO_TARGET_DIR} "${_target_dir}")
set(ENV{CARGO_INCREMENTAL} "0")
unset(ENV{RUSTFLAGS})
unset(ENV{RUSTC_WRAPPER})
set(_dir "${MANIFEST_DIR}")
run("cargo" "${_cargo}" build --release --locked --offline --target "${RUST_TARGET}" --bin "${CRATE}")

set(_exe "${_target_dir}/${RUST_TARGET}/release/${CRATE}.exe")
if(ALLOWED_DLLS)
    string(REPLACE "," ";" _allowed "${ALLOWED_DLLS}")
    execute_process(COMMAND "${LLVM_OBJDUMP}" -p "${_exe}" OUTPUT_VARIABLE _imports RESULT_VARIABLE _rc)
    string(REGEX MATCHALL "DLL Name: [^\r\n]+" _dlls "${_imports}")
    if(NOT _rc EQUAL 0 OR NOT _dlls)
        message(FATAL_ERROR "rust-build-exe: the imports of ${_exe} cannot be read")
    endif()
    foreach(_d ${_dlls})
        string(TOLOWER "${_d}" _d)
        string(REGEX REPLACE "^dll name: |\\.dll$" "" _d "${_d}")
        if(NOT _d IN_LIST _allowed)
            message(FATAL_ERROR "rust-build-exe: ${CRATE} imports ${_d}.dll, which is not in its list")
        endif()
    endforeach()
endif()

file(SHA256 "${_exe}" _hash)
message(STATUS "rust-build-exe: ${CRATE} ${TOOLCHAIN} ${RUST_TARGET} sha256 ${_hash}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_exe}" "${OUTPUT}")
file(TOUCH "${OUTPUT}")
