spec2def(gpedit.dll gpedit.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    gpedit.cpp
    CGroupPolicyObject.cpp
    CGroupPolicyObject.hpp
    pol.cpp
    pol.hpp
    apply.cpp
    apply.hpp
    precomp.h
    resource.h)

add_library(gpedit MODULE
    ${SOURCE}
    guid.c
    gpedit.rc
    ${CMAKE_CURRENT_BINARY_DIR}/gpedit.def)

set_module_type(gpedit win32dll UNICODE)
target_link_libraries(gpedit uuid cpprt atl_classes)
set_target_cpp_properties(gpedit WITH_EXCEPTIONS)
add_importlibs(gpedit advapi32 ole32 shlwapi msvcrt kernel32 ntdll)
add_pch(gpedit precomp.h SOURCE)
add_cd_file(TARGET gpedit DESTINATION reactos/system32 FOR all)
