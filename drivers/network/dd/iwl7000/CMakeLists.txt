#
# PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Intel 7265/3168 PCIe Native Wi-Fi miniport build rules
# COPYRIGHT:   Copyright 2026 Erlbon
#

add_definitions(
    -DNDIS620_MINIPORT
    -DNDIS_MINIPORT_DRIVER
    -DNDIS_LEGACY_DRIVER=1)

add_library(iwl7000 MODULE iwl7000.c iwl7000_fw.c iwl7000_hw.c iwl7000_rx.c iwl7000_tx.c iwl7000_nvm.c iwl7000_calib.c iwl7000_sta.c iwl7000_lar.c iwl7000_scan.c iwl7000_mlme.c iwl7000_oid.c iwl7000_load.c iwl7000.rc)
set_module_type(iwl7000 kernelmodedriver)
add_importlibs(iwl7000 ndis ntoskrnl hal)
add_cd_file(TARGET iwl7000 DESTINATION reactos/system32/drivers NO_CAB FOR all)
add_driver_inf(iwl7000 netiwl7000.inf)

add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/fw/iwlwifi-7265D-29.ucode DESTINATION reactos/system32/drivers/intel NO_CAB FOR all)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/fw/iwlwifi-9260-th-b0-jf-b0-46.ucode DESTINATION reactos/system32/drivers/intel NO_CAB FOR all)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/fw/LICENCE.iwlwifi_firmware.txt DESTINATION reactos/3rdParty NO_CAB FOR all)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/COPYING.iwlwifi DESTINATION reactos/3rdParty NO_CAB FOR all)
