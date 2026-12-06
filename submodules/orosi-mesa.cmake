# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 Leeway Open Software
# Orosi-Mesa WGL ICD: orosi_mesa_wgl.dll, upstream Mesa (LeewayOpenSoftware/Orosi-Mesa, branch orosi/26.3,
# llvmpipe + softpipe, static LLVM) built with the LevBE toolchain. Registered as the MSOGL software
# OpenGL driver in place of the mesa_gallium.dll feed build; hardware ICD discovery keeps priority.
# The Lavapipe Vulkan payload (ENABLE_MESA_LLVMPIPE) is independent of this ICD and stays as it is.

if(NOT ARCH MATCHES "^(amd64|i386)$")
    message(FATAL_ERROR "The Orosi-Mesa payload exists for amd64 and i386 only.")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/payload-download.cmake")

set(OROSI_MESA_PAYLOAD_VERSION "26.3.1-1")
set(OROSI_MESA_PAYLOAD_RELEASE "wgl-${OROSI_MESA_PAYLOAD_VERSION}")
set(OROSI_MESA_PAYLOAD_SHA256_amd64 "cd6172bd52a2656ff17fdd5506a4f0dce7051114cd8150dc8428733521b4cb15")
set(OROSI_MESA_PAYLOAD_SHA256_i386 "948578e83cff9999b6b581390ed71e777eadd428d565bfc033cb5a5e96158bbe")
set(OROSI_MESA_PAYLOAD "" CACHE FILEPATH "Local Orosi-Mesa payload .zip used instead of downloading the release asset")

set(_payload_name "orosi-mesa-wgl-${OROSI_MESA_PAYLOAD_VERSION}-${ARCH}.zip")
set(_payload_dir "${CMAKE_CURRENT_BINARY_DIR}/orosi-mesa-payload")
set(_payload_extract "${_payload_dir}/${OROSI_MESA_PAYLOAD_RELEASE}")
file(MAKE_DIRECTORY "${_payload_dir}")

if(OROSI_MESA_PAYLOAD)
    get_filename_component(_payload_zip "${OROSI_MESA_PAYLOAD}" ABSOLUTE)
    if(NOT EXISTS "${_payload_zip}")
        message(FATAL_ERROR "OROSI_MESA_PAYLOAD does not exist: ${_payload_zip}")
    endif()
else()
    set(_payload_hash "${OROSI_MESA_PAYLOAD_SHA256_${ARCH}}")
    if(NOT _payload_hash)
        message(FATAL_ERROR "No published Orosi-Mesa payload for ${ARCH} release ${OROSI_MESA_PAYLOAD_RELEASE}; set OROSI_MESA_PAYLOAD")
    endif()
    set(_payload_zip "${_payload_dir}/${_payload_name}")
    libernt_download_payload(LeewayOpenSoftware/Orosi-Mesa "${OROSI_MESA_PAYLOAD_RELEASE}" "${_payload_name}"
        "${_payload_zip}" "${_payload_hash}" _payload_error)
    if(NOT _payload_error STREQUAL "")
        message(FATAL_ERROR "Downloading the Orosi-Mesa payload failed: ${_payload_error}")
    endif()
endif()

file(SHA256 "${_payload_zip}" _payload_zip_hash)
set(_payload_stamp "${_payload_extract}/.payload-sha256")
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

set(_orosi_mesa_dll "${_payload_extract}/system32/orosi_mesa_wgl.dll")
set(_orosi_mesa_licenses
    MESA-LICENSE.rst LLVM-LICENSE.txt LIBCXX-LICENSE.txt MINGW-W64-COPYING.txt BUILD.txt)
if(NOT EXISTS "${_orosi_mesa_dll}")
    message(FATAL_ERROR "The Orosi-Mesa payload lacks system32/orosi_mesa_wgl.dll")
endif()
foreach(_license ${_orosi_mesa_licenses})
    if(NOT EXISTS "${_payload_extract}/3rdParty/orosi-mesa/${_license}")
        message(FATAL_ERROR "The Orosi-Mesa payload lacks 3rdParty/orosi-mesa/${_license}")
    endif()
    add_cd_file(FILE "${_payload_extract}/3rdParty/orosi-mesa/${_license}" DESTINATION reactos/3rdParty/orosi-mesa FOR all)
endforeach()

add_cd_file(FILE "${_orosi_mesa_dll}" DESTINATION reactos/system32 FOR all)
add_optional_registry_inf(INF "${CMAKE_CURRENT_LIST_DIR}/orosi-mesa.inf" REQUIRES "${_orosi_mesa_dll}")
set_property(GLOBAL APPEND PROPERTY CI_SYSTEM_FILES "${_orosi_mesa_dll}")
message(STATUS "Orosi-Mesa: WGL ICD orosi_mesa_wgl.dll ${OROSI_MESA_PAYLOAD_RELEASE} for ${ARCH} from ${_payload_zip}")
