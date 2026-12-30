spec2def(nci.dll nci.spec ADD_IMPORTLIB)

add_library(nci MODULE
    nci.c
    ${CMAKE_CURRENT_BINARY_DIR}/nci_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/nci.def)

set_module_type(nci win32dll)
target_link_libraries(nci uuid)
# NciSetConnectionName is an undocumented interface, so its logic is Rust:
# no_std, no heap, panic-free. The same opt-in as the other user-mode crates
# here (amd64 by default, i386 with -DLIBERNT_ENABLE_LRM_RS=ON); without it
# the export reports that it is not supported rather than guessing.
if(DEFINED LIBERNT_NCI_RUST)
    set(_nci_rust ${LIBERNT_NCI_RUST})
elseif(DEFINED LIBERNT_ENABLE_LRM_RS)
    set(_nci_rust ${LIBERNT_ENABLE_LRM_RS})
elseif(ARCH STREQUAL "amd64")
    set(_nci_rust ON)
else()
    set(_nci_rust OFF)
endif()
if(NOT (ARCH STREQUAL "amd64" OR ARCH STREQUAL "i386"))
    set(_nci_rust OFF)
endif()
if(_nci_rust)
    add_rust_staticlib(nci_um_rs
        MANIFEST_DIR ${CMAKE_CURRENT_SOURCE_DIR}/nci-rs
        CRATE nci_um
        FORBID_PANIC
        USERMODE
        ALLOWED_EXTERNS
            memcpy memmove memset memcmp
            ___chkstk_ms __chkstk_ms __chkstk _chkstk _alloca
            # The whole of the crate's FFI: the registry, and nothing else.
            RegOpenKeyExW RegCloseKey RegSetValueExW RegQueryValueExW
            RegEnumKeyExW)
    target_link_libraries(nci nci_um_rs)
else()
    set_property(SOURCE nci.c APPEND PROPERTY COMPILE_DEFINITIONS NCI_NO_RUST)
endif()
add_importlibs(nci advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET nci DESTINATION reactos/system32 FOR all)
