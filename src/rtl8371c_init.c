// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * RTL8371C (RTL8366UB) DSA driver — hardware initialization patch sequence.
 *
 * The internal PHYs and the SERDES front-end need a vendor-defined patch
 * sequence (AFE / Giga PHY / data-RAM / ALG / NCRP / 2.5G ALG) applied over
 * the OCP window before the switch operates. The register/value tables are
 * taken from the GL vendor SDK (see rtl8371c_regmap.h for provenance); the
 * access path is rewritten onto rtl8371c_ocp_read/write (unified map_lock).
 */
#include <linux/bitfield.h>
#include <linux/device.h>
#include <linux/errno.h>
#include <linux/kernel.h>

#include "rtl8371c.h"
#include "rtl8371c_regmap.h"

struct rtl8371c_init_patch {
	u16 reg;
	u16 val;
};

static const struct rtl8371c_init_patch rtl8371c_afe_patch[] = {
	{ 0xbcc2, 0x0001 },
};

static const struct rtl8371c_init_patch rtl8371c_giga_phy_patch[] = {
	{ 0xa436, 0x8048 }, { 0xa438, 0x1903 }, { 0xa436, 0x804e }, { 0xa438, 0x1903 },
	{ 0xa436, 0x8054 }, { 0xa438, 0x1903 }, { 0xa436, 0x805a }, { 0xa438, 0x1903 },
	{ 0xa436, 0x8060 }, { 0xa438, 0x1903 }, { 0xa436, 0x8066 }, { 0xa438, 0x1903 },
	{ 0xa436, 0x806c }, { 0xa438, 0x1903 },
};

static const struct rtl8371c_init_patch rtl8371c_dataram_patch[] = {
	{ 0xb88e, 0xc201 }, { 0xb890, 0x8e01 }, { 0xb88e, 0xc203 }, { 0xb890, 0x2001 },
	{ 0xb88e, 0xc205 }, { 0xb890, 0x5902 }, { 0xb88e, 0xc207 }, { 0xb890, 0x2802 },
	{ 0xb88e, 0xc209 }, { 0xb890, 0xd803 }, { 0xb88e, 0xc20b }, { 0xb890, 0xa504 },
	{ 0xb88e, 0xc20d }, { 0xb890, 0x1004 }, { 0xb88e, 0xc20f }, { 0xb890, 0xc005 },
	{ 0xb88e, 0xc211 }, { 0xb890, 0x7506 }, { 0xb88e, 0xc213 }, { 0xb890, 0x6f07 },
	{ 0xb88e, 0xc215 }, { 0xb890, 0x9208 }, { 0xb88e, 0xc217 }, { 0xb890, 0xe00a },
	{ 0xb88e, 0xc219 }, { 0xb890, 0x900c }, { 0xb88e, 0xc21b }, { 0xb890, 0x000d },
	{ 0xb88e, 0xc21d }, { 0xb890, 0xbe10 }, { 0xb88e, 0xc21f }, { 0xb890, 0x52f1 },
	{ 0xb88e, 0xc221 }, { 0xb890, 0xf1ef }, { 0xb88e, 0xc223 }, { 0xb890, 0xebea },
	{ 0xb88e, 0xc225 }, { 0xb890, 0xeae6 }, { 0xb88e, 0xc227 }, { 0xb890, 0xe3e2 },
	{ 0xb88e, 0xc229 }, { 0xb890, 0xe2df }, { 0xb88e, 0xc22b }, { 0xb890, 0xdddc },
	{ 0xb88e, 0xc22d }, { 0xb890, 0xd9d8 }, { 0xb88e, 0xc22f }, { 0xb890, 0xd800 },
	{ 0xb88e, 0xc23f }, { 0xb890, 0x0003 }, { 0xb88e, 0xc241 }, { 0xb890, 0x0304 },
	{ 0xb88e, 0xc243 }, { 0xb890, 0x0507 }, { 0xb88e, 0xc245 }, { 0xb890, 0x0b0c },
	{ 0xb88e, 0xc247 }, { 0xb890, 0x0e10 }, { 0xb88e, 0xc249 }, { 0xb890, 0x1213 },
	{ 0xb88e, 0xc24b }, { 0xb890, 0x1516 }, { 0xb88e, 0xc24d }, { 0xb890, 0x1717 },
	{ 0xb88e, 0xc24f }, { 0xb890, 0x180d }, { 0xb88e, 0xc25f }, { 0xb890, 0x0d0e },
	{ 0xb88e, 0xc261 }, { 0xb890, 0x0e10 }, { 0xb88e, 0xc263 }, { 0xb890, 0x1517 },
	{ 0xb88e, 0xc265 }, { 0xb890, 0x1820 }, { 0xb88e, 0xc267 }, { 0xb890, 0x232b },
	{ 0xb88e, 0xc269 }, { 0xb890, 0x3142 }, { 0xb88e, 0xc26b }, { 0xb890, 0x444f },
	{ 0xb88e, 0xc26d }, { 0xb890, 0x6d75 }, { 0xb88e, 0xc26f }, { 0xb890, 0x7517 },
	{ 0xb88e, 0xc271 }, { 0xb890, 0x1719 }, { 0xb88e, 0xc273 }, { 0xb890, 0x1a1d },
	{ 0xb88e, 0xc275 }, { 0xb890, 0x1f21 }, { 0xb88e, 0xc277 }, { 0xb890, 0x2223 },
	{ 0xb88e, 0xc279 }, { 0xb890, 0x2525 }, { 0xb88e, 0xc27b }, { 0xb890, 0x2526 },
	{ 0xb88e, 0xc27d }, { 0xb890, 0x2626 }, { 0xb88e, 0xc27f }, { 0xb890, 0x274a },
	{ 0xb88e, 0xc281 }, { 0xb890, 0x4a4d }, { 0xb88e, 0xc283 }, { 0xb890, 0x4d4f },
	{ 0xb88e, 0xc285 }, { 0xb890, 0x5254 }, { 0xb88e, 0xc287 }, { 0xb890, 0x5456 },
	{ 0xb88e, 0xc289 }, { 0xb890, 0x5655 }, { 0xb88e, 0xc28b }, { 0xb890, 0x5554 },
	{ 0xb88e, 0xc28d }, { 0xb890, 0x5454 }, { 0xb88e, 0xc28f }, { 0xb890, 0x54df },
	{ 0xb87c, 0x81f3 }, { 0xb87e, 0x1f8f },
};

static const struct rtl8371c_init_patch rtl8371c_alg_giga_patch[] = {
	{ 0xa436, 0x80a8 }, { 0xa438, 0xc5c1 }, { 0xa436, 0x80be }, { 0xa438, 0xc6be },
	{ 0xa436, 0x8090 }, { 0xa438, 0xb008 }, { 0xa436, 0x8092 }, { 0xa438, 0x049c },
	{ 0xa436, 0x8094 }, { 0xa438, 0xf81f },
};

static const struct rtl8371c_init_patch rtl8371c_ncrp_patch[] = {
	{ 0xa436, 0xa016 }, { 0xa438, 0x0000 }, { 0xa436, 0xa012 }, { 0xa438, 0x0ff8 },
	{ 0xa436, 0xa014 }, { 0xa438, 0x8a00 }, { 0xa438, 0x0a07 }, { 0xa438, 0x0000 },
	{ 0xa438, 0x0000 }, { 0xa438, 0x0000 }, { 0xa438, 0x0000 }, { 0xa438, 0x0000 },
	{ 0xa438, 0x0000 }, { 0xa436, 0xa152 }, { 0xa438, 0x1344 }, { 0xa436, 0xa154 },
	{ 0xa438, 0x0f51 }, { 0xa436, 0xa156 }, { 0xa438, 0x3fff }, { 0xa436, 0xa158 },
	{ 0xa438, 0x3fff }, { 0xa436, 0xa15a }, { 0xa438, 0x3fff }, { 0xa436, 0xa15c },
	{ 0xa438, 0x3fff }, { 0xa436, 0xa15e }, { 0xa438, 0x3fff }, { 0xa436, 0xa160 },
	{ 0xa438, 0x3fff }, { 0xa436, 0xa150 }, { 0xa438, 0x0003 },
};

static const struct rtl8371c_init_patch rtl8371c_alg_2p5g_patch[] = {
	{ 0xb87c, 0x84f8 },
	{ 0xb87e, 0x031e },
};

static int rtl8371c_init_apply(struct rtl8371c_priv *priv, int port,
			       const struct rtl8371c_init_patch *patch,
			       size_t count, const char *stage)
{
	size_t i;
	int ret;

	for (i = 0; i < count; i++) {
		ret = rtl8371c_ocp_write(priv, port, patch[i].reg, patch[i].val);
		if (ret)
			return dev_err_probe(priv->dev, ret,
					     "%s patch failed on port %d at entry %zu\n",
					     stage, port, i);
	}
	return 0;
}

static int rtl8371c_init_patch_request(struct rtl8371c_priv *priv, bool enable)
{
	int port;

	for (port = 0; port < RTL8371C_NUM_PORTS; port++) {
		u16 val;
		int ret;
		int i;

		if (enable) {
			ret = rtl8371c_ocp_read(priv, port,
						RTL8371C_PATCH_STATE_REG, &val);
			if (ret)
				return ret;
			val = FIELD_GET(RTL8371C_PATCH_STATE_MASK, val);
			if (val != RTL8371C_PATCH_STATE_3 &&
			    val != RTL8371C_PATCH_STATE_5)
				return dev_err_probe(priv->dev, -EIO,
						     "unexpected PHY patch state %u on port %d\n",
						     val, port);
		}

		ret = rtl8371c_ocp_write(priv, port, RTL8371C_PATCH_REQUEST_REG,
					 enable ?
					 RTL8371C_PATCH_REQUEST_ENABLE : 0);
		if (ret)
			return ret;
		if (!enable)
			continue;

		for (i = 0; i < RTL8371C_PATCH_POLL_RETRIES; i++) {
			ret = rtl8371c_ocp_read(priv, port,
						RTL8371C_PATCH_READY_REG, &val);
			if (ret)
				return ret;
			if (val & RTL8371C_PATCH_READY)
				break;
		}
		if (i == RTL8371C_PATCH_POLL_RETRIES)
			return dev_err_probe(priv->dev, -ETIMEDOUT,
					     "PHY patch request timed out on port %d\n",
					     port);
	}
	return 0;
}

static int rtl8371c_init_selected_patch(struct rtl8371c_priv *priv,
					bool want_2p5g,
					const struct rtl8371c_init_patch *patch,
					size_t count, const char *stage)
{
	int port;

	for (port = 0; port < RTL8371C_NUM_PORTS; port++) {
		const struct rtl8371c_port_info *info;
		int ret;

		info = rtl8371c_get_port_info(port);
		if (!info || info->supports_2p5g != want_2p5g)
			continue;
		ret = rtl8371c_init_apply(priv, port, patch, count, stage);
		if (ret)
			return ret;
	}
	return 0;
}

static int rtl8371c_init_dataram(struct rtl8371c_priv *priv)
{
	int port;

	for (port = 0; port < RTL8371C_NUM_PORTS; port++) {
		const struct rtl8371c_port_info *info;
		u16 val;
		int ret;

		info = rtl8371c_get_port_info(port);
		if (!info || !info->supports_2p5g)
			continue;

		ret = rtl8371c_ocp_read(priv, port, 0xb820, &val);
		if (ret)
			return ret;
		ret = rtl8371c_ocp_write(priv, port, 0xb820, val & ~BIT(7));
		if (ret)
			return ret;
		ret = rtl8371c_ocp_read(priv, port, 0xb896, &val);
		if (ret)
			return ret;
		ret = rtl8371c_ocp_write(priv, port, 0xb896, val & ~BIT(0));
		if (ret)
			return ret;
		ret = rtl8371c_ocp_read(priv, port, 0xb892, &val);
		if (ret)
			return ret;
		ret = rtl8371c_ocp_write(priv, port, 0xb892,
					 val & ~GENMASK(15, 8));
		if (ret)
			return ret;
		ret = rtl8371c_init_apply(priv, port, rtl8371c_dataram_patch,
					  ARRAY_SIZE(rtl8371c_dataram_patch),
					  "data RAM");
		if (ret)
			return ret;
	}
	return 0;
}

static int rtl8371c_init_alg_giga(struct rtl8371c_priv *priv)
{
	int port;

	for (port = 0; port < RTL8371C_NUM_PORTS; port++) {
		const struct rtl8371c_port_info *info;
		u16 val;
		int ret;

		info = rtl8371c_get_port_info(port);
		if (!info || info->supports_2p5g)
			continue;
		ret = rtl8371c_ocp_read(priv, port, 0xa87e, &val);
		if (ret)
			return ret;
		val = (val & ~GENMASK(12, 8)) | FIELD_PREP(GENMASK(12, 8), 0x10);
		ret = rtl8371c_ocp_write(priv, port, 0xa87e, val);
		if (ret)
			return ret;
		ret = rtl8371c_init_apply(priv, port, rtl8371c_alg_giga_patch,
					  ARRAY_SIZE(rtl8371c_alg_giga_patch),
					  "ALG Giga");
		if (ret)
			return ret;
	}
	return 0;
}

static int rtl8371c_init_ncrp(struct rtl8371c_priv *priv)
{
	int port;

	for (port = 0; port < RTL8371C_NUM_PORTS; port++) {
		const struct rtl8371c_port_info *info;
		u16 val;
		int ret;

		info = rtl8371c_get_port_info(port);
		if (!info || !info->supports_2p5g)
			continue;
		ret = rtl8371c_ocp_read(priv, port, 0xb820, &val);
		if (ret)
			return ret;
		ret = rtl8371c_ocp_write(priv, port, 0xb820, val | BIT(7));
		if (ret)
			return ret;
		ret = rtl8371c_init_apply(priv, port, rtl8371c_ncrp_patch,
					  ARRAY_SIZE(rtl8371c_ncrp_patch),
					  "NCRP");
		if (ret)
			return ret;
		ret = rtl8371c_ocp_read(priv, port, 0xb820, &val);
		if (ret)
			return ret;
		ret = rtl8371c_ocp_write(priv, port, 0xb820, val & ~BIT(7));
		if (ret)
			return ret;
	}
	return 0;
}

int rtl8371c_hw_init(struct rtl8371c_priv *priv)
{
	int ret;

	ret = rtl8371c_init_patch_request(priv, true);
	if (ret)
		return ret;
	ret = regmap_write(priv->map, RTL8371C_TX_POLARITY_REG, 0x00a5);
	if (ret)
		return dev_err_probe(priv->dev, ret, "top patch failed\n");
	ret = rtl8371c_init_selected_patch(priv, true, rtl8371c_afe_patch,
					   ARRAY_SIZE(rtl8371c_afe_patch),
					   "AFE");
	if (ret)
		return ret;
	ret = rtl8371c_init_selected_patch(priv, false,
					   rtl8371c_giga_phy_patch,
					   ARRAY_SIZE(rtl8371c_giga_phy_patch),
					   "Giga PHY");
	if (ret)
		return ret;
	ret = rtl8371c_init_dataram(priv);
	if (ret)
		return ret;
	ret = rtl8371c_init_alg_giga(priv);
	if (ret)
		return ret;
	ret = rtl8371c_init_ncrp(priv);
	if (ret)
		return ret;
	ret = rtl8371c_init_selected_patch(priv, true,
					   rtl8371c_alg_2p5g_patch,
					   ARRAY_SIZE(rtl8371c_alg_2p5g_patch),
					   "ALG 2.5G");
	if (ret)
		return ret;
	return rtl8371c_init_patch_request(priv, false);
}
