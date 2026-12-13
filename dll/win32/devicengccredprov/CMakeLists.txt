# PROJECT:     Orosi devicengccredprov.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for devicengccredprov.dll

add_rc_deps(devicengccredprov.rc
    ${CMAKE_CURRENT_SOURCE_DIR}/res/100.png
    ${CMAKE_CURRENT_SOURCE_DIR}/res/101.png)

add_library(devicengccredprov MODULE
    devicengccredprov.rc)

set_target_properties(devicengccredprov PROPERTIES LINKER_LANGUAGE C)
set_module_type(devicengccredprov win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(devicengccredprov xdk)
add_cd_file(TARGET devicengccredprov DESTINATION reactos/system32 FOR all)
