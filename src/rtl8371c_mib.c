// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * RTL8371C (RTL8366UB) DSA driver — MIB / ethtool statistics.
 *
 * This is the equivalent of the vendor SDK's per-port switch MIB counters,
 * exposed via the DSA get_ethtool_stats / get_sset_count / get_strings path
 * (the vendor SDK's get_stats64 only counts CPU traffic; these read the
 * hardware per-port counters). Each counter read is a multi-step sequence
 * over the shared MIB window, serialized with map_lock + map_nolock.
 */
#include <linux/ethtool.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/mutex.h>
#include <linux/string.h>

#include "rtl8371c.h"
#include "rtl8371c_regmap.h"

struct rtl8371c_mib_desc {
	char name[ETH_GSTRING_LEN];
	u8 index;
	u8 words;
};

static const u8 rtl8371c_mib_words[] = {
	4, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 4, 2, 2, 2, 2, 2, 2, 2, 2, 4, 2,
	2, 2, 2, 2, 2, 2, 2, 4, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
};

static const struct rtl8371c_mib_desc rtl8371c_mibs[] = {
	{ "ifInOctets", 0, 4 },	  { "ifOutOctets", 29, 4 },
	{ "ifInUcastPkts", 7, 2 },	  { "ifInMulticastPkts", 9, 2 },
	{ "ifInBroadcastPkts", 10, 2 },	  { "ifOutUcastPkts", 39, 2 },
	{ "ifOutMulticastPkts", 40, 2 },  { "ifOutBroadcastPkts", 41, 2 },
	{ "dot3StatsFCSErrors", 1, 2 },	  { "dot3StatsSymbolErrors", 2, 2 },
	{ "dot3InPauseFrames", 3, 2 },	  { "dot3OutPauseFrames", 36, 2 },
	{ "etherStatsFragments", 5, 2 },  { "etherStatsJabbers", 6, 2 },
	{ "etherStatsDropEvents", 8, 2 }, { "dot1dTpPortInDiscards", 38, 2 },
	{ "ifOutDiscards", 37, 2 },
};

static int rtl8371c_mib_read(struct rtl8371c_priv *priv, int port,
			     const struct rtl8371c_mib_desc *desc, u64 *value)
{
	const struct rtl8371c_port_info *info;
	unsigned int offset = 0;
	unsigned int val;
	int slot;
	int ret;
	int i;

	info = rtl8371c_get_port_info(port);
	if (!info || desc->index >= ARRAY_SIZE(rtl8371c_mib_words))
		return -EINVAL;
	for (i = 0; i < desc->index; i++)
		offset += rtl8371c_mib_words[i];
	offset += RTL8371C_MIB_PORT_OFFSET * info->physical_port;

	mutex_lock(&priv->map_lock);
	ret = regmap_write(priv->map_nolock, RTL8371C_MIB_ADDR_REG,
			   offset >> 2);
	if (ret)
		goto out;
	for (i = 0; i < RTL8371C_MIB_TIMEOUT; i++) {
		ret = regmap_read(priv->map_nolock, RTL8371C_MIB_CMD_REG,
				  &val);
		if (ret || !(val & RTL8371C_MIB_BUSY))
			break;
	}
	if (!ret && (val & RTL8371C_MIB_BUSY))
		ret = -ETIMEDOUT;
	if (ret)
		goto out;

	*value = 0;
	slot = desc->words == 4 ? 3 : (offset + 1) % 4;
	for (i = 0; i < desc->words; i++, slot--) {
		ret = regmap_read(priv->map_nolock,
				  RTL8371C_MIB_DATA_BASE + slot * 2, &val);
		if (ret)
			goto out;
		*value = (*value << 16) | val;
	}
out:
	mutex_unlock(&priv->map_lock);
	return ret;
}

int rtl8371c_mib_count(void)
{
	return ARRAY_SIZE(rtl8371c_mibs);
}

void rtl8371c_mib_get_strings(u8 *data)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(rtl8371c_mibs); i++)
		ethtool_puts(&data, rtl8371c_mibs[i].name);
}

void rtl8371c_mib_get_stats(struct rtl8371c_priv *priv, int port, u64 *data)
{
	int i;

	memset(data, 0, sizeof(*data) * ARRAY_SIZE(rtl8371c_mibs));
	for (i = 0; i < ARRAY_SIZE(rtl8371c_mibs); i++)
		rtl8371c_mib_read(priv, port, &rtl8371c_mibs[i], &data[i]);
}
