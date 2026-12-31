/*
 * PROJECT:     LiberNT Intel Wi-Fi 7 BE201 miniport
 * LICENSE:     GPL-2.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     Identifies the card, starts its firmware and stops the card again, as the Linux iwlwifi
 *              PCIe transport does (pcie/trans.c, pcie/trans-gen2.c, pcie/ctxt-info-v2.c, pcie/rx.c)
 * COPYRIGHT:   Copyright 2026 LiberNT
 *              Parts copyright Intel, see COPYING.iwlwifi
 *
 * The card is started with its interrupts masked. They are enabled once the firmware runs, but a thread that
 * waits for an answer also reads the receive ring itself, so nothing here depends on an interrupt.
 */

#include "iwlbe.h"

#define IWLBE_FW_MAGIC          0x0A4C5749
#define IWLBE_FW_HEADER         88
#define IWLBE_TLV_SEC_RT        19
#define IWLBE_TLV_CALIB         22
#define IWLBE_TLV_PHY_SKU       23
#define IWLBE_TLV_IML           52
#define IWLBE_TLV_HW_TYPE       58
#define IWLBE_TLV_PNVM_SKU      64
#define IWLBE_TLV_PNVM_DATA     74
#define IWLBE_SEPARATOR_CPU     0xFFFFCCCC
#define IWLBE_SEPARATOR_PAGING  0xAAAABBBB
#define IWLBE_SEPARATOR_PNVM    0xDDDDEEEE

#define IWLBE_PACKET_LENGTH     0x3FFF
#define IWLBE_PACKET_NONE       0x55550000
#define IWLBE_PACKET_ALIGN      64

static
ULONG
IwlBeRead(IWLBE_DEVICE *Dev, ULONG Register)
{
    ASSERT(Register + sizeof(ULONG) <= Dev->Wlan.RegistersLength);
    return READ_REGISTER_ULONG((volatile ULONG *)(Dev->Wlan.Registers + Register));
}

static
VOID
IwlBeWrite(IWLBE_DEVICE *Dev, ULONG Register, ULONG Value)
{
    ASSERT(Register + sizeof(ULONG) <= Dev->Wlan.RegistersLength);
    WRITE_REGISTER_ULONG((volatile ULONG *)(Dev->Wlan.Registers + Register), Value);
}

static
VOID
IwlBeWrite64(IWLBE_DEVICE *Dev, ULONG Register, ULONGLONG Value)
{
    IwlBeWrite(Dev, Register, (ULONG)Value);
    IwlBeWrite(Dev, Register + 4, (ULONG)(Value >> 32));
}

static
VOID
IwlBeSet(IWLBE_DEVICE *Dev, ULONG Register, ULONG Bits)
{
    IwlBeWrite(Dev, Register, IwlBeRead(Dev, Register) | Bits);
}

static
VOID
IwlBeClear(IWLBE_DEVICE *Dev, ULONG Register, ULONG Bits)
{
    IwlBeWrite(Dev, Register, IwlBeRead(Dev, Register) & ~Bits);
}

static
BOOLEAN
IwlBePoll(IWLBE_DEVICE *Dev, ULONG Register, ULONG Bits, ULONG Microseconds)
{
    ULONG Waited;

    for (Waited = 0; Waited <= Microseconds; Waited += 10)
    {
        ULONG Value = IwlBeRead(Dev, Register);

        /* All ones is what a card that fell off the bus reads as */
        if (Value != 0xFFFFFFFF && (Value & Bits) == Bits)
            return TRUE;
        NdisStallExecution(10);
    }
    return FALSE;
}

/* The periphery is reachable only while the MAC is kept awake: between IwlBeWake and IwlBeSleep */
static
BOOLEAN
IwlBeWake(IWLBE_DEVICE *Dev)
{
    IwlBeSet(Dev, CSR_GP_CNTRL, CSR_GP_MAC_ACCESS_REQ);
    NdisStallExecution(2);
    return IwlBePoll(Dev, CSR_GP_CNTRL, CSR_GP_MAC_STATUS, 15000);
}

static
VOID
IwlBeSleep(IWLBE_DEVICE *Dev)
{
    IwlBeClear(Dev, CSR_GP_CNTRL, CSR_GP_MAC_ACCESS_REQ);
}

static
ULONG
IwlBeReadPrph(IWLBE_DEVICE *Dev, ULONG Register)
{
    ASSERT(Register <= 0x00FFFFFF);
    IwlBeWrite(Dev, HBUS_TARG_PRPH_RADDR, Register | (3 << 24));
    return IwlBeRead(Dev, HBUS_TARG_PRPH_RDAT);
}

static
VOID
IwlBeWritePrph(IWLBE_DEVICE *Dev, ULONG Register, ULONG Value)
{
    ASSERT(Register <= 0x00FFFFFF);
    IwlBeWrite(Dev, HBUS_TARG_PRPH_WADDR, Register | (3 << 24));
    IwlBeWrite(Dev, HBUS_TARG_PRPH_WDAT, Value);
}

static
VOID
IwlBeMaskInterrupts(IWLBE_DEVICE *Dev)
{
    NdisAcquireSpinLock(&Dev->Wlan.NicLock);
    Dev->Wlan.IntMask = 0;
    IwlBeWrite(Dev, CSR_INT_MASK, 0);
    NdisReleaseSpinLock(&Dev->Wlan.NicLock);
    IwlBeWrite(Dev, CSR_INT, 0xFFFFFFFF);
    IwlBeWrite(Dev, CSR_FH_INT_STATUS, 0xFFFFFFFF);
}

static
VOID
IwlBeEnableInterrupts(IWLBE_DEVICE *Dev)
{
    NdisAcquireSpinLock(&Dev->Wlan.NicLock);
    Dev->Wlan.IntMask = CSR_INT_WANTED;
    IwlBeWrite(Dev, CSR_INT_MASK, CSR_INT_WANTED);
    NdisReleaseSpinLock(&Dev->Wlan.NicLock);
}

static
BOOLEAN
IwlBeOwn(IWLBE_DEVICE *Dev)
{
    IwlBeSet(Dev, CSR_HW_IF_CONFIG, CSR_HW_IF_PCI_OWN_SET);
    if (!IwlBePoll(Dev, CSR_HW_IF_CONFIG, CSR_HW_IF_PCI_OWN_SET, 50))
        return FALSE;
    Dev->Owned = TRUE;
    IwlBeSet(Dev, CSR_MBOX_SET, CSR_MBOX_OS_ALIVE);
    return TRUE;
}

/* iwl_pcie_prepare_card_hw: take the card over from the management engine */
static
BOOLEAN
IwlBeTakeOwnership(IWLBE_DEVICE *Dev)
{
    ULONG Round, Waited;

    if (IwlBeOwn(Dev))
        return TRUE;

    IwlBeSet(Dev, CSR_DBG_LINK_PWR_MGMT, CSR_LINK_PWR_MGMT_DISABLED);
    NdisMSleep(1000);
    for (Round = 0; Round < 10; Round++)
    {
        IwlBeSet(Dev, CSR_HW_IF_CONFIG, CSR_HW_IF_WAKE_ME);
        for (Waited = 0; Waited < 150; Waited += 10)
        {
            if (IwlBeOwn(Dev))
                return TRUE;
            NdisMSleep(10000);
        }
        NdisMSleep(25000);
    }
    return FALSE;
}

static
BOOLEAN
IwlBeReset(IWLBE_DEVICE *Dev)
{
    IwlBeSet(Dev, CSR_GP_CNTRL, CSR_GP_SW_RESET);
    NdisMSleep(10000);
    return IwlBeTakeOwnership(Dev);
}

/* iwl_pcie_gen2_apm_init */
static
BOOLEAN
IwlBePowerUp(IWLBE_DEVICE *Dev)
{
    IwlBeSet(Dev, CSR_GIO_CHICKEN_BITS, CSR_GIO_L1A_NO_L0S_RX);
    IwlBeSet(Dev, CSR_DBG_HPET_MEM, CSR_DBG_HPET_MEM_VAL);
    IwlBeSet(Dev, CSR_HW_IF_CONFIG, CSR_HW_IF_HAP_WAKE);
    IwlBeSet(Dev, CSR_GIO, CSR_GIO_L0S_DISABLED);

    IwlBeSet(Dev, CSR_GP_CNTRL, CSR_GP_MAC_ACCESS_REQ | CSR_GP_MAC_INIT);
    return IwlBePoll(Dev, CSR_GP_CNTRL, CSR_GP_MAC_STATUS, 25000);
}

static
CHAR
IwlBeStepLetter(ULONG Step)
{
    return Step == 0xF ? 'z' : Step == 0xE ? 'a' : (CHAR)('a' + Step);
}

/* The identification of iwl_pci_gen1_2_probe and the name iwl_drv_get_fwname_pre makes from it */
NDIS_STATUS
IwlBeIdentify(IWLBE_DEVICE *Dev)
{
    ULONG Type, Step, OtpConfig;

    PAGED_CODE();

    Dev->Step = "reading the card's revision";
    Dev->Wlan.HwRev = IwlBeRead(Dev, CSR_HW_REV);
    Type = (Dev->Wlan.HwRev >> 4) & 0xFFF;
    if (Type != IWLBE_MAC_TYPE_BZ && Type != IWLBE_MAC_TYPE_BZ_W)
        return NDIS_STATUS_NOT_SUPPORTED;

    Dev->Step = "taking the card over";
    if (!IwlBeTakeOwnership(Dev))
        return NDIS_STATUS_FAILURE;

    Dev->Step = "waking the card";
    if (!IwlBePowerUp(Dev) || !IwlBeWake(Dev))
        return NDIS_STATUS_FAILURE;

    IwlBeWritePrph(Dev, PRPH_WFPM_CTRL, IwlBeReadPrph(Dev, PRPH_WFPM_CTRL) | PRPH_WFPM_CTRL_MAC_OWNER);
    Dev->CrfId = IwlBeReadPrph(Dev, PRPH_SD_REG_VER_GEN2);
    Dev->CnvId = IwlBeReadPrph(Dev, PRPH_CNVI_AUX_MISC_CHIP);
    OtpConfig = IwlBeReadPrph(Dev, PRPH_WFPM_OTP_CFG1);
    IwlBeSleep(Dev);

    Step = Type == IWLBE_MAC_TYPE_BZ ? (Dev->CnvId >> 24) & 0xF : 1;
    if (!Step && (Dev->CnvId & 0xFFF) == IWLBE_CNV_TYPE_BZ_U)
        Step = 1;
    Dev->Wlan.HwRev |= Step;

    Dev->Step = "identifying the radio";
    Dev->RfId = IwlBeRead(Dev, CSR_HW_RF_ID);
    if (!((Dev->RfId >> 12) & 0xFFF) && (Dev->CrfId & 0xFFF) == IWLBE_CRF_TYPE_FM)
    {
        Dev->RfId = (IWLBE_RF_TYPE_FM << 12) | ((Dev->CrfId >> 24) & 0xF) << 8;
        if ((OtpConfig & 0x10) || (Dev->CrfId & 0x00080000))
            Dev->RfId |= IWLBE_RF_ID_CDB;
    }
    if (((Dev->RfId >> 12) & 0xFFF) != IWLBE_RF_TYPE_FM)
        return NDIS_STATUS_NOT_SUPPORTED;

    return NT_SUCCESS(RtlStringCbPrintfA(Dev->Name, sizeof(Dev->Name), "bz-%c0-fm%s-%c0", IwlBeStepLetter(Step),
                                         Dev->RfId & IWLBE_RF_ID_CDB ? "4" : "", IwlBeStepLetter((Dev->RfId >> 8) & 0xF)))
           ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE;
}

/* The sections of the regular image: LMAC, a separator, UMAC, a separator, then what the card pages in from the host */
BOOLEAN
IwlBeParseFirmware(const UCHAR *File, ULONG Length, IWLBE_FIRMWARE *Firmware)
{
    ULONG Offset, Type, Size, Part = IwlBeLmac;
    const UCHAR *Data;

    PAGED_CODE();

    RtlZeroMemory(Firmware, sizeof(*Firmware));
    if (Length < IWLBE_FW_HEADER || IwlGet32(File) || IwlGet32(File + 4) != IWLBE_FW_MAGIC)
        return FALSE;

    for (Offset = IWLBE_FW_HEADER; Offset < Length; Offset += (Size + 3) & ~3UL)
    {
        if (Length - Offset < 8)
            return FALSE;
        Type = IwlGet32(File + Offset);
        Size = IwlGet32(File + Offset + 4);
        Offset += 8;
        if (Size > Length - Offset)
            return FALSE;
        Data = File + Offset;

        if (Type == IWLBE_TLV_IML)
        {
            Firmware->Loader.Data = Data;
            Firmware->Loader.Length = Size;
        }
        else if (Type == IWLBE_TLV_PNVM_DATA)
        {
            Firmware->Pnvm.Data = Data;
            Firmware->Pnvm.Length = Size;
        }
        else if (Type == IWLBE_TLV_PHY_SKU)
        {
            if (Size < 4)
                return FALSE;
            Firmware->PhyConfig = IwlGet32(Data);
        }
        else if (Type == IWLBE_TLV_CALIB)
        {
            if (Size < 12)
                return FALSE;
            if (IwlGet32(Data) == 0)
            {
                Firmware->Calibrations[0] = IwlGet32(Data + 4);
                Firmware->Calibrations[1] = IwlGet32(Data + 8);
            }
        }
        else if (Type == IWLBE_TLV_SEC_RT)
        {
            if (Size <= 4)
                return FALSE;
            if (IwlGet32(Data) == IWLBE_SEPARATOR_CPU || IwlGet32(Data) == IWLBE_SEPARATOR_PAGING)
            {
                if (Part != (IwlGet32(Data) == IWLBE_SEPARATOR_CPU ? IwlBeLmac : IwlBeUmac))
                    return FALSE;
                Part++;
                continue;
            }
            if (Firmware->Count[Part] == IWLBE_MAX_SECTIONS)
                return FALSE;
            Firmware->Sections[Part][Firmware->Count[Part]].Data = Data + 4;
            Firmware->Sections[Part][Firmware->Count[Part]++].Length = Size - 4;
        }
    }

    return Firmware->Loader.Length && Firmware->Count[IwlBeLmac] && Firmware->Count[IwlBeUmac] && Firmware->Count[IwlBePaging];
}

/*
 * iwl_pnvm_parse: the data is a list of sections, each for one SKU and some cards. Returns the number of chunks
 * of the first section that fits, or 0.
 */
ULONG
IwlBeFindPnvm(const IWLBE_SECTION *Pnvm, const ULONG *SkuId, ULONG MacType, ULONG RfType, IWLBE_SECTION *Chunks)
{
    BOOLEAN SkuMatches = FALSE, CardMatches = FALSE;
    ULONG Offset, Type, Size, Count = 0;
    const UCHAR *Data;

    for (Offset = 0; Offset < Pnvm->Length; Offset += (Size + 3) & ~3UL)
    {
        if (Pnvm->Length - Offset < 8)
            return 0;
        Type = IwlGet32(Pnvm->Data + Offset);
        Size = IwlGet32(Pnvm->Data + Offset + 4);
        Offset += 8;
        if (Size > Pnvm->Length - Offset)
            return 0;
        Data = Pnvm->Data + Offset;

        if (Type == IWLBE_TLV_PNVM_SKU)
        {
            if (SkuMatches && CardMatches && Count)
                return Count;
            if (Size < 12)
                return 0;
            SkuMatches = IwlGet32(Data) == SkuId[0] && IwlGet32(Data + 4) == SkuId[1] && IwlGet32(Data + 8) == SkuId[2];
            CardMatches = FALSE;
            Count = 0;
        }
        else if (Type == IWLBE_TLV_HW_TYPE && Size >= 4)
        {
            if (IwlGet16(Data) == MacType && IwlGet16(Data + 2) == RfType)
                CardMatches = TRUE;
        }
        else if (Type == IWLBE_TLV_SEC_RT && SkuMatches && Size > 4 && IwlGet32(Data) != IWLBE_SEPARATOR_PNVM)
        {
            if (Count == IWLBE_MAX_SECTIONS)
                return 0;
            Chunks[Count].Data = Data + 4;
            Chunks[Count++].Length = Size - 4;
        }
    }
    return SkuMatches && CardMatches ? Count : 0;
}

/*
 * Zeroed memory for the card, aligned to its size rounded up to a power of two. Linux gets that alignment from
 * dma_alloc_coherent, and it also keeps a block from crossing 4 GB, which the card cannot handle.
 */
static
PVOID
IwlBeAllocateDma(IWLBE_DEVICE *Dev, ULONG Length, PULONGLONG Address)
{
    IWLBE_DMA_BLOCK *Block = &Dev->Dma[Dev->DmaBlocks];
    ULONG Size = PAGE_SIZE, Skip;

    ASSERT(Length != 0);
    ASSERT(Length <= 0x1000000);
    ASSERT(Dev->DmaBlocks < RTL_NUMBER_OF(Dev->Dma));

    while (Size < Length)
        Size *= 2;
    Block->Length = 2 * Size - PAGE_SIZE;
    NdisMAllocateSharedMemory(Dev->Wlan.AdapterHandle, Block->Length, TRUE, &Block->Base, &Block->Physical);
    if (!Block->Base)
        return NULL;
    Dev->DmaBlocks++;
    ASSERT(BYTE_OFFSET(Block->Physical.LowPart) == 0);

    Skip = (0 - Block->Physical.LowPart) & (Size - 1);
    ASSERT(Skip + Size <= Block->Length);
    RtlZeroMemory((PUCHAR)Block->Base + Skip, Size);
    *Address = (ULONGLONG)Block->Physical.QuadPart + Skip;
    return (PUCHAR)Block->Base + Skip;
}

VOID
IwlBeFreeDma(IWLBE_DEVICE *Dev)
{
    while (Dev->DmaBlocks)
    {
        IWLBE_DMA_BLOCK *Block = &Dev->Dma[--Dev->DmaBlocks];

        NdisMFreeSharedMemory(Dev->Wlan.AdapterHandle, Block->Length, TRUE, Block->Base, Block->Physical);
    }
}

/* iwl_pcie_ctxt_info_v2_alloc and the receive and command queues it points to */
static
BOOLEAN
IwlBePrepareMemory(IWLBE_DEVICE *Dev, const IWLBE_FIRMWARE *Firmware, PULONGLONG ContextAddress, PULONGLONG LoaderAddress)
{
    ULONGLONG Address, Free, Used, Closed, Commands, Info, ScratchAddress, *Images[IwlBeParts];
    IWLBE_CONTEXT_INFO *Context;
    IWLBE_SCRATCH *Scratch;
    IWLBE_QUEUE *Queue;
    PVOID Memory;
    ULONG Part, i;

    Dev->FreeRing = IwlBeAllocateDma(Dev, IWLBE_RX_RING * sizeof(*Dev->FreeRing), &Free);
    Dev->UsedRing = IwlBeAllocateDma(Dev, IWLBE_RX_RING * sizeof(*Dev->UsedRing), &Used);
    Dev->RxClosed = IwlBeAllocateDma(Dev, sizeof(*Dev->RxClosed), &Closed);
    if (!Dev->FreeRing || !Dev->UsedRing || !Dev->RxClosed)
        return FALSE;
    for (i = 0; i < IWLBE_RX_BLOCKS; i++)
    {
        Dev->RxBuffers[i] = IwlBeAllocateDma(Dev, IWLBE_RX_BLOCK_BUFFERS * IWLBE_RX_BUFFER_SIZE, &Dev->RxBuffersAddress[i]);
        if (!Dev->RxBuffers[i])
            return FALSE;
    }
    for (i = 0; i < IWLBE_RX_BUFFERS; i++)
    {
        Dev->FreeRing[i].Id = (USHORT)(i + 1);
        Dev->FreeRing[i].Address = Dev->RxBuffersAddress[i / IWLBE_RX_BLOCK_BUFFERS] + (i % IWLBE_RX_BLOCK_BUFFERS) * IWLBE_RX_BUFFER_SIZE;
    }
    Dev->RxWrite = IWLBE_RX_BUFFERS;

    for (Queue = Dev->Queues; Queue < Dev->Queues + IwlBeQueues; Queue++)
    {
        Queue->Ring = IwlBeAllocateDma(Dev, IWLBE_TX_RING * IWLBE_DESCRIPTOR_SIZE, &Queue->RingAddress);
        Queue->ByteCounts = IwlBeAllocateDma(Dev, IWLBE_BYTE_COUNTS * sizeof(USHORT), &Queue->ByteCountsAddress);
        Queue->Slots = IwlBeAllocateDma(Dev, IWLBE_TX_SLOTS * IWL_TX_SLOT_SIZE, &Queue->SlotsAddress);
        if (!Queue->Ring || !Queue->ByteCounts || !Queue->Slots)
            return FALSE;
    }

    /* The second half of the info page takes unused indices */
    Dev->CommandRing = IwlBeAllocateDma(Dev, IWLBE_CMD_RING * IWLBE_DESCRIPTOR_SIZE, &Commands);
    Dev->CommandBuffer = IwlBeAllocateDma(Dev, IWLBE_COMMAND_BUFFER, &Dev->CommandBufferAddress);
    Scratch = IwlBeAllocateDma(Dev, sizeof(*Scratch), &ScratchAddress);
    Context = IwlBeAllocateDma(Dev, sizeof(*Context), ContextAddress);
    if (!Dev->CommandRing || !Dev->CommandBuffer || !Scratch || !Context || !IwlBeAllocateDma(Dev, PAGE_SIZE, &Info))
        return FALSE;

    Dev->Scratch = Scratch;
    Scratch->MacId = (USHORT)Dev->Wlan.HwRev;
    Scratch->Size = sizeof(*Scratch) / 4;
    Scratch->ControlFlags = IWLBE_SCRATCH_RB_SIZE_4K | IWLBE_SCRATCH_MTR_MODE | IWLBE_SCRATCH_MTR_FORMAT_256B;
    Scratch->FreeRing = Free;
    Images[IwlBeLmac] = Scratch->LmacImage;
    Images[IwlBeUmac] = Scratch->UmacImage;
    Images[IwlBePaging] = Scratch->PagingImage;
    for (Part = 0; Part < IwlBeParts; Part++)
    {
        for (i = 0; i < Firmware->Count[Part]; i++)
        {
            Memory = IwlBeAllocateDma(Dev, Firmware->Sections[Part][i].Length, &Address);
            if (!Memory)
                return FALSE;
            RtlCopyMemory(Memory, Firmware->Sections[Part][i].Data, Firmware->Sections[Part][i].Length);
            RtlCopyMemory((PUCHAR)Images[Part] + i * sizeof(Address), &Address, sizeof(Address));
        }
    }

    Context->PrphInfo = Info;
    Context->CrHeadIndex = Closed;
    Context->TrTailIndex = Info + PAGE_SIZE / 2;
    Context->CrTailIndex = Info + 3 * PAGE_SIZE / 4;
    Context->CommandRing = Commands;
    Context->UsedRing = Used;
    Context->CommandRingSize = 4;       /* log2(128) - 3 */
    Context->UsedRingSize = 12;         /* log2(4096) */
    Context->Scratch = ScratchAddress;
    Context->ScratchSize = FIELD_OFFSET(IWLBE_SCRATCH, FseqImage);

    Memory = IwlBeAllocateDma(Dev, Firmware->Loader.Length, LoaderAddress);
    if (!Memory)
        return FALSE;
    RtlCopyMemory(Memory, Firmware->Loader.Data, Firmware->Loader.Length);
    return TRUE;
}

static
BOOLEAN
IwlBeWaitCause(IWLBE_DEVICE *Dev, ULONG Cause, ULONG Milliseconds)
{
    ULONG Waited;

    for (Waited = 0; Waited < Milliseconds; Waited += 10)
    {
        ULONG Legacy = IwlBeRead(Dev, CSR_INT), Msix = IwlBeRead(Dev, CSR_MSIX_HW_INT_CAUSES);

        /* Linux polls either register, depending on the interrupt mode; a masked cause is latched in both */
        if ((Legacy != 0xFFFFFFFF && (Legacy & Cause)) || (Msix != 0xFFFFFFFF && (Msix & Cause)))
            return TRUE;
        NdisMSleep(10000);
    }
    return FALSE;
}

static
VOID
IwlBeReadBuffer(IWLBE_DEVICE *Dev, const UCHAR *Buffer)
{
    ULONG Offset = 0, Length;

    while (Offset + 8 <= IWLBE_RX_BUFFER_SIZE && IwlGet32(Buffer + Offset) != IWLBE_PACKET_NONE)
    {
        Length = IwlGet32(Buffer + Offset) & IWLBE_PACKET_LENGTH;
        if (Length < 4 || Length > IWLBE_RX_BUFFER_SIZE - Offset - 4)
            return;
        IwlBeHandlePacket(Dev, Buffer + Offset, Length + 4);
        Offset += (Length + 4 + IWLBE_PACKET_ALIGN - 1) & ~(IWLBE_PACKET_ALIGN - 1);
    }
}

/* iwl_pcie_rx_handle: reads the used buffers and gives them back */
static
VOID
IwlBeReadRing(IWLBE_DEVICE *Dev)
{
    IWLBE_FREE_BUFFER *Free;
    ULONG Closed, Id, Doorbell;
    BOOLEAN Fragmented;

    ASSERT(Dev->RxRequests > 0);

    for (;;)
    {
        Closed = *Dev->RxClosed % IWLBE_RX_RING;
        KeMemoryBarrier();
        if (Dev->RxRead == Closed || Dev->Failed)
            break;

        Id = Dev->UsedRing[Dev->RxRead].Id;
        Fragmented = !!(Dev->UsedRing[Dev->RxRead].Flags & IWLBE_USED_FRAGMENTED);
        if (!Id || Id > IWLBE_RX_BUFFERS)
        {
            DPRINT1("IWLBE: the card returned the unknown buffer %lu\n", Id);
            IwlBeFail(Dev);
            break;
        }
        /* A packet over several buffers is dropped: nothing that was agreed on is that long */
        if (!Dev->RxFragmented && !Fragmented)
            IwlBeReadBuffer(Dev, Dev->RxBuffers[(Id - 1) / IWLBE_RX_BLOCK_BUFFERS] + ((Id - 1) % IWLBE_RX_BLOCK_BUFFERS) * IWLBE_RX_BUFFER_SIZE);
        Dev->RxFragmented = Fragmented;
        Dev->RxRead = (Dev->RxRead + 1) % IWLBE_RX_RING;

        Free = &Dev->FreeRing[Dev->RxWrite % IWLBE_RX_RING];
        Free->Id = (USHORT)Id;
        Free->Address = Dev->RxBuffersAddress[(Id - 1) / IWLBE_RX_BLOCK_BUFFERS] + ((Id - 1) % IWLBE_RX_BLOCK_BUFFERS) * IWLBE_RX_BUFFER_SIZE;
        Dev->RxWrite++;
    }

    Doorbell = Dev->RxWrite & ~7UL;
    if (Doorbell != Dev->RxDoorbell && !Dev->Failed)
    {
        Dev->RxDoorbell = Doorbell;
        KeMemoryBarrier();
        IwlBeWrite(Dev, HBUS_TARG_WRPTR, HBUS_TARG_WRPTR_RX_Q0 | (Doorbell % IWLBE_RX_RING));
    }
}

/*
 * Reads what the card received. The interrupt and a waiting thread can come here together: the first one reads the
 * ring, the other leaves it the work by raising RxRequests. No lock is held, as frames are indicated from here.
 */
VOID
IwlBeProcessRx(IWLBE_DEVICE *Dev)
{
    LONG Seen;
    KIRQL Irql;

    ASSERT(KeGetCurrentIrql() <= DISPATCH_LEVEL);

    KeRaiseIrql(DISPATCH_LEVEL, &Irql);
    if (InterlockedIncrement(&Dev->RxRequests) == 1)
    {
        do
        {
            Seen = InterlockedCompareExchange(&Dev->RxRequests, 0, 0);
            IwlBeReadRing(Dev);
        } while (InterlockedExchangeAdd(&Dev->RxRequests, -Seen) != Seen);
    }
    KeLowerIrql(Irql);
}

BOOLEAN
IwlBeWaitFlag(IWLBE_DEVICE *Dev, const volatile LONG *Flag, ULONG Milliseconds)
{
    ULONG Waited;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    for (Waited = 0; Waited < Milliseconds; Waited++)
    {
        IwlBeProcessRx(Dev);
        if (*Flag)
        {
            KeMemoryBarrier();
            return TRUE;
        }
        if (Dev->Failed)
            return FALSE;
        NdisMSleep(1000);
    }
    return FALSE;
}

/* Adds one piece of memory to a transmit descriptor, struct iwl_tfh_tfd */
static
VOID
IwlBeAddPiece(PUCHAR Descriptor, ULONGLONG Address, ULONG Length)
{
    ULONG Count = IwlGet16(Descriptor);
    PUCHAR Piece = Descriptor + 2 + Count * 10;

    ASSERT(Count < 25);
    ASSERT(Length != 0);
    ASSERT(Length <= 0xFFFF);
    IwlPut16(Piece, Length);
    IwlPut32(Piece + 2, (ULONG)Address);
    IwlPut32(Piece + 6, (ULONG)(Address >> 32));
    IwlPut16(Descriptor, Count + 1);
}

/*
 * iwl_pcie_gen2_enqueue_hcmd and the wait for the answer, one command at a time. When no answer comes the firmware
 * counts as dead, so the buffer that it may still read is not used again.
 */
NDIS_STATUS
IwlBeCommand(IWLBE_DEVICE *Dev, ULONG Id, const VOID *Data, ULONG Length, PVOID Response, ULONG ResponseMax, PULONG ResponseLength)
{
    ULONG Total = IWLBE_COMMAND_HEADER + Length;
    PUCHAR Descriptor;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    ASSERT(Id >> 8);
    ASSERT(Total <= IWLBE_COMMAND_BUFFER);

    /* The scan thread and the block acknowledgement work item send commands */
    while (InterlockedExchange(&Dev->CommandBusy, 1))
        NdisMSleep(1000);
    if (Dev->Failed)
    {
        InterlockedExchange(&Dev->CommandBusy, 0);
        return NDIS_STATUS_FAILURE;
    }

    Descriptor = Dev->CommandRing + (Dev->CommandWrite % IWLBE_CMD_RING) * IWLBE_DESCRIPTOR_SIZE;
    Dev->LastCommand = Id;
    RtlZeroMemory(Dev->CommandBuffer, IWLBE_COMMAND_HEADER);
    Dev->CommandBuffer[0] = (UCHAR)Id;
    Dev->CommandBuffer[1] = (UCHAR)(Id >> 8);
    IwlPut16(Dev->CommandBuffer + 2, Dev->CommandWrite & 0xFF);
    IwlPut16(Dev->CommandBuffer + 4, Length);
    RtlCopyMemory(Dev->CommandBuffer + IWLBE_COMMAND_HEADER, Data, Length);

    RtlZeroMemory(Descriptor, IWLBE_DESCRIPTOR_SIZE);
    IwlBeAddPiece(Descriptor, Dev->CommandBufferAddress, min(Total, IWLBE_FIRST_PIECE));
    if (Total > IWLBE_FIRST_PIECE)
        IwlBeAddPiece(Descriptor, Dev->CommandBufferAddress + IWLBE_FIRST_PIECE, Total - IWLBE_FIRST_PIECE);

    Dev->CommandWrite = (Dev->CommandWrite + 1) & 0xFFFF;
    InterlockedExchange(&Dev->CommandDone, 0);
    IwlBeWrite(Dev, HBUS_TARG_WRPTR, Dev->CommandWrite);

    if (!IwlBeWaitFlag(Dev, &Dev->CommandDone, IWL_CMD_TIMEOUT_MS))
    {
        DPRINT1("IWLBE: no answer to command %04lx\n", Id);
        IwlBeFail(Dev);
        InterlockedExchange(&Dev->CommandBusy, 0);
        return NDIS_STATUS_FAILURE;
    }

    if (ResponseLength)
    {
        *ResponseLength = min(Dev->ResponseLength, ResponseMax);
        RtlCopyMemory(Response, Dev->Response, *ResponseLength);
    }
    InterlockedExchange(&Dev->CommandBusy, 0);
    return NDIS_STATUS_SUCCESS;
}

/*
 * iwl_txq_gen2_tx: an 802.11 frame with a 24-byte header is copied into a slot behind its Tx command, whose flags
 * the caller gives. In a queue for QoS it becomes a QoS data frame of TID 0, with padding behind the longer header.
 * Callable up to DISPATCH_LEVEL.
 */
NDIS_STATUS
IwlBeQueueFrame(IWLBE_DEVICE *Dev, IWLBE_QUEUE_USE Use, const UCHAR *Frame, ULONG Length, ULONG Flags)
{
    IWLBE_QUEUE *Queue = &Dev->Queues[Use];
    ULONG Payload = Length - IWL_HDR_SIZE_NONQOS, Header = IWL_HDR_SIZE_NONQOS, Pad = 0, Index, Chunks, *Sequence;
    PUCHAR Slot, Descriptor;
    ULONGLONG Address;

    if (Length <= IWL_HDR_SIZE_NONQOS || Length > IWL_TX_SLOT_SIZE - IWLBE_TX_HEADER - 4)
        return NDIS_STATUS_INVALID_DATA;

    NdisAcquireSpinLock(&Dev->TxLock);
    if (!Queue->Open || Dev->Failed)
    {
        NdisReleaseSpinLock(&Dev->TxLock);
        return NDIS_STATUS_FAILURE;
    }
    ASSERT(Queue->WritePtr - Queue->ReadPtr <= IWLBE_TX_SLOTS);
    if (Queue->WritePtr - Queue->ReadPtr == IWLBE_TX_SLOTS)
    {
        NdisReleaseSpinLock(&Dev->TxLock);
        return NDIS_STATUS_RESOURCES;
    }

    Index = Queue->WritePtr % IWLBE_TX_RING;
    Slot = Queue->Slots + (Queue->WritePtr % IWLBE_TX_SLOTS) * IWL_TX_SLOT_SIZE;
    Address = Queue->SlotsAddress + (Queue->WritePtr % IWLBE_TX_SLOTS) * IWL_TX_SLOT_SIZE;

    Sequence = &Dev->TxSequence;
    if (Queue->Qos)
    {
        Header += 2;
        Pad = 2;
        Sequence = &Queue->Sequence;
    }
    RtlZeroMemory(Slot, IWLBE_TX_HEADER + Header + Pad);
    Slot[0] = IWLBE_TX_COMMAND;
    IwlPut16(Slot + 2, ((Queue->Id & 0x1F) << 8) | Index);
    IwlPut16(Slot + 4, Header + Payload);
    IwlPut16(Slot + 6, Flags);
    IwlPut32(Slot + 8, (Header / 2) << 8 | (Pad ? IWLBE_TX_HEADER_PADDED : 0));
    RtlCopyMemory(Slot + IWLBE_TX_HEADER, Frame, IWL_HDR_SIZE_NONQOS);
    RtlCopyMemory(Slot + IWLBE_TX_HEADER + Header + Pad, Frame + IWL_HDR_SIZE_NONQOS, Payload);
    if (Queue->Qos)
        Slot[IWLBE_TX_HEADER] |= 0x80;
    IwlPut16(Slot + IWLBE_TX_HEADER + 22, *Sequence);
    *Sequence = (*Sequence + 0x10) & 0xFFF0;
    if (!(Flags & IWLBE_TX_NO_ENCRYPTION))
        Slot[IWLBE_TX_HEADER + 1] |= 0x40;

    Descriptor = Queue->Ring + Index * IWLBE_DESCRIPTOR_SIZE;
    RtlZeroMemory(Descriptor, IWLBE_DESCRIPTOR_SIZE);
    IwlBeAddPiece(Descriptor, Address, IWLBE_FIRST_PIECE);
    IwlBeAddPiece(Descriptor, Address + IWLBE_FIRST_PIECE, IWLBE_TX_HEADER + Header + Pad - IWLBE_FIRST_PIECE);
    IwlBeAddPiece(Descriptor, Address + IWLBE_TX_HEADER + Header + Pad, Payload);

    /* The frame's length, and how many 64-byte blocks of the descriptor to fetch, less one */
    Chunks = (2 + IwlGet16(Descriptor) * 10 + 63) / 64;
    Queue->ByteCounts[Index] = (USHORT)((Header + Payload) | (Chunks - 1) << 14);

    Queue->WritePtr++;
    KeMemoryBarrier();
    IwlBeWrite(Dev, HBUS_TARG_WRPTR, (Queue->WritePtr & 0xFFFF) | Queue->Id << 16);
    NdisReleaseSpinLock(&Dev->TxLock);
    return NDIS_STATUS_SUCCESS;
}

/* iwl_pcie_reclaim: the card is done with the frames before Index */
VOID
IwlBeReclaim(IWLBE_DEVICE *Dev, ULONG QueueId, ULONG Index)
{
    IWLBE_QUEUE *Queue;
    ULONG Count;

    NdisAcquireSpinLock(&Dev->TxLock);
    for (Queue = Dev->Queues; Queue < Dev->Queues + IwlBeQueues; Queue++)
    {
        if (!Queue->Known || Queue->Id != QueueId)
            continue;
        Count = (Index - Queue->ReadPtr) % IWLBE_TX_RING;
        if (Count <= Queue->WritePtr - Queue->ReadPtr)
            Queue->ReadPtr += Count;
    }
    NdisReleaseSpinLock(&Dev->TxLock);
}

/* Waits, for at most a second, until the card is done with the frames that are queued now */
VOID
IwlBeDrainQueue(IWLBE_DEVICE *Dev, IWLBE_QUEUE_USE Use)
{
    IWLBE_QUEUE *Queue = &Dev->Queues[Use];
    ULONG Target, Waited;
    LONG Left;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    NdisAcquireSpinLock(&Dev->TxLock);
    Target = Queue->WritePtr;
    NdisReleaseSpinLock(&Dev->TxLock);

    for (Waited = 0; Waited < 1000 && !Dev->Failed; Waited += 10)
    {
        NdisAcquireSpinLock(&Dev->TxLock);
        Left = (LONG)(Target - Queue->ReadPtr);
        NdisReleaseSpinLock(&Dev->TxLock);
        if (Left <= 0)
            return;
        NdisMSleep(10000);
    }
}

static
BOOLEAN
NTAPI
IwlBeInterrupt(_In_ NDIS_HANDLE MiniportInterruptContext, _Out_ PBOOLEAN QueueDefaultInterruptDpc, _Out_ PULONG TargetProcessors)
{
    IWLBE_DEVICE *Dev = MiniportInterruptContext;
    ULONG Causes;

    *QueueDefaultInterruptDpc = FALSE;
    *TargetProcessors = 0;
    Causes = IwlBeRead(Dev, CSR_INT);
    if (Causes == 0xFFFFFFFF || !(Causes & Dev->Wlan.IntMask))
        return FALSE;

    IwlBeWrite(Dev, CSR_INT_MASK, 0);
    InterlockedOr(&Dev->Wlan.PendingInta, (LONG)Causes);
    *QueueDefaultInterruptDpc = TRUE;
    return TRUE;
}

/* iwl_pcie_irq_handler */
static
VOID
NTAPI
IwlBeInterruptDpc(
    _In_ NDIS_HANDLE MiniportInterruptContext,
    _In_opt_ PVOID MiniportDpcContext,
    _In_ PVOID ReceiveThrottleParameters,
    _In_ PVOID NdisReserved2)
{
    IWLBE_DEVICE *Dev = MiniportInterruptContext;
    ULONG Causes = (ULONG)InterlockedExchange(&Dev->Wlan.PendingInta, 0);

    UNREFERENCED_PARAMETER(MiniportDpcContext);
    UNREFERENCED_PARAMETER(ReceiveThrottleParameters);
    UNREFERENCED_PARAMETER(NdisReserved2);

    InterlockedIncrement(&Dev->Interrupts);
    /* IwlBeStop polls for the confirmation of the reset, so that one stays */
    IwlBeWrite(Dev, CSR_INT, Causes & ~CSR_INT_RESET_DONE);
    if (Causes & (CSR_INT_FH_RX | CSR_INT_SW_RX))
        IwlBeWrite(Dev, CSR_FH_INT_STATUS, CSR_FH_INT_RX_MASK);
    IwlBeProcessRx(Dev);
    if (Causes & (CSR_INT_HW_ERR | CSR_INT_SW_ERR))
    {
        DPRINT1("IWLBE: the firmware stopped, causes %08lx\n", Causes);
        IwlBeFail(Dev);
    }

    NdisAcquireSpinLock(&Dev->Wlan.NicLock);
    IwlBeWrite(Dev, CSR_INT_MASK, Dev->Wlan.IntMask);
    NdisReleaseSpinLock(&Dev->Wlan.NicLock);
}

NDIS_STATUS
IwlBeRegisterInterrupt(IWLBE_DEVICE *Dev)
{
    NDIS_MINIPORT_INTERRUPT_CHARACTERISTICS Characteristics;

    RtlZeroMemory(&Characteristics, sizeof(Characteristics));
    Characteristics.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_INTERRUPT;
    Characteristics.Header.Revision = NDIS_MINIPORT_INTERRUPT_REVISION_1;
    Characteristics.Header.Size = NDIS_SIZEOF_MINIPORT_INTERRUPT_CHARACTERISTICS_REVISION_1;
    Characteristics.InterruptHandler = IwlBeInterrupt;
    Characteristics.InterruptDpcHandler = IwlBeInterruptDpc;
    return NdisMRegisterInterruptEx(Dev->Wlan.AdapterHandle, Dev, &Characteristics, &Dev->Wlan.InterruptHandle);
}

/* iwl_set_hw_address_from_csr: the address the laptop maker set, else the one Intel burned in */
static
BOOLEAN
IwlBeReadMacAddress(IWLBE_DEVICE *Dev)
{
    static const ULONG Registers[] = { CSR_MAC_ADDR_STRAP, CSR_MAC_ADDR_OTP };
    ULONG i, High, Low;

    for (i = 0; i < RTL_NUMBER_OF(Registers); i++)
    {
        High = IwlBeRead(Dev, Registers[i]);
        Low = IwlBeRead(Dev, Registers[i] + 4);
        if (!High || (High & 0x01000000))
            continue;
        Dev->Wlan.MacAddress[0] = (UCHAR)(High >> 24);
        Dev->Wlan.MacAddress[1] = (UCHAR)(High >> 16);
        Dev->Wlan.MacAddress[2] = (UCHAR)(High >> 8);
        Dev->Wlan.MacAddress[3] = (UCHAR)High;
        Dev->Wlan.MacAddress[4] = (UCHAR)(Low >> 8);
        Dev->Wlan.MacAddress[5] = (UCHAR)Low;
        return TRUE;
    }
    return FALSE;
}

static
VOID
IwlBeReadProcessors(IWLBE_DEVICE *Dev)
{
    if (IwlBeWake(Dev))
    {
        Dev->Cpu[0] = IwlBeReadPrph(Dev, PRPH_UMAG_SB_CPU_1_STATUS);
        Dev->Cpu[1] = IwlBeReadPrph(Dev, PRPH_UMAG_SB_CPU_2_STATUS);
        Dev->Cpu[2] = IwlBeReadPrph(Dev, PRPH_WFPM_LMAC1_PD);
        Dev->Cpu[3] = IwlBeReadPrph(Dev, PRPH_UREG_UMAC_CURRENT_PC);
    }
    IwlBeSleep(Dev);
}

/*
 * iwl_pnvm_load and iwl_trans_pcie_ctx_info_v2_load_pnvm, for a firmware that takes the data in pieces.
 * TODO: the radio data and lower power limits that some machines keep in UEFI variables
 */
static
NDIS_STATUS
IwlBeLoadPnvm(IWLBE_DEVICE *Dev, const IWLBE_FIRMWARE *Firmware)
{
    const ULONG *SkuId = Dev->Alive.SkuId;
    ULONGLONG Address, ListAddress;
    IWLBE_SECTION *Chunks;
    ULONG i, Total = 0;
    PUCHAR List, Memory;
    NDIS_STATUS Status = NDIS_STATUS_SUCCESS;

    if (!SkuId[0] && !SkuId[1] && !SkuId[2])
        return NDIS_STATUS_SUCCESS;

    Chunks = ExAllocatePoolWithTag(PagedPool, IWLBE_MAX_SECTIONS * sizeof(*Chunks), IWLBE_TAG);
    if (!Chunks)
        return NDIS_STATUS_RESOURCES;
    if (!SkuId[2])
        Dev->PnvmChunks = IwlBeFindPnvm(&Firmware->Pnvm, SkuId, (Dev->Wlan.HwRev >> 4) & 0xFFF, (Dev->RfId >> 12) & 0xFFF, Chunks);
    if (Dev->PnvmChunks)
    {
        List = IwlBeAllocateDma(Dev, IWLBE_MAX_SECTIONS * sizeof(Address), &ListAddress);
        for (i = 0; List && i < Dev->PnvmChunks; i++)
        {
            Memory = IwlBeAllocateDma(Dev, Chunks[i].Length, &Address);
            if (!Memory)
                break;
            RtlCopyMemory(Memory, Chunks[i].Data, Chunks[i].Length);
            RtlCopyMemory(List + i * sizeof(Address), &Address, sizeof(Address));
            Total += Chunks[i].Length;
        }
        if (List && i == Dev->PnvmChunks)
        {
            RtlCopyMemory(Dev->Scratch->Pnvm, &ListAddress, sizeof(ListAddress));
            RtlCopyMemory(Dev->Scratch->Pnvm + 8, &Total, sizeof(Total));
        }
        else
        {
            Status = NDIS_STATUS_RESOURCES;
        }
    }
    ExFreePoolWithTag(Chunks, IWLBE_TAG);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    KeMemoryBarrier();
    if (IwlBeWake(Dev))
        IwlBeWritePrph(Dev, PRPH_UREG_DOORBELL_TO_ISR6, PRPH_UREG_DOORBELL_PNVM);
    IwlBeSleep(Dev);
    return IwlBeWaitFlag(Dev, &Dev->PnvmDone, 250) ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE;
}

/* _iwl_trans_pcie_start_hw and iwl_trans_pcie_gen2_start_fw, the firmware's ALIVE message, and the radio's data */
NDIS_STATUS
IwlBeStart(IWLBE_DEVICE *Dev, const IWLBE_FIRMWARE *Firmware)
{
    ULONGLONG Context, Loader;

    PAGED_CODE();
    ASSERT(Dev->DmaBlocks == 0);
    ASSERT(!Dev->Loaded);

    Dev->Step = "reserving memory";
    if (!IwlBePrepareMemory(Dev, Firmware, &Context, &Loader))
        return NDIS_STATUS_RESOURCES;

    Dev->Step = "resetting the card";
    if (!IwlBeTakeOwnership(Dev) || !IwlBeReset(Dev) || !IwlBePowerUp(Dev) || !IwlBeWake(Dev))
        return NDIS_STATUS_FAILURE;
    IwlBeWritePrph(Dev, PRPH_UREG_CHICK, PRPH_UREG_CHICK_MSI_ENABLE);
    IwlBeSleep(Dev);

    IwlBeMaskInterrupts(Dev);
    IwlBeWrite(Dev, CSR_MSIX_HW_INT_CAUSES, 0xFFFFFFFF);
    IwlBeWrite(Dev, CSR_UCODE_DRV_GP1_CLR, CSR_GP1_RFKILL);
    IwlBeWrite(Dev, CSR_UCODE_DRV_GP1_CLR, CSR_GP1_CMD_BLOCKED);
    /* TODO: a radio switched off by a key of the laptop, which is only reported */
    Dev->RadioAllowed = !!(IwlBeRead(Dev, CSR_GP_CNTRL) & CSR_GP_RADIO_ALLOWED);
    if (!IwlBePowerUp(Dev))
        return NDIS_STATUS_FAILURE;
    IwlBeSet(Dev, CSR_MAC_SHADOW_CTRL, CSR_MAC_SHADOW_ALL);

    Dev->Step = "loading the firmware";
    KeMemoryBarrier();
    IwlBeWrite64(Dev, CSR_CTXT_INFO_ADDR, Context);
    IwlBeWrite64(Dev, CSR_IML_DATA_ADDR, Loader);
    IwlBeWrite(Dev, CSR_IML_SIZE, Firmware->Loader.Length);
    IwlBeSet(Dev, CSR_BOOT_CTRL, CSR_AUTO_FUNC_BOOT_ENA);
    IwlBeWrite(Dev, CSR_FUNC_SCRATCH, CSR_FUNC_SCRATCH_INIT);
    IwlBeSet(Dev, CSR_GP_CNTRL, CSR_GP_ROM_START);

    if (!IwlBeWaitCause(Dev, CSR_INT_ALIVE, 2000))
    {
        IwlBeReadProcessors(Dev);
        return NDIS_STATUS_FAILURE;
    }
    Dev->Loaded = TRUE;

    /* The card takes receive buffers only from here on */
    Dev->Step = "waiting for the firmware's message";
    Dev->RxDoorbell = IWLBE_RX_BUFFERS - 8;
    IwlBeWrite(Dev, HBUS_TARG_WRPTR, HBUS_TARG_WRPTR_RX_Q0 | Dev->RxDoorbell);
    if (!IwlBeWaitFlag(Dev, &Dev->AliveSeen, 2000))
    {
        IwlBeReadProcessors(Dev);
        return NDIS_STATUS_FAILURE;
    }
    Dev->Step = "checking the firmware's message";
    if (Dev->Alive.Status != IWLBE_ALIVE_OK)
        return NDIS_STATUS_FAILURE;

    Dev->Step = "reading the card's address";
    if (!IwlBeReadMacAddress(Dev))
        return NDIS_STATUS_FAILURE;

    Dev->Step = "loading the radio's data";
    IwlBeEnableInterrupts(Dev);
    return IwlBeLoadPnvm(Dev, Firmware);
}

/* _iwl_trans_pcie_gen2_stop_device. The card uses the memory of IwlBeStart until this returns. */
VOID
IwlBeStop(IWLBE_DEVICE *Dev)
{
    PAGED_CODE();
    ASSERT(Dev->Owned);

    /* The lock lets a frame that is being queued finish */
    NdisAcquireSpinLock(&Dev->TxLock);
    InterlockedExchange(&Dev->Failed, 1);
    NdisReleaseSpinLock(&Dev->TxLock);
    IwlBeMaskInterrupts(Dev);
    if (Dev->Loaded)
    {
        IwlBeWrite(Dev, CSR_DOORBELL_VECTOR, CSR_DOORBELL_RESET);
        if (!IwlBeWaitCause(Dev, CSR_INT_RESET_DONE, 200))
            DPRINT1("IWLBE: the firmware did not confirm the reset\n");
        Dev->Loaded = FALSE;
    }
    IwlBeMaskInterrupts(Dev);

    IwlBeSet(Dev, CSR_GP_CNTRL, CSR_GP_MASTER_DISABLE_REQ);
    if (!IwlBePoll(Dev, CSR_GP_CNTRL, CSR_GP_MASTER_DISABLED, 100))
        DPRINT1("IWLBE: the card did not confirm that it stopped using memory\n");
    NdisMSleep(10000);
    IwlBeSet(Dev, CSR_GP_CNTRL, CSR_GP_SW_RESET);
    NdisMSleep(10000);
    IwlBeClear(Dev, CSR_GP_CNTRL, CSR_GP_MAC_INIT);
    IwlBeReset(Dev);
    IwlBeMaskInterrupts(Dev);
    Dev->Owned = FALSE;
}
