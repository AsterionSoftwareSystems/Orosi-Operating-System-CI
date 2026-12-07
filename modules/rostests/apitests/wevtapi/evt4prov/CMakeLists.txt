add_library(wevtapi_evt4prov MODULE evt4prov.rc)
set_module_type(wevtapi_evt4prov module UNICODE ENTRYPOINT 0)
add_rostests_file(TARGET wevtapi_evt4prov)
