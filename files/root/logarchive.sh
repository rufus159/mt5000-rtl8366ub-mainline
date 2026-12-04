#!/bin/sh
# ============================================================
# MT5000 调试日志归档脚本 (ImmortalWrt)
#
# 采集 dmesg(内核/驱动) + logread(系统) + 状态快照，
# 打包到本地 /root/logarchive/；若配置了 NAS，再经 SSH 免密上传。
#
# 部署：/root/logarchive.sh
# cron：/etc/crontabs/root 里加  */30 * * * * /root/logarchive.sh
#
# ★ 想上传到 NAS，需要三步：
#   1. 在路由器上生成密钥：dropbearkey -t ed25519 -f /root/.ssh/id_ed25519
#      导出公钥：dropbearkey -y -f /root/.ssh/id_ed25519 | grep "^ssh-" > /tmp/k.pub
#   2. 把公钥追加到 NAS 的 ~/.ssh/authorized_keys
#   3. 填下面的 NAS_HOST / NAS_USER / NAS_DIR
#   未填则只做本地归档（本地保留 KEEP 份，不会丢）
# ============================================================

PATH=/usr/bin:/bin:/sbin:/usr/sbin

# ---- 配置区（留空 = 只本地归档，不上传）----
NAS_HOST=''            # 例如 '192.168.1.100'
NAS_PORT='22'
NAS_USER=''            # 例如 'youruser'
NAS_DIR=''             # 例如 '/volume1/logs/mt5000'
KEY=/root/.ssh/id_ed25519

LOCAL=/root/logarchive
PENDING=$LOCAL/pending
LOCK=/var/run/logarchive.lock
RUNLOG=$LOCAL/run.log
KEEP=8

TS=$(date '+%Y%m%d-%H%M%S')
NAME=mt5000-$TS
WORK=/tmp/logarchive.$TS

mkdir -p "$LOCAL" "$PENDING" "$WORK"

# --- 并发保护：同一时刻只允许一个实例 ---
exec 9>"$LOCK"
flock -n 9 || { echo "$(date '+%F %T') skip: another instance" >> "$RUNLOG"; exit 0; }

echo "=== ARCHIVE META ===" > "$WORK/MANIFEST.txt"
echo "archive_name: $NAME" >> "$WORK/MANIFEST.txt"
echo "archive_time: $(date '+%Y-%m-%d %H:%M:%S %Z')" >> "$WORK/MANIFEST.txt"
echo "uptime_sec: $(cat /proc/uptime | awk '{print $1}')" >> "$WORK/MANIFEST.txt"
echo "hostname: $(cat /proc/sys/kernel/hostname)" >> "$WORK/MANIFEST.txt"
echo "version: $(grep DISTRIB_DESCRIPTION /etc/openwrt_release 2>/dev/null)" >> "$WORK/MANIFEST.txt"
echo "kernel: $(uname -a)" >> "$WORK/MANIFEST.txt"
echo "note: dmesg timestamps are relative to boot; absolute = archive_time - uptime_sec + dmesg_offset" >> "$WORK/MANIFEST.txt"

# --- 1. 内核日志（含 RTL8366UB Link Up/Down 等链路事件）---
dmesg > "$WORK/dmesg.txt" 2>&1

# --- 2. 系统日志（logd 环形缓冲全量）---
logread > "$WORK/syslog.txt" 2>&1

# --- 3. 状态快照（便于复盘当时链路/流量/PPE 状态）---
{
  echo "=== 采集时间 ==="; date '+%Y-%m-%d %H:%M:%S %Z'
  echo "=== uptime ==="; cat /proc/uptime
  echo "=== 接口 carrier/operstate/mtu ==="
  for i in lan1 lan2 lan3 lan4 br-lan pppoe-wan eth1; do
    [ -d /sys/class/net/$i ] || continue
    printf "  %-10s carrier=%s oper=%s mtu=%s\n" "$i" \
      "$(cat /sys/class/net/$i/carrier 2>/dev/null)" \
      "$(cat /sys/class/net/$i/operstate 2>/dev/null)" \
      "$(cat /sys/class/net/$i/mtu 2>/dev/null)"
  done
  echo "=== 接口统计 ==="
  for i in lan1 lan2 br-lan pppoe-wan eth1; do
    [ -d /sys/class/net/$i ] || continue
    echo "  [$i] rx_pkts=$(cat /sys/class/net/$i/statistics/rx_packets 2>/dev/null) \
rx_err=$(cat /sys/class/net/$i/statistics/rx_errors 2>/dev/null) \
rx_drop=$(cat /sys/class/net/$i/statistics/rx_dropped 2>/dev/null) \
tx_pkts=$(cat /sys/class/net/$i/statistics/tx_packets 2>/dev/null)"
  done
  echo "=== 链路速率（sysfs）==="
  for i in lan1 lan2; do
    [ -d /sys/class/net/$i ] || continue
    echo "  [$i] speed=$(cat /sys/class/net/$i/speed 2>/dev/null) duplex=$(cat /sys/class/net/$i/duplex 2>/dev/null) carrier=$(cat /sys/class/net/$i/carrier 2>/dev/null)"
  done
  echo "=== PPE debugfs (条目数) ==="
  for d in /sys/kernel/debug/ppe0 /sys/kernel/debug/ppe1; do
    [ -d "$d" ] && echo "  [$d] entries=$(wc -l < $d/entries 2>/dev/null) bind=$(wc -l < $d/bind 2>/dev/null)"
  done
  echo "=== 温度 ==="; cat /sys/class/thermal/thermal_zone*/temp 2>/dev/null
  echo "=== 内存 ==="; free 2>/dev/null
  echo "=== WAN 地址 ==="; ifstatus wan 2>/dev/null | grep -E '"address"|"ipaddr"' | head -4
} > "$WORK/snapshot.txt" 2>&1

# --- 4. 打包并放入本地队列 ---
tar -czf "$LOCAL/$NAME.tar.gz" -C "$WORK" MANIFEST.txt dmesg.txt syslog.txt snapshot.txt
cp "$LOCAL/$NAME.tar.gz" "$PENDING/$NAME.tar.gz"
rm -rf "$WORK"

# --- 5. 上传 pending 队列（NAS 未配置则跳过；不可达则保留，下次重传）---
if [ -z "$NAS_HOST" ] || [ -z "$NAS_USER" ] || [ -z "$NAS_DIR" ]; then
  echo "$(date '+%F %T') archived=local-only (NAS not configured) pending=$(ls -1 "$PENDING"/mt5000-*.tar.gz 2>/dev/null | wc -l)" >> "$RUNLOG"
  # 本地仅保留最近 KEEP 份
  ls -1t "$LOCAL"/mt5000-*.tar.gz 2>/dev/null | tail -n +$((KEEP+1)) | while read f; do rm -f "$f"; done
  exit 0
fi

UPLOADED=0
for f in "$PENDING"/mt5000-*.tar.gz; do
  [ -f "$f" ] || continue
  if timeout 25 scp -P "$NAS_PORT" -i "$KEY" -o StrictHostKeyChecking=no \
      "$f" "$NAS_USER@$NAS_HOST:$NAS_DIR/" >/dev/null 2>&1; then
    rm -f "$f"
    UPLOADED=$((UPLOADED+1))
  else
    break
  fi
done

# --- 6. 本地仅保留最近 KEEP 份（NAS 为准，本地兜底）---
ls -1t "$LOCAL"/mt5000-*.tar.gz 2>/dev/null | tail -n +$((KEEP+1)) | while read f; do rm -f "$f"; done

PENDING_N=$(ls -1 "$PENDING"/mt5000-*.tar.gz 2>/dev/null | wc -l)
echo "$(date '+%F %T') archived=$UPLOADED pending=$PENDING_N" >> "$RUNLOG"
