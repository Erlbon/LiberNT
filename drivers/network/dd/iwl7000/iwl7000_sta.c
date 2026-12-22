/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Station table commands, ported from the Linux mvm/sta.c
 * COPYRIGHT:   Copyright 2026 Erlbon
 */

#include "iwl7000.h"

#define IWL_ADD_STA_CMD         0x18
#define IWL_ADD_STA_SUCCESS     0x1
#define IWL_ADD_STA_STATUS_MASK 0xFF
#define IWL_STA_AUX_ACTIVITY    4

/*
 * ADD_STA_CMD_API_S_VER_7 is 44 bytes; with API_STA_TYPE the firmware wants the 48-byte version 10,
 * which has the same layout up to tfd_queue_msk and puts station_type in the high byte of the
 * 16-bit sleep_state_flags of version 7.
 */
#define IWL_ADD_STA_CMD_V7_SIZE 44
#define IWL_ADD_STA_CMD_SIZE    48
#define IWL_ADD_STA_TID_DISABLE 2
#define IWL_ADD_STA_STA_ID      16
#define IWL_ADD_STA_STATION_TYPE 35
#define IWL_ADD_STA_TFD_MSK     40

/*
 * iwl_mvm_add_aux_sta: the station the scan and remain-on-channel frames belong to. Its queue is
 * mapped to its FIFO before the station is added.
 */
NDIS_STATUS
IwlAddAuxSta(IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw)
{
    UCHAR Cmd[IWL_ADD_STA_CMD_SIZE] = {0};
    ULONG Status = 0;
    ULONG StatusLength = 0;
    BOOLEAN HasStaType = IWL_FW_HAS_BIT(Fw->Api, IWL_UCODE_TLV_API_STA_TYPE);
    ULONG Size = HasStaType ? IWL_ADD_STA_CMD_SIZE : IWL_ADD_STA_CMD_V7_SIZE;
    ULONG QueueMask = 1 << IWL_AUX_QUEUE;
    ULONG TidDisable = 0xFFFF;
    NDIS_STATUS NdisStatus;

    NdisStatus = IwlTxEnableQueue(Dev, IWL_AUX_QUEUE, IWL_AUX_FIFO, IWL_AUX_STA_ID, IWL_MAX_TID_COUNT);
    if (NdisStatus != NDIS_STATUS_SUCCESS)
        return NdisStatus;

    Cmd[IWL_ADD_STA_STA_ID] = IWL_AUX_STA_ID;
    Cmd[IWL_ADD_STA_TID_DISABLE] = (UCHAR)TidDisable;
    Cmd[IWL_ADD_STA_TID_DISABLE + 1] = (UCHAR)(TidDisable >> 8);
    Cmd[IWL_ADD_STA_TFD_MSK] = (UCHAR)QueueMask;
    Cmd[IWL_ADD_STA_TFD_MSK + 1] = (UCHAR)(QueueMask >> 8);
    Cmd[IWL_ADD_STA_TFD_MSK + 2] = (UCHAR)(QueueMask >> 16);
    Cmd[IWL_ADD_STA_TFD_MSK + 3] = (UCHAR)(QueueMask >> 24);
    if (HasStaType)
        Cmd[IWL_ADD_STA_STATION_TYPE] = IWL_STA_AUX_ACTIVITY;

    NdisStatus = IwlSendCommand(Dev, IWL_ADD_STA_CMD, Cmd, Size, NULL, 0, &Status, sizeof(Status), &StatusLength);
    if (NdisStatus != NDIS_STATUS_SUCCESS)
        return NdisStatus;

    if (StatusLength < sizeof(Status) || (Status & IWL_ADD_STA_STATUS_MASK) != IWL_ADD_STA_SUCCESS)
    {
        DPRINT1("IWL7000: ADD_STA for the aux station failed, status 0x%08lx\n", Status);
        return NDIS_STATUS_FAILURE;
    }
    return NDIS_STATUS_SUCCESS;
}

#define IWL_MAC_CONTEXT_CMD         0x28
#define IWL_MAC_CMD_SIZE            148
#define IWL_MAC_ACTION_ADD          1
#define IWL_MAC_TYPE_BSS_STA        5
#define IWL_MAC_CCK_RATES           0x0F
#define IWL_MAC_OFDM_RATES          0x15
#define IWL_MAC_FILTER_ACCEPT_GRP   (1 << 2)
#define IWL_MAC_FILTER_IN_BEACON    (1 << 6)

/*
 * iwl_mvm_mac_ctxt_add for an unassociated station: MAC id 0, color 0, TSF A, broadcast BSSID.
 * Linux does this in add_interface before any scan. The ACK rate masks are what
 * iwl_mvm_ack_rates gives when no basic rate is set (1/2/5.5/11 and 6/12/24 Mbps); the QoS block
 * stays zero as it is before mac80211 sets the queue parameters.
 */
NDIS_STATUS
IwlAddMacContext(IWL_DEVICE *Dev)
{
    UCHAR Cmd[IWL_MAC_CMD_SIZE] = {0};

    IwlPut32(Cmd + 4, IWL_MAC_ACTION_ADD);
    IwlPut32(Cmd + 8, IWL_MAC_TYPE_BSS_STA);
    RtlCopyMemory(Cmd + 16, Dev->MacAddress, 6);
    RtlFillMemory(Cmd + 24, 6, 0xFF);
    IwlPut32(Cmd + 32, IWL_MAC_CCK_RATES);
    IwlPut32(Cmd + 36, IWL_MAC_OFDM_RATES);
    IwlPut32(Cmd + 52, IWL_MAC_FILTER_ACCEPT_GRP | IWL_MAC_FILTER_IN_BEACON);

    return IwlSendCommand(Dev, IWL_MAC_CONTEXT_CMD, Cmd, sizeof(Cmd), NULL, 0, NULL, 0, NULL);
}

#define IWL_MAC_PM_POWER_TABLE      0xA9
#define IWL_MAC_PM_CMD_SIZE         40
#define IWL_MAC_PM_FLAGS            4
#define IWL_MAC_PM_KEEP_ALIVE       6
#define IWL_MAC_PM_SAVE_ENA         0x0001
#define IWL_MAC_PM_KEEP_ALIVE_SEC   25
#define IWL_REPLY_BEACON_FILTERING  0xD2
#define IWL_BEACON_FILTER_CMD_SIZE      60
#define IWL_BEACON_FILTER_CMD_SIZE_V3   44      /* up to bf_threshold_absolute_low: what a firmware without API_BEACON_FILTER_V4 takes */

/*
 * iwl_mvm_power_update_mac for an unassociated station (struct iwl_mac_power_cmd_v2): power save
 * is allowed, power management stays off until association, and the keep-alive is the 25 s
 * minimum because no DTIM period or beacon interval is known yet.
 */
NDIS_STATUS
IwlSendMacPower(IWL_DEVICE *Dev)
{
    UCHAR Cmd[IWL_MAC_PM_CMD_SIZE] = {0};

    Cmd[IWL_MAC_PM_FLAGS] = IWL_MAC_PM_SAVE_ENA;
    Cmd[IWL_MAC_PM_KEEP_ALIVE] = IWL_MAC_PM_KEEP_ALIVE_SEC;

    return IwlSendCommand(Dev, IWL_MAC_PM_POWER_TABLE, Cmd, sizeof(Cmd), NULL, 0, NULL, 0, NULL);
}

/* iwl_mvm_disable_beacon_filter: an all-zero struct iwl_beacon_filter_cmd, cut as iwl_mvm_beacon_filter_send_cmd cuts it */
NDIS_STATUS
IwlDisableBeaconFilter(IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw)
{
    UCHAR Cmd[IWL_BEACON_FILTER_CMD_SIZE] = {0};
    ULONG Size = IWL_FW_HAS_BIT(Fw->Api, IWL_UCODE_TLV_API_BEACON_FILTER_V4) ?
                 IWL_BEACON_FILTER_CMD_SIZE : IWL_BEACON_FILTER_CMD_SIZE_V3;

    return IwlSendCommand(Dev, IWL_REPLY_BEACON_FILTERING, Cmd, Size, NULL, 0, NULL, 0, NULL);
}
