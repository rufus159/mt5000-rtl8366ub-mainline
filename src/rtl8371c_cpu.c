// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * RTL8371C (RTL8366UB) DSA driver — CPU port SDS / HSGMII and CPU tag.
 *
 * The CPU uplink (logical port 17, physical port 7) is configured through the
 * SDS indirect-access window; trapped control frames are tagged through the
 * CPU-tag control registers. The SDS window is a shared multi-step sequence,
 * so it is serialized with map_lock + map_nolock like every other indirect
 * access.
 */
#include <linux/bitfield.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/mutex.h>
#include <linux/phy.h>

#include "rtl8371c.h"
#include "rtl8371c_regmap.h"

struct rtl8371c_sds_patch {
	u16 addr;
	u16 val;
};

static const struct rtl8371c_sds_patch rtl8371c_sds1_hsgmii_patch[] = {
	{ 0x0530, 0x1e58 },
	{ 0x0521, 0x8023 },
};

static int rtl8371c_cpu_update_bits(struct rtl8371c_priv *priv, u16 reg,
				    u16 mask, u16 val)
{
	unsigned int data;
	int ret;

	mutex_lock(&priv->map_lock);
	ret = regmap_read(priv->map_nolock, reg, &data);
	if (ret)
		goto out;
	data &= ~mask;
	data |= val & mask;
	ret = regmap_write(priv->map_nolock, reg, data);
out:
	mutex_unlock(&priv->map_lock);
	return ret;
}

static int rtl8371c_sds1_set_mode(struct rtl8371c_priv *priv, u16 mode)
{
	return rtl8371c_cpu_update_bits(priv, RTL8371C_SDS_MODE_CTRL_REG,
					RTL8371C_SDS1_MODE_MASK,
					FIELD_PREP(RTL8371C_SDS1_MODE_MASK,
						   mode));
}

/* Caller holds map_lock. */
static int rtl8371c_sds_wait(struct rtl8371c_priv *priv)
{
	unsigned int val;
	unsigned int i;
	int ret;

	for (i = 0; i < RTL8371C_SDS_TIMEOUT; i++) {
		ret = regmap_read(priv->map_nolock, RTL8371C_SDS_INDACS_CMD_REG,
				  &val);
		if (ret)
			return ret;
		if (!(val & RTL8371C_SDS_INDACS_BUSY))
			return 0;
	}

	return -ETIMEDOUT;
}

static int rtl8371c_sds1_read(struct rtl8371c_priv *priv, u16 addr, u16 *val)
{
	unsigned int data;
	int ret;

	mutex_lock(&priv->map_lock);
	ret = rtl8371c_sds_wait(priv);
	if (ret)
		goto out;
	ret = regmap_write(priv->map_nolock, RTL8371C_SDS_INDACS_ADDR_REG,
			   addr);
	if (ret)
		goto out;
	ret = regmap_write(priv->map_nolock, RTL8371C_SDS_INDACS_CMD_REG,
			   RTL8371C_SDS1_READ_CMD);
	if (ret)
		goto out;
	ret = rtl8371c_sds_wait(priv);
	if (ret)
		goto out;
	ret = regmap_read(priv->map_nolock, RTL8371C_SDS_INDACS_DATA_REG,
			  &data);
	if (ret == 0)
		*val = data;
out:
	mutex_unlock(&priv->map_lock);
	return ret;
}

static int rtl8371c_sds1_write(struct rtl8371c_priv *priv, u16 addr, u16 val)
{
	int ret;

	mutex_lock(&priv->map_lock);
	ret = rtl8371c_sds_wait(priv);
	if (ret)
		goto out;
	ret = regmap_write(priv->map_nolock, RTL8371C_SDS_INDACS_DATA_REG,
			   val);
	if (ret)
		goto out;
	ret = regmap_write(priv->map_nolock, RTL8371C_SDS_INDACS_ADDR_REG,
			   addr);
	if (ret)
		goto out;
	ret = regmap_write(priv->map_nolock, RTL8371C_SDS_INDACS_CMD_REG,
			   RTL8371C_SDS1_WRITE_CMD);
	if (ret)
		goto out;
	ret = rtl8371c_sds_wait(priv);
out:
	mutex_unlock(&priv->map_lock);
	return ret;
}

static int rtl8371c_sds1_update_bits(struct rtl8371c_priv *priv, u16 addr,
				     u16 mask, u16 val)
{
	u16 data;
	int ret;

	ret = rtl8371c_sds1_read(priv, addr, &data);
	if (ret)
		return ret;

	data = (data & ~mask) | (val & mask);

	return rtl8371c_sds1_write(priv, addr, data);
}

static int rtl8371c_sds1_disable_nway(struct rtl8371c_priv *priv)
{
	static const struct {
		u16 reg;
		u16 mask;
	} nway_regs[] = {
		{ RTL8371C_SDS1_2500BX_NWAY_REG, RTL8371C_SDS1_2500BX_NWAY },
		{ RTL8371C_SDS1_HSGMII_NWAY_REG, RTL8371C_SDS1_HSGMII_NWAY_MASK },
		{ RTL8371C_SDS1_TGR_NWAY_REG, RTL8371C_SDS1_TGR_NWAY },
		{ RTL8371C_SDS1_USXGMII_NWAY_REG, RTL8371C_SDS1_USXGMII_NWAY_MASK },
	};
	int ret;
	int i;

	for (i = 0; i < ARRAY_SIZE(nway_regs); i++) {
		ret = rtl8371c_sds1_update_bits(priv, nway_regs[i].reg,
						nway_regs[i].mask, 0);
		if (ret)
			return ret;
	}

	return 0;
}

int rtl8371c_cpu_port_config(struct rtl8371c_priv *priv, int port,
			     phy_interface_t interface)
{
	const struct rtl8371c_port_info *info;
	int ret;
	int i;

	info = rtl8371c_get_port_info(port);
	if (!info || port != RTL8371C_CPU_LOGICAL_PORT ||
	    info->physical_port != RTL8371C_CPU_PHYSICAL_PORT ||
	    interface != PHY_INTERFACE_MODE_2500BASEX)
		return -EOPNOTSUPP;

	ret = rtl8371c_sds1_set_mode(priv, RTL8371C_SDS_MODE_DISABLE);
	if (ret)
		return ret;
	ret = rtl8371c_sds1_set_mode(priv, RTL8371C_SDS_MODE_HSGMII);
	if (ret)
		return ret;
	ret = rtl8371c_cpu_update_bits(priv, RTL8371C_SDS_MISC_2_REG,
				       RTL8371C_SDS_USX_SUBMODE_MASK, 0);
	if (ret)
		return ret;

	for (i = 0; i < ARRAY_SIZE(rtl8371c_sds1_hsgmii_patch); i++) {
		ret = rtl8371c_sds1_write(priv,
					  rtl8371c_sds1_hsgmii_patch[i].addr,
					  rtl8371c_sds1_hsgmii_patch[i].val);
		if (ret)
			return ret;
	}

	ret = rtl8371c_sds1_set_mode(priv, RTL8371C_SDS_MODE_DISABLE);
	if (ret)
		return ret;
	ret = rtl8371c_sds1_set_mode(priv, RTL8371C_SDS_MODE_HSGMII);
	if (ret)
		return ret;
	ret = rtl8371c_cpu_update_bits(priv, RTL8371C_SDS_MISC_2_REG,
				       RTL8371C_SDS_USX_SUBMODE_MASK, 0);
	if (ret)
		return ret;

	ret = regmap_write(priv->map,
			   RTL8371C_MAC_FORCE_BASE +
			   info->physical_port * RTL8371C_MAC_PORT_STRIDE,
			   RTL8371C_MAC_FORCE_VALUE);
	if (ret)
		return ret;

	return rtl8371c_sds1_disable_nway(priv);
}

int rtl8371c_cpu_tag_disable(struct rtl8371c_priv *priv, int port)
{
	const struct rtl8371c_port_info *info;
	int ret;

	info = rtl8371c_get_port_info(port);
	if (!info || port != RTL8371C_CPU_LOGICAL_PORT ||
	    info->physical_port != RTL8371C_CPU_PHYSICAL_PORT)
		return -EOPNOTSUPP;

	ret = regmap_write(priv->map, RTL8371C_CPU_TAG_AWARE_REG, 0);
	if (ret)
		return ret;

	return rtl8371c_cpu_update_bits(priv, RTL8371C_CPU_TAG_CTRL_REG,
					RTL8371C_CPU_TAG_ENABLE, 0);
}

int rtl8371c_cpu_tag_enable(struct rtl8371c_priv *priv, int port)
{
	const struct rtl8371c_port_info *info;
	unsigned int ctrl;
	int ret;

	info = rtl8371c_get_port_info(port);
	if (!info || port != RTL8371C_CPU_LOGICAL_PORT ||
	    info->physical_port != RTL8371C_CPU_PHYSICAL_PORT)
		return -EOPNOTSUPP;

	ret = regmap_write(priv->map, RTL8371C_CPU_TAG_AWARE_REG,
			   BIT(info->physical_port));
	if (ret)
		return ret;

	ret = regmap_read(priv->map, RTL8371C_CPU_TAG_CTRL_REG, &ctrl);
	if (ret)
		return ret;

	ctrl &= ~RTL8371C_CPU_TAG_FIELDS_MASK;
	/* Preserve the standard EtherType on normal data frames for PPE. */
	ctrl |= RTL8371C_CPU_TAG_ENABLE;
	ctrl |= FIELD_PREP(RTL8371C_CPU_TAG_INSERT_MASK,
			   RTL8371C_CPU_TAG_INSERT_TRAPPED);
	/* Short control frames can be padded to 64 bytes including the tag. */
	ctrl |= RTL8371C_CPU_TAG_RX_64_BYTES;
	ctrl |= FIELD_PREP(RTL8371C_CPU_TAG_TRAP_MASK, info->physical_port & 7);

	return regmap_write(priv->map, RTL8371C_CPU_TAG_CTRL_REG, ctrl);
}
