/*
 * PROJECT:     LiberNT Intel Wireless 7000 Series Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later AND BSD-3-Clause (the parts from Linux iwlwifi, see COPYING.iwlwifi)
 * PURPOSE:     Device context, register definitions and internal interfaces.
 *              Register values are from the Linux iwlwifi headers iwl-csr.h,
 *              iwl-prph.h and iwl-fh.h.
 * COPYRIGHT:   Copyright 2026 Erlbon
 *              Parts copyright Intel, see COPYING.iwlwifi
 */

#pragma once

#include <ntddk.h>
#include <ndis.h>
#include <windot11.h>

#define NDEBUG
#include <debug.h>

#include "iwl7000_fw.h"

#define IWL_TAG 'lwIN'

/* CSR registers (iwl-csr.h) */
#define IWL_CSR_HW_IF_CONFIG_REG    0x000
#define IWL_CSR_INT                 0x008
#define IWL_CSR_INT_MASK            0x00c
#define IWL_CSR_FH_INT_STATUS       0x010
#define IWL_CSR_RESET               0x020
#define IWL_CSR_GP_CNTRL            0x024
#define IWL_CSR_HW_REV              0x028
#define IWL_CSR_UCODE_DRV_GP1_CLR   0x05c
#define IWL_CSR_GIO_REG             0x03c
#define IWL_CSR_HW_RF_ID            0x09c
#define IWL_CSR_MAC_SHADOW_REG_CTRL 0x0A8
#define IWL_CSR_GIO_CHICKEN_BITS    0x100
#define IWL_CSR_DBG_HPET_MEM_REG    0x240
#define IWL_CSR_MBOX_SET_REG        0x088
#define IWL_CSR_DBG_LINK_PWR_MGMT_REG   0x250

#define IWL_CSR_HW_REV_TYPE(Rev)    (((Rev) & 0x000FFF0) >> 4)
#define IWL_CSR_HW_REV_STEP(Rev)    ((Rev) & 0xF)
#define IWL_CSR_HW_RFID_TYPE(RfId)  (((RfId) & 0x0FFF000) >> 12)

/* MAC types (iwl-config.h, IWL_CFG_MAC_TYPE_*): the 9000 family starts at PU, the 9260 is TH */
#define IWL_MAC_TYPE_PU             0x31
#define IWL_MAC_TYPE_TH             0x32
#define IWL_SILICON_B_STEP          1
#define IWL_SILICON_C_STEP          2

/* The MAC address registers of the 9000 family (mac_addr_from_csr in cfg/9000.c, iwl-csr.h) */
#define IWL_CSR_MAC_ADDR0_OTP       0x380
#define IWL_CSR_MAC_ADDR1_OTP       0x384
#define IWL_CSR_MAC_ADDR0_STRAP     0x388
#define IWL_CSR_MAC_ADDR1_STRAP     0x38c

#define IWL_CSR_HW_IF_CONFIG_REG_MSK_MAC_STEP_DASH  0x0000000F
#define IWL_CSR_HW_IF_CONFIG_REG_BIT_RADIO_SI       0x00000200
#define IWL_CSR_HW_IF_CONFIG_REG_MSK_PHY_TYPE       0x00000C00
#define IWL_CSR_HW_IF_CONFIG_REG_MSK_PHY_DASH       0x00003000
#define IWL_CSR_HW_IF_CONFIG_REG_MSK_PHY_STEP       0x0000C000
#define IWL_CSR_HW_IF_CONFIG_REG_BIT_MAC_SI         0x00000100
#define IWL_CSR_HW_IF_CONFIG_REG_D3_DEBUG           0x00000200
#define IWL_CSR_HW_IF_CONFIG_REG_POS_PHY_TYPE       10
#define IWL_CSR_HW_IF_CONFIG_REG_POS_PHY_DASH       12
#define IWL_CSR_HW_IF_CONFIG_REG_POS_PHY_STEP       14
#define IWL_CSR_HW_IF_CONFIG_REG_HAP_WAKE           0x00080000
#define IWL_CSR_HW_IF_CONFIG_REG_PCI_OWN_SET        0x00400000
#define IWL_CSR_HW_IF_CONFIG_REG_WAKE_ME            0x08000000

#define IWL_CSR_MBOX_SET_REG_OS_ALIVE               0x00000020
#define IWL_CSR_RESET_LINK_PWR_MGMT_DISABLED        0x80000000

#define IWL_CSR_INT_BIT_FH_RX       0x80000000
#define IWL_CSR_INT_BIT_HW_ERR      0x20000000
#define IWL_CSR_INT_BIT_RX_PERIODIC 0x10000000
#define IWL_CSR_INT_BIT_FH_TX       0x08000000
#define IWL_CSR_INT_BIT_SW_ERR      0x02000000
#define IWL_CSR_INT_BIT_RF_KILL     0x00000080
#define IWL_CSR_INT_BIT_SW_RX       0x00000008
#define IWL_CSR_INT_BIT_RESET_DONE  0x00000004
#define IWL_CSR_INT_BIT_WAKEUP      0x00000002
#define IWL_CSR_INT_BIT_ALIVE       0x00000001

#define IWL_CSR_INI_SET_MASK \
    (IWL_CSR_INT_BIT_FH_RX | IWL_CSR_INT_BIT_HW_ERR | IWL_CSR_INT_BIT_FH_TX | IWL_CSR_INT_BIT_SW_ERR | \
     IWL_CSR_INT_BIT_RF_KILL | IWL_CSR_INT_BIT_SW_RX | IWL_CSR_INT_BIT_WAKEUP | IWL_CSR_INT_BIT_RESET_DONE | \
     IWL_CSR_INT_BIT_ALIVE | IWL_CSR_INT_BIT_RX_PERIODIC)

#define IWL_CSR_FH_INT_BIT_TX_CHNL1 0x00000002
#define IWL_CSR_FH_INT_BIT_TX_CHNL0 0x00000001
#define IWL_CSR_FH_INT_TX_MASK      (IWL_CSR_FH_INT_BIT_TX_CHNL1 | IWL_CSR_FH_INT_BIT_TX_CHNL0)

#define IWL_CSR_RESET_REG_FLAG_SW_RESET         0x00000080
#define IWL_CSR_RESET_REG_FLAG_MASTER_DISABLED  0x00000100
#define IWL_CSR_RESET_REG_FLAG_STOP_MASTER      0x00000200

#define IWL_CSR_GP_CNTRL_REG_FLAG_MAC_CLOCK_READY   0x00000001
#define IWL_CSR_GP_CNTRL_REG_FLAG_INIT_DONE         0x00000004
#define IWL_CSR_GP_CNTRL_REG_FLAG_MAC_ACCESS_REQ    0x00000008
#define IWL_CSR_GP_CNTRL_REG_FLAG_GOING_TO_SLEEP    0x00000010
#define IWL_CSR_GP_CNTRL_REG_VAL_MAC_ACCESS_EN      0x00000001
#define IWL_CSR_GP_CNTRL_REG_FLAG_HW_RF_KILL_SW     0x08000000

#define IWL_CSR_GIO_REG_VAL_L0S_DISABLED            0x00000002
#define IWL_CSR_GIO_CHICKEN_BITS_REG_BIT_L1A_NO_L0S_RX      0x00800000
#define IWL_CSR_GIO_CHICKEN_BITS_REG_BIT_DIS_L0S_EXIT_TIMER 0x20000000
#define IWL_CSR_DBG_HPET_MEM_REG_VAL                0xFFFF0000

#define IWL_CSR_UCODE_SW_BIT_RFKILL                 0x00000002
#define IWL_CSR_UCODE_DRV_GP1_BIT_CMD_BLOCKED       0x00000004

/* HBUS target registers (iwl-csr.h) */
#define IWL_HBUS_BASE               0x400
#define IWL_HBUS_TARG_PRPH_WADDR    (IWL_HBUS_BASE + 0x044)
#define IWL_HBUS_TARG_PRPH_RADDR    (IWL_HBUS_BASE + 0x048)
#define IWL_HBUS_TARG_PRPH_WDAT     (IWL_HBUS_BASE + 0x04c)
#define IWL_HBUS_TARG_PRPH_RDAT     (IWL_HBUS_BASE + 0x050)
#define IWL_HBUS_TARG_WRPTR         (IWL_HBUS_BASE + 0x060)
#define IWL_PRPH_MASK               0x000FFFFF

/* Peripheral registers (iwl-prph.h) */
#define IWL_APMG_CLK_EN_REG         0x3004
#define IWL_APMG_CLK_DIS_REG        0x3008
#define IWL_APMG_PS_CTRL_REG        0x300c
#define IWL_APMG_PCIDEV_STT_REG     0x3010
#define IWL_APMG_RTC_INT_STT_REG    0x301c
#define IWL_APMG_CLK_VAL_DMA_CLK_RQT        0x00000200
#define IWL_APMG_PS_CTRL_EARLY_PWR_OFF_RESET_DIS 0x00400000
#define IWL_APMG_PS_CTRL_MSK_PWR_SRC        0x03000000
#define IWL_APMG_PS_CTRL_VAL_PWR_SRC_VMAIN  0x00000000
#define IWL_APMG_PCIDEV_STT_VAL_L1_ACT_DIS  0x00000800
#define IWL_APMG_RTC_INT_STT_RFKILL         0x10000000
#define IWL_LMPM_SECURE_UCODE_LOAD_CPU2_HDR_ADDR   0x1E7C
#define IWL_LMPM_SECURE_CPU2_HDR_MEM_SPACE         0x420400
#define IWL_LMPM_CHICK              0xA01FF8
#define IWL_LMPM_CHICK_EXTENDED_ADDR_SPACE  0x00000001

/* Firmware start and power of the 8000 family and later (iwl-prph.h) */
#define IWL_RELEASE_CPU_RESET       0x300C
#define IWL_RELEASE_CPU_RESET_BIT   0x01000000
#define IWL_WFPM_GP2                0xA030B4
#define IWL_SB_CPU_1_STATUS         0xA01E30
#define IWL_SB_CPU_2_STATUS         0xA01E34
#define IWL_UREG_CHICK              0xA05C00
#define IWL_UREG_CHICK_MSI_ENABLE   0x01000000
#define IWL_UREG_UMAC_CURRENT_PC    0xA05C18
#define IWL_UREG_LMAC1_CURRENT_PC   0xA05C1C
#define IWL_HPM_DEBUG               0xA03440
#define IWL_HPM_DEBUG_PERSISTENCE   0x00001000
#define IWL_PREG_PRPH_WPROT_9000    0xA04CE0
#define IWL_PREG_WFPM_ACCESS        0x00001000

/* Firmware SRAM extended range (pcie/trans.c) */
#define IWL_FW_MEM_EXTENDED_START   0x40000
#define IWL_FW_MEM_EXTENDED_END     0x57FFF

/* Flow handler (iwl-fh.h) */
#define IWL_FH_MEM_LOWER_BOUND      0x1000
#define IWL_FH_MEM_TFDIB_REG1_ADDR_BITSHIFT 28
#define IWL_FH_MEM_TB_MAX_LENGTH            0x00020000
#define IWL_FH_SRVC_CHNL            9
#define IWL_FH_TCSR_LOWER_BOUND     (IWL_FH_MEM_LOWER_BOUND + 0xD00)
#define IWL_FH_TFDIB_LOWER_BOUND    (IWL_FH_MEM_LOWER_BOUND + 0x900)
#define IWL_FH_SRVC_LOWER_BOUND     (IWL_FH_MEM_LOWER_BOUND + 0x9C8)
#define IWL_FH_TCSR_CHNL_TX_CONFIG_REG(Chnl)    (IWL_FH_TCSR_LOWER_BOUND + 0x20 * (Chnl))
#define IWL_FH_TCSR_CHNL_TX_BUF_STS_REG(Chnl)   (IWL_FH_TCSR_LOWER_BOUND + 0x20 * (Chnl) + 0x8)
#define IWL_FH_TFDIB_CTRL0_REG(Chnl)            (IWL_FH_TFDIB_LOWER_BOUND + 0x8 * (Chnl))
#define IWL_FH_TFDIB_CTRL1_REG(Chnl)            (IWL_FH_TFDIB_LOWER_BOUND + 0x8 * (Chnl) + 0x4)
#define IWL_FH_SRVC_CHNL_SRAM_ADDR_REG(Chnl)    (IWL_FH_SRVC_LOWER_BOUND + ((Chnl) - 9) * 0x4)
#define IWL_FH_TCSR_TX_CONFIG_REG_VAL_DMA_CREDIT_DISABLE    0x00000000
#define IWL_FH_TCSR_TX_CONFIG_REG_VAL_CIRQ_HOST_ENDTFD      0x00100000
#define IWL_FH_TCSR_TX_CONFIG_REG_VAL_DMA_CHNL_PAUSE        0x00000000
#define IWL_FH_TCSR_TX_CONFIG_REG_VAL_DMA_CHNL_ENABLE       0x80000000
#define IWL_FH_TCSR_CHNL_TX_BUF_STS_REG_VAL_TFDB_VALID      0x00000003
#define IWL_FH_TCSR_CHNL_TX_BUF_STS_REG_POS_TB_NUM          20
#define IWL_FH_TCSR_CHNL_TX_BUF_STS_REG_POS_TB_IDX          12

/* Rx flow handler (iwl-fh.h) */
#define IWL_FH_MEM_RCSR_CHNL0               (IWL_FH_MEM_LOWER_BOUND + 0xC00)
#define IWL_FH_MEM_RCSR_CHNL0_CONFIG_REG    IWL_FH_MEM_RCSR_CHNL0
#define IWL_FH_MEM_RCSR_CHNL0_RBDCB_WPTR    (IWL_FH_MEM_RCSR_CHNL0 + 0x8)
#define IWL_FH_MEM_RCSR_CHNL0_FLUSH_RB_REQ  (IWL_FH_MEM_RCSR_CHNL0 + 0x10)
#define IWL_FH_MEM_RSCSR_CHNL0              (IWL_FH_MEM_LOWER_BOUND + 0xBC0)
#define IWL_FH_RSCSR_CHNL0_STTS_WPTR_REG    IWL_FH_MEM_RSCSR_CHNL0
#define IWL_FH_RSCSR_CHNL0_RBDCB_BASE_REG   (IWL_FH_MEM_RSCSR_CHNL0 + 0x004)
#define IWL_FH_RSCSR_CHNL0_WPTR             (IWL_FH_MEM_RSCSR_CHNL0 + 0x008)
#define IWL_FH_RSCSR_CHNL0_RDPTR            (IWL_FH_MEM_RSCSR_CHNL0 + 0x00c)
#define IWL_FH_RCSR_RX_CONFIG_CHNL_EN_ENABLE_VAL            0x80000000
#define IWL_FH_RCSR_CHNL0_RX_IGNORE_RXF_EMPTY               0x00000004
#define IWL_FH_RCSR_CHNL0_RX_CONFIG_IRQ_DEST_INT_HOST_VAL   0x00001000
#define IWL_FH_RCSR_RX_CONFIG_REG_VAL_RB_SIZE_4K            0x00000000
#define IWL_FH_RCSR_RX_CONFIG_REG_IRQ_RBTH_POS              4
#define IWL_FH_RCSR_RX_CONFIG_RBDCB_SIZE_POS                20
#define IWL_RX_RB_TIMEOUT           0x11
#define IWL_RX_QUEUE_SIZE           256
#define IWL_RX_QUEUE_SIZE_LOG       8
#define IWL_CSR_INT_COALESCING      0x004
#define IWL_CSR_INT_PERIODIC_REG    0x005
#define IWL_CSR_INT_PERIODIC_DIS    0x00
#define IWL_CSR_INT_PERIODIC_ENA    0xFF
#define IWL_HOST_INT_TIMEOUT_DEF    0x40
#define IWL_CSR_FH_INT_RX_MASK      0x40030000

/* Section load status, a direct register (iwl-prph.h) */
#define IWL_FH_UCODE_LOAD_STATUS    0x1AF0

/*
 * Multi-queue Rx of the 9000 family (iwl-fh.h), of which queue 0 is used: a ring of free buffers
 * the driver fills and a ring of used buffers the device fills.
 */
#define IWL_RFH_Q0_FRBDCB_BA_LSB        0xA08000
#define IWL_RFH_Q0_FRBDCB_WIDX          0xA08080
#define IWL_RFH_Q0_FRBDCB_RIDX          0xA080C0
#define IWL_RFH_Q0_URBDCB_BA_LSB        0xA08100
#define IWL_RFH_Q0_URBDCB_WIDX          0xA08180
#define IWL_RFH_Q0_URBD_STTS_WPTR_LSB   0xA08200
#define IWL_RFH_Q0_FRBDCB_WIDX_TRG      0x1C80
#define IWL_RFH_GEN_CFG                 0xA09800
#define IWL_RFH_GEN_CFG_SERVICE_DMA_SNOOP   0x00000001
#define IWL_RFH_GEN_CFG_RFH_DMA_SNOOP       0x00000002
#define IWL_RFH_GEN_CFG_RB_CHUNK_SIZE_128   0x00000010
#define IWL_RFH_GEN_STATUS              0xA09808
#define IWL_RFH_GEN_STATUS_DMA_IDLE     0x80000000
#define IWL_RFH_RXF_RXQ_ACTIVE          0xA0980C
#define IWL_RFH_RXQ_ACTIVE_Q0           0x00010001
#define IWL_RFH_RXF_DMA_CFG             0xA09820
#define IWL_RFH_DMA_EN                  0x80000000
#define IWL_RFH_RXF_DMA_RB_SIZE_4K      0x00040000
#define IWL_RFH_RXF_DMA_RBDCB_SIZE_512  0x00900000
#define IWL_RFH_RXF_DMA_MIN_RB_4_8      0x03000000
#define IWL_RFH_RXF_DMA_DROP_TOO_LARGE  0x04000000
#define IWL_RX_MQ_QUEUE_SIZE            512
#define IWL_RX_MQ_VID_MASK              0x0FFF

/* Rx buffers: 4 KB each, as FH_RCSR_RX_CONFIG_REG_VAL_RB_SIZE_4K */
#define IWL_RB_SIZE                 4096
#define IWL_RX_POSTED               64
#define IWL_FH_RSCSR_FRAME_SIZE_MSK 0x00003FFF
#define IWL_FH_RSCSR_FRAME_INVALID  0x55550000
#define IWL_FH_RSCSR_FRAME_ALIGN    0x40

/* Memory access through the HBUS target window (iwl-csr.h) */
#define IWL_HBUS_TARG_MEM_WADDR     (IWL_HBUS_BASE + 0x010)
#define IWL_HBUS_TARG_MEM_WDAT      (IWL_HBUS_BASE + 0x018)

/* Tx flow handler and scheduler (iwl-fh.h, iwl-prph.h, iwl-scd.h) */
#define IWL_FH_KW_MEM_ADDR_REG      (IWL_FH_MEM_LOWER_BOUND + 0x97C)
#define IWL_FH_MEM_CBBC_0_15_LOWER_BOUND    (IWL_FH_MEM_LOWER_BOUND + 0x9D0)
#define IWL_FH_TCSR_CHNL_NUM        8
#define IWL_FH_TCSR_TX_CONFIG_REG_VAL_DMA_CREDIT_ENABLE 0x00000008
#define IWL_FH_TX_CHICKEN_BITS_REG  (IWL_FH_MEM_LOWER_BOUND + 0xE98)
#define IWL_FH_TX_CHICKEN_BITS_SCD_AUTO_RETRY_EN    0x00000002
#define IWL_SCD_BASE                0xA02C00
#define IWL_SCD_SRAM_BASE_ADDR      (IWL_SCD_BASE + 0x0)
#define IWL_SCD_DRAM_BASE_ADDR      (IWL_SCD_BASE + 0x8)
#define IWL_SCD_TXFACT              (IWL_SCD_BASE + 0x10)
#define IWL_SCD_AGGR_SEL            (IWL_SCD_BASE + 0x248)
#define IWL_SCD_GP_CTRL             (IWL_SCD_BASE + 0x1A8)
#define IWL_SCD_EN_CTRL             (IWL_SCD_BASE + 0x254)
#define IWL_SCD_GP_CTRL_ENABLE_31_QUEUES    0x00000001
#define IWL_SCD_GP_CTRL_AUTO_ACTIVE_MODE    0x00040000
#define IWL_SCD_QUEUE_RDPTR(Q)      (IWL_SCD_BASE + 0x68 + (Q) * 4)
#define IWL_SCD_QUEUE_STATUS_BITS(Q)    (IWL_SCD_BASE + 0x10C + (Q) * 4)
#define IWL_SCD_CONTEXT_MEM_LOWER_BOUND 0x600
#define IWL_SCD_CONTEXT_QUEUE_OFFSET(Q) (IWL_SCD_CONTEXT_MEM_LOWER_BOUND + (Q) * 8)
#define IWL_SCD_TRANS_TBL_OFFSET_QUEUE(Q)   ((0x7E0 + (Q) * 2) & 0xFFFC)
#define IWL_SCD_QUEUE_STTS_REG_POS_TXF      0
#define IWL_SCD_QUEUE_STTS_REG_POS_ACTIVE   3
#define IWL_SCD_QUEUE_STTS_REG_POS_WSL      4
#define IWL_SCD_QUEUE_STTS_REG_POS_SCD_ACT_EN   19
#define IWL_SCD_QUEUE_STTS_REG_MSK          0x017F0000
#define IWL_SCD_WIN_AND_FRAME_LIMIT         ((64) | (64 << 16))

/*
 * Tx queues (DQA numbers from fw/api/txq.h): the host command queue 0 on FIFO 7, the aux queue 1
 * and the BSS queue 4 on the VO FIFO. Each is a ring of 256 TFDs of which 32 slots are used,
 * the slot being (write pointer & 31), as in the Linux driver.
 */
#define IWL_NUM_OF_QUEUES           31
#define IWL_RX_PHY_INFO_SIZE        68          /* struct iwl_rx_phy_info */
#define IWL_AUX_STA_ID              0          /* the first free station id, which is what Linux picks on a fresh firmware */
#define IWL_AP_STA_ID               1           /* the AP, next after the aux station */
#define IWL_NVM_NUM_CHANNELS        39         /* iwl_nvm_channels: 14 at 2.4 GHz, 25 at 5 GHz */
#define IWL_NVM_NUM_CHANNELS_EXT    51         /* iwl_ext_nvm_channels, the 9000 family: 14 at 2.4 GHz, 37 at 5 GHz */
#define IWL_NVM_CHANNELS(Dev)       ((Dev)->Is9000 ? IWL_NVM_NUM_CHANNELS_EXT : IWL_NVM_NUM_CHANNELS)
#define IWL_CMD_QUEUE               0
#define IWL_CMD_FIFO                7
#define IWL_AUX_QUEUE               1           /* IWL_MVM_DQA_AUX_QUEUE, on the multicast FIFO */
#define IWL_AUX_FIFO                5
#define IWL_BSS_QUEUE               4           /* IWL_MVM_DQA_BSS_CLIENT_QUEUE: the one queue for every frame to the AP */
#define IWL_BSS_FIFO                3           /* IWL_MVM_TX_FIFO_VO: management frames go out as AC VO */
#define IWL_MAX_TID_COUNT           8           /* the TID of management frames */
#define IWL_SCD_QUEUE_CFG_CMD       0x1D
#define IWL_SCD_QUEUE_CFG_SIZE      12
#define IWL_SCD_FRAME_LIMIT         64          /* IWL_FRAME_LIMIT */
#define IWL_TX_CMD                  0x1C
#define IWL_LQ_CMD                  0x4E
#define IWL_LQ_CMD_SIZE             88          /* struct iwl_lq_cmd */
#define IWL_TX_CMD_HEADER_SIZE     4           /* struct iwl_cmd_header */
#define IWL_TX_PARAMS_SIZE          56          /* struct iwl_tx_cmd_v6_params */
#define IWL_TX_FRAME_OFFSET         (IWL_TX_CMD_HEADER_SIZE + IWL_TX_PARAMS_SIZE)
#define IWL_CCMP_HEADER_LENGTH      8
#define IWL_CCMP_MIC_LENGTH         8
#define IWL_TX_RESP_STATUS_OFFSET   36          /* struct iwl_tx_resp_v3: status[] follows frame_ctrl */
#define IWL_TX_SLOTS                32          /* frames in flight on the BSS queue */
#define IWL_TX_SLOT_SIZE            2048        /* command header, Tx parameters and the frame */
#define IWL_BC_ENTRIES              320         /* TFD_QUEUE_BC_SIZE */
#define IWL_BC_DUP_ENTRIES          64          /* TFD_QUEUE_SIZE_BC_DUP */
#define PHY_RX_CHAIN_DRIVER_FORCE_POS       0
#define PHY_RX_CHAIN_VALID_POS              1
#define PHY_RX_CHAIN_FORCE_SEL_POS          4
#define PHY_RX_CHAIN_FORCE_MIMO_SEL_POS     7
#define PHY_RX_CHAIN_CNT_POS                10
#define PHY_RX_CHAIN_MIMO_CNT_POS           12
#define TX_CMD_FLG_BT_DIS           0x1000
#define TX_CMD_FLG_SEQ_CTL          0x2000
#define IWL_RATE_1M_PLCP            10
#define IWL_RATE_6M_PLCP            13
#define RATE_MCS_CCK_MSK_V1         0x200
#define RATE_MCS_ANT_POS            14
#define IWL_TFD_RING_SIZE           256
#define IWL_TFD_SIZE                128
#define IWL_CMD_SLOTS               32
#define IWL_FIRST_TB_SIZE           20
#define IWL_FIRST_TB_STRIDE         64
#define IWL_KW_SIZE                 0x1000
#define IWL_BC_TABLES_SIZE          0x5000      /* 31 queues * 320 entries * 2 bytes, rounded up */
#define IWL_CMD_BUF_SIZE            4096        /* one command at a time: header + data, TB 1 is at most 4 KB - 4 */
#define IWL_CMD_PAYLOAD_MAX         (IWL_CMD_BUF_SIZE - 8)

#define IWL_TX_KW_OFFSET            0
#define IWL_TX_BC_OFFSET            (IWL_TX_KW_OFFSET + IWL_KW_SIZE)
#define IWL_TX_TFD_OFFSET           (IWL_TX_BC_OFFSET + IWL_BC_TABLES_SIZE)
#define IWL_TX_FIRST_TB_OFFSET      (IWL_TX_TFD_OFFSET + IWL_TFD_RING_SIZE * IWL_TFD_SIZE)
#define IWL_TX_CMD_OFFSET           (IWL_TX_FIRST_TB_OFFSET + IWL_CMD_SLOTS * IWL_FIRST_TB_STRIDE)
#define IWL_TX_AUX_TFD_OFFSET       (IWL_TX_CMD_OFFSET + IWL_CMD_BUF_SIZE)
#define IWL_TX_BSS_TFD_OFFSET       (IWL_TX_AUX_TFD_OFFSET + IWL_TFD_RING_SIZE * IWL_TFD_SIZE)
#define IWL_TX_BSS_FIRST_TB_OFFSET  (IWL_TX_BSS_TFD_OFFSET + IWL_TFD_RING_SIZE * IWL_TFD_SIZE)
#define IWL_TX_BSS_SLOT_OFFSET      (IWL_TX_BSS_FIRST_TB_OFFSET + IWL_TX_SLOTS * IWL_FIRST_TB_STRIDE)
#define IWL_TX_AREA_SIZE            (IWL_TX_BSS_SLOT_OFFSET + IWL_TX_SLOTS * IWL_TX_SLOT_SIZE)

#define IWL_WIDE_ID(Group, Opcode)  (((Group) << 8) | (Opcode))
#define IWL_LEGACY_GROUP            0
#define IWL_ALWAYS_LONG_GROUP       1           /* the legacy commands again, with the wide header */
#define IWL_CMD_TIMEOUT_MS          2000
#define IWL_SEQ_RX_FRAME            0x8000      /* set by the firmware on notifications */
#define IWL_QUEUE_TO_SEQ(Q)         (((Q) & 0x1F) << 8)
#define IWL_SEQ_TO_QUEUE(S)         (((S) >> 8) & 0x1F)
#define IWL_SEQ_TO_INDEX(S)         ((S) & 0xFF)

#define IWL_FC_BEACON               0x80        /* frame control byte 0 without the version bits */
#define IWL_FC_PROBE_RESPONSE       0x50
#define IWL_FC_ASSOC_REQUEST        0x00
#define IWL_FC_ASSOC_RESPONSE       0x10
#define IWL_FC_REASSOC_RESPONSE     0x30
#define IWL_FC_DISASSOC             0xA0
#define IWL_FC_AUTH                 0xB0
#define IWL_FC_DEAUTH               0xC0
#define IWL_FC_DATA                 0x08
#define IWL_FC_QOS_DATA             0x88
#define IWL_HDR_SIZE_NONQOS         24
#define IWL_PROBE_RESP_IES          36          /* 24-byte header plus timestamp, interval and capability */
#define IWL_BSS_EXPIRY_100NS        (60 * 10000000ULL)
#define IWL_NTFY_TIME_EVENT         0x2A

#define IWL_UCODE_ALIVE_NTFY        0x1
#define IWL_ALIVE_STATUS_ERR        0xDEAD
#define IWL_ALIVE_STATUS_OK         0xCAFE

typedef struct _IWL_RX
{
    PVOID RingVa;                       /* 7000 family: RBD ring (1 KB) then the status block at +1 KB; 9000 family: see iwl7000_rx.c */
    NDIS_PHYSICAL_ADDRESS RingPa;
    PVOID BuffersVa;                    /* IWL_RX_POSTED buffers of IWL_RB_SIZE */
    NDIS_PHYSICAL_ADDRESS BuffersPa;
    USHORT SlotBuffer[IWL_RX_QUEUE_SIZE];
    BOOLEAN Posted[IWL_RX_POSTED];      /* 9000 family: the device owns the buffer */
    ULONG Read;
    ULONG Write;
} IWL_RX;

/* The part of the REGULAR image that a 9000 family firmware pages in from host memory while it runs */
typedef struct _IWL_PAGING
{
    PVOID Va;
    NDIS_PHYSICAL_ADDRESS Pa;
    ULONG Length;
} IWL_PAGING;

typedef struct _IWL_TX
{
    PVOID Va;                           /* one shared block, laid out as the IWL_TX_*_OFFSET values */
    NDIS_PHYSICAL_ADDRESS Pa;
    ULONG WritePtr;
    ULONG ReadPtr;
    ULONG ScdBase;                      /* scheduler SRAM base, valid once the firmware is ALIVE */

    /* The one synchronous host command in flight (completed by the Rx DPC) */
    volatile LONG CmdPending;
    volatile LONG CmdDone;
    ULONG CmdId;                        /* WIDE_ID: group in bits 8-15, opcode in bits 0-7 */
    PUCHAR CmdResp;
    ULONG CmdRespMax;
    ULONG CmdRespLen;

    /* The BSS queue: a ring of 256 TFDs of which IWL_TX_SLOTS are in flight, slot = index & (IWL_TX_SLOTS - 1) */
    NDIS_SPIN_LOCK BssLock;             /* write and read index, ring entries; the Rx DPC reclaims */
    ULONG BssWritePtr;
    ULONG BssReadPtr;
    ULONG QueuesEnabled;                /* bit n: queue n has had its SCD_QUEUE_CFG */
} IWL_TX;

/* INIT calibration results, kept to be replayed into the REGULAR image (iwl-phy-db.c) */
#define IWL_PHY_DB_PAPD_GROUPS      4           /* channel_id_to_papd gives 0 to 3 */
#define IWL_PHY_DB_TXP_GROUPS       16          /* not taken from Linux, which allocates as many as the firmware reports */

typedef struct _IWL_PHY_DB_ENTRY
{
    USHORT Size;
    PUCHAR Data;
} IWL_PHY_DB_ENTRY;

typedef struct _IWL_PHY_DB
{
    IWL_PHY_DB_ENTRY Cfg;
    IWL_PHY_DB_ENTRY CalibNch;
    IWL_PHY_DB_ENTRY Papd[IWL_PHY_DB_PAPD_GROUPS];
    IWL_PHY_DB_ENTRY Txp[IWL_PHY_DB_TXP_GROUPS];
} IWL_PHY_DB;

#define IWL_MAX_SSID_LENGTH 32
#define IWL_SCAN_MAX_SSIDS  4

/* What one scan looks for: the SSIDs to probe (length 0 = wildcard) and whether to stay passive */
typedef struct _IWL_SCAN_PARAMS
{
    ULONG NumSsids;
    ULONG SsidLength[IWL_SCAN_MAX_SSIDS];
    UCHAR Ssid[IWL_SCAN_MAX_SSIDS][IWL_MAX_SSID_LENGTH];
    BOOLEAN Passive;
} IWL_SCAN_PARAMS;

#define IWL_MAX_BSS         48
#define IWL_MAX_BSS_IES     768

/* One beacon or probe response heard: the fixed fields and the information elements that follow them */
typedef struct _IWL_BSS
{
    UCHAR Bssid[6];
    ULONG Channel;
    LONG Rssi;
    USHORT Capability;
    USHORT BeaconPeriod;
    ULONGLONG Timestamp;
    ULONGLONG LastSeen;
    ULONG DeviceTime;                   /* the device clock when the frame arrived (phy info system_timestamp) */
    BOOLEAN IsBeacon;                   /* the last frame kept was a beacon (it has a TIM element), not a probe response */
    ULONG IeLength;
    UCHAR Ies[IWL_MAX_BSS_IES];
} IWL_BSS;

#define IWL_MLME_RX_SLOTS   8
#define IWL_MLME_FRAME_MAX  1024

typedef struct _IWL_MLME_RX
{
    ULONG Length;
    UCHAR Data[IWL_MLME_FRAME_MAX];
} IWL_MLME_RX;

/* What the firmware needs to treat the MAC as associated (struct iwl_mac_data_sta); the timing comes from the AP's beacon */
typedef struct _IWL_MAC_ASSOC
{
    ULONG Aid;
    ULONG BeaconInterval;               /* TU */
    ULONG DtimPeriod;
    ULONG ListenInterval;
    ULONGLONG DtimTsf;                  /* the beacon's TSF plus DTIM count times beacon interval, in microseconds */
    ULONG DtimTime;                     /* the same instant on the device clock */
    ULONG BeaconArriveTime;             /* device clock when the beacon arrived */
} IWL_MAC_ASSOC;

/* A CCMP key for the AP station, decoded from a key OID; Send is FALSE for an OID that needs no command */
typedef struct _IWL_KEY_REQUEST
{
    BOOLEAN Send;
    BOOLEAN Group;
    UCHAR KeyId;
    UCHAR Key[16];
    ULONGLONG Rsc;                      /* the packet number up to which a group key's frames are old */
} IWL_KEY_REQUEST;

/* The pairwise key of a data frame the firmware encrypts: the host puts the CCMP header with Pn in the frame, the key goes in the Tx command */
typedef struct _IWL_TX_CRYPTO
{
    UCHAR Key[16];
    UCHAR KeyId;
    ULONGLONG Pn;
} IWL_TX_CRYPTO;

/* What IwlBuildDataRx makes of a data frame from the AP; the Rx DPC counts each */
#define IWL_RX_DATA_OK          0
#define IWL_RX_DATA_IGNORED     1   /* not from the AP, not for us or group, or our own frame echoed */
#define IWL_RX_DATA_FRAGMENT    2
#define IWL_RX_DATA_AMSDU       3
#define IWL_RX_DATA_HTC         4   /* QoS frame with an HT control field */
#define IWL_RX_DATA_DECRYPT     5   /* protected, but not decrypted as CCMP with a good MIC */
#define IWL_RX_DATA_CLEAR       6   /* unprotected, other than EAPOL, on a secured network */
#define IWL_RX_DATA_SHORT       7
#define IWL_RX_DATA_NO_NBL      8   /* no memory or the pool is empty */
#define IWL_RX_DATA_REPLAY      9   /* decrypted, with a packet number that was used before */
#define IWL_RX_DATA_KINDS       10

#define IWL_RX_PN_PAIRWISE      4   /* behind the four group keys */
#define IWL_RX_PN_PRIORITIES    17  /* the TIDs, and frames without QoS */

#define IWL_RX_NBL_CONTEXT_SIZE    (2 * sizeof(PVOID))     /* IWL_RX_NBL_CONTEXT of iwl7000_mlme.c */

typedef struct _IWL_DEVICE
{
    NDIS_HANDLE AdapterHandle;
    NDIS_HANDLE InterruptHandle;
    NDIS_HANDLE DmaHandle;
    volatile UCHAR *Registers;
    ULONG RegistersLength;
    volatile BOOLEAN Removed;           /* surprise removal: refuse sends and OID requests until NDIS halts the adapter */
    ULONG HwRev;
    BOOLEAN Is9000;                     /* Wireless-AC 9260: 9000 family, else the 7000 family */
    IWL_FIRMWARE *Fw;                   /* the parsed firmware file, valid while FwRaw is */
    PUCHAR FwRaw;                       /* the firmware file contents: the parsed sections point into it */
    BOOLEAN StayLoaded;                 /* registry EnableAdapter = 1: keep the card running after init */
    NDIS_SPIN_LOCK Lock;                /* protects Bss and BssCount: written by the Rx DPC, read by OIDs */
    NDIS_SPIN_LOCK NicLock;             /* protects NicAccessCount and the MAC_ACCESS_REQ bit, IntMask and the interrupt mask register */
    ULONG NicAccessCount;               /* IwlGrabNicAccess calls not yet released */
    IWL_BSS Bss[IWL_MAX_BSS];
    ULONG BssCount;
    KEVENT ScanEvent;                   /* wakes ScanThread */
    PKTHREAD ScanThread;
    volatile LONG ScanQueued;
    IWL_SCAN_PARAMS ScanParams;         /* the queued request, under Lock */
    volatile BOOLEAN StopScanThread;
    BOOLEAN RadioOn;                   /* OID_DOT11_NIC_POWER_STATE as set by the OS; not yet applied to the card */
    BOOLEAN PhyContextAdded;            /* PHY context 0 exists in the firmware (reset at each firmware start) */
    BOOLEAN BindingAdded;               /* binding 0 (MAC 0 to PHY 0) exists in the firmware */
    ULONG PacketFilter;                 /* the OS's packet filter; data frames are not received yet */
    ULONG IntMask;
    volatile LONG PendingInta;
    volatile LONG FhTxDone;
    volatile LONG AliveStatus;          /* 0 = none yet, else the status word of the ALIVE notification */
    IWL_RX Rx;
    IWL_TX Tx;
    IWL_PAGING Paging;
    UCHAR MacAddress[6];
    ULONG NvmValidTxAnt;                /* from the NVM radio configuration, 0 = not read */
    ULONG NvmValidRxAnt;
    USHORT Mcc;                         /* country code from the firmware, two ASCII letters */
    BOOLEAN LarDisabled;                /* the NVM of a 9000 family card turns the firmware's regulatory code off and gives ChannelFlags itself */
    USHORT ChannelFlags[IWL_NVM_NUM_CHANNELS_EXT];  /* NVM_CHANNEL_* flags, IWL_NVM_CHANNELS(Dev) of them in the NVM's channel order */
    volatile LONG InitComplete;         /* INIT_COMPLETE_NOTIF seen */
    UCHAR RxPhyInfo[IWL_RX_PHY_INFO_SIZE];  /* last REPLY_RX_PHY_CMD payload, valid for the next REPLY_RX_MPDU_CMD */
    volatile LONG ScanStatus;           /* 0 = running, else the status of SCAN_OFFLOAD_COMPLETE (1 = completed, 2 = aborted) */
    IWL_PHY_DB PhyDb;
    IWL_MLME_RX MlmeRx[IWL_MLME_RX_SLOTS];  /* frames for the connect code, a ring under Lock */
    ULONG MlmeHead;
    ULONG MlmeCount;

    /* The desired network, as nwifi programs it before OID_DOT11_CONNECT_REQUEST (under Lock) */
    ULONG DesiredSsidLength;            /* 0 = any */
    UCHAR DesiredSsid[IWL_MAX_SSID_LENGTH];
    BOOLEAN HaveDesiredBssid;
    UCHAR DesiredBssid[6];
    ULONG AuthAlgorithm;                /* DOT11_AUTH_ALGORITHM */
    ULONG UnicastCipher;                /* DOT11_CIPHER_ALGORITHM */
    ULONG MulticastCipher;

    /* The connect code (run by the scan thread) */
    volatile LONG MlmeState;            /* IWL_MLME_IDLE, _CONNECTING, _CONNECTED */
    volatile LONG ConnectQueued;
    volatile LONG DisconnectQueued;
    UCHAR ConnBssid[6];
    ULONG ConnChannel;
    BOOLEAN ApStaAdded;
    ULONG TeUid;                        /* the session protection time event of the connect code, 0 = none */
    volatile ULONG TeStartUid;          /* unique id of the last time event the firmware reported started */
    volatile ULONG TeEndUid;            /* ... and ended */
    volatile ULONGLONG TeStartTime;     /* KeQueryInterruptTime at that start notification */

    /* One key at a time from the key OIDs to the scan thread, which owns the command ring */
    IWL_KEY_REQUEST KeyRequest;
    volatile LONG KeyBusy;
    volatile LONG KeyPending;           /* set by the OID, cleared by the thread when it takes the request */
    NDIS_STATUS KeyStatus;
    KEVENT KeyDone;

    NDIS_HANDLE RxNblPool;              /* the data frames indicated to nwifi */
    volatile LONG Busy;                 /* sends, receive indications and lists not yet returned: pause and halt wait for 0 */
    volatile LONG PauseState;           /* IWL_PAUSE_* */
    volatile LONG RxData[IWL_RX_DATA_KINDS];    /* data frames by IwlBuildDataRx verdict; [IWL_RX_DATA_OK] = indicated */
    volatile LONG LqValid;              /* the link quality command is in: data frames use the firmware rate table */
    volatile LONG LinkSpeed;            /* the first rate of the table in units of 100 bps while connected, else 0 */
    volatile LONG TxOk, TxError;        /* data frames put on the ring, and those that failed */
    volatile LONG64 TxBytes, RxBytes;   /* 802.11 bytes of those, and of the frames indicated up */
    volatile LONG PairwiseKey;          /* the pairwise key of the connection is in the firmware */
    BOOLEAN ConnSecure;                 /* the connection is WPA2-PSK: data waits for the pairwise key */
    UCHAR PtkKey[16];                   /* the pairwise key and its last packet number, under Tx.BssLock; wiped when the connection ends */
    ULONGLONG PtkPn;
    ULONGLONG RxPn[IWL_RX_PN_PAIRWISE + 1][IWL_RX_PN_PRIORITIES];  /* last received packet number << 8 | A-MSDU part */
    UCHAR RxAmsduPart;                  /* of the frame being received, 0 outside an A-MSDU; only the BE201 splits them */
} IWL_DEVICE;

#define IWL_MLME_IDLE       0
#define IWL_MLME_CONNECTING 1
#define IWL_MLME_CONNECTED  2

#define IWL_PAUSE_RUNNING   0
#define IWL_PAUSE_PAUSING   1
#define IWL_PAUSE_PAUSED    2

/* iwl7000_load.c */
NDIS_STATUS IwlStartFirmware(IWL_DEVICE *Dev, const IWL_FW_IMAGE *Image, ULONG PhyConfig);
VOID IwlStopDevice(IWL_DEVICE *Dev);
NDIS_STATUS IwlInitPaging(IWL_DEVICE *Dev, const IWL_FW_IMAGE *Image);
VOID IwlPagingFree(IWL_DEVICE *Dev);

/* iwl7000_rx.c */
NDIS_STATUS IwlRxInit(IWL_DEVICE *Dev);
VOID IwlRxFree(IWL_DEVICE *Dev);
NDIS_STATUS IwlInterruptInit(IWL_DEVICE *Dev);
VOID IwlInterruptFree(IWL_DEVICE *Dev);
VOID IwlEnableInterrupts(IWL_DEVICE *Dev);
VOID IwlEnableFwLoadInt(IWL_DEVICE *Dev);
VOID IwlDisableInterrupts(IWL_DEVICE *Dev);

/* iwl7000_calib.c */
NDIS_STATUS IwlSendBtConfig(IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw);
NDIS_STATUS IwlSendTxAntConfig(IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw);
NDIS_STATUS IwlSendPhyConfig(IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw, IWL_UCODE_TYPE Image);
NDIS_STATUS IwlSendDqaEnable(IWL_DEVICE *Dev);
NDIS_STATUS IwlSendSocLatency(IWL_DEVICE *Dev);
NDIS_STATUS IwlSendTempThresholds(IWL_DEVICE *Dev);
NDIS_STATUS IwlWaitInitComplete(IWL_DEVICE *Dev);
NDIS_STATUS IwlPhyDbSend(IWL_DEVICE *Dev);
VOID IwlPhyDbFree(IWL_DEVICE *Dev);
VOID IwlCalibHandleNotification(IWL_DEVICE *Dev, const UCHAR *Packet, ULONG Length);
VOID IwlPut16(PUCHAR Out, ULONG Value);
VOID IwlPut32(PUCHAR Out, ULONG Value);
ULONG IwlGet16(const UCHAR *In);
ULONG IwlGet32(const UCHAR *In);
ULONG IwlValidChains(ULONG FwChains, ULONG NvmChains);
ULONG IwlTxAntennaFlag(const IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw);

/* iwl7000_oid.c */
NDIS_STATUS IwlSetGeneralAttributes(IWL_DEVICE *Dev);
NDIS_STATUS NTAPI IwlMiniportOidRequest(NDIS_HANDLE MiniportAdapterContext, PNDIS_OID_REQUEST OidRequest);
VOID NTAPI IwlMiniportCancelOidRequest(NDIS_HANDLE MiniportAdapterContext, PVOID RequestId);
VOID IwlHold(IWL_DEVICE *Dev);
VOID IwlRelease(IWL_DEVICE *Dev);
NDIS_STATUS NTAPI IwlMiniportPause(NDIS_HANDLE MiniportAdapterContext, PNDIS_MINIPORT_PAUSE_PARAMETERS PauseParameters);
NDIS_STATUS NTAPI IwlMiniportRestart(NDIS_HANDLE MiniportAdapterContext, PNDIS_MINIPORT_RESTART_PARAMETERS RestartParameters);

/* iwl7000_scan.c */
NDIS_STATUS IwlSendScanConfig(IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw);
NDIS_STATUS IwlScan(IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw, const IWL_SCAN_PARAMS *Params);
BOOLEAN IwlScanHandleNotification(IWL_DEVICE *Dev, const UCHAR *Packet, ULONG Length);
NDIS_STATUS IwlStartScanThread(IWL_DEVICE *Dev);
VOID IwlStopScanThread(IWL_DEVICE *Dev);
VOID IwlQueueScan(IWL_DEVICE *Dev, const IWL_SCAN_PARAMS *Params);

/* iwl7000_mlme.c */
VOID IwlMlmeHandleTimeEvent(IWL_DEVICE *Dev, const UCHAR *Packet, ULONG Length);
VOID IwlMlmeProcess(IWL_DEVICE *Dev);

/* iwl7000_nvm.c */
NDIS_STATUS IwlReadNvm(IWL_DEVICE *Dev);

/* iwl7000_tx.c */
NDIS_STATUS IwlTxInit(IWL_DEVICE *Dev);
NDIS_STATUS IwlTxStart(IWL_DEVICE *Dev);
NDIS_STATUS IwlTxEnableQueue(IWL_DEVICE *Dev, ULONG Queue, ULONG Fifo, ULONG StaId, ULONG Tid);
NDIS_STATUS IwlTxFrame(IWL_DEVICE *Dev, const UCHAR *Frame, ULONG Length, UCHAR StaId, BOOLEAN Is5Ghz, BOOLEAN Protect, BOOLEAN StaRate);
VOID IwlTxHandleTxResponse(IWL_DEVICE *Dev, const UCHAR *Packet, ULONG Length);
NDIS_STATUS IwlAddAuxSta(IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw);
NDIS_STATUS IwlAddMacContext(IWL_DEVICE *Dev);
ULONG IwlMlmeGetFrame(IWL_DEVICE *Dev, PUCHAR Buffer);
VOID IwlMlmeFlushFrames(IWL_DEVICE *Dev);
NDIS_STATUS IwlSetMacContext(IWL_DEVICE *Dev, const UCHAR *Bssid, const IWL_MAC_ASSOC *Assoc);
NDIS_STATUS IwlSetApSta(IWL_DEVICE *Dev, const UCHAR *Bssid, ULONG Aid, BOOLEAN Update);
NDIS_STATUS IwlRemoveApSta(IWL_DEVICE *Dev);
ULONG IwlBuildStaKeyCmd(PUCHAR Cmd, const IWL_KEY_REQUEST *Key);
NDIS_STATUS IwlSetStaKey(IWL_DEVICE *Dev, const IWL_KEY_REQUEST *Key);
ULONG IwlLegacyRateMask(const UCHAR *Ies, ULONG Length, BOOLEAN Is5Ghz);
ULONG IwlBuildLqCmd(PUCHAR Cmd, UCHAR StaId, ULONG Mask, LONG Rssi, ULONG ValidAnt);
ULONG IwlValidTxAnt(const IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw);
ULONG IwlLqLinkSpeed(const UCHAR *Cmd);
VOID IwlRxCounters(const volatile LONG *RxData, PULONG Ok, PULONG Errors, PULONG NoBuffer);
UCHAR IwlLinkQuality(LONG Rssi);
VOID IwlFillLinkState(PNDIS_LINK_STATE State, BOOLEAN Connected, ULONG LinkSpeed);
extern const UCHAR IwlEapolSnap[8];
ULONG IwlEapolDataOffset(const UCHAR *Frame, ULONG Length);
VOID IwlIndicateData(IWL_DEVICE *Dev, const UCHAR *Frame, ULONG Length, ULONG Status);
VOID IwlFreeRxNbl(IWL_DEVICE *Dev, PNET_BUFFER_LIST Nbl);
ULONG IwlBuildEapolRx(PUCHAR Out, const UCHAR *In, ULONG Length, ULONG Header);
ULONG IwlBuildDataRx(PUCHAR Out, const UCHAR *Frame, ULONG Length, ULONG Status, const UCHAR *Own, const UCHAR *Bssid, BOOLEAN Secure, PULONG OutLength);
BOOLEAN IwlEapolTxOk(const UCHAR *Frame, ULONG Length, const UCHAR *Own, const UCHAR *Bssid);
NDIS_STATUS IwlTxData(IWL_DEVICE *Dev, PNET_BUFFER_LIST Nbl, const UCHAR *Frame, ULONG Length);
BOOLEAN IwlDataTxOk(const UCHAR *Frame, ULONG Length, const UCHAR *Own, const UCHAR *Bssid);
BOOLEAN IwlDataTxProtect(BOOLEAN Eapol, BOOLEAN Exempt, BOOLEAN Secure, BOOLEAN PairwiseKey, PBOOLEAN Protect);
NDIS_STATUS IwlDecodeKey(NDIS_OID Oid, PVOID Buffer, ULONG Length, const UCHAR *Bssid, IWL_KEY_REQUEST *Req);
NDIS_STATUS IwlSetKey(IWL_DEVICE *Dev, NDIS_OID Oid, PVOID Buffer, ULONG Length);
NDIS_STATUS IwlSetPhyContext(IWL_DEVICE *Dev, ULONG Channel);
NDIS_STATUS IwlAddBinding(IWL_DEVICE *Dev);
NDIS_STATUS IwlSendMacPower(IWL_DEVICE *Dev);
NDIS_STATUS IwlDisableBeaconFilter(IWL_DEVICE *Dev, const IWL_FIRMWARE *Fw);
NDIS_STATUS IwlSendDevicePower(IWL_DEVICE *Dev);
NDIS_STATUS IwlInitMcc(IWL_DEVICE *Dev);
VOID IwlTxFree(IWL_DEVICE *Dev);
NDIS_STATUS IwlSendCommand(IWL_DEVICE *Dev, ULONG CmdId, const VOID *Data, ULONG Length,
                           const VOID *Data2, ULONG Length2,
                           PVOID Response, ULONG ResponseMax, PULONG ResponseLength);
VOID IwlTxHandleResponse(IWL_DEVICE *Dev, const UCHAR *Packet, ULONG Length);

/* iwl7000_hw.c */
VOID IwlWriteMem32(IWL_DEVICE *Dev, ULONG Addr, ULONG Value);
VOID IwlZeroMem(IWL_DEVICE *Dev, ULONG Addr, ULONG Dwords);
ULONG IwlRead32(IWL_DEVICE *Dev, ULONG Reg);
VOID IwlWrite32(IWL_DEVICE *Dev, ULONG Reg, ULONG Value);
VOID IwlSetBit(IWL_DEVICE *Dev, ULONG Reg, ULONG Mask);
VOID IwlClearBit(IWL_DEVICE *Dev, ULONG Reg, ULONG Mask);
VOID IwlSetBitsMask(IWL_DEVICE *Dev, ULONG Reg, ULONG Mask, ULONG Value);
BOOLEAN IwlPollBitsMask(IWL_DEVICE *Dev, ULONG Reg, ULONG Value, ULONG Mask, ULONG TimeoutUs);
BOOLEAN IwlGrabNicAccess(IWL_DEVICE *Dev);
VOID IwlReleaseNicAccess(IWL_DEVICE *Dev);
ULONG IwlReadPrph(IWL_DEVICE *Dev, ULONG Reg);
VOID IwlWritePrph(IWL_DEVICE *Dev, ULONG Reg, ULONG Value);
VOID IwlSetBitsPrph(IWL_DEVICE *Dev, ULONG Reg, ULONG Mask);
VOID IwlSetBitsMaskPrph(IWL_DEVICE *Dev, ULONG Reg, ULONG Value, ULONG Mask);
VOID IwlClearBitsPrph(IWL_DEVICE *Dev, ULONG Reg, ULONG Mask);
NDIS_STATUS IwlIdentify(IWL_DEVICE *Dev);
NDIS_STATUS IwlPrepareCardHw(IWL_DEVICE *Dev);
NDIS_STATUS IwlStartHw9000(IWL_DEVICE *Dev);
NDIS_STATUS IwlResetCard(IWL_DEVICE *Dev);
NDIS_STATUS IwlApmInit(IWL_DEVICE *Dev);
VOID IwlApmStop(IWL_DEVICE *Dev);
VOID IwlNicConfig(IWL_DEVICE *Dev, ULONG PhyConfig);
