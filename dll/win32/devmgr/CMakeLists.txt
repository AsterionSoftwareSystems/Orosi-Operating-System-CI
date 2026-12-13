PROJECT(DEVMGR)

spec2def(devmgr.dll devmgr.spec ADD_IMPORTLIB)

include_directories(
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/dll
    includes)

list(APPEND SOURCE
    precomp.h
    api.cpp
    properties/advprop.cpp
    properties/devprblm.cpp
    properties/devstatus.cpp
    properties/hwpage.cpp
    properties/hwresource.cpp
    properties/misc.cpp
    devmgmt/ClassNode.cpp
    devmgmt/DeviceNode.cpp
    devmgmt/DeviceView.cpp
    devmgmt/MainWindow.cpp
    devmgmt/Node.cpp
    devmgmt/ResourceNode.cpp
    devmgmt/ResourceTypeNode.cpp
    devmgmt/RootNode.cpp)

file(GLOB devmgr_rc_deps resources/*.ico resources/*.bmp)
add_rc_deps(devmgr.rc
    ${devmgr_rc_deps}
    ${CMAKE_CURRENT_SOURCE_DIR}/resources/forma/214.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/resources/forma/215.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/resources/forma/347.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/resources/forma/348.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/resources/forma/350.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/resources/forma/351.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/resources/forma/352.bmp
    ${CMAKE_CURRENT_SOURCE_DIR}/resources/forma/353.bmp)

add_library(devmgr MODULE
    ${SOURCE}
    devmgr.rc
    ${CMAKE_CURRENT_BINARY_DIR}/devmgr.def)

set_module_type(devmgr win32dll UNICODE)
target_link_libraries(devmgr uuid wine cpprt atl_classes)
set_target_cpp_properties(devmgr WITH_EXCEPTIONS WITH_RTTI)
add_importlibs(devmgr setupapi advapi32 shell32 newdev user32 gdi32 comctl32 version msvcrt kernel32 ole32 oleaut32 uxtheme ntdll)
add_pch(devmgr precomp.h SOURCE)
add_cd_file(TARGET devmgr DESTINATION reactos/system32 FOR all)
