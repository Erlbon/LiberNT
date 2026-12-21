#
# PROJECT:     LiberNT Realtek PCIe Ethernet driver
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     if_re build rules; the sources are third-party, see media/doc/3rd Party Files.txt
# COPYRIGHT:   Copyright 2026 LiberNT
#

add_library(if_re MODULE
    adapter.cpp
    configuration.cpp
    device.cpp
    driver.cpp
    interrupt.cpp
    link.cpp
    mcast.cpp
    pciconfig.cpp
    power.cpp
    rxqueue.cpp
    txqueue.cpp
    if_re.c
    if_re.rc)
set_module_type(if_re kmdfdriver KMDF_VERSION 1.33)
set_target_properties(if_re PROPERTIES CXX_STANDARD 20 CXX_EXTENSIONS ON)
target_include_directories(if_re PRIVATE
    ${REACTOS_SOURCE_DIR}/sdk/include/ddk/netcx/kmdf/adapter/2.3
    ${REACTOS_SOURCE_DIR}/sdk/include/psdk/netcx/shared/1.0)
target_compile_definitions(if_re PRIVATE NET_VERSION_MAJOR=2 NET_VERSION_MINOR=3)
target_compile_options(if_re PRIVATE -Wno-error)
target_link_libraries(if_re netadaptercxstub_2_3 libcntpr ${PSEH_LIB})
add_importlibs(if_re ntoskrnl hal cng)
add_cd_file(TARGET if_re DESTINATION reactos/system32/drivers NO_CAB FOR all)
add_driver_inf(if_re if_re.inf)
