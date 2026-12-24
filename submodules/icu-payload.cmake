# SPDX-License-Identifier: GPL-3.0-only
# SPDX-FileCopyrightText: 2026 Ahmed ARIF
#
# Full ICU icu.dll of a release. When the pinned payload is verified the
# image ships it (ICU_PAYLOAD_DLL, ICU_PAYLOAD_LICENSE) in place of the stub, as
# Windows ships icu.dll; without it the stub stays and the second stage installs
# the package of [ICU.<arch>] in oobeapps.inf over it. The payload icu.dll is cataloged so
# code integrity accepts it either way.
# sdk/tools/icu_payload.py builds the payload.

set(ICU_PAYLOAD_RELEASE "72.1-1")
set(_payload_repository "LiberNT/LiberNT")
set(_payload_prefix "libernt-icu")
if(ARCH STREQUAL "amd64")
    set(ICU_PAYLOAD_RELEASE "72.1-2")
    set(_payload_repository "LeewayOpenSoftware/Orosi")
    set(_payload_prefix "orosi-icu")
endif()
set(ICU_PAYLOAD_SHA256_arm64 "9d5d74e3f85066116953d168303d0577e2a218bfc48ed12b003fb9339906e8c8")
set(ICU_PAYLOAD_SHA256_amd64 "5f3c70da0ddfdcc3dbe38956846adaba33cdb6363fa197db2e2f7de130c6b38b")
# The dll that actually ships, checked after the extract below; empty means "do not check".
set(ICU_PAYLOAD_DLL_SHA256_amd64 "d54687fef64983f5acb5a2312d01ede7318e6a5d2bafeee1ef3dc554d779e76e")
# i386: a provisional local-build hash that matches nothing, so the stub stays; rebuild it the way
# amd64 was done when i386 is wanted.
set(ICU_PAYLOAD_SHA256_i386 "bb2057ed660e78538afc28bb39904ec72ecf3279375840ff88f4751aacd5b2bc")
set(ICU_PAYLOAD "" CACHE FILEPATH "Local ICU payload .zip used instead of downloading the release asset")

include("${CMAKE_CURRENT_LIST_DIR}/payload-download.cmake")

if(ARM64EC_RUNTIME)
    return()
endif()

set(_payload_name "${_payload_prefix}-${ICU_PAYLOAD_RELEASE}-${ARCH}.zip")
set(_payload_dir "${REACTOS_BINARY_DIR}/submodules/icu-payload")
set(_payload_extract "${_payload_dir}/${ICU_PAYLOAD_RELEASE}")
file(MAKE_DIRECTORY "${_payload_dir}")

if(ICU_PAYLOAD)
    get_filename_component(_payload_zip "${ICU_PAYLOAD}" ABSOLUTE)
    if(NOT EXISTS "${_payload_zip}")
        message(FATAL_ERROR "ICU_PAYLOAD does not exist: ${_payload_zip}")
    endif()
else()
    set(_payload_hash "${ICU_PAYLOAD_SHA256_${ARCH}}")
    if(NOT _payload_hash)
        return()
    endif()
    set(_payload_zip "${_payload_dir}/${_payload_name}")
    libernt_download_payload("${_payload_repository}" "icu-${ICU_PAYLOAD_RELEASE}" "${_payload_name}"
        "${_payload_zip}" "${_payload_hash}" _payload_error)
    if(NOT _payload_error STREQUAL "")
        if(ARCH STREQUAL "amd64")
            message(FATAL_ERROR "Downloading the ICU payload failed: ${_payload_error}\n"
                "To build offline, pass a local copy with -DICU_PAYLOAD=<zip>.")
        endif()
        message(STATUS "ICU: downloading the payload failed (${_payload_error}); the image keeps the small icu.dll.")
        return()
    endif()
endif()

file(SHA256 "${_payload_zip}" _payload_zip_hash)
set(_payload_stamp "${_payload_extract}.sha256")
set(_payload_extracted_hash "")
if(EXISTS "${_payload_stamp}")
    file(READ "${_payload_stamp}" _payload_extracted_hash)
endif()
if(NOT _payload_extracted_hash STREQUAL _payload_zip_hash)
    file(REMOVE_RECURSE "${_payload_extract}")
    file(ARCHIVE_EXTRACT INPUT "${_payload_zip}" DESTINATION "${_payload_extract}")
    file(WRITE "${_payload_stamp}" "${_payload_zip_hash}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_payload_zip}")

if(NOT EXISTS "${_payload_extract}/system32/icu.dll")
    message(FATAL_ERROR "The ICU payload lacks system32/icu.dll")
endif()

# The dll is what gets cataloged and installed, so verify it and not only its wrapper.
set(_payload_dll_want "${ICU_PAYLOAD_DLL_SHA256_${ARCH}}")
if(_payload_dll_want)
    file(SHA256 "${_payload_extract}/system32/icu.dll" _payload_dll_hash)
    if(NOT _payload_dll_hash STREQUAL _payload_dll_want)
        message(FATAL_ERROR "The ICU payload icu.dll is not the pinned one "
            "(SHA256 ${_payload_dll_hash}, expected ${_payload_dll_want})")
    endif()
endif()
set_property(GLOBAL APPEND PROPERTY CI_SYSTEM_FILES "${_payload_extract}/system32/icu.dll")
set(ICU_PAYLOAD_DLL "${_payload_extract}/system32/icu.dll")
set(ICU_PAYLOAD_LICENSE "${_payload_extract}/licenses/ICU-LICENSE")
