# mstscax.dll: resource-only module (Orosi Forma). No exports and no entry point.
add_library(mstscax MODULE mstscax.rc)
set_module_type(mstscax win32dll ENTRYPOINT 0 UNICODE)
add_cd_file(TARGET mstscax DESTINATION reactos/system32 FOR all)
