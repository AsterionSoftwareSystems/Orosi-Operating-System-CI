# PROJECT:     Orosi portabledevicewiacompat.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for portabledevicewiacompat.dll

add_rc_deps(portabledevicewiacompat.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/400.bmp)

add_library(portabledevicewiacompat MODULE
    portabledevicewiacompat.rc)

set_target_properties(portabledevicewiacompat PROPERTIES LINKER_LANGUAGE C)
set_module_type(portabledevicewiacompat win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(portabledevicewiacompat xdk)
add_cd_file(TARGET portabledevicewiacompat DESTINATION reactos/system32 FOR all)
