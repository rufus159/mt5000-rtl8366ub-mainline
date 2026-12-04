// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * RTL8371C (RTL8366UB) DSA driver — VLAN / isolation / STP and switch init.
 *
 * VLAN entries are stored in the indirect VLAN table (driven by
 * rtl8371c_table_vlan_xfer()); per-port PVID / egress-mode / accept-mode and
 * the isolation / STP matrices are plain registers. All read-modify-write
 * helpers hold map_lock across the read and write so the shared indirect
 * window can never be interleaved (root-cause fix).
 */
#include <linux/bitfield.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/mutex.h>

#include "rtl8371c.h"
#include "rtl8371c_regmap.h"

static int rtl8371c_switch_update_bits(struct rtl8371c_priv *priv, u16 reg,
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

static int rtl8371c_port_to_phys(int port)
{
	const struct rtl8371c_port_info *info = rtl8371c_get_port_info(port);

	return info ? info->physical_port : -EINVAL;
}

static int rtl8371c_portmask_to_phys(u32 portmask, u8 *physical)
{
	const struct rtl8371c_port_info *info;
	u8 mask = 0;
	int port;

	for (port = 0; port <= RTL8371C_MAX_LOGICAL_PORT; port++) {
		if (!(portmask & BIT(port)))
			continue;
		info = rtl8371c_get_port_info(port);
		if (!info)
			return -EINVAL;
		mask |= BIT(info->physical_port);
	}

	*physical = mask;
	return 0;
}

static u32 rtl8371c_portmask_from_phys(u8 physical)
{
	const struct rtl8371c_port_info *info;
	u32 mask = 0;
	int port;

	for (port = 0; port <= RTL8371C_MAX_LOGICAL_PORT; port++) {
		info = rtl8371c_get_port_info(port);
		if (info && (physical & BIT(info->physical_port)))
			mask |= BIT(port);
	}

	return mask;
}

int rtl8371c_vlan_get(struct rtl8371c_priv *priv, u16 vid,
		      struct rtl8371c_vlan *vlan)
{
	u16 data[2];
	int ret;

	if (!vlan || vid > 4095)
		return -EINVAL;

	ret = rtl8371c_table_vlan_xfer(priv, false, vid, data,
				       ARRAY_SIZE(data));
	if (ret)
		return ret;

	vlan->member = data[0] & 0xff;
	vlan->untag = data[0] >> 8;
	vlan->fid_msti = data[1] & 0x7;
	vlan->ivl = !!(data[1] & BIT(4));

	return 0;
}

int rtl8371c_vlan_set(struct rtl8371c_priv *priv, u16 vid,
		      const struct rtl8371c_vlan *vlan)
{
	u16 data[2];

	if (!vlan || vid > 4095 || vlan->fid_msti > 7 ||
	    (vlan->member & ~RTL8371C_VALID_PHYSICAL_MASK) ||
	    (vlan->untag & ~vlan->member))
		return -EINVAL;

	data[0] = vlan->member | vlan->untag << 8;
	data[1] = vlan->fid_msti | (vlan->ivl ? BIT(4) : 0);

	return rtl8371c_table_vlan_xfer(priv, true, vid, data,
					ARRAY_SIZE(data));
}

int rtl8371c_vlan_set_pvid(struct rtl8371c_priv *priv, int port, u16 vid)
{
	int physical = rtl8371c_port_to_phys(port);

	if (physical < 0 || vid > 4095)
		return -EINVAL;

	return rtl8371c_switch_update_bits(priv,
					   RTL8371C_VLAN_PVID_BASE +
					   physical * 2,
					   RTL8371C_VLAN_PVID_MASK, vid);
}

int rtl8371c_vlan_get_pvid(struct rtl8371c_priv *priv, int port, u16 *vid)
{
	int physical = rtl8371c_port_to_phys(port);
	unsigned int val;
	int ret;

	if (physical < 0 || !vid)
		return -EINVAL;

	ret = regmap_read(priv->map, RTL8371C_VLAN_PVID_BASE + physical * 2,
			  &val);
	if (ret)
		return ret;

	*vid = val & RTL8371C_VLAN_PVID_MASK;
	return 0;
}

int rtl8371c_vlan_set_accept_tagged_only(struct rtl8371c_priv *priv, int port,
					 bool tagged_only)
{
	int physical = rtl8371c_port_to_phys(port);
	u16 shift;
	u16 mask;
	u16 val;

	if (physical < 0)
		return -EINVAL;

	shift = physical * 2;
	mask = RTL8371C_VLAN_ACCEPT_MASK << shift;
	val = (tagged_only ? RTL8371C_VLAN_ACCEPT_TAGGED_ONLY :
	       RTL8371C_VLAN_ACCEPT_ALL) << shift;

	return rtl8371c_switch_update_bits(priv, RTL8371C_VLAN_ACCEPT_REG, mask,
					   val);
}

int rtl8371c_vlan_set_egress_original(struct rtl8371c_priv *priv, int port)
{
	int physical = rtl8371c_port_to_phys(port);

	if (physical < 0)
		return -EINVAL;

	return rtl8371c_switch_update_bits(priv,
					   RTL8371C_VLAN_EGRESS_MODE_BASE +
					   physical *
					   RTL8371C_VLAN_EGRESS_MODE_STRIDE,
					   RTL8371C_VLAN_EGRESS_MODE_MASK,
					   RTL8371C_VLAN_EGRESS_ORIGINAL);
}

int rtl8371c_vlan_clear_egress_overrides(struct rtl8371c_priv *priv, int port)
{
	int physical = rtl8371c_port_to_phys(port);
	int ret;

	if (physical < 0)
		return -EINVAL;

	ret = rtl8371c_switch_update_bits(priv,
					  RTL8371C_VLAN_EGRESS_KEEP_BASE +
					  physical * 2,
					  RTL8371C_VLAN_EGRESS_PORT_MASK, 0);
	if (ret)
		return ret;

	return rtl8371c_switch_update_bits(priv,
					   RTL8371C_VLAN_EGRESS_TRANS_BASE +
					   physical * 2,
					   RTL8371C_VLAN_EGRESS_PORT_MASK, 0);
}

int rtl8371c_vlan_get_egress_mode(struct rtl8371c_priv *priv, int port,
				  u16 *mode)
{
	int physical = rtl8371c_port_to_phys(port);
	unsigned int val;
	int ret;

	if (physical < 0 || !mode)
		return -EINVAL;

	ret = regmap_read(priv->map,
			  RTL8371C_VLAN_EGRESS_MODE_BASE +
			  physical * RTL8371C_VLAN_EGRESS_MODE_STRIDE,
			  &val);
	if (ret)
		return ret;

	*mode = val & RTL8371C_VLAN_EGRESS_MODE_MASK;
	return 0;
}

int rtl8371c_vlan_set_filtering(struct rtl8371c_priv *priv, bool enabled)
{
	int ret;

	ret = rtl8371c_switch_update_bits(priv, RTL8371C_VLAN_CTRL_REG,
					  RTL8371C_VLAN_FILTERING,
					  enabled ? RTL8371C_VLAN_FILTERING : 0);
	if (ret)
		return ret;

	return regmap_write(priv->map, RTL8371C_VLAN_INGRESS_REG,
			    enabled ? RTL8371C_VALID_PHYSICAL_MASK : 0);
}

static int rtl8371c_vlan_disable_leaky(struct rtl8371c_priv *priv)
{
	int ret;

	ret = rtl8371c_switch_update_bits(priv, RTL8371C_IGMP_CTRL_REG,
					  RTL8371C_IGMP_MLD_VLAN_LEAKY, 0);
	if (ret)
		return ret;

	return rtl8371c_switch_update_bits(priv, RTL8371C_IPMC_VLAN_LEAKY_REG,
					   RTL8371C_VALID_PHYSICAL_MASK, 0);
}

int rtl8371c_isolation_get(struct rtl8371c_priv *priv, int port, u32 *portmask)
{
	int physical = rtl8371c_port_to_phys(port);
	unsigned int data;
	int ret;

	if (physical < 0 || !portmask)
		return -EINVAL;

	ret = regmap_read(priv->map, RTL8371C_ISOLATION_BASE + physical * 2,
			  &data);
	if (ret)
		return ret;

	*portmask = rtl8371c_portmask_from_phys(data & 0xff);
	return 0;
}

int rtl8371c_isolation_set(struct rtl8371c_priv *priv, int port, u32 portmask)
{
	int physical = rtl8371c_port_to_phys(port);
	u8 mask;
	int ret;

	if (physical < 0)
		return -EINVAL;
	ret = rtl8371c_portmask_to_phys(portmask, &mask);
	if (ret)
		return ret;

	return rtl8371c_switch_update_bits(priv,
					   RTL8371C_ISOLATION_BASE +
					   physical * 2,
					   0xff, mask);
}

int rtl8371c_stp_state_set(struct rtl8371c_priv *priv, int port, u8 state)
{
	int physical = rtl8371c_port_to_phys(port);
	u16 mask;

	if (physical < 0 || state > 3)
		return -EINVAL;

	mask = 0x3 << (physical * 2);
	return rtl8371c_switch_update_bits(priv, RTL8371C_STP_STATE_REG, mask,
					   state << (physical * 2));
}

/* Trap BPDUs and all supported IGMP/MLD versions so the native CPU tag
 * supplies the ingress port to STP and bridge multicast snooping. Ordinary
 * multicast data continues to use the hardware MDB.
 */
static int rtl8371c_control_traps_setup(struct rtl8371c_priv *priv)
{
	const struct rtl8371c_port_info *info;
	u16 reg;
	int port;
	int ret;

	ret = rtl8371c_switch_update_bits(priv, RTL8371C_RMA_BPDU_REG,
					  RTL8371C_RMA_OPERATION_MASK,
					  FIELD_PREP(RTL8371C_RMA_OPERATION_MASK,
						     RTL8371C_RMA_TRAP));
	if (ret)
		return ret;

	for (port = 0; port < RTL8371C_NUM_PORTS; port++) {
		info = rtl8371c_get_port_info(port);
		reg = RTL8371C_IGMP_PORT_BASE +
		      info->physical_port * RTL8371C_IGMP_PORT_STRIDE;
		ret = rtl8371c_switch_update_bits(priv, reg,
						  RTL8371C_IGMP_PORT_OP_MASK,
						  RTL8371C_IGMP_PORT_TRAP);
		if (ret)
			return ret;
	}

	return 0;
}

int rtl8371c_switch_init(struct rtl8371c_priv *priv)
{
	struct rtl8371c_vlan vlan = {
		.ivl = true,
	};
	int port;
	int ret;

	/* DSA installs both management and bridge VLAN memberships. Do not
	 * retain an all-port VLAN 1 or let CPU traffic inherit its PVID.
	 */
	ret = rtl8371c_vlan_set(priv, 1, &vlan);
	if (ret)
		return ret;

	for (port = 0; port <= RTL8371C_MAX_LOGICAL_PORT; port++) {
		if (!rtl8371c_get_port_info(port))
			continue;
		ret = rtl8371c_vlan_set_accept_tagged_only(priv, port, true);
		if (ret)
			return ret;
		ret = rtl8371c_vlan_set_pvid(priv, port, 0);
		if (ret)
			return ret;
		ret = rtl8371c_vlan_set_egress_original(priv, port);
		if (ret)
			return ret;
		if (port < RTL8371C_NUM_PORTS) {
			priv->ports[port].pvid = 0;
			priv->ports[port].tag_pvid = 0;
			priv->ports[port].pvid_configured = false;
			priv->ports[port].tag_pvid_configured = false;
		}
	}

	ret = rtl8371c_vlan_set_filtering(priv, true);
	if (ret)
		return ret;

	ret = rtl8371c_vlan_disable_leaky(priv);
	if (ret)
		return ret;

	return rtl8371c_control_traps_setup(priv);
}
