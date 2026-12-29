/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     LMAC scan (SCAN_OFFLOAD_REQUEST_CMD) of the 7000 family and UMAC scan (SCAN_REQ_UMAC) of
 *              the 9260, ported from iwl_mvm_scan_lmac and iwl_mvm_scan_umac
 * COPYRIGHT:   Copyright 2026 Erlbon
 *              Parts copyright Intel, see COPYING.iwlwifi
 */

#include "iwl7000.h"

#define IWL_CMD_SCAN_OFFLOAD_REQUEST    0x51
#define IWL_NTFY_SCAN_OFFLOAD_COMPLETE  0x6D
#define IWL_SCAN_COMPLETE_TIMEOUT_MS    10000

/* struct iwl_scan_req_lmac: byte offsets of the fixed part */
#define SCAN_N_CHANNELS         4
#define SCAN_ACTIVE_DWELL       5
#define SCAN_PASSIVE_DWELL      6
#define SCAN_FRAGMENTED_DWELL   7
#define SCAN_EXTENDED_DWELL     8
#define SCAN_RX_CHAIN_SELECT    10
#define SCAN_SCAN_FLAGS         12
#define SCAN_MAX_OUT_TIME       16
#define SCAN_SUSPEND_TIME       20
#define SCAN_FLAGS              24
#define SCAN_FILTER_FLAGS       28
#define SCAN_TX_CMD             32          /* two of 12 bytes: tx_flags, rate_n_flags, sta_id */
#define SCAN_TX_CMD_SIZE        12
#define SCAN_DIRECT_SCAN        56          /* 20 of 34 bytes: id, len, ssid[32] */
#define SCAN_PRIO               736
#define SCAN_ITER_NUM           740
#define SCAN_DELAY              744
#define SCAN_SCHEDULE           748         /* two of 4 bytes: le16 delay, u8 iterations, u8 full_scan_mul */
#define SCAN_DATA               764         /* after channel_opt[2] at 756 */

#define SCAN_CHANNEL_CFG_SIZE   12          /* flags, le16 channel_num, le16 iter_count, le32 iter_interval */
#define SCAN_PROBE_REQ_HEADER   16          /* mac_header, band_data[2], common_data: four bytes each */
#define SCAN_PROBE_REQ_BUF      512
#define SCAN_N_FW_CHANNELS      40          /* TLV 31 N_SCAN_CHANNELS: 40 in the 7265D-29 file (parsed with a script), also Linux's default */
#define SCAN_CMD_SIZE           (SCAN_DATA + SCAN_N_FW_CHANNELS * SCAN_CHANNEL_CFG_SIZE + SCAN_PROBE_REQ_HEADER + SCAN_PROBE_REQ_BUF)

/* struct iwl_scan_config_v1, which Linux sends to the 9000 family */
#define IWL_CMD_SCAN_CFG                0x0C
#define UMAC_CFG_TX_CHAINS      4
#define UMAC_CFG_RX_CHAINS      8
#define UMAC_CFG_LEGACY_RATES   12
#define UMAC_CFG_DWELL          24          /* active, passive, fragmented, extended; the two times before it stay 0 */
#define UMAC_CFG_MAC_ADDR       28
#define UMAC_CFG_STA_ID         34
#define UMAC_CFG_CHANNEL_FLAGS  35
#define UMAC_CFG_CHANNELS       36
#define UMAC_CFG_SIZE           (UMAC_CFG_CHANNELS + UMAC_N_FW_CHANNELS)
#define UMAC_CFG_FLAGS          0x0002EF09  /* ACTIVATE, ALLOW_CHUB_REQS, SET_ of all but the effective times, CLEAR_FRAGMENTED */
#define UMAC_CFG_N_CHANNELS_POS 26
#define UMAC_CFG_RATES          0x0FFF0FFF  /* 1 to 11 and 6 to 54 Mbps, basic and supported */
#define UMAC_CFG_EBS_FLAGS      0x0F        /* EBS, ACCURATE_EBS, EBS_ADD, PRE_SCAN_PASSIVE2ACTIVE */

/* struct iwl_scan_req_umac with the version 8 body, then the channels and struct iwl_scan_req_umac_tail_v1 */
#define IWL_CMD_SCAN_REQ_UMAC           0x0D
#define IWL_NTFY_SCAN_COMPLETE_UMAC     0x0F
#define UMAC_N_FW_CHANNELS      52          /* TLV 31 N_SCAN_CHANNELS of the 9260 file */
#define UMAC_OOC_PRIORITY       8
#define UMAC_GENERAL_FLAGS      12
#define UMAC_ACTIVE_DWELL       16
#define UMAC_ADWELL_N_APS       19
#define UMAC_ADWELL_N_APS_SOCIAL    20
#define UMAC_GENERAL_FLAGS2     21
#define UMAC_ADWELL_MAX_BUDGET  22
#define UMAC_SCAN_PRIORITY      40          /* after max_out_time[2] and suspend_time[2], 0 for an unassociated station */
#define UMAC_PASSIVE_DWELL      44
#define UMAC_CHANNEL_COUNT      49
#define UMAC_CHANNELS           52
#define UMAC_CHANNEL_CFG_SIZE   8           /* le32 SSID bitmap, u8 channel_num, u8 iter_count, le16 iter_interval */
#define UMAC_TAIL               (UMAC_CHANNELS + UMAC_N_FW_CHANNELS * UMAC_CHANNEL_CFG_SIZE)
#define UMAC_SCHEDULE_ITER      (UMAC_TAIL + 2)
#define UMAC_PROBE_REQ          (UMAC_TAIL + 12)
#define UMAC_DIRECT_SCAN        (UMAC_PROBE_REQ + SCAN_PROBE_REQ_HEADER + SCAN_PROBE_REQ_BUF)
#define UMAC_CMD_SIZE           (UMAC_DIRECT_SCAN + 20 * SCAN_DIRECT_SCAN_SIZE)
#define UMAC_GEN_FLAG_PASS_ALL          0x0004
#define UMAC_GEN_FLAG_PASSIVE           0x0008
#define UMAC_GEN_FLAG_PRE_CONNECT       0x0010
#define UMAC_GEN_FLAG_ADAPTIVE_DWELL    0x2000
#define UMAC_GEN_FLAG2_CHANNEL_REORDER  0x02
#define UMAC_COMPLETE_STATUS    6           /* struct iwl_umac_scan_complete */

#define SCAN_FLAG_EXTENDED_DWELL    0x80
#define SCAN_FLAG_MATCH             0x200
#define SCAN_CHANNEL_PARTIAL        0x10000000
#define PHY_BAND_24                 1
#define MAC_FILTER_ACCEPT_GRP       0x04
#define MAC_FILTER_IN_BEACON        0x40
#define IWL_SCAN_PRIORITY_EXT_6     6
#define IWL_SCAN_OFFLOAD_COMPLETED  1

#define IWL_NTFY_RX_PHY             0xC0
#define IWL_NTFY_RX_MPDU            0xC1
#define IWL_RX_PHY_CHANNEL          22          /* struct iwl_rx_phy_info: le16 channel */
#define IWL_RX_PHY_ENERGY           28          /* non_cfg_phy[1]: antenna energy */
#define RX_MPDU_RES_STATUS_CRC_OK       0x1
#define RX_MPDU_RES_STATUS_OVERRUN_OK   0x2
/* struct iwl_rx_mpdu_desc with the version 1 tail: the Rx packet of the 9000 family, the frame follows */
#define RX_DESC_MPDU_LEN            0
#define RX_DESC_MAC_FLAGS1          2           /* bits 4-7: the MIC and CRC left at the end of the frame, in 16-bit words */
#define RX_DESC_MAC_FLAGS2          3
#define RX_DESC_MFLG2_PAD           0x20
#define RX_DESC_STATUS              12          /* CRC_OK and OVERRUN_OK as above */
#define RX_DESC_ENERGY_A            32
#define RX_DESC_ENERGY_B            33
#define RX_DESC_CHANNEL             34
#define RX_DESC_GP2_ON_AIR_RISE     36          /* the device clock at signal acquisition */
#define RX_DESC_SIZE                48
#define IWL_RX_PHY_SYSTEM_TIMESTAMP 4           /* struct iwl_rx_phy_info: le32 system_timestamp, the device clock at signal acquisition */

#define IWL_NVM_CHANNEL_VALID       0x0001
#define IWL_NVM_CHANNEL_ACTIVE      0x0008      /* active scanning allowed: clear on passive-only and radar channels */
#define IWL_NVM_NUM_CHANNELS_24     14
#define SCAN_DIRECT_SCAN_SIZE       34          /* struct iwl_ssid_ie: id, len, ssid[32] */
#define PHY_BAND_5                  0

C_ASSERT(UMAC_N_FW_CHANNELS >= IWL_NVM_NUM_CHANNELS_EXT);
C_ASSERT(UMAC_CMD_SIZE == 1688);

/* iwl_nvm_channels: the order of Dev->ChannelFlags */
static const USHORT IwlChannelNumbers[IWL_NVM_NUM_CHANNELS] =
{
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
    36, 40, 44, 48, 52, 56, 60, 64,
    100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144,
    149, 153, 157, 161, 165
};

/* iwl_ext_nvm_channels, the same for the 9000 family */
static const USHORT IwlExtChannelNumbers[IWL_NVM_NUM_CHANNELS_EXT] =
{
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
    36, 40, 44, 48, 52, 56, 60, 64, 68, 72, 76, 80, 84, 88, 92, 96,
    100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144,
    149, 153, 157, 161, 165, 169, 173, 177, 181
};

/*
 * The frame of iwl_mvm_build_scan_probe: a 24-byte header, an empty SSID element (the firmware
 * fills in the direct SSID), then the 2.4 and the 5 GHz rates. A firmware with DS_PARAM_SET_IE_SUPPORT also
 * gets a DS element for its channel and a TPC report element for its transmit power, both left at 0.
 */
static
VOID
IwlBuildProbeRequest(const IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw, PUCHAR Req)
{
    static const UCHAR Rates24[] =
    {
        0x01, 0x08, 0x82, 0x84, 0x8B, 0x96, 0x0C, 0x12, 0x18, 0x24,     /* supported rates */
        0x32, 0x04, 0x30, 0x48, 0x60, 0x6C                              /* extended supported rates */
    };
    static const UCHAR Rates5[] =
    {
        0x01, 0x08, 0x0C, 0x12, 0x18, 0x24, 0x30, 0x48, 0x60, 0x6C      /* supported rates: 6 to 54 Mbps, none basic */
    };
    static const UCHAR DsParams[] = { 0x03, 0x01, 0x00 };
    static const UCHAR TpcReport[] = { 0xDD, 0x07, 0x00, 0x50, 0xF2, 0x08, 0x00, 0x00, 0x00 };
    BOOLEAN Rrm = IWL_FW_HAS_BIT(Fw->Capa, IWL_UCODE_TLV_CAPA_DS_PARAM_SET_IE_SUPPORT);
    PUCHAR Buf = Req + SCAN_PROBE_REQ_HEADER;
    PUCHAR Pos = Buf;

    Pos[0] = 0x40;                                  /* frame control: probe request */
    RtlFillMemory(Pos + 4, 6, 0xFF);                /* da: broadcast */
    RtlCopyMemory(Pos + 10, Dev->MacAddress, 6);    /* sa */
    RtlFillMemory(Pos + 16, 6, 0xFF);               /* bssid: broadcast */
    Pos += 24;
    *Pos++ = 0;                                     /* SSID element, wildcard */
    *Pos++ = 0;

    IwlPut16(Req, 0);                               /* mac_header offset */
    IwlPut16(Req + 2, (ULONG)(Pos - Buf));
    IwlPut16(Req + 4, (ULONG)(Pos - Buf));          /* band_data[0]: 2.4 GHz */
    IwlPut16(Req + 6, sizeof(Rates24) + (Rrm ? sizeof(DsParams) : 0));
    RtlCopyMemory(Pos, Rates24, sizeof(Rates24));
    Pos += sizeof(Rates24);
    if (Rrm)
    {
        RtlCopyMemory(Pos, DsParams, sizeof(DsParams));
        Pos += sizeof(DsParams);
    }
    IwlPut16(Req + 8, (ULONG)(Pos - Buf));          /* band_data[1]: 5 GHz */
    IwlPut16(Req + 10, sizeof(Rates5));
    RtlCopyMemory(Pos, Rates5, sizeof(Rates5));
    Pos += sizeof(Rates5);
    IwlPut16(Req + 12, (ULONG)(Pos - Buf));         /* common_data */
    IwlPut16(Req + 14, Rrm ? sizeof(TpcReport) : 0);
    if (Rrm)
        RtlCopyMemory(Pos, TpcReport, sizeof(TpcReport));
}

/* iwl_scan_build_ssids: id 0 is WLAN_EID_SSID. Returns one bit per SSID to probe, none for a passive scan */
static
ULONG
IwlBuildDirectScan(const IWL_SCAN_PARAMS *Params, PUCHAR DirectScan)
{
    ULONG i;

    for (i = 0; i < Params->NumSsids; i++)
    {
        PUCHAR Direct = DirectScan + i * SCAN_DIRECT_SCAN_SIZE;

        Direct[1] = (UCHAR)Params->SsidLength[i];
        RtlCopyMemory(Direct + 2, Params->Ssid[i], Params->SsidLength[i]);
    }
    return Params->Passive ? 0 : (1u << Params->NumSsids) - 1;
}

/*
 * iwl_mvm_scan_lmac for an unassociated station: one scan of every valid channel, probing the SSIDs
 * in Params on the channels that allow active scanning (none when Params->Passive).
 */
static
ULONG
IwlBuildScanCommand(const IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw, const IWL_SCAN_PARAMS *Params, PUCHAR Cmd)
{
    ULONG RxAnt = IwlValidChains((Fw->PhyConfig >> IWL_FW_PHY_CFG_RX_CHAIN_POS) & 0xF, Dev->NvmValidRxAnt);
    ULONG RxChain, Count = 0, Index, Ant, SsidBitmap, FirstIndex = IWL_NVM_NUM_CHANNELS, i;
    PUCHAR Channels = Cmd + SCAN_DATA;

    RtlZeroMemory(Cmd, SCAN_CMD_SIZE);

    RxChain = (RxAnt << PHY_RX_CHAIN_VALID_POS) | (RxAnt << PHY_RX_CHAIN_FORCE_MIMO_SEL_POS) |
              (RxAnt << PHY_RX_CHAIN_FORCE_SEL_POS) | (1 << PHY_RX_CHAIN_DRIVER_FORCE_POS);

    Cmd[SCAN_ACTIVE_DWELL] = 10;
    Cmd[SCAN_PASSIVE_DWELL] = 110;
    Cmd[SCAN_FRAGMENTED_DWELL] = 44;
    Cmd[SCAN_EXTENDED_DWELL] = 90;
    IwlPut16(Cmd + SCAN_RX_CHAIN_SELECT, RxChain);
    IwlPut32(Cmd + SCAN_SCAN_FLAGS, SCAN_FLAG_MATCH | SCAN_FLAG_EXTENDED_DWELL);
    /* max_out_time and suspend_time stay 0: scan_timing[IWL_SCAN_TYPE_UNASSOC] */
    IwlPut32(Cmd + SCAN_FILTER_FLAGS, MAC_FILTER_ACCEPT_GRP | MAC_FILTER_IN_BEACON);

    /* Linux alternates the Tx antenna per scan; the first valid one is enough for a single scan */
    Ant = IwlTxAntennaFlag(Dev, Fw);
    for (i = 0; i < 2; i++)
    {
        PUCHAR TxCmd = Cmd + SCAN_TX_CMD + i * SCAN_TX_CMD_SIZE;

        IwlPut32(TxCmd, TX_CMD_FLG_SEQ_CTL | TX_CMD_FLG_BT_DIS);
        TxCmd[8] = IWL_AUX_STA_ID;
    }
    IwlPut32(Cmd + SCAN_TX_CMD + 4, IWL_RATE_1M_PLCP | RATE_MCS_CCK_MSK_V1 | Ant);
    IwlPut32(Cmd + SCAN_TX_CMD + SCAN_TX_CMD_SIZE + 4, IWL_RATE_6M_PLCP | Ant);

    /* the channel bitmap uses bits 1-20 instead of 0-19 */
    SsidBitmap = IwlBuildDirectScan(Params, Cmd + SCAN_DIRECT_SCAN) << 1;
    IwlPut32(Cmd + SCAN_PRIO, IWL_SCAN_PRIORITY_EXT_6);
    IwlPut32(Cmd + SCAN_ITER_NUM, 1);
    Cmd[SCAN_SCHEDULE + 2] = 1;         /* schedule[0]: one iteration */
    Cmd[SCAN_SCHEDULE + 3] = 1;         /* full_scan_mul */

    for (Index = 0; Index < IWL_NVM_NUM_CHANNELS; Index++)
    {
        PUCHAR Channel = Channels + Count * SCAN_CHANNEL_CFG_SIZE;

        if (!(Dev->ChannelFlags[Index] & IWL_NVM_CHANNEL_VALID))
            continue;

        if (FirstIndex == IWL_NVM_NUM_CHANNELS)
            FirstIndex = Index;

        /* a channel without the ACTIVE flag gets no SSID bits and is scanned passively */
        IwlPut32(Channel, SCAN_CHANNEL_PARTIAL | ((Dev->ChannelFlags[Index] & IWL_NVM_CHANNEL_ACTIVE) ? SsidBitmap : 0));
        IwlPut16(Channel + 4, IwlChannelNumbers[Index]);
        IwlPut16(Channel + 6, 1);       /* iter_count */
        Count++;
    }
    Cmd[SCAN_N_CHANNELS] = (UCHAR)Count;
    /* the PHY band is that of the first channel, as Linux sets it from params->channels[0] */
    IwlPut32(Cmd + SCAN_FLAGS, FirstIndex < IWL_NVM_NUM_CHANNELS_24 ? PHY_BAND_24 : PHY_BAND_5);

    IwlBuildProbeRequest(Dev, Fw, Cmd + SCAN_DATA + SCAN_N_FW_CHANNELS * SCAN_CHANNEL_CFG_SIZE);
    return Count;
}

/* iwl_mvm_legacy_config_scan: what every UMAC scan has in common. While the firmware keeps the channel rules it gets all channels */
NDIS_STATUS
IwlSendScanConfig(IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw)
{
    UCHAR Cmd[UMAC_CFG_SIZE] = {0};
    ULONG Count = 0, Index;

    for (Index = 0; Index < IWL_NVM_NUM_CHANNELS_EXT; Index++)
        if (!Dev->LarDisabled || (Dev->ChannelFlags[Index] & IWL_NVM_CHANNEL_VALID))
            Cmd[UMAC_CFG_CHANNELS + Count++] = (UCHAR)IwlExtChannelNumbers[Index];

    IwlPut32(Cmd, UMAC_CFG_FLAGS | (Count << UMAC_CFG_N_CHANNELS_POS));
    IwlPut32(Cmd + UMAC_CFG_TX_CHAINS, IwlValidTxAnt(Dev, Fw));
    IwlPut32(Cmd + UMAC_CFG_RX_CHAINS, IwlValidChains((Fw->PhyConfig >> IWL_FW_PHY_CFG_RX_CHAIN_POS) & 0xF, Dev->NvmValidRxAnt));
    IwlPut32(Cmd + UMAC_CFG_LEGACY_RATES, UMAC_CFG_RATES);
    Cmd[UMAC_CFG_DWELL] = 10;
    Cmd[UMAC_CFG_DWELL + 1] = 110;
    Cmd[UMAC_CFG_DWELL + 2] = 44;
    Cmd[UMAC_CFG_DWELL + 3] = 90;
    RtlCopyMemory(Cmd + UMAC_CFG_MAC_ADDR, Dev->MacAddress, sizeof(Dev->MacAddress));
    Cmd[UMAC_CFG_STA_ID] = IWL_AUX_STA_ID;
    Cmd[UMAC_CFG_CHANNEL_FLAGS] = UMAC_CFG_EBS_FLAGS;
    return IwlSendCommand(Dev, IWL_CMD_SCAN_CFG, Cmd, sizeof(Cmd), NULL, 0, NULL, 0, NULL);
}

/*
 * iwl_mvm_scan_umac for an unassociated station on MAC 0, the same scan as IwlBuildScanCommand makes.
 * The scan's uid is 0. Without the energy based scan (EBS), which would skip the channels that seem empty.
 */
static
ULONG
IwlBuildUmacScanCommand(const IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw, const IWL_SCAN_PARAMS *Params, PUCHAR Cmd)
{
    BOOLEAN Directed = Params->NumSsids && Params->SsidLength[0];
    ULONG GeneralFlags = UMAC_GEN_FLAG_PASS_ALL | UMAC_GEN_FLAG_ADAPTIVE_DWELL;
    ULONG Count = 0, Index, SsidBitmap;

    RtlZeroMemory(Cmd, UMAC_CMD_SIZE);

    if (Params->Passive || !Params->NumSsids)
        GeneralFlags |= UMAC_GEN_FLAG_PASSIVE;
    else if (Params->NumSsids == 1 && Directed)
        GeneralFlags |= UMAC_GEN_FLAG_PRE_CONNECT;

    IwlPut32(Cmd + UMAC_OOC_PRIORITY, IWL_SCAN_PRIORITY_EXT_6);
    IwlPut16(Cmd + UMAC_GENERAL_FLAGS, GeneralFlags);
    Cmd[UMAC_ACTIVE_DWELL] = 10;
    Cmd[UMAC_ADWELL_N_APS] = 2;
    Cmd[UMAC_ADWELL_N_APS_SOCIAL] = 10;
    Cmd[UMAC_GENERAL_FLAGS2] = UMAC_GEN_FLAG2_CHANNEL_REORDER;
    IwlPut16(Cmd + UMAC_ADWELL_MAX_BUDGET, Directed ? 100 : 300);
    IwlPut32(Cmd + UMAC_SCAN_PRIORITY, IWL_SCAN_PRIORITY_EXT_6);
    Cmd[UMAC_PASSIVE_DWELL] = 110;
    Cmd[UMAC_SCHEDULE_ITER] = 1;

    SsidBitmap = IwlBuildDirectScan(Params, Cmd + UMAC_DIRECT_SCAN);
    for (Index = 0; Index < IWL_NVM_NUM_CHANNELS_EXT; Index++)
    {
        PUCHAR Channel = Cmd + UMAC_CHANNELS + Count * UMAC_CHANNEL_CFG_SIZE;

        if (!(Dev->ChannelFlags[Index] & IWL_NVM_CHANNEL_VALID))
            continue;

        /* a channel without the ACTIVE flag gets no SSID bits, so that nothing is sent on it */
        IwlPut32(Channel, (Dev->ChannelFlags[Index] & IWL_NVM_CHANNEL_ACTIVE) ? SsidBitmap : 0);
        Channel[4] = (UCHAR)IwlExtChannelNumbers[Index];
        Channel[5] = 1;
        Count++;
    }
    Cmd[UMAC_CHANNEL_COUNT] = (UCHAR)Count;

    IwlBuildProbeRequest(Dev, Fw, Cmd + UMAC_PROBE_REQ);
    return Count;
}

NDIS_STATUS
IwlScan(IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw, const IWL_SCAN_PARAMS *Params)
{
    BOOLEAN Umac = IWL_FW_HAS_BIT(Fw->Capa, IWL_UCODE_TLV_CAPA_UMAC_SCAN);
    ULONG Size = Umac ? UMAC_CMD_SIZE : SCAN_CMD_SIZE;
    PUCHAR Cmd;
    ULONG Count, Waited;
    NDIS_STATUS Status;

    Cmd = ExAllocatePoolWithTag(NonPagedPool, Size, IWL_TAG);
    if (!Cmd)
        return NDIS_STATUS_RESOURCES;

    Count = Umac ? IwlBuildUmacScanCommand(Dev, Fw, Params, Cmd) : IwlBuildScanCommand(Dev, Fw, Params, Cmd);
    if (!Count)
    {
        DPRINT1("IWL7000: no valid channel to scan\n");
        ExFreePoolWithTag(Cmd, IWL_TAG);
        return NDIS_STATUS_FAILURE;
    }

    Dev->ScanStatus = 0;
    Status = IwlSendCommand(Dev, Umac ? IWL_CMD_SCAN_REQ_UMAC : IWL_CMD_SCAN_OFFLOAD_REQUEST, Cmd, Size, NULL, 0, NULL, 0, NULL);
    ExFreePoolWithTag(Cmd, IWL_TAG);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    DPRINT1("IWL7000: scan started, %lu channels\n", Count);
    for (Waited = 0; Waited < IWL_SCAN_COMPLETE_TIMEOUT_MS; Waited++)
    {
        if (Dev->ScanStatus)
            break;
        NdisMSleep(1000);
    }

    if (!Dev->ScanStatus)
    {
        DPRINT1("IWL7000: timeout waiting for the scan to complete\n");
        return NDIS_STATUS_FAILURE;
    }
    return Dev->ScanStatus == IWL_SCAN_OFFLOAD_COMPLETED ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE;
}

/* iwl_mvm_rx_rx_phy_cmd: keep the phy info that precedes each REPLY_RX_MPDU_CMD */
static
VOID
IwlHandleRxPhy(IWL_DEVICE *Dev, const UCHAR *Packet, ULONG Length)
{
    if (Length >= 8 + IWL_RX_PHY_INFO_SIZE)
        RtlCopyMemory(Dev->RxPhyInfo, Packet + 8, IWL_RX_PHY_INFO_SIZE);
}

/* Keep the newest beacon or probe response per BSSID; the oldest entry goes when the cache is full */
static
VOID
IwlUpdateBss(IWL_DEVICE *Dev, const UCHAR *Frame, ULONG FrameLength, ULONG Channel, LONG Rssi, ULONG DeviceTime)
{
    ULONGLONG Now = KeQueryInterruptTime(), OldestTime = MAXULONGLONG;
    ULONG Slot = MAXULONG, Oldest = 0, i;
    ULONG IeLength = FrameLength - IWL_PROBE_RESP_IES;
    IWL_BSS *Bss;

    NdisAcquireSpinLock(&Dev->Lock);
    for (i = 0; i < Dev->BssCount; i++)
    {
        if (RtlEqualMemory(Dev->Bss[i].Bssid, Frame + 16, 6))
        {
            Slot = i;
            break;
        }
        if (Dev->Bss[i].LastSeen < OldestTime)
        {
            OldestTime = Dev->Bss[i].LastSeen;
            Oldest = i;
        }
    }
    if (Slot == MAXULONG)
        Slot = Dev->BssCount < IWL_MAX_BSS ? Dev->BssCount++ : Oldest;

    Bss = &Dev->Bss[Slot];
    RtlCopyMemory(Bss->Bssid, Frame + 16, 6);
    Bss->Channel = Channel;
    Bss->Rssi = Rssi;
    RtlCopyMemory(&Bss->Timestamp, Frame + 24, sizeof(Bss->Timestamp));
    Bss->BeaconPeriod = (USHORT)(Frame[32] | (Frame[33] << 8));
    Bss->Capability = (USHORT)(Frame[34] | (Frame[35] << 8));
    Bss->IeLength = min(IeLength, IWL_MAX_BSS_IES);
    RtlCopyMemory(Bss->Ies, Frame + IWL_PROBE_RESP_IES, Bss->IeLength);
    Bss->LastSeen = Now;
    Bss->DeviceTime = DeviceTime;
    Bss->IsBeacon = (Frame[0] & 0xFC) == IWL_FC_BEACON;
    NdisReleaseSpinLock(&Dev->Lock);
}

/*
 * The frames the connect code (M5e) waits for: authentication, (re)association response,
 * deauthentication and disassociation, when addressed to this station.
 * Everything is kept as received, including the header; a full queue drops the newest frame.
 */
static
BOOLEAN
IwlIsMlmeFrame(const IWL_DEVICE *Dev, const UCHAR *Frame, ULONG FrameLength)
{
    ULONG Fc = Frame[0] & 0xFC;

    if (FrameLength < IWL_HDR_SIZE_NONQOS || !RtlEqualMemory(Frame + 4, Dev->MacAddress, 6))
        return FALSE;
    return Fc == IWL_FC_AUTH || Fc == IWL_FC_ASSOC_RESPONSE || Fc == IWL_FC_REASSOC_RESPONSE ||
           Fc == IWL_FC_DISASSOC || Fc == IWL_FC_DEAUTH;
}

static
VOID
IwlQueueMlmeFrame(IWL_DEVICE *Dev, const UCHAR *Frame, ULONG FrameLength)
{
    IWL_MLME_RX *Slot;

    if (FrameLength > IWL_MLME_FRAME_MAX)
    {
        DPRINT1("IWL7000: %lu-byte frame for the MLME dropped, too long\n", FrameLength);
        return;
    }

    NdisAcquireSpinLock(&Dev->Lock);
    if (Dev->MlmeCount < IWL_MLME_RX_SLOTS)
    {
        Slot = &Dev->MlmeRx[(Dev->MlmeHead + Dev->MlmeCount++) % IWL_MLME_RX_SLOTS];
        Slot->Length = FrameLength;
        RtlCopyMemory(Slot->Data, Frame, FrameLength);
    }
    else
        DPRINT1("IWL7000: MLME frame queue full, frame dropped\n");
    NdisReleaseSpinLock(&Dev->Lock);
    KeSetEvent(&Dev->ScanEvent, IO_NETWORK_INCREMENT, FALSE);
}

/* The oldest queued frame: copies it to Buffer and returns its length, or 0 when there is none */
ULONG
IwlMlmeGetFrame(IWL_DEVICE *Dev, PUCHAR Buffer)
{
    ULONG Length = 0;

    NdisAcquireSpinLock(&Dev->Lock);
    if (Dev->MlmeCount)
    {
        IWL_MLME_RX *Slot = &Dev->MlmeRx[Dev->MlmeHead];

        Length = Slot->Length;
        RtlCopyMemory(Buffer, Slot->Data, Length);
        Dev->MlmeHead = (Dev->MlmeHead + 1) % IWL_MLME_RX_SLOTS;
        Dev->MlmeCount--;
    }
    NdisReleaseSpinLock(&Dev->Lock);
    return Length;
}

VOID
IwlMlmeFlushFrames(IWL_DEVICE *Dev)
{
    NdisAcquireSpinLock(&Dev->Lock);
    Dev->MlmeHead = 0;
    Dev->MlmeCount = 0;
    NdisReleaseSpinLock(&Dev->Lock);
}

/*
 * A beacon or probe response with good CRC goes to the BSS cache. iwl_mvm_get_signal_strength: the
 * energy of an antenna is a positive number of -dBm, 0 = no antenna.
 */
static
VOID
IwlHandleBssFrame(IWL_DEVICE *Dev, const UCHAR *Frame, ULONG FrameLength, ULONG Channel, UCHAR EnergyA, UCHAR EnergyB, ULONG DeviceTime)
{
    ULONG FrameControl = Frame[0] & 0xFC;
    const UCHAR *Ies = Frame + IWL_PROBE_RESP_IES;
    const UCHAR *End = Frame + FrameLength;
    CHAR Ssid[IWL_MAX_SSID_LENGTH + 1] = "";
    LONG A = EnergyA ? -(LONG)EnergyA : -256;
    LONG B = EnergyB ? -(LONG)EnergyB : -256;
    ULONG i;

    if ((FrameControl != IWL_FC_BEACON && FrameControl != IWL_FC_PROBE_RESPONSE) || FrameLength < IWL_PROBE_RESP_IES)
        return;

    /* the SSID element is the first one after the 12 fixed bytes */
    for (; Ies + 2 <= End && Ies + 2 + Ies[1] <= End; Ies += 2 + Ies[1])
    {
        if (Ies[0] != 0)
            continue;
        for (i = 0; i < Ies[1] && i < IWL_MAX_SSID_LENGTH; i++)
            Ssid[i] = (Ies[2 + i] >= 0x20 && Ies[2 + i] < 0x7F) ? (CHAR)Ies[2 + i] : '?';
        Ssid[i] = 0;
        break;
    }

    DPRINT1("IWL7000: %s ssid \"%s\" bssid %02x:%02x:%02x:%02x:%02x:%02x channel %u rssi %ld dBm\n",
            FrameControl == IWL_FC_BEACON ? "beacon" : "probe response", Ssid,
            Frame[16], Frame[17], Frame[18], Frame[19], Frame[20], Frame[21], Channel, A > B ? A : B);
    IwlUpdateBss(Dev, Frame, FrameLength, Channel, A > B ? A : B, DeviceTime);
}

/*
 * iwl_mvm_rx_mpdu_mq for the frames a scan needs. Payload: the descriptor, then the frame.
 * TODO: the frames of a connection (IwlIsMlmeFrame and data), whose status bits and padding differ from the 7000 family
 */
static
VOID
IwlHandleRxMpdu9000(IWL_DEVICE *Dev, const UCHAR *Packet, ULONG Length)
{
    const UCHAR *Desc = Packet + 8;
    ULONG FrameLength, Trailer;

    if (Length < 8 + RX_DESC_SIZE)
        return;

    FrameLength = IwlGet16(Desc + RX_DESC_MPDU_LEN);
    if (FrameLength > Length - 8 - RX_DESC_SIZE || (Desc[RX_DESC_MAC_FLAGS2] & RX_DESC_MFLG2_PAD) ||
        (IwlGet32(Desc + RX_DESC_STATUS) & (RX_MPDU_RES_STATUS_CRC_OK | RX_MPDU_RES_STATUS_OVERRUN_OK)) !=
        (RX_MPDU_RES_STATUS_CRC_OK | RX_MPDU_RES_STATUS_OVERRUN_OK))
        return;

    Trailer = (Desc[RX_DESC_MAC_FLAGS1] & 0xF0) >> 3;
    if (FrameLength < Trailer + IWL_HDR_SIZE_NONQOS)
        return;

    IwlHandleBssFrame(Dev, Desc + RX_DESC_SIZE, FrameLength - Trailer, Desc[RX_DESC_CHANNEL],
                      Desc[RX_DESC_ENERGY_A], Desc[RX_DESC_ENERGY_B], IwlGet32(Desc + RX_DESC_GP2_ON_AIR_RISE));
}

/*
 * iwl_mvm_rx_rx_mpdu, reduced to what scanning and connecting need: keep beacons and probe responses
 * with good CRC in the BSS cache, queue the frames the MLME waits for, and pass data frames to
 * IwlIndicateData. The 7000 family hands the frame over as the air has it (a frame the firmware
 * decrypted keeps its CCMP header and MIC, which IwlBuildDataRx strips).
 * Payload: iwl_rx_mpdu_res_start (le16 byte_count, le16 assist), the frame, le32 status.
 */
static
VOID
IwlHandleRxMpdu(IWL_DEVICE *Dev, const UCHAR *Packet, ULONG Length)
{
    const UCHAR *Res = Packet + 8;
    const UCHAR *Frame = Res + 4;
    ULONG FrameLength, Status, FrameControl;

    if (Length < 8 + 4)
        return;

    FrameLength = Res[0] | (Res[1] << 8);
    if (8 + 4 + FrameLength + 4 > Length || FrameLength < IWL_HDR_SIZE_NONQOS)
        return;

    Status = Frame[FrameLength] | (Frame[FrameLength + 1] << 8) | (Frame[FrameLength + 2] << 16) |
             ((ULONG)Frame[FrameLength + 3] << 24);
    if ((Status & (RX_MPDU_RES_STATUS_CRC_OK | RX_MPDU_RES_STATUS_OVERRUN_OK)) !=
        (RX_MPDU_RES_STATUS_CRC_OK | RX_MPDU_RES_STATUS_OVERRUN_OK))
        return;

    FrameControl = Frame[0] & 0xFC;
    if (FrameControl == IWL_FC_DATA || FrameControl == IWL_FC_QOS_DATA)
    {
        IwlIndicateData(Dev, Frame, FrameLength, Status);
        return;
    }
    if (IwlIsMlmeFrame(Dev, Frame, FrameLength))
    {
        IwlQueueMlmeFrame(Dev, Frame, FrameLength);
        return;
    }
    IwlHandleBssFrame(Dev, Frame, FrameLength, IwlGet16(Dev->RxPhyInfo + IWL_RX_PHY_CHANNEL),
                      Dev->RxPhyInfo[IWL_RX_PHY_ENERGY], Dev->RxPhyInfo[IWL_RX_PHY_ENERGY + 1],
                      IwlGet32(Dev->RxPhyInfo + IWL_RX_PHY_SYSTEM_TIMESTAMP));
}

/* Returns TRUE when the packet was one of the scan's: the end of the scan (SCAN_OFFLOAD_COMPLETE, status at payload byte 2, or SCAN_COMPLETE_UMAC), the Rx phy info or the Rx MPDU */
BOOLEAN
IwlScanHandleNotification(IWL_DEVICE *Dev, const UCHAR *Packet, ULONG Length)
{
    if (Packet[5] != 0)
        return FALSE;

    switch (Packet[4])
    {
        case IWL_NTFY_SCAN_COMPLETE_UMAC:
            if (!Dev->Is9000)
                return FALSE;
            if (Length >= 8 + UMAC_COMPLETE_STATUS + 2)
            {
                DPRINT1("IWL7000: scan complete, status %u, EBS status %u\n",
                        Packet[8 + UMAC_COMPLETE_STATUS], Packet[8 + UMAC_COMPLETE_STATUS + 1]);
                InterlockedExchange(&Dev->ScanStatus, Packet[8 + UMAC_COMPLETE_STATUS]);
            }
            return TRUE;
        case IWL_NTFY_SCAN_OFFLOAD_COMPLETE:
            if (Length >= 8 + 4)
            {
                DPRINT1("IWL7000: scan complete, status %u, EBS status %u\n", Packet[8 + 2], Packet[8 + 3]);
                InterlockedExchange(&Dev->ScanStatus, Packet[8 + 2]);
            }
            return TRUE;
        case IWL_NTFY_TIME_EVENT:
            IwlMlmeHandleTimeEvent(Dev, Packet, Length);
            return TRUE;
        case IWL_NTFY_RX_PHY:
            IwlHandleRxPhy(Dev, Packet, Length);
            return TRUE;
        case IWL_NTFY_RX_MPDU:
            if (Dev->Is9000)
                IwlHandleRxMpdu9000(Dev, Packet, Length);
            else
                IwlHandleRxMpdu(Dev, Packet, Length);
            return TRUE;
    }
    return FALSE;
}

static
VOID
NTAPI
IwlScanThreadMain(PVOID Context)
{
    IWL_DEVICE *Dev = Context;

    for (;;)
    {
        KeWaitForSingleObject(&Dev->ScanEvent, Executive, KernelMode, FALSE, NULL);
        if (Dev->StopScanThread)
            break;

        if (InterlockedExchange(&Dev->ScanQueued, 0))
        {
            IWL_SCAN_PARAMS Params;
            NDIS_STATUS ScanStatus;
            NDIS_STATUS_INDICATION Indication;

            NdisAcquireSpinLock(&Dev->Lock);
            Params = Dev->ScanParams;
            NdisReleaseSpinLock(&Dev->Lock);
            ScanStatus = IwlScan(Dev, Dev->Fw, &Params);

            RtlZeroMemory(&Indication, sizeof(Indication));
            Indication.Header.Type = NDIS_OBJECT_TYPE_STATUS_INDICATION;
            Indication.Header.Revision = NDIS_STATUS_INDICATION_REVISION_1;
            Indication.Header.Size = sizeof(Indication);
            Indication.SourceHandle = Dev->AdapterHandle;
            Indication.StatusCode = NDIS_STATUS_DOT11_SCAN_CONFIRM;
            Indication.StatusBuffer = &ScanStatus;
            Indication.StatusBufferSize = sizeof(ScanStatus);
            NdisMIndicateStatusEx(Dev->AdapterHandle, &Indication);
        }

        IwlMlmeProcess(Dev);
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* The OID handlers can run at DISPATCH_LEVEL, but a scan sleeps: a system thread does it, as rtw8852bs does */
NDIS_STATUS
IwlStartScanThread(IWL_DEVICE *Dev)
{
    HANDLE Handle;
    NTSTATUS Status;

    Status = PsCreateSystemThread(&Handle, THREAD_ALL_ACCESS, NULL, NULL, NULL, IwlScanThreadMain, Dev);
    if (!NT_SUCCESS(Status))
        return NDIS_STATUS_RESOURCES;

    ObReferenceObjectByHandle(Handle, THREAD_ALL_ACCESS, NULL, KernelMode, (PVOID *)&Dev->ScanThread, NULL);
    ZwClose(Handle);
    return NDIS_STATUS_SUCCESS;
}

VOID
IwlStopScanThread(IWL_DEVICE *Dev)
{
    if (!Dev->ScanThread)
        return;

    Dev->StopScanThread = TRUE;
    KeSetEvent(&Dev->ScanEvent, IO_NETWORK_INCREMENT, FALSE);
    KeWaitForSingleObject(Dev->ScanThread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(Dev->ScanThread);
    Dev->ScanThread = NULL;
}

VOID
IwlQueueScan(IWL_DEVICE *Dev, const IWL_SCAN_PARAMS *Params)
{
    NdisAcquireSpinLock(&Dev->Lock);
    Dev->ScanParams = *Params;
    NdisReleaseSpinLock(&Dev->Lock);
    InterlockedExchange(&Dev->ScanQueued, 1);
    KeSetEvent(&Dev->ScanEvent, IO_NETWORK_INCREMENT, FALSE);
}
