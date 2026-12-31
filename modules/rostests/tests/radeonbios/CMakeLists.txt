add_executable(radeonbios radeonbios.c)
set_module_type(radeonbios win32cui)
add_importlibs(radeonbios msvcrt kernel32)
add_rostests_file(TARGET radeonbios)
