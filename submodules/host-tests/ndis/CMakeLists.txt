# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     NDIS WDI host regression tests
# COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif193@gmail.com>

add_executable(ndis_rnr t_rnr.c)
target_include_directories(ndis_rnr PRIVATE ${REACTOS_HOST_SOURCE_ROOT}/drivers/network/ndis/include)
target_compile_options(ndis_rnr PRIVATE -Wall -Wextra)
add_test(NAME ndis.rnr COMMAND ndis_rnr)

add_executable(ndis_poll t_poll.c)
target_include_directories(ndis_poll PRIVATE ${REACTOS_HOST_SOURCE_ROOT}/drivers/network/ndis/include)
target_compile_options(ndis_poll PRIVATE -Wall -Wextra)
add_test(NAME ndis.poll COMMAND ndis_poll)

add_executable(afd_sendwindow afd/sendwindow-test.c
    ${REACTOS_HOST_SOURCE_ROOT}/drivers/network/afd/afd/sendwindow.c)
target_include_directories(afd_sendwindow PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/afd)
target_compile_options(afd_sendwindow PRIVATE -Wall -Wextra -UNDEBUG)
add_test(NAME afd.send_window_lifetime COMMAND afd_sendwindow)

add_executable(tcpip_udpqueue t_udpqueue.c)
target_include_directories(tcpip_udpqueue PRIVATE ${REACTOS_HOST_SOURCE_ROOT}/drivers/network/tcpip/include)
add_test(NAME tcpip.udp_receive_queue COMMAND tcpip_udpqueue)

host_c_test(NAME ndis.registry_type.export_name SOURCE t_registry_type_export.c COMPONENT ndis)
host_c_test(NAME ndis.registry_type.add_device SOURCE t_registry_type_add.c COMPONENT ndis)
host_c_test(NAME ndis.adapter_name.lwm_path SOURCE t_adapter_name_lwm.c COMPONENT ndis)
host_c_test(NAME ndis.adapter_name.im_name SOURCE t_adapter_name_im.c COMPONENT ndis)
host_c_test(NAME ndis.event_log_entry SOURCE t_event_log_entry.c COMPONENT ndis)
host_c_test(NAME ndis.ndis6_shutdown SOURCE t_ndis6_shutdown.c COMPONENT ndis)
host_c_test(NAME ndis.ndis6_restart_in_place SOURCE t_ndis6_restart_in_place.c COMPONENT ndis)
host_c_test(NAME ndis.ndis6_queued_start SOURCE t_ndis6_queued_start.c COMPONENT ndis)
host_c_test(NAME ndis.wdi_connection_settings SOURCE t_wdi_connection_settings.c COMPONENT ndis)
host_c_test(NAME ndis.e1000_rx_return SOURCE t_e1000_rx_return.c COMPONENT e1000e)
host_extract(${CMAKE_CURRENT_BINARY_DIR}/ndis_miniport_validation_code.h SOURCE ${REACTOS_HOST_SOURCE_ROOT}/drivers/network/ndis/ndis/60driver.c
    FUNCTIONS Ndis6IsSupportedMinorVersion Ndis6ValidateMiniportDriverCharacteristics Ndis6ValidateMiniportDriverEntryPoints)
host_c_test(NAME ndis.iwl7000_bringup SOURCE t_iwl7000.c COMPONENT iwl7000 DEFINES "SOURCE_ROOT=\"${REACTOS_HOST_SOURCE_ROOT}\""
    SOURCES ${CMAKE_CURRENT_BINARY_DIR}/ndis_miniport_validation_code.h INCLUDES ${CMAKE_CURRENT_BINARY_DIR})
host_c_test(NAME ndis.iwlbe_bringup SOURCE t_iwlbe.c COMPONENT iwlbe DEFINES "SOURCE_ROOT=\"${REACTOS_HOST_SOURCE_ROOT}\"")

host_extract(${CMAKE_CURRENT_BINARY_DIR}/rsna_ap_frame.h SOURCE ${REACTOS_HOST_SOURCE_ROOT}/sdk/lib/drivers/rsna_supplicant/test_rsna.c
    FUNCTIONS ApBuildKeyFrame)
file(GLOB RSNA_SOURCES CONFIGURE_DEPENDS ${REACTOS_HOST_SOURCE_ROOT}/sdk/lib/drivers/rsna_supplicant/rsna_*.c)
host_c_test(NAME ndis.nwifi_group_key SOURCE t_nwifi_group_key.c COMPONENT nwifi INCLUDES ${CMAKE_CURRENT_BINARY_DIR}
    SOURCES ${RSNA_SOURCES} ${CMAKE_CURRENT_BINARY_DIR}/rsna_ap_frame.h)

enable_language(CXX)
host_c_test(NAME ndis.netcx_address_type SOURCE t_netcx_address_type.cpp COMPONENT netadaptercx DEFINES __nullptr=nullptr)
host_c_test(NAME ndis.wificx_task_completion SOURCE t_wificx_task_completion.cpp COMPONENT wificx DEFINES __nullptr=nullptr)

host_extract(${CMAKE_CURRENT_BINARY_DIR}/ndis_terminal_return_code.h SOURCE ${REACTOS_HOST_SOURCE_ROOT}/drivers/network/ndis/ndis/60thunk_rx.c
    FUNCTIONS Ndis6FilterTerminalReturn)
add_executable(ndis_terminal_return t_terminal_return.c ${CMAKE_CURRENT_BINARY_DIR}/ndis_terminal_return_code.h)
target_compile_options(ndis_terminal_return PRIVATE -std=gnu11 -g -Wall -Wno-unused-function)
target_include_directories(ndis_terminal_return PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME ndis.terminal_return_chain COMMAND ndis_terminal_return)
