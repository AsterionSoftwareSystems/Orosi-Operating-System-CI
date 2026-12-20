
# Out-of-line copies of the stdio functions the UCRT headers keep inline (printf, sprintf,
# swprintf_s...). Objects compiled against the classic CRT headers call them as exports, which
# ucrtbase.dll does not have; a UCRT module links this library so those objects resolve.
get_property(INCLUDE_DIRS DIRECTORY . PROPERTY INCLUDE_DIRECTORIES)
list(REMOVE_ITEM INCLUDE_DIRS "${REACTOS_SOURCE_DIR}/sdk/include/crt")
set_property(DIRECTORY . PROPERTY INCLUDE_DIRECTORIES ${INCLUDE_DIRS})
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/ucrt)

add_library(legacy_stdio_definitions STATIC legacy_stdio_definitions.cpp)
add_dependencies(legacy_stdio_definitions psdk)
target_compile_options(legacy_stdio_definitions PRIVATE -fno-builtin)
