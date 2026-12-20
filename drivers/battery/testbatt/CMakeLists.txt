
# A battery that does not exist: a battery class device on a root-enumerated node, for VMs with no battery hardware.
# Built for the lab; not installed into images (copy testbatt.sys to system32\drivers and `sc create testbatt type= kernel`).
add_library(testbatt MODULE testbatt.c testbatt.rc)
set_module_type(testbatt kernelmodedriver)
add_importlibs(testbatt battc ntoskrnl hal)
