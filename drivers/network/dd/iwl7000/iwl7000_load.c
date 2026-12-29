/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     Firmware load to device SRAM and wait for the ALIVE notification, ported from
 *              iwl_trans_pcie_start_fw, iwl_pcie_load_given_ucode and the section loaders in
 *              the Linux pcie/trans.c, and iwl_mvm_load_ucode_wait_alive in mvm/fw.c
 * COPYRIGHT:   Copyright 2026 Erlbon
 *              Parts copyright Intel, see COPYING.iwlwifi
 */

#include "iwl7000.h"

#define IWL_UCODE_ALIVE_TIMEOUT_MS  2000
#define IWL_FW_CHUNK_TIMEOUT_MS     5000

/* FW_PAGING_BLOCK_CMD: flags, block size (log 2), block count, 33 page numbers (fw/api/paging.h, fw/img.h) */
#define IWL_CMD_FW_PAGING_BLOCK     0x4F
#define IWL_PAGING_CMD_SIZE         (12 + 4 * (IWL_FW_PAGING_MAX_BLOCKS + 1))
#define IWL_PAGING_CMD_ENABLED      0x100
#define IWL_PAGING_CMD_SECURED      0x200
#define IWL_PAGING_BLOCK_SIZE_LOG   15
#define IWL_PAGING_PAGE_SHIFT       12

/* iwl_pcie_load_firmware_chunk_fh + the wait for the FH_TX interrupt */
static
NDIS_STATUS
IwlLoadChunk(
    IWL_DEVICE *Dev,
    ULONG DstAddr,
    NDIS_PHYSICAL_ADDRESS Pa,
    ULONG ByteCount)
{
    ULONG Waited;

    InterlockedExchange(&Dev->FhTxDone, 0);

    if (!IwlGrabNicAccess(Dev))
        return NDIS_STATUS_FAILURE;

    IwlWrite32(Dev, IWL_FH_TCSR_CHNL_TX_CONFIG_REG(IWL_FH_SRVC_CHNL),
               IWL_FH_TCSR_TX_CONFIG_REG_VAL_DMA_CHNL_PAUSE);
    IwlWrite32(Dev, IWL_FH_SRVC_CHNL_SRAM_ADDR_REG(IWL_FH_SRVC_CHNL), DstAddr);
    IwlWrite32(Dev, IWL_FH_TFDIB_CTRL0_REG(IWL_FH_SRVC_CHNL), Pa.LowPart);
    IwlWrite32(Dev, IWL_FH_TFDIB_CTRL1_REG(IWL_FH_SRVC_CHNL),
               ((Pa.HighPart & 0xF) << IWL_FH_MEM_TFDIB_REG1_ADDR_BITSHIFT) | ByteCount);
    IwlWrite32(Dev, IWL_FH_TCSR_CHNL_TX_BUF_STS_REG(IWL_FH_SRVC_CHNL),
               (1 << IWL_FH_TCSR_CHNL_TX_BUF_STS_REG_POS_TB_NUM) |
               (1 << IWL_FH_TCSR_CHNL_TX_BUF_STS_REG_POS_TB_IDX) |
               IWL_FH_TCSR_CHNL_TX_BUF_STS_REG_VAL_TFDB_VALID);
    IwlWrite32(Dev, IWL_FH_TCSR_CHNL_TX_CONFIG_REG(IWL_FH_SRVC_CHNL),
               IWL_FH_TCSR_TX_CONFIG_REG_VAL_DMA_CHNL_ENABLE |
               IWL_FH_TCSR_TX_CONFIG_REG_VAL_DMA_CREDIT_DISABLE |
               IWL_FH_TCSR_TX_CONFIG_REG_VAL_CIRQ_HOST_ENDTFD);
    IwlReleaseNicAccess(Dev);

    for (Waited = 0; Waited < IWL_FW_CHUNK_TIMEOUT_MS; Waited++)
    {
        if (Dev->FhTxDone)
            return NDIS_STATUS_SUCCESS;
        NdisMSleep(1000);
    }

    DPRINT1("IWL7000: firmware chunk to 0x%08lx timed out\n", DstAddr);
    return NDIS_STATUS_FAILURE;
}

/* iwl_pcie_load_section: copy through one bounce buffer, at most 128 KB at a time */
static
NDIS_STATUS
IwlLoadSection(IWL_DEVICE *Dev, const IWL_FW_SECTION *Section)
{
    ULONG ChunkSize = Section->Length < IWL_FH_MEM_TB_MAX_LENGTH ? Section->Length : IWL_FH_MEM_TB_MAX_LENGTH;
    PVOID Va = NULL;
    NDIS_PHYSICAL_ADDRESS Pa;
    NDIS_STATUS Status = NDIS_STATUS_SUCCESS;
    ULONG Offset;

    NdisMAllocateSharedMemory(Dev->AdapterHandle, ChunkSize, FALSE, &Va, &Pa);
    if (!Va)
    {
        ChunkSize = PAGE_SIZE;
        NdisMAllocateSharedMemory(Dev->AdapterHandle, ChunkSize, FALSE, &Va, &Pa);
        if (!Va)
            return NDIS_STATUS_RESOURCES;
    }

    for (Offset = 0; Offset < Section->Length; Offset += ChunkSize)
    {
        ULONG CopySize = Section->Length - Offset < ChunkSize ? Section->Length - Offset : ChunkSize;
        ULONG DstAddr = Section->Offset + Offset;
        BOOLEAN Extended = DstAddr >= IWL_FW_MEM_EXTENDED_START && DstAddr <= IWL_FW_MEM_EXTENDED_END;

        if (Extended)
            IwlSetBitsPrph(Dev, IWL_LMPM_CHICK, IWL_LMPM_CHICK_EXTENDED_ADDR_SPACE);

        RtlCopyMemory(Va, Section->Data + Offset, CopySize);
        Status = IwlLoadChunk(Dev, DstAddr, Pa, CopySize);

        if (Extended)
            IwlClearBitsPrph(Dev, IWL_LMPM_CHICK, IWL_LMPM_CHICK_EXTENDED_ADDR_SPACE);

        if (Status != NDIS_STATUS_SUCCESS)
            break;
    }

    NdisMFreeSharedMemory(Dev->AdapterHandle, ChunkSize, FALSE, Va, Pa);
    return Status;
}

/* Tell the boot code of a 9000 family device which sections are in place */
static
NDIS_STATUS
IwlSetLoadStatus(IWL_DEVICE *Dev, ULONG Keep, ULONG Set)
{
    if (!IwlGrabNicAccess(Dev))
        return NDIS_STATUS_FAILURE;
    IwlWrite32(Dev, IWL_FH_UCODE_LOAD_STATUS, (IwlRead32(Dev, IWL_FH_UCODE_LOAD_STATUS) & Keep) | Set);
    IwlReleaseNicAccess(Dev);
    return NDIS_STATUS_SUCCESS;
}

/*
 * iwl_pcie_load_cpu_sections and, for the 9000 family, iwl_pcie_load_cpu_sections_8000: load from
 * *First until a separator or an empty section. On return *First is the index where loading stopped.
 */
static
NDIS_STATUS
IwlLoadCpuSections(IWL_DEVICE *Dev, const IWL_FW_IMAGE *Image, ULONG Cpu, ULONG *First)
{
    ULONG i;
    ULONG Last = 0;
    ULONG Loaded = 1;

    ASSERT(Cpu == 1 || Cpu == 2);

    if (Cpu == 1)
        *First = 0;
    else
        (*First)++;

    for (i = *First; i < Image->NumSections; i++)
    {
        NDIS_STATUS Status;

        Last = i;
        if (!Image->Sections[i].Data ||
            Image->Sections[i].Offset == IWL_CPU1_CPU2_SEPARATOR_SECTION ||
            Image->Sections[i].Offset == IWL_PAGING_SEPARATOR_SECTION)
            break;

        Status = IwlLoadSection(Dev, &Image->Sections[i]);
        if (Status != NDIS_STATUS_SUCCESS)
        {
            DPRINT1("IWL7000: could not load section %lu\n", i);
            return Status;
        }

        if (Dev->Is9000)
        {
            Status = IwlSetLoadStatus(Dev, 0xFFFFFFFF, Cpu == 1 ? Loaded : Loaded << 16);
            if (Status != NDIS_STATUS_SUCCESS)
                return Status;
            Loaded = (Loaded << 1) | 1;
        }
    }

    *First = Last;
    if (!Dev->Is9000)
        return NDIS_STATUS_SUCCESS;

    /* This CPU has all its sections and starts to run them */
    IwlEnableInterrupts(Dev);
    return IwlSetLoadStatus(Dev, 0, Cpu == 1 ? 0xFFFF : 0xFFFFFFFF);
}

/* iwl_pcie_load_given_ucode (the non-8000 variant), without the debug destination */
static
NDIS_STATUS
IwlLoadGivenUcode(IWL_DEVICE *Dev, const IWL_FW_IMAGE *Image)
{
    NDIS_STATUS Status;
    ULONG First;

    Status = IwlLoadCpuSections(Dev, Image, 1, &First);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    if (Image->DualCpu)
    {
        IwlWritePrph(Dev, IWL_LMPM_SECURE_UCODE_LOAD_CPU2_HDR_ADDR, IWL_LMPM_SECURE_CPU2_HDR_MEM_SPACE);

        Status = IwlLoadCpuSections(Dev, Image, 2, &First);
        if (Status != NDIS_STATUS_SUCCESS)
            return Status;
    }

    IwlEnableInterrupts(Dev);

    /* Release CPU reset: the firmware starts running */
    IwlWrite32(Dev, IWL_CSR_RESET, 0);
    return NDIS_STATUS_SUCCESS;
}

/* iwl_pcie_load_given_ucode_8000: the CPUs run before the load, and their boot code checks each signed section */
static
NDIS_STATUS
IwlLoadGivenUcode9000(IWL_DEVICE *Dev, const IWL_FW_IMAGE *Image)
{
    NDIS_STATUS Status;
    ULONG First;

    IwlWritePrph(Dev, IWL_WFPM_GP2, 0x01010101);
    IwlWritePrph(Dev, IWL_RELEASE_CPU_RESET, IWL_RELEASE_CPU_RESET_BIT);

    Status = IwlLoadCpuSections(Dev, Image, 1, &First);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlLoadCpuSections(Dev, Image, 2, &First);
    return Status;
}

/* iwl_pcie_rx_stop for the multi-queue Rx */
static
VOID
IwlStopRx9000(IWL_DEVICE *Dev)
{
    ULONG Waited;

    IwlWritePrph(Dev, IWL_RFH_RXF_DMA_CFG, 0);
    for (Waited = 0; Waited < 1000; Waited += 10)
    {
        if (IwlReadPrph(Dev, IWL_RFH_GEN_STATUS) & IWL_RFH_GEN_STATUS_DMA_IDLE)
            return;
        NdisStallExecution(10);
    }
    DPRINT1("IWL7000: Rx DMA did not go idle\n");
}

/*
 * _iwl_trans_pcie_stop_device: the DMA queues stay allocated for the next start. The wait for the
 * Tx and Rx DMA channels to go idle is not ported; the bus-master disable in IwlApmStop covers it.
 */
VOID
IwlStopDevice(IWL_DEVICE *Dev)
{
    ULONG Chan;

    IwlDisableInterrupts(Dev);

    IwlWritePrph(Dev, IWL_SCD_TXFACT, 0);
    if (IwlGrabNicAccess(Dev))
    {
        for (Chan = 0; Chan < IWL_FH_TCSR_CHNL_NUM; Chan++)
            IwlWrite32(Dev, IWL_FH_TCSR_CHNL_TX_CONFIG_REG(Chan), 0);
        if (!Dev->Is9000)
            IwlWrite32(Dev, IWL_FH_MEM_RCSR_CHNL0_CONFIG_REG, 0);
        IwlReleaseNicAccess(Dev);
    }

    if (Dev->Is9000)
    {
        IwlStopRx9000(Dev);
    }
    else
    {
        IwlWritePrph(Dev, IWL_APMG_CLK_DIS_REG, IWL_APMG_CLK_VAL_DMA_CLK_RQT);
        NdisStallExecution(5);
    }

    IwlClearBit(Dev, IWL_CSR_GP_CNTRL, IWL_CSR_GP_CNTRL_REG_FLAG_MAC_ACCESS_REQ);
    IwlApmStop(Dev);
    if (Dev->Is9000)
        IwlResetCard(Dev);
    IwlDisableInterrupts(Dev);
}

VOID
IwlPagingFree(IWL_DEVICE *Dev)
{
    IWL_PAGING *Paging = &Dev->Paging;

    if (Paging->Va)
        NdisMFreeSharedMemory(Dev->AdapterHandle, Paging->Length, FALSE, Paging->Va, Paging->Pa);
    RtlZeroMemory(Paging, sizeof(*Paging));
}

/*
 * iwl_init_paging: the image keeps its paged part after the paging separator, as a signature (CSS)
 * section of at most one page and one section with all the pages. Both go to host memory, whose
 * addresses the running firmware gets. One allocation holds the 32 KB blocks, aligned to their size
 * as Linux has them, and then the CSS page; it stays until the device is stopped for good.
 */
NDIS_STATUS
IwlInitPaging(IWL_DEVICE *Dev, const IWL_FW_IMAGE *Image)
{
    IWL_PAGING *Paging = &Dev->Paging;
    UCHAR Cmd[IWL_PAGING_CMD_SIZE] = {0};
    const IWL_FW_SECTION *Css, *Pages;
    ULONG Blocks, PagesInLast, Skip, i;
    ULONGLONG BasePa;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    ASSERT(!Paging->Va);

    if (!Image->PagingMemSize)
        return NDIS_STATUS_SUCCESS;

    for (i = 0; i < Image->NumSections && Image->Sections[i].Offset != IWL_PAGING_SEPARATOR_SECTION; i++)
        ;
    if (i + 2 >= Image->NumSections)
    {
        DPRINT1("IWL7000: the firmware has no paging sections\n");
        return NDIS_STATUS_FAILURE;
    }
    Css = &Image->Sections[i + 1];
    Pages = &Image->Sections[i + 2];
    if (Css->Length > IWL_FW_PAGING_SIZE || Pages->Length != Image->PagingMemSize)
    {
        DPRINT1("IWL7000: paging sections of %lu and %lu bytes, %lu expected\n",
                Css->Length, Pages->Length, Image->PagingMemSize);
        return NDIS_STATUS_FAILURE;
    }

    Blocks = (Pages->Length + IWL_FW_PAGING_BLOCK_SIZE - 1) / IWL_FW_PAGING_BLOCK_SIZE;
    PagesInLast = (Pages->Length - (Blocks - 1) * IWL_FW_PAGING_BLOCK_SIZE) / IWL_FW_PAGING_SIZE;
    ASSERT(Blocks >= 1 && Blocks <= IWL_FW_PAGING_MAX_BLOCKS);
    ASSERT(PagesInLast >= 1 && PagesInLast <= IWL_FW_PAGING_BLOCK_SIZE / IWL_FW_PAGING_SIZE);

    Paging->Length = (Blocks + 1) * IWL_FW_PAGING_BLOCK_SIZE + IWL_FW_PAGING_SIZE;
    NdisMAllocateSharedMemory(Dev->AdapterHandle, Paging->Length, FALSE, &Paging->Va, &Paging->Pa);
    if (!Paging->Va)
        return NDIS_STATUS_RESOURCES;

    RtlZeroMemory(Paging->Va, Paging->Length);
    Skip = (ULONG)(0 - Paging->Pa.LowPart) & (IWL_FW_PAGING_BLOCK_SIZE - 1);
    BasePa = (ULONGLONG)Paging->Pa.QuadPart + Skip;
    if ((BasePa + Paging->Length) >> IWL_PAGING_PAGE_SHIFT > 0xFFFFFFFF)
    {
        IwlPagingFree(Dev);
        return NDIS_STATUS_RESOURCES;
    }
    RtlCopyMemory((PUCHAR)Paging->Va + Skip, Pages->Data, Pages->Length);
    RtlCopyMemory((PUCHAR)Paging->Va + Skip + Blocks * IWL_FW_PAGING_BLOCK_SIZE, Css->Data, Css->Length);

    IwlPut32(Cmd, IWL_PAGING_CMD_SECURED | IWL_PAGING_CMD_ENABLED | PagesInLast);
    IwlPut32(Cmd + 4, IWL_PAGING_BLOCK_SIZE_LOG);
    IwlPut32(Cmd + 8, Blocks);
    IwlPut32(Cmd + 12, (ULONG)((BasePa + Blocks * IWL_FW_PAGING_BLOCK_SIZE) >> IWL_PAGING_PAGE_SHIFT));
    for (i = 0; i < Blocks; i++)
        IwlPut32(Cmd + 16 + 4 * i, (ULONG)((BasePa + i * IWL_FW_PAGING_BLOCK_SIZE) >> IWL_PAGING_PAGE_SHIFT));
    KeMemoryBarrier();

    return IwlSendCommand(Dev, IWL_WIDE_ID(IWL_ALWAYS_LONG_GROUP, IWL_CMD_FW_PAGING_BLOCK), Cmd, sizeof(Cmd),
                          NULL, 0, NULL, 0, NULL);
}

/*
 * iwl_trans_pcie_start_fw (gen1) followed by iwl_mvm_load_ucode_wait_alive's wait.
 * The caller has registered the interrupt (IwlInterruptInit). RF-kill is not consulted: Linux
 * ignores it for the INIT image, which is the first one this driver runs. The ALIVE
 * notification arrives through the Rx ring; on success the command queue is running (iwl_trans_fw_alive).
 */
NDIS_STATUS
IwlStartFirmware(IWL_DEVICE *Dev, const IWL_FW_IMAGE *Image, ULONG PhyConfig)
{
    NDIS_STATUS Status;
    ULONG Waited;

    if (Dev->Is9000)
    {
        Status = IwlStartHw9000(Dev);
        if (Status != NDIS_STATUS_SUCCESS)
            return Status;
    }

    Status = IwlPrepareCardHw(Dev);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    IwlWrite32(Dev, IWL_CSR_INT, 0xFFFFFFFF);
    IwlDisableInterrupts(Dev);

    IwlWrite32(Dev, IWL_CSR_UCODE_DRV_GP1_CLR, IWL_CSR_UCODE_SW_BIT_RFKILL);
    IwlWrite32(Dev, IWL_CSR_UCODE_DRV_GP1_CLR, IWL_CSR_UCODE_DRV_GP1_BIT_CMD_BLOCKED);
    IwlWrite32(Dev, IWL_CSR_INT, 0xFFFFFFFF);

    /* iwl_pcie_nic_init */
    Status = IwlApmInit(Dev);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    if (!Dev->Is9000)
        IwlSetBitsMaskPrph(Dev, IWL_APMG_PS_CTRL_REG, IWL_APMG_PS_CTRL_VAL_PWR_SRC_VMAIN,
                           ~IWL_APMG_PS_CTRL_MSK_PWR_SRC);
    IwlNicConfig(Dev, PhyConfig);

    Status = IwlRxInit(Dev);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    Status = IwlTxInit(Dev);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    /* shadow_reg_enable is set for both families */
    IwlSetBit(Dev, IWL_CSR_MAC_SHADOW_REG_CTRL, 0x800FFFFF);

    InterlockedExchange(&Dev->AliveStatus, 0);
    Dev->PhyContextAdded = FALSE;
    Dev->BindingAdded = FALSE;

    /* Only the FH_TX interrupt is needed while the sections are copied */
    IwlEnableFwLoadInt(Dev);
    IwlWrite32(Dev, IWL_CSR_UCODE_DRV_GP1_CLR, IWL_CSR_UCODE_SW_BIT_RFKILL);

    Status = Dev->Is9000 ? IwlLoadGivenUcode9000(Dev, Image) : IwlLoadGivenUcode(Dev, Image);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    for (Waited = 0; Waited < IWL_UCODE_ALIVE_TIMEOUT_MS; Waited++)
    {
        if (Dev->AliveStatus)
        {
            if (Dev->AliveStatus != IWL_ALIVE_STATUS_OK)
            {
                DPRINT1("IWL7000: firmware reports ALIVE status 0x%04lx, not valid\n", (ULONG)Dev->AliveStatus);
                return NDIS_STATUS_FAILURE;
            }
            return IwlTxStart(Dev);
        }
        NdisMSleep(1000);
    }

    DPRINT1("IWL7000: timeout waiting for the ALIVE notification\n");
    if (Dev->Is9000)
        DPRINT1("IWL7000: secure boot CPU1 0x%08lx CPU2 0x%08lx, UMAC PC 0x%08lx, LMAC PC 0x%08lx\n",
                IwlReadPrph(Dev, IWL_SB_CPU_1_STATUS), IwlReadPrph(Dev, IWL_SB_CPU_2_STATUS),
                IwlReadPrph(Dev, IWL_UREG_UMAC_CURRENT_PC), IwlReadPrph(Dev, IWL_UREG_LMAC1_CURRENT_PC));
    return NDIS_STATUS_FAILURE;
}
