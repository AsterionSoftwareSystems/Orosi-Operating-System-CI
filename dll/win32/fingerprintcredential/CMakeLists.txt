# PROJECT:     LiberNT fingerprintcredential.dll resources
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for fingerprintcredential.dll

add_library(fingerprintcredential MODULE
    fingerprintcredential.rc)

set_target_properties(fingerprintcredential PROPERTIES LINKER_LANGUAGE C)
set_module_type(fingerprintcredential win32dll ENTRYPOINT 0 UNICODE)
add_dependencies(fingerprintcredential xdk)
add_cd_file(TARGET fingerprintcredential DESTINATION reactos/system32 FOR all)
