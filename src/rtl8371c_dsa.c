// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * RTL8371C (RTL8366UB) DSA driver — DSA switch ops and registration.
 *
 * This is a from-scratch, mainline-aligned rewrite of the GL vendor SDK
 * driver. The tag protocol DSA_TAG_PROTO_RTL8366UB_8021Q is provided by the
 * vendor tagger (tag_rtl8366ub_8021q.c), which we reuse unchanged because it
 * is already built on the mainline tag_8021q framework.
 */
#include <linux/bitops.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/dsa/8021q.h>
#include <linux/errno.h>
#include <linux/etherdevice.h>
#include <linux/ethtool.h>
#include <linux/gpio/consumer.h>
#include <linux/if_bridge.h>
#include <linux/if_ether.h>
#include <linux/of_net.h>
#include <linux/phy.h>
#include <linux/phylink.h>
#include <linux/slab.h>

#include <net/dsa.h>
#include <net/switchdev.h>

#include "rtl8371c.h"
#include "rtl8371c_regmap.h"

static const struct rtl8371c_port_info rtl8371c_ports[] = {
	{ 0,  0, RTL8371C_PORT_UTP, true,  false },
	{ 1,  1, RTL8371C_PORT_UTP, true,  false },
	{ 2,  2, RTL8371C_PORT_UTP, false, false },
	{ 3,  3, RTL8371C_PORT_UTP, false, false },
	{ 16, 6, RTL8371C_PORT_EXT, false, true },
	{ 17, 7, RTL8371C_PORT_EXT, false, true },
	{ 18, 5, RTL8371C_PORT_EXT, false, false },
};

const struct rtl8371c_port_info *rtl8371c_get_port_info(int port)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(rtl8371c_ports); i++) {
		if (rtl8371c_ports[i].logical_port == port)
			return &rtl8371c_ports[i];
	}

	return NULL;
}

static int rtl8371c_find_cpu_port(struct dsa_switch *ds)
{
	const struct rtl8371c_port_info *info;
	int port;

	for (port = 0; port <= RTL8371C_MAX_LOGICAL_PORT; port++) {
		info = rtl8371c_get_port_info(port);
		if (info && info->supports_hsgmii && dsa_is_cpu_port(ds, port))
			return port;
	}

	return -EINVAL;
}

static enum dsa_tag_protocol rtl8371c_get_tag_protocol(struct dsa_switch *ds,
						       int port,
						       enum dsa_tag_protocol mp)
{
	const struct rtl8371c_port_info *info;

	info = rtl8371c_get_port_info(port);
	if (!info || !info->supports_hsgmii)
		return DSA_TAG_PROTO_NONE;

	return DSA_TAG_PROTO_RTL8366UB_8021Q;
}

static int rtl8371c_vlan_commit_pvid(struct rtl8371c_priv *priv, int port,
				     bool vlan_filtering)
{
	struct rtl8371c_port *p = &priv->ports[port];
	bool configured;
	u16 verify;
	u16 vid;
	int ret;

	if (vlan_filtering) {
		configured = p->pvid_configured;
		vid = p->pvid;
	} else {
		configured = p->tag_pvid_configured;
		vid = p->tag_pvid;
	}

	if (!configured) {
		/* Fail closed for a VLAN-aware trunk without a PVID. */
		ret = rtl8371c_vlan_set_accept_tagged_only(priv, port, true);
		if (ret)
			return ret;

		return rtl8371c_vlan_set_pvid(priv, port, 0);
	}

	ret = rtl8371c_vlan_set_pvid(priv, port, vid);
	if (ret)
		return ret;

	ret = rtl8371c_vlan_get_pvid(priv, port, &verify);
	if (ret)
		return ret;
	if (verify != vid)
		return -EIO;

	return rtl8371c_vlan_set_accept_tagged_only(priv, port, false);
}

static int rtl8371c_tag_8021q_vlan_add(struct dsa_switch *ds, int port,
				       u16 vid, u16 flags)
{
	struct rtl8371c_priv *priv = ds->priv;
	const struct rtl8371c_port_info *info;
	struct rtl8371c_vlan vlan;
	struct rtl8371c_vlan original;
	bool old_tag_pvid_configured = false;
	u16 old_tag_pvid = 0;
	u8 bit;
	int ret;

	info = rtl8371c_get_port_info(port);
	if (!info)
		return -EINVAL;
	bit = BIT(info->physical_port);

	mutex_lock(&priv->config_mutex);
	ret = rtl8371c_vlan_get(priv, vid, &vlan);
	if (ret)
		goto out;
	original = vlan;

	vlan.member |= bit;
	vlan.ivl = true;
	if (flags & BRIDGE_VLAN_INFO_UNTAGGED)
		vlan.untag |= bit;
	else
		vlan.untag &= ~bit;

	ret = rtl8371c_vlan_set(priv, vid, &vlan);
	if (!ret) {
		struct rtl8371c_vlan verify;

		ret = rtl8371c_vlan_get(priv, vid, &verify);
		if (!ret && verify.member != vlan.member)
			ret = -EIO;
		if (!ret && verify.untag != vlan.untag)
			ret = -EIO;
	}
	if (!ret && dsa_is_user_port(ds, port) &&
	    (flags & BRIDGE_VLAN_INFO_PVID)) {
		old_tag_pvid = priv->ports[port].tag_pvid;
		old_tag_pvid_configured = priv->ports[port].tag_pvid_configured;
		priv->ports[port].tag_pvid = vid;
		priv->ports[port].tag_pvid_configured = true;

		if (!dsa_port_is_vlan_filtering(dsa_to_port(ds, port)))
			ret = rtl8371c_vlan_commit_pvid(priv, port, false);
		if (ret) {
			priv->ports[port].tag_pvid = old_tag_pvid;
			priv->ports[port].tag_pvid_configured =
				old_tag_pvid_configured;
			rtl8371c_vlan_set(priv, vid, &original);
		}
	}
out:
	mutex_unlock(&priv->config_mutex);
	return ret;
}

static int rtl8371c_tag_8021q_vlan_del(struct dsa_switch *ds, int port,
				       u16 vid)
{
	struct rtl8371c_priv *priv = ds->priv;
	const struct rtl8371c_port_info *info;
	struct rtl8371c_vlan vlan;
	struct rtl8371c_vlan original;
	bool old_tag_pvid_configured = false;
	u16 old_tag_pvid = 0;
	u8 bit;
	int ret;

	info = rtl8371c_get_port_info(port);
	if (!info)
		return -EINVAL;
	bit = BIT(info->physical_port);

	mutex_lock(&priv->config_mutex);
	ret = rtl8371c_vlan_get(priv, vid, &vlan);
	if (ret)
		goto out;
	original = vlan;

	vlan.member &= ~bit;
	vlan.untag &= ~bit;
	ret = rtl8371c_vlan_set(priv, vid, &vlan);
	if (!ret && dsa_is_user_port(ds, port) &&
	    priv->ports[port].tag_pvid_configured &&
	    priv->ports[port].tag_pvid == vid) {
		old_tag_pvid = priv->ports[port].tag_pvid;
		old_tag_pvid_configured = priv->ports[port].tag_pvid_configured;
		priv->ports[port].tag_pvid = 0;
		priv->ports[port].tag_pvid_configured = false;

		if (!dsa_port_is_vlan_filtering(dsa_to_port(ds, port)))
			ret = rtl8371c_vlan_commit_pvid(priv, port, false);
		if (ret) {
			priv->ports[port].tag_pvid = old_tag_pvid;
			priv->ports[port].tag_pvid_configured =
				old_tag_pvid_configured;
			rtl8371c_vlan_set(priv, vid, &original);
		}
	}
out:
	mutex_unlock(&priv->config_mutex);
	return ret;
}

static int rtl8371c_cpu_mac_config(struct dsa_switch *ds, int port,
				   phy_interface_t phy_mode)
{
	struct rtl8371c_priv *priv = ds->priv;

	return rtl8371c_cpu_port_config(priv, port, phy_mode);
}

static int rtl8371c_setup(struct dsa_switch *ds)
{
	struct rtl8371c_priv *priv = ds->priv;
	u32 portmask = 0;
	u32 cpu_portmask;
	phy_interface_t phy_mode;
	u16 egress_mode;
	int ret, i;

	/* Reset whole chip through gpio pin or memory-mapped registers. */
	gpiod_set_value_cansleep(priv->reset, 1);
	usleep_range(100000, 150000);
	gpiod_set_value_cansleep(priv->reset, 0);
	usleep_range(1000000, 1500000);

	ret = rtl8371c_detect(priv);
	if (ret)
		return ret;

	priv->cpu_port = rtl8371c_find_cpu_port(ds);
	if (priv->cpu_port < 0) {
		dev_err(priv->dev, "no HSGMII-capable CPU port configured\n");
		return -EINVAL;
	}

	ret = of_get_phy_mode(dsa_to_port(ds, priv->cpu_port)->dn, &phy_mode);
	if (ret) {
		dev_err(priv->dev, "can't get phy-mode for CPU port: %d\n",
			ret);
		return ret;
	}

	ret = rtl8371c_hw_init(priv);
	if (ret)
		return dev_err_probe(priv->dev, ret,
				     "failed to apply switch initialization patch\n");

	ret = rtl8371c_l2_setup(priv, priv->cpu_port);
	if (ret)
		return dev_err_probe(priv->dev, ret,
				     "failed to initialize L2 defaults\n");

	ret = rtl8371c_switch_init(priv);
	if (ret)
		return dev_err_probe(priv->dev, ret,
				     "failed to initialize VLANs\n");

	cpu_portmask = BIT(priv->cpu_port);
	for (i = 0; i < RTL8371C_NUM_PORTS; i++) {
		ret = rtl8371c_isolation_set(priv, i, cpu_portmask);
		if (ret)
			return dev_err_probe(priv->dev, ret,
					     "failed to isolate port %d\n", i);

		portmask |= BIT(i);
	}
	ret = rtl8371c_isolation_set(priv, RTL8371C_EXT_PORT0, portmask);
	if (ret)
		return dev_err_probe(priv->dev, ret,
				     "failed to configure EXT port isolation\n");

	ret = rtl8371c_isolation_set(priv, priv->cpu_port, portmask);
	if (ret)
		return dev_err_probe(priv->dev, ret,
				     "failed to configure CPU port isolation\n");

	ret = rtl8371c_cpu_mac_config(ds, priv->cpu_port, phy_mode);
	if (ret)
		return ret;

	ret = rtl8371c_cpu_tag_enable(priv, priv->cpu_port);
	if (ret)
		return dev_err_probe(priv->dev, ret,
				     "failed to enable trapped-frame CPU tagging\n");

	ret = rtl8371c_vlan_set_egress_original(priv, priv->cpu_port);
	if (ret)
		return dev_err_probe(priv->dev, ret,
				     "failed to configure CPU VLAN egress mode\n");

	ret = rtl8371c_vlan_clear_egress_overrides(priv, priv->cpu_port);
	if (ret)
		return dev_err_probe(priv->dev, ret,
				     "failed to clear CPU VLAN egress overrides\n");

	ret = rtl8371c_vlan_get_egress_mode(priv, priv->cpu_port, &egress_mode);
	if (ret)
		return dev_err_probe(priv->dev, ret,
				     "failed to read CPU VLAN egress mode\n");
	dev_info(priv->dev, "CPU VLAN egress mode: %u\n", egress_mode);

	for (i = 0; i < RTL8371C_NUM_PORTS; i++) {
		ret = rtl8371c_port_set_enabled(priv, i, true);
		if (ret)
			return dev_err_probe(priv->dev, ret,
					     "failed to enable PHY on port %d\n",
					     i);
	}

	ds->max_num_bridges = DSA_TAG_8021Q_MAX_NUM_BRIDGES;
	ds->fdb_isolation = true;
	rtnl_lock();
	ret = dsa_tag_8021q_register(ds, htons(ETH_P_8021Q));
	rtnl_unlock();
	if (ret)
		return dev_err_probe(priv->dev, ret,
				     "failed to configure 802.1Q CPU tagging\n");

	ds->assisted_learning_on_cpu_port = true;

	return 0;
}

static void rtl8371c_teardown(struct dsa_switch *ds)
{
	rtnl_lock();
	dsa_tag_8021q_unregister(ds);
	rtnl_unlock();
}

static void rtl8371c_sw_get_strings(struct dsa_switch *ds, int port,
				    u32 stringset, uint8_t *data)
{
	if (stringset == ETH_SS_STATS)
		rtl8371c_mib_get_strings(data);
}

static int rtl8371c_sw_phy_read(struct dsa_switch *ds, int port, int regnum)
{
	struct rtl8371c_priv *priv = ds->priv;
	u16 val;
	int ret;

	ret = rtl8371c_phy_read(priv, port, regnum, &val);
	if (ret)
		return ret;

	return val;
}

static int rtl8371c_sw_phy_write(struct dsa_switch *ds, int port, int regnum,
				 u16 val)
{
	struct rtl8371c_priv *priv = ds->priv;

	return rtl8371c_phy_write(priv, port, regnum, val);
}

static void rtl8371c_sw_get_ethtool_stats(struct dsa_switch *ds, int port,
					  uint64_t *data)
{
	struct rtl8371c_priv *priv = ds->priv;

	rtl8371c_mib_get_stats(priv, port, data);
}

static int rtl8371c_get_sset_count(struct dsa_switch *ds, int port, int sset)
{
	if (sset != ETH_SS_STATS)
		return -EOPNOTSUPP;

	return rtl8371c_mib_count();
}

static int rtl8371c_sw_port_enable(struct dsa_switch *ds, int port,
				   struct phy_device *phy)
{
	struct rtl8371c_priv *priv = ds->priv;
	int ret;

	if (!dsa_is_user_port(ds, port))
		return 0;

	dev_info(priv->dev, "port_enable port=%d\n", port);
	mutex_lock(&priv->config_mutex);
	ret = rtl8371c_port_set_enabled(priv, port, true);
	if (!ret)
		priv->ports[port].enable = true;
	mutex_unlock(&priv->config_mutex);

	return ret;
}

static void rtl8371c_sw_port_disable(struct dsa_switch *ds, int port)
{
	struct rtl8371c_priv *priv = ds->priv;

	if (!dsa_is_user_port(ds, port))
		return;

	dev_info(priv->dev, "port_disable port=%d\n", port);
	mutex_lock(&priv->config_mutex);

	if (!rtl8371c_port_set_enabled(priv, port, false))
		priv->ports[port].enable = false;

	mutex_unlock(&priv->config_mutex);
}

static void rtl8371c_sw_stp_state_set(struct dsa_switch *ds, int port,
				      u8 state)
{
	struct rtl8371c_priv *priv = ds->priv;
	u8 stp_state;

	if (dsa_is_unused_port(ds, port))
		return;

	switch (state) {
	case BR_STATE_DISABLED:
		stp_state = 0;
		break;
	case BR_STATE_BLOCKING:
	case BR_STATE_LISTENING:
		stp_state = 1;
		break;
	case BR_STATE_LEARNING:
		stp_state = 2;
		break;
	case BR_STATE_FORWARDING:
	default:
		stp_state = 3;
		break;
	}

	mutex_lock(&priv->config_mutex);
	rtl8371c_stp_state_set(priv, port, stp_state);
	mutex_unlock(&priv->config_mutex);
}

static int rtl8371c_sw_port_bridge_join(struct dsa_switch *ds, int port,
					struct dsa_bridge bridge,
					bool *tx_fwd_offload,
					struct netlink_ext_ack *extack)
{
	struct rtl8371c_priv *priv = ds->priv;
	u32 original_masks[RTL8371C_NUM_PORTS];
	bool restore_port[RTL8371C_NUM_PORTS] = { false };
	u32 original_portmask;
	u32 portmask_tmp;
	u32 portmask;
	int ret;
	int i;

	mutex_lock(&priv->config_mutex);
	ret = rtl8371c_isolation_get(priv, port, &portmask);
	if (ret)
		goto out_unlock;
	original_portmask = portmask;

	for (i = 0; i < RTL8371C_NUM_PORTS; i++) {
		if (i == port)
			continue;
		if (dsa_port_bridge_dev_get(dsa_to_port(ds, i)) != bridge.dev)
			continue;

		ret = rtl8371c_isolation_get(priv, i, &portmask_tmp);
		if (ret)
			goto rollback;
		original_masks[i] = portmask_tmp;
		restore_port[i] = true;
		portmask_tmp |= BIT(port);
		ret = rtl8371c_isolation_set(priv, i, portmask_tmp);
		if (ret)
			goto rollback;
		portmask |= BIT(i);
	}

	ret = rtl8371c_isolation_set(priv, port, portmask);
	if (ret)
		goto rollback;

	mutex_unlock(&priv->config_mutex);
	ret = dsa_tag_8021q_bridge_join(ds, port, bridge, tx_fwd_offload,
					extack);
	if (!ret)
		return 0;

	mutex_lock(&priv->config_mutex);
	goto rollback;

rollback:
	for (i = 0; i < RTL8371C_NUM_PORTS; i++) {
		if (restore_port[i])
			rtl8371c_isolation_set(priv, i, original_masks[i]);
	}
	rtl8371c_isolation_set(priv, port, original_portmask);
out_unlock:
	mutex_unlock(&priv->config_mutex);
	return ret;
}

static void rtl8371c_sw_port_bridge_leave(struct dsa_switch *ds, int port,
					  struct dsa_bridge bridge)
{
	struct rtl8371c_priv *priv = ds->priv;
	u32 portmask_tmp;
	u32 portmask;
	int i;

	dsa_tag_8021q_bridge_leave(ds, port, bridge);
	mutex_lock(&priv->config_mutex);
	if (rtl8371c_isolation_get(priv, port, &portmask))
		goto out;

	for (i = 0; i < RTL8371C_NUM_PORTS; i++) {
		if (i == port)
			continue;
		if (dsa_port_bridge_dev_get(dsa_to_port(ds, i)) != bridge.dev)
			continue;
		if (rtl8371c_isolation_get(priv, i, &portmask_tmp))
			continue;
		portmask_tmp &= ~BIT(port);
		rtl8371c_isolation_set(priv, i, portmask_tmp);
		portmask &= ~BIT(i);
	}

	rtl8371c_isolation_set(priv, port, portmask);
out:
	mutex_unlock(&priv->config_mutex);
}

static u16 rtl8371c_sw_l2_vid(u16 vid, struct dsa_db db)
{
	if (vid)
		return vid;

	switch (db.type) {
	case DSA_DB_PORT:
		return dsa_tag_8021q_standalone_vid(db.dp);
	case DSA_DB_BRIDGE:
		return dsa_tag_8021q_bridge_vid(db.bridge.num);
	default:
		return 0;
	}
}

static int rtl8371c_sw_port_fdb_add(struct dsa_switch *ds, int port,
				    const unsigned char *addr, u16 vid,
				    struct dsa_db db)
{
	struct rtl8371c_priv *priv = ds->priv;
	int ret;

	if (db.type != DSA_DB_PORT && db.type != DSA_DB_BRIDGE)
		return -EOPNOTSUPP;
	vid = rtl8371c_sw_l2_vid(vid, db);

	mutex_lock(&priv->config_mutex);
	ret = rtl8371c_fdb_add(priv, addr, vid, port, true);
	mutex_unlock(&priv->config_mutex);
	return ret;
}

static int rtl8371c_sw_port_fdb_del(struct dsa_switch *ds, int port,
				    const unsigned char *addr, u16 vid,
				    struct dsa_db db)
{
	struct rtl8371c_priv *priv = ds->priv;
	int ret;

	if (db.type != DSA_DB_PORT && db.type != DSA_DB_BRIDGE)
		return -EOPNOTSUPP;
	if (dsa_fdb_present_in_other_db(ds, port, addr, vid, db))
		return 0;
	vid = rtl8371c_sw_l2_vid(vid, db);

	mutex_lock(&priv->config_mutex);
	ret = rtl8371c_fdb_del(priv, addr, vid);
	mutex_unlock(&priv->config_mutex);
	return ret;
}

static int rtl8371c_sw_port_fdb_dump(struct dsa_switch *ds, int port,
				     dsa_fdb_dump_cb_t *cb, void *data)
{
	struct rtl8371c_priv *priv = ds->priv;
	struct rtl8371c_fdb_entry entry;
	u16 address = 0;
	int ret;
	int i;

	mutex_lock(&priv->config_mutex);
	for (i = 0; i < 4096; i++) {
		ret = rtl8371c_fdb_next(priv, &address, port, &entry);
		if (ret == -ENOENT) {
			ret = 0;
			break;
		}
		if (ret)
			break;
		ret = cb(entry.mac, entry.vid, entry.is_static, data);
		if (ret || address == 0xfff)
			break;
		address++;
	}
	mutex_unlock(&priv->config_mutex);
	return ret;
}

static int rtl8371c_sw_port_mdb_add(struct dsa_switch *ds, int port,
				    const struct switchdev_obj_port_mdb *mdb,
				    struct dsa_db db)
{
	struct rtl8371c_priv *priv = ds->priv;
	u16 vid = mdb->vid;
	int ret;

	if (db.type != DSA_DB_PORT && db.type != DSA_DB_BRIDGE)
		return -EOPNOTSUPP;
	vid = rtl8371c_sw_l2_vid(vid, db);

	mutex_lock(&priv->config_mutex);
	ret = rtl8371c_mdb_add(priv, mdb->addr, vid, port);
	mutex_unlock(&priv->config_mutex);
	return ret;
}

static int rtl8371c_sw_port_mdb_del(struct dsa_switch *ds, int port,
				    const struct switchdev_obj_port_mdb *mdb,
				    struct dsa_db db)
{
	struct rtl8371c_priv *priv = ds->priv;
	u16 vid = mdb->vid;
	int ret;

	if (db.type != DSA_DB_PORT && db.type != DSA_DB_BRIDGE)
		return -EOPNOTSUPP;
	if (dsa_mdb_present_in_other_db(ds, port, mdb, db))
		return 0;
	vid = rtl8371c_sw_l2_vid(vid, db);

	mutex_lock(&priv->config_mutex);
	ret = rtl8371c_mdb_del(priv, mdb->addr, vid, port);
	mutex_unlock(&priv->config_mutex);
	return ret;
}

static void rtl8371c_sw_port_fast_age(struct dsa_switch *ds, int port)
{
	struct rtl8371c_priv *priv = ds->priv;
	int ret;

	mutex_lock(&priv->config_mutex);
	ret = rtl8371c_fdb_flush(priv, port);
	mutex_unlock(&priv->config_mutex);
	if (ret)
		dev_err(priv->dev, "failed to fast-age port %d: %d\n", port,
			ret);
}

static int rtl8371c_sw_port_vlan_filtering(struct dsa_switch *ds, int port,
					   bool vlan_filtering,
					   struct netlink_ext_ack *extack)
{
	struct rtl8371c_priv *priv = ds->priv;
	int ret;

	if (!dsa_is_user_port(ds, port))
		return 0;

	mutex_lock(&priv->config_mutex);
	ret = rtl8371c_vlan_commit_pvid(priv, port, vlan_filtering);
	mutex_unlock(&priv->config_mutex);

	return ret;
}

static int rtl8371c_sw_port_vlan_add(struct dsa_switch *ds, int port,
				     const struct switchdev_obj_port_vlan *vlan,
				     struct netlink_ext_ack *extack)
{
	struct rtl8371c_priv *priv = ds->priv;
	const struct rtl8371c_port_info *info;
	struct rtl8371c_vlan entry;
	struct rtl8371c_vlan original;
	bool old_pvid_configured = false;
	u16 old_pvid = 0;
	int physical;
	int ret;

	if (vid_is_dsa_8021q(vlan->vid)) {
		NL_SET_ERR_MSG_MOD(extack,
				   "VLAN range 3072-4095 is reserved for DSA tag_8021q");
		return -EBUSY;
	}

	info = rtl8371c_get_port_info(port);
	if (!info)
		return -EINVAL;
	physical = info->physical_port;
	dev_dbg(priv->dev, "vlan_add port=%d physical=%d vid=%u\n",
		port, physical, vlan->vid);
	mutex_lock(&priv->config_mutex);

	ret = rtl8371c_vlan_get(priv, vlan->vid, &entry);
	if (ret)
		goto out;
	original = entry;
	entry.member |= BIT(physical);
	if (dsa_is_cpu_port(ds, port))
		entry.untag &= ~BIT(physical);
	else if (vlan->flags & BRIDGE_VLAN_INFO_UNTAGGED)
		entry.untag |= BIT(physical);
	else
		entry.untag &= ~BIT(physical);
	entry.ivl = true;

	ret = rtl8371c_vlan_set(priv, vlan->vid, &entry);
	if (ret)
		goto out;

	if (dsa_is_user_port(ds, port)) {
		old_pvid = priv->ports[port].pvid;
		old_pvid_configured = priv->ports[port].pvid_configured;

		if (vlan->flags & BRIDGE_VLAN_INFO_PVID) {
			priv->ports[port].pvid = vlan->vid;
			priv->ports[port].pvid_configured = true;
		} else if (priv->ports[port].pvid_configured &&
			   priv->ports[port].pvid == vlan->vid) {
			priv->ports[port].pvid = 0;
			priv->ports[port].pvid_configured = false;
		}

		if (dsa_port_is_vlan_filtering(dsa_to_port(ds, port)))
			ret = rtl8371c_vlan_commit_pvid(priv, port, true);
		if (ret) {
			priv->ports[port].pvid = old_pvid;
			priv->ports[port].pvid_configured =
				old_pvid_configured;
			rtl8371c_vlan_set(priv, vlan->vid, &original);
		}
	}

out:
	mutex_unlock(&priv->config_mutex);
	return ret;
}

static int rtl8371c_sw_port_vlan_del(struct dsa_switch *ds, int port,
				     const struct switchdev_obj_port_vlan *vlan)
{
	struct rtl8371c_priv *priv = ds->priv;
	const struct rtl8371c_port_info *info;
	struct rtl8371c_vlan entry;
	struct rtl8371c_vlan original;
	bool old_pvid_configured = false;
	u16 old_pvid = 0;
	int physical;
	int ret;

	info = rtl8371c_get_port_info(port);
	if (!info)
		return -EINVAL;
	physical = info->physical_port;
	dev_dbg(priv->dev, "vlan_del port=%d physical=%d vid=%u\n",
		port, physical, vlan->vid);
	mutex_lock(&priv->config_mutex);

	ret = rtl8371c_vlan_get(priv, vlan->vid, &entry);
	if (ret)
		goto out;
	original = entry;

	entry.member &= ~BIT(physical);
	entry.untag &= ~BIT(physical);
	ret = rtl8371c_vlan_set(priv, vlan->vid, &entry);
	if (ret)
		goto out;

	if (dsa_is_user_port(ds, port)) {
		old_pvid = priv->ports[port].pvid;
		old_pvid_configured = priv->ports[port].pvid_configured;

		if (priv->ports[port].pvid_configured &&
		    priv->ports[port].pvid == vlan->vid) {
			priv->ports[port].pvid = 0;
			priv->ports[port].pvid_configured = false;
		}

		if (dsa_port_is_vlan_filtering(dsa_to_port(ds, port)))
			ret = rtl8371c_vlan_commit_pvid(priv, port, true);
		if (ret) {
			priv->ports[port].pvid = old_pvid;
			priv->ports[port].pvid_configured =
				old_pvid_configured;
			rtl8371c_vlan_set(priv, vlan->vid, &original);
		}
	}

out:
	mutex_unlock(&priv->config_mutex);
	return ret;
}

static void rtl8371c_phylink_get_caps(struct dsa_switch *ds, int port,
				      struct phylink_config *config)
{
	if (port < RTL8371C_NUM_PORTS) {
		__set_bit(PHY_INTERFACE_MODE_INTERNAL,
			  config->supported_interfaces);
		__set_bit(PHY_INTERFACE_MODE_GMII,
			  config->supported_interfaces);
		config->mac_capabilities = MAC_ASYM_PAUSE | MAC_SYM_PAUSE |
					   MAC_10 | MAC_100 | MAC_1000FD |
					   MAC_2500FD;
		return;
	}

	__set_bit(PHY_INTERFACE_MODE_2500BASEX,
		  config->supported_interfaces);
	__set_bit(PHY_INTERFACE_MODE_USXGMII,
		  config->supported_interfaces);
	config->mac_capabilities = MAC_ASYM_PAUSE | MAC_SYM_PAUSE |
				   MAC_1000FD | MAC_2500FD | MAC_10000FD;
}

static void rtl8371c_phylink_mac_config(struct phylink_config *config,
					unsigned int mode,
					const struct phylink_link_state *state)
{
	/* CPU port interface programming is done in setup(). */
}

static void rtl8371c_phylink_mac_link_down(struct phylink_config *config,
					   unsigned int mode,
					   phy_interface_t interface)
{
	struct dsa_port *dp = dsa_phylink_to_port(config);
	struct rtl8371c_priv *priv = dp->ds->priv;
	int port = dp->index;

	if (port >= RTL8371C_NUM_PORTS)
		return;

	dev_info(priv->dev, "phylink mac_link_down port=%d\n", port);
	rtl8371c_port_set_mac(priv, port, SPEED_UNKNOWN, DUPLEX_HALF,
			      false, false, false);
}

static void rtl8371c_phylink_mac_link_up(struct phylink_config *config,
					 struct phy_device *phydev,
					 unsigned int mode,
					 phy_interface_t interface,
					 int speed, int duplex,
					 bool tx_pause, bool rx_pause)
{
	struct dsa_port *dp = dsa_phylink_to_port(config);
	struct rtl8371c_priv *priv = dp->ds->priv;
	int port = dp->index;

	if (port >= RTL8371C_NUM_PORTS)
		return;

	dev_info(priv->dev,
		 "phylink mac_link_up port=%d speed=%d duplex=%d pause=%d/%d\n",
		 port, speed, duplex, tx_pause, rx_pause);
	rtl8371c_port_set_mac(priv, port, speed, duplex, true, tx_pause,
			      rx_pause);
}

static const struct phylink_mac_ops rtl8371c_phylink_mac_ops = {
	.mac_config = rtl8371c_phylink_mac_config,
	.mac_link_down = rtl8371c_phylink_mac_link_down,
	.mac_link_up = rtl8371c_phylink_mac_link_up,
};

static const struct dsa_switch_ops rtl8371c_switch_ops = {
	.get_tag_protocol = rtl8371c_get_tag_protocol,
	.setup = rtl8371c_setup,
	.teardown = rtl8371c_teardown,
	.get_strings = rtl8371c_sw_get_strings,
	.phy_read = rtl8371c_sw_phy_read,
	.phy_write = rtl8371c_sw_phy_write,
	.get_ethtool_stats = rtl8371c_sw_get_ethtool_stats,
	.get_sset_count = rtl8371c_get_sset_count,
	.port_enable = rtl8371c_sw_port_enable,
	.port_disable = rtl8371c_sw_port_disable,
	.port_stp_state_set = rtl8371c_sw_stp_state_set,
	.port_bridge_join = rtl8371c_sw_port_bridge_join,
	.port_bridge_leave = rtl8371c_sw_port_bridge_leave,
	.port_fdb_add = rtl8371c_sw_port_fdb_add,
	.port_fdb_del = rtl8371c_sw_port_fdb_del,
	.port_fdb_dump = rtl8371c_sw_port_fdb_dump,
	.port_mdb_add = rtl8371c_sw_port_mdb_add,
	.port_mdb_del = rtl8371c_sw_port_mdb_del,
	.port_fast_age = rtl8371c_sw_port_fast_age,
	.port_vlan_filtering = rtl8371c_sw_port_vlan_filtering,
	.port_vlan_add = rtl8371c_sw_port_vlan_add,
	.port_vlan_del = rtl8371c_sw_port_vlan_del,
	.tag_8021q_vlan_add = rtl8371c_tag_8021q_vlan_add,
	.tag_8021q_vlan_del = rtl8371c_tag_8021q_vlan_del,
	.phylink_get_caps = rtl8371c_phylink_get_caps,
};

int rtl8371c_dsa_register(struct rtl8371c_priv *priv)
{
	struct dsa_switch *ds;

	ds = devm_kzalloc(priv->dev, sizeof(*ds), GFP_KERNEL);
	if (!ds)
		return -ENOMEM;

	ds->dev = priv->dev;
	ds->num_ports = RTL8371C_EXT_PORT1 + 1;
	ds->priv = priv;
	ds->ops = &rtl8371c_switch_ops;
	ds->phylink_mac_ops = &rtl8371c_phylink_mac_ops;

	priv->ds = ds;
	priv->num_ports = ds->num_ports;

	return dsa_register_switch(ds);
}
