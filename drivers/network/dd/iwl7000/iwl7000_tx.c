/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Host command queue setup, ported from iwl_pcie_tx_alloc, iwl_pcie_tx_init,
 *              iwl_pcie_tx_start and iwl_trans_pcie_txq_enable in the Linux pcie/tx.c.
 *              Only queue 0 (the command queue) is created; the data queues come with M6.
 * COPYRIGHT:   Copyright 2026 Erlbon
 */

#include "iwl7000.h"

/* iwl_pcie_tx_alloc and iwl_pcie_tx_init (the part for the command queue) */
NDIS_STATUS
IwlTxInit(IWL_DEVICE *Dev)
{
    IWL_TX *Tx = &Dev->Tx;
    NDIS_PHYSICAL_ADDRESS TfdPa;

    if (!Tx->Va)
    {
        NdisMAllocateSharedMemory(Dev->AdapterHandle, IWL_TX_AREA_SIZE, FALSE, &Tx->Va, &Tx->Pa);
        if (!Tx->Va)
            return NDIS_STATUS_RESOURCES;

        /* KW is addressed as (pa >> 4), the TFD ring as (pa >> 8), the byte count tables as (pa >> 10) */
        if ((Tx->Pa.LowPart & 0xFFF) || (ULONGLONG)Tx->Pa.QuadPart + IWL_TX_AREA_SIZE > 0x1000000000ULL)
        {
            DPRINT1("IWL7000: Tx memory not usable (%I64x)\n", Tx->Pa.QuadPart);
            IwlTxFree(Dev);
            return NDIS_STATUS_RESOURCES;
        }
    }

    RtlZeroMemory(Tx->Va, IWL_TX_AREA_SIZE);
    Tx->WritePtr = 0;
    Tx->ReadPtr = 0;
    TfdPa = Tx->Pa;
    TfdPa.QuadPart += IWL_TX_TFD_OFFSET;

    IwlWritePrph(Dev, IWL_SCD_TXFACT, 0);

    if (!IwlGrabNicAccess(Dev))
        return NDIS_STATUS_FAILURE;

    IwlWrite32(Dev, IWL_FH_KW_MEM_ADDR_REG, (ULONG)((Tx->Pa.QuadPart + IWL_TX_KW_OFFSET) >> 4));
    IwlWrite32(Dev, IWL_FH_MEM_CBBC_0_15_LOWER_BOUND + 4 * IWL_CMD_QUEUE, (ULONG)(TfdPa.QuadPart >> 8));
    IwlWrite32(Dev, IWL_FH_MEM_CBBC_0_15_LOWER_BOUND + 4 * IWL_AUX_QUEUE,
               (ULONG)((Tx->Pa.QuadPart + IWL_TX_AUX_TFD_OFFSET) >> 8));
    IwlReleaseNicAccess(Dev);

    /* The Linux driver also sets ENABLE_31_QUEUES because the 7000 family has 31 queues */
    IwlSetBitsPrph(Dev, IWL_SCD_GP_CTRL, IWL_SCD_GP_CTRL_AUTO_ACTIVE_MODE | IWL_SCD_GP_CTRL_ENABLE_31_QUEUES);
    return NDIS_STATUS_SUCCESS;
}

/*
 * iwl_pcie_tx_start, run once the firmware is ALIVE: the scheduler SRAM base comes from the
 * firmware. iwl_trans_ac_txq_enable for the command queue is inlined at the point Linux calls it.
 */
NDIS_STATUS
IwlTxStart(IWL_DEVICE *Dev)
{
    IWL_TX *Tx = &Dev->Tx;
    ULONG Chan;
    ULONG ContextDwords = (IWL_SCD_TRANS_TBL_OFFSET_QUEUE(IWL_NUM_OF_QUEUES) - IWL_SCD_CONTEXT_MEM_LOWER_BOUND) / sizeof(ULONG);

    Tx->ScdBase = IwlReadPrph(Dev, IWL_SCD_SRAM_BASE_ADDR);
    IwlZeroMem(Dev, Tx->ScdBase + IWL_SCD_CONTEXT_MEM_LOWER_BOUND, ContextDwords);
    IwlWritePrph(Dev, IWL_SCD_DRAM_BASE_ADDR, (ULONG)((Tx->Pa.QuadPart + IWL_TX_BC_OFFSET) >> 10));

    /* Enable the command queue on its FIFO; the scheduler is off while the queue is configured */
    IwlWritePrph(Dev, IWL_SCD_EN_CTRL, 0);
    IwlWritePrph(Dev, IWL_SCD_QUEUE_STATUS_BITS(IWL_CMD_QUEUE),
                 (0 << IWL_SCD_QUEUE_STTS_REG_POS_ACTIVE) | (1 << IWL_SCD_QUEUE_STTS_REG_POS_SCD_ACT_EN));
    IwlClearBitsPrph(Dev, IWL_SCD_AGGR_SEL, 1 << IWL_CMD_QUEUE);

    if (!IwlGrabNicAccess(Dev))
        return NDIS_STATUS_FAILURE;
    IwlWrite32(Dev, IWL_HBUS_TARG_WRPTR, (Tx->WritePtr & 0xFF) | (IWL_CMD_QUEUE << 8));
    IwlReleaseNicAccess(Dev);

    IwlWritePrph(Dev, IWL_SCD_QUEUE_RDPTR(IWL_CMD_QUEUE), Tx->ReadPtr);
    IwlWriteMem32(Dev, Tx->ScdBase + IWL_SCD_CONTEXT_QUEUE_OFFSET(IWL_CMD_QUEUE), 0);
    IwlWriteMem32(Dev, Tx->ScdBase + IWL_SCD_CONTEXT_QUEUE_OFFSET(IWL_CMD_QUEUE) + sizeof(ULONG),
                  IWL_SCD_WIN_AND_FRAME_LIMIT);
    IwlWritePrph(Dev, IWL_SCD_QUEUE_STATUS_BITS(IWL_CMD_QUEUE),
                 (1 << IWL_SCD_QUEUE_STTS_REG_POS_ACTIVE) |
                 (IWL_CMD_FIFO << IWL_SCD_QUEUE_STTS_REG_POS_TXF) |
                 (1 << IWL_SCD_QUEUE_STTS_REG_POS_WSL) |
                 IWL_SCD_QUEUE_STTS_REG_MSK);
    IwlWritePrph(Dev, IWL_SCD_EN_CTRL, 1 << IWL_CMD_QUEUE);

    /* iwl_scd_activate_fifos: FIFOs 0 to 7 */
    IwlWritePrph(Dev, IWL_SCD_TXFACT, 0xFF);

    if (!IwlGrabNicAccess(Dev))
        return NDIS_STATUS_FAILURE;
    for (Chan = 0; Chan < IWL_FH_TCSR_CHNL_NUM; Chan++)
        IwlWrite32(Dev, IWL_FH_TCSR_CHNL_TX_CONFIG_REG(Chan),
                   IWL_FH_TCSR_TX_CONFIG_REG_VAL_DMA_CHNL_ENABLE |
                   IWL_FH_TCSR_TX_CONFIG_REG_VAL_DMA_CREDIT_ENABLE);
    IwlSetBit(Dev, IWL_FH_TX_CHICKEN_BITS_REG, IWL_FH_TX_CHICKEN_BITS_SCD_AUTO_RETRY_EN);
    IwlReleaseNicAccess(Dev);

    /* Enable L1-Active (family below 8000) */
    IwlClearBitsPrph(Dev, IWL_APMG_PCIDEV_STT_REG, IWL_APMG_PCIDEV_STT_VAL_L1_ACT_DIS);
    return NDIS_STATUS_SUCCESS;
}

/*
 * iwl_mvm_enable_aux_snif_queue: iwl_trans_pcie_txq_enable with a config, for a queue that is not
 * the command queue, not aggregating, starting at ring index 0. No frames are sent on it yet.
 */
NDIS_STATUS
IwlTxEnableAuxQueue(IWL_DEVICE *Dev)
{
    IwlWritePrph(Dev, IWL_SCD_QUEUE_STATUS_BITS(IWL_AUX_QUEUE),
                 (0 << IWL_SCD_QUEUE_STTS_REG_POS_ACTIVE) | (1 << IWL_SCD_QUEUE_STTS_REG_POS_SCD_ACT_EN));
    IwlSetBitsPrph(Dev, IWL_SCD_QUEUECHAIN_SEL, 1 << IWL_AUX_QUEUE);
    IwlClearBitsPrph(Dev, IWL_SCD_AGGR_SEL, 1 << IWL_AUX_QUEUE);

    if (!IwlGrabNicAccess(Dev))
        return NDIS_STATUS_FAILURE;
    IwlWrite32(Dev, IWL_HBUS_TARG_WRPTR, IWL_AUX_QUEUE << 8);
    IwlReleaseNicAccess(Dev);

    IwlWritePrph(Dev, IWL_SCD_QUEUE_RDPTR(IWL_AUX_QUEUE), 0);
    IwlWriteMem32(Dev, Dev->Tx.ScdBase + IWL_SCD_CONTEXT_QUEUE_OFFSET(IWL_AUX_QUEUE), 0);
    IwlWriteMem32(Dev, Dev->Tx.ScdBase + IWL_SCD_CONTEXT_QUEUE_OFFSET(IWL_AUX_QUEUE) + sizeof(ULONG),
                  IWL_SCD_WIN_AND_FRAME_LIMIT);
    IwlWritePrph(Dev, IWL_SCD_QUEUE_STATUS_BITS(IWL_AUX_QUEUE),
                 (1 << IWL_SCD_QUEUE_STTS_REG_POS_ACTIVE) |
                 (IWL_AUX_FIFO << IWL_SCD_QUEUE_STTS_REG_POS_TXF) |
                 (1 << IWL_SCD_QUEUE_STTS_REG_POS_WSL) |
                 IWL_SCD_QUEUE_STTS_REG_MSK);
    return NDIS_STATUS_SUCCESS;
}

/* iwl_pcie_txq_build_tfd + iwl_pcie_gen1_tfd_set_tb: TB i is at byte 4 + 6 * i, the TFD is 128 bytes */
static
VOID
IwlTfdAddTb(PUCHAR Tfd, ULONG Index, ULONGLONG Address, ULONG Length)
{
    PUCHAR Tb = Tfd + 4 + 6 * Index;
    USHORT HiAndLength = (USHORT)((Length << 4) | (ULONG)((Address >> 32) & 0xF));
    ULONG Lo = (ULONG)Address;

    RtlCopyMemory(Tb, &Lo, sizeof(ULONG));
    RtlCopyMemory(Tb + 4, &HiAndLength, sizeof(USHORT));
    Tfd[3] = (UCHAR)(Index + 1);
}

/*
 * iwl_pcie_enqueue_hcmd followed by the wait (a command in a group gets the wide header, as
 * Linux does with wide_cmd_header set). Header, Data and
 * Data2 are joined in one staging buffer: the first IWL_FIRST_TB_SIZE bytes are copied to a
 * buffer of their own (TB 0), the rest of the staging buffer is TB 1. One command at a time;
 * the caller must not touch registers while it waits, because the NIC is held awake by
 * MAC_ACCESS_REQ (apmg_wake_up_wa) until the response has been reclaimed.
 */
NDIS_STATUS
IwlSendCommand(
    IWL_DEVICE *Dev,
    ULONG CmdId,
    const VOID *Data,
    ULONG Length,
    const VOID *Data2,
    ULONG Length2,
    PVOID Response,
    ULONG ResponseMax,
    PULONG ResponseLength)
{
    IWL_TX *Tx = &Dev->Tx;
    ULONG Slot = Tx->WritePtr & (IWL_CMD_SLOTS - 1);
    UCHAR Group = (UCHAR)(CmdId >> 8);
    ULONG HeaderSize = Group ? 8 : 4;
    ULONG CopySize = HeaderSize + Length + Length2;
    ULONG FirstSize = CopySize < IWL_FIRST_TB_SIZE ? CopySize : IWL_FIRST_TB_SIZE;
    PUCHAR CmdBuf = (PUCHAR)Tx->Va + IWL_TX_CMD_OFFSET;
    PUCHAR FirstTb = (PUCHAR)Tx->Va + IWL_TX_FIRST_TB_OFFSET + Slot * IWL_FIRST_TB_STRIDE;
    PUCHAR Tfd = (PUCHAR)Tx->Va + IWL_TX_TFD_OFFSET + Tx->WritePtr * IWL_TFD_SIZE;
    ULONGLONG BasePa = Tx->Pa.QuadPart;
    USHORT Sequence = (USHORT)(IWL_QUEUE_TO_SEQ(IWL_CMD_QUEUE) | Tx->WritePtr);
    ULONG Waited;

    if (!Tx->Va || Tx->CmdPending || Length + Length2 > IWL_CMD_PAYLOAD_MAX)
        return NDIS_STATUS_FAILURE;

    /* iwl_pcie_set_cmd_in_flight: keep the NIC awake until the response is in */
    if (!IwlGrabNicAccess(Dev))
        return NDIS_STATUS_FAILURE;

    CmdBuf[0] = (UCHAR)CmdId;
    CmdBuf[1] = Group;
    CmdBuf[2] = (UCHAR)Sequence;
    CmdBuf[3] = (UCHAR)(Sequence >> 8);
    if (Group)
    {
        /* iwl_cmd_header_wide: payload length, reserved, version (always 0 here) */
        CmdBuf[4] = (UCHAR)(Length + Length2);
        CmdBuf[5] = (UCHAR)((Length + Length2) >> 8);
        CmdBuf[6] = 0;
        CmdBuf[7] = (UCHAR)(CmdId >> 16);
    }
    if (Length)
        RtlCopyMemory(CmdBuf + HeaderSize, Data, Length);
    if (Length2)
        RtlCopyMemory(CmdBuf + HeaderSize + Length, Data2, Length2);

    RtlCopyMemory(FirstTb, CmdBuf, FirstSize);
    RtlZeroMemory(Tfd, IWL_TFD_SIZE);
    IwlTfdAddTb(Tfd, 0, BasePa + IWL_TX_FIRST_TB_OFFSET + Slot * IWL_FIRST_TB_STRIDE, FirstSize);
    if (CopySize > FirstSize)
        IwlTfdAddTb(Tfd, 1, BasePa + IWL_TX_CMD_OFFSET + FirstSize, CopySize - FirstSize);

    Tx->CmdId = CmdId & 0xFFFF;
    Tx->CmdResp = Response;
    Tx->CmdRespMax = ResponseMax;
    Tx->CmdRespLen = 0;
    InterlockedExchange(&Tx->CmdDone, 0);
    InterlockedExchange(&Tx->CmdPending, 1);

    Tx->WritePtr = (Tx->WritePtr + 1) & (IWL_TFD_RING_SIZE - 1);
    KeMemoryBarrier();
    IwlWrite32(Dev, IWL_HBUS_TARG_WRPTR, Tx->WritePtr | (IWL_CMD_QUEUE << 8));

    for (Waited = 0; Waited < IWL_CMD_TIMEOUT_MS; Waited++)
    {
        if (Tx->CmdDone)
        {
            if (ResponseLength)
                *ResponseLength = Tx->CmdRespLen;
            return NDIS_STATUS_SUCCESS;
        }
        NdisMSleep(1000);
    }

    DPRINT1("IWL7000: command 0x%04lx timed out\n", CmdId);
    InterlockedExchange(&Tx->CmdPending, 0);
    IwlReleaseNicAccess(Dev);
    return NDIS_STATUS_FAILURE;
}

/*
 * iwl_pcie_hcmd_complete, called from the Rx DPC for every packet: a packet that is not a
 * firmware notification and matches the command in flight is its response.
 */
VOID
IwlTxHandleResponse(IWL_DEVICE *Dev, const UCHAR *Packet, ULONG Length)
{
    IWL_TX *Tx = &Dev->Tx;
    USHORT Sequence = (USHORT)(Packet[6] | (Packet[7] << 8));
    ULONG PayloadLength;

    if (!Tx->CmdPending || (Sequence & IWL_SEQ_RX_FRAME))
        return;

    if (IWL_SEQ_TO_QUEUE(Sequence) != IWL_CMD_QUEUE || (ULONG)(Packet[4] | (Packet[5] << 8)) != Tx->CmdId ||
        IWL_SEQ_TO_INDEX(Sequence) != ((Tx->WritePtr - 1) & (IWL_TFD_RING_SIZE - 1)))
    {
        DPRINT1("IWL7000: unexpected command response cmd 0x%02x seq 0x%04x\n", Packet[4], Sequence);
        return;
    }

    PayloadLength = Length - 8;
    if (Tx->CmdResp)
    {
        Tx->CmdRespLen = PayloadLength < Tx->CmdRespMax ? PayloadLength : Tx->CmdRespMax;
        RtlCopyMemory(Tx->CmdResp, Packet + 8, Tx->CmdRespLen);
    }

    Tx->ReadPtr = Tx->WritePtr;
    IwlReleaseNicAccess(Dev);
    InterlockedExchange(&Tx->CmdPending, 0);
    InterlockedExchange(&Tx->CmdDone, 1);
}

VOID
IwlTxFree(IWL_DEVICE *Dev)
{
    IWL_TX *Tx = &Dev->Tx;

    if (Tx->Va)
        NdisMFreeSharedMemory(Dev->AdapterHandle, IWL_TX_AREA_SIZE, FALSE, Tx->Va, Tx->Pa);
    RtlZeroMemory(Tx, sizeof(*Tx));
}
