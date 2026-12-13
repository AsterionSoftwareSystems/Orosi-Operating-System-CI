spec2def(gpedit.dll gpedit.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    gpedit.cpp
    CGroupPolicyObject.cpp
    CGroupPolicyObject.hpp
    apply_export.cpp
    precomp.h
    resource.h)

add_rc_deps(gpedit.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/4.avi
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/101.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/102.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/103.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/104.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/105.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/106.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/res/forma/1229.bmp)

add_library(gpedit MODULE
    ${SOURCE}
    guid.c
    gpedit.rc
    ${CMAKE_CURRENT_BINARY_DIR}/gpedit.def)

set_module_type(gpedit win32dll UNICODE)
target_link_libraries(gpedit uuid cpprt atl_classes preglib)
set_target_cpp_properties(gpedit WITH_EXCEPTIONS)
add_importlibs(gpedit advapi32 ole32 oleaut32 shlwapi msvcrt kernel32 ntdll)
add_pch(gpedit precomp.h SOURCE)
add_cd_file(TARGET gpedit DESTINATION reactos/system32 FOR all)
