#
# PROJECT:     LiberNT Intel Wi-Fi 7 BE201 miniport
# LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
# PURPOSE:     Build rules
# COPYRIGHT:   Copyright 2026 LiberNT
#

add_definitions(
    -DNDIS620_MINIPORT
    -DNDIS_MINIPORT_DRIVER
    -DNDIS_LEGACY_DRIVER=1)

add_library(iwlbe MODULE
    iwlbe.c
    iwlbe_hw.c
    iwlbe_mld.c
    ../iwl7000/iwl7000_calib.c
    ../iwl7000/iwl7000_mlme.c
    ../iwl7000/iwl7000_oid.c
    ../iwl7000/iwl7000_scan.c
    iwlbe.rc)
set_module_type(iwlbe kernelmodedriver)
add_importlibs(iwlbe ndis ntoskrnl hal)
add_cd_file(TARGET iwlbe DESTINATION reactos/system32/drivers NO_CAB FOR all)
add_driver_inf(iwlbe netiwlbe.inf)

add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/fw/iwlwifi-bz-b0-fm-c0-c107.ucode DESTINATION reactos/system32/drivers/intel NO_CAB FOR all)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/fw/LICENCE.iwlwifi_firmware.txt DESTINATION reactos/3rdParty NO_CAB FOR all NAME_ON_CD LICENCE.iwlbe_firmware.txt)
add_cd_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/COPYING.iwlwifi DESTINATION reactos/3rdParty NO_CAB FOR all NAME_ON_CD COPYING.iwlbe)
