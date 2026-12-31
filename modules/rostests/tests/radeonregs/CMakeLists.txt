add_library(radeonregs MODULE radeonregs.c)
set_module_type(radeonregs kernelmodedriver)
add_importlibs(radeonregs ntoskrnl hal)
add_rostests_file(TARGET radeonregs)
