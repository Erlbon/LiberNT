/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     Host command queue setup, ported from iwl_pcie_tx_alloc, iwl_pcie_tx_init,
 *              iwl_pcie_tx_start and iwl_trans_pcie_txq_enable in the Linux pcie/tx.c.
 *              Queue 0 is the command queue; the BSS queue 4 carries every frame to the AP
 *              (management frames and EAPOL, from iwl_trans_pcie_tx and mvm/tx.c). Aggregation, QoS
 *              and encryption by the firmware come with M6.
 * COPYRIGHT:   Copyright 2026 Erlbon
 *              Parts copyright Intel, see COPYING.iwlwifi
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
    Tx->BssWritePtr = 0;
    Tx->BssReadPtr = 0;
    Tx->QueuesEnabled = 0;
    TfdPa = Tx->Pa;
    TfdPa.QuadPart += IWL_TX_TFD_OFFSET;

    IwlWritePrph(Dev, IWL_SCD_TXFACT, 0);

    if (!IwlGrabNicAccess(Dev))
        return NDIS_STATUS_FAILURE;

    IwlWrite32(Dev, IWL_FH_KW_MEM_ADDR_REG, (ULONG)((Tx->Pa.QuadPart + IWL_TX_KW_OFFSET) >> 4));
    IwlWrite32(Dev, IWL_FH_MEM_CBBC_0_15_LOWER_BOUND + 4 * IWL_CMD_QUEUE, (ULONG)(TfdPa.QuadPart >> 8));
    IwlWrite32(Dev, IWL_FH_MEM_CBBC_0_15_LOWER_BOUND + 4 * IWL_AUX_QUEUE,
               (ULONG)((Tx->Pa.QuadPart + IWL_TX_AUX_TFD_OFFSET) >> 8));
    IwlWrite32(Dev, IWL_FH_MEM_CBBC_0_15_LOWER_BOUND + 4 * IWL_BSS_QUEUE,
               (ULONG)((Tx->Pa.QuadPart + IWL_TX_BSS_TFD_OFFSET) >> 8));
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
    if (!Dev->Is9000)
        IwlClearBitsPrph(Dev, IWL_APMG_PCIDEV_STT_REG, IWL_APMG_PCIDEV_STT_VAL_L1_ACT_DIS);
    return NDIS_STATUS_SUCCESS;
}

/*
 * iwl_mvm_enable_txq for a queue that does not aggregate. The mvm op mode passes no config to
 * iwl_trans_pcie_txq_enable, so the host only puts both ring pointers at index 0 and the firmware
 * sets up the scheduler (FIFO, window) from SCD_QUEUE_CFG (struct iwl_scd_txq_cfg_cmd).
 */
NDIS_STATUS
IwlTxEnableQueue(IWL_DEVICE *Dev, ULONG Queue, ULONG Fifo, ULONG StaId, ULONG Tid)
{
    UCHAR Cmd[IWL_SCD_QUEUE_CFG_SIZE] = {0};
    NDIS_STATUS Status;

    if (!IwlGrabNicAccess(Dev))
        return NDIS_STATUS_FAILURE;
    IwlWrite32(Dev, IWL_HBUS_TARG_WRPTR, Queue << 8);
    IwlReleaseNicAccess(Dev);

    Cmd[1] = (UCHAR)StaId;
    Cmd[2] = (UCHAR)Tid;
    Cmd[3] = (UCHAR)Queue;
    Cmd[4] = 1;                     /* SCD_CFG_ENABLE_QUEUE */
    Cmd[6] = (UCHAR)Fifo;
    Cmd[7] = IWL_SCD_FRAME_LIMIT;
    Status = IwlSendCommand(Dev, IWL_SCD_QUEUE_CFG_CMD, Cmd, sizeof(Cmd), NULL, 0, NULL, 0, NULL);
    if (Status == NDIS_STATUS_SUCCESS)
        Dev->Tx.QueuesEnabled |= 1 << Queue;
    return Status;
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
 * iwl_pcie_enqueue_hcmd followed by the wait. A command in a group gets the wide header; the 9000
 * family gets every command that way, the legacy ones in the group ALWAYS_LONG, as
 * iwl_trans_send_cmd does with wide_cmd_header set. Header, Data and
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
    UCHAR Group = Dev->Is9000 && !(CmdId & 0xFF00) ? IWL_ALWAYS_LONG_GROUP : (UCHAR)(CmdId >> 8);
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

    Tx->CmdId = IWL_WIDE_ID(Group == IWL_ALWAYS_LONG_GROUP ? IWL_LEGACY_GROUP : Group, CmdId & 0xFF);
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

#define TX_CMD_FLG_ACK              0x0008
#define TX_CMD_FLG_STA_RATE         0x0010
#define TX_CMD_FLG_BT_PRIO_POS      11
#define TX_CMD_LIFE_TIME_INFINITE   0xFFFFFFFF
#define IWL_RTS_DEFAULT_RETRY_LIMIT 60
#define IWL_DEFAULT_TX_RETRY        15
#define IWL_TID_NON_QOS             0
#define PM_FRAME_NONE               0
#define PM_FRAME_MGMT               2
#define PM_FRAME_ASSOC              3
#define TX_CMD_OFFLD_MH_SIZE        8
#define TX_CMD_SEC_CCM              0x02

/* struct iwl_tx_cmd_v6_params offsets */
#define TXP_LEN                     0
#define TXP_OFFLOAD_ASSIST          2
#define TXP_FLAGS                   4
#define TXP_RATE_N_FLAGS            12
#define TXP_STA_ID                  16
#define TXP_SEC_CTL                 17
#define TXP_KEY                     20
#define TXP_LIFE_TIME               40
#define TXP_DRAM_LSB_PTR            44
#define TXP_DRAM_MSB_PTR            48
#define TXP_RTS_RETRY_LIMIT         49
#define TXP_DATA_RETRY_LIMIT        50
#define TXP_TID_TSPEC               51
#define TXP_PM_FRAME_TIMEOUT        52

const UCHAR IwlEapolSnap[8] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00, 0x88, 0x8E};

/*
 * iwl_mvm_set_tx_cmd, iwl_mvm_set_tx_cmd_rate and the buffer layout of iwl_trans_pcie_tx for an
 * unprotected management or non-QoS data frame: Slot gets the command header, the Tx parameters
 * and the frame, to be sent as TB 0 (the first IWL_FIRST_TB_SIZE bytes, copied by the caller) and
 * TB 1 (the rest). Returns the number of bytes used, or 0 for a frame this does not handle
 * (control frames, QoS or four-address headers, which would need the MH_PAD padding, and frames
 * that do not fit). The sequence number and the scratch address are the caller's.
 */
ULONG
IwlBuildTxFrame(PUCHAR Slot, const UCHAR *Frame, ULONG Length, UCHAR StaId, ULONG RateNFlags, BOOLEAN Band24,
                const IWL_TX_CRYPTO *Crypto, BOOLEAN StaRate)
{
    PUCHAR Params = Slot + IWL_TX_CMD_HEADER_SIZE;
    BOOLEAN Mgmt = (Frame[0] & 0x0C) == 0x00;
    BOOLEAN Data = (Frame[0] & 0x0C) == 0x08;
    UCHAR Subtype = Frame[0] & 0xF0;
    ULONG HeaderLength = 24;
    ULONG Flags = TX_CMD_FLG_SEQ_CTL;
    ULONG Pm = PM_FRAME_NONE;

    if (Data && (Frame[1] & 3) == 3)
        HeaderLength += 6;
    if (Data && (Subtype & 0x80))
        HeaderLength += 2;
    if ((!Mgmt && !Data) || Length < HeaderLength || (HeaderLength & 3) ||
        IWL_TX_FRAME_OFFSET + Length + (Crypto ? IWL_CCMP_HEADER_LENGTH : 0) > IWL_TX_SLOT_SIZE ||
        (Crypto && (!Data || (Frame[1] & 0x40))))
        return 0;

    if (!(Frame[4] & 1))
        Flags |= TX_CMD_FLG_ACK;
    if (StaRate && Data)
        Flags |= TX_CMD_FLG_STA_RATE;

    if (Mgmt)
    {
        /* iwl_mvm_bt_coex_tx_prio: management frames, except disassociation, get priority 3 on 2.4 GHz */
        if (Band24 && Subtype != 0xA0)
            Flags |= 3 << TX_CMD_FLG_BT_PRIO_POS;
        Pm = (Subtype == 0x00 || Subtype == 0x20) ? PM_FRAME_ASSOC : PM_FRAME_MGMT;
    }
    else if (Length >= HeaderLength + sizeof(IwlEapolSnap) &&
             RtlEqualMemory(Frame + HeaderLength, IwlEapolSnap, sizeof(IwlEapolSnap)))
    {
        Pm = PM_FRAME_MGMT;
    }

    RtlZeroMemory(Slot, IWL_TX_FRAME_OFFSET);
    Slot[0] = IWL_TX_CMD;
    IwlPut16(Params + TXP_LEN, Length + (Crypto ? IWL_CCMP_HEADER_LENGTH : 0));
    IwlPut16(Params + TXP_OFFLOAD_ASSIST, (HeaderLength / 2) << TX_CMD_OFFLD_MH_SIZE);
    IwlPut32(Params + TXP_FLAGS, Flags);
    IwlPut32(Params + TXP_RATE_N_FLAGS, Flags & TX_CMD_FLG_STA_RATE ? 0 : RateNFlags);
    Params[TXP_STA_ID] = StaId;
    IwlPut32(Params + TXP_LIFE_TIME, TX_CMD_LIFE_TIME_INFINITE);
    Params[TXP_RTS_RETRY_LIMIT] = IWL_RTS_DEFAULT_RETRY_LIMIT;
    Params[TXP_DATA_RETRY_LIMIT] = IWL_DEFAULT_TX_RETRY;
    Params[TXP_TID_TSPEC] = Data ? IWL_TID_NON_QOS : IWL_MAX_TID_COUNT;
    IwlPut16(Params + TXP_PM_FRAME_TIMEOUT, Pm);
    if (Crypto)
    {
        PUCHAR Out = Slot + IWL_TX_FRAME_OFFSET;

        Params[TXP_SEC_CTL] = TX_CMD_SEC_CCM;
        RtlCopyMemory(Params + TXP_KEY, Crypto->Key, sizeof(Crypto->Key));
        RtlCopyMemory(Out, Frame, HeaderLength);
        Out[1] |= 0x40;
        Out += HeaderLength;
        /* iwl_mvm_set_tx_cmd_pn: the CCMP header, packet number little-endian around the key id byte */
        Out[0] = (UCHAR)Crypto->Pn;
        Out[1] = (UCHAR)(Crypto->Pn >> 8);
        Out[2] = 0;
        Out[3] = (UCHAR)(0x20 | (Crypto->KeyId << 6));
        Out[4] = (UCHAR)(Crypto->Pn >> 16);
        Out[5] = (UCHAR)(Crypto->Pn >> 24);
        Out[6] = (UCHAR)(Crypto->Pn >> 32);
        Out[7] = (UCHAR)(Crypto->Pn >> 40);
        RtlCopyMemory(Out + IWL_CCMP_HEADER_LENGTH, Frame + HeaderLength, Length - HeaderLength);
        return IWL_TX_FRAME_OFFSET + Length + IWL_CCMP_HEADER_LENGTH;
    }
    RtlCopyMemory(Slot + IWL_TX_FRAME_OFFSET, Frame, Length);
    return IWL_TX_FRAME_OFFSET + Length;
}

/*
 * iwl_txq_gen1_update_byte_cnt_tbl: Length includes the CCMP header and MIC of a protected frame; the 7000 family
 * counts in dwords, and the first 64 entries are duplicated after the ring.
 */
static
VOID
IwlTxUpdateByteCount(IWL_DEVICE *Dev, ULONG Queue, ULONG Index, ULONG Length, UCHAR StaId)
{
    PUSHORT Table = (PUSHORT)((PUCHAR)Dev->Tx.Va + IWL_TX_BC_OFFSET) + Queue * IWL_BC_ENTRIES;
    USHORT Entry = (USHORT)(((Length + 8 + 3) / 4) | (StaId << 12));

    Table[Index] = Entry;
    if (Index < IWL_BC_DUP_ENTRIES)
        Table[IWL_TFD_RING_SIZE + Index] = Entry;
}

/* The next packet number is taken under Tx.BssLock, in the order the frames enter the ring, as the AP's replay check needs */
static
const IWL_TX_CRYPTO *
IwlNextCrypto(IWL_DEVICE *Dev, IWL_TX_CRYPTO *Crypto)
{
    RtlCopyMemory(Crypto->Key, Dev->PtkKey, sizeof(Crypto->Key));
    Crypto->KeyId = 0;
    Crypto->Pn = ++Dev->PtkPn;
    return Crypto;
}

/*
 * Send one 802.11 frame to the AP on the BSS queue, at the lowest rate of the band (as mvm does
 * for frames the firmware's rate table does not cover). The queue must have been enabled with
 * IwlTxEnableQueue after the station was added. The frame is copied: the caller keeps its buffer.
 * Protect: a data frame the firmware encrypts with the pairwise key (INVALID_STATE without one).
 * StaRate: a data frame sent at the rates of the link quality table (IwlBuildLqCmd) instead of the lowest.
 */
NDIS_STATUS
IwlTxFrame(IWL_DEVICE *Dev, const UCHAR *Frame, ULONG Length, UCHAR StaId, BOOLEAN Is5Ghz, BOOLEAN Protect, BOOLEAN StaRate)
{
    IWL_TX *Tx = &Dev->Tx;
    IWL_TX_CRYPTO Crypto;
    ULONG Antenna = IwlTxAntennaFlag(Dev, Dev->Fw);
    ULONG Rate = Is5Ghz ? (IWL_RATE_6M_PLCP | Antenna) : (IWL_RATE_1M_PLCP | RATE_MCS_CCK_MSK_V1 | Antenna);
    ULONG Index, Slot, Total;
    PUCHAR Buffer, FirstTb, Tfd;
    ULONGLONG BufferPa, FirstTbPa, ScratchPa;
    NDIS_STATUS Status = NDIS_STATUS_SUCCESS;

    if (!(Tx->QueuesEnabled & (1 << IWL_BSS_QUEUE)))
        return NDIS_STATUS_FAILURE;

    NdisAcquireSpinLock(&Tx->BssLock);
    Index = Tx->BssWritePtr;
    Slot = Index & (IWL_TX_SLOTS - 1);
    Buffer = (PUCHAR)Tx->Va + IWL_TX_BSS_SLOT_OFFSET + Slot * IWL_TX_SLOT_SIZE;
    FirstTb = (PUCHAR)Tx->Va + IWL_TX_BSS_FIRST_TB_OFFSET + Slot * IWL_FIRST_TB_STRIDE;
    Tfd = (PUCHAR)Tx->Va + IWL_TX_BSS_TFD_OFFSET + Index * IWL_TFD_SIZE;
    BufferPa = Tx->Pa.QuadPart + IWL_TX_BSS_SLOT_OFFSET + Slot * IWL_TX_SLOT_SIZE;
    FirstTbPa = Tx->Pa.QuadPart + IWL_TX_BSS_FIRST_TB_OFFSET + Slot * IWL_FIRST_TB_STRIDE;

    if (((Tx->BssWritePtr - Tx->BssReadPtr) & (IWL_TFD_RING_SIZE - 1)) >= IWL_TX_SLOTS)
    {
        Status = NDIS_STATUS_RESOURCES;
    }
    else if (Protect && !Dev->PairwiseKey)
    {
        Status = NDIS_STATUS_INVALID_STATE;
    }
    else if (!(Total = IwlBuildTxFrame(Buffer, Frame, Length, StaId, Rate, !Is5Ghz, Protect ? IwlNextCrypto(Dev, &Crypto) : NULL, StaRate)))
    {
        Status = NDIS_STATUS_INVALID_DATA;
    }
    else if (!IwlGrabNicAccess(Dev))
    {
        Status = NDIS_STATUS_FAILURE;
    }
    else
    {
        USHORT Sequence = (USHORT)(IWL_QUEUE_TO_SEQ(IWL_BSS_QUEUE) | Index);

        Buffer[2] = (UCHAR)Sequence;
        Buffer[3] = (UCHAR)(Sequence >> 8);
        /* dram_lsb_ptr/dram_msb_ptr: the DMA address of the scratch field inside TB 0 */
        ScratchPa = FirstTbPa + IWL_TX_CMD_HEADER_SIZE + 8;
        IwlPut32(Buffer + IWL_TX_CMD_HEADER_SIZE + TXP_DRAM_LSB_PTR, (ULONG)ScratchPa);
        Buffer[IWL_TX_CMD_HEADER_SIZE + TXP_DRAM_MSB_PTR] = (UCHAR)(ScratchPa >> 32);

        RtlCopyMemory(FirstTb, Buffer, IWL_FIRST_TB_SIZE);
        RtlZeroMemory(Tfd, IWL_TFD_SIZE);
        IwlTfdAddTb(Tfd, 0, FirstTbPa, IWL_FIRST_TB_SIZE);
        IwlTfdAddTb(Tfd, 1, BufferPa + IWL_FIRST_TB_SIZE, Total - IWL_FIRST_TB_SIZE);
        IwlTxUpdateByteCount(Dev, IWL_BSS_QUEUE, Index, Total - IWL_TX_FRAME_OFFSET + (Protect ? IWL_CCMP_MIC_LENGTH : 0), StaId);

        Tx->BssWritePtr = (Index + 1) & (IWL_TFD_RING_SIZE - 1);
        KeMemoryBarrier();
        IwlWrite32(Dev, IWL_HBUS_TARG_WRPTR, Tx->BssWritePtr | (IWL_BSS_QUEUE << 8));
        IwlReleaseNicAccess(Dev);
    }
    NdisReleaseSpinLock(&Tx->BssLock);
    RtlSecureZeroMemory(&Crypto, sizeof(Crypto));
    return Status;
}

/*
 * iwl_mvm_rx_tx_cmd_single and iwl_trans_reclaim: the response to a TX_CMD carries the scheduler
 * sequence number after the per-frame status; every ring entry below it is done. A frame the
 * firmware could not send is only logged: the MLME times out and retries.
 */
VOID
IwlTxHandleTxResponse(IWL_DEVICE *Dev, const UCHAR *Packet, ULONG Length)
{
    IWL_TX *Tx = &Dev->Tx;
    USHORT Sequence = (USHORT)(Packet[6] | (Packet[7] << 8));
    const UCHAR *Resp = Packet + 8;
    ULONG FrameCount, Status, Ssn, Done, InFlight;

    if (Length < 8 + IWL_TX_RESP_STATUS_OFFSET + 8 || IWL_SEQ_TO_QUEUE(Sequence) != IWL_BSS_QUEUE)
        return;

    FrameCount = Resp[0];
    if (Length < 8 + IWL_TX_RESP_STATUS_OFFSET + 4 * FrameCount + 4)
        return;

    Status = Resp[IWL_TX_RESP_STATUS_OFFSET] | (Resp[IWL_TX_RESP_STATUS_OFFSET + 1] << 8);
    if ((Status & 0xFF) != 1 && (Status & 0xFF) != 2)
        DPRINT1("IWL7000: Tx status 0x%04lx for index %u\n", Status, IWL_SEQ_TO_INDEX(Sequence));

    Ssn = (Resp[IWL_TX_RESP_STATUS_OFFSET + 4 * FrameCount] | (Resp[IWL_TX_RESP_STATUS_OFFSET + 4 * FrameCount + 1] << 8)) & 0xFFF;
    NdisAcquireSpinLock(&Tx->BssLock);
    Done = ((Ssn & 0xFF) - Tx->BssReadPtr) & (IWL_TFD_RING_SIZE - 1);
    InFlight = (Tx->BssWritePtr - Tx->BssReadPtr) & (IWL_TFD_RING_SIZE - 1);
    if (Done <= InFlight)
        Tx->BssReadPtr = Ssn & 0xFF;
    else
        DPRINT1("IWL7000: Tx reclaim to %lu outside %lu..%lu\n", Ssn & 0xFF, Tx->BssReadPtr, Tx->BssWritePtr);
    NdisReleaseSpinLock(&Tx->BssLock);
}

VOID
IwlTxFree(IWL_DEVICE *Dev)
{
    IWL_TX *Tx = &Dev->Tx;

    if (Tx->Va)
        NdisMFreeSharedMemory(Dev->AdapterHandle, IWL_TX_AREA_SIZE, FALSE, Tx->Va, Tx->Pa);
    RtlZeroMemory(Tx, sizeof(*Tx));
}
