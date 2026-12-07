# One launcher per Win11 executable name that opens an mmc.exe module. The module lanes install
# each one under its Windows name (add_cd_file NAME_ON_CD) when they retire the old application.
# _level is the requestedExecutionLevel of the Windows 11 executable of that name.
function(add_mmc_launcher _name _module _level _description)
    set(_target mmc_launcher_${_name})
    configure_file(launcher.manifest.in ${CMAKE_CURRENT_BINARY_DIR}/${_name}.manifest @ONLY)
    configure_file(launcher.rc.in ${CMAKE_CURRENT_BINARY_DIR}/${_name}.rc @ONLY)
    add_executable(${_target} launcher.c ${CMAKE_CURRENT_BINARY_DIR}/${_name}.rc)
    target_compile_definitions(${_target} PRIVATE LAUNCHER_MODULE=L\"${_module}\")
    if(_level STREQUAL "asInvoker")
        # mmc.exe is highestAvailable: run it as the invoker, like the Windows executable of this name.
        target_compile_definitions(${_target} PRIVATE LAUNCHER_RUN_AS_INVOKER)
    endif()
    set_module_type(${_target} win32gui UNICODE)
    add_importlibs(${_target} user32 msvcrt kernel32)
    # Interim, so every image build compiles it; the module lane ships it under its Windows name.
    add_cd_file(TARGET ${_target} DESTINATION reactos/system32/orosi_platform FOR all)
endfunction()

add_mmc_launcher(eventvwr eventvwr highestAvailable "Orosi Event Viewer")
add_mmc_launcher(perfmon perfmon highestAvailable "Orosi Performance Monitor")
# Orosi has no other perfmon.exe to retire, so this one ships under its Windows name now.
add_cd_file(TARGET mmc_launcher_perfmon DESTINATION reactos/system32 NAME_ON_CD perfmon.exe FOR all)
add_mmc_launcher(msinfo32 msinfo32 asInvoker "Orosi System Information")
add_mmc_launcher(msconfig msconfig requireAdministrator "Orosi System Configuration")
