# Orosi Calculator
# C++20 Win32 application
# Baseline: b778f36d01e1 (Carlo Bramini's original + modern rewrite)
# IEEE edition (MPFR_BACKEND=OFF)

set(root "${CMAKE_CURRENT_SOURCE_DIR}")

# Generate app.rc from app.rc.in with locale includes
file(GLOB locales CONFIGURE_DEPENDS "${root}/upstream/lang/*.rc")
foreach(locale IN LISTS locales)
  string(APPEND locale_includes "#include \"${locale}\"\n")
endforeach()
configure_file(src/app.rc.in "${CMAKE_CURRENT_BINARY_DIR}/app.rc" @ONLY)

# One target: the engine and plot sources build inside calc.exe so they get the
# module CRT, C++ runtime and exception settings of the executable.
add_executable(calc
    src/window.cpp
    src/number.cpp
    src/expression.cpp
    src/dates.cpp
    src/conversion.cpp
    src/legacy_ieee.cpp
    src/graph.cpp
    src/rates.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/app.rc"
)
target_include_directories(calc PRIVATE upstream src)
set_module_type(calc win32gui UNICODE)
set_target_cpp_properties(calc WITH_EXCEPTIONS)
# windows.h min/max macros would break std::min/std::max in the owner sources
target_compile_definitions(calc PRIVATE NOMINMAX)
if(MSVC)
  target_compile_options(calc PRIVATE /utf-8)
else()
  target_compile_options(calc PRIVATE -Wno-logical-op-parentheses)
endif()
set_property(TARGET calc PROPERTY CXX_STANDARD 20)
set_property(TARGET calc PROPERTY CXX_STANDARD_REQUIRED ON)
target_link_libraries(calc cppstl17 cpprt uuid)
add_importlibs(calc
    advapi32 comctl32 gdi32 dwmapi uxtheme winhttp ole32 oleacc
    user32 kernel32 ucrtbase ntdll
)
add_cd_file(TARGET calc DESTINATION reactos/system32 FOR all)

# Ship licenses
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/licenses/COPYING DESTINATION reactos/licenses FOR all RENAME Orosi-Calculator-COPYING)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/licenses/COPYING.LIB DESTINATION reactos/licenses FOR all RENAME Orosi-Calculator-COPYING.LIB)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/licenses/LICENSE-FORMA.md DESTINATION reactos/licenses FOR all RENAME Orosi-Calculator-LICENSE-FORMA.md)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/upstream/copying.txt DESTINATION reactos/licenses FOR all RENAME Orosi-Calculator-Bramini-COPYING.txt)

# Tests (optional, can be built as rostests separately)
# add_executable(calc_numerical_tests tests/numerical.cpp)
# target_link_libraries(calc_numerical_tests PRIVATE calc_engine)
# add_test(NAME CalcNumerical COMMAND calc_numerical_tests)
