add_library(batmeter MODULE batmeter.rc)
set_module_type(batmeter win32dll ENTRYPOINT 0 UNICODE)
add_cd_file(TARGET batmeter DESTINATION reactos/system32 FOR all)
