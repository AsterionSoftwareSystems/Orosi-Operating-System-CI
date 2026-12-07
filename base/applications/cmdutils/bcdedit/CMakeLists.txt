#
# PROJECT:     Orosi
# LICENSE:     MIT (https://spdx.org/licenses/MIT)
# PURPOSE:     Boot configuration editor (bcdedit) over the bcdstore contract
# COPYRIGHT:   Copyright 2026 Leeway Open Software
#

add_executable(bcdedit bcdedit.c bcdedit.rc)
set_module_type(bcdedit win32cui UNICODE)
target_link_libraries(bcdedit bcdstore)
add_importlibs(bcdedit ole32 advapi32 msvcrt kernel32)
add_cd_file(TARGET bcdedit DESTINATION reactos/system32 FOR all)
