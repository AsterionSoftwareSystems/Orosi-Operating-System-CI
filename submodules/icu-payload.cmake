# SPDX-License-Identifier: GPL-3.0-only
# SPDX-FileCopyrightText: 2026 Ahmed ARIF
#
# Full ICU icu.dll of a LiberNT release. The image keeps the stub icu.dll; the
# second stage installs libernt-icu-<release>-<arch>.msi over it. The build
# only catalogs the payload icu.dll so code integrity accepts the installed one.
# sdk/tools/icu_payload.py builds the payload.

set(ICU_PAYLOAD_RELEASE "72.1-1")
set(ICU_PAYLOAD_SHA256_arm64 "9d5d74e3f85066116953d168303d0577e2a218bfc48ed12b003fb9339906e8c8")
# amd64: our own payload, built 2026-12-02 by sdk/tools/icu_payload.py from unicode-org's
# icu4c-72_1-src.tgz, whose bytes were verified against the ICU project's published SHASUM512 before
# the build. icu_payload.py now writes reproducible archives, so this hash survives a rebuild of the
# same sources. It is OUR zip: a configure that reaches the published release asset instead gets a
# hash mismatch and keeps the stub icu.dll, which is deliberate - the published amd64 asset is a
# third-party build with no attestation and no checked correspondence to the source tarball. Pass
# -DICU_PAYLOAD=<our zip> to catalog the full ICU until the payload is published on our own channel.
set(ICU_PAYLOAD_SHA256_amd64 "bc0aced4f7bb25fcba106fb308fd346ea128ea99db4d945531769544164f1cbb")
# A zip hash only says the archive is ours; pin the file that actually ships too. Checked after the
# extract below, and it is the only check a -DICU_PAYLOAD zip gets. Empty means "do not check".
set(ICU_PAYLOAD_DLL_SHA256_amd64 "189f21dc6bd69dd1cf8381347050ce3131935f7972695783673aa88a5b730fac")
# i386: still the provisional hash of a local build nobody can reproduce, left alone on purpose.
# Rebuild it the way amd64 was done when i386 is wanted; see the ICU payload report in the hive
# (shared/libernt/lab/ICU-PAYLOAD-SHA.md).
set(ICU_PAYLOAD_SHA256_i386 "bb2057ed660e78538afc28bb39904ec72ecf3279375840ff88f4751aacd5b2bc")
set(ICU_PAYLOAD "" CACHE FILEPATH "Local ICU payload .zip used instead of downloading the release asset")

include("${CMAKE_CURRENT_LIST_DIR}/payload-download.cmake")

if(ARM64EC_RUNTIME)
    return()
endif()

set(_payload_name "libernt-icu-${ICU_PAYLOAD_RELEASE}-${ARCH}.zip")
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
    libernt_download_payload(LiberNT/LiberNT "icu-${ICU_PAYLOAD_RELEASE}" "${_payload_name}"
        "${_payload_zip}" "${_payload_hash}" _payload_error)
    if(NOT _payload_error STREQUAL "")
        message(STATUS "ICU: downloading the payload failed (${_payload_error}); "
            "the second-stage icu.dll will not be cataloged.")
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
