
spec2def(netio.sys netio.spec ADD_IMPORTLIB)

# Including AFD is needed by the TDI helpers.
# They have been part of AFD before.

include_directories(
    BEFORE include
    ../afd/include
    ../tdihelpers/include
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/drivers)

list(APPEND SOURCE
    netio.c
    nmr_stubs.c
    nsi.c
    wfp/device.c
    wfp/engine.c
    wfp/flow.c
    wfp/packet.c
    wfp/pend.c
    wfp/layers.c
    fwp_ipsec.c
    iphlp.c
    wskname.c
    wsknamedev.c
    ../tdihelpers/tdi.c
    ../tdihelpers/tdiconn.c
    ${CMAKE_CURRENT_BINARY_DIR}/netio_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/netio.def)

add_library(netio MODULE ${SOURCE})
target_link_libraries(netio wdmsec ${PSEH_LIB})

# Pended classification state (wfp/pend-rs): no_std Rust, no heap, no imports but the fatal stop,
# panic-free (FORBID_PANIC). Always built: callouts rely on FwpsPendClassify0/FwpsPendOperation0.
add_rust_staticlib(wfp_pend_rs
    MANIFEST_DIR ${CMAKE_CURRENT_SOURCE_DIR}/wfp/pend-rs
    CRATE wfp_pend
    ALLOWED_EXTERNS WfpPendFatalStop
    FORBID_PANIC)
target_link_libraries(netio wfp_pend_rs)
target_compile_definitions(netio PRIVATE NDIS620)
set_module_type(netio kernelmodedriver)
add_importlibs(netio ndis ntoskrnl hal)
add_cd_file(TARGET netio DESTINATION reactos/system32/drivers FOR all)
add_registry_inf(netio_reg.inf)
