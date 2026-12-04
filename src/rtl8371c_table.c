// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * RTL8371C (RTL8366UB) DSA driver — indirect table engine (L2 / VLAN).
 *
 * The switch's L2 and VLAN tables are reached through a shared indirect
 * table window (CMD/ADDR/READ-DATA/WRITE-DATA). A query is a multi-step
 * sequence: stage data -> stage address -> issue command -> poll -> read
 * status/data. The whole sequence is serialized with map_lock (using
 * map_nolock inside), so concurrent L2/VLAN/MIB/PHY activity can never
 * interleave into the window — the root-cause fix the vendor SDK path lacked.
 */
#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/mutex.h>

#include "rtl8371c.h"
#include "rtl8371c_regmap.h"

/* Both table_wait helpers assume the caller holds map_lock and therefore use
 * map_nolock; they are only invoked from within a map_lock-protected
 * sequence.
 */
static int rtl8371c_table_wait(struct rtl8371c_priv *priv)
{
	unsigned int retries;
	unsigned int cmd;
	int ret;

	for (retries = 0; retries < RTL8371C_TABLE_POLL_RETRIES; retries++) {
		ret = regmap_read(priv->map_nolock, RTL8371C_TABLE_CMD_REG,
				  &cmd);
		if (ret)
			return ret;
		if (!(cmd & RTL8371C_TABLE_CMD_EXECUTE))
			return 0;
		usleep_range(10, 20);
	}

	return -ETIMEDOUT;
}

int rtl8371c_table_l2_query(struct rtl8371c_priv *priv,
			    enum rtl8371c_table_op op, u16 *address,
			    enum rtl8371c_l2_method method, u8 port,
			    u16 data[RTL8371C_L2_ENTRY_WORDS])
{
	unsigned int cmd, status, val;
	int ret, i;

	if (!address || !data || method > RTL8371C_L2_METHOD_NEXT_FDB_PORT ||
	    method == 5 || method == 6)
		return -EINVAL;

	mutex_lock(&priv->map_lock);

	ret = rtl8371c_table_wait(priv);
	if (ret)
		goto out;

	if (op == RTL8371C_TABLE_OP_WRITE || method == RTL8371C_L2_METHOD_MAC) {
		for (i = 0; i < RTL8371C_L2_ENTRY_WORDS; i++) {
			ret = regmap_write(priv->map_nolock,
					   RTL8371C_TABLE_WRITE_DATA_REG + i * 2,
					   data[i]);
			if (ret)
				goto out;
		}
	}

	if (op == RTL8371C_TABLE_OP_READ && method != RTL8371C_L2_METHOD_MAC) {
		ret = regmap_write(priv->map_nolock, RTL8371C_TABLE_ADDR_REG,
				   *address & 0xfff);
		if (ret)
			goto out;
	}

	cmd = FIELD_PREP(RTL8371C_TABLE_CMD_TYPE, RTL8371C_TABLE_TYPE_L2) |
	      FIELD_PREP(RTL8371C_TABLE_CMD_OP, op) |
	      RTL8371C_TABLE_CMD_EXECUTE;
	if (op == RTL8371C_TABLE_OP_READ) {
		cmd |= FIELD_PREP(RTL8371C_TABLE_CMD_METHOD, method);
		if (method == RTL8371C_L2_METHOD_NEXT_FDB_PORT)
			cmd |= FIELD_PREP(RTL8371C_TABLE_CMD_PORT, port);
	}

	ret = regmap_write(priv->map_nolock, RTL8371C_TABLE_CMD_REG, cmd);
	if (ret)
		goto out;

	ret = rtl8371c_table_wait(priv);
	if (ret)
		goto out;

	ret = regmap_read(priv->map_nolock, RTL8371C_TABLE_L2_STATUS_REG,
			  &status);
	if (ret)
		goto out;

	if (op == RTL8371C_TABLE_OP_READ &&
	    !(status & RTL8371C_TABLE_L2_STATUS_HIT)) {
		ret = -ENOENT;
		goto out;
	}

	if (op == RTL8371C_TABLE_OP_READ) {
		*address = FIELD_GET(RTL8371C_TABLE_L2_STATUS_ADDRESS, status);
		if (status & RTL8371C_TABLE_L2_STATUS_TYPE)
			*address |= BIT(11);

		for (i = 0; i < RTL8371C_L2_ENTRY_WORDS; i++) {
			ret = regmap_read(priv->map_nolock,
					  RTL8371C_TABLE_READ_DATA_REG + i * 2,
					  &val);
			if (ret)
				goto out;
			data[i] = val;
		}
	}

out:
	mutex_unlock(&priv->map_lock);
	return ret;
}

/* VLAN table entry transfer: the entry at "addr" (the VID) is 2 words. */
int rtl8371c_table_vlan_xfer(struct rtl8371c_priv *priv, bool write, u16 addr,
			     u16 *data, int words)
{
	unsigned int cmd, val;
	int ret, i;

	if (addr > 0xfff || words < 1 || words > 10)
		return -EINVAL;

	mutex_lock(&priv->map_lock);

	ret = rtl8371c_table_wait(priv);
	if (ret)
		goto out;

	if (write) {
		for (i = 0; i < words; i++) {
			ret = regmap_write(priv->map_nolock,
					   RTL8371C_TABLE_WRITE_DATA_REG + i * 2,
					   data[i]);
			if (ret)
				goto out;
		}
	}

	ret = regmap_write(priv->map_nolock, RTL8371C_TABLE_ADDR_REG, addr);
	if (ret)
		goto out;

	ret = regmap_read(priv->map_nolock, RTL8371C_TABLE_CMD_REG, &cmd);
	if (ret)
		goto out;

	cmd &= ~(RTL8371C_TABLE_CMD_TYPE | RTL8371C_TABLE_CMD_OP |
		 RTL8371C_TABLE_CMD_METHOD | RTL8371C_TABLE_CMD_EXECUTE);
	cmd |= RTL8371C_TABLE_TYPE_VLAN | RTL8371C_TABLE_CMD_EXECUTE;
	if (write)
		cmd |= RTL8371C_TABLE_CMD_OP;

	ret = regmap_write(priv->map_nolock, RTL8371C_TABLE_CMD_REG, cmd);
	if (ret)
		goto out;

	ret = rtl8371c_table_wait(priv);
	if (ret || write)
		goto out;

	for (i = 0; i < words; i++) {
		ret = regmap_read(priv->map_nolock,
				  RTL8371C_TABLE_READ_DATA_REG + i * 2,
				  &val);
		if (ret)
			goto out;
		data[i] = val;
	}

out:
	mutex_unlock(&priv->map_lock);
	return ret;
}
