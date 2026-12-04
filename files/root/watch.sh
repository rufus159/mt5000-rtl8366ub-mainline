#!/bin/sh
# MT5000 长窗口守夜采样：每 15 分钟发一条结构化状态日志
# 由 logpersist 写入 /overlay/logs/syslog.log；若配置了远程转发也会同步到 NAS
# 便于事后 grep 出时间序列，判断 P0 是否复发（carrier 翻转 / Link Down 增长）
d=$(dmesg | grep -ci "Link is Down")
u=$(dmesg | grep -ci "Link is Up")
c1=$(cat /sys/class/net/lan1/carrier 2>/dev/null)
c2=$(cat /sys/class/net/lan2/carrier 2>/dev/null)
s1=$(cat /sys/class/net/lan1/speed 2>/dev/null)
s2=$(cat /sys/class/net/lan2/speed 2>/dev/null)
up=$(cut -d" " -f1 /proc/uptime 2>/dev/null)
lf=$(awk '{print $1}' /proc/loadavg 2>/dev/null)
mt=$(cat /sys/class/thermal/thermal_zone0/temp 2>/dev/null)
logger -t MT5000_WATCH "uptime=${up} lan1=${c1}/${s1} lan2=${c2}/${s2} linkdown=${d} linkup=${u} load=${lf} temp=${mt}"
