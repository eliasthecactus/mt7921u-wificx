/*
 * SPDX-License-Identifier: BSD-3-Clause
 * MediaTek MT7921U (Connac2 USB) hardware register definitions.
 */

#ifndef MT7921U_REGS_H
#define MT7921U_REGS_H

#include "types.h"

/* Chip identification registers */
#define MT_HW_BOUND                               0x70010020u
#define MT_HW_CHIPID                              0x70010200u
#define MT_HW_REV                                 0x70010204u

#define MT7921_CHIP_ID                            0x7961u
#define MT7902_CHIP_ID                            0x7902u

/* Software-defined mode register */
#define MT_SWDEF_BASE                             0x0041f200u
#define MT_SWDEF_MODE                             (MT_SWDEF_BASE + 0x3cu)
#define MT_SWDEF_NORMAL_MODE                      0u
#define MT_SWDEF_ICAP_MODE                        1u
#define MT_SWDEF_SPECTRUM_MODE                    2u

/* USB suspend/resume MCU event handshake */
#define MT_WF_SW_DEF_CR_BASE                      0x00401a00u
#define MT_WF_SW_DEF_CR_USB_MCU_EVENT             (MT_WF_SW_DEF_CR_BASE + 0x028u)
#define MT_WF_SW_SER_TRIGGER_SUSPEND              MT_BIT(6)
#define MT_WF_SW_SER_DONE_SUSPEND                 MT_BIT(7)

/* ConnInfra power / firmware ready status */
#define MT_CONN_STATUS                            0x7c053c10u
#define MT_WIFI_PATCH_DL_STATE                    MT_BIT(0)

#define MT_CONN_ON_MISC                           0x7c0600f0u
#define MT_TOP_MISC2_FW_PWR_ON                    MT_BIT(0)
#define MT_TOP_MISC2_FW_N9_ON                     MT_BIT(1)
#define MT_TOP_MISC2_FW_N9_RDY                    MT_GENMASK(1, 0)

/* CBTOP WFSYS reset (accessed over UHW vendor control pipe) */
#define MT_CBTOP_RGU_WF_SUBSYS_RST                0x70002600u
#define MT_CBTOP_RGU_WF_SUBSYS_RST_WF_WHOLE_PATH  MT_BIT(0)

/* SSUSB endpoint reset control (accessed over UHW vendor control pipe) */
#define MT_SSUSB_EPCTL_CSR_EP_RST_OPT             0x74011890u
#define MT_SSUSB_EP_RST_OUT_MASK                  MT_GENMASK(9, 4)
#define MT_SSUSB_EP_RST_IN_MASK                   MT_GENMASK(22, 20)
#define MT_SSUSB_EP_RST_ALL_MASK                  (MT_SSUSB_EP_RST_OUT_MASK | MT_SSUSB_EP_RST_IN_MASK)

/* UMAC / UDMA registers */
#define MT_UMAC_BASE                              0x74000000u
#define MT_UMAC(ofs)                              (MT_UMAC_BASE + (ofs))

#define MT_UDMA_TX_QSEL                           MT_UMAC(0x008u)
#define MT_FW_DL_EN                               MT_BIT(3)

#define MT_UDMA_WLCFG_1                           MT_UMAC(0x00cu)
#define MT_WL_RX_AGG_PKT_LMT                      MT_GENMASK(7, 0)
#define MT_WL_TX_TMOUT_LMT                        MT_GENMASK(27, 8)
#define MT792X_USB_TX_TIMEOUT_LIMIT               50000u

#define MT_UDMA_WLCFG_0                           MT_UMAC(0x018u)
#define MT_WL_RX_AGG_TO                           MT_GENMASK(7, 0)
#define MT_WL_RX_AGG_LMT                          MT_GENMASK(15, 8)
#define MT_WL_TX_TMOUT_FUNC_EN                    MT_BIT(16)
#define MT_WL_TX_DPH_CHK_EN                       MT_BIT(17)
#define MT_WL_RX_MPSZ_PAD0                        MT_BIT(18)
#define MT_WL_RX_FLUSH                            MT_BIT(19)
#define MT_TICK_1US_EN                            MT_BIT(20)
#define MT_WL_RX_AGG_EN                           MT_BIT(21)
#define MT_WL_RX_EN                               MT_BIT(22)
#define MT_WL_TX_EN                               MT_BIT(23)
#define MT_WL_RX_BUSY                             MT_BIT(30)
#define MT_WL_TX_BUSY                             MT_BIT(31)

#define MT_UDMA_CONN_INFRA_STATUS                 MT_UMAC(0xa20u)
#define MT_UDMA_CONN_WFSYS_INIT_DONE              MT_BIT(22)
#define MT_UDMA_CONN_INFRA_STATUS_SEL             MT_UMAC(0xa24u)

/* USB WFDMA0 registers */
#define MT_UWFDMA0_BASE                           0x7c024000u
#define MT_UWFDMA0(ofs)                           (MT_UWFDMA0_BASE + (ofs))

#define MT_UWFDMA0_GLO_CFG                        MT_UWFDMA0(0x208u)
#define MT_WFDMA0_GLO_CFG_TX_DMA_EN               MT_BIT(0)
#define MT_WFDMA0_GLO_CFG_TX_DMA_BUSY             MT_BIT(1)
#define MT_WFDMA0_GLO_CFG_RX_DMA_EN               MT_BIT(2)
#define MT_WFDMA0_GLO_CFG_RX_DMA_BUSY             MT_BIT(3)
#define MT_WFDMA0_GLO_CFG_FW_DWLD_BYPASS_DMASHDL  MT_BIT(9)
#define MT_WFDMA0_GLO_CFG_OMIT_RX_INFO_PFET2      MT_BIT(21)
#define MT_WFDMA0_GLO_CFG_OMIT_RX_INFO            MT_BIT(27)
#define MT_WFDMA0_GLO_CFG_OMIT_TX_INFO            MT_BIT(28)

#define MT_UWFDMA0_TX_RING_EXT_CTRL(n)            MT_UWFDMA0(0x600u + ((uint32_t)(n) << 2u))
#define MT_WPDMA0_MAX_CNT_MASK                    MT_GENMASK(7, 0)
#define MT_WPDMA0_BASE_PTR_MASK                   MT_GENMASK(31, 16)

/* WFDMA host config & dummy CR */
#define MT_WFDMA_HOST_CONFIG                      0x7c027030u
#define MT_WFDMA_HOST_CONFIG_USB_RXEVT_EP4_EN     MT_BIT(6)

#define MT_WFDMA_DUMMY_CR                         0x54000120u
#define MT_WFDMA_NEED_REINIT                      MT_BIT(1)

/* DMASHDL (DMA Scheduler) registers */
#define MT_DMA_SHDL_BASE                          0x7c026000u
#define MT_DMA_SHDL(ofs)                          (MT_DMA_SHDL_BASE + (ofs))

#define MT_DMASHDL_PAGE                           MT_DMA_SHDL(0x00cu)
#define MT_DMASHDL_GROUP_SEQ_ORDER                MT_BIT(16)

#define MT_DMASHDL_REFILL                         MT_DMA_SHDL(0x010u)
#define MT_DMASHDL_REFILL_MASK                    MT_GENMASK(31, 16)
#define MT_DMASHDL_REFILL_DEFAULT                 0xffe00000u

#define MT_DMASHDL_PKT_MAX_SIZE                   MT_DMA_SHDL(0x01cu)
#define MT_DMASHDL_PKT_MAX_SIZE_PLE               MT_GENMASK(11, 0)
#define MT_DMASHDL_PKT_MAX_SIZE_PSE               MT_GENMASK(27, 16)

#define MT_DMASHDL_GROUP_QUOTA(n)                 MT_DMA_SHDL(0x020u + ((uint32_t)(n) << 2u))
#define MT_DMASHDL_GROUP_QUOTA_MIN                MT_GENMASK(11, 0)
#define MT_DMASHDL_GROUP_QUOTA_MAX                MT_GENMASK(27, 16)

#define MT_DMASHDL_Q_MAP(n)                       MT_DMA_SHDL(0x060u + ((uint32_t)(n) << 2u))
#define MT_DMASHDL_SCHED_SET(n)                   MT_DMA_SHDL(0x070u + ((uint32_t)(n) << 2u))

/* MDP (MAC Data Path) registers for hardware RX header translation & A-MSDU de-agg */
#define MT_MDP_BASE                               0x820cd000u
#define MT_MDP(ofs)                               (MT_MDP_BASE + (ofs))
#define MT_MDP_DCR0                               MT_MDP(0x000u)
#define MT_MDP_DCR0_DAMSDU_EN                     MT_BIT(15)
#define MT_MDP_DCR0_RX_HDR_TRANS_EN               MT_BIT(19)
#define MT_MDP_DCR1                               MT_MDP(0x004u)
#define MT_MDP_DCR1_MAX_RX_LEN                    MT_GENMASK(15, 3)

/* Per-band MAC registers: airtime limits, statistics and signal reports, frame timing */
#define MT_WF_BAND(base, band, ofs)               ((base) + ((uint32_t)(band) << 16u) + (ofs))
#define MT_TMAC_CDTR(band)                        MT_WF_BAND(0x820e4000u, band, 0x090u)
#define MT_TMAC_ODTR(band)                        MT_WF_BAND(0x820e4000u, band, 0x094u)
#define MT_TIMEOUT_VAL_PLCP                       MT_GENMASK(15, 0)
#define MT_TIMEOUT_VAL_CCA                        MT_GENMASK(31, 16)
#define MT_TMAC_ICR0(band)                        MT_WF_BAND(0x820e4000u, band, 0x0a4u)
#define MT_IFS_EIFS                               MT_GENMASK(8, 0)
#define MT_IFS_RIFS                               MT_GENMASK(14, 10)
#define MT_IFS_SIFS                               MT_GENMASK(22, 16)
#define MT_IFS_SLOT                               MT_GENMASK(30, 24)
#define MT_TMAC_CTCR0(band)                       MT_WF_BAND(0x820e4000u, band, 0x0f4u)
#define MT_TMAC_CTCR0_INS_DDLMT_REFTIME           MT_GENMASK(5, 0)
#define MT_TMAC_CTCR0_INS_DDLMT_EN                MT_BIT(17)
#define MT_TMAC_CTCR0_INS_DDLMT_VHT_SMPDU_EN      MT_BIT(18)
#define MT_WF_RMAC_MIB_AIRTIME0(band)             MT_WF_BAND(0x820e5000u, band, 0x380u)
#define MT_WF_RMAC_MIB_TIME0(band)                MT_WF_BAND(0x820e5000u, band, 0x3c4u)
#define MT_WF_RMAC_MIB_RXTIME_EN                  MT_BIT(30)
#define MT_MIB_SCR1(band)                         MT_WF_BAND(0x820ed000u, band, 0x004u)
#define MT_MIB_TXDUR_EN                           MT_BIT(8)
#define MT_MIB_RXDUR_EN                           MT_BIT(9)
#define MT_DMA_DCR0(band)                         MT_WF_BAND(0x820e7000u, band, 0x000u)
#define MT_DMA_DCR0_MAX_RX_LEN                    MT_GENMASK(15, 3)
#define MT_DMA_DCR0_RXD_G5_EN                     MT_BIT(23)
#define MT_WTBLOFF_TOP_RSCR(band)                 MT_WF_BAND(0x820e9000u, band, 0x008u)
#define MT_WTBLOFF_TOP_RSCR_RCPI_MODE             MT_GENMASK(31, 30)
#define MT_WTBLOFF_TOP_RSCR_RCPI_PARAM            MT_GENMASK(25, 24)
#define MT_AGG_ACR0(band)                         MT_WF_BAND(0x820e2000u, band, 0x084u)
#define MT_AGG_ACR_CFEND_RATE                     MT_GENMASK(13, 0)
#define MT_CFEND_RATE_OFDM_24M                    0x49u
#define MT_CFEND_RATE_CCK_11M                     0x03u
#define MT_ARB_SCR(band)                          MT_WF_BAND(0x820e3000u, band, 0x080u)
#define MT_ARB_SCR_TX_DISABLE                     MT_BIT(8)
#define MT_ARB_SCR_RX_DISABLE                     MT_BIT(9)

#define MT_PSE_BASE                               0x820c8000u

/* RMAC RX Filter Control Register bits (used in MCU_CE_CMD_SET_RX_FILTER) */
#define MT_WF_RFCR_DROP_FCSFAIL                   MT_BIT(1)
#define MT_WF_RFCR_DROP_PROBEREQ                  MT_BIT(4)
#define MT_WF_RFCR_DROP_MCAST                     MT_BIT(5)
#define MT_WF_RFCR_DROP_BCAST                     MT_BIT(6)
#define MT_WF_RFCR_DROP_OTHER_BEACON              MT_BIT(11)
#define MT_WF_RFCR_DROP_OTHER_BSS                 MT_BIT(17)
#define MT_WF_RFCR_DROP_OTHER_UC                  MT_BIT(18)

#define MT7921_FILTER_FCSFAIL                     MT_BIT(2)
#define MT7921_FILTER_CONTROL                     MT_BIT(5)
#define MT7921_FILTER_OTHER_BSS                   MT_BIT(6)
#define MT7921_FILTER_ENABLE                      MT_BIT(31)

/* TX ring prefetch table entry for MT7921U WFDMA0 init */
typedef struct mt7921u_dma_prefetch_entry {
    uint32_t ring_idx;
    uint32_t max_cnt;
    uint32_t base_ptr;
} mt7921u_dma_prefetch_entry_t;

static const mt7921u_dma_prefetch_entry_t MT7921U_TX_RING_PREFETCH_TABLE[] = {
    {  0u, 4u, 0x080u },
    {  1u, 4u, 0x0c0u },
    {  2u, 4u, 0x100u },
    {  3u, 4u, 0x140u },
    {  4u, 4u, 0x180u },
    { 16u, 4u, 0x280u },
    { 17u, 4u, 0x2c0u },
};

#endif /* MT7921U_REGS_H */
