#!/bin/sh
# ============================================================
# 把 GL-MT5000 (RTL8366UB) 补丁应用到 ImmortalWrt 源码树
#
# 用法:
#   ./apply-patches.sh /path/to/immortalwrt
#
# 前提:
#   - 目标目录是 ImmortalWrt 源码（含 target/ 与 scripts/）
#   - 已 checkout 基线 commit 4765b657625ec5bbda74b44400465fe043802b30
#     （2026-11-05，内核 6.18.60）
# ============================================================
set -e

SRC=${1:?用法: $0 <immortalwrt 源码目录>}
HERE=$(cd "$(dirname "$0")/.." && pwd)
BASE=4765b657625ec5bbda74b44400465fe043802b30

cd "$SRC"

# --- 基本检查 ---
[ -d target/linux ] && [ -d scripts ] || {
    echo "错误: $SRC 看起来不是 OpenWrt/ImmortalWrt 源码树" >&2
    exit 1
}

HEAD=$(git rev-parse HEAD 2>/dev/null || echo unknown)
if [ "$HEAD" != "$BASE" ]; then
    echo "警告: 当前 HEAD = ${HEAD:0:12}"
    echo "      建议基线 = ${BASE:0:12}"
    echo "      继续执行，但补丁可能因上下文变化而失败。"
    echo
fi

# --- 1. 内核补丁 ---
echo "[1/5] 复制内核补丁到 target/linux/generic/pending-6.18/"
cp "$HERE"/patches/kernel/*.patch target/linux/generic/pending-6.18/

# --- 2. 设备树 ---
echo "[2/5] 复制设备树到 target/linux/mediatek/dts/"
cp "$HERE"/patches/dts/*.dts target/linux/mediatek/dts/

# --- 3. 上游文件修改（config / board.d / filogic.mk / 其他平台 patch 行号同步）---
echo "[3/5] 应用上游文件修改"
if git apply --check "$HERE"/patches/upstream-modifications.patch 2>/dev/null; then
    git apply "$HERE"/patches/upstream-modifications.patch
    echo "      OK"
else
    echo "      直接应用失败，尝试 3-way 合并..." >&2
    git apply -3 "$HERE"/patches/upstream-modifications.patch
fi

# --- 4. 日志体系（可选组件：本地持久化 + 守夜采样 + 轮转 + 可选 NAS 转发）---
if [ -d "$HERE/files" ]; then
    echo "[4/5] 复制日志体系到 files/"
    mkdir -p "$SRC/files"
    cp -a "$HERE/files/." "$SRC/files/"
else
    echo "[4/5] 跳过：未找到 files/"
fi

# --- 5. 配置 ---
echo "[5/5] 写入构建配置（seed）"
cp "$HERE"/config/mt5000.seed .config
make defconfig >/dev/null
grep -q '^CONFIG_TARGET_mediatek_filogic_DEVICE_glinet_gl-mt5000=y' .config \
    && echo "      设备已选中: glinet_gl-mt5000" \
    || { echo "错误: 配置里未选中 GL-MT5000" >&2; exit 1; }

cat <<EOF

完成。接下来：

  cd $SRC
  make -j\$(nproc) download
  make -j\$(nproc)

产物：
  bin/targets/mediatek/filogic/
    immortalwrt-mediatek-filogic-glinet_gl-mt5000-squashfs-sysupgrade.bin

注意：
  - 首次全量编译约 40-60 分钟（4 核约 1.5 小时）
  - 若 llvm-bpf 并行编译失败，参考 README「构建树接入方式」里的
    MT5000_LOCAL_BPF_HOST_CLANG=1 规避方法
EOF
