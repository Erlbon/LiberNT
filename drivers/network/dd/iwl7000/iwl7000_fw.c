/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     Firmware (.ucode TLV) file parser, ported from iwl_parse_tlv_firmware
 *              in the Linux iwlwifi driver (iwl-drv.c, fw_file.h)
 * COPYRIGHT:   Copyright 2026 Erlbon
 *              Parts copyright Intel, see COPYING.iwlwifi
 */

#include "iwl7000_fw.h"

#define IWL_TLV_UCODE_MAGIC     0x0a4c5749
#define IWL_FW_HUMAN_READABLE   64

#define IWL_UCODE_TLV_FLAGS         18
#define IWL_UCODE_TLV_SEC_RT        19
#define IWL_UCODE_TLV_SEC_INIT      20
#define IWL_UCODE_TLV_DEF_CALIB     22
#define IWL_UCODE_TLV_PHY_SKU       23
#define IWL_UCODE_TLV_API_CHANGES_SET       29
#define IWL_UCODE_TLV_ENABLED_CAPABILITIES  30
#define IWL_UCODE_TLV_SECURE_SEC_RT     24
#define IWL_UCODE_TLV_SECURE_SEC_INIT   25
#define IWL_UCODE_TLV_NUM_OF_CPU    27
#define IWL_UCODE_TLV_PAGING        32

/* zero, magic, human_readable[64], ver, build, ignore (u64) */
#define IWL_TLV_HEADER_SIZE         (4 + 4 + IWL_FW_HUMAN_READABLE + 4 + 4 + 8)

static
ULONG
IwlLe32(const UCHAR *p)
{
    return (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24);
}

static
int
IwlStoreSection(
    IWL_FW_IMAGE *Image,
    const UCHAR *Data,
    ULONG Length)
{
    IWL_FW_SECTION *Section;

    if (Length < sizeof(ULONG) || Image->NumSections >= IWL_FW_MAX_SECTIONS)
        return -1;

    Section = &Image->Sections[Image->NumSections++];
    Section->Offset = IwlLe32(Data);
    Section->Data = Data + sizeof(ULONG);
    Section->Length = Length - sizeof(ULONG);
    return 0;
}

int
IwlParseFirmware(
    const UCHAR *Raw,
    SIZE_T Length,
    IWL_FIRMWARE *Fw)
{
    SIZE_T Remaining;
    const UCHAR *Cursor;
    ULONG i;

    for (i = 0; i < sizeof(*Fw); i++)
        ((UCHAR *)Fw)[i] = 0;

    if (Length < IWL_TLV_HEADER_SIZE || IwlLe32(Raw) != 0 || IwlLe32(Raw + 4) != IWL_TLV_UCODE_MAGIC)
        return -1;

    Fw->UcodeVersion = IwlLe32(Raw + 8 + IWL_FW_HUMAN_READABLE);
    Fw->Build = IwlLe32(Raw + 12 + IWL_FW_HUMAN_READABLE);

    Cursor = Raw + IWL_TLV_HEADER_SIZE;
    Remaining = Length - IWL_TLV_HEADER_SIZE;

    while (Remaining >= 8)
    {
        ULONG Type = IwlLe32(Cursor);
        ULONG TlvLength = IwlLe32(Cursor + 4);
        const UCHAR *Data = Cursor + 8;

        Remaining -= 8;
        if (TlvLength > Remaining || (TlvLength + 3) / 4 * 4 > Remaining)
            return -1;

        Remaining -= (TlvLength + 3) / 4 * 4;
        Cursor = Data + (TlvLength + 3) / 4 * 4;

        switch (Type)
        {
            case IWL_UCODE_TLV_FLAGS:
                if (TlvLength < 4 || TlvLength % 4)
                    return -1;
                Fw->Flags = IwlLe32(Data);
                break;

            case IWL_UCODE_TLV_PHY_SKU:
                if (TlvLength != 4)
                    return -1;
                Fw->PhyConfig = IwlLe32(Data);
                break;

            case IWL_UCODE_TLV_DEF_CALIB:
                /* The file also has an entry for the WoWLAN image, which is not used */
                if (TlvLength != 12)
                    return -1;
                if (IwlLe32(Data) < IwlUcodeTypeMax)
                {
                    Fw->DefaultCalib[IwlLe32(Data)].FlowTrigger = IwlLe32(Data + 4);
                    Fw->DefaultCalib[IwlLe32(Data)].EventTrigger = IwlLe32(Data + 8);
                }
                break;

            case IWL_UCODE_TLV_API_CHANGES_SET:
                if (TlvLength != 8)
                    return -1;
                if (IwlLe32(Data) < IWL_FW_CAPA_WORDS)
                    Fw->Api[IwlLe32(Data)] |= IwlLe32(Data + 4);
                break;

            case IWL_UCODE_TLV_ENABLED_CAPABILITIES:
                if (TlvLength != 8)
                    return -1;
                if (IwlLe32(Data) < IWL_FW_CAPA_WORDS)
                    Fw->Capa[IwlLe32(Data)] |= IwlLe32(Data + 4);
                break;

            case IWL_UCODE_TLV_SEC_RT:
            case IWL_UCODE_TLV_SECURE_SEC_RT:
                if (IwlStoreSection(&Fw->Images[IwlUcodeRegular], Data, TlvLength))
                    return -1;
                break;

            case IWL_UCODE_TLV_SEC_INIT:
            case IWL_UCODE_TLV_SECURE_SEC_INIT:
                if (IwlStoreSection(&Fw->Images[IwlUcodeInit], Data, TlvLength))
                    return -1;
                break;

            case IWL_UCODE_TLV_NUM_OF_CPU:
                if (TlvLength != 4)
                    return -1;
                switch (IwlLe32(Data))
                {
                    case 1:
                        break;
                    case 2:
                        Fw->Images[IwlUcodeRegular].DualCpu = 1;
                        Fw->Images[IwlUcodeInit].DualCpu = 1;
                        break;
                    default:
                        return -1;
                }
                break;

            case IWL_UCODE_TLV_PAGING:
                if (TlvLength != 4 || IwlLe32(Data) % IWL_FW_PAGING_SIZE ||
                    IwlLe32(Data) > IWL_FW_PAGING_MAX_BLOCKS * IWL_FW_PAGING_BLOCK_SIZE)
                    return -1;
                Fw->Images[IwlUcodeRegular].PagingMemSize = IwlLe32(Data);
                break;

            default:
                break;
        }
    }

    return 0;
}
