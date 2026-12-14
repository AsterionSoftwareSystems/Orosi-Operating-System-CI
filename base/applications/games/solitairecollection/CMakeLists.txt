# Orosi Solitaire Collection: the owner application (C++20, Win32, GDI+, XAudio2; Klondike, Spider, FreeCell,
# Pyramid and TriPeaks). Snapshot of the owner tree at c21454e plus the 2026-12-13 working tree; the owner's own
# build is CMakeLists.standalone.txt. Independent from sol.exe and spider.exe (AGENTS.md).
# Assets resolve relative to SolitaireCollection.exe (ASSET-MAP.md), so the whole Assets tree installs beside it.

# Windows kept its inbox games under Program Files (Microsoft Games\Solitaire); the Collection follows that layout.
set(SC_INSTALL_DIR "Program Files/Orosi Games/Solitaire Collection")

add_rc_deps(solitairecollection.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/Assets/collection.ico
    ${CMAKE_CURRENT_SOURCE_DIR}/app/dialogs.rc)

add_executable(solitairecollection
    engine/game.cpp
    app/main.cpp
    solitairecollection.rc)

set_target_properties(solitairecollection PROPERTIES OUTPUT_NAME SolitaireCollection)
target_include_directories(solitairecollection PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
set_module_type(solitairecollection win32gui UNICODE)
set_target_cpp_properties(solitairecollection WITH_EXCEPTIONS)
set_property(TARGET solitairecollection PROPERTY CXX_STANDARD 20)
set_property(TARGET solitairecollection PROPERTY CXX_STANDARD_REQUIRED ON)
# NOMINMAX as in the owner build; _USE_MATH_DEFINES for the M_PI the generated xaudio2.h inline helpers use;
# _CRT_SECURE_CPP_OVERLOAD_SECURE_NAMES for the sprintf_s(char (&)[N], ...) templates, on by default in the Windows SDK
target_compile_definitions(solitairecollection PRIVATE NOMINMAX _USE_MATH_DEFINES _CRT_SECURE_CPP_OVERLOAD_SECURE_NAMES=1)
if(MSVC)
    target_compile_options(solitairecollection PRIVATE /utf-8 /permissive-)
endif()
# libmsvcrt first: the C++ runtime also pulls libucrtbase, and a FILE opened by msvcrt.dll must be positioned by
# msvcrt.dll too (_ftelli64 from ucrtbase.dll never returns on a foreign FILE)
target_link_libraries(solitairecollection libmsvcrt cppstl17 cpprt uuid)
add_importlibs(solitairecollection
    gdiplus xaudio2_9 comctl32 winmm shell32 ole32 gdi32 user32 msvcrt kernel32 ntdll)
add_dependencies(solitairecollection psdk)
add_cd_file(TARGET solitairecollection DESTINATION "${SC_INSTALL_DIR}" FOR all)

file(GLOB_RECURSE SC_ASSETS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/Assets" CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/Assets/*")
foreach(_asset IN LISTS SC_ASSETS)
    get_filename_component(_asset_dir "${_asset}" DIRECTORY)
    if(_asset_dir)
        set(_asset_dest "${SC_INSTALL_DIR}/Assets/${_asset_dir}")
    else()
        set(_asset_dest "${SC_INSTALL_DIR}/Assets")
    endif()
    add_cd_file(FILE "${CMAKE_CURRENT_SOURCE_DIR}/Assets/${_asset}" DESTINATION "${_asset_dest}" FOR all)
endforeach()
