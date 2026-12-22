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

#define IWL_MAC_ACTION_MODIFY       2
#define IWL_MAC_DATA_STA            100     /* struct iwl_mac_data_sta follows the QoS block */

/*
 * iwl_mvm_mac_ctxt_cmd_sta: MAC id 0, color 0, TSF A. Bssid NULL is the broadcast BSSID of an
 * unattached station (Linux's add_interface, before any scan); Assoc NULL is "not associated",
 * which lets foreign beacons through to the host. The ACK rate masks are what iwl_mvm_ack_rates
 * gives when no basic rate is set (1/2/5.5/11 and 6/12/24 Mbps); the QoS block, protection and
 * preamble flags stay zero, as they are before mac80211 sets them.
 */
VOID
IwlBuildMacContextCmd(PUCHAR Cmd, const IWL_DEVICE *Dev, ULONG Action, const UCHAR *Bssid, const IWL_MAC_ASSOC *Assoc)
{
    ULONG Filter = IWL_MAC_FILTER_ACCEPT_GRP;

    RtlZeroMemory(Cmd, IWL_MAC_CMD_SIZE);
    IwlPut32(Cmd + 4, Action);
    IwlPut32(Cmd + 8, IWL_MAC_TYPE_BSS_STA);
    RtlCopyMemory(Cmd + 16, Dev->MacAddress, 6);
    if (Bssid)
        RtlCopyMemory(Cmd + 24, Bssid, 6);
    else
        RtlFillMemory(Cmd + 24, 6, 0xFF);
    IwlPut32(Cmd + 32, IWL_MAC_CCK_RATES);
    IwlPut32(Cmd + 36, IWL_MAC_OFDM_RATES);

    if (Assoc)
    {
        IwlPut32(Cmd + IWL_MAC_DATA_STA, 1);
        IwlPut32(Cmd + IWL_MAC_DATA_STA + 4, Assoc->DtimTime);
        IwlPut32(Cmd + IWL_MAC_DATA_STA + 8, (ULONG)Assoc->DtimTsf);
        IwlPut32(Cmd + IWL_MAC_DATA_STA + 12, (ULONG)(Assoc->DtimTsf >> 32));
        IwlPut32(Cmd + IWL_MAC_DATA_STA + 16, Assoc->BeaconInterval);
        IwlPut32(Cmd + IWL_MAC_DATA_STA + 24, Assoc->BeaconInterval * Assoc->DtimPeriod);
        IwlPut32(Cmd + IWL_MAC_DATA_STA + 32, Assoc->ListenInterval);
        IwlPut32(Cmd + IWL_MAC_DATA_STA + 36, Assoc->Aid);
        IwlPut32(Cmd + IWL_MAC_DATA_STA + 40, Assoc->BeaconArriveTime);
    }
    else
        Filter |= IWL_MAC_FILTER_IN_BEACON;
    IwlPut32(Cmd + 52, Filter);
}

NDIS_STATUS
IwlAddMacContext(IWL_DEVICE *Dev)
{
    UCHAR Cmd[IWL_MAC_CMD_SIZE];

    IwlBuildMacContextCmd(Cmd, Dev, IWL_MAC_ACTION_ADD, NULL, NULL);
    return IwlSendCommand(Dev, IWL_MAC_CONTEXT_CMD, Cmd, sizeof(Cmd), NULL, 0, NULL, 0, NULL);
}

/*
 * iwl_mvm_mac_ctxt_changed for a BSSID change (Assoc NULL, at authentication) or for the
 * association (Assoc filled in from the AP's beacon, so the firmware knows the DTIM timing).
 * Needs the binding.
 */
NDIS_STATUS
IwlSetMacContext(IWL_DEVICE *Dev, const UCHAR *Bssid, const IWL_MAC_ASSOC *Assoc)
{
    UCHAR Cmd[IWL_MAC_CMD_SIZE];

    if (!Dev->BindingAdded)
        return NDIS_STATUS_NOT_SUPPORTED;
    IwlBuildMacContextCmd(Cmd, Dev, IWL_MAC_ACTION_MODIFY, Bssid, Assoc);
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

#define IWL_PHY_CONTEXT_CMD         0x08
#define IWL_BINDING_CONTEXT_CMD     0x2B
#define IWL_PHY_CMD_SIZE            36      /* struct iwl_phy_context_cmd_v1 with the 4-byte channel info */
#define IWL_BINDING_CMD_SIZE        24      /* struct iwl_binding_cmd_v1 */
#define IWL_CTXT_ACTION_ADD         1
#define IWL_CTXT_ACTION_MODIFY      2
#define IWL_CTXT_INVALID            0xFFFFFFFF
#define IWL_PHY_BAND_5              0
#define IWL_PHY_BAND_24             1
#define IWL_UCODE_TLV_CAPA_BINDING_CDB_SUPPORT  39
#define IWL_UCODE_TLV_CAPA_ULTRA_HB_CHANNELS    48

/*
 * iwl_mvm_phy_ctxt_cmd_hdr and iwl_mvm_phy_ctxt_cmd_data_v1 for PHY context 0, 20 MHz, one
 * receive chain counted as mac80211's chanctx gives a station on a non-HT network (static and
 * dynamic chains 1; antenna diversity is off under the default power scheme). Returns the size.
 */
ULONG
IwlBuildPhyContextCmd(PUCHAR Cmd, const IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw, ULONG Channel, ULONG Action)
{
    ULONG RxAnt = IwlValidChains((Fw->PhyConfig >> IWL_FW_PHY_CFG_RX_CHAIN_POS) & 0xF, Dev->NvmValidRxAnt);
    ULONG TxAnt = IwlValidChains((Fw->PhyConfig >> IWL_FW_PHY_CFG_TX_CHAIN_POS) & 0xF, Dev->NvmValidTxAnt);

    RtlZeroMemory(Cmd, IWL_PHY_CMD_SIZE);
    IwlPut32(Cmd + 4, Action);
    Cmd[16] = Channel <= 14 ? IWL_PHY_BAND_24 : IWL_PHY_BAND_5;
    Cmd[17] = (UCHAR)Channel;
    IwlPut32(Cmd + 20, TxAnt);
    IwlPut32(Cmd + 24, (RxAnt << PHY_RX_CHAIN_VALID_POS) | (1 << PHY_RX_CHAIN_CNT_POS) | (1 << PHY_RX_CHAIN_MIMO_CNT_POS));
    return IWL_PHY_CMD_SIZE;
}

/*
 * iwl_mvm_phy_ctxt_add and iwl_mvm_phy_ctxt_changed: the first call adds PHY context 0 on the
 * channel, later calls move it. The firmware here has neither the ultra high band nor the binding
 * CDB capability (TLV 30, bits 48 and 39), so the short forms of the channel info and the binding
 * command are the ones to send; a firmware with either is refused instead of sent a wrong size.
 */
NDIS_STATUS
IwlSetPhyContext(IWL_DEVICE *Dev, ULONG Channel)
{
    UCHAR Cmd[IWL_PHY_CMD_SIZE];
    NDIS_STATUS Status;

    if (IWL_FW_HAS_BIT(Dev->Fw->Capa, IWL_UCODE_TLV_CAPA_ULTRA_HB_CHANNELS))
        return NDIS_STATUS_NOT_SUPPORTED;

    IwlBuildPhyContextCmd(Cmd, Dev, Dev->Fw, Channel,
                          Dev->PhyContextAdded ? IWL_CTXT_ACTION_MODIFY : IWL_CTXT_ACTION_ADD);
    Status = IwlSendCommand(Dev, IWL_PHY_CONTEXT_CMD, Cmd, sizeof(Cmd), NULL, 0, NULL, 0, NULL);
    if (Status == NDIS_STATUS_SUCCESS)
        Dev->PhyContextAdded = TRUE;
    return Status;
}

/* iwl_mvm_binding_cmd: binding 0 holds MAC context 0 and PHY context 0; the other two MAC slots are unused */
VOID
IwlBuildBindingCmd(PUCHAR Cmd)
{
    RtlZeroMemory(Cmd, IWL_BINDING_CMD_SIZE);
    IwlPut32(Cmd + 4, IWL_CTXT_ACTION_ADD);
    IwlPut32(Cmd + 12, IWL_CTXT_INVALID);
    IwlPut32(Cmd + 16, IWL_CTXT_INVALID);
}

/* iwl_mvm_binding_add_vif for the first interface: needs the PHY context. The response is a status word, 0 on success. */
NDIS_STATUS
IwlAddBinding(IWL_DEVICE *Dev)
{
    UCHAR Cmd[IWL_BINDING_CMD_SIZE];
    ULONG Status = 0;
    ULONG StatusLength = 0;
    NDIS_STATUS NdisStatus;

    if (Dev->BindingAdded)
        return NDIS_STATUS_SUCCESS;
    if (!Dev->PhyContextAdded || IWL_FW_HAS_BIT(Dev->Fw->Capa, IWL_UCODE_TLV_CAPA_BINDING_CDB_SUPPORT))
        return NDIS_STATUS_NOT_SUPPORTED;

    IwlBuildBindingCmd(Cmd);
    NdisStatus = IwlSendCommand(Dev, IWL_BINDING_CONTEXT_CMD, Cmd, sizeof(Cmd), NULL, 0, &Status, sizeof(Status), &StatusLength);
    if (NdisStatus != NDIS_STATUS_SUCCESS)
        return NdisStatus;
    if (StatusLength < sizeof(Status) || Status != 0)
    {
        DPRINT1("IWL7000: binding command failed, status 0x%08lx\n", Status);
        return NDIS_STATUS_FAILURE;
    }
    Dev->BindingAdded = TRUE;
    return NDIS_STATUS_SUCCESS;
}

#define IWL_STA_FLG_RTS_MIMO_PROT   (1 << 17)
#define IWL_STA_FLG_FAT_EN_MSK      (3 << 26)
#define IWL_STA_FLG_MIMO_EN_MSK     (3 << 28)
#define IWL_ADD_STA_ADDR            8
#define IWL_ADD_STA_FLAGS_MSK       24
#define IWL_ADD_STA_ASSOC_ID        36

/*
 * iwl_mvm_sta_send_to_fw for the AP, a station without HT: MAC id 0 color 0 (so mac_id_n_color is
 * 0), one spatial stream (MIMO_EN_SISO is 0), 20 MHz without FAT; of Linux's flags only the three
 * fields it always masks are given, so the aggregation size and density stay untouched. Aid is 0
 * until the station is associated. Returns the command size.
 */
ULONG
IwlBuildApStaCmd(PUCHAR Cmd, const IWL_FIRMWARE *Fw, const UCHAR *Bssid, ULONG Aid, BOOLEAN Update)
{
    ULONG Size = IWL_FW_HAS_BIT(Fw->Api, IWL_UCODE_TLV_API_STA_TYPE) ? IWL_ADD_STA_CMD_SIZE : IWL_ADD_STA_CMD_V7_SIZE;
    ULONG QueueMask = 1 << IWL_BSS_QUEUE;

    RtlZeroMemory(Cmd, IWL_ADD_STA_CMD_SIZE);
    Cmd[0] = Update ? 1 : 0;
    RtlCopyMemory(Cmd + IWL_ADD_STA_ADDR, Bssid, 6);
    Cmd[IWL_ADD_STA_STA_ID] = IWL_AP_STA_ID;
    IwlPut32(Cmd + IWL_ADD_STA_FLAGS_MSK, IWL_STA_FLG_FAT_EN_MSK | IWL_STA_FLG_MIMO_EN_MSK | IWL_STA_FLG_RTS_MIMO_PROT);
    IwlPut16(Cmd + IWL_ADD_STA_ASSOC_ID, (USHORT)Aid);
    IwlPut32(Cmd + IWL_ADD_STA_TFD_MSK, QueueMask);
    return Size;
}

/*
 * iwl_mvm_add_sta then the DQA enable of the client queue: at authentication Aid is 0 and the
 * station is added (Update FALSE) and queue 4 is enabled for it; at association the same command
 * goes again as a modify with the association id.
 */
NDIS_STATUS
IwlSetApSta(IWL_DEVICE *Dev, const UCHAR *Bssid, ULONG Aid, BOOLEAN Update)
{
    UCHAR Cmd[IWL_ADD_STA_CMD_SIZE];
    ULONG Status = 0;
    ULONG StatusLength = 0;
    ULONG Size = IwlBuildApStaCmd(Cmd, Dev->Fw, Bssid, Aid, Update);
    NDIS_STATUS NdisStatus;

    NdisStatus = IwlSendCommand(Dev, IWL_ADD_STA_CMD, Cmd, Size, NULL, 0, &Status, sizeof(Status), &StatusLength);
    if (NdisStatus != NDIS_STATUS_SUCCESS)
        return NdisStatus;
    if (StatusLength < sizeof(Status) || (Status & IWL_ADD_STA_STATUS_MASK) != IWL_ADD_STA_SUCCESS)
    {
        DPRINT1("IWL7000: ADD_STA for the AP failed, status 0x%08lx\n", Status);
        return NDIS_STATUS_FAILURE;
    }
    if (Update)
        return NDIS_STATUS_SUCCESS;
    return IwlTxEnableQueue(Dev, IWL_BSS_QUEUE, IWL_BSS_FIFO, IWL_AP_STA_ID, IWL_MAX_TID_COUNT);
}

#define IWL_REMOVE_STA_CMD  0x19

/* iwl_mvm_rm_sta without the queue flush and the DQA queue disable: REMOVE_STA (struct iwl_mvm_rm_sta_cmd, sta_id then 3 reserved bytes) */
NDIS_STATUS
IwlRemoveApSta(IWL_DEVICE *Dev)
{
    UCHAR Cmd[4] = {IWL_AP_STA_ID, 0, 0, 0};

    return IwlSendCommand(Dev, IWL_REMOVE_STA_CMD, Cmd, sizeof(Cmd), NULL, 0, NULL, 0, NULL);
}

#define IWL_ADD_STA_KEY_CMD         0x17
#define IWL_STA_KEY_FLG_CCM         2
#define IWL_STA_KEY_FLG_WEP_KEY_MAP (1 << 3)
#define IWL_STA_KEY_FLG_KEYID_POS   8
#define IWL_STA_KEY_MULTICAST       (1 << 14)
#define IWL_STA_KEY_CMD_V1_SIZE     64
#define IWL_PTK_KEY_OFFSET          0
#define IWL_GTK_KEY_OFFSET          1           /* plus the key id: 1 to 4 */

/*
 * iwl_mvm_send_sta_key for a CCMP key of the AP station, as the ucode without API TKIP_MIC_KEYS and
 * without a command version for it takes it (struct iwl_mvm_add_sta_key_cmd_v1; the approved
 * 7265D-29 has neither): sta id, key offset, flags, the 16 key bytes and a zero receive counter. The
 * pairwise key sits at offset 0 and a group key at 1 plus its id, so a new key replaces the old one
 * in the same slot. Returns the command size.
 */
ULONG
IwlBuildStaKeyCmd(PUCHAR Cmd, const IWL_KEY_REQUEST *Key)
{
    USHORT Flags = IWL_STA_KEY_FLG_WEP_KEY_MAP | IWL_STA_KEY_FLG_CCM | (USHORT)((Key->KeyId & 3) << IWL_STA_KEY_FLG_KEYID_POS);

    if (Key->Group)
        Flags |= IWL_STA_KEY_MULTICAST;
    RtlZeroMemory(Cmd, IWL_STA_KEY_CMD_V1_SIZE);
    Cmd[0] = IWL_AP_STA_ID;
    Cmd[1] = Key->Group ? (UCHAR)(IWL_GTK_KEY_OFFSET + (Key->KeyId & 3)) : IWL_PTK_KEY_OFFSET;
    IwlPut16(Cmd + 2, Flags);
    RtlCopyMemory(Cmd + 4, Key->Key, sizeof(Key->Key));
    return IWL_STA_KEY_CMD_V1_SIZE;
}

/* Called on the scan thread */
NDIS_STATUS
IwlSetStaKey(IWL_DEVICE *Dev, const IWL_KEY_REQUEST *Key)
{
    UCHAR Cmd[IWL_STA_KEY_CMD_V1_SIZE];
    ULONG Status = 0;
    ULONG StatusLength = 0;
    ULONG Size = IwlBuildStaKeyCmd(Cmd, Key);
    NDIS_STATUS NdisStatus = IwlSendCommand(Dev, IWL_ADD_STA_KEY_CMD, Cmd, Size, NULL, 0, &Status, sizeof(Status), &StatusLength);

    RtlSecureZeroMemory(Cmd, sizeof(Cmd));
    if (NdisStatus != NDIS_STATUS_SUCCESS)
        return NdisStatus;
    if (StatusLength < sizeof(Status) || (Status & IWL_ADD_STA_STATUS_MASK) != IWL_ADD_STA_SUCCESS)
    {
        DPRINT1("IWL7000: ADD_STA_KEY failed, status 0x%08lx\n", Status);
        return NDIS_STATUS_FAILURE;
    }
    return NDIS_STATUS_SUCCESS;
}

#define IWL_LQ_MAX_RETRY            16
#define IWL_LQ_FLAG_COLOR_POS       1
#define IWL_LQ_AGG_TIME_LIMIT       4000    /* IWL_MVM_RS_AGG_TIME_LIMIT */
#define IWL_LQ_AGG_DISABLE_START    3       /* IWL_MVM_RS_AGG_DISABLE_START */
#define IWL_LQ_AGG_FRAME_LIMIT      63      /* LINK_QUAL_AGG_FRAME_LIMIT_DEF */
#define IWL_LQ_INITIAL_RATES        2       /* IWL_MVM_RS_INITIAL_LEGACY_NUM_RATES, each tried twice */
#define IWL_LQ_INITIAL_RETRIES      2       /* IWL_MVM_RS_INITIAL_LEGACY_RETRIES */
#define IWL_LEGACY_RATES            12
#define IWL_LEGACY_CCK_RATES        4       /* indexes 0 to 3 are 1, 2, 5.5 and 11 Mbps; 4 to 11 are OFDM 6 to 54 */
#define IWL_ANT_AB                  3

static const UCHAR IwlLegacyPlcp[IWL_LEGACY_RATES] = {10, 20, 55, 110, 13, 15, 5, 7, 9, 11, 1, 3};
static const UCHAR IwlLegacyUnits[IWL_LEGACY_RATES] = {2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96, 108};  /* units of 500 kbit/s */

/* rs_optimal_rates_24ghz_legacy and _5ghz_legacy: the best rate index from the signal strength, best first */
typedef struct _IWL_INITIAL_RATE
{
    LONG Rssi;
    UCHAR Index;
} IWL_INITIAL_RATE;

static const IWL_INITIAL_RATE IwlInitialRates24[] = {
    {-60, 11}, {-64, 10}, {-68, 9}, {-80, 8}, {-84, 7}, {-85, 6}, {-86, 3}, {-88, 2}, {-90, 1}, {-1000, 0}
};
static const IWL_INITIAL_RATE IwlInitialRates5[] = {
    {-60, 11}, {-64, 10}, {-72, 9}, {-80, 8}, {-84, 7}, {-85, 6}, {-87, 5}, {-1000, 4}
};

/* The legacy rates an AP lists in its supported-rates and extended-rates elements, as a bit mask over the rate indexes (5 GHz has no CCK) */
ULONG
IwlLegacyRateMask(const UCHAR *Ies, ULONG Length, BOOLEAN Is5Ghz)
{
    ULONG Mask = 0, Position, i, r;

    for (Position = 0; Position + 2 <= Length && Position + 2 + Ies[Position + 1] <= Length; Position += 2 + Ies[Position + 1])
    {
        if (Ies[Position] != 1 && Ies[Position] != 50)
            continue;
        for (i = 0; i < Ies[Position + 1]; i++)
            for (r = Is5Ghz ? IWL_LEGACY_CCK_RATES : 0; r < IWL_LEGACY_RATES; r++)
                if ((Ies[Position + 2 + i] & 0x7F) == IwlLegacyUnits[r])
                    Mask |= 1 << r;
    }
    return Mask;
}

/* The highest active rate index below Rate, or Rate itself at the bottom */
static
ULONG
IwlLowerRate(ULONG Mask, ULONG Rate)
{
    LONG r;

    for (r = (LONG)Rate - 1; r >= 0; r--)
        if (Mask & (1 << r))
            return r;
    return Rate;
}

/*
 * The link quality command of rs_initialize_lq for a legacy-only station, as the firmware's retry
 * table: the start rate (rs_get_initial_rate's signal table) twice, the next lower rate twice, then
 * every lower rate once down to the lowest, which repeats; the antenna alternates per entry as
 * rs_fill_rates_for_column does for legacy rates. There is no host rate scaling: the firmware falls
 * down this table for each frame. Returns the size, or 0 when the AP lists no legacy rate we know.
 * Mask is IwlLegacyRateMask, ValidAnt the valid Tx antennas (1 = A, 2 = B).
 */
ULONG
IwlBuildLqCmd(PUCHAR Cmd, UCHAR StaId, ULONG Mask, BOOLEAN Is5Ghz, LONG Rssi, ULONG ValidAnt)
{
    const IWL_INITIAL_RATE *Table = Is5Ghz ? IwlInitialRates5 : IwlInitialRates24;
    ULONG Count = Is5Ghz ? sizeof(IwlInitialRates5) / sizeof(*Table) : sizeof(IwlInitialRates24) / sizeof(*Table);
    ULONG Rate = 0, Ant, Entry, i;

    if (!Mask)
        return 0;
    while (!(Mask & (1 << Rate)))
        Rate++;
    for (i = 0; i < Count; i++)
    {
        if (Rssi >= Table[i].Rssi && (Mask & (1 << Table[i].Index)))
        {
            Rate = Table[i].Index;
            break;
        }
    }

    Ant = ValidAnt & (ULONG)-(LONG)ValidAnt;

    RtlZeroMemory(Cmd, IWL_LQ_CMD_SIZE);
    Cmd[0] = StaId;
    Cmd[4] = 1 << IWL_LQ_FLAG_COLOR_POS;
    Cmd[6] = (UCHAR)Ant;
    Cmd[7] = IWL_ANT_AB;
    IwlPut16(Cmd + 12, IWL_LQ_AGG_TIME_LIMIT);
    Cmd[14] = IWL_LQ_AGG_DISABLE_START;
    Cmd[15] = IWL_LQ_AGG_FRAME_LIMIT;
    for (i = 0; i < IWL_LQ_MAX_RETRY; i++)
    {
        Entry = IwlLegacyPlcp[Rate] | (Ant << RATE_MCS_ANT_POS) | (Rate < IWL_LEGACY_CCK_RATES ? RATE_MCS_CCK_MSK_V1 : 0);
        IwlPut32(Cmd + 20 + 4 * i, Entry);
        if (ValidAnt == IWL_ANT_AB)
            Ant ^= IWL_ANT_AB;
        if (i >= IWL_LQ_INITIAL_RATES * IWL_LQ_INITIAL_RETRIES || i % IWL_LQ_INITIAL_RETRIES == IWL_LQ_INITIAL_RETRIES - 1)
            Rate = IwlLowerRate(Mask, Rate);
    }
    return IWL_LQ_CMD_SIZE;
}

/* The speed of a link quality table's first rate, in units of 100 bps (OID_GEN_LINK_SPEED); 0 if it is no legacy rate */
ULONG
IwlLqLinkSpeed(const UCHAR *Cmd)
{
    ULONG Plcp = IwlGet32(Cmd + 20) & 0xFF, Rate;

    for (Rate = 0; Rate < IWL_LEGACY_RATES; Rate++)
    {
        if (IwlLegacyPlcp[Rate] == Plcp)
            return IwlLegacyUnits[Rate] * 5000;
    }
    return 0;
}
