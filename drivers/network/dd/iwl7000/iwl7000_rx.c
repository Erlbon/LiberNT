/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Rx ring and interrupt handling, ported from the single-queue, non-ICT,
 *              non-MSI-X path of the Linux iwlwifi pcie transport (pcie/rx.c)
 * COPYRIGHT:   Copyright 2026 Erlbon
 */

#include "iwl7000.h"

#define IWL_RBD_AREA_SIZE       (IWL_RX_QUEUE_SIZE * sizeof(ULONG))
#define IWL_RB_STTS_OFFSET      1024
#define IWL_RB_STTS_CLOSED_MASK 0x0FFF

static
UCHAR
IwlDmaHiAddr(NDIS_PHYSICAL_ADDRESS Pa)
{
    return (UCHAR)(Pa.HighPart & 0xF);
}

VOID
IwlEnableInterrupts(IWL_DEVICE *Dev)
{
    Dev->IntMask = IWL_CSR_INI_SET_MASK;
    IwlWrite32(Dev, IWL_CSR_INT_MASK, Dev->IntMask);
}

VOID
IwlEnableFwLoadInt(IWL_DEVICE *Dev)
{
    Dev->IntMask = IWL_CSR_INT_BIT_FH_TX;
    IwlWrite32(Dev, IWL_CSR_INT_MASK, Dev->IntMask);
}

VOID
IwlDisableInterrupts(IWL_DEVICE *Dev)
{
    Dev->IntMask = 0;
    IwlWrite32(Dev, IWL_CSR_INT_MASK, 0);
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

/* iwl_pcie_rx_init: allocate the ring, program the flow handler, post the buffers */
NDIS_STATUS
IwlRxInit(IWL_DEVICE *Dev)
{
    IWL_RX *Rx = &Dev->Rx;
    PULONG Bd;
    NDIS_PHYSICAL_ADDRESS StatusPa;
    ULONG i;

    if (!Rx->RingVa)
    {
        NdisMAllocateSharedMemory(Dev->AdapterHandle, PAGE_SIZE, FALSE, &Rx->RingVa, &Rx->RingPa);
        if (!Rx->RingVa)
            return NDIS_STATUS_RESOURCES;

        NdisMAllocateSharedMemory(Dev->AdapterHandle, IWL_RX_POSTED * IWL_RB_SIZE, FALSE,
                                  &Rx->BuffersVa, &Rx->BuffersPa);
        if (!Rx->BuffersVa)
        {
            IwlRxFree(Dev);
            return NDIS_STATUS_RESOURCES;
        }

        /* The device addresses these as (pa >> 8) and (pa >> 4), with 4 bits of high address */
        if ((Rx->RingPa.LowPart & 0xFF) || (Rx->BuffersPa.LowPart & 0xFF) ||
            IwlDmaHiAddr(Rx->RingPa) != Rx->RingPa.HighPart ||
            IwlDmaHiAddr(Rx->BuffersPa) != Rx->BuffersPa.HighPart)
        {
            DPRINT1("IWL7000: Rx memory not usable (ring %I64x, buffers %I64x)\n",
                    Rx->RingPa.QuadPart, Rx->BuffersPa.QuadPart);
            IwlRxFree(Dev);
            return NDIS_STATUS_RESOURCES;
        }
    }

    RtlZeroMemory(Rx->RingVa, PAGE_SIZE);
    Rx->Read = 0;
    Rx->Write = 0;
    StatusPa = Rx->RingPa;
    StatusPa.QuadPart += IWL_RB_STTS_OFFSET;

    if (!IwlGrabNicAccess(Dev))
        return NDIS_STATUS_FAILURE;

    /* iwl_pcie_rx_hw_init */
    IwlWrite32(Dev, IWL_FH_MEM_RCSR_CHNL0_CONFIG_REG, 0);
    IwlWrite32(Dev, IWL_FH_MEM_RCSR_CHNL0_RBDCB_WPTR, 0);
    IwlWrite32(Dev, IWL_FH_MEM_RCSR_CHNL0_FLUSH_RB_REQ, 0);
    IwlWrite32(Dev, IWL_FH_RSCSR_CHNL0_RDPTR, 0);
    IwlWrite32(Dev, IWL_FH_RSCSR_CHNL0_WPTR, 0);
    IwlWrite32(Dev, IWL_FH_RSCSR_CHNL0_RBDCB_BASE_REG, (ULONG)(Rx->RingPa.QuadPart >> 8));
    IwlWrite32(Dev, IWL_FH_RSCSR_CHNL0_STTS_WPTR_REG, (ULONG)(StatusPa.QuadPart >> 4));
    IwlWrite32(Dev, IWL_FH_MEM_RCSR_CHNL0_CONFIG_REG,
               IWL_FH_RCSR_RX_CONFIG_CHNL_EN_ENABLE_VAL |
               IWL_FH_RCSR_CHNL0_RX_IGNORE_RXF_EMPTY |
               IWL_FH_RCSR_CHNL0_RX_CONFIG_IRQ_DEST_INT_HOST_VAL |
               IWL_FH_RCSR_RX_CONFIG_REG_VAL_RB_SIZE_4K |
               (IWL_RX_RB_TIMEOUT << IWL_FH_RCSR_RX_CONFIG_REG_IRQ_RBTH_POS) |
               (IWL_RX_QUEUE_SIZE_LOG << IWL_FH_RCSR_RX_CONFIG_RBDCB_SIZE_POS));
    IwlReleaseNicAccess(Dev);

    WRITE_REGISTER_UCHAR((PUCHAR)(Dev->Registers + IWL_CSR_INT_COALESCING), IWL_HOST_INT_TIMEOUT_DEF);

    /* iwl_pcie_rxsq_restock, then iwl_pcie_rxq_inc_wr_ptr */
    Bd = Rx->RingVa;
    for (i = 0; i < IWL_RX_POSTED; i++)
    {
        Bd[i] = IwlRbBusAddress(Dev, i);
        Rx->SlotBuffer[i] = (USHORT)i;
    }
    Rx->Write = IWL_RX_POSTED;
    KeMemoryBarrier();
    IwlWrite32(Dev, IWL_FH_RSCSR_CHNL0_WPTR, Rx->Write & ~7);

    return NDIS_STATUS_SUCCESS;
}

VOID
IwlRxFree(IWL_DEVICE *Dev)
{
    IWL_RX *Rx = &Dev->Rx;

    if (Rx->BuffersVa)
        NdisMFreeSharedMemory(Dev->AdapterHandle, IWL_RX_POSTED * IWL_RB_SIZE, FALSE, Rx->BuffersVa, Rx->BuffersPa);
    if (Rx->RingVa)
        NdisMFreeSharedMemory(Dev->AdapterHandle, PAGE_SIZE, FALSE, Rx->RingVa, Rx->RingPa);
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

        DPRINT1("IWL7000: ALIVE notification, status 0x%04x\n", Status);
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
    PULONG Bd = Rx->RingVa;
    const USHORT *Status = (const USHORT *)((PUCHAR)Rx->RingVa + IWL_RB_STTS_OFFSET);
    ULONG Closed = (*(volatile const USHORT *)Status & IWL_RB_STTS_CLOSED_MASK) & (IWL_RX_QUEUE_SIZE - 1);

    KeMemoryBarrier();
    while (Rx->Read != Closed)
    {
        ULONG Buffer = Rx->SlotBuffer[Rx->Read];
        const UCHAR *Rb = (PUCHAR)Rx->BuffersVa + Buffer * IWL_RB_SIZE;
        ULONG Offset = 0;

        while (Offset + 8 < IWL_RB_SIZE)
        {
            ULONG LenAndFlags = *(const ULONG *)(Rb + Offset);
            ULONG Length;

            if (LenAndFlags == IWL_FH_RSCSR_FRAME_INVALID)
                break;

            Length = (LenAndFlags & IWL_FH_RSCSR_FRAME_SIZE_MSK) + sizeof(ULONG);
            if (Length < 8 || Offset + ((Length + IWL_FH_RSCSR_FRAME_ALIGN - 1) & ~(IWL_FH_RSCSR_FRAME_ALIGN - 1)) > IWL_RB_SIZE)
                break;

            IwlRxDispatch(Dev, Rb + Offset, Length);
            Offset += (Length + IWL_FH_RSCSR_FRAME_ALIGN - 1) & ~(IWL_FH_RSCSR_FRAME_ALIGN - 1);
        }

        Bd[Rx->Write] = IwlRbBusAddress(Dev, Buffer);
        Rx->SlotBuffer[Rx->Write] = (USHORT)Buffer;
        Rx->Write = (Rx->Write + 1) & (IWL_RX_QUEUE_SIZE - 1);
        Rx->Read = (Rx->Read + 1) & (IWL_RX_QUEUE_SIZE - 1);
    }

    KeMemoryBarrier();
    IwlWrite32(Dev, IWL_FH_RSCSR_CHNL0_WPTR, Rx->Write & ~7);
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
    IwlWrite32(Dev, IWL_CSR_INT_MASK, Mask);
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
