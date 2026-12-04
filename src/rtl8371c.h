/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * RTL8371C (RTL8366UB) DSA driver — private state and variant.
 *
 * This is a from-scratch, mainline-aligned rewrite. The structure (regmap +
 * a single map_lock + standard phylib) follows the kernel's rtl83xx /
 * rtl8365mb drivers and the RTL8372N rewrite by kubrickfr; the register
 * values and the port layout come from the GL vendor SDK (see regmap.h).
 */
#ifndef __RTL8371C_H__
#define __RTL8371C_H__

#include <linux/if_ether.h>
#include <linux/mutex.h>
#include <linux/phy.h>
#include <linux/regmap.h>

struct device;
struct gpio_desc;
struct mii_bus;
struct dsa_switch;

/*
 * Port layout (from the vendor SDK's port table):
 *   - user ports 0..3 are UTP (internal PHYs); 0 and 1 support 2.5G.
 *   - CPU ports 16 and 17 are the EXT/HSGMII uplinks to the SoC's gmacs.
 *   - port 18 is a further EXT port (unused on the GL-MT5000).
 * DSA registers num_ports = EXT_PORT1 + 1 = 18 (ports 0..17).
 */
#define RTL8371C_NUM_PORTS		4
#define RTL8371C_MAX_LOGICAL_PORT	18
#define RTL8371C_EXT_PORT0		16
#define RTL8371C_EXT_PORT1		17
#define RTL8371C_EXT_PORT2		18

#define RTL8371C_CPU_LOGICAL_PORT	17
#define RTL8371C_CPU_PHYSICAL_PORT	7

enum rtl8371c_port_type {
	RTL8371C_PORT_UTP,
	RTL8371C_PORT_EXT,
};

struct rtl8371c_port_info {
	u8 logical_port;
	u8 physical_port;
	enum rtl8371c_port_type type;
	bool supports_2p5g;
	bool supports_hsgmii;
};

/* Per-user-port VLAN state kept so pvid can be re-committed when VLAN
 * filtering is toggled (mirrors the vendor SDK's rtl8366ub_port).
 */
struct rtl8371c_port {
	bool enable;
	u16 pvid;
	u16 tag_pvid;
	bool pvid_configured;
	bool tag_pvid_configured;
};

struct rtl8371c_vlan {
	u8 member;	/* physical-port member mask */
	u8 untag;	/* physical-port egress-untagged mask */
	u8 fid_msti;
	bool ivl;
};

struct rtl8371c_priv {
	struct device *dev;
	struct mii_bus *bus;
	int mdio_addr;

	struct regmap *map;	/* normal map: takes map_lock per access */
	struct regmap *map_nolock; /* locking-disabled map for sequences */
	/*
	 * map_lock serializes the shared MDIO indirect-access window. This is
	 * the root-cause fix: the vendor SDK had four independent mutexes
	 * (reg/phy/table/mib) which let MIB/L2/CPU sequences interleave with
	 * PHY OCP transactions and corrupt the window (the "P0 fake link-down"
	 * bug). Here a single lock covers every indirect access; multi-step
	 * sequences hold map_lock across the whole sequence and use map_nolock
	 * inside.
	 */
	struct mutex map_lock;
	/* config_mutex guards read-modify-write *logical* sequences (e.g. a
	 * VLAN get -> modify -> set) the same way the vendor SDK used its
	 * reg_mutex. It is independent of map_lock and never nested with it
	 * across a call that would deadlock.
	 */
	struct mutex config_mutex;

	struct gpio_desc *reset;

	u16 id;			/* chip ID read from 0x0004 */
	int cpu_port;

	struct dsa_switch *ds;
	int num_ports;

	struct rtl8371c_port ports[RTL8371C_NUM_PORTS];
};

const struct rtl8371c_port_info *rtl8371c_get_port_info(int port);

/* rtl8371c_mdio.c */
int rtl8371c_detect(struct rtl8371c_priv *priv);
int rtl8371c_dsa_register(struct rtl8371c_priv *priv);

/* rtl8371c_phy.c */
int rtl8371c_phy_read(struct rtl8371c_priv *priv, int port, int reg, u16 *val);
int rtl8371c_phy_write(struct rtl8371c_priv *priv, int port, int reg, u16 val);
int rtl8371c_ocp_read(struct rtl8371c_priv *priv, int port, u16 addr, u16 *val);
int rtl8371c_ocp_write(struct rtl8371c_priv *priv, int port, u16 addr, u16 val);
int rtl8371c_port_set_enabled(struct rtl8371c_priv *priv, int port,
			      bool enabled);
int rtl8371c_port_set_mac(struct rtl8371c_priv *priv, int port, int speed,
			  int duplex, bool link, bool tx_pause, bool rx_pause);
int rtl8371c_port_get_mac_pause(struct rtl8371c_priv *priv, int port,
				bool *tx_pause, bool *rx_pause);
int rtl8371c_phy_driver_register(void);
void rtl8371c_phy_driver_unregister(void);

/* rtl8371c_table.c */
#define RTL8371C_L2_ENTRY_WORDS 5

enum rtl8371c_table_op {
	RTL8371C_TABLE_OP_READ = 0,
	RTL8371C_TABLE_OP_WRITE = 1,
};

enum rtl8371c_l2_method {
	RTL8371C_L2_METHOD_MAC = 0,
	RTL8371C_L2_METHOD_ADDRESS = 1,
	RTL8371C_L2_METHOD_NEXT = 2,
	RTL8371C_L2_METHOD_NEXT_FDB = 3,
	RTL8371C_L2_METHOD_NEXT_MDB = 4,
	RTL8371C_L2_METHOD_NEXT_FDB_PORT = 7,
};

int rtl8371c_table_l2_query(struct rtl8371c_priv *priv,
			    enum rtl8371c_table_op op, u16 *address,
			    enum rtl8371c_l2_method method, u8 port,
			    u16 data[RTL8371C_L2_ENTRY_WORDS]);
int rtl8371c_table_vlan_xfer(struct rtl8371c_priv *priv, bool write, u16 addr,
			     u16 *data, int words);

/* rtl8371c_l2.c */
struct rtl8371c_fdb_entry {
	u8 mac[ETH_ALEN];
	u16 vid;
	u8 port;
	bool is_static;
};

int rtl8371c_l2_setup(struct rtl8371c_priv *priv, int cpu_port);
int rtl8371c_fdb_add(struct rtl8371c_priv *priv, const u8 *mac, u16 vid,
		     u8 port, bool is_static);
int rtl8371c_fdb_del(struct rtl8371c_priv *priv, const u8 *mac, u16 vid);
int rtl8371c_fdb_next(struct rtl8371c_priv *priv, u16 *address, int port,
		      struct rtl8371c_fdb_entry *entry);
int rtl8371c_fdb_flush(struct rtl8371c_priv *priv, int port);
int rtl8371c_mdb_add(struct rtl8371c_priv *priv, const u8 *mac, u16 vid,
		     int port);
int rtl8371c_mdb_del(struct rtl8371c_priv *priv, const u8 *mac, u16 vid,
		     int port);

/* rtl8371c_switch.c */
int rtl8371c_switch_init(struct rtl8371c_priv *priv);
int rtl8371c_isolation_get(struct rtl8371c_priv *priv, int port, u32 *portmask);
int rtl8371c_isolation_set(struct rtl8371c_priv *priv, int port, u32 portmask);
int rtl8371c_stp_state_set(struct rtl8371c_priv *priv, int port, u8 state);
int rtl8371c_vlan_get(struct rtl8371c_priv *priv, u16 vid,
		      struct rtl8371c_vlan *vlan);
int rtl8371c_vlan_set(struct rtl8371c_priv *priv, u16 vid,
		      const struct rtl8371c_vlan *vlan);
int rtl8371c_vlan_set_pvid(struct rtl8371c_priv *priv, int port, u16 vid);
int rtl8371c_vlan_get_pvid(struct rtl8371c_priv *priv, int port, u16 *vid);
int rtl8371c_vlan_set_accept_tagged_only(struct rtl8371c_priv *priv, int port,
					 bool tagged_only);
int rtl8371c_vlan_set_egress_original(struct rtl8371c_priv *priv, int port);
int rtl8371c_vlan_clear_egress_overrides(struct rtl8371c_priv *priv, int port);
int rtl8371c_vlan_get_egress_mode(struct rtl8371c_priv *priv, int port,
				  u16 *mode);
int rtl8371c_vlan_set_filtering(struct rtl8371c_priv *priv, bool enabled);

/* rtl8371c_cpu.c */
int rtl8371c_cpu_port_config(struct rtl8371c_priv *priv, int port,
			     phy_interface_t interface);
int rtl8371c_cpu_tag_enable(struct rtl8371c_priv *priv, int port);
int rtl8371c_cpu_tag_disable(struct rtl8371c_priv *priv, int port);

/* rtl8371c_init.c */
int rtl8371c_hw_init(struct rtl8371c_priv *priv);

/* rtl8371c_mib.c */
int rtl8371c_mib_count(void);
void rtl8371c_mib_get_strings(u8 *data);
void rtl8371c_mib_get_stats(struct rtl8371c_priv *priv, int port, u64 *data);

#endif /* __RTL8371C_H__ */
