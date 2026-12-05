#!/bin/sh
# ============================================================
# MT5000 日志持久化：等 debugfs 就绪 -> 开驱动 dynamic debug
#                     -> logread -f 流式落盘到 overlay
# 由 /etc/init.d/logpersist 以 procd 服务方式拉起
# ============================================================

# 1) 确保 crontab 完整（sysupgrade 会保留旧 /etc/crontabs/root，可能缺新增条目）
CRON=/etc/crontabs/root
changed=0
for entry in "*/15 * * * * /root/watch.sh" "0 * * * * /usr/bin/logrotate-mt5000.sh" "*/30 * * * * /root/logarchive.sh"; do
    if ! grep -qF "$entry" "$CRON" 2>/dev/null; then
        echo "$entry" >> "$CRON"
        changed=1
    fi
done
[ "$changed" = "1" ] && /etc/init.d/cron restart 2>/dev/null

# 2) 等 debugfs 挂载（最多 30 秒）
i=0
while [ $i -lt 30 ]; do
    if [ -e /sys/kernel/debug/dynamic_debug/control ]; then
        break
    fi
    mkdir -p /sys/kernel/debug 2>/dev/null
    mount -t debugfs none /sys/kernel/debug 2>/dev/null
    sleep 1
    i=$((i + 1))
done

# 3) 开启 rtl8371c 驱动的 dynamic debug（dev_dbg 才会输出）
DD=/sys/kernel/debug/dynamic_debug/control
if [ -e "$DD" ]; then
    echo 'file rtl8371c_*.c +p' > "$DD" 2>/dev/null
    n=$(grep -c "rtl8371c" "$DD" 2>/dev/null)
    logger -t logpersist "dynamic_debug enabled for rtl8371c (entries=$n)"
else
    logger -t logpersist "dynamic_debug control not found, dev_dbg stays off"
fi

# 4) 先导出 logd 缓冲区里已有的日志（关键：本服务启动前已发生的开机事件
#    如 PHY 建链/Link is Up，否则 logread -f 只从末尾跟随会漏掉），再流式跟随
mkdir -p /overlay/logs
logger -t logpersist "starting logread -> /overlay/logs/syslog.log"
logread >> /overlay/logs/syslog.log 2>/dev/null
exec logread -f >> /overlay/logs/syslog.log 2>&1
