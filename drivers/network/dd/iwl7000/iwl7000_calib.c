/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     Configuration commands around the firmware start, ported from mvm/fw.c
 *              (iwl_run_init_mvm_ucode, iwl_mvm_up), mvm/coex.c (iwl_mvm_send_bt_init_conf)
 *              and iwl-phy-db.c: BT_CONFIG, TX_ANT_CONFIGURATION, PHY_CONFIGURATION, the
 *              INIT calibration results (PHY DB) and their replay into the REGULAR image
 * COPYRIGHT:   Copyright 2026 Erlbon
 *              Parts copyright Intel, see COPYING.iwlwifi
 */

#include "iwl7000.h"

#define IWL_CMD_BT_CONFIG               0x9B
#define IWL_CMD_TX_ANT_CONFIGURATION    0x98
#define IWL_CMD_PHY_CONFIGURATION       0x6A
#define IWL_CMD_PHY_DB                  0x6C
#define IWL_NTFY_CALIB_RES_PHY_DB       0x6B
#define IWL_NTFY_INIT_COMPLETE          0x04
#define IWL_DATA_PATH_GROUP             0x05
#define IWL_CMD_DQA_ENABLE              0x00
#define IWL_SYSTEM_GROUP                0x02
#define IWL_CMD_SOC_CONFIGURATION       0x01
#define IWL_SOC_CONFIG_DISCRETE         0x1
#define IWL_PHY_OPS_GROUP               0x04
#define IWL_CMD_TEMP_REPORTING_THRESHOLDS   0x04
#define IWL_TEMP_REPORTING_CMD_SIZE     20      /* struct temp_report_ths_cmd: a count and 8 thresholds of 16 bits */

#define IWL_BT_COEX_NW                  0x1
#define IWL_BT_COEX_MPLUT_ENABLED       0x01
#define IWL_BT_COEX_SYNC2SCO_ENABLED    0x04
#define IWL_BT_COEX_HIGH_BAND_RET       0x10

#define IWL_CALIB_TIMEOUT_MS            2000

#define IWL_PHY_DB_CFG                  1
#define IWL_PHY_DB_CALIB_NCH            2
#define IWL_PHY_DB_CALIB_CHG_PAPD       4
#define IWL_PHY_DB_CALIB_CHG_TXP        5

VOID
IwlPut16(PUCHAR Out, ULONG Value)
{
    Out[0] = (UCHAR)Value;
    Out[1] = (UCHAR)(Value >> 8);
}

VOID
IwlPut32(PUCHAR Out, ULONG Value)
{
    Out[0] = (UCHAR)Value;
    Out[1] = (UCHAR)(Value >> 8);
    Out[2] = (UCHAR)(Value >> 16);
    Out[3] = (UCHAR)(Value >> 24);
}

ULONG
IwlGet16(const UCHAR *In)
{
    return In[0] | (In[1] << 8);
}

ULONG
IwlGet32(const UCHAR *In)
{
    return In[0] | (In[1] << 8) | (In[2] << 16) | ((ULONG)In[3] << 24);
}

static
BOOLEAN
IwlHasCapa(const IWL_FIRMWARE *Fw, ULONG Bit)
{
    return (Fw->Capa[Bit / 32] >> (Bit % 32)) & 1;
}

/* iwl_mvm_get_valid_tx_ant and iwl_mvm_get_valid_rx_ant: the firmware's chains limited by the NVM's */
ULONG
IwlValidChains(ULONG FwChains, ULONG NvmChains)
{
    return NvmChains ? FwChains & NvmChains : FwChains;
}

ULONG
IwlValidTxAnt(const IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw)
{
    return IwlValidChains((Fw->PhyConfig >> IWL_FW_PHY_CFG_TX_CHAIN_POS) & 0xF, Dev->NvmValidTxAnt);
}

/* The first valid Tx antenna, as the antenna field of rate_n_flags */
ULONG
IwlTxAntennaFlag(const IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw)
{
    ULONG TxAnt = IwlValidTxAnt(Dev, Fw);

    return (TxAnt & (ULONG)-(LONG)TxAnt) << RATE_MCS_ANT_POS;
}

static
NDIS_STATUS
IwlSendSimple(IWL_DEVICE *Dev, ULONG CmdId, const UCHAR *Data, ULONG Length)
{
    return IwlSendCommand(Dev, CmdId, Data, Length, NULL, 0, NULL, 0, NULL);
}

/* iwl_mvm_send_bt_init_conf */
NDIS_STATUS
IwlSendBtConfig(IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw)
{
    UCHAR Cmd[8];
    ULONG Modules = IWL_BT_COEX_SYNC2SCO_ENABLED | IWL_BT_COEX_HIGH_BAND_RET;

    if (IwlHasCapa(Fw, IWL_UCODE_TLV_CAPA_BT_MPLUT_SUPPORT))
        Modules |= IWL_BT_COEX_MPLUT_ENABLED;

    IwlPut32(Cmd, IWL_BT_COEX_NW);
    IwlPut32(Cmd + 4, Modules);
    return IwlSendSimple(Dev, IWL_CMD_BT_CONFIG, Cmd, sizeof(Cmd));
}

/* iwl_send_tx_ant_cfg */
NDIS_STATUS
IwlSendTxAntConfig(IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw)
{
    UCHAR Cmd[4];

    IwlPut32(Cmd, IwlValidChains((Fw->PhyConfig >> IWL_FW_PHY_CFG_TX_CHAIN_POS) & 0xF, Dev->NvmValidTxAnt));
    return IwlSendSimple(Dev, IWL_CMD_TX_ANT_CONFIGURATION, Cmd, sizeof(Cmd));
}

/*
 * iwl_send_phy_cfg_cmd, version 1 of the command. The command version list of the firmware file
 * (TLV 48, not parsed here) has no entry for PHY_CONFIGURATION in the 7265D file and version 2 in the
 * 9260 file, and Linux sends version 1 for both; a firmware that lists version 3 is not handled.
 */
NDIS_STATUS
IwlSendPhyConfig(IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw, IWL_UCODE_TYPE Image)
{
    UCHAR Cmd[12];
    ULONG Tx = IwlValidChains((Fw->PhyConfig >> IWL_FW_PHY_CFG_TX_CHAIN_POS) & 0xF, Dev->NvmValidTxAnt);
    ULONG Rx = IwlValidChains((Fw->PhyConfig >> IWL_FW_PHY_CFG_RX_CHAIN_POS) & 0xF, Dev->NvmValidRxAnt);
    ULONG ChainMask = (0xFUL << IWL_FW_PHY_CFG_TX_CHAIN_POS) | (0xFUL << IWL_FW_PHY_CFG_RX_CHAIN_POS);
    ULONG PhyCfg = Fw->PhyConfig & (~ChainMask | (Tx << IWL_FW_PHY_CFG_TX_CHAIN_POS) | (Rx << IWL_FW_PHY_CFG_RX_CHAIN_POS));

    IwlPut32(Cmd, PhyCfg);
    IwlPut32(Cmd + 4, Fw->DefaultCalib[Image].FlowTrigger);
    IwlPut32(Cmd + 8, Fw->DefaultCalib[Image].EventTrigger);
    return IwlSendSimple(Dev, IWL_CMD_PHY_CONFIGURATION, Cmd, sizeof(Cmd));
}

/* iwl_mvm_send_dqa_cmd: the firmware advertises DQA support, so the command queue is queue 0 */
NDIS_STATUS
IwlSendDqaEnable(IWL_DEVICE *Dev)
{
    UCHAR Cmd[4];

    IwlPut32(Cmd, IWL_CMD_QUEUE);
    return IwlSendSimple(Dev, IWL_WIDE_ID(IWL_DATA_PATH_GROUP, IWL_CMD_DQA_ENABLE), Cmd, sizeof(Cmd));
}

/* iwl_set_soc_latency for a card of its own (not integrated in the chipset), which has no extra crystal latency */
NDIS_STATUS
IwlSendSocLatency(IWL_DEVICE *Dev)
{
    UCHAR Cmd[8] = {0};

    IwlPut32(Cmd, IWL_SOC_CONFIG_DISCRETE);
    return IwlSendSimple(Dev, IWL_WIDE_ID(IWL_SYSTEM_GROUP, IWL_CMD_SOC_CONFIGURATION), Cmd, sizeof(Cmd));
}

/* iwl_mvm_send_temp_report_ths_cmd without thresholds: from then on the firmware stops an overheating card by itself */
NDIS_STATUS
IwlSendTempThresholds(IWL_DEVICE *Dev)
{
    UCHAR Cmd[IWL_TEMP_REPORTING_CMD_SIZE] = {0};

    return IwlSendSimple(Dev, IWL_WIDE_ID(IWL_PHY_OPS_GROUP, IWL_CMD_TEMP_REPORTING_THRESHOLDS), Cmd, sizeof(Cmd));
}

/* The wait of iwl_run_init_mvm_ucode for INIT_COMPLETE_NOTIF */
NDIS_STATUS
IwlWaitInitComplete(IWL_DEVICE *Dev)
{
    ULONG Waited;

    for (Waited = 0; Waited < IWL_CALIB_TIMEOUT_MS; Waited++)
    {
        if (Dev->InitComplete)
            return NDIS_STATUS_SUCCESS;
        NdisMSleep(1000);
    }

    DPRINT1("IWL7000: timeout waiting for INIT_COMPLETE_NOTIF\n");
    return NDIS_STATUS_FAILURE;
}

static
VOID
IwlPhyDbFreeEntry(IWL_PHY_DB_ENTRY *Entry)
{
    if (Entry->Data)
        ExFreePoolWithTag(Entry->Data, IWL_TAG);
    Entry->Data = NULL;
    Entry->Size = 0;
}

VOID
IwlPhyDbFree(IWL_DEVICE *Dev)
{
    IWL_PHY_DB *Db = &Dev->PhyDb;
    ULONG i;

    IwlPhyDbFreeEntry(&Db->Cfg);
    IwlPhyDbFreeEntry(&Db->CalibNch);
    for (i = 0; i < IWL_PHY_DB_PAPD_GROUPS; i++)
        IwlPhyDbFreeEntry(&Db->Papd[i]);
    for (i = 0; i < IWL_PHY_DB_TXP_GROUPS; i++)
        IwlPhyDbFreeEntry(&Db->Txp[i]);
}

/*
 * iwl_phy_db_set_section, from the Rx DPC. Payload is the CALIB_RES_NOTIF_PHY_DB notification
 * body: type, length, then the section (whose first word is the group id for PAPD and TXP).
 */
static
VOID
IwlPhyDbSetSection(IWL_DEVICE *Dev, const UCHAR *Payload, ULONG Length)
{
    IWL_PHY_DB *Db = &Dev->PhyDb;
    IWL_PHY_DB_ENTRY *Entry;
    USHORT Type, Size, Group = 0;
    PUCHAR Copy;

    if (Length < 4)
        return;
    Type = (USHORT)(Payload[0] | (Payload[1] << 8));
    Size = (USHORT)(Payload[2] | (Payload[3] << 8));
    if (Length < 4UL + Size)
        return;

    if ((Type == IWL_PHY_DB_CALIB_CHG_PAPD || Type == IWL_PHY_DB_CALIB_CHG_TXP) && Size >= 2)
        Group = (USHORT)(Payload[4] | (Payload[5] << 8));

    switch (Type)
    {
        case IWL_PHY_DB_CFG:
            Entry = &Db->Cfg;
            break;
        case IWL_PHY_DB_CALIB_NCH:
            Entry = &Db->CalibNch;
            break;
        case IWL_PHY_DB_CALIB_CHG_PAPD:
            Entry = Group < IWL_PHY_DB_PAPD_GROUPS ? &Db->Papd[Group] : NULL;
            break;
        case IWL_PHY_DB_CALIB_CHG_TXP:
            Entry = Group < IWL_PHY_DB_TXP_GROUPS ? &Db->Txp[Group] : NULL;
            break;
        default:
            Entry = NULL;
            break;
    }

    if (!Entry)
    {
        DPRINT1("IWL7000: PHY DB section type %u group %u not stored\n", Type, Group);
        return;
    }

    Copy = Size ? ExAllocatePoolWithTag(NonPagedPool, Size, IWL_TAG) : NULL;
    if (Size && !Copy)
        return;
    if (Size)
        RtlCopyMemory(Copy, Payload + 4, Size);

    IwlPhyDbFreeEntry(Entry);
    Entry->Data = Copy;
    Entry->Size = Size;
}

/* Notifications of the INIT image that the Rx DPC passes on */
VOID
IwlCalibHandleNotification(IWL_DEVICE *Dev, const UCHAR *Packet, ULONG Length)
{
    if (Packet[5] != 0)
        return;

    if (Packet[4] == IWL_NTFY_CALIB_RES_PHY_DB)
        IwlPhyDbSetSection(Dev, Packet + 8, Length - 8);
    else if (Packet[4] == IWL_NTFY_INIT_COMPLETE)
        InterlockedExchange(&Dev->InitComplete, 1);
}

static
NDIS_STATUS
IwlPhyDbSendEntry(IWL_DEVICE *Dev, USHORT Type, const IWL_PHY_DB_ENTRY *Entry)
{
    UCHAR Cmd[4];

    Cmd[0] = (UCHAR)Type;
    Cmd[1] = (UCHAR)(Type >> 8);
    Cmd[2] = (UCHAR)Entry->Size;
    Cmd[3] = (UCHAR)(Entry->Size >> 8);
    return IwlSendCommand(Dev, IWL_CMD_PHY_DB, Cmd, sizeof(Cmd), Entry->Data, Entry->Size, NULL, 0, NULL);
}

/*
 * iwl_send_phy_db_data: CFG and the non-channel section always (even if empty), then the PAPD and
 * TXP groups that the INIT image reported, in group order.
 */
NDIS_STATUS
IwlPhyDbSend(IWL_DEVICE *Dev)
{
    IWL_PHY_DB *Db = &Dev->PhyDb;
    NDIS_STATUS Status;
    ULONG i;

    Status = IwlPhyDbSendEntry(Dev, IWL_PHY_DB_CFG, &Db->Cfg);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlPhyDbSendEntry(Dev, IWL_PHY_DB_CALIB_NCH, &Db->CalibNch);

    for (i = 0; Status == NDIS_STATUS_SUCCESS && i < IWL_PHY_DB_PAPD_GROUPS; i++)
        if (Db->Papd[i].Size)
            Status = IwlPhyDbSendEntry(Dev, IWL_PHY_DB_CALIB_CHG_PAPD, &Db->Papd[i]);

    for (i = 0; Status == NDIS_STATUS_SUCCESS && i < IWL_PHY_DB_TXP_GROUPS; i++)
        if (Db->Txp[i].Size)
            Status = IwlPhyDbSendEntry(Dev, IWL_PHY_DB_CALIB_CHG_TXP, &Db->Txp[i]);

    return Status;
}
