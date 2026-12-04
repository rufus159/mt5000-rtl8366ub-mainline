/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * RTL8371C (marketed as RTL8366UB) register addresses.
 *
 * Extracted from the GL.iNet vendor SDK DSA driver carried by
 * openwrt/openwrt PR #24237 (795-10-net-dsa-realtek-add-rtl8366ub.patch),
 * which is, to our knowledge, the only public source of this chip's register
 * map; Realtek does not publish a datasheet for RTL8371C.
 *
 * PROVENANCE: the addresses and field encodings below are taken from the
 * GL vendor SDK. They are recorded here for the purpose of a from-scratch,
 * mainline-aligned rewrite and MUST be reviewed against Realtek's license
 * terms before any upstream submission. Nothing is copied verbatim from the
 * SDK's code structure; only register offsets/values are reused.
 */
#ifndef __RTL8371C_REGMAP_H__
#define __RTL8371C_REGMAP_H__

#include <linux/bits.h>

/* --- Chip identification ------------------------------------------------ */
#define RTL8371C_REG_CHIP_ID			0x0004
#define RTL8371C_REG_CHIP_NAME			0x0006
#define RTL8371C_CHIP_ID			0x8366
/* Name register packs two 5-bit characters; 'UB' is the expected tag. */
#define RTL8371C_CHIP_NAME_CHAR1_SHIFT		9
#define RTL8371C_CHIP_NAME_CHAR2_SHIFT		4
#define RTL8371C_CHIP_NAME_CHAR_MASK		0x1f
#define RTL8371C_CHIP_CHAR(c)			((c) + 1 - 'A')

/*
 * --- MDIO indirect-access window ----------------------------------------
 *
 * These are MDIO *register numbers* on the switch's MDIO address, not chip
 * register addresses. They form the window through which every chip register
 * is reached. Unlike the 32-bit RTL8372N window (regs 21/22/23/24), this
 * window is 16-bit and has no completion (BUSY) poll: the vendor SDK issues
 * the command and reads the data register directly.
 */
#define RTL8371C_MDIO_CTRL0_REG		31	/* write ADDR_OP to stage */
#define RTL8371C_MDIO_CTRL1_REG		21	/* write READ/WRITE op */
#define RTL8371C_MDIO_ADDRESS_REG	23	/* target chip register */
#define RTL8371C_MDIO_DATA_WRITE_REG	24	/* write data */
#define RTL8371C_MDIO_DATA_READ_REG	25	/* read data */
#define RTL8371C_MDIO_ADDR_OP		0x000e
#define RTL8371C_MDIO_READ_OP		0x0001
#define RTL8371C_MDIO_WRITE_OP		0x0003

/* --- PHY indirect-access (INDACC) window -------------------------------- */
#define RTL8371C_INDACC_CTRL_REG	0x1f00
#define RTL8371C_INDACC_STATUS_REG	0x1f02
#define RTL8371C_INDACC_ADDR_REG	0x1f04
#define RTL8371C_INDACC_WDATA_REG	0x1f06
#define RTL8371C_INDACC_RDATA_REG	0x1f08
#define RTL8371C_INDACC_CMD		BIT(0)
#define RTL8371C_INDACC_WRITE		BIT(1)
#define RTL8371C_INDACC_BUSY		BIT(2)
#define RTL8371C_INDACC_PHY		BIT(13)
#define RTL8371C_INDACC_TIMEOUT		100

/* PHY link-resolution register, read via INDACC (vendor SDK read_status). */
#define RTL8371C_PHY_RESOLVED_REG	0xa434
#define RTL8371C_PHY_2P5G_ADV_REG	0xa5d4
#define RTL8371C_PHY_2P5G_ADV		BIT(7)

/*
 * OCP (PHY indirect-access) registers. The PHY register address is split
 * between OCP_MSB (bits 15:10 of the PHY address) and the INDACC_ADDR field
 * (bits 9:0), as the vendor SDK encodes it in ocp_prepare().
 */
#define RTL8371C_OCP_MSB_REG		0x0028
#define RTL8371C_OCP_MSB_MASK		GENMASK(11, 6)
#define RTL8371C_PHY_REG_BASE		0xa400
#define RTL8371C_PHY_ENABLE_REG	0xa610
#define RTL8371C_PHY_ENABLED		0x2058
#define RTL8371C_PHY_DISABLED		0x2858

/* Per-port MAC force/status (offset by physical_port * PORT_STRIDE). */
#define RTL8371C_MAC_FORCE_BASE		0x283c
#define RTL8371C_MAC_STATUS_BASE	0x284c
#define RTL8371C_MAC_PORT_STRIDE	2
#define RTL8371C_MAC_FORCE_MASK		GENMASK(9, 0)
#define RTL8371C_MAC_FORCE_RX_PAUSE	BIT(8)
#define RTL8371C_MAC_FORCE_TX_PAUSE	BIT(7)
#define RTL8371C_MAC_SPEED_MASK		GENMASK(6, 3)
#define RTL8371C_MAC_DUPLEX		BIT(2)
#define RTL8371C_MAC_LINK		BIT(1)
#define RTL8371C_MAC_STATUS_TX_PAUSE	BIT(8)
#define RTL8371C_MAC_STATUS_RX_PAUSE	BIT(7)

/* --- Indirect table engine (VLAN / L2 tables) --------------------------- */
#define RTL8371C_TABLE_CMD_REG		0x39e0
#define RTL8371C_TABLE_ADDR_REG		0x39e2
#define RTL8371C_TABLE_L2_STATUS_REG	0x39e4
#define RTL8371C_TABLE_READ_DATA_REG	0x39e8
#define RTL8371C_TABLE_WRITE_DATA_REG	0x39fc
#define RTL8371C_TABLE_CMD_TYPE		GENMASK(2, 0)
#define RTL8371C_TABLE_CMD_OP		BIT(3)
#define RTL8371C_TABLE_CMD_METHOD	GENMASK(6, 4)
#define RTL8371C_TABLE_CMD_EXECUTE	BIT(7)
#define RTL8371C_TABLE_CMD_PORT		GENMASK(10, 8)
#define RTL8371C_TABLE_TYPE_VLAN	3
#define RTL8371C_TABLE_TYPE_L2		4
#define RTL8371C_TABLE_L2_STATUS_ADDRESS GENMASK(10, 0)
#define RTL8371C_TABLE_L2_STATUS_TYPE	BIT(11)
#define RTL8371C_TABLE_L2_STATUS_HIT	BIT(12)
#define RTL8371C_TABLE_POLL_RETRIES	100

/* --- L2 / FDB ----------------------------------------------------------- */
#define RTL8371C_L2_BYTE_LO		GENMASK(7, 0)
#define RTL8371C_L2_BYTE_HI		GENMASK(15, 8)
#define RTL8371C_L2_VID			GENMASK(11, 0)
#define RTL8371C_L2_IVL			BIT(13)
#define RTL8371C_L2_PORT_LO		GENMASK(15, 14)
#define RTL8371C_L2_PORT_HI		BIT(0)
#define RTL8371C_L2_AGE			GENMASK(3, 1)
#define RTL8371C_L2_MEMBER_LO		GENMASK(15, 14)
#define RTL8371C_L2_MEMBER_HI		GENMASK(5, 0)
#define RTL8371C_L2_STATIC		BIT(6)
#define RTL8371C_L2_FLUSH_CMD_REG	0x369e
#define RTL8371C_L2_FLUSH_MODE_REG	0x36a2
#define RTL8371C_L2_FLUSH_BUSY		GENMASK(15, 8)
#define RTL8371C_L2_FLUSH_RETRIES	100
#define RTL8371C_L2_LEARN_LIMIT_BASE	0x3674
#define RTL8371C_L2_LEARN_LIMIT_MASK	GENMASK(11, 0)
#define RTL8371C_L2_LEARN_LIMIT_MAX	2056
#define RTL8371C_L2_LUT_CONFIG_REG	0x3698
#define RTL8371C_L2_BCAM_DISABLE	BIT(6)
#define RTL8371C_L2_IPMC_HASH		BIT(4)
#define RTL8371C_L2_AGE_TIMER_REG	0x369c
#define RTL8371C_L2_AGE_TIME		300

/* --- VLAN / bridge / isolation ------------------------------------------ */
#define RTL8371C_VLAN_CTRL_REG		0x3080
#define RTL8371C_VLAN_FILTERING		BIT(0)
#define RTL8371C_VLAN_INGRESS_REG	0x3082
#define RTL8371C_VLAN_EGRESS_MODE_BASE	0x1fbe
#define RTL8371C_VLAN_EGRESS_MODE_STRIDE 0x80
#define RTL8371C_VLAN_EGRESS_MODE_MASK	GENMASK(1, 0)
#define RTL8371C_VLAN_EGRESS_ORIGINAL	0
#define RTL8371C_VLAN_EGRESS_KEEP_BASE	0x2ac2
#define RTL8371C_VLAN_EGRESS_TRANS_BASE	0x3140
#define RTL8371C_VLAN_EGRESS_PORT_MASK	GENMASK(7, 0)
#define RTL8371C_VLAN_PVID_BASE		0x3084
#define RTL8371C_VLAN_PVID_MASK		GENMASK(11, 0)
#define RTL8371C_VLAN_ACCEPT_REG	0x3094
#define RTL8371C_VLAN_ACCEPT_MASK	GENMASK(1, 0)
#define RTL8371C_VLAN_ACCEPT_ALL	0
#define RTL8371C_VLAN_ACCEPT_TAGGED_ONLY 1
#define RTL8371C_RMA_BPDU_REG		0x3150
#define RTL8371C_RMA_OPERATION_MASK	GENMASK(8, 7)
#define RTL8371C_RMA_TRAP		1
#define RTL8371C_IGMP_PORT_BASE		0x35a2
#define RTL8371C_IGMP_PORT_STRIDE	2
#define RTL8371C_IGMP_PORT_OP_MASK	GENMASK(9, 0)
#define RTL8371C_IGMP_PORT_TRAP		0x02aa
#define RTL8371C_IGMP_CTRL_REG		0x35a0
#define RTL8371C_IGMP_MLD_VLAN_LEAKY	BIT(14)
#define RTL8371C_IPMC_VLAN_LEAKY_REG	0x31b4
#define RTL8371C_ISOLATION_BASE		0x32d4
#define RTL8371C_STP_STATE_REG		0x35e0
#define RTL8371C_VALID_PHYSICAL_MASK	0xef

/* --- CPU port SDS / tag configuration ----------------------------------- */
#define RTL8371C_SDS_MODE_CTRL_REG	0x00b0
#define RTL8371C_SDS1_MODE_MASK		GENMASK(12, 8)
#define RTL8371C_SDS_MODE_DISABLE	0x1f
#define RTL8371C_SDS_MODE_HSGMII	0x12
#define RTL8371C_SDS_MISC_2_REG		0x01da
#define RTL8371C_SDS_USX_SUBMODE_MASK	GENMASK(11, 7)
#define RTL8371C_SDS_INDACS_CMD_REG	0x6600
#define RTL8371C_SDS_INDACS_ADDR_REG	0x6602
#define RTL8371C_SDS_INDACS_DATA_REG	0x6604
#define RTL8371C_SDS_INDACS_BUSY	BIT(8)
#define RTL8371C_SDS1_READ_CMD		0x0081
#define RTL8371C_SDS1_WRITE_CMD		0x00c1
#define RTL8371C_SDS_TIMEOUT		100
#define RTL8371C_SDS1_2500BX_NWAY_REG	0x0040
#define RTL8371C_SDS1_2500BX_NWAY	BIT(12)
#define RTL8371C_SDS1_HSGMII_NWAY_REG	0x0001
#define RTL8371C_SDS1_HSGMII_NWAY_MASK	GENMASK(11, 8)
#define RTL8371C_SDS1_TGR_NWAY_REG	0x03eb
#define RTL8371C_SDS1_TGR_NWAY		BIT(4)
#define RTL8371C_SDS1_USXGMII_NWAY_REG	0x00f1
#define RTL8371C_SDS1_USXGMII_NWAY_MASK GENMASK(3, 0)
#define RTL8371C_MAC_FORCE_VALUE	0x03af
#define RTL8371C_CPU_TAG_AWARE_REG	0x2642
#define RTL8371C_CPU_TAG_CTRL_REG	0x2644
#define RTL8371C_CPU_TAG_FORMAT_MASK	(BIT(10) | BIT(9) | BIT(6))
#define RTL8371C_CPU_TAG_ROUTE_MASK	GENMASK(5, 0)
#define RTL8371C_CPU_TAG_FIELDS_MASK	(RTL8371C_CPU_TAG_FORMAT_MASK | \
					 RTL8371C_CPU_TAG_ROUTE_MASK)
#define RTL8371C_CPU_TAG_ENABLE		BIT(0)
#define RTL8371C_CPU_TAG_INSERT_MASK	GENMASK(2, 1)
#define RTL8371C_CPU_TAG_INSERT_TRAPPED	1
#define RTL8371C_CPU_TAG_RX_64_BYTES	BIT(7)
#define RTL8371C_CPU_TAG_TRAP_MASK	GENMASK(5, 3)

/* --- Initialization patch machinery ------------------------------------- */
#define RTL8371C_TX_POLARITY_REG	0x06fc
#define RTL8371C_PATCH_STATE_REG	0xa46a
#define RTL8371C_PATCH_STATE_MASK	GENMASK(10, 8)
#define RTL8371C_PATCH_STATE_3		3
#define RTL8371C_PATCH_STATE_5		5
#define RTL8371C_PATCH_REQUEST_REG	0xb820
#define RTL8371C_PATCH_REQUEST_ENABLE	0x0010
#define RTL8371C_PATCH_READY_REG	0xb800
#define RTL8371C_PATCH_READY		BIT(6)
#define RTL8371C_PATCH_POLL_RETRIES	200

/* --- MIB counters ------------------------------------------------------- */
#define RTL8371C_MIB_DATA_BASE		0x04e0
#define RTL8371C_MIB_ADDR_REG		0x04e8
#define RTL8371C_MIB_CMD_REG		0x04ea
#define RTL8371C_MIB_BUSY		BIT(0)
#define RTL8371C_MIB_PORT_OFFSET	0x60
#define RTL8371C_MIB_TIMEOUT		100

#endif /* __RTL8371C_REGMAP_H__ */
