// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * RTL8371C (RTL8366UB) DSA driver — L2 learning and FDB/MDB.
 *
 * FDB and MDB entries live in the indirect L2 table driven by
 * rtl8371c_table_l2_query(). The MAC/VLAN key and the per-entry fields match
 * the vendor SDK's encoding; the access path is rewritten onto regmap + the
 * unified map_lock.
 */
#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/etherdevice.h>
#include <linux/if_ether.h>
#include <linux/mutex.h>
#include <linux/string.h>

#include "rtl8371c.h"
#include "rtl8371c_regmap.h"

static int rtl8371c_l2_update_bits(struct rtl8371c_priv *priv, u16 reg,
				   u16 mask, u16 val)
{
	unsigned int data;
	int ret;

	mutex_lock(&priv->map_lock);
	ret = regmap_read(priv->map_nolock, reg, &data);
	if (ret)
		goto out;
	data = (data & ~mask) | (val & mask);
	ret = regmap_write(priv->map_nolock, reg, data);
out:
	mutex_unlock(&priv->map_lock);
	return ret;
}

static int rtl8371c_l2_set_learning_limit(struct rtl8371c_priv *priv, int port,
					  u16 limit)
{
	const struct rtl8371c_port_info *info;

	if (limit > RTL8371C_L2_LEARN_LIMIT_MAX)
		return -EINVAL;
	info = rtl8371c_get_port_info(port);
	if (!info)
		return -EINVAL;

	return rtl8371c_l2_update_bits(priv,
				       RTL8371C_L2_LEARN_LIMIT_BASE +
				       info->physical_port * 2,
				       RTL8371C_L2_LEARN_LIMIT_MASK, limit);
}

int rtl8371c_l2_setup(struct rtl8371c_priv *priv, int cpu_port)
{
	int port;
	int ret;

	ret = rtl8371c_l2_update_bits(priv, RTL8371C_L2_LUT_CONFIG_REG,
				      RTL8371C_L2_IPMC_HASH, 0);
	if (ret)
		return ret;
	ret = rtl8371c_l2_update_bits(priv, RTL8371C_L2_LUT_CONFIG_REG,
				      RTL8371C_L2_BCAM_DISABLE, 0);
	if (ret)
		return ret;
	ret = regmap_write(priv->map, RTL8371C_L2_AGE_TIMER_REG,
			   RTL8371C_L2_AGE_TIME * 10);
	if (ret)
		return ret;

	for (port = 0; port <= RTL8371C_MAX_LOGICAL_PORT; port++) {
		if (!rtl8371c_get_port_info(port))
			continue;
		ret = rtl8371c_l2_set_learning_limit(priv, port,
						     RTL8371C_L2_LEARN_LIMIT_MAX);
		if (ret)
			return ret;
	}

	return rtl8371c_l2_set_learning_limit(priv, cpu_port, 0);
}

static int rtl8371c_l2_phys_port(int port)
{
	const struct rtl8371c_port_info *info = rtl8371c_get_port_info(port);

	if (!info || info->physical_port > 7)
		return -EINVAL;

	return info->physical_port;
}

static void rtl8371c_l2_set_key(u16 *data, const u8 *mac, u16 vid)
{
	memset(data, 0, RTL8371C_L2_ENTRY_WORDS * sizeof(*data));
	data[0] = mac[5] | mac[4] << 8;
	data[1] = mac[3] | mac[2] << 8;
	data[2] = mac[1] | mac[0] << 8;
	data[3] = FIELD_PREP(RTL8371C_L2_VID, vid) | RTL8371C_L2_IVL;
}

static void rtl8371c_l2_get_key(const u16 *data, u8 *mac, u16 *vid)
{
	mac[5] = FIELD_GET(RTL8371C_L2_BYTE_LO, data[0]);
	mac[4] = FIELD_GET(RTL8371C_L2_BYTE_HI, data[0]);
	mac[3] = FIELD_GET(RTL8371C_L2_BYTE_LO, data[1]);
	mac[2] = FIELD_GET(RTL8371C_L2_BYTE_HI, data[1]);
	mac[1] = FIELD_GET(RTL8371C_L2_BYTE_LO, data[2]);
	mac[0] = FIELD_GET(RTL8371C_L2_BYTE_HI, data[2]);
	*vid = FIELD_GET(RTL8371C_L2_VID, data[3]);
}

static int rtl8371c_l2_lookup(struct rtl8371c_priv *priv, const u8 *mac,
			      u16 vid, u16 *address, u16 *data)
{
	rtl8371c_l2_set_key(data, mac, vid);
	return rtl8371c_table_l2_query(priv, RTL8371C_TABLE_OP_READ, address,
				       RTL8371C_L2_METHOD_MAC, 0, data);
}

static bool rtl8371c_l2_entry_matches(const u8 *mac, const u16 *actual,
				      const u16 *expected)
{
	if (memcmp(actual, expected, 4 * sizeof(*actual)))
		return false;

	if (is_multicast_ether_addr(mac))
		return (actual[4] & GENMASK(6, 0)) ==
		       (expected[4] & GENMASK(6, 0));

	return (actual[4] & (RTL8371C_L2_PORT_HI | RTL8371C_L2_STATIC)) ==
	       (expected[4] & (RTL8371C_L2_PORT_HI | RTL8371C_L2_STATIC));
}

static int rtl8371c_l2_commit(struct rtl8371c_priv *priv, const u8 *mac,
			      u16 vid, u16 *data, bool present)
{
	u16 expected[RTL8371C_L2_ENTRY_WORDS];
	u16 address = 0;
	int ret;

	memcpy(expected, data, sizeof(expected));
	ret = rtl8371c_table_l2_query(priv, RTL8371C_TABLE_OP_WRITE, &address,
				      RTL8371C_L2_METHOD_MAC, 0, data);
	if (ret)
		return ret;

	address = 0;
	ret = rtl8371c_l2_lookup(priv, mac, vid, &address, data);
	if (!present)
		return ret == -ENOENT ? 0 : ret ? ret : -EIO;
	if (ret == -ENOENT)
		return -ENOSPC;
	if (ret)
		return ret;

	return rtl8371c_l2_entry_matches(mac, data, expected) ? 0 : -EIO;
}

int rtl8371c_fdb_add(struct rtl8371c_priv *priv, const u8 *mac, u16 vid,
		     u8 port, bool is_static)
{
	u16 data[RTL8371C_L2_ENTRY_WORDS];
	int physical = rtl8371c_l2_phys_port(port);

	if (!is_unicast_ether_addr(mac) || physical < 0)
		return -EINVAL;

	rtl8371c_l2_set_key(data, mac, vid);
	data[3] |= FIELD_PREP(RTL8371C_L2_PORT_LO, physical & 3);
	data[4] |= FIELD_PREP(RTL8371C_L2_PORT_HI, physical >> 2) |
		   FIELD_PREP(RTL8371C_L2_AGE, 6);
	if (is_static)
		data[4] |= RTL8371C_L2_STATIC;

	return rtl8371c_l2_commit(priv, mac, vid, data, true);
}

int rtl8371c_fdb_del(struct rtl8371c_priv *priv, const u8 *mac, u16 vid)
{
	u16 data[RTL8371C_L2_ENTRY_WORDS];
	u16 address = 0;
	int ret;

	if (!is_unicast_ether_addr(mac))
		return -EINVAL;

	ret = rtl8371c_l2_lookup(priv, mac, vid, &address, data);
	if (ret == -ENOENT)
		return 0;
	if (ret)
		return ret;

	rtl8371c_l2_set_key(data, mac, vid);
	return rtl8371c_l2_commit(priv, mac, vid, data, false);
}

int rtl8371c_fdb_next(struct rtl8371c_priv *priv, u16 *address, int port,
		      struct rtl8371c_fdb_entry *entry)
{
	u16 data[RTL8371C_L2_ENTRY_WORDS] = { 0 };
	u16 requested;
	int physical = rtl8371c_l2_phys_port(port);
	int ret;

	if (!address || !entry || physical < 0)
		return -EINVAL;

	requested = *address;
	ret = rtl8371c_table_l2_query(priv, RTL8371C_TABLE_OP_READ, address,
				      RTL8371C_L2_METHOD_NEXT_FDB_PORT,
				      physical, data);
	if (ret)
		return ret;
	if (*address < requested)
		return -ENOENT;

	rtl8371c_l2_get_key(data, entry->mac, &entry->vid);
	entry->port = port;
	entry->is_static = !!(data[4] & RTL8371C_L2_STATIC);
	return 0;
}

int rtl8371c_fdb_flush(struct rtl8371c_priv *priv, int port)
{
	unsigned int retries;
	int physical = rtl8371c_l2_phys_port(port);
	unsigned int val;
	int ret;

	if (physical < 0)
		return -EINVAL;

	ret = regmap_write(priv->map, RTL8371C_L2_FLUSH_MODE_REG, 0);
	if (ret)
		return ret;
	ret = regmap_write(priv->map, RTL8371C_L2_FLUSH_CMD_REG,
			   BIT(physical));
	if (ret)
		return ret;

	for (retries = 0; retries < RTL8371C_L2_FLUSH_RETRIES; retries++) {
		ret = regmap_read(priv->map, RTL8371C_L2_FLUSH_CMD_REG, &val);
		if (ret)
			return ret;
		if (!(FIELD_GET(RTL8371C_L2_FLUSH_BUSY, val) & BIT(physical)))
			return 0;
		usleep_range(10, 20);
	}

	return -ETIMEDOUT;
}

static u8 rtl8371c_l2_members(const u16 *data)
{
	return FIELD_GET(RTL8371C_L2_MEMBER_LO, data[3]) |
	       FIELD_GET(RTL8371C_L2_MEMBER_HI, data[4]) << 2;
}

static void rtl8371c_l2_set_members(u16 *data, u8 members)
{
	data[3] |= FIELD_PREP(RTL8371C_L2_MEMBER_LO, members & 3);
	data[4] |= FIELD_PREP(RTL8371C_L2_MEMBER_HI, members >> 2);
}

int rtl8371c_mdb_add(struct rtl8371c_priv *priv, const u8 *mac, u16 vid,
		     int port)
{
	u16 data[RTL8371C_L2_ENTRY_WORDS];
	u16 address = 0;
	int physical = rtl8371c_l2_phys_port(port);
	u8 members;
	int ret;

	if (!is_multicast_ether_addr(mac) || physical < 0)
		return -EINVAL;

	ret = rtl8371c_l2_lookup(priv, mac, vid, &address, data);
	members = ret == -ENOENT ? 0 : rtl8371c_l2_members(data);
	if (ret && ret != -ENOENT)
		return ret;
	members |= BIT(physical);
	rtl8371c_l2_set_key(data, mac, vid);
	rtl8371c_l2_set_members(data, members);
	data[4] |= RTL8371C_L2_STATIC;

	return rtl8371c_l2_commit(priv, mac, vid, data, true);
}

int rtl8371c_mdb_del(struct rtl8371c_priv *priv, const u8 *mac, u16 vid,
		     int port)
{
	u16 data[RTL8371C_L2_ENTRY_WORDS];
	u16 address = 0;
	int physical = rtl8371c_l2_phys_port(port);
	u8 members;
	int ret;

	if (!is_multicast_ether_addr(mac) || physical < 0)
		return -EINVAL;

	ret = rtl8371c_l2_lookup(priv, mac, vid, &address, data);
	if (ret == -ENOENT)
		return 0;
	if (ret)
		return ret;

	members = rtl8371c_l2_members(data) & ~BIT(physical);
	rtl8371c_l2_set_key(data, mac, vid);
	rtl8371c_l2_set_members(data, members);
	if (members)
		data[4] |= RTL8371C_L2_STATIC;

	return rtl8371c_l2_commit(priv, mac, vid, data, members != 0);
}
