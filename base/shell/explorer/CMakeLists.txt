PROJECT(SHELL)

if(DBG)
    add_definitions(-D_DEBUG=1) # CORE-17505
endif()

list(APPEND SOURCE
    appbar.cpp
    desktop.cpp
    explorer.cpp
    jumplist.cpp
    notifyiconscust.cpp
    rshell.cpp
    settings.cpp
    shellservice.cpp
    startbutton.cpp
    startctxmnu.cpp
    startmnu.cpp
    startmnu2.cpp
    startmnu3.cpp
    startmnucommon.cpp
    startmnucust.cpp
    startmnusearch.cpp
    startmnusite.cpp
    startup.cpp
    syspager.cpp
    taskband.cpp
    taskbarpin.cpp
    taskswnd.cpp
    taskview.cpp
    tbsite.cpp
    trayclock.cpp
    traydeskbtn.cpp
    trayflyouts.cpp
    traymanager.cpp
    trayntfy.cpp
    trayprop.cpp
    traywnd.cpp
    util.cpp
    precomp.h)

file(GLOB explorer_rc_deps res/*.*)
add_rc_deps(explorer.rc ${explorer_rc_deps}
    ${REACTOS_SOURCE_DIR}/media/graphics/start-button/default.png
    ${REACTOS_SOURCE_DIR}/media/graphics/start-button/hover.png
    ${REACTOS_SOURCE_DIR}/media/graphics/start-button/pressed.png
    ${REACTOS_SOURCE_DIR}/dll/shellext/netshell/res/122.ico
    ${REACTOS_SOURCE_DIR}/dll/shellext/netshell/res/123.ico
    ${REACTOS_SOURCE_DIR}/dll/shellext/netshell/res/124.ico
    ${REACTOS_SOURCE_DIR}/dll/shellext/netshell/res/125.ico
    ${REACTOS_SOURCE_DIR}/dll/shellext/netshell/res/126.ico
    ${REACTOS_SOURCE_DIR}/dll/shellext/netshell/res/127.ico
    ${REACTOS_SOURCE_DIR}/dll/shellext/netshell/res/120.ico
    ${REACTOS_SOURCE_DIR}/dll/shellext/stobject/resources/tray/speaker_0.ico
    ${REACTOS_SOURCE_DIR}/dll/shellext/stobject/resources/tray/speaker_1.ico
    ${REACTOS_SOURCE_DIR}/dll/shellext/stobject/resources/tray/speaker_2.ico
    ${REACTOS_SOURCE_DIR}/dll/shellext/stobject/resources/tray/speaker_3.ico
    ${REACTOS_SOURCE_DIR}/dll/shellext/stobject/resources/tray/speaker_mute.ico)
# Quick settings panel: C++20, built apart so the rest of explorer keeps its standard and precompiled header
add_library(explorer_quicksettings STATIC qspanel.cpp qsaccess.cpp qswlan.cpp)
set_property(TARGET explorer_quicksettings PROPERTY CXX_STANDARD 20)
set_property(TARGET explorer_quicksettings PROPERTY CXX_STANDARD_REQUIRED ON)
target_compile_definitions(explorer_quicksettings PRIVATE UNICODE _UNICODE)
if(MSVC)
    set_target_cpp_properties(explorer_quicksettings WITH_EXCEPTIONS)
endif()
target_link_libraries(explorer_quicksettings shellframe atl_classes cppstl cpprt)
add_dependencies(explorer_quicksettings psdk)

add_executable(explorer ${SOURCE} appsindex.cpp explorer.rc)
target_link_libraries(explorer explorer_quicksettings shellframe uuid wine cpprt atl_classes)
set_module_type(explorer win32gui UNICODE)
add_importlibs(explorer windows.storage setupapi advapi32 gdi32 gdiplus user32 comctl32 ole32 oleaut32 shell32 explorerframe shlwapi shdocvw version uxtheme winmm iphlpapi powrprof oleacc msvcrt kernel32 ntdll)
add_pch(explorer precomp.h SOURCE)
add_cd_file(TARGET explorer DESTINATION reactos FOR all)
