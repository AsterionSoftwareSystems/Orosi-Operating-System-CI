# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright 2026 Leeway Open Software
add_executable(lowilrun lowilrun.c)
set_module_type(lowilrun win32cui UNICODE)
add_importlibs(lowilrun advapi32 msvcrt kernel32)
add_rostests_file(TARGET lowilrun)
