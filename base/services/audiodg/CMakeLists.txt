# Audio Renaissance Stage B: the audiodg workspace. Inert unless Rust is on;
# LIBERNT_ENABLE_RUST stays OFF until the stage gates pass, so default builds
# and CI are unchanged.
if(LIBERNT_ENABLE_RUST)
    add_subdirectory(audiodg)

    # The unit tests of the crates run on the build machine, on the host
    # target. orosi-audio-win leaves out its Windows calls there and tests the
    # rest. The audiodg program crate is Windows-only and is excluded.
    file(GLOB_RECURSE _audio_pure_src CONFIGURE_DEPENDS
         ${CMAKE_CURRENT_SOURCE_DIR}/orosi-audio-*/src/*.rs
         ${CMAKE_CURRENT_SOURCE_DIR}/orosi-audio-*/Cargo.toml)
    set(LIBERNT_AUDIO_PURE_MEMBERS "orosi-audio-dsp,orosi-audio-engine,orosi-audio-proto,orosi-audio-win"
        CACHE STRING "Workspace members tested by audiodg_cargo_test")
    set(_audio_cargo_test ${CMAKE_CURRENT_BINARY_DIR}/audio-cargo-test.stamp)
    add_custom_command(
        OUTPUT ${_audio_cargo_test}
        COMMAND ${CMAKE_COMMAND}
                -DRUSTUP=${LIBERNT_RUSTUP_EXECUTABLE}
                -DTOOLCHAIN=${LIBERNT_RUST_TOOLCHAIN}
                -DMANIFEST_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                -DSTAMP=${_audio_cargo_test}
                -DPURE_MEMBERS=${LIBERNT_AUDIO_PURE_MEMBERS}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cargo-test.cmake
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/Cargo.toml
                ${CMAKE_CURRENT_SOURCE_DIR}/Cargo.lock
                ${_audio_pure_src}
        COMMENT "Rust: cargo test (host target) for the audio workspace"
        VERBATIM)
    add_custom_target(audiodg_cargo_test ALL DEPENDS ${_audio_cargo_test})
endif()
