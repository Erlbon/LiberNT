/*
 * PROJECT:     LiberNT Intel Wi-Fi 7 BE201 miniport
 * LICENSE:     GPL-2.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     Registers, structures shared with the card, and internal interfaces.
 *              The definitions are from the Linux iwlwifi headers iwl-csr.h, iwl-prph.h, fw/file.h,
 *              fw/api/ctxt-info.h, fw/api/ctxt-info-v2.h and fw/api/alive.h.
 *              Scanning, connecting and answering the system's requests is iwl7000's code, compiled into
 *              this driver too; iwlbe_mld.c translates what it asks of the firmware.
 * COPYRIGHT:   Copyright 2026 LiberNT
 *              Parts copyright Intel, see COPYING.iwlwifi
 */

#pragma once

#include "../iwl7000/iwl7000.h"
#include <ntstrsafe.h>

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
#define CSR_INT_SW_RX               0x00000008
#define CSR_INT_SW_ERR              0x02000000
#define CSR_INT_HW_ERR              0x20000000
#define CSR_INT_FH_RX               0x80000000
#define CSR_INT_WANTED              (CSR_INT_FH_RX | CSR_INT_HW_ERR | CSR_INT_SW_ERR | CSR_INT_SW_RX)
#define CSR_FH_INT_RX_MASK          0x40030000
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
#define PRPH_UREG_DOORBELL_TO_ISR6  0xD05C04
#define PRPH_UREG_DOORBELL_PNVM     0x00100000
#define PRPH_UREG_UMAC_CURRENT_PC   0xD05C18

#define IWLBE_MAC_TYPE_BZ           0x46
#define IWLBE_MAC_TYPE_BZ_W         0x4B
#define IWLBE_CNV_TYPE_BZ_U         0x930
#define IWLBE_CRF_TYPE_FM           0x910
#define IWLBE_RF_TYPE_FM            0x112
#define IWLBE_RF_ID_CDB             0x10000000

#define IWLBE_MAX_SECTIONS          64
#define IWLBE_RX_RING               4096
#define IWLBE_RX_BLOCKS             8       /* pieces of memory with 64 buffers each */
#define IWLBE_RX_BLOCK_BUFFERS      64
#define IWLBE_RX_BUFFERS            (IWLBE_RX_BLOCKS * IWLBE_RX_BLOCK_BUFFERS)
#define IWLBE_RX_BUFFER_SIZE        4096
#define IWLBE_CMD_RING              128
#define IWLBE_ALIVE_OK              0xCAFE
#define IWLBE_COMMAND_BUFFER        4096
#define IWLBE_COMMAND_HEADER        8       /* struct iwl_cmd_header_wide */
#define IWLBE_RESPONSE_MAX          1024
#define IWLBE_FIRST_PIECE           20      /* what the card reads of a command or frame first */
#define IWLBE_DESCRIPTOR_SIZE       256
#define IWLBE_TX_RING               256
#define IWLBE_TX_SLOTS              128     /* frames in flight per queue */
#define IWLBE_TX_HEADER             32      /* struct iwl_cmd_header and struct iwl_tx_cmd */
#define IWLBE_BYTE_COUNTS           4096    /* entries of 16 bits */
#define IWLBE_TX_COMMAND            0x1C
#define IWLBE_TX_NO_ENCRYPTION      0x0002  /* IWL_TX_FLAGS_ENCRYPT_DIS */
#define IWLBE_TX_HIGH_PRIORITY      0x0004  /* IWL_TX_FLAGS_HIGH_PRI */
#define IWLBE_TX_HEADER_PADDED      0x2000  /* TX_CMD_OFFLD_PAD */
#define IWLBE_TIDS                  8
#define IWLBE_WINDOW                64      /* the most frames one block acknowledgement covers */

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
    IWLBE_SECTION Pnvm;         /* the radio's data, for several cards */
    ULONG PhyConfig;
    ULONG Calibrations[2];      /* the regular image's: when to calibrate, by flow and by event */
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
#define IWLBE_USED_FRAGMENTED           0x01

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
    PUCHAR Ring;                /* IWLBE_TX_RING descriptors */
    ULONGLONG RingAddress;
    PUSHORT ByteCounts;
    ULONGLONG ByteCountsAddress;
    PUCHAR Slots;               /* IWLBE_TX_SLOTS frames of IWL_TX_SLOT_SIZE */
    ULONGLONG SlotsAddress;
    ULONG Id;                   /* the firmware's number for the queue */
    ULONG WritePtr;             /* the pointers count on past the ring's size */
    ULONG ReadPtr;
    BOOLEAN Known;              /* the firmware has the queue */
    BOOLEAN Open;               /* frames may be added */
    BOOLEAN Qos;                /* its frames get a QoS control field and sequence numbers of their own */
    ULONG Sequence;
} IWLBE_QUEUE;

typedef enum { IwlBeQueueManagement, IwlBeQueueData, IwlBeQueues } IWLBE_QUEUE_USE;

typedef enum { IwlBeModeLegacy, IwlBeModeHt, IwlBeModeVht } IWLBE_MODE;     /* enum iwl_tlc_mng_cfg_mode */

/* What the access point offers beyond the legacy rates, less what this card or the channel does not allow */
typedef struct
{
    BOOLEAN Qos;
    IWLBE_MODE Mode;
    ULONG Width;                /* 20 MHz << Width */
    ULONG ControlPosition;      /* where in it the 20 MHz channel is, IWL_PHY_CTRL_POS_* */
    ULONG Protection;           /* the HT operation element's protection mode */
    ULONG ShortGuard;           /* bit n: at the width n */
    ULONG Coding;               /* IWL_TLC_MNG_CFG_FLAGS_* */
    ULONG Rates[2];             /* the MCS mask with one and with two streams */
    ULONG MaxFrame;
    ULONG BundleSize;
    ULONG BundleSpacing;
    UCHAR Access[4][8];         /* struct iwl_ac_qos for each access category */
} IWLBE_PEER;

typedef struct _IWLBE_HELD
{
    struct _IWLBE_HELD *Next;
    ULONG Length;
    UCHAR Packet[ANYSIZE_ARRAY];
} IWLBE_HELD;

/* A block acknowledgement session of received frames. Only the reader of the Rx ring changes it. */
typedef struct
{
    BOOLEAN Active;
    BOOLEAN Valid;              /* a frame of the session has arrived */
    ULONG Id;                   /* the firmware's number for it, the BAID */
    ULONG Head;                 /* the next sequence number for the system */
    ULONG Size;
    ULONG Stored;
    IWLBE_HELD *Held[IWLBE_WINDOW];     /* by sequence number; the parts of an A-MSDU share one */
} IWLBE_SESSION;

typedef enum { IwlBeSessionKeep, IwlBeSessionStart, IwlBeSessionStop } IWLBE_SESSION_CHANGE;

typedef struct
{
    IWLBE_SESSION_CHANGE Change;
    UCHAR Token;
    USHORT Parameters;
    USHORT Start;
} IWLBE_SESSION_REQUEST;

typedef struct
{
    IWL_DEVICE Wlan;            /* first: iwl7000's code gets this structure as its own */

    ULONG RfId;
    ULONG CnvId;
    ULONG CrfId;
    CHAR Name[24];              /* the part of the firmware's file name that depends on the card */

    IWLBE_FREE_BUFFER *FreeRing;
    const IWLBE_USED_BUFFER *UsedRing;
    const volatile USHORT *RxClosed;
    const UCHAR *RxBuffers[IWLBE_RX_BLOCKS];
    ULONGLONG RxBuffersAddress[IWLBE_RX_BLOCKS];
    volatile LONG RxRequests;   /* who raises it from 0 reads the ring until it is 0 again, and owns the Rx fields below */
    ULONG RxRead;
    ULONG RxWrite;              /* counts on past the ring's size */
    ULONG RxDoorbell;
    BOOLEAN RxFragmented;       /* the packet being read continues in the next buffer */
    ULONG RxLastSequence[IWLBE_TIDS + 1];   /* of the last unicast data frame by TID, then without one; 0x10000 = none */
    UCHAR RxLastPart[IWLBE_TIDS + 1];       /* and its place in an A-MSDU */
    IWLBE_SESSION Sessions[IWLBE_TIDS];
    ULONG SessionStarted;       /* the last session protection that started */
    UCHAR RxPacket[IWLBE_RX_BUFFER_SIZE + 64];  /* a packet put together for iwl7000's code */

    PUCHAR CommandRing;
    PUCHAR CommandBuffer;
    ULONGLONG CommandBufferAddress;
    ULONG CommandWrite;
    volatile LONG CommandBusy;
    volatile LONG CommandDone;
    ULONG ResponseLength;
    UCHAR Response[IWLBE_RESPONSE_MAX];

    /* The session that the command in flight changes; the reader of the ring does it when the answer arrives */
    ULONG SessionTid;
    ULONG SessionStart;
    ULONG SessionSize;          /* 0 = the session ends */

    NDIS_HANDLE SessionWork;
    NDIS_SPIN_LOCK SessionLock; /* the three below */
    IWLBE_SESSION_REQUEST SessionRequests[IWLBE_TIDS];
    BOOLEAN SessionsOpen;       /* requests are taken */
    BOOLEAN SessionWorkBusy;

    NDIS_SPIN_LOCK TxLock;      /* Queues and TxSequence */
    IWLBE_QUEUE Queues[IwlBeQueues];
    ULONG TxSequence;

    IWLBE_SCRATCH *Scratch;
    volatile LONG AliveSeen;
    volatile LONG PnvmDone;
    volatile LONG Failed;       /* the firmware or the card is gone: no command or frame is sent any more */
    volatile LONG Interrupts;
    BOOLEAN Owned;              /* the card was taken over, so it has to be stopped */
    BOOLEAN Loaded;             /* the firmware reported that it is loaded, so it takes part in the reset */

    /* What the firmware was told, for the commands that repeat it: only for the thread that sends commands */
    BOOLEAN PhyAdded;
    BOOLEAN LinkActive;
    BOOLEAN StationAdded;
    BOOLEAN Associated;
    BOOLEAN Authorized;
    UCHAR Bssid[6];
    IWL_MAC_ASSOC Assoc;
    ULONG Channel;
    ULONG Rates;                /* the access point's, as IwlLegacyRateMask gives them */
    ULONG BasicRates;
    ULONG Capability;
    BOOLEAN CtsProtection;
    IWLBE_PEER Peer;
    BOOLEAN Agreed;             /* the access point took the association, so Peer counts */
    ULONG Keys;                 /* bit n: group key n, bit n + 4: pairwise key n */
    volatile LONG SessionId;    /* the last session protection asked for */
    volatile LONG Answer;       /* the association response has: bit 0 QoS, bit n the abilities of IWLBE_MODE n */
    volatile LONG NewCountry;   /* a country code whose rules to get, its source << 16, or 0 */

    BOOLEAN FastRates;          /* the setting that allows more than the legacy rates */
    BOOLEAN Modes[3];           /* the card allows IWLBE_MODE n */
    ULONG Streams;

    const CHAR *Step;           /* what was being done, for the report */
    ULONG LastCommand;          /* for the report */
    IWLBE_ALIVE Alive;
    BOOLEAN RadioAllowed;
    ULONG PnvmChunks;
    ULONG Cpu[4];               /* where the card's processors were when the firmware did not answer */

    ULONG DmaBlocks;
    IWLBE_DMA_BLOCK Dma[(IwlBeParts + 1) * IWLBE_MAX_SECTIONS + 30];
} IWLBE_DEVICE;
C_ASSERT(FIELD_OFFSET(IWLBE_DEVICE, Wlan) == 0);

/* iwlbe_hw.c */
BOOLEAN IwlBeParseFirmware(_In_reads_bytes_(Length) const UCHAR *File, _In_ ULONG Length, _Out_ IWLBE_FIRMWARE *Firmware);
ULONG IwlBeFindPnvm(_In_ const IWLBE_SECTION *Pnvm, _In_reads_(3) const ULONG *SkuId, _In_ ULONG MacType, _In_ ULONG RfType,
                    _Out_writes_(IWLBE_MAX_SECTIONS) IWLBE_SECTION *Chunks);
NDIS_STATUS IwlBeIdentify(_Inout_ IWLBE_DEVICE *Dev);
NDIS_STATUS IwlBeStart(_Inout_ IWLBE_DEVICE *Dev, _In_ const IWLBE_FIRMWARE *Firmware);
VOID IwlBeStop(_Inout_ IWLBE_DEVICE *Dev);
VOID IwlBeFreeDma(_Inout_ IWLBE_DEVICE *Dev);
NDIS_STATUS IwlBeRegisterInterrupt(_Inout_ IWLBE_DEVICE *Dev);
VOID IwlBeProcessRx(_Inout_ IWLBE_DEVICE *Dev);
BOOLEAN IwlBeWaitFlag(_Inout_ IWLBE_DEVICE *Dev, _In_ const volatile LONG *Flag, _In_ ULONG Milliseconds);
NDIS_STATUS IwlBeCommand(_Inout_ IWLBE_DEVICE *Dev, _In_ ULONG Id, _In_reads_bytes_(Length) const VOID *Data, _In_ ULONG Length,
                         _Out_writes_bytes_to_opt_(ResponseMax, *ResponseLength) PVOID Response, _In_ ULONG ResponseMax,
                         _Out_opt_ PULONG ResponseLength);
NDIS_STATUS IwlBeQueueFrame(_Inout_ IWLBE_DEVICE *Dev, _In_ IWLBE_QUEUE_USE Use, _In_reads_bytes_(Length) const UCHAR *Frame,
                            _In_ ULONG Length, _In_ ULONG Flags);
VOID IwlBeReclaim(_Inout_ IWLBE_DEVICE *Dev, _In_ ULONG QueueId, _In_ ULONG Index);
VOID IwlBeDrainQueue(_Inout_ IWLBE_DEVICE *Dev, _In_ IWLBE_QUEUE_USE Use);

/* iwlbe_mld.c */
NDIS_STATUS IwlBeConfigure(_Inout_ IWLBE_DEVICE *Dev, _In_ const IWLBE_FIRMWARE *Firmware);
VOID IwlBeHandlePacket(_Inout_ IWLBE_DEVICE *Dev, _In_reads_bytes_(Length) const UCHAR *Packet, _In_ ULONG Length);
VOID IwlBeFail(_Inout_ IWLBE_DEVICE *Dev);
VOID IwlBeCloseSessions(_Inout_ IWLBE_DEVICE *Dev);
VOID IwlBeDropHeldFrames(_Inout_ IWLBE_DEVICE *Dev);
