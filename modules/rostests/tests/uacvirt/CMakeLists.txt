# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright 2026 Leeway Open Software
# uacvirt has no manifest, so it is the one program virtualization applies to (when 32-bit); uacvirt_m is the asInvoker control and uacvirt_a the requireAdministrator one
add_executable(uacvirt uacvirt.c)
set_module_type(uacvirt win32cui ENTRYPOINT mainCRTStartup)
add_importlibs(uacvirt advapi32 msvcrt kernel32)
add_rostests_file(TARGET uacvirt)

add_executable(uacvirt_m uacvirt.c uacvirt_m.rc)
set_module_type(uacvirt_m win32cui ENTRYPOINT mainCRTStartup)
add_importlibs(uacvirt_m advapi32 msvcrt kernel32)
add_rostests_file(TARGET uacvirt_m)

add_executable(uacvirt_a uacvirt.c uacvirt_a.rc)
set_module_type(uacvirt_a win32cui ENTRYPOINT mainCRTStartup)
add_importlibs(uacvirt_a advapi32 msvcrt kernel32)
add_rostests_file(TARGET uacvirt_a)
