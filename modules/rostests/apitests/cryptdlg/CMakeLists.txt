# cryptdlg contracts, signed trust lists and isolated registration, ported from
# the CryptDlg delivery tests. Memory stores, ephemeral CNG keys and a
# process-local HKLM view only. The delivery's Python revocation fixture
# generator is test-only and is not part of this tree or the image.

set(_cryptdlg ${REACTOS_SOURCE_DIR}/dll/win32/cryptdlg/src)

list(APPEND SOURCE
    cryptdlg.cpp
    ${_cryptdlg}/store_ops.cpp
    ${_cryptdlg}/trust.cpp
    ${_cryptdlg}/signed_ctl.cpp
    testlist.c)

add_executable(cryptdlg_apitest ${SOURCE})
set_property(TARGET cryptdlg_apitest PROPERTY CXX_STANDARD 20)
set_property(TARGET cryptdlg_apitest PROPERTY CXX_STANDARD_REQUIRED ON)
set_target_cpp_properties(cryptdlg_apitest WITH_EXCEPTIONS)
target_compile_definitions(cryptdlg_apitest PRIVATE $<$<COMPILE_LANGUAGE:CXX>:NOMINMAX> WIN32_LEAN_AND_MEAN CERT_CHAIN_PARA_HAS_EXTRA_FIELDS)
target_include_directories(cryptdlg_apitest PRIVATE ${_cryptdlg})
target_link_libraries(cryptdlg_apitest wine cppstl17 cpprt)
set_module_type(cryptdlg_apitest win32cui)
add_importlibs(cryptdlg_apitest crypt32 wintrust ncrypt bcrypt advapi32 user32 ucrtbase kernel32 ntdll)
add_dependencies(cryptdlg_apitest psdk)
add_rostests_file(TARGET cryptdlg_apitest)
