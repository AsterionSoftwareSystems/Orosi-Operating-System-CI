# orosi-update.exe: command line of the Orosi Update stage 1 core.
# Keep the existing Orosi target while providing the LiberNT-named service client.

add_executable(orosi-update main.c service_client.c)
set_module_type(orosi-update win32cui UNICODE)
target_link_libraries(orosi-update libservicing)
add_importlibs(orosi-update wintrust crypt32 advapi32 ws2_32 msvcrt kernel32)

# libernt-update.exe: command line of the LiberNT Update stage 1 core.
# The setup bootstrap still decides when the staged binary is installed.

add_executable(libernt-update main.c service_client.c)
set_module_type(libernt-update win32cui UNICODE)
target_link_libraries(libernt-update libservicing)
add_importlibs(libernt-update wintrust crypt32 advapi32 ws2_32 msvcrt kernel32)
# no add_cd_file(): the stage 1 core is not installed by the ISO
