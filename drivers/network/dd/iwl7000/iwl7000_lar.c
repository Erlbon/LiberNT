/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     Device power and location aware regulatory (LAR) setup, ported from
 *              iwl_mvm_power_update_device, iwl_mvm_init_mcc and iwl_mvm_update_mcc
 * COPYRIGHT:   Copyright 2026 Erlbon
 *              Parts copyright Intel, see COPYING.iwlwifi
 */

#include "iwl7000.h"

#define IWL_CMD_POWER_TABLE         0x77
#define IWL_DEVICE_POWER_SAVE_ENA   0x0001
#define IWL_CMD_MCC_UPDATE          0xC8
#define IWL_MCC_SOURCE_GET_CURRENT  0x10
#define IWL_MCC_ZZ                  0x5A5A      /* "ZZ": the firmware's NVM default profile */
#define IWL_MCC_WORLD               0x3030      /* "00" */
#define IWL_NVM_CHANNEL_VALID       0x0001

/* struct iwl_mcc_update_resp_v3, LAR_UPDATE_MCC_CMD_RESP_S_VER_3: the header before the channel flags */
#define IWL_MCC_RESP_V3_HEADER      16
#define IWL_MCC_RESP_MCC            4
#define IWL_MCC_RESP_N_CHANNELS     12
#define IWL_MCC_RESP_MAX            (IWL_MCC_RESP_V3_HEADER + 4 * IWL_NVM_NUM_CHANNELS_EXT)

static
ULONG
IwlLe32(const UCHAR *Data)
{
    return Data[0] | (Data[1] << 8) | (Data[2] << 16) | ((ULONG)Data[3] << 24);
}

/* iwl_mvm_power_update_device, with power save enabled as Linux does by default */
NDIS_STATUS
IwlSendDevicePower(IWL_DEVICE *Dev)
{
    UCHAR Cmd[4] = { IWL_DEVICE_POWER_SAVE_ENA, 0, 0, 0 };

    return IwlSendCommand(Dev, IWL_CMD_POWER_TABLE, Cmd, sizeof(Cmd), NULL, 0, NULL, 0, NULL);
}

/*
 * iwl_mvm_init_mcc with no stored country: ask the firmware for its current profile ("ZZ"; the
 * firmware supports API_WIFI_MCC_UPDATE, so the source is GET_CURRENT) and keep the per-channel
 * flags, one per channel of the NVM's list. The response is version 3: the firmware does not
 * advertise MCC_UPDATE_11AX_SUPPORT. No BIOS country is read.
 */
NDIS_STATUS
IwlInitMcc(IWL_DEVICE *Dev)
{
    UCHAR Cmd[28] = {0};            /* struct iwl_mcc_update_cmd: mcc, source_id, reserved, key, reserved2[20] */
    PUCHAR Resp;
    ULONG RespLength = 0;
    ULONG Channels, Index, Valid = 0;
    USHORT Mcc;
    NDIS_STATUS Status;

    if (Dev->LarDisabled)
        return NDIS_STATUS_SUCCESS;

    Cmd[0] = (UCHAR)IWL_MCC_ZZ;
    Cmd[1] = (UCHAR)(IWL_MCC_ZZ >> 8);
    Cmd[2] = IWL_MCC_SOURCE_GET_CURRENT;

    Resp = ExAllocatePoolWithTag(NonPagedPool, IWL_MCC_RESP_MAX, IWL_TAG);
    if (!Resp)
        return NDIS_STATUS_RESOURCES;

    Status = IwlSendCommand(Dev, IWL_CMD_MCC_UPDATE, Cmd, sizeof(Cmd), NULL, 0, Resp, IWL_MCC_RESP_MAX, &RespLength);
    if (Status != NDIS_STATUS_SUCCESS)
        goto Done;

    Channels = IwlLe32(Resp + IWL_MCC_RESP_N_CHANNELS);
    if (RespLength < IWL_MCC_RESP_V3_HEADER || Channels > IWL_NVM_CHANNELS(Dev) ||
        RespLength != IWL_MCC_RESP_V3_HEADER + 4 * Channels)
    {
        DPRINT1("IWL7000: unexpected MCC response: %lu bytes, %lu channels\n", RespLength, Channels);
        Status = NDIS_STATUS_FAILURE;
        goto Done;
    }

    /* A firmware that reports 0 means the world domain */
    Mcc = (USHORT)(Resp[IWL_MCC_RESP_MCC] | (Resp[IWL_MCC_RESP_MCC + 1] << 8));
    Dev->Mcc = Mcc ? Mcc : IWL_MCC_WORLD;

    RtlZeroMemory(Dev->ChannelFlags, sizeof(Dev->ChannelFlags));
    for (Index = 0; Index < Channels; Index++)
    {
        Dev->ChannelFlags[Index] = (USHORT)IwlLe32(Resp + IWL_MCC_RESP_V3_HEADER + 4 * Index);
        if (Dev->ChannelFlags[Index] & IWL_NVM_CHANNEL_VALID)
            Valid++;
    }
    DPRINT1("IWL7000: MCC '%c%c', status %lu, %lu of %lu channels valid\n", Dev->Mcc >> 8, Dev->Mcc & 0xFF,
            IwlLe32(Resp), Valid, Channels);

Done:
    ExFreePoolWithTag(Resp, IWL_TAG);
    return Status;
}
