
spec2def(certmgr.dll certmgr.spec)

list(APPEND SOURCE
    certmgr.cpp
    CCertMgrAbout.cpp
    CCertMgrSnapin.cpp
    precomp.h)

add_rc_deps(certmgr.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/105.avi
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/254.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/255.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/373.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/374.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/375.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/376.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/380.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/381.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/454.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/4018.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/4019.bmp)

add_library(certmgr_snapin MODULE
    ${SOURCE}
    certmgr.rc
    ${CMAKE_CURRENT_BINARY_DIR}/certmgr.def)

set_target_properties(certmgr_snapin PROPERTIES OUTPUT_NAME "certmgr" PDB_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
set_module_type(certmgr_snapin win32dll UNICODE)
target_link_libraries(certmgr_snapin uuid mmc_uuids cpprt atl_classes)
add_importlibs(certmgr_snapin cryptui crypt32 version ole32 oleaut32 shlwapi user32 gdi32 advapi32 msvcrt kernel32 ntdll)
add_dependencies(certmgr_snapin psdk)
add_pch(certmgr_snapin precomp.h SOURCE)
add_cd_file(TARGET certmgr_snapin DESTINATION reactos/system32 FOR all)
