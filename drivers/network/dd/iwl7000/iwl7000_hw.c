/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     Register access, periphery access and NIC power-up, ported from the
 *              Linux iwlwifi pcie transport (pcie/trans.c, iwl-trans.c, pcie/utils.h)
 * COPYRIGHT:   Copyright 2026 Erlbon
 *              Parts copyright Intel, see COPYING.iwlwifi
 *
 * All of this runs from the miniport initialize path at PASSIVE_LEVEL, one thread
 * at a time, so Linux's reg_lock around nic access is not ported.
 */

#include "iwl7000.h"

#define IWL_POLL_INTERVAL_US    10

ULONG
IwlRead32(IWL_DEVICE *Dev, ULONG Reg)
{
    return READ_REGISTER_ULONG((PULONG)(Dev->Registers + Reg));
}

VOID
IwlWrite32(IWL_DEVICE *Dev, ULONG Reg, ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Dev->Registers + Reg), Value);
}

VOID
IwlSetBitsMask(IWL_DEVICE *Dev, ULONG Reg, ULONG Mask, ULONG Value)
{
    IwlWrite32(Dev, Reg, (IwlRead32(Dev, Reg) & ~Mask) | Value);
}

VOID
IwlSetBit(IWL_DEVICE *Dev, ULONG Reg, ULONG Mask)
{
    IwlSetBitsMask(Dev, Reg, Mask, Mask);
}

VOID
IwlClearBit(IWL_DEVICE *Dev, ULONG Reg, ULONG Mask)
{
    IwlSetBitsMask(Dev, Reg, Mask, 0);
}

BOOLEAN
IwlPollBitsMask(IWL_DEVICE *Dev, ULONG Reg, ULONG Value, ULONG Mask, ULONG TimeoutUs)
{
    ULONG Waited = 0;

    do
    {
        if ((IwlRead32(Dev, Reg) & Mask) == (Value & Mask))
            return TRUE;
        NdisStallExecution(IWL_POLL_INTERVAL_US);
        Waited += IWL_POLL_INTERVAL_US;
    } while (Waited < TimeoutUs);

    return FALSE;
}

/*
 * MAC_ACCESS_REQ is counted: a host command keeps the NIC awake until its response while frames
 * and register accesses from other threads take and drop their own request.
 */
BOOLEAN
IwlGrabNicAccess(IWL_DEVICE *Dev)
{
    NdisAcquireSpinLock(&Dev->NicLock);
    if (Dev->NicAccessCount++ == 0)
        IwlSetBit(Dev, IWL_CSR_GP_CNTRL, IWL_CSR_GP_CNTRL_REG_FLAG_MAC_ACCESS_REQ);
    NdisReleaseSpinLock(&Dev->NicLock);
    if (Dev->Is9000)
        NdisStallExecution(2);

    if (!IwlPollBitsMask(Dev, IWL_CSR_GP_CNTRL,
                         IWL_CSR_GP_CNTRL_REG_VAL_MAC_ACCESS_EN,
                         IWL_CSR_GP_CNTRL_REG_FLAG_MAC_CLOCK_READY | IWL_CSR_GP_CNTRL_REG_FLAG_GOING_TO_SLEEP,
                         15000))
    {
        DPRINT1("IWL7000: timeout waiting for NIC access, GP_CNTRL 0x%08lx\n",
                IwlRead32(Dev, IWL_CSR_GP_CNTRL));
        IwlReleaseNicAccess(Dev);
        return FALSE;
    }

    return TRUE;
}

VOID
IwlReleaseNicAccess(IWL_DEVICE *Dev)
{
    NdisAcquireSpinLock(&Dev->NicLock);
    if (Dev->NicAccessCount && --Dev->NicAccessCount == 0)
        IwlClearBit(Dev, IWL_CSR_GP_CNTRL, IWL_CSR_GP_CNTRL_REG_FLAG_MAC_ACCESS_REQ);
    NdisReleaseSpinLock(&Dev->NicLock);
}

static
ULONG
IwlReadPrphNoGrab(IWL_DEVICE *Dev, ULONG Reg)
{
    IwlWrite32(Dev, IWL_HBUS_TARG_PRPH_RADDR, (Reg & IWL_PRPH_MASK) | (3 << 24));
    return IwlRead32(Dev, IWL_HBUS_TARG_PRPH_RDAT);
}

static
VOID
IwlWritePrphNoGrab(IWL_DEVICE *Dev, ULONG Reg, ULONG Value)
{
    IwlWrite32(Dev, IWL_HBUS_TARG_PRPH_WADDR, (Reg & IWL_PRPH_MASK) | (3 << 24));
    IwlWrite32(Dev, IWL_HBUS_TARG_PRPH_WDAT, Value);
}

ULONG
IwlReadPrph(IWL_DEVICE *Dev, ULONG Reg)
{
    ULONG Value;

    if (!IwlGrabNicAccess(Dev))
        return 0x5a5a5a5a;

    Value = IwlReadPrphNoGrab(Dev, Reg);
    IwlReleaseNicAccess(Dev);
    return Value;
}

VOID
IwlWritePrph(IWL_DEVICE *Dev, ULONG Reg, ULONG Value)
{
    if (!IwlGrabNicAccess(Dev))
        return;

    IwlWritePrphNoGrab(Dev, Reg, Value);
    IwlReleaseNicAccess(Dev);
}

/* iwl_trans_write_mem for one dword */
VOID
IwlWriteMem32(IWL_DEVICE *Dev, ULONG Addr, ULONG Value)
{
    if (!IwlGrabNicAccess(Dev))
        return;

    IwlWrite32(Dev, IWL_HBUS_TARG_MEM_WADDR, Addr);
    IwlWrite32(Dev, IWL_HBUS_TARG_MEM_WDAT, Value);
    IwlReleaseNicAccess(Dev);
}

/* iwl_trans_write_mem with a NULL buffer */
VOID
IwlZeroMem(IWL_DEVICE *Dev, ULONG Addr, ULONG Dwords)
{
    ULONG i;

    if (!IwlGrabNicAccess(Dev))
        return;

    IwlWrite32(Dev, IWL_HBUS_TARG_MEM_WADDR, Addr);
    for (i = 0; i < Dwords; i++)
        IwlWrite32(Dev, IWL_HBUS_TARG_MEM_WDAT, 0);
    IwlReleaseNicAccess(Dev);
}

/* New value is (old & Mask) | Value, as iwl_trans_set_bits_mask_prph. */
VOID
IwlSetBitsMaskPrph(IWL_DEVICE *Dev, ULONG Reg, ULONG Value, ULONG Mask)
{
    if (!IwlGrabNicAccess(Dev))
        return;

    IwlWritePrphNoGrab(Dev, Reg, (IwlReadPrphNoGrab(Dev, Reg) & Mask) | Value);
    IwlReleaseNicAccess(Dev);
}

VOID
IwlSetBitsPrph(IWL_DEVICE *Dev, ULONG Reg, ULONG Mask)
{
    IwlSetBitsMaskPrph(Dev, Reg, Mask, 0xFFFFFFFF);
}

VOID
IwlClearBitsPrph(IWL_DEVICE *Dev, ULONG Reg, ULONG Mask)
{
    IwlSetBitsMaskPrph(Dev, Reg, 0, ~Mask);
}

/*
 * The choice drv.c makes from its device table: a MAC of type TH is a 9260, anything older belongs
 * to the 7000 family. The other 9000 family parts and everything after them need other firmware.
 */
NDIS_STATUS
IwlIdentify(IWL_DEVICE *Dev)
{
    ULONG Type, Step;

    Dev->HwRev = IwlRead32(Dev, IWL_CSR_HW_REV);
    Type = IWL_CSR_HW_REV_TYPE(Dev->HwRev);
    Step = IWL_CSR_HW_REV_STEP(Dev->HwRev);
    DPRINT1("IWL7000: HW_REV 0x%08lx, type 0x%03lx, step %lu\n", Dev->HwRev, Type, Step);

    Dev->Is9000 = Type == IWL_MAC_TYPE_TH;
    if (!Dev->Is9000)
        return Type < IWL_MAC_TYPE_PU ? NDIS_STATUS_SUCCESS : NDIS_STATUS_NOT_SUPPORTED;

    DPRINT1("IWL7000: 9260, HW_RF_ID 0x%08lx (type 0x%03lx)\n", IwlRead32(Dev, IWL_CSR_HW_RF_ID),
            IWL_CSR_HW_RFID_TYPE(IwlRead32(Dev, IWL_CSR_HW_RF_ID)));
    return Step == IWL_SILICON_B_STEP || Step == IWL_SILICON_C_STEP ? NDIS_STATUS_SUCCESS : NDIS_STATUS_NOT_SUPPORTED;
}

static
BOOLEAN
IwlSetHwReady(IWL_DEVICE *Dev)
{
    BOOLEAN Ready;

    IwlSetBit(Dev, IWL_CSR_HW_IF_CONFIG_REG, IWL_CSR_HW_IF_CONFIG_REG_PCI_OWN_SET);
    Ready = IwlPollBitsMask(Dev, IWL_CSR_HW_IF_CONFIG_REG,
                            IWL_CSR_HW_IF_CONFIG_REG_PCI_OWN_SET,
                            IWL_CSR_HW_IF_CONFIG_REG_PCI_OWN_SET, 50);
    if (Ready)
        IwlSetBit(Dev, IWL_CSR_MBOX_SET_REG, IWL_CSR_MBOX_SET_REG_OS_ALIVE);

    return Ready;
}

/* iwl_pcie_prepare_card_hw, without the CSME (iwl_mei) branch */
NDIS_STATUS
IwlPrepareCardHw(IWL_DEVICE *Dev)
{
    ULONG Iter;
    ULONG Waited;

    if (IwlSetHwReady(Dev))
        return NDIS_STATUS_SUCCESS;

    IwlSetBit(Dev, IWL_CSR_DBG_LINK_PWR_MGMT_REG, IWL_CSR_RESET_LINK_PWR_MGMT_DISABLED);
    NdisMSleep(1000);

    for (Iter = 0; Iter < 10; Iter++)
    {
        IwlSetBit(Dev, IWL_CSR_HW_IF_CONFIG_REG, IWL_CSR_HW_IF_CONFIG_REG_WAKE_ME);

        for (Waited = 0; Waited < 150000; Waited += 200)
        {
            if (IwlSetHwReady(Dev))
                return NDIS_STATUS_SUCCESS;
            NdisMSleep(200);
        }
        NdisMSleep(25000);
    }

    DPRINT1("IWL7000: could not take ownership of the card\n");
    return NDIS_STATUS_FAILURE;
}

/* iwl_trans_pcie_sw_reset, retaking the ownership that the reset drops */
NDIS_STATUS
IwlResetCard(IWL_DEVICE *Dev)
{
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    IwlSetBit(Dev, IWL_CSR_RESET, IWL_CSR_RESET_REG_FLAG_SW_RESET);
    NdisMSleep(5000);
    return IwlPrepareCardHw(Dev);
}

/* iwl_trans_pcie_clear_persistence_bit. The MAC clock is not running yet, so NIC access cannot be requested. */
static
NDIS_STATUS
IwlClearPersistenceBit(IWL_DEVICE *Dev)
{
    ULONG Hpm = IwlReadPrphNoGrab(Dev, IWL_HPM_DEBUG);

    /* 0xa5a5a5aX and 0x5a5a5a5X are what the device returns for a failed read */
    if ((Hpm & ~0xFUL) == 0xa5a5a5a0 || (Hpm & ~0xFUL) == 0x5a5a5a50 || !(Hpm & IWL_HPM_DEBUG_PERSISTENCE))
        return NDIS_STATUS_SUCCESS;

    if (IwlReadPrphNoGrab(Dev, IWL_PREG_PRPH_WPROT_9000) & IWL_PREG_WFPM_ACCESS)
    {
        DPRINT1("IWL7000: the persistence bit is write protected\n");
        return NDIS_STATUS_FAILURE;
    }
    IwlWritePrphNoGrab(Dev, IWL_HPM_DEBUG, Hpm & ~IWL_HPM_DEBUG_PERSISTENCE);
    return NDIS_STATUS_SUCCESS;
}

/* _iwl_trans_pcie_start_hw for the 9000 family, with one interrupt vector instead of MSI-X */
NDIS_STATUS
IwlStartHw9000(IWL_DEVICE *Dev)
{
    NDIS_STATUS Status;

    ASSERT(Dev->Is9000);

    Status = IwlPrepareCardHw(Dev);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlClearPersistenceBit(Dev);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlResetCard(Dev);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = IwlApmInit(Dev);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    IwlWritePrph(Dev, IWL_UREG_CHICK, IWL_UREG_CHICK_MSI_ENABLE);
    DPRINT1("IWL7000: card started, GP_CNTRL 0x%08lx (radio switch %s)\n", IwlRead32(Dev, IWL_CSR_GP_CNTRL),
            IwlRead32(Dev, IWL_CSR_GP_CNTRL) & IWL_CSR_GP_CNTRL_REG_FLAG_HW_RF_KILL_SW ? "on" : "off");
    return NDIS_STATUS_SUCCESS;
}

/*
 * iwl_pcie_apm_init for the 7000 and 9000 families: no PLL config, no OSC_CLK workaround
 * (host_interrupt_operation_mode is only set for 7260/3160 in cfg/7000.c), and the
 * PCI config-space L0s/LTR bookkeeping in iwl_pcie_apm_config is not needed to load firmware.
 */
NDIS_STATUS
IwlApmInit(IWL_DEVICE *Dev)
{
    if (!Dev->Is9000)
        IwlSetBit(Dev, IWL_CSR_GIO_CHICKEN_BITS, IWL_CSR_GIO_CHICKEN_BITS_REG_BIT_DIS_L0S_EXIT_TIMER);
    IwlSetBit(Dev, IWL_CSR_GIO_CHICKEN_BITS, IWL_CSR_GIO_CHICKEN_BITS_REG_BIT_L1A_NO_L0S_RX);
    IwlSetBit(Dev, IWL_CSR_DBG_HPET_MEM_REG, IWL_CSR_DBG_HPET_MEM_REG_VAL);
    IwlSetBit(Dev, IWL_CSR_HW_IF_CONFIG_REG, IWL_CSR_HW_IF_CONFIG_REG_HAP_WAKE);
    IwlSetBit(Dev, IWL_CSR_GIO_REG, IWL_CSR_GIO_REG_VAL_L0S_DISABLED);

    /* iwl_pcie_activate_nic: D0U -> D0A, then wait for the MAC clock */
    IwlSetBit(Dev, IWL_CSR_GP_CNTRL, IWL_CSR_GP_CNTRL_REG_FLAG_INIT_DONE);
    if (!IwlPollBitsMask(Dev, IWL_CSR_GP_CNTRL,
                         IWL_CSR_GP_CNTRL_REG_FLAG_MAC_CLOCK_READY,
                         IWL_CSR_GP_CNTRL_REG_FLAG_MAC_CLOCK_READY, 25000))
    {
        DPRINT1("IWL7000: MAC clock did not become ready\n");
        return NDIS_STATUS_FAILURE;
    }

    /* The 9000 family has no APMG block: 0x300C, its power register, is RELEASE_CPU_RESET there */
    if (Dev->Is9000)
        return NDIS_STATUS_SUCCESS;

    /* Enable the DMA clock and wait for it to stabilize */
    IwlWritePrph(Dev, IWL_APMG_CLK_EN_REG, IWL_APMG_CLK_VAL_DMA_CLK_RQT);
    NdisStallExecution(20);

    IwlSetBitsPrph(Dev, IWL_APMG_PCIDEV_STT_REG, IWL_APMG_PCIDEV_STT_VAL_L1_ACT_DIS);

    /* Clear the interrupt in APMG if the NIC is in RFKILL */
    IwlWritePrph(Dev, IWL_APMG_RTC_INT_STT_REG, IWL_APMG_RTC_INT_STT_RFKILL);

    return NDIS_STATUS_SUCCESS;
}

/* iwl_pcie_apm_stop(op_mode_leave = false) for a family without lp_xtal_workaround */
VOID
IwlApmStop(IWL_DEVICE *Dev)
{
    IwlSetBit(Dev, IWL_CSR_RESET, IWL_CSR_RESET_REG_FLAG_STOP_MASTER);
    if (!IwlPollBitsMask(Dev, IWL_CSR_RESET,
                         IWL_CSR_RESET_REG_FLAG_MASTER_DISABLED,
                         IWL_CSR_RESET_REG_FLAG_MASTER_DISABLED, 100))
        DPRINT1("IWL7000: master disable timed out\n");

    IwlSetBit(Dev, IWL_CSR_RESET, IWL_CSR_RESET_REG_FLAG_SW_RESET);
    NdisMSleep(5000);

    IwlClearBit(Dev, IWL_CSR_GP_CNTRL, IWL_CSR_GP_CNTRL_REG_FLAG_INIT_DONE);
}

/* iwl_mvm_nic_config for a pre-AX210 family; PhyConfig is the firmware's PHY_SKU TLV */
VOID
IwlNicConfig(IWL_DEVICE *Dev, ULONG PhyConfig)
{
    ULONG Value = IWL_CSR_HW_REV_STEP(Dev->HwRev) & IWL_CSR_HW_IF_CONFIG_REG_MSK_MAC_STEP_DASH;

    Value |= (PhyConfig & 0x3) << IWL_CSR_HW_IF_CONFIG_REG_POS_PHY_TYPE;
    Value |= ((PhyConfig >> 2) & 0x3) << IWL_CSR_HW_IF_CONFIG_REG_POS_PHY_STEP;
    Value |= ((PhyConfig >> 4) & 0x3) << IWL_CSR_HW_IF_CONFIG_REG_POS_PHY_DASH;
    if (!Dev->Is9000)
        Value |= IWL_CSR_HW_IF_CONFIG_REG_BIT_RADIO_SI;

    IwlSetBitsMask(Dev, IWL_CSR_HW_IF_CONFIG_REG,
                   IWL_CSR_HW_IF_CONFIG_REG_MSK_MAC_STEP_DASH |
                   IWL_CSR_HW_IF_CONFIG_REG_MSK_PHY_TYPE |
                   IWL_CSR_HW_IF_CONFIG_REG_MSK_PHY_STEP |
                   IWL_CSR_HW_IF_CONFIG_REG_MSK_PHY_DASH |
                   IWL_CSR_HW_IF_CONFIG_REG_BIT_RADIO_SI |
                   IWL_CSR_HW_IF_CONFIG_REG_BIT_MAC_SI |
                   IWL_CSR_HW_IF_CONFIG_REG_D3_DEBUG,
                   Value);

    if (Dev->Is9000)
        return;

    /* W/A: NIC stuck in reset after early PCIe power off */
    IwlSetBitsMaskPrph(Dev, IWL_APMG_PS_CTRL_REG,
                       IWL_APMG_PS_CTRL_EARLY_PWR_OFF_RESET_DIS,
                       ~IWL_APMG_PS_CTRL_EARLY_PWR_OFF_RESET_DIS);
}
