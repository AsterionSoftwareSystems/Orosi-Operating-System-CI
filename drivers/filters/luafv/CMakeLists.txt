
add_library(luafv MODULE luafv.c luafv.rc)
set_module_type(luafv kernelmodedriver)
add_importlibs(luafv fltmgr ntoskrnl hal)
add_cd_file(TARGET luafv DESTINATION reactos/system32/drivers NO_CAB FOR all)
