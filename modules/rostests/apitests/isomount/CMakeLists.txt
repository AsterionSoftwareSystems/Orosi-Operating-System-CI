# Copyright 2026 Leeway Open Software
# SPDX-License-Identifier: GPL-3.0-or-later

add_executable(isomount_apitest isoreg.c isoverb.c testlist.c)
set_module_type(isomount_apitest win32cui)
target_link_libraries(isomount_apitest wine uuid)
add_importlibs(isomount_apitest advapi32 ole32 shell32 user32 msvcrt kernel32)
add_rostests_file(TARGET isomount_apitest)
