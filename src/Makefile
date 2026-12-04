# SPDX-License-Identifier: GPL-2.0-only
#
# Build notes for the RTL8371C DSA driver.
#
# To build inside the kernel tree, drop the files into
#   drivers/net/dsa/realtek/
# and add the CONFIG / Makefile lines below.

obj-$(CONFIG_NET_DSA_REALTEK_RTL8371C) += rtl8371c.o
rtl8371c-y := rtl8371c_mdio.o rtl8371c_dsa.o rtl8371c_phy.o \
	      rtl8371c_table.o rtl8371c_l2.o rtl8371c_switch.o \
	      rtl8371c_cpu.o rtl8371c_init.o rtl8371c_mib.o
