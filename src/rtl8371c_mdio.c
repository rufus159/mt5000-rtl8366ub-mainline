// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * RTL8371C (RTL8366UB) DSA driver — MDIO transport, regmap and bring-up.
 *
 * From-scratch, mainline-aligned rewrite. The transport shape (regmap with a
 * single map_lock serializing the indirect-access window) follows the kernel
 * rtl83xx / rtl8365mb drivers and kubrickfr's RTL8372N rewrite; the register
 * offsets and command encodings come from the GL vendor SDK
 * (see rtl8371c_regmap.h).
 *
 * Stage 0 scope: prove the 16-bit indirect window can read the chip ID.
 * DSA registration and port enumeration land in stage 1.
 */
#include <linux/device.h>
#include <linux/errno.h>
#include <linux/gpio/consumer.h>
#include <linux/kernel.h>
#include <linux/mdio.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/phy.h>
#include <linux/regmap.h>
#include <linux/slab.h>

#include <net/dsa.h>

#include "rtl8371c.h"
#include "rtl8371c_regmap.h"

/*
 * The 16-bit indirect-access window. The vendor SDK has no completion poll:
 * it stages the address, issues the command, then reads/writes the data
 * register directly. We keep that behaviour for now; a BUSY poll (if the
 * chip exposes one) is a candidate hardening for a later stage.
 */
static int rtl8371c_mdio_read(void *ctx, u32 reg, u32 *val)
{
	struct rtl8371c_priv *priv = ctx;
	struct mii_bus *bus = priv->bus;
	int ret;

	mutex_lock_nested(&bus->mdio_lock, MDIO_MUTEX_NESTED);
	ret = bus->write(bus, priv->mdio_addr, RTL8371C_MDIO_CTRL0_REG,
			 RTL8371C_MDIO_ADDR_OP);
	if (ret < 0)
		goto out;
	ret = bus->write(bus, priv->mdio_addr, RTL8371C_MDIO_ADDRESS_REG,
			 (u16)reg);
	if (ret < 0)
		goto out;
	ret = bus->write(bus, priv->mdio_addr, RTL8371C_MDIO_CTRL1_REG,
			 RTL8371C_MDIO_READ_OP);
	if (ret < 0)
		goto out;
	ret = bus->read(bus, priv->mdio_addr, RTL8371C_MDIO_DATA_READ_REG);
	if (ret >= 0) {
		*val = (u16)ret;
		ret = 0;
	}
out:
	mutex_unlock(&bus->mdio_lock);
	return ret;
}

static int rtl8371c_mdio_write(void *ctx, u32 reg, u32 val)
{
	struct rtl8371c_priv *priv = ctx;
	struct mii_bus *bus = priv->bus;
	int ret;

	mutex_lock_nested(&bus->mdio_lock, MDIO_MUTEX_NESTED);
	ret = bus->write(bus, priv->mdio_addr, RTL8371C_MDIO_CTRL0_REG,
			 RTL8371C_MDIO_ADDR_OP);
	if (ret < 0)
		goto out;
	ret = bus->write(bus, priv->mdio_addr, RTL8371C_MDIO_ADDRESS_REG,
			 (u16)reg);
	if (ret < 0)
		goto out;
	ret = bus->write(bus, priv->mdio_addr, RTL8371C_MDIO_DATA_WRITE_REG,
			 (u16)val);
	if (ret < 0)
		goto out;
	ret = bus->write(bus, priv->mdio_addr, RTL8371C_MDIO_CTRL1_REG,
			 RTL8371C_MDIO_WRITE_OP);
out:
	mutex_unlock(&bus->mdio_lock);
	return ret < 0 ? ret : 0;
}

/*
 * The regmap lock. Every regmap access takes map_lock first, so the whole
 * "stage address -> command -> read/write data" sequence over the shared
 * indirect window is serialized. This is the root-cause fix the vendor SDK
 * path needed (its four independent mutexes let MIB/L2/CPU sequences interleave
 * with PHY OCP transactions and corrupt the window).
 */
static void rtl8371c_mdio_lock(void *ctx)
{
	struct rtl8371c_priv *priv = ctx;

	mutex_lock(&priv->map_lock);
}

static void rtl8371c_mdio_unlock(void *ctx)
{
	struct rtl8371c_priv *priv = ctx;

	mutex_unlock(&priv->map_lock);
}

/* Called from dsa setup after the reset GPIO has cycled the chip; the chip
 * ID is only reliable once the reset has completed.
 */
int rtl8371c_detect(struct rtl8371c_priv *priv)
{
	unsigned int chip_id, chip_name;
	u32 char1, char2;
	int ret;

	ret = regmap_read(priv->map, RTL8371C_REG_CHIP_ID, &chip_id);
	if (ret)
		return ret;

	ret = regmap_read(priv->map, RTL8371C_REG_CHIP_NAME, &chip_name);
	if (ret)
		return ret;

	char1 = (chip_name >> RTL8371C_CHIP_NAME_CHAR1_SHIFT) &
		RTL8371C_CHIP_NAME_CHAR_MASK;
	char2 = (chip_name >> RTL8371C_CHIP_NAME_CHAR2_SHIFT) &
		RTL8371C_CHIP_NAME_CHAR_MASK;

	if (chip_id != RTL8371C_CHIP_ID ||
	    char1 != RTL8371C_CHIP_CHAR('U') ||
	    char2 != RTL8371C_CHIP_CHAR('B')) {
		dev_err(priv->dev,
			"unsupported switch id=0x%04x name=0x%04x\n",
			chip_id, chip_name);
		return -ENODEV;
	}

	priv->id = chip_id;
	dev_info(priv->dev, "found RTL8371C switch (id 0x%04x)\n", chip_id);
	return 0;
}

static int rtl8371c_mdio_probe(struct mdio_device *mdiodev)
{
	struct device *dev = &mdiodev->dev;
	struct rtl8371c_priv *priv;
	struct regmap_config config = {
		.reg_bits = 16,
		.val_bits = 16,
		.reg_stride = 2,
		.max_register = 0xffff,
		.reg_read = rtl8371c_mdio_read,
		.reg_write = rtl8371c_mdio_write,
		.cache_type = REGCACHE_NONE,
		.lock = rtl8371c_mdio_lock,
		.unlock = rtl8371c_mdio_unlock,
	};
	int ret;

	priv = devm_kzalloc(dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->dev = dev;
	priv->bus = mdiodev->bus;
	priv->mdio_addr = mdiodev->addr;
	mutex_init(&priv->map_lock);
	mutex_init(&priv->config_mutex);

	config.lock_arg = priv;
	priv->map = devm_regmap_init(dev, NULL, priv, &config);
	if (IS_ERR(priv->map)) {
		ret = PTR_ERR(priv->map);
		dev_err(dev, "regmap init failed: %d\n", ret);
		return ret;
	}

	/* A locking-disabled twin for sequences that already hold map_lock
	 * (the OCP prepare -> cmd -> wait -> read sequence in rtl8371c_phy.c).
	 * Using it avoids re-taking map_lock and deadlocking.
	 */
	config.disable_locking = true;
	priv->map_nolock = devm_regmap_init(dev, NULL, priv, &config);
	if (IS_ERR(priv->map_nolock)) {
		ret = PTR_ERR(priv->map_nolock);
		dev_err(dev, "regmap init (nolock) failed: %d\n", ret);
		return ret;
	}

	priv->reset = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(priv->reset))
		return dev_err_probe(dev, PTR_ERR(priv->reset),
				     "failed to get reset GPIO\n");

	dev_set_drvdata(dev, priv);

	ret = rtl8371c_dsa_register(priv);
	if (ret) {
		dev_err(dev, "DSA register failed: %d\n", ret);
		return ret;
	}

	dev_info(dev, "RTL8371C probe succeeded (num_ports=%d)\n",
		 priv->num_ports);
	return 0;
}

static void rtl8371c_mdio_remove(struct mdio_device *mdiodev)
{
	struct rtl8371c_priv *priv = dev_get_drvdata(&mdiodev->dev);

	if (priv && priv->ds)
		dsa_unregister_switch(priv->ds);
}

static const struct of_device_id rtl8371c_mdio_of_match[] = {
	{ .compatible = "realtek,rtl8366ub" },
	{ }
};
MODULE_DEVICE_TABLE(of, rtl8371c_mdio_of_match);

static struct mdio_driver rtl8371c_mdio_driver = {
	.mdiodrv.driver = {
		.name = "rtl8371c-mdio",
		.of_match_table = rtl8371c_mdio_of_match,
	},
	.probe = rtl8371c_mdio_probe,
	.remove = rtl8371c_mdio_remove,
};

/*
 * Register the private internal-PHY driver before the MDIO driver: when DSA
 * enumerates the internal PHYs during switch registration, the phy_driver
 * must already be present for match_phy_device to bind them.
 */
static int __init rtl8371c_module_init(void)
{
	int ret;

	ret = rtl8371c_phy_driver_register();
	if (ret)
		return ret;

	ret = mdio_driver_register(&rtl8371c_mdio_driver);
	if (ret)
		rtl8371c_phy_driver_unregister();

	return ret;
}
module_init(rtl8371c_module_init);

static void __exit rtl8371c_module_exit(void)
{
	mdio_driver_unregister(&rtl8371c_mdio_driver);
	rtl8371c_phy_driver_unregister();
}
module_exit(rtl8371c_module_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("RTL8371C (RTL8366UB) DSA switch driver");
