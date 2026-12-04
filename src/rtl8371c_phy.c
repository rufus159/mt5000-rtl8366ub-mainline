// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * RTL8371C (RTL8366UB) DSA driver — PHY (INDACC/OCP) access and MAC config.
 *
 * The internal PHYs are reached through the INDACC indirect window. The
 * critical property here is that an OCP access is a *sequence* (prepare ->
 * issue command -> poll busy -> read data), and the window is shared, so the
 * whole sequence must be serialized. We hold map_lock across the sequence and
 * use map_nolock inside, which is the same "unified lock + nolock twin"
 * design as mainline rtl83xx (rtl83xx_lock / map_nolock). This is the
 * root-cause fix the vendor SDK path needed: its four independent mutexes let
 * MIB/L2/CPU sequences interleave with the OCP sequence and corrupt the
 * shared window (the "P0 fake link-down" bug).
 */
#include <linux/bitfield.h>
#include <linux/errno.h>
#include <linux/of.h>
#include <linux/phy.h>

#include <net/dsa.h>

#include "rtl8371c.h"
#include "rtl8371c_regmap.h"

static int rtl8371c_ocp_prepare(struct rtl8371c_priv *priv, int port, u16 addr)
{
	const struct rtl8371c_port_info *info;
	unsigned int val;
	int ret;

	info = rtl8371c_get_port_info(port);
	if (!info || info->type != RTL8371C_PORT_UTP || addr & 1)
		return -EINVAL;

	ret = regmap_read(priv->map_nolock, RTL8371C_OCP_MSB_REG, &val);
	if (ret)
		return ret;

	val &= ~RTL8371C_OCP_MSB_MASK;
	val |= FIELD_PREP(RTL8371C_OCP_MSB_MASK, addr >> 10);
	ret = regmap_write(priv->map_nolock, RTL8371C_OCP_MSB_REG, val);
	if (ret)
		return ret;

	val = RTL8371C_INDACC_PHY | ((addr >> 6 & 0xf) << 8) |
	      (info->physical_port << 5) | (addr >> 1 & 0x1f);

	return regmap_write(priv->map_nolock, RTL8371C_INDACC_ADDR_REG, val);
}

static int rtl8371c_ocp_wait(struct rtl8371c_priv *priv)
{
	unsigned int val;
	int ret, i;

	for (i = 0; i < RTL8371C_INDACC_TIMEOUT; i++) {
		ret = regmap_read(priv->map_nolock, RTL8371C_INDACC_STATUS_REG,
				  &val);
		if (ret)
			return ret;
		if (!(val & RTL8371C_INDACC_BUSY))
			return 0;
	}

	return -ETIMEDOUT;
}

int rtl8371c_ocp_read(struct rtl8371c_priv *priv, int port, u16 addr,
		      u16 *val)
{
	unsigned int data;
	int ret;

	if (!val)
		return -EINVAL;

	mutex_lock(&priv->map_lock);

	ret = rtl8371c_ocp_prepare(priv, port, addr);
	if (ret)
		goto out;

	ret = regmap_write(priv->map_nolock, RTL8371C_INDACC_CTRL_REG,
			   RTL8371C_INDACC_CMD);
	if (ret)
		goto out;

	ret = rtl8371c_ocp_wait(priv);
	if (ret)
		goto out;

	ret = regmap_read(priv->map_nolock, RTL8371C_INDACC_RDATA_REG, &data);
	if (ret == 0)
		*val = data;

out:
	mutex_unlock(&priv->map_lock);
	return ret;
}

int rtl8371c_ocp_write(struct rtl8371c_priv *priv, int port, u16 addr,
		       u16 val)
{
	int ret;

	mutex_lock(&priv->map_lock);

	ret = rtl8371c_ocp_prepare(priv, port, addr);
	if (ret)
		goto out;

	ret = regmap_write(priv->map_nolock, RTL8371C_INDACC_WDATA_REG, val);
	if (ret)
		goto out;

	ret = regmap_write(priv->map_nolock, RTL8371C_INDACC_CTRL_REG,
			   RTL8371C_INDACC_WRITE | RTL8371C_INDACC_CMD);
	if (ret)
		goto out;

	ret = rtl8371c_ocp_wait(priv);

out:
	mutex_unlock(&priv->map_lock);
	return ret;
}

int rtl8371c_phy_read(struct rtl8371c_priv *priv, int port, int reg, u16 *val)
{
	if (reg < 0 || reg > 0x1f)
		return -EINVAL;

	return rtl8371c_ocp_read(priv, port, RTL8371C_PHY_REG_BASE + reg * 2,
				 val);
}

int rtl8371c_phy_write(struct rtl8371c_priv *priv, int port, int reg, u16 val)
{
	if (reg < 0 || reg > 0x1f)
		return -EINVAL;

	return rtl8371c_ocp_write(priv, port, RTL8371C_PHY_REG_BASE + reg * 2,
				  val);
}

int rtl8371c_port_set_enabled(struct rtl8371c_priv *priv, int port,
			      bool enabled)
{
	return rtl8371c_ocp_write(priv, port, RTL8371C_PHY_ENABLE_REG,
				  enabled ? RTL8371C_PHY_ENABLED :
					    RTL8371C_PHY_DISABLED);
}

int rtl8371c_port_set_mac(struct rtl8371c_priv *priv, int port, int speed,
			  int duplex, bool link, bool tx_pause, bool rx_pause)
{
	const struct rtl8371c_port_info *info;
	unsigned int val;
	u16 reg;
	int hw_speed;
	int ret;

	info = rtl8371c_get_port_info(port);
	if (!info || info->type != RTL8371C_PORT_UTP)
		return -EINVAL;

	switch (speed) {
	case SPEED_10:
		hw_speed = 0;
		break;
	case SPEED_100:
		hw_speed = 1;
		break;
	case SPEED_1000:
		hw_speed = 2;
		break;
	case SPEED_2500:
		if (!info->supports_2p5g)
			return -EINVAL;
		hw_speed = 5;
		break;
	default:
		if (link)
			return -EINVAL;
		hw_speed = 0;
		break;
	}

	reg = RTL8371C_MAC_FORCE_BASE +
	      info->physical_port * RTL8371C_MAC_PORT_STRIDE;
	ret = regmap_read(priv->map, reg, &val);
	if (ret)
		return ret;

	val &= ~RTL8371C_MAC_FORCE_MASK;
	val |= FIELD_PREP(RTL8371C_MAC_SPEED_MASK, hw_speed);
	if (duplex == DUPLEX_FULL)
		val |= RTL8371C_MAC_DUPLEX;
	if (link)
		val |= RTL8371C_MAC_LINK;
	if (tx_pause)
		val |= RTL8371C_MAC_FORCE_TX_PAUSE;
	if (rx_pause)
		val |= RTL8371C_MAC_FORCE_RX_PAUSE;

	return regmap_write(priv->map, reg, val);
}

int rtl8371c_port_get_mac_pause(struct rtl8371c_priv *priv, int port,
				bool *tx_pause, bool *rx_pause)
{
	const struct rtl8371c_port_info *info;
	unsigned int val;
	int ret;

	if (!tx_pause || !rx_pause)
		return -EINVAL;

	info = rtl8371c_get_port_info(port);
	if (!info || info->type != RTL8371C_PORT_UTP)
		return -EINVAL;

	ret = regmap_read(priv->map,
			  RTL8371C_MAC_STATUS_BASE +
			  info->physical_port * RTL8371C_MAC_PORT_STRIDE,
			  &val);
	if (ret)
		return ret;

	*tx_pause = !!(val & RTL8371C_MAC_STATUS_TX_PAUSE);
	*rx_pause = !!(val & RTL8371C_MAC_STATUS_RX_PAUSE);

	return 0;
}

/*
 * Internal PHY driver. The internal PHYs are not standard C22/C45 devices on
 * an external MDIO bus; they are reached through the switch's INDACC window.
 * We therefore register a private phy_driver whose match is "on the
 * RTL8371C's own MDIO bus", and implement read_status by reading the PHY
 * link-resolution register 0xa434.
 *
 * Note on the "P0 fake link-down" bug: the vendor SDK read the same register
 * with a single read and had no debounce, which was fine in isolation — the
 * real bug was that other register sequences (MIB/L2/CPU) could interleave
 * with the OCP sequence and corrupt the shared window. Our ocp_read/ocp_write
 * already hold map_lock across the whole sequence, so the single 0xa434 read
 * here is safe; no debounce workaround is needed.
 */
static struct rtl8371c_priv *rtl8371c_phy_priv(struct phy_device *phydev)
{
	return dev_get_drvdata(phydev->mdio.bus->parent);
}

static int rtl8371c_phy_match(struct phy_device *phydev,
			      const struct phy_driver *phydrv)
{
	struct device *parent = phydev->mdio.bus->parent;

	return phydev->mdio.addr < RTL8371C_NUM_PORTS && parent->of_node &&
	       of_device_is_compatible(parent->of_node, "realtek,rtl8366ub");
}

static int rtl8371c_phy_get_features(struct phy_device *phydev)
{
	const struct rtl8371c_port_info *info;

	linkmode_zero(phydev->supported);
	linkmode_set_bit(ETHTOOL_LINK_MODE_TP_BIT, phydev->supported);
	linkmode_set_bit(ETHTOOL_LINK_MODE_MII_BIT, phydev->supported);
	linkmode_set_bit(ETHTOOL_LINK_MODE_Autoneg_BIT, phydev->supported);
	linkmode_set_bit(ETHTOOL_LINK_MODE_Pause_BIT, phydev->supported);
	linkmode_set_bit(ETHTOOL_LINK_MODE_Asym_Pause_BIT, phydev->supported);
	linkmode_set_bit(ETHTOOL_LINK_MODE_10baseT_Half_BIT, phydev->supported);
	linkmode_set_bit(ETHTOOL_LINK_MODE_10baseT_Full_BIT, phydev->supported);
	linkmode_set_bit(ETHTOOL_LINK_MODE_100baseT_Half_BIT, phydev->supported);
	linkmode_set_bit(ETHTOOL_LINK_MODE_100baseT_Full_BIT, phydev->supported);
	linkmode_set_bit(ETHTOOL_LINK_MODE_1000baseT_Full_BIT, phydev->supported);

	info = rtl8371c_get_port_info(phydev->mdio.addr);
	if (info && info->supports_2p5g)
		linkmode_set_bit(ETHTOOL_LINK_MODE_2500baseT_Full_BIT,
				 phydev->supported);

	return 0;
}

static int rtl8371c_phy_config_aneg(struct phy_device *phydev)
{
	struct rtl8371c_priv *priv = rtl8371c_phy_priv(phydev);
	u16 adv, ctrl1000, ctrl, adv2p5g;
	int ret;

	if (!priv)
		return -ENODEV;

	if (phydev->autoneg == AUTONEG_ENABLE) {
		adv = linkmode_adv_to_mii_adv_t(phydev->advertising);
		ctrl1000 = linkmode_adv_to_mii_ctrl1000_t(phydev->advertising);

		ret = rtl8371c_phy_read(priv, phydev->mdio.addr, MII_ADVERTISE,
					&ctrl);
		if (ret)
			return ret;
		adv = (ctrl & ~(ADVERTISE_ALL | ADVERTISE_PAUSE_CAP |
				ADVERTISE_PAUSE_ASYM)) |
		      (adv & (ADVERTISE_ALL | ADVERTISE_PAUSE_CAP |
			      ADVERTISE_PAUSE_ASYM));
		ret = rtl8371c_phy_write(priv, phydev->mdio.addr, MII_ADVERTISE,
					 adv);
		if (ret)
			return ret;

		ret = rtl8371c_phy_read(priv, phydev->mdio.addr, MII_CTRL1000,
					&ctrl);
		if (ret)
			return ret;
		ctrl = (ctrl & ~ADVERTISE_1000FULL) |
		       (ctrl1000 & ADVERTISE_1000FULL);
		ret = rtl8371c_phy_write(priv, phydev->mdio.addr, MII_CTRL1000,
					 ctrl);
		if (ret)
			return ret;

		ret = rtl8371c_ocp_read(priv, phydev->mdio.addr,
					RTL8371C_PHY_2P5G_ADV_REG, &adv2p5g);
		if (ret)
			return ret;
		if (linkmode_test_bit(ETHTOOL_LINK_MODE_2500baseT_Full_BIT,
				      phydev->advertising))
			adv2p5g |= RTL8371C_PHY_2P5G_ADV;
		else
			adv2p5g &= ~RTL8371C_PHY_2P5G_ADV;
		ret = rtl8371c_ocp_write(priv, phydev->mdio.addr,
					 RTL8371C_PHY_2P5G_ADV_REG, adv2p5g);
		if (ret)
			return ret;

		ret = rtl8371c_phy_read(priv, phydev->mdio.addr, MII_BMCR, &ctrl);
		if (ret)
			return ret;
		ctrl &= ~(BMCR_SPEED1000 | BMCR_SPEED100 | BMCR_FULLDPLX);
		ctrl |= BMCR_ANENABLE | BMCR_ANRESTART;

		return rtl8371c_phy_write(priv, phydev->mdio.addr, MII_BMCR,
					  ctrl);
	}

	if (phydev->speed != SPEED_10 && phydev->speed != SPEED_100)
		return -EINVAL;
	if (phydev->duplex != DUPLEX_HALF && phydev->duplex != DUPLEX_FULL)
		return -EINVAL;

	ctrl = phydev->speed == SPEED_100 ? BMCR_SPEED100 : 0;
	if (phydev->duplex == DUPLEX_FULL)
		ctrl |= BMCR_FULLDPLX;

	ret = rtl8371c_phy_write(priv, phydev->mdio.addr, MII_BMCR,
				 ctrl | BMCR_PDOWN);
	if (ret)
		return ret;

	return rtl8371c_phy_write(priv, phydev->mdio.addr, MII_BMCR, ctrl);
}

static int rtl8371c_phy_read_status(struct phy_device *phydev)
{
	struct rtl8371c_priv *priv = rtl8371c_phy_priv(phydev);
	bool tx_pause, rx_pause;
	bool was_link = phydev->link;
	int was_speed = phydev->speed;
	u16 resolved, bmsr, lpa;
	int ret;

	if (!priv)
		return -ENODEV;

	ret = rtl8371c_ocp_read(priv, phydev->mdio.addr,
				RTL8371C_PHY_RESOLVED_REG, &resolved);
	if (ret) {
		dev_warn(&phydev->mdio.dev,
			 "read_status: OCP read addr=%d failed (%d)\n",
			 phydev->mdio.addr, ret);
		return ret;
	}

	dev_dbg(&phydev->mdio.dev, "read_status addr=%d resolved=0x%04x\n",
		phydev->mdio.addr, resolved);

	phydev->link = !!(resolved & BIT(2));
	if (was_link != phydev->link)
		dev_info(&phydev->mdio.dev, "link %d->%d (resolved=0x%04x)\n",
			 was_link, phydev->link, resolved);
	if (!phydev->link) {
		phydev->speed = SPEED_UNKNOWN;
		phydev->duplex = DUPLEX_UNKNOWN;
		phydev->pause = 0;
		phydev->asym_pause = 0;
		phydev->autoneg_complete = 0;
		linkmode_zero(phydev->lp_advertising);
		return 0;
	}

	if (!(resolved & BIT(10)) && (resolved & BIT(9)) &&
	    !(resolved & BIT(5)) && (resolved & BIT(4)))
		phydev->speed = SPEED_2500;
	else if (!(resolved & BIT(10)) && !(resolved & BIT(9)) &&
		 (resolved & BIT(5)) && !(resolved & BIT(4)))
		phydev->speed = SPEED_1000;
	else if (!(resolved & BIT(10)) && !(resolved & BIT(9)) &&
		 !(resolved & BIT(5)) && (resolved & BIT(4)))
		phydev->speed = SPEED_100;
	else if (!(resolved & BIT(10)) && !(resolved & BIT(9)) &&
		 !(resolved & BIT(5)) && !(resolved & BIT(4)))
		phydev->speed = SPEED_10;
	else
		phydev->speed = SPEED_UNKNOWN;

	phydev->duplex = resolved & BIT(3) ? DUPLEX_FULL : DUPLEX_HALF;
	phydev->pause = 0;
	phydev->asym_pause = 0;
	linkmode_zero(phydev->lp_advertising);

	if (phydev->autoneg == AUTONEG_ENABLE) {
		ret = rtl8371c_phy_read(priv, phydev->mdio.addr, MII_BMSR,
					&bmsr);
		if (ret)
			return ret;
		phydev->autoneg_complete = !!(bmsr & BMSR_ANEGCOMPLETE);

		ret = rtl8371c_phy_read(priv, phydev->mdio.addr, MII_LPA, &lpa);
		if (ret)
			return ret;
		mii_lpa_to_linkmode_lpa_t(phydev->lp_advertising, lpa);
	} else {
		phydev->autoneg_complete = 0;
	}

	ret = rtl8371c_port_get_mac_pause(priv, phydev->mdio.addr, &tx_pause,
					  &rx_pause);
	if (!ret) {
		linkmode_mod_bit(ETHTOOL_LINK_MODE_Pause_BIT,
				 phydev->lp_advertising, tx_pause);
		linkmode_mod_bit(ETHTOOL_LINK_MODE_Asym_Pause_BIT,
				 phydev->lp_advertising, tx_pause != rx_pause);
	}
	if (phydev->autoneg == AUTONEG_ENABLE)
		phy_resolve_aneg_pause(phydev);

	if (was_speed != phydev->speed)
		dev_info(&phydev->mdio.dev, "speed %d->%d (resolved=0x%04x)\n",
			 was_speed, phydev->speed, resolved);

	return 0;
}

static struct phy_driver rtl8371c_phy_driver = {
	.phy_id = 0,
	.phy_id_mask = 0,
	.name = "Realtek RTL8371C internal PHY",
	.match_phy_device = rtl8371c_phy_match,
	.get_features = rtl8371c_phy_get_features,
	.config_aneg = rtl8371c_phy_config_aneg,
	.read_status = rtl8371c_phy_read_status,
};

int rtl8371c_phy_driver_register(void)
{
	return phy_drivers_register(&rtl8371c_phy_driver, 1, THIS_MODULE);
}

void rtl8371c_phy_driver_unregister(void)
{
	phy_drivers_unregister(&rtl8371c_phy_driver, 1);
}
