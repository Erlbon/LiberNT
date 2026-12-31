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
#define CMD_BLOCK_ACK           IWL_WIDE_ID(GROUP_DATA_PATH, 0x16)
#define CMD_QUEUE_CONFIG        IWL_WIDE_ID(GROUP_DATA_PATH, 0x17)
#define CMD_KEY                 IWL_WIDE_ID(GROUP_DATA_PATH, 0x18)
#define CMD_NVM_INFO            IWL_WIDE_ID(GROUP_REGULATORY, 0x02)

#define NTFY_ALIVE              0x01
#define NTFY_INIT_COMPLETE      0x04
#define NTFY_SCAN_COMPLETE      0x0F
#define NTFY_TX_RESPONSE        0x1C
#define NTFY_FRAME              0xC1
#define NTFY_BAR_RELEASE        0xC2
#define NTFY_FRAME_RELEASE      0xC3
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
#define LINK_PROTECT_HT         0x06
#define LINK_QOS_EDCA           0x01
#define LINK_QOS_HT             0x02

#define STATION_SIZE            112     /* struct iwl_sta_cfg_cmd */
#define RATE_CONFIG_SIZE        44      /* struct iwl_tlc_config_cmd */
#define RATE_CONFIG_RATES       14
#define RATE_CONFIG_STREAMS     16      /* three widths of 4 bytes for each number of streams */
#define CODING_STBC             0x01
#define CODING_LDPC             0x02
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
#define RX_GOOD                 0x0003
#define RX_DUPLICATE            0x00400000
#define RX_AMSDU                0x40
#define RX_AMSDU_LAST           0x80
#define RX_SESSIONS             32

#define CHANNEL_40MHZ           0x0200  /* enum iwl_nvm_channel_flags */
#define CHANNEL_80MHZ           0x0400
#define SKU_11N                 0x04    /* enum iwl_nvm_mac_sku_flags */
#define SKU_11AC                0x08
#define SKU_ONE_STREAM          0x20

#define HT_LDPC                 0x0001
#define HT_40MHZ                0x0002
#define HT_SMPS                 0x000C
#define HT_SHORT_GUARD_20       0x0020
#define HT_SHORT_GUARD_40       0x0040
#define HT_TX_STBC              0x0080
#define HT_RX_STBC_1            0x0100
#define HT_RX_STBC              0x0300
#define HT_LONG_AMSDU           0x0800
#define HT_DSSS_40MHZ           0x1000
#define VHT_RX_LDPC             0x00000010
#define VHT_SHORT_GUARD_80      0x00000020
#define VHT_TX_STBC             0x00000080
#define VHT_RX_STBC_1           0x00000100
#define VHT_RX_STBC             0x00000700
#define VHT_BUNDLE_SHIFT        23

#define FC_ACTION               0xD0
#define ACTION_BLOCK_ACK        3       /* the category, with the actions below */
#define ADDBA_REQUEST           0
#define ADDBA_RESPONSE          1
#define DELBA                   2
#define ADDBA_IMMEDIATE         0x0002
#define DELBA_INITIATOR         0x0800
#define STATUS_CODE_DECLINED    37
#define STATUS_CODE_BAD_QOS     38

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

/* The body of the first element with at least Size bytes that starts with these ones, the element's id first */
static
const UCHAR *
IwlBeFindElement(const UCHAR *Ies, ULONG Length, const CHAR *Start, ULONG StartLength, ULONG Size)
{
    ASSERT(Size >= StartLength - 1);

    for (; Length >= 2 && Length - 2 >= Ies[1]; Length -= 2 + Ies[1], Ies += 2 + Ies[1])
    {
        if (Ies[0] == (UCHAR)Start[0] && Ies[1] >= Size && RtlEqualMemory(Ies + 2, Start + 1, StartLength - 1))
            return Ies + 2;
    }
    return NULL;
}
#define FIND_WMM(Ies, Length)       IwlBeFindElement(Ies, Length, "\xDD\x00\x50\xF2\x02\x01", 6, 24)
#define FIND_HT(Ies, Length)        IwlBeFindElement(Ies, Length, "\x2D", 1, 26)
#define FIND_HT_MODE(Ies, Length)   IwlBeFindElement(Ies, Length, "\x3D", 1, 22)
#define FIND_VHT(Ies, Length)       IwlBeFindElement(Ies, Length, "\xBF", 1, 12)
#define FIND_VHT_MODE(Ies, Length)  IwlBeFindElement(Ies, Length, "\xC0", 1, 5)

/* The flags of a channel, in the order of iwl_ext_nvm_channels */
static
ULONG
IwlBeChannelFlags(const IWLBE_DEVICE *Dev, ULONG Channel)
{
    ULONG Index;

    if (Channel <= 14)
        Index = Channel - 1;
    else if (Channel <= 144)
        Index = 14 + (Channel - 36) / 4;
    else
        Index = 42 + (Channel - 149) / 4;
    return Index < IWL_NVM_NUM_CHANNELS_EXT ? Dev->Wlan.ChannelFlags[Index] : 0;
}

/* The channel's width: ieee80211_determine_ap_chan with iwl_nvm_get_regdom_bw_flags, and iwl_mld_get_fw_ctrl_pos */
static
VOID
IwlBeChooseWidth(const IWLBE_DEVICE *Dev, IWLBE_PEER *Peer, const UCHAR *HtMode, const UCHAR *VhtMode)
{
    ULONG Channel = Dev->Channel, Flags = IwlBeChannelFlags(Dev, Channel), Place, Center;
    /* The second 20 MHz channel's side, when any width is allowed */
    BOOLEAN Above = (HtMode[1] & 7) == 5, Below = (HtMode[1] & 7) == 7;

    if (!(Flags & CHANNEL_40MHZ))
        return;
    if (Channel <= 14)
    {
        if (!(Above && Channel <= 9) && !(Below && Channel >= 5))
            return;
        Peer->Width = 1;
        Peer->ControlPosition = Above ? 0 : 4;
        return;
    }

    Place = ((Channel - (Channel >= 149 ? 149 : 36)) / 4) % 4;
    if ((Place & 1) ? !Below : !Above)
        return;
    Peer->Width = 1;
    Peer->ControlPosition = Above ? 0 : 4;

    /* 80 MHz channels start at every fourth 20 MHz channel. A width above 80 MHz contains one of them. */
    Center = Channel - Place * 4 + 6;
    if (!VhtMode || !(Flags & CHANNEL_80MHZ) || !VhtMode[0] || VhtMode[0] > 3)
        return;
    if (VhtMode[0] == 2 ? VhtMode[1] != Center + 8 && VhtMode[1] + 8UL != Center : VhtMode[1] != Center)
        return;
    Peer->Width = 2;
    Peer->ControlPosition = Place == 0 ? 1 : Place == 1 ? 0 : Place == 2 ? 4 : 5;
}

/*
 * What the elements of a beacon offer. Without WMM there are no rates of 802.11n either.
 * TODO: following the access point when it changes width, protection or medium access later
 */
static
VOID
IwlBeLearnPeer(IWLBE_DEVICE *Dev, const UCHAR *Ies, ULONG Length)
{
    const UCHAR *Wmm = FIND_WMM(Ies, Length), *Ht = FIND_HT(Ies, Length), *HtMode = FIND_HT_MODE(Ies, Length);
    const UCHAR *Vht = FIND_VHT(Ies, Length), *VhtMode = FIND_VHT_MODE(Ies, Length);
    IWLBE_PEER *Peer = &Dev->Peer;
    ULONG Info, Category, Seen = 0, i, Map;

    if (!Dev->FastRates || !Wmm)
        return;
    for (i = 0; i < 4; i++)
    {
        const UCHAR *From = Wmm + 8 + i * 4;
        ULONG Shortest = From[1] & 0xF, Longest = From[1] >> 4;

        /* WMM counts best effort first, the firmware background */
        Category = (From[0] >> 5) & 3;
        if (Category < 2)
            Category ^= 1;
        if (!Shortest || Shortest > Longest)
            return;
        Seen |= 1 << Category;
        IwlPut16(Peer->Access[Category], (1 << Shortest) - 1);
        IwlPut16(Peer->Access[Category] + 2, (1 << Longest) - 1);
        Peer->Access[Category][4] = (UCHAR)max(From[0] & 0xF, 2);
        Peer->Access[Category][5] = (UCHAR)(1 << Category);
        IwlPut16(Peer->Access[Category] + 6, min(IwlGet16(From + 2) * 32, 0xFFFF));
    }
    if (Seen != 0xF)
        return;
    Peer->Qos = TRUE;

    if (!Dev->Modes[IwlBeModeHt] || !Ht || !HtMode || HtMode[0] != Dev->Channel || !Ht[3])
        return;
    Info = IwlGet16(Ht);
    Peer->Mode = IwlBeModeHt;
    Peer->Protection = HtMode[2] & 3;
    Peer->ShortGuard = ((Info & HT_SHORT_GUARD_20) ? 1 : 0) | ((Info & HT_SHORT_GUARD_40) ? 2 : 0);
    Peer->Coding = ((Info & HT_LDPC) ? CODING_LDPC : 0) | ((Info & HT_RX_STBC) && Dev->Streams > 1 ? CODING_STBC : 0);
    Peer->Rates[0] = Ht[3];
    Peer->Rates[1] = Dev->Streams > 1 && (Info & HT_SMPS) ? Ht[4] : 0;
    Peer->MaxFrame = (Info & HT_LONG_AMSDU) ? 7935 : 3839;
    Peer->BundleSize = Ht[2] & 3;
    Peer->BundleSpacing = (Ht[2] >> 2) & 7;
    if (Dev->Channel <= 14 || !Dev->Modes[IwlBeModeVht] || !Vht || (Vht[4] & 3) == 3)
        VhtMode = NULL;
    if (Info & HT_40MHZ)
        IwlBeChooseWidth(Dev, Peer, HtMode, VhtMode);
    if (!VhtMode)
        return;

    Info = IwlGet32(Vht);
    Peer->Mode = IwlBeModeVht;
    Peer->ShortGuard |= (Info & VHT_SHORT_GUARD_80) ? 4 : 0;
    Peer->Coding = ((Info & VHT_RX_LDPC) ? CODING_LDPC : 0) | ((Info & VHT_RX_STBC) && Dev->Streams > 1 ? CODING_STBC : 0);
    for (i = 0; i < 2; i++)
    {
        /* MCS 0 to 7, 8 or 9, or nothing; MCS 9 needs more than 20 MHz */
        Map = (Vht[4] >> (2 * i)) & 3;
        if (Map == 3 || (i && !Peer->Rates[1]))
            Peer->Rates[i] = 0;
        else
            Peer->Rates[i] = ((1 << (8 + Map)) - 1) & (Peer->Width ? 0x3FF : 0x1FF);
    }
    Peer->MaxFrame = (Info & 3) == 0 ? 3895 : (Info & 3) == 1 ? 7991 : 11454;
    Peer->BundleSize = (Info >> VHT_BUNDLE_SHIFT) & 7;
}

/*
 * The elements that ask for WMM and the newer rates, iwl_init_ht_hw_capab and iwl_init_vht_hw_capab: without
 * beamforming, which nothing here handles, and with no A-MSDU above 4 KB, the size of a receive buffer.
 */
#define ABILITIES_MAX   (28 + 14 + 9)
static
ULONG
IwlBeAddAbilities(const IWLBE_DEVICE *Dev, PUCHAR Out)
{
    static const UCHAR Wmm[] = { 0xDD, 7, 0x00, 0x50, 0xF2, 0x02, 0x00, 0x01, 0x00 };
    BOOLEAN Two = Dev->Streams > 1;
    PUCHAR End = Out;
    ULONG Info;

    ASSERT(Dev->Peer.Qos);
    RtlZeroMemory(Out, ABILITIES_MAX);
    if (Dev->Peer.Mode != IwlBeModeLegacy)
    {
        Info = HT_LDPC | HT_SMPS | HT_SHORT_GUARD_20 | HT_RX_STBC_1 | HT_DSSS_40MHZ | (Two ? HT_TX_STBC : 0);
        if (Dev->Peer.Width)
            Info |= HT_40MHZ | HT_SHORT_GUARD_40;
        End[0] = 0x2D;
        End[1] = 26;
        IwlPut16(End + 2, Info);
        End[4] = 0x17;      /* bundles up to 64 KB, 4 microseconds between their frames */
        End[5] = 0xFF;
        End[6] = Two ? 0xFF : 0;
        IwlPut16(End + 15, (Dev->Peer.Width ? 150 : 72) * Dev->Streams);
        End[17] = 1;
        End += 28;
    }
    if (Dev->Peer.Mode == IwlBeModeVht)
    {
        Info = VHT_RX_LDPC | VHT_SHORT_GUARD_80 | VHT_RX_STBC_1 | (Two ? VHT_TX_STBC : 0) | 7 << VHT_BUNDLE_SHIFT;
        End[0] = 0xBF;
        End[1] = 12;
        IwlPut32(End + 2, Info);
        IwlPut16(End + 6, Two ? 0xFFFA : 0xFFFE);
        IwlPut16(End + 10, Two ? 0xFFFA : 0xFFFE);
        End += 14;
    }
    RtlCopyMemory(End, Wmm, sizeof(Wmm));
    End += sizeof(Wmm);
    ASSERT(End - Out <= ABILITIES_MAX);
    return (ULONG)(End - Out);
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
    /* By MCS: twelve times the data bits that one subcarrier carries in a symbol */
    static const UCHAR Bits[] = { 6, 12, 18, 24, 36, 48, 54, 60, 72, 80 };
    static const UCHAR Carriers[] = { 52, 108, 234 };
    ULONG Mask = IwlGet16(Cmd + RATE_CONFIG_RATES), Rate, Best = 0, Streams;

    if (Cmd[9] != IwlBeModeLegacy)
    {
        Streams = IwlGet32(Cmd + RATE_CONFIG_STREAMS + 12) ? 2 : 1;
        Mask = IwlGet32(Cmd + RATE_CONFIG_STREAMS + (Streams - 1) * 12);
        ASSERT(Mask);
        ASSERT(!(Mask >> RTL_NUMBER_OF(Bits)));
        ASSERT(Cmd[8] < RTL_NUMBER_OF(Carriers));
        for (Rate = RTL_NUMBER_OF(Bits) - 1; !(Mask & (1 << Rate)); Rate--);
        Best = Streams * (Carriers[Cmd[8]] * Bits[Rate] / 12);
        /* A symbol takes 4 microseconds, or 3.6 with the short guard interval */
        return (Cmd[11] & (1 << Cmd[8])) ? Best * 25000 / 9 : Best * 2500;
    }

    for (Rate = 0; Rate < RTL_NUMBER_OF(IwlBeRates); Rate++)
    {
        if ((Mask & (1 << Rate)) && IwlBeRates[Rate] > Best)
            Best = IwlBeRates[Rate];
    }
    return Best * 5000;
}

/* iwl_mld_send_tlc_cmd */
static
VOID
IwlBeBuildRates(IWLBE_DEVICE *Dev, PUCHAR Command, ULONG Width)
{
    ULONG Size = IwlBuildLqCmd(Command, IWL_AP_STA_ID, Dev->Rates, 0, IwlValidTxAnt(&Dev->Wlan, Dev->Wlan.Fw)), i;

    ASSERT(Size == RATE_CONFIG_SIZE);
    (VOID)Size;
    if (!Dev->Agreed || Dev->Peer.Mode == IwlBeModeLegacy)
        return;
    Command[8] = (UCHAR)Width;
    Command[9] = (UCHAR)Dev->Peer.Mode;
    Command[11] = (UCHAR)Dev->Peer.ShortGuard;
    IwlPut16(Command + 12, Dev->Peer.Coding);
    for (i = 0; i < 2; i++)
        IwlPut32(Command + RATE_CONFIG_STREAMS + i * 12, Dev->Peer.Rates[i]);
    IwlPut16(Command + 40, Dev->Peer.MaxFrame);
}

static
NDIS_STATUS
IwlBeSendRates(IWLBE_DEVICE *Dev)
{
    UCHAR Command[IWL_LQ_CMD_SIZE];

    IwlBeBuildRates(Dev, Command, Dev->Authorized ? Dev->Peer.Width : 0);
    return IwlBeSend(Dev, CMD_RATE_CONFIG, Command, RATE_CONFIG_SIZE);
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
        if (Dev->Agreed && Dev->Peer.Mode != IwlBeModeLegacy)
        {
            /* Protection modes 1 and 3 are for stations without 802.11n, 2 for those with only 20 MHz */
            if ((Dev->Peer.Protection & 1) || (Dev->Peer.Protection == 2 && Dev->Peer.Width))
                IwlPut32(Command + 52, IwlGet32(Command + 52) | LINK_PROTECT_HT);
        }
        if (Dev->Agreed && Dev->Peer.Qos)
            IwlPut32(Command + 56, LINK_QOS_EDCA | (Dev->Peer.Mode != IwlBeModeLegacy ? LINK_QOS_HT : 0));
        /* The medium access rules of 802.11 for a network without QoS */
        for (Category = 0; Category < 4; Category++)
        {
            PUCHAR Queue = Command + 60 + Category * 8;

            if (Dev->Agreed && Dev->Peer.Qos)
            {
                RtlCopyMemory(Queue, Dev->Peer.Access[Category], 8);
                continue;
            }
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
    if (Dev->Agreed && Dev->Peer.Mode != IwlBeModeLegacy)
    {
        IwlPut32(Command + 40, Dev->Peer.Rates[1] != 0);
        IwlPut32(Command + 56, Dev->Peer.BundleSpacing);
        IwlPut32(Command + 60, Dev->Peer.BundleSize);
    }
    if (Dev->Agreed && Dev->Peer.Qos)
        IwlPut32(Command + 64, 128);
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

/* iwl_mld_phy_fw_action */
static
NDIS_STATUS
IwlBeSendPhy(IWLBE_DEVICE *Dev)
{
    UCHAR Command[32] = {0};
    NDIS_STATUS Status;

    ASSERT(!Dev->LinkActive);
    IwlPut32(Command + 4, Dev->PhyAdded ? ACTION_MODIFY : ACTION_ADD);
    IwlPut32(Command + 8, Dev->Channel);
    Command[12] = Dev->Channel > 14 ? 0 : 1;
    Command[13] = (UCHAR)Dev->Peer.Width;
    Command[14] = (UCHAR)Dev->Peer.ControlPosition;
    IwlPut32(Command + 28, Dev->Peer.ControlPosition ^ 4);
    Status = IwlBeSend(Dev, CMD_PHY_CONTEXT, Command, sizeof(Command));
    if (Status == NDIS_STATUS_SUCCESS)
        Dev->PhyAdded = TRUE;
    return Status;
}

/* With 20 MHz, as only the next step names the access point; IwlSetMacContext makes it wider */
NDIS_STATUS
IwlSetPhyContext(IWL_DEVICE *Wlan, ULONG Channel)
{
    IWLBE_DEVICE *Dev = (IWLBE_DEVICE *)Wlan;

    Dev->Channel = Channel;
    RtlZeroMemory(&Dev->Peer, sizeof(Dev->Peer));
    return IwlBeSendPhy(Dev);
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
    Dev->Agreed = FALSE;
    InterlockedExchange(&Dev->Answer, 0);
    RtlZeroMemory(&Dev->Peer, sizeof(Dev->Peer));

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
        IwlBeLearnPeer(Dev, Ies, Length);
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
        Status = Dev->Peer.Width ? IwlBeSendPhy(Dev) : NDIS_STATUS_SUCCESS;
        if (Status == NDIS_STATUS_SUCCESS)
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
    Queue->Qos = FALSE;
    Queue->Sequence = 0;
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

/* iwl_mld_start_ba_in_fw and iwl_mld_stop_ba_in_fw. IwlBeSessionChanged does the rest once the answer arrives. */
static
NDIS_STATUS
IwlBeChangeSession(IWLBE_DEVICE *Dev, ULONG Tid, ULONG Start, ULONG Size)
{
    UCHAR Command[16] = {0};

    ASSERT(Tid < IWLBE_TIDS);
    ASSERT(Size <= IWLBE_WINDOW);
    Dev->SessionTid = Tid;
    Dev->SessionStart = Start;
    Dev->SessionSize = Size;
    IwlPut32(Command, Size ? 0 : 2);
    IwlPut32(Command + 4, 1 << IWL_AP_STA_ID);
    Command[8] = (UCHAR)Tid;
    IwlPut16(Command + 12, Start);
    IwlPut16(Command + 14, Size);
    return IwlBeSend(Dev, CMD_BLOCK_ACK, Command, sizeof(Command));
}

/* What the access point asked about its bundles: __ieee80211_start_rx_ba_session, which also answers a request */
static
VOID
NTAPI
IwlBeSessionWork(_In_opt_ PVOID Context, _In_ NDIS_HANDLE WorkItem)
{
    IWLBE_DEVICE *Dev = Context;
    IWLBE_SESSION_REQUEST Request;
    UCHAR Answer[33];
    ULONG Tid, Size, Code;

    UNREFERENCED_PARAMETER(WorkItem);
    for (;;)
    {
        NdisAcquireSpinLock(&Dev->SessionLock);
        for (Tid = 0; Tid < IWLBE_TIDS && Dev->SessionRequests[Tid].Change == IwlBeSessionKeep; Tid++);
        if (Tid == IWLBE_TIDS)
        {
            Dev->SessionWorkBusy = FALSE;
            NdisReleaseSpinLock(&Dev->SessionLock);
            return;
        }
        Request = Dev->SessionRequests[Tid];
        Dev->SessionRequests[Tid].Change = IwlBeSessionKeep;
        NdisReleaseSpinLock(&Dev->SessionLock);

        if (Dev->Sessions[Tid].Active)
            IwlBeChangeSession(Dev, Tid, 0, 0);
        if (Request.Change == IwlBeSessionStop)
            continue;

        Size = Request.Parameters >> 6;
        if (!Size || Size > IWLBE_WINDOW)
            Size = IWLBE_WINDOW;
        Code = 0;
        if (!(Request.Parameters & ADDBA_IMMEDIATE))
            Code = STATUS_CODE_BAD_QOS;
        else if (IwlBeChangeSession(Dev, Tid, Request.Start, Size) != NDIS_STATUS_SUCCESS || !Dev->Sessions[Tid].Active)
            Code = STATUS_CODE_DECLINED;

        RtlZeroMemory(Answer, sizeof(Answer));
        Answer[0] = FC_ACTION;
        RtlCopyMemory(Answer + 4, Dev->Bssid, 6);
        RtlCopyMemory(Answer + 10, Dev->Wlan.MacAddress, 6);
        RtlCopyMemory(Answer + 16, Dev->Bssid, 6);
        Answer[24] = ACTION_BLOCK_ACK;
        Answer[25] = ADDBA_RESPONSE;
        Answer[26] = Request.Token;
        IwlPut16(Answer + 27, Code);
        IwlPut16(Answer + 29, (Request.Parameters & 0x3F) | Size << 6);
        IwlTxFrame(&Dev->Wlan, Answer, sizeof(Answer), IWL_AP_STA_ID, Dev->Channel > 14, FALSE, FALSE);
    }
}

/* The work item changes no session from here on */
VOID
IwlBeCloseSessions(IWLBE_DEVICE *Dev)
{
    BOOLEAN Busy;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    for (;;)
    {
        NdisAcquireSpinLock(&Dev->SessionLock);
        Dev->SessionsOpen = FALSE;
        RtlZeroMemory(Dev->SessionRequests, sizeof(Dev->SessionRequests));
        Busy = Dev->SessionWorkBusy;
        NdisReleaseSpinLock(&Dev->SessionLock);
        if (!Busy)
            return;
        NdisMSleep(1000);
    }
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

    IwlBeCloseSessions(Dev);
    for (i = 0; i < IWLBE_TIDS; i++)
    {
        if (Dev->Sessions[i].Active)
            IwlBeChangeSession(Dev, i, 0, 0);
    }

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

    if (Update)
    {
        if (!(Dev->Answer & 1))
            Dev->Peer.Qos = FALSE;
        if (!Dev->Peer.Qos || !(Dev->Answer & (1 << Dev->Peer.Mode)))
            Dev->Peer.Mode = IwlBeModeLegacy;
        Dev->Agreed = TRUE;
        DPRINT1("IWLBE: joined with %s, %lu MHz, %lu stream(s)\n",
                Dev->Peer.Mode == IwlBeModeVht ? "802.11ac" : Dev->Peer.Mode == IwlBeModeHt ? "802.11n" : "legacy rates",
                Dev->Peer.Mode == IwlBeModeLegacy ? 20UL : 20UL << Dev->Peer.Width,
                Dev->Peer.Mode != IwlBeModeLegacy && Dev->Peer.Rates[1] ? 2UL : 1UL);
    }
    Status = IwlBeSendStation(Dev, Aid);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;
    Dev->StationAdded = TRUE;
    Status = IwlBeSendRates(Dev);
    if (Update)
    {
        NdisAcquireSpinLock(&Dev->TxLock);
        Dev->Queues[IwlBeQueueData].Qos = Dev->Peer.Qos;
        NdisReleaseSpinLock(&Dev->TxLock);
        NdisAcquireSpinLock(&Dev->SessionLock);
        Dev->SessionsOpen = Dev->Peer.Mode != IwlBeModeLegacy;
        NdisReleaseSpinLock(&Dev->SessionLock);
        return Status;
    }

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
        /* The card encrypts a frame as it leaves, and message 4 of a rekey is still for the old pairwise key */
        if (!Key->Group)
            IwlBeDrainQueue(Dev, IwlBeQueueData);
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
    UCHAR Request[256];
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

    if (Frame[0] == IWL_FC_ASSOC_REQUEST && Dev->Peer.Qos && Length + ABILITIES_MAX <= sizeof(Request))
    {
        RtlCopyMemory(Request, Frame, Length);
        Length += IwlBeAddAbilities(Dev, Request + Length);
        Frame = Request;
    }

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
            /* iwl7000's code made it for the legacy rates, and next takes the link's speed from it */
            IwlBeBuildRates(Dev, (PUCHAR)Data, Dev->Peer.Width);
            return IwlBeSendRates(Dev);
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
    Dev->Modes[IwlBeModeHt] = !!(IwlGet32(Info + 8) & SKU_11N);
    Dev->Modes[IwlBeModeVht] = Dev->Modes[IwlBeModeHt] && (IwlGet32(Info + 8) & SKU_11AC);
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
    Dev->Streams = (IwlGet32(Info + 8) & SKU_ONE_STREAM) || TxAntennas != 3 || RxAntennas != 3 ? 1 : 2;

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

/* Whether the sequence number A comes before B */
static
BOOLEAN
IwlBeSequenceLess(ULONG A, ULONG B)
{
    return ((A - B) & 0xFFF) > 0x800;
}

/* A frame for iwl7000's code, with its place in an A-MSDU where the 7000 family's messages have their number */
static
VOID
IwlBeDeliver(IWLBE_DEVICE *Dev, const UCHAR *Packet, ULONG Length)
{
    Dev->Wlan.RxAmsduPart = Packet[6];
    IwlScanHandleNotification(&Dev->Wlan, Packet, Length);
}

/* iwl_mld_reorder_release_frames: the system gets what is held before End */
static
VOID
IwlBeReleaseFrames(IWLBE_DEVICE *Dev, IWLBE_SESSION *Session, ULONG End)
{
    IWLBE_HELD *Held;

    for (; IwlBeSequenceLess(Session->Head, End); Session->Head = (Session->Head + 1) & 0xFFF)
    {
        while ((Held = Session->Held[Session->Head % Session->Size]) != NULL)
        {
            ASSERT(Session->Stored > 0);
            Session->Held[Session->Head % Session->Size] = Held->Next;
            Session->Stored--;
            IwlBeDeliver(Dev, Held->Packet, Held->Length);
            ExFreePoolWithTag(Held, IWLBE_TAG);
        }
    }
    Session->Head = End;
}

static
VOID
IwlBeReleaseAll(IWLBE_DEVICE *Dev)
{
    IWLBE_SESSION *Session;

    for (Session = Dev->Sessions; Session < Dev->Sessions + IWLBE_TIDS; Session++)
    {
        if (Session->Active)
            IwlBeReleaseFrames(Dev, Session, (Session->Head + Session->Size) & 0xFFF);
    }
}

/* The answer to IwlBeChangeSession, before any frame that the firmware sent after it */
static
VOID
IwlBeSessionChanged(IWLBE_DEVICE *Dev, const UCHAR *Payload, ULONG Length)
{
    IWLBE_SESSION *Session = &Dev->Sessions[Dev->SessionTid];

    if (!Dev->SessionSize)
    {
        ASSERT(Session->Active);
        IwlBeReleaseFrames(Dev, Session, (Session->Head + Session->Size) & 0xFFF);
        ASSERT(!Session->Stored);
        Session->Active = FALSE;
        return;
    }
    ASSERT(!Session->Active);
    if (Length != 4 || IwlGet32(Payload) >= RX_SESSIONS)
        return;
    Session->Id = IwlGet32(Payload);
    Session->Head = Dev->SessionStart;
    Session->Size = Dev->SessionSize;
    Session->Valid = FALSE;
    Session->Active = TRUE;
}

/* What is still held when the card stopped without a session's end */
VOID
IwlBeDropHeldFrames(IWLBE_DEVICE *Dev)
{
    IWLBE_HELD *Held;
    ULONG Tid, i;

    for (Tid = 0; Tid < IWLBE_TIDS; Tid++)
    {
        for (i = 0; i < IWLBE_WINDOW; i++)
        {
            while ((Held = Dev->Sessions[Tid].Held[i]) != NULL)
            {
                Dev->Sessions[Tid].Held[i] = Held->Next;
                ExFreePoolWithTag(Held, IWLBE_TAG);
            }
        }
    }
}

/* iwl_mld_reorder: TRUE when the system can have the frame now, otherwise it is held or dropped */
static
BOOLEAN
IwlBeReorder(IWLBE_DEVICE *Dev, const UCHAR *Descriptor, ULONG Tid, const UCHAR *Packet, ULONG Length)
{
    ULONG Order = IwlGet32(Descriptor + 16), Sequence = (Order >> 12) & 0xFFF, Next = Order & 0xFFF;
    BOOLEAN Old = !!(Order >> 31), Last = !(Descriptor[3] & RX_AMSDU) || (Descriptor[4] & RX_AMSDU_LAST);
    IWLBE_SESSION *Session = &Dev->Sessions[Tid];
    IWLBE_HELD *Held, **End;

    if (!Session->Active || Session->Id != ((Order >> 24) & 0x7F) || (!Session->Valid && Old))
        return TRUE;
    Session->Valid = TRUE;
    if (Old || (IwlGet32(Descriptor + 12) & RX_DUPLICATE))
        return FALSE;

    if (!Session->Stored && IwlBeSequenceLess(Sequence, Next))
    {
        if (Last)
            Session->Head = Next;
        return TRUE;
    }
    if (!Session->Stored && Sequence == Session->Head)
    {
        if (Last)
            Session->Head = (Session->Head + 1) & 0xFFF;
        return TRUE;
    }

    Held = ExAllocatePoolWithTag(NonPagedPoolNx, FIELD_OFFSET(IWLBE_HELD, Packet) + Length, IWLBE_TAG);
    if (Held)
    {
        Held->Next = NULL;
        Held->Length = Length;
        RtlCopyMemory(Held->Packet, Packet, Length);
        for (End = &Session->Held[Sequence % Session->Size]; *End; End = &(*End)->Next);
        *End = Held;
        Session->Stored++;
    }
    if (Last)
        IwlBeReleaseFrames(Dev, Session, Next);
    else if (Session->Stored == 1)
        Session->Head = Next;
    return FALSE;
}

/* iwl_mld_handle_frame_release_notif and iwl_mld_handle_bar_frame_release_notif: the frames before Next will not come */
static
VOID
IwlBeHandleRelease(IWLBE_DEVICE *Dev, ULONG Id, ULONG Next)
{
    ULONG Tid;

    for (Tid = 0; Tid < IWLBE_TIDS; Tid++)
    {
        if (Dev->Sessions[Tid].Active && Dev->Sessions[Tid].Id == Id)
            IwlBeReleaseFrames(Dev, &Dev->Sessions[Tid], Next);
    }
}

/* The access point wants to send bundles, or stops that. Bundles to it are the firmware's own affair. */
static
VOID
IwlBeHandleAction(IWLBE_DEVICE *Dev, const UCHAR *Frame, ULONG Length)
{
    IWLBE_SESSION_REQUEST Request = { IwlBeSessionKeep };
    BOOLEAN Queue = FALSE;
    ULONG Tid;

    if (Length < IWL_HDR_SIZE_NONQOS + 6 || Frame[24] != ACTION_BLOCK_ACK || (Frame[1] & FC1_PROTECTED) ||
        !RtlEqualMemory(Frame + 4, Dev->Wlan.MacAddress, 6) || !RtlEqualMemory(Frame + 10, Dev->Bssid, 6))
        return;
    if (Frame[25] == ADDBA_REQUEST && Length >= IWL_HDR_SIZE_NONQOS + 9)
    {
        Request.Change = IwlBeSessionStart;
        Request.Token = Frame[26];
        Request.Parameters = (USHORT)IwlGet16(Frame + 27);
        Request.Start = (USHORT)(IwlGet16(Frame + 31) >> 4);
        Tid = (Request.Parameters >> 2) & 0xF;
    }
    else if (Frame[25] == DELBA && (IwlGet16(Frame + 26) & DELBA_INITIATOR))
    {
        Request.Change = IwlBeSessionStop;
        Tid = IwlGet16(Frame + 26) >> 12;
    }
    else
    {
        return;
    }
    if (Tid >= IWLBE_TIDS)
        return;

    NdisAcquireSpinLock(&Dev->SessionLock);
    if (Dev->SessionsOpen)
    {
        Dev->SessionRequests[Tid] = Request;
        Queue = !Dev->SessionWorkBusy;
        Dev->SessionWorkBusy = TRUE;
    }
    NdisReleaseSpinLock(&Dev->SessionLock);
    if (Queue)
        NdisQueueIoWorkItem(Dev->SessionWork, IwlBeSessionWork, Dev);
}

/*
 * iwl_mld_rx_mpdu: a frame with the BE201's descriptor becomes one as the 7000 family hands it over. The firmware
 * has taken the CCMP check value off, for which filler is added, and may have padded the header. The card splits an
 * A-MSDU into frames of its own, so its mark in the QoS control field is no longer true.
 */
static
VOID
IwlBeHandleFrame(IWLBE_DEVICE *Dev, const UCHAR *Descriptor, ULONG Length)
{
    const UCHAR *Frame = Descriptor + RX_DESCRIPTOR;
    ULONG Size, Status, Header, Crypt = 0, Pad = 0, Trailer, Sequence, Total, Tid = IWLBE_TIDS, Part, i;
    BOOLEAN Unicast = FALSE, Qos;
    PUCHAR Packet = Dev->RxPacket, Phy = Dev->Wlan.RxPhyInfo;

    if (Length < RX_DESCRIPTOR + IWL_HDR_SIZE_NONQOS)
        return;
    Size = IwlGet16(Descriptor);
    Status = IwlGet32(Descriptor + 12);
    if (Size > Length - RX_DESCRIPTOR || Size < IWL_HDR_SIZE_NONQOS || (Status & RX_REPLAY) ||
        (Status & RX_GOOD) != RX_GOOD || (Frame[0] & 0x0C) == 0x04)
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

    if ((Frame[0] & 0xFC) == IWL_FC_ASSOC_RESPONSE || (Frame[0] & 0xFC) == IWL_FC_REASSOC_RESPONSE)
    {
        const UCHAR *Ies = Frame + IWL_HDR_SIZE_NONQOS + 6;
        ULONG Length = Size - min(Size, IWL_HDR_SIZE_NONQOS + 6);

        InterlockedExchange(&Dev->Answer, (FIND_WMM(Ies, Length) ? 1 : 0) | (FIND_HT(Ies, Length) ? 1 << IwlBeModeHt : 0) |
                                          (FIND_VHT(Ies, Length) ? 1 << IwlBeModeVht : 0));
        for (i = 0; i < RTL_NUMBER_OF(Dev->RxLastSequence); i++)
            Dev->RxLastSequence[i] = 0x10000;
    }
    if ((Frame[0] & 0xFC) == FC_ACTION)
        IwlBeHandleAction(Dev, Frame, Size);

    /* iwl_mld_is_dup: a repeated frame, of which our acknowledgement was lost */
    Qos = (Frame[0] & 0xFC) == IWL_FC_QOS_DATA;
    Part = (Descriptor[3] & RX_AMSDU) ? Descriptor[4] & 0x7F : 0;
    if (((Frame[0] & 0xFC) == IWL_FC_DATA || Qos) && !(Frame[4] & 1))
    {
        Unicast = TRUE;
        if (Qos)
            Tid = Frame[24] & 0xF;
        if (Qos && Tid >= IWLBE_TIDS)
            return;
        Sequence = IwlGet16(Frame + 22);
        if ((Frame[1] & FC1_RETRY) && Sequence == Dev->RxLastSequence[Tid] && Part <= Dev->RxLastPart[Tid])
            return;
        Dev->RxLastSequence[Tid] = Sequence;
        Dev->RxLastPart[Tid] = (UCHAR)Part;
    }

    IwlPut32(Phy + 4, IwlGet32(Descriptor + 44));
    IwlPut16(Phy + 22, Descriptor[42]);
    Phy[28] = Descriptor[40];
    Phy[29] = Descriptor[41];

    Total = Size + (Crypt ? IWL_CCMP_MIC_LENGTH : 0);
    ASSERT(8 + 4 + Total + 4 <= sizeof(Dev->RxPacket));
    RtlZeroMemory(Packet, 12);
    Packet[4] = NTFY_FRAME;
    Packet[6] = (UCHAR)Part;
    IwlPut16(Packet + 8, Total);
    RtlCopyMemory(Packet + 12, Frame, Header + Crypt);
    if (Qos && (Descriptor[3] & RX_AMSDU))
        Packet[12 + 24] &= ~0x80;
    RtlCopyMemory(Packet + 12 + Header + Crypt, Frame + Header + Crypt + Pad, Size - Header - Crypt);
    RtlZeroMemory(Packet + 12 + Size, Total - Size);
    IwlPut32(Packet + 12 + Total, Status);
    if (!Qos || !Unicast || IwlBeReorder(Dev, Descriptor, Tid, Packet, 8 + 4 + Total + 4))
        IwlBeDeliver(Dev, Packet, 8 + 4 + Total + 4);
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
        if (Id == CMD_BLOCK_ACK)
            IwlBeSessionChanged(Dev, Payload, Length);
        /* What still waits came with the old pairwise key, and has to be counted as its frames */
        if (Id == CMD_KEY && !(Dev->CommandBuffer[IWLBE_COMMAND_HEADER + 12] & KEY_GROUP))
            IwlBeReleaseAll(Dev);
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
        case NTFY_FRAME_RELEASE:
            if (Length >= 4)
                IwlBeHandleRelease(Dev, Payload[0], IwlGet16(Payload + 2) & 0xFFF);
            break;
        case NTFY_BAR_RELEASE:
            if (Length >= 8)
                IwlBeHandleRelease(Dev, (IwlGet32(Payload + 4) >> 24) & 0x3F, IwlGet32(Payload + 4) & 0xFFF);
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
