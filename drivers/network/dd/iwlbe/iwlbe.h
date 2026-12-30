/*
 * PROJECT:     LiberNT Intel Wi-Fi 7 BE201 miniport
 * LICENSE:     GPL-2.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     Registers, structures shared with the card, and internal interfaces.
 *              The definitions are from the Linux iwlwifi headers iwl-csr.h, iwl-prph.h, fw/file.h,
 *              fw/api/ctxt-info.h, fw/api/ctxt-info-v2.h and fw/api/alive.h.
 * COPYRIGHT:   Copyright 2026 LiberNT
 *              Parts copyright Intel, see COPYING.iwlwifi
 */

#pragma once

#include <ntddk.h>
#include <ndis.h>
#include <ntstrsafe.h>

#define NDEBUG
#include <debug.h>

#define IWLBE_TAG 'eBwI'

#define CSR_BOOT_CTRL               0x000   /* also CSR_HW_IF_CONFIG */
#define CSR_HW_IF_CONFIG            0x000
#define CSR_INT                     0x008
#define CSR_INT_MASK                0x00C
#define CSR_FH_INT_STATUS           0x010
#define CSR_GP_CNTRL                0x024
#define CSR_HW_REV                  0x028
#define CSR_FUNC_SCRATCH            0x02C
#define CSR_MAC_ADDR_OTP            0x030
#define CSR_MAC_ADDR_STRAP          0x038
#define CSR_GIO                     0x03C
#define CSR_UCODE_DRV_GP1_CLR       0x05C
#define CSR_MBOX_SET                0x088
#define CSR_HW_RF_ID                0x09C
#define CSR_MAC_SHADOW_CTRL         0x0A8
#define CSR_GIO_CHICKEN_BITS        0x100
#define CSR_CTXT_INFO_ADDR          0x118
#define CSR_IML_DATA_ADDR           0x120
#define CSR_IML_SIZE                0x128
#define CSR_DOORBELL_VECTOR         0x130
#define CSR_DBG_HPET_MEM            0x240
#define CSR_DBG_LINK_PWR_MGMT       0x250
#define HBUS_TARG_PRPH_WADDR        0x444
#define HBUS_TARG_PRPH_RADDR        0x448
#define HBUS_TARG_PRPH_WDAT         0x44C
#define HBUS_TARG_PRPH_RDAT         0x450
#define HBUS_TARG_WRPTR             0x460
#define CSR_MSIX_HW_INT_CAUSES      0x2808
#define IWLBE_REGISTERS_LENGTH      0x2C00

#define CSR_AUTO_FUNC_BOOT_ENA      0x00000002
#define CSR_HW_IF_HAP_WAKE          0x00080000
#define CSR_HW_IF_PCI_OWN_SET       0x00400000
#define CSR_HW_IF_WAKE_ME           0x08000000
#define CSR_INT_ALIVE               0x00000001  /* the same bits in CSR_INT and CSR_MSIX_HW_INT_CAUSES */
#define CSR_INT_RESET_DONE          0x00000004
#define CSR_GP_MAC_INIT             0x00000040
#define CSR_GP_ROM_START            0x00000080
#define CSR_GP_MAC_STATUS           0x00100000
#define CSR_GP_MAC_ACCESS_REQ       0x00200000
#define CSR_GP_RADIO_ALLOWED        0x08000000
#define CSR_GP_MASTER_DISABLED      0x10000000
#define CSR_GP_MASTER_DISABLE_REQ   0x20000000
#define CSR_GP_SW_RESET             0x80000000
#define CSR_FUNC_SCRATCH_INIT       0x01010101
#define CSR_GIO_L0S_DISABLED        0x00000002
#define CSR_GP1_RFKILL              0x00000002
#define CSR_GP1_CMD_BLOCKED         0x00000004
#define CSR_MBOX_OS_ALIVE           0x00000020
#define CSR_MAC_SHADOW_ALL          0x800FFFFF
#define CSR_GIO_L1A_NO_L0S_RX       0x00800000
#define CSR_DOORBELL_RESET          0x00000003
#define CSR_DBG_HPET_MEM_VAL        0xFFFF0000
#define CSR_LINK_PWR_MGMT_DISABLED  0x80000000
#define HBUS_TARG_WRPTR_RX_Q0       (512 << 16)

/* Periphery registers; the UMAC ones include the 0x300000 this MAC family adds */
#define PRPH_CNVI_AUX_MISC_CHIP     0xA200B0
#define PRPH_SD_REG_VER_GEN2        0xA2B800
#define PRPH_WFPM_CTRL              0xD03030
#define PRPH_WFPM_CTRL_MAC_OWNER    0x80000000
#define PRPH_WFPM_OTP_CFG1          0xD03098
#define PRPH_WFPM_LMAC1_PD          0xD0338C
#define PRPH_UMAG_SB_CPU_1_STATUS   0xD038C0
#define PRPH_UMAG_SB_CPU_2_STATUS   0xD038C4
#define PRPH_UREG_CHICK             0xD05C00
#define PRPH_UREG_CHICK_MSI_ENABLE  0x01000000
#define PRPH_UREG_UMAC_CURRENT_PC   0xD05C18

#define IWLBE_MAC_TYPE_BZ           0x46
#define IWLBE_MAC_TYPE_BZ_W         0x4B
#define IWLBE_CNV_TYPE_BZ_U         0x930
#define IWLBE_CRF_TYPE_FM           0x910
#define IWLBE_RF_TYPE_FM            0x112
#define IWLBE_RF_ID_CDB             0x10000000

#define IWLBE_MAX_SECTIONS          64
#define IWLBE_RX_RING               4096
#define IWLBE_RX_BUFFERS            64
#define IWLBE_RX_BUFFER_SIZE        4096
#define IWLBE_CMD_RING              128
#define IWLBE_ALIVE_OK              0xCAFE

typedef enum { IwlBeLmac, IwlBeUmac, IwlBePaging, IwlBeParts } IWLBE_PART;

typedef struct
{
    const UCHAR *Data;
    ULONG Length;
} IWLBE_SECTION;

typedef struct
{
    IWLBE_SECTION Loader;       /* IML, the image loader */
    IWLBE_SECTION Sections[IwlBeParts][IWLBE_MAX_SECTIONS];
    ULONG Count[IwlBeParts];
} IWLBE_FIRMWARE;

#pragma pack(push, 1)

typedef struct
{
    USHORT Version;
    USHORT Size;
    ULONG Config;
    ULONGLONG PrphInfo;
    ULONGLONG CrHeadIndex;
    ULONGLONG TrTailIndex;
    ULONGLONG CrTailIndex;
    ULONGLONG TrHeadIndex;
    USHORT CrIndexSize;
    USHORT TrIndexSize;
    ULONGLONG CommandRing;
    ULONGLONG UsedRing;
    USHORT CommandRingSize;
    USHORT UsedRingSize;
    USHORT Vectors[4];
    UCHAR OptionalSizes[4];
    USHORT ControlFlags;
    USHORT PrphInfoVector;
    ULONGLONG Scratch;
    ULONG ScratchSize;
    ULONG Reserved;
} IWLBE_CONTEXT_INFO;           /* struct iwl_context_info_v2 */
C_ASSERT(sizeof(IWLBE_CONTEXT_INFO) == 104);

typedef struct
{
    USHORT MacId;
    USHORT Version;
    USHORT Size;
    USHORT Reserved0;
    ULONG ControlFlags;
    ULONG ControlFlagsExt;
    UCHAR Pnvm[16];
    UCHAR Hwm[16];
    ULONGLONG FreeRing;
    ULONG Reserved1;
    UCHAR ReducePower[16];
    ULONG StepConfig[2];
    UCHAR Reserved2[12];
    ULONG Reserved3[7];
    ULONGLONG UmacImage[IWLBE_MAX_SECTIONS];
    ULONGLONG LmacImage[IWLBE_MAX_SECTIONS];
    ULONGLONG PagingImage[IWLBE_MAX_SECTIONS];
    ULONGLONG FseqImage[8];
} IWLBE_SCRATCH;                /* struct iwl_prph_scratch */
C_ASSERT(FIELD_OFFSET(IWLBE_SCRATCH, FreeRing) == 48);
C_ASSERT(FIELD_OFFSET(IWLBE_SCRATCH, UmacImage) == 124);
C_ASSERT(sizeof(IWLBE_SCRATCH) == 1724);

#define IWLBE_SCRATCH_RB_SIZE_4K        0x00010000
#define IWLBE_SCRATCH_MTR_MODE          0x00020000
#define IWLBE_SCRATCH_MTR_FORMAT_256B   0x000C0000

typedef struct
{
    USHORT Id;
    USHORT Reserved[3];
    ULONGLONG Address;
} IWLBE_FREE_BUFFER;            /* struct iwl_rx_transfer_desc */
C_ASSERT(sizeof(IWLBE_FREE_BUFFER) == 16);

typedef struct
{
    USHORT Id;
    UCHAR Flags;
    UCHAR Reserved;
} IWLBE_USED_BUFFER;            /* struct iwl_rx_completion_desc */
C_ASSERT(sizeof(IWLBE_USED_BUFFER) == 4);

typedef struct
{
    USHORT Status;
    USHORT Flags;
    UCHAR Lmac[2][48];
    UCHAR Umac[16];
    ULONG SkuId[3];
    UCHAR Imr[16];
    ULONGLONG PlatformId;
} IWLBE_ALIVE;                  /* struct iwl_alive_ntf, version 8 */
C_ASSERT(sizeof(IWLBE_ALIVE) == 152);

#pragma pack(pop)

typedef struct
{
    PVOID Base;
    ULONG Length;
    NDIS_PHYSICAL_ADDRESS Physical;
} IWLBE_DMA_BLOCK;

typedef struct
{
    NDIS_HANDLE AdapterHandle;
    NDIS_HANDLE DmaHandle;
    PUCHAR Registers;
    ULONG RegistersLength;

    ULONG HwRev;
    ULONG RfId;
    ULONG CnvId;
    ULONG CrfId;
    CHAR Name[24];              /* the part of the firmware's file name that depends on the card */

    const IWLBE_USED_BUFFER *UsedRing;
    const volatile USHORT *RxClosed;
    const UCHAR *RxBuffers;
    BOOLEAN Owned;              /* the card was taken over, so it has to be stopped */
    BOOLEAN Loaded;             /* the firmware reported that it is loaded, so it takes part in the reset */

    const CHAR *Step;           /* what was being done, for the report */
    IWLBE_ALIVE Alive;
    UCHAR MacAddress[6];
    BOOLEAN RadioAllowed;
    ULONG Cpu[4];               /* where the card's processors were when the firmware did not answer */

    ULONG DmaBlocks;
    IWLBE_DMA_BLOCK Dma[IwlBeParts * IWLBE_MAX_SECTIONS + 8];
} IWLBE_DEVICE;

BOOLEAN IwlBeParseFirmware(_In_reads_bytes_(Length) const UCHAR *File, _In_ ULONG Length, _Out_ IWLBE_FIRMWARE *Firmware);
NDIS_STATUS IwlBeIdentify(_Inout_ IWLBE_DEVICE *Dev);
NDIS_STATUS IwlBeStart(_Inout_ IWLBE_DEVICE *Dev, _In_ const IWLBE_FIRMWARE *Firmware);
VOID IwlBeStop(_Inout_ IWLBE_DEVICE *Dev);
VOID IwlBeFreeDma(_Inout_ IWLBE_DEVICE *Dev);
