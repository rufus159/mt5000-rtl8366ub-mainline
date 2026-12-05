#!/bin/sh
# MT5000 长窗口守夜采样：每 15 分钟发一条结构化状态日志
# 由 logpersist 写入 /overlay/logs/syslog.log；若配置了远程转发也会同步到 NAS
#
# 关键：用 carrier_changes（累计计数，不掉电不清零）判断 P0，而不是 dmesg。
# dmesg 是固定大小的环形缓冲（本机 log_buf_len=2M），debug 日志量约 24MB/天，
# 跑十几个小时后开机记录就会被冲掉，grep 计数会归零 → 产生"零掉线"的假象。
#
# cc1/cc2/cce 是累计 carrier 变化次数，只要它不增长，就说明链路没翻过。
# 每次采样把当前值记进日志，事后 diff 即可确认整段窗口是否有翻转。

c1=$(cat /sys/class/net/lan1/carrier 2>/dev/null)
c2=$(cat /sys/class/net/lan2/carrier 2>/dev/null)
s1=$(cat /sys/class/net/lan1/speed 2>/dev/null)
s2=$(cat /sys/class/net/lan2/speed 2>/dev/null)
# 累计计数（权威判据）
cc1=$(cat /sys/class/net/lan1/carrier_changes 2>/dev/null)
cc2=$(cat /sys/class/net/lan2/carrier_changes 2>/dev/null)
cce=$(cat /sys/class/net/eth1/carrier_changes 2>/dev/null)
# 辅助判据：dmesg 计数（长时间运行后可能被冲掉，仅供参考）
d=$(dmesg | grep -ci "Link is Down")
u=$(dmesg | grep -ci "Link is Up")
up=$(cut -d" " -f1 /proc/uptime 2>/dev/null)
lf=$(awk '{print $1}' /proc/loadavg 2>/dev/null)
mt=$(cat /sys/class/thermal/thermal_zone0/temp 2>/dev/null)
logger -t MT5000_WATCH "uptime=${up} lan1=${c1}/${s1} lan2=${c2}/${s2} cc1=${cc1} cc2=${cc2} cce=${cce} linkdown=${d} linkup=${u} load=${lf} temp=${mt}"
