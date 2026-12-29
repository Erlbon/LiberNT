/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     Firmware (.ucode TLV) file parser interface
 * COPYRIGHT:   Copyright 2026 Erlbon
 *              Parts copyright Intel, see COPYING.iwlwifi
 */

#pragma once

#ifdef IWL_HOST_TEST
#include <stddef.h>
#include <stdint.h>
typedef uint8_t UCHAR;
typedef uint32_t ULONG;
typedef int BOOLEAN;
typedef size_t SIZE_T;
#else
#include <ntddk.h>
#endif

#define IWL_FW_MAX_SECTIONS         64

/* Paged firmware (fw/img.h): 4 KB pages in blocks of 8, at most 32 blocks */
#define IWL_FW_PAGING_SIZE          0x1000
#define IWL_FW_PAGING_BLOCK_SIZE    0x8000
#define IWL_FW_PAGING_MAX_BLOCKS    32

/* Offsets that stand in for a section's device address in the section list */
#define IWL_CPU1_CPU2_SEPARATOR_SECTION 0xFFFFCCCC
#define IWL_PAGING_SEPARATOR_SECTION    0xAAAABBBB

typedef enum _IWL_UCODE_TYPE
{
    IwlUcodeRegular,
    IwlUcodeInit,
    IwlUcodeTypeMax
} IWL_UCODE_TYPE;

typedef struct _IWL_FW_SECTION
{
    const UCHAR *Data;
    ULONG Length;
    ULONG Offset;
} IWL_FW_SECTION;

typedef struct _IWL_FW_IMAGE
{
    IWL_FW_SECTION Sections[IWL_FW_MAX_SECTIONS];
    ULONG NumSections;
    BOOLEAN DualCpu;
    ULONG PagingMemSize;
} IWL_FW_IMAGE;

/* Capability bit n (IWL_UCODE_TLV_CAPA_*) is bit (n % 32) of Capa[n / 32]; only those below 128 are kept */
#define IWL_FW_CAPA_WORDS           4
#define IWL_UCODE_TLV_CAPA_BT_MPLUT_SUPPORT 67
#define IWL_UCODE_TLV_CAPA_UMAC_SCAN        2
#define IWL_UCODE_TLV_CAPA_DS_PARAM_SET_IE_SUPPORT  9
#define IWL_UCODE_TLV_CAPA_SOC_LATENCY_SUPPORT      37

/* API flag n (IWL_UCODE_TLV_API_*) is bit (n % 32) of Api[n / 32] */
#define IWL_UCODE_TLV_API_STA_TYPE          30
#define IWL_UCODE_TLV_API_BEACON_FILTER_V4  47
#define IWL_FW_HAS_BIT(Words, Bit)          ((((Words)[(Bit) / 32]) >> ((Bit) % 32)) & 1)

#define IWL_FW_PHY_CFG_TX_CHAIN_POS 16
#define IWL_FW_PHY_CFG_RX_CHAIN_POS 20

typedef struct _IWL_FW_CALIB
{
    ULONG FlowTrigger;
    ULONG EventTrigger;
} IWL_FW_CALIB;

typedef struct _IWL_FIRMWARE
{
    ULONG UcodeVersion;
    ULONG Build;
    ULONG Flags;
    ULONG PhyConfig;
    ULONG Capa[IWL_FW_CAPA_WORDS];
    ULONG Api[IWL_FW_CAPA_WORDS];
    IWL_FW_CALIB DefaultCalib[IwlUcodeTypeMax];
    IWL_FW_IMAGE Images[IwlUcodeTypeMax];
} IWL_FIRMWARE;

/* Sections point into Raw, which must stay valid for as long as Fw is used. */
int
IwlParseFirmware(
    const UCHAR *Raw,
    SIZE_T Length,
    IWL_FIRMWARE *Fw);
