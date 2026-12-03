# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright 2026 Leeway Open Software
list(APPEND SOURCE
    Virtualization.c)

list(APPEND PCH_SKIP_SOURCE
    testlist.c)

add_executable(m3virt_apitest
    ${SOURCE}
    ${PCH_SKIP_SOURCE})

target_link_libraries(m3virt_apitest wine ${PSEH_LIB})
set_module_type(m3virt_apitest win32cui)
add_importlibs(m3virt_apitest advapi32 netapi32 userenv msvcrt kernel32 ntdll)
add_pch(m3virt_apitest precomp.h "${PCH_SKIP_SOURCE}")
add_rostests_file(TARGET m3virt_apitest)
