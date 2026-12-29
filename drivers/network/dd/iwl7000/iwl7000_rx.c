/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     Rx ring and interrupt handling, ported from the single-queue, non-ICT,
 *              non-MSI-X path of the Linux iwlwifi pcie transport (pcie/rx.c)
 * COPYRIGHT:   Copyright 2026 Erlbon
 *              Parts copyright Intel, see COPYING.iwlwifi
 */

#include "iwl7000.h"

#define IWL_RBD_AREA_SIZE       (IWL_RX_QUEUE_SIZE * sizeof(ULONG))
#define IWL_RB_STTS_OFFSET      1024
#define IWL_RB_STTS_CLOSED_MASK 0x0FFF

/* The 9000 family: 512 free descriptors of 8 bytes, 512 used ones of 4 bytes, the status block, a page for each */
#define IWL_RX_MQ_USED_OFFSET   PAGE_SIZE
#define IWL_RX_MQ_STTS_OFFSET   (2 * PAGE_SIZE)
#define IWL_RX_MQ_RING_BYTES    (3 * PAGE_SIZE)
C_ASSERT(IWL_RX_MQ_QUEUE_SIZE * sizeof(ULONGLONG) <= PAGE_SIZE);

static
UCHAR
IwlDmaHiAddr(NDIS_PHYSICAL_ADDRESS Pa)
{
    return (UCHAR)(Pa.HighPart & 0xF);
}

/* The DPC puts the mask back when it is done, so IntMask and the register change together */
static
VOID
IwlSetInterruptMask(IWL_DEVICE *Dev, ULONG Mask)
{
    NdisAcquireSpinLock(&Dev->NicLock);
    Dev->IntMask = Mask;
    IwlWrite32(Dev, IWL_CSR_INT_MASK, Mask);
    NdisReleaseSpinLock(&Dev->NicLock);
}

VOID
IwlEnableInterrupts(IWL_DEVICE *Dev)
{
    IwlSetInterruptMask(Dev, IWL_CSR_INI_SET_MASK);
}

VOID
IwlEnableFwLoadInt(IWL_DEVICE *Dev)
{
    IwlSetInterruptMask(Dev, IWL_CSR_INT_BIT_FH_TX);
}

VOID
IwlDisableInterrupts(IWL_DEVICE *Dev)
{
    IwlSetInterruptMask(Dev, 0);
    IwlWrite32(Dev, IWL_CSR_INT, 0xFFFFFFFF);
    IwlWrite32(Dev, IWL_CSR_FH_INT_STATUS, 0xFFFFFFFF);
}

static
ULONG
IwlRbBusAddress(IWL_DEVICE *Dev, ULONG Slot)
{
    NDIS_PHYSICAL_ADDRESS Pa = Dev->Rx.BuffersPa;

    Pa.QuadPart += (LONGLONG)Slot * IWL_RB_SIZE;
    return (ULONG)(Pa.QuadPart >> 8);
}

static
ULONG
IwlRxRingBytes(const IWL_DEVICE *Dev)
{
    return Dev->Is9000 ? IWL_RX_MQ_RING_BYTES : PAGE_SIZE;
}

static
ULONG
IwlRxQueueSize(const IWL_DEVICE *Dev)
{
    return Dev->Is9000 ? IWL_RX_MQ_QUEUE_SIZE : IWL_RX_QUEUE_SIZE;
}

/* iwl_pcie_restock_bd: a 9000 family descriptor carries the buffer's number, from 1, in the low 12 bits of the address */
static
VOID
IwlRxPost(IWL_DEVICE *Dev, ULONG Buffer)
{
    IWL_RX *Rx = &Dev->Rx;

    ASSERT(Buffer < IWL_RX_POSTED);

    if (Dev->Is9000)
    {
        ASSERT(!Rx->Posted[Buffer]);
        ((PULONGLONG)Rx->RingVa)[Rx->Write] = ((ULONGLONG)Rx->BuffersPa.QuadPart + Buffer * IWL_RB_SIZE) | (Buffer + 1);
        Rx->Posted[Buffer] = TRUE;
    }
    else
    {
        ((PULONG)Rx->RingVa)[Rx->Write] = IwlRbBusAddress(Dev, Buffer);
        Rx->SlotBuffer[Rx->Write] = (USHORT)Buffer;
    }
    Rx->Write = (Rx->Write + 1) & (IwlRxQueueSize(Dev) - 1);
}

/* iwl_pcie_get_rxb: the buffer behind the entry at Read, FALSE if the device names one it does not own */
static
BOOLEAN
IwlRxTake(IWL_DEVICE *Dev, PULONG Buffer)
{
    IWL_RX *Rx = &Dev->Rx;
    ULONG Vid;

    if (!Dev->Is9000)
    {
        *Buffer = Rx->SlotBuffer[Rx->Read];
        return TRUE;
    }

    Vid = ((volatile const ULONG *)((PUCHAR)Rx->RingVa + IWL_RX_MQ_USED_OFFSET))[Rx->Read] & IWL_RX_MQ_VID_MASK;
    if (!Vid || Vid > IWL_RX_POSTED || !Rx->Posted[Vid - 1])
    {
        DPRINT1("IWL7000: the device returned Rx buffer %lu, which it does not own\n", Vid);
        return FALSE;
    }
    *Buffer = Vid - 1;
    Rx->Posted[*Buffer] = FALSE;
    return TRUE;
}

/* iwl_pcie_rxq_inc_wr_ptr: the device takes the write pointer in multiples of 8 */
static
VOID
IwlRxPublish(IWL_DEVICE *Dev)
{
    KeMemoryBarrier();
    IwlWrite32(Dev, Dev->Is9000 ? IWL_RFH_Q0_FRBDCB_WIDX_TRG : IWL_FH_RSCSR_CHNL0_WPTR, Dev->Rx.Write & ~7);
}

static
VOID
IwlWritePrph64(IWL_DEVICE *Dev, ULONG Reg, ULONGLONG Value)
{
    IwlWritePrph(Dev, Reg, (ULONG)Value);
    IwlWritePrph(Dev, Reg + 4, (ULONG)(Value >> 32));
}

/* iwl_pcie_rx_mq_hw_init for one queue on a PCIe (not integrated) device */
static
VOID
IwlRxHwInit9000(IWL_DEVICE *Dev)
{
    ULONGLONG RingPa = Dev->Rx.RingPa.QuadPart;

    IwlWritePrph(Dev, IWL_RFH_RXF_DMA_CFG, 0);
    IwlWritePrph(Dev, IWL_RFH_RXF_RXQ_ACTIVE, 0);
    IwlWritePrph64(Dev, IWL_RFH_Q0_FRBDCB_BA_LSB, RingPa);
    IwlWritePrph64(Dev, IWL_RFH_Q0_URBDCB_BA_LSB, RingPa + IWL_RX_MQ_USED_OFFSET);
    IwlWritePrph64(Dev, IWL_RFH_Q0_URBD_STTS_WPTR_LSB, RingPa + IWL_RX_MQ_STTS_OFFSET);
    IwlWritePrph(Dev, IWL_RFH_Q0_FRBDCB_WIDX, 0);
    IwlWritePrph(Dev, IWL_RFH_Q0_FRBDCB_RIDX, 0);
    IwlWritePrph(Dev, IWL_RFH_Q0_URBDCB_WIDX, 0);
    IwlWritePrph(Dev, IWL_RFH_RXF_DMA_CFG,
                 IWL_RFH_DMA_EN | IWL_RFH_RXF_DMA_RB_SIZE_4K | IWL_RFH_RXF_DMA_MIN_RB_4_8 |
                 IWL_RFH_RXF_DMA_DROP_TOO_LARGE | IWL_RFH_RXF_DMA_RBDCB_SIZE_512);
    IwlWritePrph(Dev, IWL_RFH_GEN_CFG,
                 IWL_RFH_GEN_CFG_RFH_DMA_SNOOP | IWL_RFH_GEN_CFG_SERVICE_DMA_SNOOP | IWL_RFH_GEN_CFG_RB_CHUNK_SIZE_128);
    IwlWritePrph(Dev, IWL_RFH_RXF_RXQ_ACTIVE, IWL_RFH_RXQ_ACTIVE_Q0);
}

/* iwl_pcie_rx_hw_init */
static
NDIS_STATUS
IwlRxHwInit7000(IWL_DEVICE *Dev)
{
    IWL_RX *Rx = &Dev->Rx;

    if (!IwlGrabNicAccess(Dev))
        return NDIS_STATUS_FAILURE;

    IwlWrite32(Dev, IWL_FH_MEM_RCSR_CHNL0_CONFIG_REG, 0);
    IwlWrite32(Dev, IWL_FH_MEM_RCSR_CHNL0_RBDCB_WPTR, 0);
    IwlWrite32(Dev, IWL_FH_MEM_RCSR_CHNL0_FLUSH_RB_REQ, 0);
    IwlWrite32(Dev, IWL_FH_RSCSR_CHNL0_RDPTR, 0);
    IwlWrite32(Dev, IWL_FH_RSCSR_CHNL0_WPTR, 0);
    IwlWrite32(Dev, IWL_FH_RSCSR_CHNL0_RBDCB_BASE_REG, (ULONG)(Rx->RingPa.QuadPart >> 8));
    IwlWrite32(Dev, IWL_FH_RSCSR_CHNL0_STTS_WPTR_REG, (ULONG)((Rx->RingPa.QuadPart + IWL_RB_STTS_OFFSET) >> 4));
    IwlWrite32(Dev, IWL_FH_MEM_RCSR_CHNL0_CONFIG_REG,
               IWL_FH_RCSR_RX_CONFIG_CHNL_EN_ENABLE_VAL |
               IWL_FH_RCSR_CHNL0_RX_IGNORE_RXF_EMPTY |
               IWL_FH_RCSR_CHNL0_RX_CONFIG_IRQ_DEST_INT_HOST_VAL |
               IWL_FH_RCSR_RX_CONFIG_REG_VAL_RB_SIZE_4K |
               (IWL_RX_RB_TIMEOUT << IWL_FH_RCSR_RX_CONFIG_REG_IRQ_RBTH_POS) |
               (IWL_RX_QUEUE_SIZE_LOG << IWL_FH_RCSR_RX_CONFIG_RBDCB_SIZE_POS));
    IwlReleaseNicAccess(Dev);
    return NDIS_STATUS_SUCCESS;
}

/* iwl_pcie_rx_init: allocate the ring, program the flow handler, post the buffers */
NDIS_STATUS
IwlRxInit(IWL_DEVICE *Dev)
{
    IWL_RX *Rx = &Dev->Rx;
    BOOLEAN Usable;
    ULONG i;

    if (!Rx->RingVa)
    {
        NdisMAllocateSharedMemory(Dev->AdapterHandle, IwlRxRingBytes(Dev), FALSE, &Rx->RingVa, &Rx->RingPa);
        if (!Rx->RingVa)
            return NDIS_STATUS_RESOURCES;

        NdisMAllocateSharedMemory(Dev->AdapterHandle, IWL_RX_POSTED * IWL_RB_SIZE, FALSE,
                                  &Rx->BuffersVa, &Rx->BuffersPa);
        if (!Rx->BuffersVa)
        {
            IwlRxFree(Dev);
            return NDIS_STATUS_RESOURCES;
        }

        /*
         * The 7000 family addresses these as (pa >> 8) and (pa >> 4), with 4 bits of high address; the
         * 9000 family takes full addresses and needs the low 12 bits for the buffer number.
         */
        if (Dev->Is9000)
            Usable = !(Rx->RingPa.LowPart & IWL_RX_MQ_VID_MASK) && !(Rx->BuffersPa.LowPart & IWL_RX_MQ_VID_MASK);
        else
            Usable = !(Rx->RingPa.LowPart & 0xFF) && !(Rx->BuffersPa.LowPart & 0xFF) &&
                     IwlDmaHiAddr(Rx->RingPa) == Rx->RingPa.HighPart &&
                     IwlDmaHiAddr(Rx->BuffersPa) == Rx->BuffersPa.HighPart;
        if (!Usable)
        {
            DPRINT1("IWL7000: Rx memory not usable (ring %I64x, buffers %I64x)\n",
                    Rx->RingPa.QuadPart, Rx->BuffersPa.QuadPart);
            IwlRxFree(Dev);
            return NDIS_STATUS_RESOURCES;
        }
    }

    RtlZeroMemory(Rx->RingVa, IwlRxRingBytes(Dev));
    RtlZeroMemory(Rx->Posted, sizeof(Rx->Posted));
    Rx->Read = 0;
    Rx->Write = 0;

    if (Dev->Is9000)
        IwlRxHwInit9000(Dev);
    else if (IwlRxHwInit7000(Dev) != NDIS_STATUS_SUCCESS)
        return NDIS_STATUS_FAILURE;

    WRITE_REGISTER_UCHAR((PUCHAR)(Dev->Registers + IWL_CSR_INT_COALESCING), IWL_HOST_INT_TIMEOUT_DEF);

    for (i = 0; i < IWL_RX_POSTED; i++)
        IwlRxPost(Dev, i);
    IwlRxPublish(Dev);

    return NDIS_STATUS_SUCCESS;
}

VOID
IwlRxFree(IWL_DEVICE *Dev)
{
    IWL_RX *Rx = &Dev->Rx;

    if (Rx->BuffersVa)
        NdisMFreeSharedMemory(Dev->AdapterHandle, IWL_RX_POSTED * IWL_RB_SIZE, FALSE, Rx->BuffersVa, Rx->BuffersPa);
    if (Rx->RingVa)
        NdisMFreeSharedMemory(Dev->AdapterHandle, IwlRxRingBytes(Dev), FALSE, Rx->RingVa, Rx->RingPa);
    RtlZeroMemory(Rx, sizeof(*Rx));
}

/* Command responses go to the Tx code, calibration notifications to the calibration code. */
static
VOID
IwlRxDispatch(IWL_DEVICE *Dev, const UCHAR *Packet, ULONG Length)
{
    UCHAR Cmd = Packet[4];
    UCHAR Group = Packet[5];

    if (Cmd == IWL_TX_CMD && Group == 0)
    {
        IwlTxHandleTxResponse(Dev, Packet, Length);
        return;
    }

    IwlTxHandleResponse(Dev, Packet, Length);
    IwlCalibHandleNotification(Dev, Packet, Length);

    if (Cmd == IWL_UCODE_ALIVE_NTFY && Group == 0 && Length >= 8 + sizeof(USHORT))
    {
        USHORT Status = (USHORT)(Packet[8] | (Packet[9] << 8));

        DPRINT1("IWL7000: ALIVE notification, status 0x%04x, %lu bytes\n", Status, Length);
        InterlockedExchange(&Dev->AliveStatus, Status ? Status : 1);
    }
    else if (!IwlScanHandleNotification(Dev, Packet, Length))
    {
        DPRINT1("IWL7000: Rx cmd 0x%02x group 0x%02x, %lu bytes, ignored\n", Cmd, Group, Length);
    }
}

/* iwl_pcie_rx_handle and iwl_pcie_rx_handle_rb: each buffer is handed straight back to the ring */
static
VOID
IwlRxHandle(IWL_DEVICE *Dev)
{
    IWL_RX *Rx = &Dev->Rx;
    ULONG StatusOffset = Dev->Is9000 ? IWL_RX_MQ_STTS_OFFSET : IWL_RB_STTS_OFFSET;
    ULONG Mask = IwlRxQueueSize(Dev) - 1;
    ULONG Closed = (*(volatile const USHORT *)((PUCHAR)Rx->RingVa + StatusOffset) & IWL_RB_STTS_CLOSED_MASK) & Mask;

    KeMemoryBarrier();
    while (Rx->Read != Closed)
    {
        ULONG Buffer;
        PUCHAR Rb;
        ULONG Offset = 0;

        if (!IwlRxTake(Dev, &Buffer))
        {
            Rx->Read = (Rx->Read + 1) & Mask;
            continue;
        }
        Rb = (PUCHAR)Rx->BuffersVa + Buffer * IWL_RB_SIZE;

        while (Offset + 8 < IWL_RB_SIZE)
        {
            ULONG LenAndFlags = *(const ULONG *)(Rb + Offset);
            ULONG Length;

            if (LenAndFlags == IWL_FH_RSCSR_FRAME_INVALID)
                break;

            Length = (LenAndFlags & IWL_FH_RSCSR_FRAME_SIZE_MSK) + sizeof(ULONG);
            if (Length < 8 || Offset + ((Length + IWL_FH_RSCSR_FRAME_ALIGN - 1) & ~(IWL_FH_RSCSR_FRAME_ALIGN - 1)) > IWL_RB_SIZE)
                break;

            /* Firmware with the wide command header may name the legacy commands by their other group */
            if (Rb[Offset + 5] == IWL_ALWAYS_LONG_GROUP)
                Rb[Offset + 5] = IWL_LEGACY_GROUP;
            IwlRxDispatch(Dev, Rb + Offset, Length);
            Offset += (Length + IWL_FH_RSCSR_FRAME_ALIGN - 1) & ~(IWL_FH_RSCSR_FRAME_ALIGN - 1);
        }

        IwlRxPost(Dev, Buffer);
        Rx->Read = (Rx->Read + 1) & Mask;
    }

    IwlRxPublish(Dev);
}

static
BOOLEAN
NTAPI
IwlIsr(
    _In_ NDIS_HANDLE MiniportInterruptContext,
    _Out_ PBOOLEAN QueueDefaultInterruptDpc,
    _Out_ PULONG TargetProcessors)
{
    IWL_DEVICE *Dev = MiniportInterruptContext;
    ULONG Inta;

    UNREFERENCED_PARAMETER(TargetProcessors);

    *QueueDefaultInterruptDpc = FALSE;

    Inta = IwlRead32(Dev, IWL_CSR_INT);
    if (Inta == 0xFFFFFFFF || !(Inta & Dev->IntMask))
        return FALSE;

    /* Mask the device until the DPC has serviced it, as the Linux handler does */
    IwlWrite32(Dev, IWL_CSR_INT_MASK, 0);
    InterlockedOr(&Dev->PendingInta, (LONG)(Inta & Dev->IntMask));
    *QueueDefaultInterruptDpc = TRUE;
    return TRUE;
}

/* The body of iwl_pcie_irq_handler for the causes this milestone needs */
static
VOID
NTAPI
IwlInterruptDpc(
    _In_ NDIS_HANDLE MiniportInterruptContext,
    _In_ PVOID MiniportDpcContext,
    _In_ PVOID ReceiveThrottleParameters,
    _In_ PVOID NdisReserved2)
{
    IWL_DEVICE *Dev = MiniportInterruptContext;
    ULONG Inta = (ULONG)InterlockedExchange(&Dev->PendingInta, 0);
    ULONG Mask = Dev->IntMask;

    UNREFERENCED_PARAMETER(MiniportDpcContext);
    UNREFERENCED_PARAMETER(ReceiveThrottleParameters);
    UNREFERENCED_PARAMETER(NdisReserved2);

    /* Ack everything, including causes that are masked (Linux: inta | ~inta_mask) */
    IwlWrite32(Dev, IWL_CSR_INT, Inta | ~Mask);

    if (Inta & IWL_CSR_INT_BIT_HW_ERR)
        DPRINT1("IWL7000: hardware error\n");
    if (Inta & IWL_CSR_INT_BIT_SW_ERR)
        DPRINT1("IWL7000: firmware error\n");

    if (Inta & (IWL_CSR_INT_BIT_FH_RX | IWL_CSR_INT_BIT_SW_RX | IWL_CSR_INT_BIT_RX_PERIODIC))
    {
        if (Inta & (IWL_CSR_INT_BIT_FH_RX | IWL_CSR_INT_BIT_SW_RX))
            IwlWrite32(Dev, IWL_CSR_FH_INT_STATUS, IWL_CSR_FH_INT_RX_MASK);
        if (Inta & IWL_CSR_INT_BIT_RX_PERIODIC)
            IwlWrite32(Dev, IWL_CSR_INT, IWL_CSR_INT_BIT_RX_PERIODIC);

        /* The periodic interrupt catches an Rx interrupt that raced the status update */
        WRITE_REGISTER_UCHAR((PUCHAR)(Dev->Registers + IWL_CSR_INT_PERIODIC_REG), IWL_CSR_INT_PERIODIC_DIS);
        if (Inta & (IWL_CSR_INT_BIT_FH_RX | IWL_CSR_INT_BIT_SW_RX))
            WRITE_REGISTER_UCHAR((PUCHAR)(Dev->Registers + IWL_CSR_INT_PERIODIC_REG), IWL_CSR_INT_PERIODIC_ENA);

        IwlRxHandle(Dev);
    }

    /* This "Tx" DMA channel is only used to load the firmware */
    if (Inta & IWL_CSR_INT_BIT_FH_TX)
    {
        IwlWrite32(Dev, IWL_CSR_FH_INT_STATUS, IWL_CSR_FH_INT_TX_MASK);
        InterlockedExchange(&Dev->FhTxDone, 1);
    }

    /* Unmask again: only FH_TX while the firmware loads, everything once it has run */
    NdisAcquireSpinLock(&Dev->NicLock);
    IwlWrite32(Dev, IWL_CSR_INT_MASK, Dev->IntMask);
    NdisReleaseSpinLock(&Dev->NicLock);
}

NDIS_STATUS
IwlInterruptInit(IWL_DEVICE *Dev)
{
    NDIS_MINIPORT_INTERRUPT_CHARACTERISTICS Interrupt;

    RtlZeroMemory(&Interrupt, sizeof(Interrupt));
    Interrupt.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_INTERRUPT;
    Interrupt.Header.Revision = NDIS_MINIPORT_INTERRUPT_REVISION_1;
    Interrupt.Header.Size = NDIS_SIZEOF_MINIPORT_INTERRUPT_CHARACTERISTICS_REVISION_1;
    Interrupt.InterruptHandler = IwlIsr;
    Interrupt.InterruptDpcHandler = IwlInterruptDpc;

    return NdisMRegisterInterruptEx(Dev->AdapterHandle, Dev, &Interrupt, &Dev->InterruptHandle);
}

VOID
IwlInterruptFree(IWL_DEVICE *Dev)
{
    if (Dev->InterruptHandle)
    {
        NdisMDeregisterInterruptEx(Dev->InterruptHandle);
        Dev->InterruptHandle = NULL;
    }
}
