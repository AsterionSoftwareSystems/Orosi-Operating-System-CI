
# FatFs compiled for user mode with UTF-16 names (its label API takes the
# volume label as the caller gives it); the exFAT driver builds its own copy.
set(EXFATLIB_FATFS_DIR ${REACTOS_SOURCE_DIR}/sdk/lib/3rdparty/fatfs)
add_library(exfatlib_fatfs STATIC
    ${EXFATLIB_FATFS_DIR}/ff.c
    ${EXFATLIB_FATFS_DIR}/ffunicode.c)
target_include_directories(exfatlib_fatfs PUBLIC ${EXFATLIB_FATFS_DIR})
target_compile_definitions(exfatlib_fatfs PUBLIC FF_USE_REACTOS_TYPES FF_LFN_UNICODE=1 UNICODE _UNICODE)
add_dependencies(exfatlib_fatfs psdk xdk)

list(APPEND SOURCE
    src/core.cpp
    env/nt/ntvolume.cpp)

add_library(exfatlib ${SOURCE})
target_include_directories(exfatlib PUBLIC include)
target_link_libraries(exfatlib exfatlib_fatfs)
add_dependencies(exfatlib psdk xdk)
