
add_rust_executable(audiodg
    MANIFEST_DIR ${CMAKE_CURRENT_SOURCE_DIR}
    CRATE audiodg
    CRATE_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/../orosi-audio-dsp ${CMAKE_CURRENT_SOURCE_DIR}/../orosi-audio-engine
        ${CMAKE_CURRENT_SOURCE_DIR}/../orosi-audio-proto ${CMAKE_CURRENT_SOURCE_DIR}/../orosi-audio-win
    RESOURCE_RC ${CMAKE_CURRENT_SOURCE_DIR}/audiodg.rc
    ALLOWED_DLLS kernel32 ntdll advapi32
        api-ms-win-core-synch-l1-2-0
        api-ms-win-crt-environment-l1-1-0
        api-ms-win-crt-heap-l1-1-0
        api-ms-win-crt-locale-l1-1-0
        api-ms-win-crt-math-l1-1-0
        api-ms-win-crt-private-l1-1-0
        api-ms-win-crt-runtime-l1-1-0
        api-ms-win-crt-stdio-l1-1-0
        api-ms-win-crt-string-l1-1-0
        api-ms-win-crt-time-l1-1-0)

# Like registry_inf: a literal path keeps the image lists off
# $<TARGET_FILE:audiodg>, which mis-wires on the imported executable; the
# custom target carries the build-order dependency.
add_cd_file(TARGET audiodg_rust
            FILE ${CMAKE_CURRENT_BINARY_DIR}/audiodg.exe
            DESTINATION reactos/system32 FOR all)
