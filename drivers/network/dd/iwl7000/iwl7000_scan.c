/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     LMAC scan (SCAN_OFFLOAD_REQUEST_CMD), ported from iwl_mvm_scan_lmac
 * COPYRIGHT:   Copyright 2026 Erlbon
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

#define SCAN_FLAG_EXTENDED_DWELL    0x80
#define SCAN_FLAG_MATCH             0x200
#define SCAN_CHANNEL_PARTIAL        0x10000000
#define PHY_BAND_24                 1
#define MAC_FILTER_ACCEPT_GRP       0x04
#define MAC_FILTER_IN_BEACON        0x40
#define TX_CMD_FLG_BT_DIS           0x1000
#define TX_CMD_FLG_SEQ_CTL          0x2000
#define IWL_RATE_1M_PLCP            10
#define IWL_RATE_6M_PLCP            13
#define RATE_MCS_CCK_MSK_V1         0x200
#define RATE_MCS_ANT_POS            14
#define IWL_SCAN_PRIORITY_EXT_6     6
#define PHY_RX_CHAIN_DRIVER_FORCE_POS       0
#define PHY_RX_CHAIN_VALID_POS              1
#define PHY_RX_CHAIN_FORCE_SEL_POS          4
#define PHY_RX_CHAIN_FORCE_MIMO_SEL_POS     7
#define IWL_SCAN_OFFLOAD_COMPLETED  1

#define IWL_NVM_CHANNEL_VALID       0x0001
#define IWL_NVM_NUM_CHANNELS_24     14

/* iwl_nvm_channels: the order of Dev->ChannelFlags */
static const USHORT IwlChannelNumbers[IWL_NVM_NUM_CHANNELS] =
{
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
    36, 40, 44, 48, 52, 56, 60, 64,
    100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144,
    149, 153, 157, 161, 165
};

static
VOID
IwlPut16(PUCHAR Out, ULONG Value)
{
    Out[0] = (UCHAR)Value;
    Out[1] = (UCHAR)(Value >> 8);
}

/*
 * The frame of iwl_mvm_build_scan_probe for a wildcard SSID: a 24-byte header, an empty SSID
 * element, then the 2.4 GHz rates. Returns the length of the 2.4 GHz part. The firmware does not
 * advertise DS_PARAM_SET_IE_SUPPORT (capability 9 is clear), so no DS element is inserted.
 */
static
ULONG
IwlBuildProbeRequest(const IWL_DEVICE *Dev, PUCHAR Req)
{
    static const UCHAR Rates24[] =
    {
        0x01, 0x08, 0x82, 0x84, 0x8B, 0x96, 0x0C, 0x12, 0x18, 0x24,     /* supported rates */
        0x32, 0x04, 0x30, 0x48, 0x60, 0x6C                              /* extended supported rates */
    };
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
    IwlPut16(Req + 6, sizeof(Rates24));
    RtlCopyMemory(Pos, Rates24, sizeof(Rates24));
    Pos += sizeof(Rates24);
    IwlPut16(Req + 8, (ULONG)(Pos - Buf));          /* band_data[1]: 5 GHz, empty */
    IwlPut16(Req + 10, 0);
    IwlPut16(Req + 12, (ULONG)(Pos - Buf));         /* common_data, empty */
    IwlPut16(Req + 14, 0);
    return sizeof(Rates24);
}

/* iwl_mvm_scan_lmac for an unassociated station: one active broadcast scan of the valid 2.4 GHz channels */
static
ULONG
IwlBuildScanCommand(const IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw, PUCHAR Cmd)
{
    ULONG RxAnt = IwlValidChains((Fw->PhyConfig >> IWL_FW_PHY_CFG_RX_CHAIN_POS) & 0xF, Dev->NvmValidRxAnt);
    ULONG TxAnt = IwlValidChains((Fw->PhyConfig >> IWL_FW_PHY_CFG_TX_CHAIN_POS) & 0xF, Dev->NvmValidTxAnt);
    ULONG RxChain, Count = 0, Index, Ant, i;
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
    IwlPut32(Cmd + SCAN_FLAGS, PHY_BAND_24);
    IwlPut32(Cmd + SCAN_FILTER_FLAGS, MAC_FILTER_ACCEPT_GRP | MAC_FILTER_IN_BEACON);

    /* Linux alternates the Tx antenna per scan; the first valid one is enough for a single scan */
    Ant = (TxAnt & (ULONG)-(LONG)TxAnt) << RATE_MCS_ANT_POS;
    for (i = 0; i < 2; i++)
    {
        PUCHAR TxCmd = Cmd + SCAN_TX_CMD + i * SCAN_TX_CMD_SIZE;

        IwlPut32(TxCmd, TX_CMD_FLG_SEQ_CTL | TX_CMD_FLG_BT_DIS);
        TxCmd[8] = IWL_AUX_STA_ID;
    }
    IwlPut32(Cmd + SCAN_TX_CMD + 4, IWL_RATE_1M_PLCP | RATE_MCS_CCK_MSK_V1 | Ant);
    IwlPut32(Cmd + SCAN_TX_CMD + SCAN_TX_CMD_SIZE + 4, IWL_RATE_6M_PLCP | Ant);

    Cmd[SCAN_DIRECT_SCAN] = 0;          /* direct_scan[0]: wildcard SSID, id 0 (WLAN_EID_SSID), len 0 */
    IwlPut32(Cmd + SCAN_PRIO, IWL_SCAN_PRIORITY_EXT_6);
    IwlPut32(Cmd + SCAN_ITER_NUM, 1);
    Cmd[SCAN_SCHEDULE + 2] = 1;         /* schedule[0]: one iteration */
    Cmd[SCAN_SCHEDULE + 3] = 1;         /* full_scan_mul */

    for (Index = 0; Index < IWL_NVM_NUM_CHANNELS_24; Index++)
    {
        PUCHAR Channel = Channels + Count * SCAN_CHANNEL_CFG_SIZE;

        if (!(Dev->ChannelFlags[Index] & IWL_NVM_CHANNEL_VALID))
            continue;

        /* the directed-SSID bitmap is shifted by one in this API: bit 1 selects direct_scan[0] */
        IwlPut32(Channel, SCAN_CHANNEL_PARTIAL | 0x2);
        IwlPut16(Channel + 4, IwlChannelNumbers[Index]);
        IwlPut16(Channel + 6, 1);       /* iter_count */
        Count++;
    }
    Cmd[SCAN_N_CHANNELS] = (UCHAR)Count;

    IwlBuildProbeRequest(Dev, Cmd + SCAN_DATA + SCAN_N_FW_CHANNELS * SCAN_CHANNEL_CFG_SIZE);
    return Count;
}

NDIS_STATUS
IwlScan(IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw)
{
    PUCHAR Cmd;
    ULONG Count, Waited;
    NDIS_STATUS Status;

    Cmd = ExAllocatePoolWithTag(NonPagedPool, SCAN_CMD_SIZE, IWL_TAG);
    if (!Cmd)
        return NDIS_STATUS_RESOURCES;

    Count = IwlBuildScanCommand(Dev, Fw, Cmd);
    if (!Count)
    {
        DPRINT1("IWL7000: no valid 2.4 GHz channel to scan\n");
        ExFreePoolWithTag(Cmd, IWL_TAG);
        return NDIS_STATUS_FAILURE;
    }

    Dev->ScanStatus = 0;
    Status = IwlSendCommand(Dev, IWL_CMD_SCAN_OFFLOAD_REQUEST, Cmd, SCAN_CMD_SIZE, NULL, 0, NULL, 0, NULL);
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

/* SCAN_OFFLOAD_COMPLETE: struct iwl_periodic_scan_complete, status at byte 2 of the payload */
VOID
IwlScanHandleNotification(IWL_DEVICE *Dev, const UCHAR *Packet, ULONG Length)
{
    if (Packet[4] != IWL_NTFY_SCAN_OFFLOAD_COMPLETE || Packet[5] != 0 || Length < 8 + 4)
        return;

    DPRINT1("IWL7000: scan complete, status %u, EBS status %u\n", Packet[8 + 2], Packet[8 + 3]);
    InterlockedExchange(&Dev->ScanStatus, Packet[8 + 2]);
}
