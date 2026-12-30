/*
 * PROJECT:     LiberNT Intel Wi-Fi 7 BE201 miniport
 * LICENSE:     GPL-2.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     Identifies the card, starts its firmware and stops the card again, as the Linux iwlwifi
 *              PCIe transport does (pcie/trans.c, pcie/trans-gen2.c, pcie/ctxt-info-v2.c, pcie/rx.c)
 * COPYRIGHT:   Copyright 2026 LiberNT
 *              Parts copyright Intel, see COPYING.iwlwifi
 *
 * Everything runs in the miniport's initialize call, one thread at PASSIVE_LEVEL, and the card's
 * interrupts stay masked: its cause registers are polled.
 */

#include "iwlbe.h"

#define IWLBE_FW_MAGIC          0x0A4C5749
#define IWLBE_FW_HEADER         88
#define IWLBE_TLV_SEC_RT        19
#define IWLBE_TLV_IML           52
#define IWLBE_SEPARATOR_CPU     0xFFFFCCCC
#define IWLBE_SEPARATOR_PAGING  0xAAAABBBB

#define IWLBE_PACKET_LENGTH     0x3FFF
#define IWLBE_PACKET_NONE       0x55550000
#define IWLBE_PACKET_ALIGN      64

static
ULONG
IwlBeRead(IWLBE_DEVICE *Dev, ULONG Register)
{
    ASSERT(Register + sizeof(ULONG) <= Dev->RegistersLength);
    return READ_REGISTER_ULONG((PULONG)(Dev->Registers + Register));
}

static
VOID
IwlBeWrite(IWLBE_DEVICE *Dev, ULONG Register, ULONG Value)
{
    ASSERT(Register + sizeof(ULONG) <= Dev->RegistersLength);
    WRITE_REGISTER_ULONG((PULONG)(Dev->Registers + Register), Value);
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
    IwlBeWrite(Dev, CSR_INT_MASK, 0);
    IwlBeWrite(Dev, CSR_INT, 0xFFFFFFFF);
    IwlBeWrite(Dev, CSR_FH_INT_STATUS, 0xFFFFFFFF);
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
    Dev->HwRev = IwlBeRead(Dev, CSR_HW_REV);
    Type = (Dev->HwRev >> 4) & 0xFFF;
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
    Dev->HwRev |= Step;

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

static
ULONG
IwlBeGet32(const UCHAR *Data)
{
    return *(const ULONG UNALIGNED *)Data;
}

/* The sections of the regular image: LMAC, a separator, UMAC, a separator, then what the card pages in from the host */
BOOLEAN
IwlBeParseFirmware(const UCHAR *File, ULONG Length, IWLBE_FIRMWARE *Firmware)
{
    ULONG Offset, Type, Size, Part = IwlBeLmac;
    const UCHAR *Data;

    PAGED_CODE();

    RtlZeroMemory(Firmware, sizeof(*Firmware));
    if (Length < IWLBE_FW_HEADER || IwlBeGet32(File) || IwlBeGet32(File + 4) != IWLBE_FW_MAGIC)
        return FALSE;

    for (Offset = IWLBE_FW_HEADER; Offset < Length; Offset += (Size + 3) & ~3UL)
    {
        if (Length - Offset < 8)
            return FALSE;
        Type = IwlBeGet32(File + Offset);
        Size = IwlBeGet32(File + Offset + 4);
        Offset += 8;
        if (Size > Length - Offset)
            return FALSE;
        Data = File + Offset;

        if (Type == IWLBE_TLV_IML)
        {
            Firmware->Loader.Data = Data;
            Firmware->Loader.Length = Size;
        }
        else if (Type == IWLBE_TLV_SEC_RT)
        {
            if (Size <= 4)
                return FALSE;
            if (IwlBeGet32(Data) == IWLBE_SEPARATOR_CPU || IwlBeGet32(Data) == IWLBE_SEPARATOR_PAGING)
            {
                if (Part != (IwlBeGet32(Data) == IWLBE_SEPARATOR_CPU ? IwlBeLmac : IwlBeUmac))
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
    NdisMAllocateSharedMemory(Dev->AdapterHandle, Block->Length, TRUE, &Block->Base, &Block->Physical);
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

        NdisMFreeSharedMemory(Dev->AdapterHandle, Block->Length, TRUE, Block->Base, Block->Physical);
    }
}

/* iwl_pcie_ctxt_info_v2_alloc and the receive and command queues it points to */
static
BOOLEAN
IwlBePrepareMemory(IWLBE_DEVICE *Dev, const IWLBE_FIRMWARE *Firmware, PULONGLONG ContextAddress, PULONGLONG LoaderAddress)
{
    ULONGLONG Address, Free, Used, Closed, Commands, Info, ScratchAddress, *Images[IwlBeParts];
    IWLBE_FREE_BUFFER *FreeRing;
    IWLBE_CONTEXT_INFO *Context;
    IWLBE_SCRATCH *Scratch;
    PVOID Memory;
    ULONG Part, i;

    FreeRing = IwlBeAllocateDma(Dev, IWLBE_RX_RING * sizeof(*FreeRing), &Free);
    Dev->UsedRing = IwlBeAllocateDma(Dev, IWLBE_RX_RING * sizeof(*Dev->UsedRing), &Used);
    Dev->RxClosed = IwlBeAllocateDma(Dev, sizeof(*Dev->RxClosed), &Closed);
    Dev->RxBuffers = IwlBeAllocateDma(Dev, IWLBE_RX_BUFFERS * IWLBE_RX_BUFFER_SIZE, &Address);
    if (!FreeRing || !Dev->UsedRing || !Dev->RxClosed || !Dev->RxBuffers)
        return FALSE;
    for (i = 0; i < IWLBE_RX_BUFFERS; i++)
    {
        FreeRing[i].Id = (USHORT)(i + 1);
        FreeRing[i].Address = Address + i * IWLBE_RX_BUFFER_SIZE;
    }

    /* No command is sent yet, but the firmware wants the queue. The second half of the info page takes unused indices. */
    Memory = IwlBeAllocateDma(Dev, IWLBE_CMD_RING * 256, &Commands);
    Scratch = IwlBeAllocateDma(Dev, sizeof(*Scratch), &ScratchAddress);
    Context = IwlBeAllocateDma(Dev, sizeof(*Context), ContextAddress);
    if (!Memory || !Scratch || !Context || !IwlBeAllocateDma(Dev, PAGE_SIZE, &Info))
        return FALSE;

    Scratch->MacId = (USHORT)Dev->HwRev;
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

/* Looks through the packets of one receive buffer for the firmware's ALIVE message */
static
BOOLEAN
IwlBeFindAlive(IWLBE_DEVICE *Dev, const UCHAR *Buffer)
{
    ULONG Offset = 0, Length;

    while (Offset + 8 <= IWLBE_RX_BUFFER_SIZE && IwlBeGet32(Buffer + Offset) != IWLBE_PACKET_NONE)
    {
        Length = IwlBeGet32(Buffer + Offset) & IWLBE_PACKET_LENGTH;
        if (Length < 4 || Length > IWLBE_RX_BUFFER_SIZE - Offset - 4)
            return FALSE;
        /* The message is command 1 of the legacy or the long group */
        if (Buffer[Offset + 4] == 1 && Buffer[Offset + 5] <= 1 && Length - 4 == sizeof(Dev->Alive))
        {
            RtlCopyMemory(&Dev->Alive, Buffer + Offset + 8, sizeof(Dev->Alive));
            return TRUE;
        }
        Offset += (Length + 4 + IWLBE_PACKET_ALIGN - 1) & ~(IWLBE_PACKET_ALIGN - 1);
    }
    return FALSE;
}

static
BOOLEAN
IwlBeWaitAlive(IWLBE_DEVICE *Dev)
{
    ULONG Waited, Next = 0, Closed;

    for (Waited = 0; Waited < 2000; Waited += 10)
    {
        Closed = *Dev->RxClosed % IWLBE_RX_RING;
        KeMemoryBarrier();
        for (; Next != Closed && Next < IWLBE_RX_BUFFERS; Next++)
        {
            ULONG Id = Dev->UsedRing[Next].Id;

            if (!Id || Id > IWLBE_RX_BUFFERS)
                return FALSE;
            if (IwlBeFindAlive(Dev, Dev->RxBuffers + (Id - 1) * IWLBE_RX_BUFFER_SIZE))
                return TRUE;
        }
        NdisMSleep(10000);
    }
    return FALSE;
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
        Dev->MacAddress[0] = (UCHAR)(High >> 24);
        Dev->MacAddress[1] = (UCHAR)(High >> 16);
        Dev->MacAddress[2] = (UCHAR)(High >> 8);
        Dev->MacAddress[3] = (UCHAR)High;
        Dev->MacAddress[4] = (UCHAR)(Low >> 8);
        Dev->MacAddress[5] = (UCHAR)Low;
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
 * _iwl_trans_pcie_start_hw and iwl_trans_pcie_gen2_start_fw, up to the firmware's ALIVE message.
 * TODO: loading the radio's PNVM data, and with it every command that uses the radio
 */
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
    IwlBeWrite(Dev, HBUS_TARG_WRPTR, HBUS_TARG_WRPTR_RX_Q0 | (IWLBE_RX_BUFFERS - 8));
    if (!IwlBeWaitAlive(Dev))
    {
        IwlBeReadProcessors(Dev);
        return NDIS_STATUS_FAILURE;
    }
    Dev->Step = "checking the firmware's message";
    if (Dev->Alive.Status != IWLBE_ALIVE_OK)
        return NDIS_STATUS_FAILURE;

    Dev->Step = "reading the card's address";
    return IwlBeReadMacAddress(Dev) ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE;
}

/* _iwl_trans_pcie_gen2_stop_device. The card uses the memory of IwlBeStart until this returns. */
VOID
IwlBeStop(IWLBE_DEVICE *Dev)
{
    PAGED_CODE();
    ASSERT(Dev->Owned);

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
}
