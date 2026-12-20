# PROJECT:     Orosi msvidctl.dll
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Orosi Forma resources for msvidctl.dll (resource receiver, first stage)
#
# The ActiveX sources in this folder (tuning spaces, class factory) stay out of the
# build, as in trunk: they need the BDA stack that is not built either. Until then
# msvidctl.dll carries its Orosi Forma resources only. When the control is enabled,
# its sources and .spec go into this same module and msvidctl.rc stays.

add_rc_deps(msvidctl.rc ${CMAKE_CURRENT_SOURCE_DIR}/res/101.bmp)

add_library(msvidctl MODULE
    msvidctl.rc)

set_target_properties(msvidctl PROPERTIES LINKER_LANGUAGE C)
set_module_type(msvidctl win32dll ENTRYPOINT 0 UNICODE)
add_cd_file(TARGET msvidctl DESTINATION reactos/system32 FOR all)
