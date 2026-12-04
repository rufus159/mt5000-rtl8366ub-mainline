#!/bin/sh
# ============================================================
# MT5000 日志轮转：/overlay/logs/syslog.log 超过 50MB 轮转
# 保留最近 3 个历史文件，防止写满 overlay
# cron: 0 * * * * /usr/bin/logrotate-mt5000.sh
# ============================================================

LOG=/overlay/logs/syslog.log
MAX=52428800          # 50 MB
KEEP=3

[ -f "$LOG" ] || exit 0

SIZE=$(stat -c %s "$LOG" 2>/dev/null || echo 0)
if [ "$SIZE" -gt "$MAX" ]; then
    mv "$LOG" "$LOG.$(date +%Y%m%d-%H%M%S)" 2>/dev/null
    /etc/init.d/logpersist restart 2>/dev/null
    logger -t logrotate "rotated syslog.log (${SIZE} bytes)"
fi

# 只保留最近 KEEP 个
ls -1t /overlay/logs/syslog.log.* 2>/dev/null | tail -n +$((KEEP + 1)) | while read -r f; do
    rm -f "$f"
done
