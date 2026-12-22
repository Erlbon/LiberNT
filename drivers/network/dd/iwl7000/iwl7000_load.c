/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Firmware load to device SRAM and wait for the ALIVE notification, ported from
 *              iwl_trans_pcie_start_fw, iwl_pcie_load_given_ucode and the section loaders in
 *              the Linux pcie/trans.c, and iwl_mvm_load_ucode_wait_alive in mvm/fw.c
 * COPYRIGHT:   Copyright 2026 Erlbon
 */

#include "iwl7000.h"

#define IWL_UCODE_ALIVE_TIMEOUT_MS  2000
#define IWL_FW_CHUNK_TIMEOUT_MS     5000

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

/*
 * iwl_pcie_load_cpu_sections: load from *First until a separator or an empty section.
 * On return *First is the index where loading stopped.
 */
static
NDIS_STATUS
IwlLoadCpuSections(IWL_DEVICE *Dev, const IWL_FW_IMAGE *Image, ULONG Cpu, ULONG *First)
{
    ULONG i;
    ULONG Last = 0;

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
    }

    *First = Last;
    return NDIS_STATUS_SUCCESS;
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
        IwlWrite32(Dev, IWL_FH_MEM_RCSR_CHNL0_CONFIG_REG, 0);
        IwlReleaseNicAccess(Dev);
    }

    IwlWritePrph(Dev, IWL_APMG_CLK_DIS_REG, IWL_APMG_CLK_VAL_DMA_CLK_RQT);
    NdisStallExecution(5);

    IwlClearBit(Dev, IWL_CSR_GP_CNTRL, IWL_CSR_GP_CNTRL_REG_FLAG_MAC_ACCESS_REQ);
    IwlApmStop(Dev);
    IwlDisableInterrupts(Dev);
}

/*
 * iwl_trans_pcie_start_fw (gen1, family < 8000) followed by iwl_mvm_load_ucode_wait_alive's wait.
 * The caller has registered the interrupt (IwlInterruptInit). RF-kill is not consulted: Linux
 * ignores it for the INIT image, which is the first one this driver runs. The ALIVE
 * notification arrives through the Rx ring; on success the command queue is running (iwl_trans_fw_alive).
 */
NDIS_STATUS
IwlStartFirmware(IWL_DEVICE *Dev, const IWL_FW_IMAGE *Image, ULONG PhyConfig)
{
    NDIS_STATUS Status;
    ULONG Waited;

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

    IwlSetBitsMaskPrph(Dev, IWL_APMG_PS_CTRL_REG, IWL_APMG_PS_CTRL_VAL_PWR_SRC_VMAIN,
                       ~IWL_APMG_PS_CTRL_MSK_PWR_SRC);
    IwlNicConfig(Dev, PhyConfig);

    Status = IwlRxInit(Dev);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    Status = IwlTxInit(Dev);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    /* shadow_reg_enable is set for the 7000 family */
    IwlSetBit(Dev, IWL_CSR_MAC_SHADOW_REG_CTRL, 0x800FFFFF);

    InterlockedExchange(&Dev->AliveStatus, 0);
    Dev->PhyContextAdded = FALSE;
    Dev->BindingAdded = FALSE;

    /* Only the FH_TX interrupt is needed while the sections are copied */
    IwlEnableFwLoadInt(Dev);
    IwlWrite32(Dev, IWL_CSR_UCODE_DRV_GP1_CLR, IWL_CSR_UCODE_SW_BIT_RFKILL);

    Status = IwlLoadGivenUcode(Dev, Image);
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
    return NDIS_STATUS_FAILURE;
}
