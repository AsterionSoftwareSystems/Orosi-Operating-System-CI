add_library(wevtapi_evt4prov MODULE evt4prov.rc)
set_module_type(wevtapi_evt4prov module UNICODE ENTRYPOINT 0)
add_rostests_file(TARGET wevtapi_evt4prov)

foreach(n 1 2)
    add_library(wevtapi_evt4bad${n} MODULE evt4bad${n}.rc)
    set_module_type(wevtapi_evt4bad${n} module UNICODE ENTRYPOINT 0)
    add_rostests_file(TARGET wevtapi_evt4bad${n})
endforeach()
