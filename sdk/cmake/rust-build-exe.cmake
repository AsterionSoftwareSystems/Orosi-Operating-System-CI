# PROJECT:     LiberNT build system
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Reproducible build of one Rust user-mode executable (cmake -P script)
# COPYRIGHT:   Copyright 2026 Leeway Open Software
#
# Called by add_rust_executable() (rust.cmake).
# Inputs (-D): RUSTUP TOOLCHAIN RUST_TARGET LLVM_OBJDUMP WINDRES_OR_RC
#              MANIFEST_DIR CRATE WORK_DIR OUTPUT RESOURCE_RC [ALLOWED_DLLS]
# ALLOWED_DLLS is a comma separated list of lowercase DLL names without the
# extension that the PE may import; every import outside the list fails the
# build. With no ALLOWED_DLLS the gate is skipped.
#
# The PE links the Windows system runtime statically (+crt-static), so the
# exe imports only OS-supplied DLLs and nothing that lives beside it.

cmake_minimum_required(VERSION 3.17)

foreach(_v RUSTUP TOOLCHAIN RUST_TARGET LLVM_OBJDUMP MANIFEST_DIR CRATE WORK_DIR OUTPUT)
    if(NOT DEFINED ${_v} OR "${${_v}}" STREQUAL "")
        message(FATAL_ERROR "rust-build-exe: ${_v} is not set")
    endif()
endforeach()

get_filename_component(MANIFEST_DIR "${MANIFEST_DIR}" ABSOLUTE)
get_filename_component(WORK_DIR "${WORK_DIR}" ABSOLUTE)
get_filename_component(OUTPUT "${OUTPUT}" ABSOLUTE)

set(_target_dir "${WORK_DIR}/target")
set(_cargo_home "${WORK_DIR}/cargo-home")
file(MAKE_DIRECTORY "${_target_dir}" "${_cargo_home}")

file(TO_NATIVE_PATH "${MANIFEST_DIR}" _src_native)
file(TO_NATIVE_PATH "${_target_dir}" _tgt_native)
set(_rustflags "-Csymbol-mangling-version=v0 -Ctarget-feature=+crt-static")
foreach(_pair "${MANIFEST_DIR}=/rust/${CRATE}" "${_src_native}=/rust/${CRATE}"
              "${_target_dir}=/rust-target" "${_tgt_native}=/rust-target")
    string(APPEND _rustflags " --remap-path-prefix=${_pair}")
endforeach()

foreach(_tool cargo rustc)
    execute_process(COMMAND "${RUSTUP}" which --toolchain "${TOOLCHAIN}" ${_tool}
                    OUTPUT_VARIABLE _path OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0 OR NOT EXISTS "${_path}")
        message(FATAL_ERROR "rust-build-exe: ${_tool} of toolchain ${TOOLCHAIN} not found")
    endif()
    set(_${_tool} "${_path}")
endforeach()

if(RESOURCE_RC)
    get_filename_component(_rc_abs "${RESOURCE_RC}" ABSOLUTE)
    set(_res_obj "${WORK_DIR}/audiodg-res.obj")
    if(RUST_TARGET MATCHES "windows-msvc")
        get_filename_component(_res_out "${_res_obj}" ABSOLUTE)
        execute_process(COMMAND "${WINDRES_OR_RC}" /nologo /fo "${_res_out}" "${_rc_abs}"
                        RESULT_VARIABLE _rc RESULT)
        if(NOT _rc RESULT EQUAL 0)
            message(FATAL_ERROR "rust-build-exe: rc failed on ${_rc_abs}")
        endif()
    else()
        execute_process(COMMAND "${WINDRES_OR_RC}" -O coff -o "${_res_obj}" "${_rc_abs}"
                        RESULT_VARIABLE _rc RESULT)
        if(NOT _rc RESULT EQUAL 0)
            message(FATAL_ERROR "rust-build-exe: windres failed on ${_rc_abs}")
        endif()
    endif()
    file(TO_NATIVE_PATH "${_res_obj}" _res_native)
    string(APPEND _rustflags " -Clink-args=${_res_native}")
endif()

set(ENV{RUSTUP_TOOLCHAIN} "${TOOLCHAIN}")
set(ENV{RUSTC} "${_rustc}")
set(ENV{CARGO_HOME} "${_cargo_home}")
set(ENV{CARGO_TARGET_DIR} "${_tgt_native}")
if(RUST_TARGET MATCHES "windows-msvc")
    string(APPEND _rustflags " -Cdebuginfo=line-tables-only -Ccontrol-flow-guard=yes")
endif()
# Control Flow Guard: the msvc leg gets /guard:cf (lld-link); the GNU leg cannot
# express CFG today (rustc maps -Ccontrol-flow-guard to the msvc linker only), so
# audiodg.exe from the clang/RosBE build ships without it - recorded in
# audio-renaissance/stageb-pe-headers.txt.
set(ENV{RUSTFLAGS} "${_rustflags}")
set(ENV{CARGO_INCREMENTAL} "0")
unset(ENV{CARGO_BUILD_RUSTFLAGS})
unset(ENV{CARGO_ENCODED_RUSTFLAGS})
unset(ENV{RUSTC_WRAPPER})

execute_process(
    COMMAND "${_cargo}" build --release --locked --offline --bin "${CRATE}"
    WORKING_DIRECTORY "${MANIFEST_DIR}"
    RESULT_VARIABLE _rc OUTPUT_VARIABLE _output ERROR_VARIABLE _output)
if(_output MATCHES "will be ignored")
    message(FATAL_ERROR "rust-build-exe: a cargo warning that must not be ignored")
endif()
if(NOT _rc EQUAL 0)
    message(STATUS "cargo output:
${_output}")
    message(FATAL_ERROR "rust-build-exe: cargo build failed (${_rc}); output printed above")
endif()

set(_exe "${_target_dir}/${RUST_TARGET}/release/${CRATE}.exe")
if(NOT EXISTS "${_exe}")
    message(FATAL_ERROR "rust-build-exe: expected output ${_exe} missing")
endif()

if(ALLOWED_DLLS)
    string(REPLACE "," ";" _allowed "${ALLOWED_DLLS}")
    execute_process(COMMAND "${LLVM_OBJDUMP}" -p "${_exe}"
                    OUTPUT_VARIABLE _imports RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "rust-build-exe: llvm-objdump failed on ${_exe}")
    endif()
    string(REGEX MATCHALL "DLL Name: [^\n]+" _dlls "${_imports}")
    set(_bad "")
    foreach(_d ${_dlls})
        string(REGEX REPLACE "DLL Name: " "" _name "${_d}")
        string(TOLOWER "${_name}" _name)
        string(REGEX REPLACE "\\.dll$" "" _name "${_name}")
        if(NOT _name IN_LIST _allowed)
            list(APPEND _bad "${_name}")
        endif()
    endforeach()
    if(_bad)
        list(REMOVE_DUPLICATES _bad)
        message(FATAL_ERROR "rust-build-exe: ${CRATE} imports DLLs outside its allowed list: ${_bad}")
    endif()
endif()

execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_exe}" "${OUTPUT}")
