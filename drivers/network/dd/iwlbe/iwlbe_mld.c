/*
 * PROJECT:     LiberNT Intel Wi-Fi 7 BE201 miniport
 * LICENSE:     GPL-2.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     What is said to the running firmware, in the versions its c107 file has, as the Linux iwlmld driver
 *              does (mld/ and fw/api/). iwl7000's code scans and connects by calling the functions of its own Tx,
 *              station and MAC files; this file has them for the BE201, and turns the BE201's messages into the
 *              ones iwl7000's code knows.
 * COPYRIGHT:   Copyright 2026 LiberNT
 *              Parts copyright Intel, see COPYING.iwlwifi
 */

#include "iwlbe.h"

#define GROUP_LONG              1
#define GROUP_SYSTEM            2
#define GROUP_MAC_CONF          3
#define GROUP_PHY_OPS           4
#define GROUP_DATA_PATH         5
#define GROUP_REGULATORY        0xC

#define CMD_PHY_CONTEXT         IWL_WIDE_ID(GROUP_LONG, 0x08)
#define CMD_SCAN_CONFIG         IWL_WIDE_ID(GROUP_LONG, 0x0C)
#define CMD_SCAN_REQUEST        IWL_WIDE_ID(GROUP_LONG, 0x0D)
#define CMD_FLUSH               IWL_WIDE_ID(GROUP_LONG, 0x1E)
#define CMD_PHY_CONFIG          IWL_WIDE_ID(GROUP_LONG, 0x6A)
#define CMD_DEVICE_POWER        IWL_WIDE_ID(GROUP_LONG, 0x77)
#define CMD_TX_ANTENNAS         IWL_WIDE_ID(GROUP_LONG, 0x98)
#define CMD_BT_CONFIG           IWL_WIDE_ID(GROUP_LONG, 0x9B)
#define CMD_MAC_POWER           IWL_WIDE_ID(GROUP_LONG, 0xA9)
#define CMD_COUNTRY             IWL_WIDE_ID(GROUP_LONG, 0xC8)
#define CMD_SOC_CONFIG          IWL_WIDE_ID(GROUP_SYSTEM, 0x01)
#define CMD_INIT_CONFIG         IWL_WIDE_ID(GROUP_SYSTEM, 0x03)
#define CMD_SESSION_PROTECTION  IWL_WIDE_ID(GROUP_MAC_CONF, 0x05)
#define CMD_MAC_CONFIG          IWL_WIDE_ID(GROUP_MAC_CONF, 0x08)
#define CMD_LINK_CONFIG         IWL_WIDE_ID(GROUP_MAC_CONF, 0x09)
#define CMD_STATION_CONFIG      IWL_WIDE_ID(GROUP_MAC_CONF, 0x0A)
#define CMD_STATION_REMOVE      IWL_WIDE_ID(GROUP_MAC_CONF, 0x0C)
#define CMD_TEMP_THRESHOLDS     IWL_WIDE_ID(GROUP_PHY_OPS, 0x04)
#define CMD_RATE_CONFIG         IWL_WIDE_ID(GROUP_DATA_PATH, 0x0F)
#define CMD_QUEUE_CONFIG        IWL_WIDE_ID(GROUP_DATA_PATH, 0x17)
#define CMD_KEY                 IWL_WIDE_ID(GROUP_DATA_PATH, 0x18)
#define CMD_NVM_INFO            IWL_WIDE_ID(GROUP_REGULATORY, 0x02)

#define NTFY_ALIVE              0x01
#define NTFY_INIT_COMPLETE      0x04
#define NTFY_SCAN_COMPLETE      0x0F
#define NTFY_TX_RESPONSE        0x1C
#define NTFY_FRAME              0xC1
#define NTFY_BLOCK_ACK          0xC5
#define NTFY_COUNTRY            0xC9
#define NTFY_MISSED_BEACONS     IWL_WIDE_ID(GROUP_MAC_CONF, 0xF6)
#define NTFY_SESSION            IWL_WIDE_ID(GROUP_MAC_CONF, 0xFB)
#define NTFY_PNVM_COMPLETE      IWL_WIDE_ID(GROUP_REGULATORY, 0xFE)

/* What iwl7000's code sends itself, and the messages it expects (iwl7000_scan.c, iwl7000_mlme.c) */
#define OLD_SCAN_REQUEST        0x0D
#define OLD_TIME_EVENT          0x29
#define OLD_SCAN_COMPLETE       0x6D
#define OLD_SCAN_SIZE           1688
#define OLD_SCAN_FLAGS          12
#define OLD_SCAN_PASSIVE        0x0008
#define OLD_SCAN_PRE_CONNECT    0x0010
#define OLD_SCAN_COUNT          49
#define OLD_SCAN_CHANNELS       52
#define OLD_SCAN_PROBE          480
#define OLD_SCAN_DIRECT         1008
#define OLD_SCAN_DIRECT_SIZE    (20 * 34)
C_ASSERT(OLD_SCAN_DIRECT + OLD_SCAN_DIRECT_SIZE == OLD_SCAN_SIZE);

#define ACTION_ADD              1
#define ACTION_MODIFY           2
#define ACTION_REMOVE           3
#define NO_PHY                  0xFFFFFFFF

#define MAC_SIZE                56      /* struct iwl_mac_config_cmd */
#define MAC_TYPE_BSS_STATION    5
#define MAC_ACCEPT_GROUP        0x04
#define MAC_ACCEPT_BEACON       0x08
#define MAC_COEX_HIGH_PRIORITY  0x20

#define LINK_SIZE               208     /* struct iwl_link_config_cmd */
#define LINK_ACTIVE             0x01
#define LINK_RATES              0x02
#define LINK_HE                 0x20
#define LINK_EHT                0x80
#define LINK_ALL                0xFF
#define LINK_PROTECT_11G        0x01

#define STATION_SIZE            112     /* struct iwl_sta_cfg_cmd */
#define RATE_CONFIG_SIZE        44      /* struct iwl_tlc_config_cmd */
#define RATE_CONFIG_RATES       14
#define KEY_SIZE                80      /* struct iwl_sec_key_cmd */
#define KEY_CCMP                0x02
#define KEY_NO_TX               0x08
#define KEY_GROUP               0x40
#define QUEUE_SIZE              36      /* struct iwl_scd_queue_cfg_cmd */
#define QUEUE_REMOVE            1
#define FLUSH_RESPONSE_SIZE     132     /* struct iwl_tx_path_flush_cmd_rsp */

#define SCAN_SIZE               1948    /* struct iwl_scan_req_umac_v18 */
#define SCAN_GENERAL            8
#define SCAN_CHANNELS           44
#define SCAN_MAX_CHANNELS       68
#define SCAN_PERIODS            592
#define SCAN_PROBE              604
#define SCAN_DIRECT             (SCAN_PROBE + 536)
#define SCAN_FLAG_PASS_ALL      0x0002
#define SCAN_FLAG_ALL_RX_CHAINS 0x0040
#define SCAN_FLAG_ADAPTIVE      0x0080
#define SCAN_FLAG_PASSIVE       0x0800

#define RX_DESCRIPTOR           64      /* struct iwl_rx_mpdu_desc */
#define RX_PADDED               0x20
#define RX_SECURITY             0x0700
#define RX_REPLAY               0x0080

#define TID_DATA                0
#define TID_MANAGEMENT          15

#define FC1_TO_FROM_DS          0x03
#define FC1_RETRY               0x08
#define FC1_PROTECTED           0x40
#define FC1_ORDER               0x80

#define COUNTRY_CURRENT         0x10
#define COUNTRY_FROM_WIFI       5
#define COUNTRY_UNKNOWN         0x5A5A  /* "ZZ" */

const UCHAR IwlEapolSnap[8] = { 0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00, 0x88, 0x8E };

/* The legacy rates in units of 500 kbps, in the order of the rate configuration: four CCK rates, then OFDM */
static const UCHAR IwlBeRates[] = { 2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96, 108 };
#define RATES_CCK               0x00F
#define RATES_OFDM_SHIFT        4

static
NDIS_STATUS
IwlBeSend(IWLBE_DEVICE *Dev, ULONG Id, const VOID *Command, ULONG Length)
{
    return IwlBeCommand(Dev, Id, Command, Length, NULL, 0, NULL);
}

static
ULONG
IwlBeRateMask(const UCHAR *Ies, ULONG Length, BOOLEAN Is5Ghz, UCHAR Required)
{
    ULONG Mask = 0, i, Rate;

    for (; Length >= 2 && Length - 2 >= Ies[1]; Length -= 2 + Ies[1], Ies += 2 + Ies[1])
    {
        if (Ies[0] != 1 && Ies[0] != 50)
            continue;
        for (i = 0; i < Ies[1]; i++)
        {
            for (Rate = 0; Rate < RTL_NUMBER_OF(IwlBeRates); Rate++)
            {
                if (IwlBeRates[Rate] == (Ies[2 + i] & 0x7F) && (Ies[2 + i] & Required) == Required)
                    Mask |= 1 << Rate;
            }
        }
    }
    return Is5Ghz ? Mask & ~RATES_CCK : Mask;
}

ULONG
IwlLegacyRateMask(const UCHAR *Ies, ULONG Length, BOOLEAN Is5Ghz)
{
    return IwlBeRateMask(Ies, Length, Is5Ghz, 0);
}

/* The rate configuration takes the place of iwl7000's rate table: the firmware chooses among the rates itself */
ULONG
IwlBuildLqCmd(PUCHAR Cmd, UCHAR StaId, ULONG Mask, LONG Rssi, ULONG ValidAnt)
{
    C_ASSERT(RATE_CONFIG_SIZE <= IWL_LQ_CMD_SIZE);
    UNREFERENCED_PARAMETER(Rssi);
    ASSERT(!(Mask >> RTL_NUMBER_OF(IwlBeRates)));

    if (!Mask)
        return 0;
    RtlZeroMemory(Cmd, RATE_CONFIG_SIZE);
    IwlPut32(Cmd, 1 << StaId);
    Cmd[10] = (UCHAR)ValidAnt;
    IwlPut16(Cmd + RATE_CONFIG_RATES, Mask);
    return RATE_CONFIG_SIZE;
}

ULONG
IwlLqLinkSpeed(const UCHAR *Cmd)
{
    ULONG Mask = IwlGet16(Cmd + RATE_CONFIG_RATES), Rate, Best = 0;

    for (Rate = 0; Rate < RTL_NUMBER_OF(IwlBeRates); Rate++)
    {
        if ((Mask & (1 << Rate)) && IwlBeRates[Rate] > Best)
            Best = IwlBeRates[Rate];
    }
    return Best * 5000;
}

static
NDIS_STATUS
IwlBeSendRates(IWLBE_DEVICE *Dev)
{
    UCHAR Command[IWL_LQ_CMD_SIZE];
    ULONG Size = IwlBuildLqCmd(Command, IWL_AP_STA_ID, Dev->Rates, 0, IwlValidTxAnt(&Dev->Wlan, Dev->Wlan.Fw));

    ASSERT(Size != 0);
    return IwlBeSend(Dev, CMD_RATE_CONFIG, Command, Size);
}

/* iwl_mld_mac_fw_action for a station */
static
NDIS_STATUS
IwlBeSendMac(IWLBE_DEVICE *Dev, ULONG Action)
{
    UCHAR Command[MAC_SIZE] = {0};

    IwlPut32(Command + 4, Action);
    IwlPut32(Command + 8, MAC_TYPE_BSS_STATION);
    RtlCopyMemory(Command + 12, Dev->Wlan.MacAddress, 6);
    IwlPut32(Command + 20, MAC_ACCEPT_GROUP | (Dev->Associated ? 0 : MAC_ACCEPT_BEACON));
    IwlPut32(Command + 32, 1);
    if (Dev->Associated)
    {
        Command[36] = 1;
        IwlPut16(Command + 40, Dev->Assoc.Aid);
        if (!Dev->Authorized)
            IwlPut16(Command + 44, MAC_COEX_HIGH_PRIORITY);
    }
    return IwlBeSend(Dev, CMD_MAC_CONFIG, Command, sizeof(Command));
}

/* iwl_mld_add_link_to_fw and iwl_mld_change_link_in_fw */
static
NDIS_STATUS
IwlBeSendLink(IWLBE_DEVICE *Dev, ULONG Action, ULONG Changes)
{
    UCHAR Command[LINK_SIZE] = {0};
    ULONG Cck = Dev->BasicRates & RATES_CCK, Ofdm = Dev->BasicRates >> RATES_OFDM_SHIFT, Category;

    IwlPut32(Command, Action);
    IwlPut32(Command + 12, NO_PHY);
    RtlCopyMemory(Command + 16, Dev->Wlan.MacAddress, 6);
    if (Action == ACTION_MODIFY)
    {
        if (Dev->PhyAdded)
            IwlPut32(Command + 12, 0);
        IwlPut32(Command + 24, Changes);
        IwlPut32(Command + 28, Dev->LinkActive);

        /* iwl_mld_fill_rates: with the mandatory rates below the lowest basic rate */
        IwlPut32(Command + 36, Cck | 0x1 | ((Cck & 0x3) ? 0 : 0x2) | ((Cck & 0x7) ? 0 : 0x4) | ((Cck & 0xF) ? 0 : 0x8));
        IwlPut32(Command + 40, Ofdm | 0x01 | ((Ofdm & 0x07) ? 0 : 0x04) | ((Ofdm & 0x1F) ? 0 : 0x10));
        IwlPut32(Command + 44, !!(Dev->Capability & 0x0020));
        IwlPut32(Command + 48, Dev->Channel > 14 || (Dev->Capability & 0x0400));
        IwlPut32(Command + 52, Dev->CtsProtection ? LINK_PROTECT_11G : 0);
        /* The medium access rules of 802.11 for a network without QoS */
        for (Category = 0; Category < 4; Category++)
        {
            PUCHAR Queue = Command + 60 + Category * 8;

            IwlPut16(Queue, 15);
            IwlPut16(Queue + 2, 1023);
            Queue[4] = 2;
            Queue[5] = (UCHAR)(1 << Category);
        }
        IwlPut32(Command + 136, Dev->Assoc.BeaconInterval);
        IwlPut32(Command + 140, Dev->Assoc.BeaconInterval * Dev->Assoc.DtimPeriod);
    }
    return IwlBeSend(Dev, CMD_LINK_CONFIG, Command, sizeof(Command));
}

/* iwl_mld_send_sta_cmd for the access point */
static
NDIS_STATUS
IwlBeSendStation(IWLBE_DEVICE *Dev, ULONG Aid)
{
    UCHAR Command[STATION_SIZE] = {0};

    IwlPut32(Command, IWL_AP_STA_ID);
    IwlPut32(Command + 4, 1);
    RtlCopyMemory(Command + 8, Dev->Bssid, 6);
    RtlCopyMemory(Command + 16, Dev->Bssid, 6);
    IwlPut32(Command + 28, Aid);
    IwlPut32(Command + 36, !Dev->Authorized);
    return IwlBeSend(Dev, CMD_STATION_CONFIG, Command, sizeof(Command));
}

/* iwl_mld_update_mac_power without power saving, as nothing asks for it yet */
static
NDIS_STATUS
IwlBeSendMacPower(IWLBE_DEVICE *Dev)
{
    UCHAR Command[20] = {0};
    ULONGLONG Microseconds = 3ULL * Dev->Assoc.DtimPeriod * Dev->Assoc.BeaconInterval * 1024;
    ULONG KeepAlive = (ULONG)((Microseconds + 999999) / 1000000);

    IwlPut16(Command + 4, 1);
    IwlPut16(Command + 6, min(max(KeepAlive, 25), 0xFFFF));
    IwlPut32(Command + 8, 100000);
    IwlPut32(Command + 12, 100000);
    return IwlBeSend(Dev, CMD_MAC_POWER, Command, sizeof(Command));
}

/* The last step of a connection, once data may flow */
static
NDIS_STATUS
IwlBeAuthorize(IWLBE_DEVICE *Dev)
{
    NDIS_STATUS Status;

    ASSERT(Dev->Associated);
    Dev->Authorized = TRUE;
    Status = IwlBeSendMac(Dev, ACTION_MODIFY);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlBeSendStation(Dev, Dev->Assoc.Aid);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlBeSendRates(Dev);
    return Status;
}

/* iwl_mld_phy_fw_action for a 20 MHz channel */
NDIS_STATUS
IwlSetPhyContext(IWL_DEVICE *Wlan, ULONG Channel)
{
    IWLBE_DEVICE *Dev = (IWLBE_DEVICE *)Wlan;
    UCHAR Command[32] = {0};
    NDIS_STATUS Status;

    ASSERT(!Dev->LinkActive);
    IwlPut32(Command + 4, Dev->PhyAdded ? ACTION_MODIFY : ACTION_ADD);
    IwlPut32(Command + 8, Channel);
    Command[12] = Channel > 14 ? 0 : 1;
    IwlPut32(Command + 28, 4);
    Status = IwlBeSend(Dev, CMD_PHY_CONTEXT, Command, sizeof(Command));
    if (Status == NDIS_STATUS_SUCCESS)
    {
        Dev->PhyAdded = TRUE;
        Dev->Channel = Channel;
    }
    return Status;
}

/* The link configuration names the PHY context */
NDIS_STATUS
IwlAddBinding(IWL_DEVICE *Wlan)
{
    UNREFERENCED_PARAMETER(Wlan);
    return NDIS_STATUS_SUCCESS;
}

/* What the access point's beacon said, for the commands about it */
static
VOID
IwlBeLearnBss(IWLBE_DEVICE *Dev, const UCHAR *Bssid)
{
    IWL_DEVICE *Wlan = &Dev->Wlan;
    BOOLEAN Is5Ghz = Dev->Channel > 14;
    const UCHAR *Ies;
    ULONG i, Length;

    RtlCopyMemory(Dev->Bssid, Bssid, 6);
    RtlZeroMemory(&Dev->Assoc, sizeof(Dev->Assoc));
    Dev->Rates = 0;
    Dev->BasicRates = 0;
    Dev->Capability = 0;
    Dev->CtsProtection = FALSE;

    NdisAcquireSpinLock(&Wlan->Lock);
    for (i = 0; i < Wlan->BssCount; i++)
    {
        if (!RtlEqualMemory(Wlan->Bss[i].Bssid, Bssid, 6))
            continue;
        Ies = Wlan->Bss[i].Ies;
        Length = Wlan->Bss[i].IeLength;
        Dev->Rates = IwlBeRateMask(Ies, Length, Is5Ghz, 0);
        Dev->BasicRates = IwlBeRateMask(Ies, Length, Is5Ghz, 0x80);
        Dev->Capability = Wlan->Bss[i].Capability;
        Dev->Assoc.BeaconInterval = Wlan->Bss[i].BeaconPeriod;
        for (; Length >= 2 && Length - 2 >= Ies[1]; Length -= 2 + Ies[1], Ies += 2 + Ies[1])
        {
            /* The ERP element's use-protection bit */
            if (Ies[0] == 42 && Ies[1] >= 1 && !Is5Ghz)
                Dev->CtsProtection = !!(Ies[2] & 0x02);
        }
        break;
    }
    NdisReleaseSpinLock(&Wlan->Lock);

    /* Another scan can have pushed it out of the list: the rates every access point of the band has */
    if (!Dev->Rates)
        Dev->Rates = Is5Ghz ? 0x150 : 0x15F;
}

/*
 * iwl7000's three uses: a Bssid gets the link ready for an access point, Assoc marks it as associated, and neither
 * takes the link down again.
 */
NDIS_STATUS
IwlSetMacContext(IWL_DEVICE *Wlan, const UCHAR *Bssid, const IWL_MAC_ASSOC *Assoc)
{
    IWLBE_DEVICE *Dev = (IWLBE_DEVICE *)Wlan;
    NDIS_STATUS Status = NDIS_STATUS_SUCCESS;

    if (!Bssid)
    {
        Dev->Associated = FALSE;
        Dev->Authorized = FALSE;
        if (Dev->LinkActive)
        {
            Dev->LinkActive = FALSE;
            Status = IwlBeSendLink(Dev, ACTION_MODIFY, LINK_ACTIVE);
        }
        return Status == NDIS_STATUS_SUCCESS ? IwlBeSendMac(Dev, ACTION_MODIFY) : Status;
    }

    if (!Assoc)
    {
        ASSERT(!Dev->LinkActive);
        ASSERT(!Dev->Associated);
        IwlBeLearnBss(Dev, Bssid);
        Status = IwlBeSendLink(Dev, ACTION_MODIFY, LINK_RATES);
        if (Status != NDIS_STATUS_SUCCESS)
            return Status;
        Dev->LinkActive = TRUE;
        return IwlBeSendLink(Dev, ACTION_MODIFY, LINK_ACTIVE);
    }

    ASSERT(Dev->LinkActive);
    ASSERT(Dev->StationAdded);
    ASSERT(RtlEqualMemory(Dev->Bssid, Bssid, 6));
    Dev->Assoc = *Assoc;
    Dev->Associated = TRUE;
    Status = IwlBeSendMac(Dev, ACTION_MODIFY);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlBeSendLink(Dev, ACTION_MODIFY, LINK_ALL & ~(LINK_ACTIVE | LINK_HE | LINK_EHT));
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlBeSendMacPower(Dev);
    if (Status == NDIS_STATUS_SUCCESS && Wlan->AuthAlgorithm == DOT11_AUTH_ALGO_80211_OPEN)
        Status = IwlBeAuthorize(Dev);
    return Status;
}

/* iwl_txq_dyn_alloc: the firmware chooses the queue's number and where it starts */
static
NDIS_STATUS
IwlBeOpenQueue(IWLBE_DEVICE *Dev, IWLBE_QUEUE_USE Use)
{
    IWLBE_QUEUE *Queue = &Dev->Queues[Use];
    UCHAR Command[QUEUE_SIZE] = {0}, Response[8];
    ULONG Length;
    NDIS_STATUS Status;

    C_ASSERT(IWLBE_TX_RING == 1 << (5 + 3));
    ASSERT(!Queue->Known);
    IwlPut32(Command + 4, 1 << IWL_AP_STA_ID);
    Command[8] = Use == IwlBeQueueManagement ? TID_MANAGEMENT : TID_DATA;
    IwlPut32(Command + 16, 5);
    IwlPut32(Command + 20, (ULONG)Queue->ByteCountsAddress);
    IwlPut32(Command + 24, (ULONG)(Queue->ByteCountsAddress >> 32));
    IwlPut32(Command + 28, (ULONG)Queue->RingAddress);
    IwlPut32(Command + 32, (ULONG)(Queue->RingAddress >> 32));
    Status = IwlBeCommand(Dev, CMD_QUEUE_CONFIG, Command, sizeof(Command), Response, sizeof(Response), &Length);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;
    if (Length != sizeof(Response) || !IwlGet16(Response) || IwlGet16(Response) >= 512)
    {
        DPRINT1("IWLBE: the firmware gave no queue\n");
        return NDIS_STATUS_FAILURE;
    }

    NdisAcquireSpinLock(&Dev->TxLock);
    Queue->Id = IwlGet16(Response);
    Queue->WritePtr = IwlGet16(Response + 4);
    Queue->ReadPtr = Queue->WritePtr;
    Queue->Known = TRUE;
    Queue->Open = TRUE;
    NdisReleaseSpinLock(&Dev->TxLock);
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
IwlBeRemoveKey(IWLBE_DEVICE *Dev, ULONG Bit)
{
    UCHAR Command[KEY_SIZE] = {0};

    IwlPut32(Command, ACTION_REMOVE);
    IwlPut32(Command + 4, 1 << IWL_AP_STA_ID);
    IwlPut32(Command + 8, Bit & 3);
    IwlPut32(Command + 12, KEY_CCMP | (Bit < 4 ? KEY_GROUP | KEY_NO_TX : 0));
    Dev->Keys &= ~(1UL << Bit);
    return IwlBeSend(Dev, CMD_KEY, Command, sizeof(Command));
}

/*
 * iwl_mld_remove_sta: no frame is added from here on, those in flight are dropped, then what they used is removed.
 * Also for a station that was only partly set up.
 */
NDIS_STATUS
IwlRemoveApSta(IWL_DEVICE *Wlan)
{
    IWLBE_DEVICE *Dev = (IWLBE_DEVICE *)Wlan;
    UCHAR Command[QUEUE_SIZE] = {0}, Response[FLUSH_RESPONSE_SIZE];
    ULONG Length, Bit, i;

    if (!Dev->StationAdded)
        return NDIS_STATUS_SUCCESS;

    NdisAcquireSpinLock(&Dev->TxLock);
    for (i = 0; i < IwlBeQueues; i++)
        Dev->Queues[i].Open = FALSE;
    NdisReleaseSpinLock(&Dev->TxLock);

    IwlPut32(Command, IWL_AP_STA_ID);
    IwlPut16(Command + 4, 0xFFFF);
    if (IwlBeCommand(Dev, CMD_FLUSH, Command, 8, Response, sizeof(Response), &Length) == NDIS_STATUS_SUCCESS &&
        Length == sizeof(Response))
    {
        for (i = 0; i < IwlGet16(Response + 2) && i < 16; i++)
            IwlBeReclaim(Dev, IwlGet16(Response + 4 + i * 8 + 2), IwlGet16(Response + 4 + i * 8 + 6));
    }

    for (i = 0; i < IwlBeQueues; i++)
    {
        if (!Dev->Queues[i].Known)
            continue;
        RtlZeroMemory(Command, sizeof(Command));
        IwlPut32(Command, QUEUE_REMOVE);
        IwlPut32(Command + 4, 1 << IWL_AP_STA_ID);
        IwlPut32(Command + 8, i == IwlBeQueueManagement ? TID_MANAGEMENT : TID_DATA);
        IwlBeSend(Dev, CMD_QUEUE_CONFIG, Command, sizeof(Command));
        NdisAcquireSpinLock(&Dev->TxLock);
        Dev->Queues[i].Known = FALSE;
        NdisReleaseSpinLock(&Dev->TxLock);
    }
    for (Bit = 0; Bit < 8; Bit++)
    {
        if (Dev->Keys & (1UL << Bit))
            IwlBeRemoveKey(Dev, Bit);
    }
    ASSERT(!Dev->Keys);

    Dev->StationAdded = FALSE;
    IwlPut32(Command, IWL_AP_STA_ID);
    return IwlBeSend(Dev, CMD_STATION_REMOVE, Command, 4);
}

/* The station of the access point with its rates and queues, or the update once it gave us an association id */
NDIS_STATUS
IwlSetApSta(IWL_DEVICE *Wlan, const UCHAR *Bssid, ULONG Aid, BOOLEAN Update)
{
    IWLBE_DEVICE *Dev = (IWLBE_DEVICE *)Wlan;
    NDIS_STATUS Status;

    ASSERT(Dev->StationAdded == Update);
    ASSERT(RtlEqualMemory(Dev->Bssid, Bssid, 6));

    Status = IwlBeSendStation(Dev, Aid);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;
    Dev->StationAdded = TRUE;
    Status = IwlBeSendRates(Dev);
    if (Update)
        return Status;

    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlBeOpenQueue(Dev, IwlBeQueueManagement);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlBeOpenQueue(Dev, IwlBeQueueData);
    /* iwl7000's code removes only a station that was added completely */
    if (Status != NDIS_STATUS_SUCCESS)
        IwlRemoveApSta(Wlan);
    return Status;
}

/* iwl_mld_add_key. A new key with the number of an old one takes its place. */
NDIS_STATUS
IwlSetStaKey(IWL_DEVICE *Wlan, const IWL_KEY_REQUEST *Key)
{
    IWLBE_DEVICE *Dev = (IWLBE_DEVICE *)Wlan;
    ULONG Bit = (Key->KeyId & 3) + (Key->Group ? 0 : 4);
    UCHAR Command[KEY_SIZE] = {0};
    NDIS_STATUS Status;

    if (Key->KeyId > 3 || !Dev->StationAdded || !Dev->Associated)
        return NDIS_STATUS_INVALID_DATA;
    if (Dev->Keys & (1UL << Bit))
    {
        Status = IwlBeRemoveKey(Dev, Bit);
        if (Status != NDIS_STATUS_SUCCESS)
            return Status;
    }

    IwlPut32(Command, ACTION_ADD);
    IwlPut32(Command + 4, 1 << IWL_AP_STA_ID);
    IwlPut32(Command + 8, Key->KeyId);
    IwlPut32(Command + 12, KEY_CCMP | (Key->Group ? KEY_GROUP | KEY_NO_TX : 0));
    RtlCopyMemory(Command + 16, Key->Key, sizeof(Key->Key));
    Status = IwlBeSend(Dev, CMD_KEY, Command, sizeof(Command));
    RtlSecureZeroMemory(Command, sizeof(Command));
    RtlSecureZeroMemory(Dev->CommandBuffer, IWLBE_COMMAND_HEADER + KEY_SIZE);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    Dev->Keys |= 1UL << Bit;
    return Key->Group || Dev->Authorized ? NDIS_STATUS_SUCCESS : IwlBeAuthorize(Dev);
}

/* iwl_mld_fill_tx_cmd. The firmware chooses the rate, and adds the CCMP header itself. */
NDIS_STATUS
IwlTxFrame(IWL_DEVICE *Wlan, const UCHAR *Frame, ULONG Length, UCHAR StaId, BOOLEAN Is5Ghz, BOOLEAN Protect, BOOLEAN StaRate)
{
    IWLBE_DEVICE *Dev = (IWLBE_DEVICE *)Wlan;
    BOOLEAN Data;
    ULONG Flags = 0;

    ASSERT(StaId == IWL_AP_STA_ID);
    UNREFERENCED_PARAMETER(StaId);
    UNREFERENCED_PARAMETER(Is5Ghz);
    UNREFERENCED_PARAMETER(StaRate);

    if (Length <= IWL_HDR_SIZE_NONQOS)
        return NDIS_STATUS_INVALID_DATA;
    if (Protect && !Wlan->PairwiseKey)
        return NDIS_STATUS_INVALID_STATE;

    Data = (Frame[0] & 0x0C) == 0x08;
    if (!Protect)
        Flags |= IWLBE_TX_NO_ENCRYPTION;
    if (!Data || !Dev->Authorized)
        Flags |= IWLBE_TX_HIGH_PRIORITY;
    return IwlBeQueueFrame(Dev, Data ? IwlBeQueueData : IwlBeQueueManagement, Frame, Length, Flags);
}

/* iwl_mld_update_mcc: asks which channels may be used, which the firmware's own rules decide */
static
NDIS_STATUS
IwlBeSendCountry(IWLBE_DEVICE *Dev, ULONG Country, ULONG Source)
{
    UCHAR Command[28] = {0}, Response[24 + 4 * 128];
    ULONG Length, Count, i;
    NDIS_STATUS Status;

    IwlPut16(Command, Country);
    Command[2] = (UCHAR)Source;
    Status = IwlBeCommand(Dev, CMD_COUNTRY, Command, sizeof(Command), Response, sizeof(Response), &Length);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    Count = Length >= 24 ? IwlGet32(Response + 20) : 0;
    if (Count < IWL_NVM_NUM_CHANNELS_EXT || Count > 128 || Length != 24 + 4 * Count || !IwlGet16(Response + 4))
    {
        DPRINT1("IWLBE: the answer about the country has %lu bytes\n", Length);
        return NDIS_STATUS_FAILURE;
    }
    Dev->Wlan.Mcc = (USHORT)IwlGet16(Response + 4);
    for (i = 0; i < IWL_NVM_NUM_CHANNELS_EXT; i++)
        Dev->Wlan.ChannelFlags[i] = (USHORT)IwlGet32(Response + 24 + 4 * i);
    return NDIS_STATUS_SUCCESS;
}

/* iwl_mld_scan_build_cmd, from the request iwl7000's code makes for its newest cards */
static
NDIS_STATUS
IwlBeSendScan(IWLBE_DEVICE *Dev, const UCHAR *Old)
{
    ULONG OldFlags = IwlGet16(Old + OLD_SCAN_FLAGS), Count = Old[OLD_SCAN_COUNT], i;
    ULONG Flags = SCAN_FLAG_PASS_ALL | SCAN_FLAG_ADAPTIVE;
    PUCHAR Command, General, Channels;
    NDIS_STATUS Status;

    C_ASSERT(SCAN_SIZE + IWLBE_COMMAND_HEADER <= IWLBE_COMMAND_BUFFER);
    ASSERT(Count <= SCAN_MAX_CHANNELS);

    Command = ExAllocatePoolWithTag(NonPagedPoolNx, SCAN_SIZE, IWLBE_TAG);
    if (!Command)
        return NDIS_STATUS_RESOURCES;
    RtlZeroMemory(Command, SCAN_SIZE);
    if (OldFlags & OLD_SCAN_PASSIVE)
        Flags |= SCAN_FLAG_PASSIVE;
    if (OldFlags & OLD_SCAN_PRE_CONNECT)
        Flags |= SCAN_FLAG_ALL_RX_CHAINS;

    IwlPut32(Command + 4, 6);
    General = Command + SCAN_GENERAL;
    IwlPut16(General, Flags);
    General[3] = Dev->Associated ? 0 : 0xFF;
    General[4] = General[5] = 10;
    General[6] = 2;
    General[7] = 8;
    General[8] = 10;
    IwlPut16(General + 10, (OldFlags & OLD_SCAN_PRE_CONNECT) ? 100 : 300);
    if (Dev->Associated)
    {
        IwlPut32(General + 12, 120);
        IwlPut32(General + 20, 30);
    }
    IwlPut32(General + 28, 6);
    General[32] = General[33] = 110;

    Channels = Command + SCAN_CHANNELS;
    Channels[0] = 0x20;
    Channels[1] = (UCHAR)Count;
    Channels[2] = 10;
    Channels[3] = 2;
    for (i = 0; i < Count; i++)
    {
        const UCHAR *From = Old + OLD_SCAN_CHANNELS + i * 8;
        PUCHAR To = Channels + 4 + i * 8;

        IwlPut32(To, IwlGet32(From) | (From[4] > 14 ? 0 : 1UL << 30));
        To[4] = From[4];
        To[6] = 1;
    }
    Command[SCAN_PERIODS + 2] = 1;

    /* The same probe request, but with room for a third band between its two bands and the part common to all */
    RtlCopyMemory(Command + SCAN_PROBE, Old + OLD_SCAN_PROBE, 12);
    RtlCopyMemory(Command + SCAN_PROBE + 16, Old + OLD_SCAN_PROBE + 12, OLD_SCAN_DIRECT - OLD_SCAN_PROBE - 12);
    RtlCopyMemory(Command + SCAN_DIRECT, Old + OLD_SCAN_DIRECT, OLD_SCAN_DIRECT_SIZE);

    Status = IwlBeSend(Dev, CMD_SCAN_REQUEST, Command, SCAN_SIZE);
    ExFreePoolWithTag(Command, IWLBE_TAG);
    return Status;
}

/* iwl_mld_schedule_session_protection and iwl_mld_cancel_session_protection, for iwl7000's time events */
static
NDIS_STATUS
IwlBeSendSession(IWLBE_DEVICE *Dev, const UCHAR *Old, PVOID Response, ULONG ResponseMax, PULONG ResponseLength)
{
    ULONG Action = IwlGet32(Old + 4);
    UCHAR Command[24] = {0}, Answer[12] = {0};
    NDIS_STATUS Status;

    ASSERT(Action == ACTION_ADD || Action == ACTION_REMOVE);
    IwlPut32(Command + 4, Action);
    if (Action == ACTION_ADD)
    {
        /* Before the command, as its start can be reported before its answer */
        IwlPut32(Answer + 8, (ULONG)InterlockedIncrement(&Dev->SessionId));
        IwlPut32(Command + 12, IwlGet32(Old + 28));
    }
    Status = IwlBeSend(Dev, CMD_SESSION_PROTECTION, Command, sizeof(Command));
    if (Status == NDIS_STATUS_SUCCESS && ResponseLength)
    {
        ASSERT(ResponseMax >= sizeof(Answer));
        UNREFERENCED_PARAMETER(ResponseMax);
        RtlCopyMemory(Response, Answer, sizeof(Answer));
        *ResponseLength = sizeof(Answer);
    }
    return Status;
}

NDIS_STATUS
IwlSendCommand(IWL_DEVICE *Wlan, ULONG CmdId, const VOID *Data, ULONG Length, const VOID *Data2, ULONG Length2,
               PVOID Response, ULONG ResponseMax, PULONG ResponseLength)
{
    IWLBE_DEVICE *Dev = (IWLBE_DEVICE *)Wlan;
    ULONG Country;

    ASSERT(!Data2 && !Length2);
    UNREFERENCED_PARAMETER(Data2);
    UNREFERENCED_PARAMETER(Length2);

    switch (CmdId)
    {
        case OLD_SCAN_REQUEST:
            ASSERT(Length == OLD_SCAN_SIZE);
            /* The channels of this scan are chosen already, so a new country counts from the next one */
            Country = (ULONG)InterlockedExchange(&Dev->NewCountry, 0);
            if (Country && !(Dev->Associated && (Country >> 16) == COUNTRY_FROM_WIFI))
                IwlBeSendCountry(Dev, Country & 0xFFFF, Country >> 16);
            return IwlBeSendScan(Dev, Data);
        case OLD_TIME_EVENT:
            ASSERT(Length >= 32);
            return IwlBeSendSession(Dev, Data, Response, ResponseMax, ResponseLength);
        case IWL_LQ_CMD:
            ASSERT(Length == RATE_CONFIG_SIZE);
            return IwlBeSend(Dev, CMD_RATE_CONFIG, Data, Length);
    }
    ASSERT(FALSE);
    return NDIS_STATUS_NOT_SUPPORTED;
}

/* iwl_mld_load_fw's configuration and iwl_mld_add_vif: everything before the first scan */
NDIS_STATUS
IwlBeConfigure(IWLBE_DEVICE *Dev, const IWLBE_FIRMWARE *Firmware)
{
    IWL_DEVICE *Wlan = &Dev->Wlan;
    UCHAR Command[28] = {0}, Info[IWLBE_RESPONSE_MAX];
    ULONG Length, Count, TxAntennas, RxAntennas, i;
    NDIS_STATUS Status;

    PAGED_CODE();

    Dev->Step = "calibrating the radio";
    IwlPut32(Command, 4);
    Status = IwlBeSend(Dev, CMD_INIT_CONFIG, Command, 4);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    /* With all antennas the file allows, as the card's own are asked for later */
    IwlPut32(Command, Firmware->PhyConfig);
    IwlPut32(Command + 4, Firmware->Calibrations[0]);
    IwlPut32(Command + 8, Firmware->Calibrations[1]);
    Status = IwlBeSend(Dev, CMD_PHY_CONFIG, Command, 28);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;
    if (!IwlBeWaitFlag(Dev, &Wlan->InitComplete, 2000))
        return NDIS_STATUS_FAILURE;

    Dev->Step = "reading the radio's abilities";
    RtlZeroMemory(Command, sizeof(Command));
    Status = IwlBeCommand(Dev, CMD_NVM_INFO, Command, 4, Info, sizeof(Info), &Length);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;
    Count = Length >= 28 ? IwlGet32(Info + 24) : 0;
    if (Count < IWL_NVM_NUM_CHANNELS_EXT || Count > (Length - 28) / 4)
        return NDIS_STATUS_FAILURE;
    Wlan->NvmValidTxAnt = IwlGet32(Info + 12) & 0xF;
    Wlan->NvmValidRxAnt = IwlGet32(Info + 16) & 0xF;
    Wlan->LarDisabled = !IwlGet32(Info + 20);
    for (i = 0; i < IWL_NVM_NUM_CHANNELS_EXT; i++)
        Wlan->ChannelFlags[i] = (USHORT)IwlGet32(Info + 28 + 4 * i);

    Wlan->Fw->PhyConfig = Firmware->PhyConfig;
    Wlan->Fw->Capa[0] = 1 << IWL_UCODE_TLV_CAPA_UMAC_SCAN | 1 << IWL_UCODE_TLV_CAPA_DS_PARAM_SET_IE_SUPPORT;
    TxAntennas = IwlValidTxAnt(Wlan, Wlan->Fw);
    RxAntennas = IwlValidChains((Firmware->PhyConfig >> IWL_FW_PHY_CFG_RX_CHAIN_POS) & 0xF, Wlan->NvmValidRxAnt);
    if (!TxAntennas || TxAntennas > 3 || !RxAntennas)
        return NDIS_STATUS_FAILURE;

    Dev->Step = "setting the radio up";
    IwlPut32(Command, TxAntennas);
    Status = IwlBeSend(Dev, CMD_TX_ANTENNAS, Command, 4);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    /* The usual sharing with Bluetooth */
    IwlPut32(Command, 1);
    IwlPut32(Command + 4, 0x11);
    Status = IwlBeSend(Dev, CMD_BT_CONFIG, Command, 8);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    /* cfg/bz.c: a clock that starts fast, in 12000 microseconds, and 2500 microseconds of latency for the host */
    IwlPut32(Command, 0x0A);
    IwlPut32(Command + 4, 12000);
    Status = IwlBeSend(Dev, CMD_SOC_CONFIG, Command, 8);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    RtlZeroMemory(Command, sizeof(Command));
    Status = IwlBeSend(Dev, CMD_TEMP_THRESHOLDS, Command, 20);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    IwlPut32(Command + 4, TxAntennas);
    IwlPut32(Command + 8, RxAntennas);
    Status = IwlBeSend(Dev, CMD_SCAN_CONFIG, Command, 12);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    /* The device may save power */
    IwlPut32(Command, 1);
    Status = IwlBeSend(Dev, CMD_DEVICE_POWER, Command, 4);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    if (!Wlan->LarDisabled)
    {
        Dev->Step = "asking which channels are allowed";
        Status = IwlBeSendCountry(Dev, COUNTRY_UNKNOWN, COUNTRY_CURRENT);
        if (Status != NDIS_STATUS_SUCCESS)
            return Status;
    }

    Dev->Step = "adding the station";
    Status = IwlBeSendMac(Dev, ACTION_ADD);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlBeSendLink(Dev, ACTION_ADD, 0);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlBeSendMacPower(Dev);
    return Status;
}

/* Makes iwl7000's code end the connection: what it gets is a deauthentication frame of the access point */
static
VOID
IwlBeLoseConnection(IWLBE_DEVICE *Dev)
{
    UCHAR Packet[8 + 4 + 26 + 4] = {0};
    PUCHAR Frame = Packet + 12;

    if (Dev->Wlan.MlmeState != IWL_MLME_CONNECTED)
        return;
    Packet[4] = NTFY_FRAME;
    IwlPut16(Packet + 8, 26);
    Frame[0] = IWL_FC_DEAUTH;
    RtlCopyMemory(Frame + 4, Dev->Wlan.MacAddress, 6);
    RtlCopyMemory(Frame + 10, Dev->Wlan.ConnBssid, 6);
    RtlCopyMemory(Frame + 16, Dev->Wlan.ConnBssid, 6);
    IwlPut16(Frame + 24, 4);
    IwlPut32(Frame + 26, 3);
    IwlScanHandleNotification(&Dev->Wlan, Packet, sizeof(Packet));
}

/* TODO: starting the firmware again. Until then the card is unusable until the device is restarted. */
VOID
IwlBeFail(IWLBE_DEVICE *Dev)
{
    ASSERT(KeGetCurrentIrql() <= DISPATCH_LEVEL);

    if (InterlockedExchange(&Dev->Failed, 1))
        return;
    DPRINT1("IWLBE: the firmware is gone, last command %04lx\n", Dev->LastCommand);
    IwlBeLoseConnection(Dev);
}

/*
 * iwl_mld_rx_mpdu: a frame with the BE201's descriptor becomes one as the 7000 family hands it over. The firmware
 * has taken the CCMP check value off, for which filler is added, and may have padded the header.
 */
static
VOID
IwlBeHandleFrame(IWLBE_DEVICE *Dev, const UCHAR *Descriptor, ULONG Length)
{
    const UCHAR *Frame = Descriptor + RX_DESCRIPTOR;
    ULONG Size, Status, Header, Crypt = 0, Pad = 0, Trailer, Sequence, Total;
    PUCHAR Packet = Dev->RxPacket, Phy = Dev->Wlan.RxPhyInfo;

    if (Length < RX_DESCRIPTOR + IWL_HDR_SIZE_NONQOS)
        return;
    Size = IwlGet16(Descriptor);
    Status = IwlGet32(Descriptor + 12);
    if (Size > Length - RX_DESCRIPTOR || Size < IWL_HDR_SIZE_NONQOS || (Status & RX_REPLAY) || (Frame[0] & 0x0C) == 0x04)
        return;

    Header = IWL_HDR_SIZE_NONQOS;
    if ((Frame[0] & 0x0C) == 0x08)
    {
        if ((Frame[1] & FC1_TO_FROM_DS) == FC1_TO_FROM_DS)
            Header += 6;
        if (Frame[0] & 0x80)
            Header += 2 + ((Frame[1] & FC1_ORDER) ? 4 : 0);
    }
    else if (Frame[1] & FC1_ORDER)
    {
        Header += 4;
    }
    if ((Frame[1] & FC1_PROTECTED) && (Status & RX_SECURITY))
        Crypt = IWL_CCMP_HEADER_LENGTH;
    if (Descriptor[3] & RX_PADDED)
        Pad = 2;
    Trailer = (Descriptor[2] >> 4) * 2;
    if (Size < Header + Crypt + Pad + Trailer)
        return;
    Size -= Pad + Trailer;

    /* A repeated frame, of which our acknowledgement was lost */
    if ((Frame[0] & 0xFC) == IWL_FC_DATA && !(Frame[4] & 1))
    {
        Sequence = IwlGet16(Frame + 22);
        if ((Frame[1] & FC1_RETRY) && Sequence == Dev->RxLastSequence)
            return;
        Dev->RxLastSequence = Sequence;
    }

    IwlPut32(Phy + 4, IwlGet32(Descriptor + 44));
    IwlPut16(Phy + 22, Descriptor[42]);
    Phy[28] = Descriptor[40];
    Phy[29] = Descriptor[41];

    Total = Size + (Crypt ? IWL_CCMP_MIC_LENGTH : 0);
    ASSERT(8 + 4 + Total + 4 <= sizeof(Dev->RxPacket));
    RtlZeroMemory(Packet, 12);
    Packet[4] = NTFY_FRAME;
    IwlPut16(Packet + 8, Total);
    RtlCopyMemory(Packet + 12, Frame, Header + Crypt);
    RtlCopyMemory(Packet + 12 + Header + Crypt, Frame + Header + Crypt + Pad, Size - Header - Crypt);
    RtlZeroMemory(Packet + 12 + Size, Total - Size);
    IwlPut32(Packet + 12 + Total, Status);
    IwlScanHandleNotification(&Dev->Wlan, Packet, 8 + 4 + Total + 4);
}

/* A session protection that started or ended, told as iwl7000's time event */
static
VOID
IwlBeHandleSession(IWLBE_DEVICE *Dev, const UCHAR *Payload)
{
    ULONG Newest = (ULONG)Dev->SessionId;
    BOOLEAN Executed = !!IwlGet32(Payload + 4), Started = Executed && IwlGet32(Payload + 8);
    UCHAR Packet[8 + 24] = {0};

    if (Started)
        Dev->SessionStarted = Newest;
    Packet[4] = IWL_NTFY_TIME_EVENT;
    IwlPut32(Packet + 8 + 8, Executed && Dev->SessionStarted ? Dev->SessionStarted : Newest);
    IwlPut32(Packet + 8 + 16, Started ? 1 : 2);
    IwlPut32(Packet + 8 + 20, 1);
    if (!Started)
        Dev->SessionStarted = 0;
    IwlScanHandleNotification(&Dev->Wlan, Packet, sizeof(Packet));
}

/* One message of the firmware, struct iwl_rx_packet, from the one thread that reads the ring */
VOID
IwlBeHandlePacket(IWLBE_DEVICE *Dev, const UCHAR *Packet, ULONG Length)
{
    const UCHAR *Payload = Packet + 8;
    ULONG Id = IWL_WIDE_ID(Packet[5] == GROUP_LONG ? IWL_LEGACY_GROUP : Packet[5], Packet[4]);
    ULONG Sequence = IwlGet16(Packet + 6), i;
    UCHAR Complete[8 + 4] = {0};

    ASSERT(KeGetCurrentIrql() == DISPATCH_LEVEL);
    ASSERT(Length >= 8);
    Length -= 8;

    /* The answer to the command in flight. A Tx response can have its number, as that has only 5 bits of the queue's. */
    if (!(Sequence & IWL_SEQ_RX_FRAME) && IWL_SEQ_TO_QUEUE(Sequence) == IWL_CMD_QUEUE && Id != NTFY_FRAME &&
        Id != NTFY_TX_RESPONSE && Dev->CommandBusy && !Dev->CommandDone && IWL_SEQ_TO_INDEX(Sequence) == ((Dev->CommandWrite - 1) & 0xFF))
    {
        Dev->ResponseLength = min(Length, sizeof(Dev->Response));
        RtlCopyMemory(Dev->Response, Payload, Dev->ResponseLength);
        InterlockedExchange(&Dev->CommandDone, 1);
        return;
    }

    switch (Id)
    {
        case NTFY_ALIVE:
            if (Length == sizeof(Dev->Alive) && !Dev->AliveSeen)
            {
                RtlCopyMemory(&Dev->Alive, Payload, sizeof(Dev->Alive));
                InterlockedExchange(&Dev->AliveSeen, 1);
            }
            break;
        case NTFY_PNVM_COMPLETE:
            InterlockedExchange(&Dev->PnvmDone, 1);
            break;
        case NTFY_INIT_COMPLETE:
            InterlockedExchange(&Dev->Wlan.InitComplete, 1);
            break;
        case NTFY_SCAN_COMPLETE:
            if (Length < 8)
                break;
            Complete[4] = OLD_SCAN_COMPLETE;
            Complete[8 + 2] = Payload[6];
            IwlScanHandleNotification(&Dev->Wlan, Complete, sizeof(Complete));
            break;
        case NTFY_FRAME:
            IwlBeHandleFrame(Dev, Payload, Length);
            break;
        case NTFY_TX_RESPONSE:
            if (Length == 48 && Payload[0] == 1)
                IwlBeReclaim(Dev, IwlGet16(Payload + 36), IwlGet16(Payload + 44));
            break;
        case NTFY_BLOCK_ACK:
            for (i = 0; Length >= 32 && i < IwlGet16(Payload + 28) && 32 + (i + 1) * 8 <= Length; i++)
                IwlBeReclaim(Dev, IwlGet16(Payload + 32 + i * 8), IwlGet16(Payload + 32 + i * 8 + 2));
            break;
        case NTFY_COUNTRY:
            if (Length >= 3 && IwlGet16(Payload))
                InterlockedExchange(&Dev->NewCountry, IwlGet16(Payload) | Payload[2] << 16);
            break;
        case NTFY_SESSION:
            if (Length >= 16)
                IwlBeHandleSession(Dev, Payload);
            break;
        case NTFY_MISSED_BEACONS:
            if (Length >= 12 && IwlGet32(Payload + 8) >= 19 && IwlGet32(Payload + 4) > 6)
                IwlBeLoseConnection(Dev);
            break;
    }
}
