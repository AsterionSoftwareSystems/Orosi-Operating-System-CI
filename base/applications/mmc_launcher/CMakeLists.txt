# One launcher per Win11 executable name that opens an mmc.exe module. The module lanes install
# each one under its Windows name (add_cd_file NAME_ON_CD) when they retire the old application.
function(add_mmc_launcher _name _module _description)
    set(_target mmc_launcher_${_name})
    configure_file(launcher.rc.in ${CMAKE_CURRENT_BINARY_DIR}/${_name}.rc @ONLY)
    add_executable(${_target} launcher.c ${CMAKE_CURRENT_BINARY_DIR}/${_name}.rc)
    target_compile_definitions(${_target} PRIVATE LAUNCHER_MODULE=L\"${_module}\")
    set_module_type(${_target} win32gui UNICODE)
    add_importlibs(${_target} msvcrt kernel32)
endfunction()

add_mmc_launcher(eventvwr eventvwr "Orosi Event Viewer")
add_mmc_launcher(perfmon perfmon "Orosi Performance Monitor")
add_mmc_launcher(msinfo32 msinfo32 "Orosi System Information")
add_mmc_launcher(msconfig msconfig "Orosi System Configuration")
