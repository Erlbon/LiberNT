/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     NVM read through NVM_ACCESS_CMD and the MAC address, ported from
 *              iwl_nvm_read_chunk and iwl_nvm_read_section in mvm/nvm.c and iwl_set_hw_address
 *              in iwl-nvm-parse.c (the non-8000 path)
 * COPYRIGHT:   Copyright 2026 Erlbon
 *              Parts copyright Intel, see COPYING.iwlwifi
 */

#include "iwl7000.h"

#define IWL_NVM_ACCESS_CMD          0x88
#define IWL_NVM_READ                0
#define IWL_NVM_TARGET_CACHE        0
#define IWL_NVM_CHUNK_SIZE          2048
#define IWL_NVM_RESP_HEADER_SIZE    8
#define IWL_NVM_NOT_VALID_ADDRESS   1
#define IWL_NVM_SIZE_MAX            (16 * 512 * sizeof(USHORT))
#define IWL_NVM_HW_SECTION          0
#define IWL_NVM_HW_ADDR_WORD        0x15
#define IWL_NVM_SW_SECTION          1
#define IWL_NVM_RADIO_CFG_WORD      1
#define IWL_NVM_PHY_SKU_SECTION     12
#define IWL_NVM_REGULATORY_SECTION  3
#define IWL_NVM_LAR_WORD_OLD        0x4C7       /* below NVM version 0xE39 */
#define IWL_NVM_LAR_WORD            0x507
#define IWL_NVM_LAR_VERSION         0xE39
#define IWL_NVM_LAR_ENABLED         0x7

static
USHORT
IwlLe16(const UCHAR *Bytes)
{
    return (USHORT)(Bytes[0] | (Bytes[1] << 8));
}

/*
 * Read one NVM section into Buffer. Returns the number of bytes read in *Length. A section that
 * the firmware does not have fails at offset 0.
 */
static
NDIS_STATUS
IwlReadNvmSection(IWL_DEVICE *Dev, USHORT Section, PUCHAR Buffer, ULONG BufferSize, PULONG Length)
{
    PUCHAR Resp;
    ULONG Offset = 0;
    NDIS_STATUS Status = NDIS_STATUS_SUCCESS;

    /* The Rx DPC copies the response in, so it must not be pageable */
    Resp = ExAllocatePoolWithTag(NonPagedPool, IWL_NVM_RESP_HEADER_SIZE + IWL_NVM_CHUNK_SIZE, IWL_TAG);
    if (!Resp)
        return NDIS_STATUS_RESOURCES;

    for (;;)
    {
        UCHAR Cmd[8];
        ULONG RespLen;
        USHORT RespOffset, Bytes, RespStatus;

        if (Offset + IWL_NVM_CHUNK_SIZE > BufferSize)
        {
            Status = NDIS_STATUS_BUFFER_OVERFLOW;
            break;
        }

        Cmd[0] = IWL_NVM_READ;
        Cmd[1] = IWL_NVM_TARGET_CACHE;
        Cmd[2] = (UCHAR)Section;
        Cmd[3] = (UCHAR)(Section >> 8);
        Cmd[4] = (UCHAR)Offset;
        Cmd[5] = (UCHAR)(Offset >> 8);
        Cmd[6] = (UCHAR)IWL_NVM_CHUNK_SIZE;
        Cmd[7] = (UCHAR)(IWL_NVM_CHUNK_SIZE >> 8);

        Status = IwlSendCommand(Dev, IWL_NVM_ACCESS_CMD, Cmd, sizeof(Cmd), NULL, 0,
                                Resp, IWL_NVM_RESP_HEADER_SIZE + IWL_NVM_CHUNK_SIZE, &RespLen);
        if (Status != NDIS_STATUS_SUCCESS)
            break;
        if (RespLen < IWL_NVM_RESP_HEADER_SIZE)
        {
            Status = NDIS_STATUS_FAILURE;
            break;
        }

        RespOffset = IwlLe16(Resp);
        Bytes = IwlLe16(Resp + 2);
        RespStatus = IwlLe16(Resp + 6);

        if (RespStatus)
        {
            /* NOT_VALID_ADDRESS after some data was read: the section ended on a chunk boundary */
            if (Offset && RespStatus == IWL_NVM_NOT_VALID_ADDRESS)
                break;
            Status = NDIS_STATUS_FAILURE;
            break;
        }

        if (RespOffset != Offset || Bytes > IWL_NVM_CHUNK_SIZE || RespLen < IWL_NVM_RESP_HEADER_SIZE + Bytes)
        {
            DPRINT1("IWL7000: NVM response invalid (offset %u, %u bytes)\n", RespOffset, Bytes);
            Status = NDIS_STATUS_FAILURE;
            break;
        }

        RtlCopyMemory(Buffer + Offset, Resp + IWL_NVM_RESP_HEADER_SIZE, Bytes);
        Offset += Bytes;
        if (Bytes < IWL_NVM_CHUNK_SIZE)
            break;
    }

    ExFreePoolWithTag(Resp, IWL_TAG);
    *Length = Offset;
    return Status;
}

/* is_valid_ether_addr: not multicast, not all zero */
static
BOOLEAN
IwlValidMacAddress(const UCHAR *Address)
{
    return !(Address[0] & 1) && (Address[0] | Address[1] | Address[2] | Address[3] | Address[4] | Address[5]);
}

/* iwl_flip_hw_address on a pair of MAC address registers */
static
VOID
IwlReadMacRegisters(IWL_DEVICE *Dev, ULONG Reg0, ULONG Reg1)
{
    ULONG Addr0 = IwlRead32(Dev, Reg0);
    ULONG Addr1 = IwlRead32(Dev, Reg1);

    Dev->MacAddress[0] = (UCHAR)(Addr0 >> 24);
    Dev->MacAddress[1] = (UCHAR)(Addr0 >> 16);
    Dev->MacAddress[2] = (UCHAR)(Addr0 >> 8);
    Dev->MacAddress[3] = (UCHAR)Addr0;
    Dev->MacAddress[4] = (UCHAR)(Addr1 >> 8);
    Dev->MacAddress[5] = (UCHAR)Addr1;
}

/*
 * The extended NVM of the 9000 family: the MAC address is in registers, the one the board maker
 * fused before the one in the OTP (iwl_set_hw_address_from_csr), and the PHY SKU section starts
 * with the 32-bit radio configuration. The regulatory section says whether the firmware keeps the
 * channel rules (LAR); if not, the channel flags at its start apply (iwl_parse_nvm_data).
 */
static
NDIS_STATUS
IwlReadNvm9000(IWL_DEVICE *Dev, PUCHAR Nvm)
{
    ULONG Length, RadioCfg, LarWord, i;
    NDIS_STATUS Status;

    IwlReadMacRegisters(Dev, IWL_CSR_MAC_ADDR0_STRAP, IWL_CSR_MAC_ADDR1_STRAP);
    if (!IwlValidMacAddress(Dev->MacAddress))
        IwlReadMacRegisters(Dev, IWL_CSR_MAC_ADDR0_OTP, IWL_CSR_MAC_ADDR1_OTP);
    if (!IwlValidMacAddress(Dev->MacAddress))
    {
        DPRINT1("IWL7000: no valid MAC address in the registers\n");
        return NDIS_STATUS_FAILURE;
    }

    Status = IwlReadNvmSection(Dev, IWL_NVM_PHY_SKU_SECTION, Nvm, IWL_NVM_SIZE_MAX, &Length);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;
    if (Length < sizeof(ULONG))
        return NDIS_STATUS_FAILURE;

    RadioCfg = IwlGet32(Nvm);
    Dev->NvmValidTxAnt = (RadioCfg >> 24) & 0xF;
    Dev->NvmValidRxAnt = (RadioCfg >> 28) & 0xF;

    Status = IwlReadNvmSection(Dev, IWL_NVM_SW_SECTION, Nvm, IWL_NVM_SIZE_MAX, &Length);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;
    if (Length < sizeof(ULONG))
        return NDIS_STATUS_FAILURE;
    LarWord = IwlGet32(Nvm) < IWL_NVM_LAR_VERSION ? IWL_NVM_LAR_WORD_OLD : IWL_NVM_LAR_WORD;

    Status = IwlReadNvmSection(Dev, IWL_NVM_REGULATORY_SECTION, Nvm, IWL_NVM_SIZE_MAX, &Length);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;
    if (Length < (LarWord + 1) * sizeof(USHORT))
    {
        DPRINT1("IWL7000: the regulatory NVM section has only %lu bytes\n", Length);
        return NDIS_STATUS_FAILURE;
    }

    Dev->LarDisabled = !(IwlLe16(Nvm + LarWord * sizeof(USHORT)) & IWL_NVM_LAR_ENABLED);
    if (Dev->LarDisabled)
    {
        DPRINT1("IWL7000: the NVM gives the channel rules\n");
        for (i = 0; i < IWL_NVM_NUM_CHANNELS_EXT; i++)
            Dev->ChannelFlags[i] = IwlLe16(Nvm + i * sizeof(USHORT));
    }
    return NDIS_STATUS_SUCCESS;
}

/*
 * Reads the HW section, where the base MAC address is at word 0x15 with the bytes swapped within
 * each word, and the SW section, which holds the radio configuration.
 */
NDIS_STATUS
IwlReadNvm(IWL_DEVICE *Dev)
{
    PUCHAR Nvm;
    ULONG Length;
    const UCHAR *Words;
    NDIS_STATUS Status;

    Nvm = ExAllocatePoolWithTag(PagedPool, IWL_NVM_SIZE_MAX, IWL_TAG);
    if (!Nvm)
        return NDIS_STATUS_RESOURCES;

    if (Dev->Is9000)
    {
        Status = IwlReadNvm9000(Dev, Nvm);
        ExFreePoolWithTag(Nvm, IWL_TAG);
        return Status;
    }

    Status = IwlReadNvmSection(Dev, IWL_NVM_HW_SECTION, Nvm, IWL_NVM_SIZE_MAX, &Length);
    if (Status == NDIS_STATUS_SUCCESS)
    {
        Words = Nvm + IWL_NVM_HW_ADDR_WORD * sizeof(USHORT);

        if (Length < IWL_NVM_HW_ADDR_WORD * sizeof(USHORT) + 6)
        {
            Status = NDIS_STATUS_FAILURE;
        }
        else
        {
            Dev->MacAddress[0] = Words[1];
            Dev->MacAddress[1] = Words[0];
            Dev->MacAddress[2] = Words[3];
            Dev->MacAddress[3] = Words[2];
            Dev->MacAddress[4] = Words[5];
            Dev->MacAddress[5] = Words[4];

            if (!IwlValidMacAddress(Dev->MacAddress))
            {
                DPRINT1("IWL7000: no valid MAC address in the NVM\n");
                Status = NDIS_STATUS_FAILURE;
            }
        }
    }

    /* The SW section holds the radio configuration; its word 1 has the valid chains in bits 8-15 */
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlReadNvmSection(Dev, IWL_NVM_SW_SECTION, Nvm, IWL_NVM_SIZE_MAX, &Length);
    if (Status == NDIS_STATUS_SUCCESS)
    {
        if (Length < (IWL_NVM_RADIO_CFG_WORD + 1) * sizeof(USHORT))
        {
            Status = NDIS_STATUS_FAILURE;
        }
        else
        {
            USHORT RadioCfg = IwlLe16(Nvm + IWL_NVM_RADIO_CFG_WORD * sizeof(USHORT));

            Dev->NvmValidTxAnt = (RadioCfg >> 8) & 0xF;
            Dev->NvmValidRxAnt = (RadioCfg >> 12) & 0xF;
        }
    }

    ExFreePoolWithTag(Nvm, IWL_TAG);
    return Status;
}
