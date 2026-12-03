# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright 2026 Leeway Open Software
# m3virt has no manifest, so it is the one program virtualization applies to (when 32-bit); m3virt_m is the asInvoker control
add_executable(m3virt m3virt.c)
set_module_type(m3virt win32cui ENTRYPOINT mainCRTStartup)
add_importlibs(m3virt advapi32 msvcrt kernel32)
add_rostests_file(TARGET m3virt)

add_executable(m3virt_m m3virt.c m3virt_m.rc)
set_module_type(m3virt_m win32cui ENTRYPOINT mainCRTStartup)
add_importlibs(m3virt_m advapi32 msvcrt kernel32)
add_rostests_file(TARGET m3virt_m)
