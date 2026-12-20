project(rapps)

include_directories(
    ${REACTOS_SOURCE_DIR}/sdk/lib/cryptlib
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/libs/zlib)
include_directories(SYSTEM ${REACTOS_SOURCE_DIR}/sdk/lib/3rdparty/zlib/contrib)
include_directories(include ${CMAKE_CURRENT_BINARY_DIR})

# The Orosi Store catalog: db/*.txt (UTF-8) become rappmgr2.cab in system32, the database the Store starts from without any
# network; the same cab published at OROSI_STORE_CATALOG_URL is what "Update database" fetches.
set(OROSI_STORE_CATALOG_URL "https://github.com/LeewayOpenSoftware/Orosi/releases/latest/download/rappmgr2.cab"
    CACHE STRING "URL of the online Orosi Store catalog (rappmgr2.cab)")
# Root certificates the online catalog host may chain to: SHA-256 of the DER root, lower-case hex, ';'-separated. Empty (the default:
# the GitHub release host chains to DigiCert or Sectigo roots that rotate) means WinInet's normal chain validation and no pinning.
set(OROSI_STORE_CATALOG_PINNED_ROOTS "" CACHE STRING "SHA-256 fingerprints of the roots pinned for the online catalog download")
set(_catalog_pins "")
foreach(_pin ${OROSI_STORE_CATALOG_PINNED_ROOTS})
    string(APPEND _catalog_pins "L\"${_pin}\", ")
endforeach()
if(_catalog_pins)
    add_definitions(-DUSE_CERT_PINNING)
endif()
configure_file(include/catalog.h.in ${CMAKE_CURRENT_BINARY_DIR}/catalog.h @ONLY)

file(GLOB _catalog_entries CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/db/*.txt)
set(_catalog_utf16)
foreach(_entry ${_catalog_entries})
    get_filename_component(_entry_name ${_entry} NAME)
    add_custom_command(
        OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/db/${_entry_name}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/db
        COMMAND native-utf16le ${_entry} ${CMAKE_CURRENT_BINARY_DIR}/db/${_entry_name}
        DEPENDS native-utf16le ${_entry})
    list(APPEND _catalog_utf16 ${CMAKE_CURRENT_BINARY_DIR}/db/${_entry_name})
endforeach()
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/rappmgr2.cab
    COMMAND native-cabman -M mszip -S ${CMAKE_CURRENT_BINARY_DIR}/rappmgr2.cab ${_catalog_utf16}
    DEPENDS native-cabman ${_catalog_utf16})
add_custom_target(rapps_catalog ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/rappmgr2.cab)
add_cd_file(TARGET rapps_catalog FILE ${CMAKE_CURRENT_BINARY_DIR}/rappmgr2.cab DESTINATION reactos/system32 FOR all)

list(APPEND SOURCE
    appdb.cpp
    appinfo.cpp
    appview.cpp
    asyncinet.cpp
    cabinet.cpp
    configparser.cpp
    download.cpp
    geninst.cpp
    gui.cpp
    integrity.cpp
    loaddlg.cpp
    misc.cpp
    settings.cpp
    settingsdlg.cpp
    unattended.cpp
    winmain.cpp
    include/appdb.h
    include/appinfo.h
    include/appview.h
    include/asyncinet.h
    include/configparser.h
    include/crichedit.h
    include/defines.h
    include/dialogs.h
    include/download.h
    include/gui.h
    include/misc.h
    include/rapps.h
    include/resource.h
    include/rosui.h
    include/settings.h
    include/unattended.h
    include/winmain.h
    ${ZLIB_SOURCE}
)

file(GLOB_RECURSE rapps_rc_deps res/*.*)
add_rc_deps(rapps.rc ${rapps_rc_deps})
add_executable(rapps ${SOURCE} rapps.rc)
add_dependencies(rapps rapps_catalog)
add_pch(rapps include/rapps.h SOURCE)
set_module_type(rapps win32gui UNICODE)
target_link_libraries(rapps conutils uuid cpprt atl_classes minizip zlib)
add_importlibs(rapps advapi32 bcrypt comctl32 gdi32 wininet crypt32 cryptui user32 shell32 shlwapi ole32 setupapi gdiplus msvcrt kernel32 ntdll)
add_dependencies(rapps rappsmsg)
add_message_headers(ANSI rappsmsg.mc)
add_cd_file(TARGET rapps DESTINATION reactos/system32 FOR all)
