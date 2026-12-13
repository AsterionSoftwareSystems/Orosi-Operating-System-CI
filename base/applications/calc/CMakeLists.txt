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

# Numerical engine library
add_library(calc_engine STATIC
    src/number.cpp
    src/expression.cpp
    src/dates.cpp
    src/conversion.cpp
    src/legacy_ieee.cpp
)
target_include_directories(calc_engine PUBLIC upstream src)
set_property(TARGET calc_engine PROPERTY CXX_STANDARD 20)
set_property(TARGET calc_engine PROPERTY CXX_STANDARD_REQUIRED ON)
if(MSVC)
  target_compile_options(calc_engine PRIVATE /utf-8)
endif()

# Graph and rates library
add_library(calc_plot STATIC
    src/graph.cpp
    src/rates.cpp
)
set_property(TARGET calc_plot PROPERTY CXX_STANDARD 20)
set_property(TARGET calc_plot PROPERTY CXX_STANDARD_REQUIRED ON)
target_link_libraries(calc_plot PUBLIC calc_engine)

# Main executable
add_executable(calc
    src/window.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/app.rc"
)
set_module_type(calc win32gui UNICODE)
set_property(TARGET calc PROPERTY CXX_STANDARD 20)
set_property(TARGET calc PROPERTY CXX_STANDARD_REQUIRED ON)
target_link_libraries(calc PRIVATE calc_plot calc_engine)
target_link_libraries(calc PRIVATE cppstl17 cpprt uuid)
add_importlibs(calc
    advapi32 comctl32 gdi32 dwmapi uxtheme winhttp ole32 oleacc
    user32 kernel32 msvcrt ntdll
)
add_cd_file(TARGET calc DESTINATION reactos/system32 FOR all)

# Ship licenses
add_cd_file(FILE licenses/COPYING DESTINATION reactos/licenses FOR all RENAME Orosi-Calculator-COPYING)
add_cd_file(FILE licenses/COPYING.LIB DESTINATION reactos/licenses FOR all RENAME Orosi-Calculator-COPYING.LIB)
add_cd_file(FILE licenses/LICENSE-FORMA.md DESTINATION reactos/licenses FOR all RENAME Orosi-Calculator-LICENSE-FORMA.md)
add_cd_file(FILE upstream/copying.txt DESTINATION reactos/licenses FOR all RENAME Orosi-Calculator-Bramini-COPYING.txt)

# Tests (optional, can be built as rostests separately)
# add_executable(calc_numerical_tests tests/numerical.cpp)
# target_link_libraries(calc_numerical_tests PRIVATE calc_engine)
# add_test(NAME CalcNumerical COMMAND calc_numerical_tests)
