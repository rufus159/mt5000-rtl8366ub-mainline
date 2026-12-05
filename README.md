# GL-MT5000 · RTL8366UB 去 SDK 化 DSA 驱动

> **说明**：本人非专业开发者，本项目由 **WorkBuddy** 通过大模型辅助进行测试与论证完成。
> 感谢 WorkBuddy，感谢国内大模型的免费额度。
>
> 本项目**仅供测试**，不发布固件二进制，请勿用于生产环境。刷机有变砖风险，
> 操作前请阅读 [`docs/刷机与恢复指南.md`](docs/刷机与恢复指南.md)。

> **状态：驱动已写完、编译通过、实机跑通并完成多项验证（2026-12-04）。** 详见 [PLAN.md](PLAN.md) 与下方「验证进展」。

为 GL.iNet GL-MT5000（MT7987 SoC + RTL8366UB / 内部代号 RTL8371C 交换芯片）编写一个
**不依赖 Realtek vendor SDK** 的 DSA 驱动，代码对齐 Linux 主线框架
（DSA / phylink / regmap / phylib），不携带任何 Realtek 受限内容。

**代码按主线规范写，是为了「可读、可被理解、将来可能被采纳」；但本项目定位是
独立 out-of-tree 项目，不追求进入 OpenWrt 主线。** 原因见下节。

## 项目定位：为什么做独立项目

2026-12-04 做过一次路线研判，结论是**不进主线**，理由如下（事实，非情绪）：

1. **OpenWrt PR #24237 已经接近合入**：GL.iNet 官方提交，5 个月、58 条 review、
   **3 个 APPROVED**（含 realtek 方向 maintainer `dmtpascoal`，实测通过并给
   `Reviewed-by` + `Tested-by`），`mergeable: true`。
2. **PR 的驱动是 vendor SDK 整理版**：`795-10` 内含 19 个文件
   （`rtl8366ub_core/reg/port/init/phy/l2/mib/table/switch/cpu/dsa`），112 KB。
   本项目是 10 个文件的去 SDK 重写版（`rtl8371c_*`），**两者是替代关系，主线只会留一个**。
3. **窗口已基本关闭**：一旦 PR 合入，mainline 就"一设备一驱动"定型，重写版进主线的概率极低
   （Linux 社区对"推翻既有驱动重写"非常保守）。
4. **本项目真正的价值不在"是否在主线里"**，而在于：统一间接访问锁（P0 根因修复）、
   完整调试日志体系、以及一套可复现的验证方法论——这些在 vendor 版里没有。

因此本项目选择：**保持独立、完整保留技术，不为了进主线而牺牲设计。**

## 与 OpenWrt PR #24237 的关系

| | PR #24237（GL.iNet 官方） | 本项目 |
|---|---|---|
| 驱动形态 | vendor SDK 整理版，19 文件 `rtl8366ub_*` | 去 SDK 重写，10 文件 `rtl8371c_*` |
| 规模 | 112,416 B | 114,311 B |
| 并发保护 | 4 把独立 mutex（原厂结构） | **1 把统一锁 `map_lock`** |
| 调试日志 | 无 | dev_dbg/dev_info 分层 + 本地/NAS 持久化 |
| 主线状态 | **3 approve，接近合入** | out-of-tree，不进主线 |
| 已知问题 | `vbid=-1` ethernet reset（未修复） | 同场景 120 s 四路并发零异常 |

**如何选择**：

- 想要**「官方维护、会被主线跟进的固件」** → 用 PR #24237 合入后的版本，别用本项目
- 想要**「统一锁 + 调试日志 + 更接近 mainline 的代码结构」** → 用本项目
- 两者**功能重叠，不要混用**（同一个设备的两个驱动实现）

本项目不试图取代 PR #24237，也不评价其质量——它已经过充分 review，是合格的实现。
本项目的存在理由是**不同的取舍**：用 mainline 风格换取可读性，用统一锁换取并发安全。

## 为什么做这个

这不是单方面的技术偏好——**OpenWrt 的 DSA/realtek 方向维护者 Jonas Jelonek
（`jonasjelonek`）在 PR #24237 上明确表达过**（2026-07，原文）：

> "This hides a **massive and ugly Realtek vendor driver** in a device support commit.
> Is there really a need for this driver?"
>
> "Still, I don't like the idea of just copying this massive driver from Realtek into
> OpenWrt. This will just become a maintenance burden.
> **It should be possible to extend the upstream `realtek` DSA driver instead.**"

也就是说，**mainline 内部认为正确方向是「扩展/重写」，而不是复制 vendor 驱动**。
本项目就按这个方向实现。

同代芯片 RTL8372N 已由 [kubrickfr/openwrt-be9300](https://github.com/kubrickfr/openwrt-be9300)
示范「去 SDK 化」可行（已合并、有完整测试数据）；针对 RTL8366UB 的同类工作，**据我们检索**此前无人落地。

> ⚠️ **如实说明差异**：Jonas 建议的是「扩展上游 `rtl8366rb` 驱动」，而本项目是
> **独立新建 `rtl8371c` 驱动**。精神一致（不复制 vendor 驱动），路径不同（新建而非扩展）。
> 这也是它难以直接进主线的原因之一（见「项目定位」）。

## 本仓库与旧仓库的关系

| 仓库 | 路线 | 状态 |
| --- | --- | --- |
| [rufus159/mt5000-immortalwrt](https://github.com/rufus159/mt5000-immortalwrt) | vendor SDK（GL 官方驱动 + 我们的增量） | **可用回退**：P0 根因已修、设备正常使用 |
| 本仓库 | 去 SDK 化重写（对齐主线） | **驱动完成，实机验证通过**（仍属早期验证，勿用于生产） |

两条路线并行、互不阻塞。去 SDK 化驱动已在实机跑通基本交换与 WAN；若后续验证出问题，随时回退到 vendor SDK 路线。

## 我们手里的资产

> ⚠️ **更正（2026-12-05）**：本文早期版本写「SDK 是别人没有的资产」——**这个说法不准确，已修正**。
> GL.iNet 的 vendor SDK 已随 OpenWrt **PR #24237 公开**（`795-10`，112 KB，任何人可下载）。
> 真正的资产不是寄存器表本身，而是下面几项。

- **实测校准过的寄存器表**：`rtl8371c_regmap.h` 的 160 个符号并非照抄 SDK，而是从 SDK 提取后
  逐项在实机上验证语义（例如 `0x1fbe` 是 per-port egress mode、`0x3084` 是 PVID 基址）。
  SDK 给地址，但不告诉你哪些真的生效、边界在哪。
- **P0 根因定位与统一锁修复**：vendor SDK 用 4 把独立 mutex 保护同一共享窗口，OCP/MIB/L2 序列
  可互相插入 → 坏读 → 假掉线。这条因果链是**我们定位并修复**的，SDK 里没有。
- **验证方法论**：如「判断流量是否穿越 DSA 必须用 `ethtool -S`，不能用 sysfs」
  「VLAN 表必须包含所有成员端口（含 `br-lan self`）」「`vlan_filtering` 必须先配表再开」——
  踩坑换来的，公开资料里查不到。
- **参考实现**：kubrickfr 的 RTL8372N 去 SDK 化驱动（同代芯片，框架可借鉴）。

## 验证进展（2026-12-04）

### 已验证

- **编译通过**：驱动 9 个对象全部编译成功（`rtl8371c_mdio/dsa/phy/table/l2/switch/cpu/init/mib`），
  内核编译与全量 `make` 均 `BUILD_EXIT=0`；固件 sysupgrade 正常生成。
  编译期修复 1 处：`regmap_read` 需 `unsigned int *`，表数据用局部变量中转。
- **首次实机跑通**：刷机后 dmesg 出现 `found RTL8371C switch (id 0x8366)`、
  `DSA: tree 0 setup`、`RTL8371C probe succeeded (num_ports=18)`——16 位 regmap 间接访问、
  芯片检测、DSA 注册、reset GPIO、CPU port HSGMII 配置全部正常。
  （首次 probe 的 `-517` = EPROBE_DEFER，内核重试后成功，属正常机制。）
- **内部 PHY 绑定**：`lan1/lan2` 由私有 `Realtek RTL8371C internal PHY` 驱动绑定，
  四口 carrier 全 1、全 2.5G。
- **WAN 可用**：PPPoE 自动拨号成功、获取公网地址，说明 DSA tagger / VLAN / CPU 转发路径正确。
- **MIB 统计**：`ethtool -S lan1` 能读到 `ifInOctets`/`ifOutOctets`/`ifInUcastPkts` 等
  硬件每端口计数器（0005 增量已迁移）。
- **吞吐基线 = vendor 基线**：重建双 VM 穿越拓扑（alpine 192.168.1.16 ↔ 编译 VM 192.168.1.15，
  双向分别 20 s / 4 流），正反向均 **2.35 Gbits/sec**，与 vendor 固件完全一致。
  硬件 MIB 计数验证流量确实穿越 DSA（打流 5.48 GB 对应 `lan2 in` +6.17 GB /
  `lan1 out` +6.17 GB，一进一出）。
- **P0 根因修复内置**：统一锁在架构层面落地——`map_lock` 统一间接窗口 + `map_nolock`
  供已持锁序列内部使用（对应主线 rtl83xx 的 `rtl83xx_lock`/`map_nolock`），
  vendor SDK 四把独立 mutex 造成的坏读根因从设计上消除。
- **6 分钟复合压力零 P0**：双向各 3 轮 × 60 s 满载打流（每轮 2.35 G、16.4 GB）
  + 高频 `ethtool -S` MIB 轮询（模拟 vendor 时代会与 OCP 序列冲突的负载），
  每 30 s 采样 `Link is Down` 始终 = 2（开机 PHY 协商值），全程零新增、无自发翻转。
- **PCI 直通拓扑复测（2026-12-04，最干净的一次穿越验证）**：把飞牛 NAS 第二块
  I226-V 网卡（PCI `02:00.0`）整块 `vfio-pci` 直通给 alpine VM 独占，形成
  `alpine(.226) → I226 → 天问(有线桥接) → MT5000 LAN2 → DSA → LAN1 → eno1 → 编译VM(.15)`，
  避免了此前 NAS 双网口桥接造成的二层环路。结果：
  - 单向 20 s / 4 流：正反双向均 **2.35 Gbits/sec**；
  - **双向同时满载 90 s**：正向 2.34 G + 反向 2.33 G（各 24.5 GB），合计约 **4.67 Gbps**，
    相当于 2.5G 全双工线速跑满；
  - 硬件 MIB 精确对应：`lan1 out` +27.7 GB / `lan2 in` +27.7 GB（一进一出），
    证明流量确实穿越 DSA 而非旁路；
  - 全程 6 次采样（每 15 s）`Link is Down` 恒为 5，**零新增**，四口 carrier 全 1。
- **bridge/VLAN/STP/FDB/MDB 回调实测**（2026-12-04，临时 `bridge` 工具从 OpenWrt 24.10
  `ip-bridge.ipk` 提取到 `/tmp` 运行，测后删除，未改固件配方）：
  - `vlan_filtering` 开关、`bridge vlan add/del` VLAN 100/200 → VLAN 表正确，dmesg 无错，
    `port_vlan_filtering`/`port_vlan_add`/`port_vlan_del` 回调链工作。
  - `brctl stp br-lan on/off` → lan1/lan2 正常进入 forwarding，`port_stp_state_set` 回调工作。
  - `bridge fdb show` → 动态学习正常（lan1/lan2 均有 MAC）；静态 FDB add/del（默认 VLAN）成功。
  - `bridge mdb add/del`（开启 bridge `multicast_snooping` 后）→ 显示 `offload` 标志，
    证明 `port_mdb_add/del` 回调已把组播条目下发硬件。
- **ethtool 能力核对**：`ethtool -i/-a/-k` 正常，2.5G full、pause 自协商、`rx/tx-vlan-offload: off [fixed]`
  （DSA tag_8021q 方案预期）；MIB 走 `ethtool -S`（每口 22 项），sysfs `statistics/*` 只计过 CPU 的流量，
  两者口径差异符合硬件直通 + PPE 卸载的正常表现。
- **真实网线拔插（2026-12-04 21:11，人工配合）**：拔下 MT5000 LAN1 网线并保持 57 秒再插回，
  后台 1 秒轮询脚本完整捕获全过程：
  - 拔线瞬间：`lan1 carrier 1→0`、`speed=-1`、dmesg `lan1: Link is Down`（+1 条）；
  - 插回瞬间：`lan1 carrier 0→1`、`speed=2500`、dmesg `lan1: Link is Up - 2.5Gbps/Full - flow control rx/tx`；
  - 全程 `lan2` 恒为 carrier=1 / 2500Mbps，**零自发翻转**（P0 未复发）；
  - 恢复后四口全 up/2500，PPPoE 保持在线，NAS 与跨 VM 均 0% 丢包。

### 仍在测试中 / 未验证

- **P0 长窗口稳定性**：本驱动不带 debugfs 观测口（无 `bad_resolved`/`serial_mdio`），
  只能靠 dmesg `Link is Down` 计数 + carrier 稳定性判断；目前仅数分钟，开机阶段 2 条
  Link Down 属 PHY 协商（与 vendor 固件一致），需 24–72h 长窗口确认无自发翻转。
- **MTU 不可调（已确认的限制，与 vendor 0006 缺陷相同）**：`ip link set lan1 mtu 2000`
  返回 `SIOCSIFMTU: Invalid argument`，用户口 MTU 锁死 1500。原因：本驱动未实现
  `port_max_mtu`/`port_change_mtu` 回调（与 vendor SDK 同样的缺口）。后续需补这两个回调
  或明确声明 MTU 固定 1500。
- **一次未复现的重启**：测试中曾在「已加 VLAN 100/200 后开 `vlan_filtering`」并连续写
  `multicast_router` 时发生一次重启；随后受控复现相同顺序（含单独写 `multicast_router`）
  **未再触发**（uptime 连续），pstore/ramoops 无记录，判断为偶发竞态或外部因素，
  暂不归因于驱动 bug，但保留观察。
- **VLAN tagged 帧转发：完整验证通过（2026-12-04）**。三项测试：
  1. **VLAN 100 内互通**：alpine(`eth0.100`) ↔ 编译VM(`enp7s0.100`) 端到端打流
     **939 Mbits/sec / 1.09 GB**（受 alpine 千兆口限制），硬件 MIB `lan2 in` +1.235 GB、
     `lan1 out` +1.235 GB 精确一进一出，证明 tagged 流量穿越 DSA；
  2. **VLAN 隔离**：两端配同一网段（192.168.100.x）但分属 VLAN 100 / VLAN 200，ping **0/3 不通**；
  3. **VLAN 表动态增删**：表内无 VLAN 200 时 0/3 不通；`bridge vlan add vid 200` 加入后
     立即 **4/4 通**（0.84 ms），证明 `port_vlan_add`/`port_vlan_del` 回调实时生效。
  **关键前提**：所有相关端口（含 `br-lan` 的 self）都必须加入该 VLAN，否则入口端口非成员会被丢弃。
  早前两次失败均为配置错误（漏配 lan2 侧成员），非驱动缺陷。
  注意：`vlan_filtering=0` 时硬件仍按 VLAN 表转发，但**不做未配置 VLAN 的丢弃**；
  需要严格隔离时应同时开启 `vlan_filtering`。
- **VLAN 吞吐达线速 + 天问 WAN 口桥接验证（2026-12-04）**：把天问与 MT5000 的连线从天问 LAN1
  改到**天问 WAN 口**（有线桥接模式），alpine 移到天问 LAN1（2.5G），全链路恢复 2.5G 后复测：
  - VLAN 100 tagged 打流 **2.35 Gbits/sec / 4.10 GB**（15 s / 4 流），与 untagged 同期数值一致；
  - 硬件 MIB `lan2 in` +4.63 GB、`lan1 out` +4.63 GB，精确一进一出；
  - 证明**天问有线桥接的 WAN 口可正常透传 VLAN tag**，且 VLAN 转发无性能损失。
  天问硬件：5 口 = 1 WAN + 4 LAN，**仅 WAN 与 LAN1 为 2.5G**，其余 3 个 LAN 为 1G。
- **并发压力测试（对照 OpenWrt PR #24237 已知 bug，2026-12-04）**：
  PR 讨论中 PEPITO82 报告过 ethernet reset——`net eth0: could not decode source port:
  src=-1 switch=-1 vbid=-1 vid=1081 (from the rtl8366ub 8021q tagger)`，2 秒后 FE/QDMA/PPE/GMAC
  寄存器全 dump、eth0/eth1 link down、warm reset 失败。该问题**至今未被修复**。
  本驱动（统一间接访问锁）在等价甚至更激进的并发场景下实测：
  **VLAN 表高频增删（VLAN 200 反复 add/del）+ MIB 高频读（ethtool -S 循环）+ FDB 转储循环
  + VLAN 100 tagged 打流 32.8 GB / 2.35 Gbits/sec，持续 120 秒**，结果
  **`decode` 错误增量 0、`Link is Down` 增量 0、吞吐无掉速**。
  这为「共享间接访问窗口缺统一串行化」是同类故障根因提供了强对照证据
  （但**不等于证明** PR 的 bug 必然同源——两者代码路径不同，需在 PR 代码上复现才能定论）。
- **吞吐上限由最慢链路决定（实测对照）**：alpine 直通口曾因插在天问的 **1G LAN 口**而协商到 1000Mbps，
  此时穿越 MT5000 的单向吞吐为 **941 Mbits/sec**；改接到 **天问 LAN1（2.5G）** 后，同一测试条件
  （15 s / 4 流，alpine → 编译VM）即回到 **2.35 Gbits/sec / 4.11 GB**，
  硬件 MIB `lan2 in` +4.63 GB、`lan1 out` +4.63 GB 精确对应。
  说明该数值上限完全由链路速率决定，与驱动无关。
- **串口 UART、24–72h 长窗口** 未测（真实网线拔插已于 2026-12-04 完成，见上）。

## 从源码复现（给想自己编译测试的人）

仓库内含**可直接应用**的补丁与配置：

| 路径 | 内容 | 目标位置 |
|---|---|---|
| `patches/kernel/*.patch` | 5 个内核补丁 | `target/linux/generic/pending-6.18/` |
| `patches/dts/*.dts` | 设备树 | `target/linux/mediatek/dts/` |
| `patches/upstream-modifications.patch` | 上游文件修改（config / board.d / filogic.mk / 其他平台 patch 行号同步） | 直接 `git apply` |
| `files/` | 日志体系（本地持久化 / 轮转 / 守夜采样 / 可选 NAS 转发） | `$SRC/files/` |
| `config/mt5000.seed` | 最小构建配置 | `.config` |
| `scripts/apply-patches.sh` | 一键应用脚本 | — |

### 步骤

```bash
git clone https://github.com/immortalwrt/immortalwrt.git
cd immortalwrt
git checkout 4765b657625ec5bbda74b44400465fe043802b30   # 关键：必须对齐基线

/path/to/mt5000-rtl8366ub-mainline/scripts/apply-patches.sh "$PWD"

make -j$(nproc) download
make -j$(nproc)
```

产物：

```
bin/targets/mediatek/filogic/immortalwrt-mediatek-filogic-glinet_gl-mt5000-squashfs-sysupgrade.bin
```

### ⚠️ 重要提示

> **详细刷机步骤、分区备份、U-Boot/串口救援流程见 [`docs/刷机与恢复指南.md`](docs/刷机与恢复指南.md)。**

- **仅供测试，未做完整回归**。这是个人测试项目，不要用于生产环境。
- **刷机有变砖风险**。务必先 `sysupgrade -b /tmp/backup.tar.gz` 备份，并确认能进
  U-Boot recovery（MT5000 支持 TFTP 恢复）。
- **基线必须对齐**。补丁是对 `4765b65` 生成的，`git apply` 失败多半是基线不对，
  换基线后需要手动 rebase。
- **已知限制**：
  - 用户口 MTU 固定 1500（`port_max_mtu` 已实现，`port_change_mtu` 未实现，
    `ip link set mtu` 会返回 Invalid argument）
  - `vlan_filtering` 切换属于高危操作：**必须先配好 VLAN 表再开**，否则会切断
    LAN 侧 untagged 流量（本项目实测踩过，需重启恢复）
- **首次编译耗时**：4 核约 40–90 分钟；`llvm-bpf` 并行失败时参考下文
  `MT5000_LOCAL_BPF_HOST_CLANG=1`。

## 维护与内核升级（out-of-tree 的代价）

独立项目最大的成本是**跟内核升级**。本项目用「补丁形式」而非 fork 整树，把成本压到最低。

### 为什么用补丁而不是 fork

- fork 整树（约 18 GB）每次上游更新都要 merge，冲突面巨大
- 补丁只要 6 个文件 + 1 个 DTS + 1 个 diff，冲突面小、易 rebase
- 别人也能一键应用到自己的树（见「从源码复现」）

### 内核大版本升级时怎么做

```sh
# 1. 在新基线上应用
/path/to/repo/scripts/apply-patches.sh "$PWD"

# 2. 若 git apply 失败（上下文漂移），用 --reject 看具体冲突
git apply --reject patches/kernel/795-10-*.patch
# 检查生成的 *.rej，手工合并后再 git apply --continue
```

升级时**最容易坏的地方**（优先检查）：

| 位置 | 原因 |
|---|---|
| `dsa_switch_ops` 成员 | 内核常增删回调（如 `port_vlan_filtering`、`conduit` 相关） |
| `phylink_mac_ops` | `phy_interface_t` 枚举/签名变动 |
| `dsa_tag_8021q_register()` | 签名与 `max_num_bridges` 语义 |
| `ethtool_ops` / `devlink` | 统计与能力上报接口改动 |
| `struct phy_device` | `read_status` 用到的字段 |

### 升级后的最小验证清单

不要只看"编译过了"，至少跑这 4 项：

```sh
# 1. 交换机 probe 成功
dmesg | grep -iE "rtl8371c|RTL8371C" | head

# 2. 端口 up + 速率正确
for p in lan1 lan2; do echo "$p: $(cat /sys/class/net/$p/carrier)/$(cat /sys/class/net/$p/speed)"; done

# 3. 流量真的过交换机 —— 必须看 ethtool MIB，不能看 sysfs
ethtool -S lan1 | grep -E "ifInOctets|ifOutOctets"

# 4. P0 回归检查
grep -E "link [01]->[01]" /overlay/logs/syslog.log | tail
```

### 维护承诺（诚实版）

- **不承诺**跟进每一个内核版本
- **已验证基线**：Linux **6.18.60** / ImmortalWrt `4765b657625ec5bbda74b44400465fe043802b30`
- 其他版本「应该能编译」，但**未验证**
- 新内核编译失败可以提 issue，但**不保证及时修**——这是个人项目，不是产品

## 固件基线（2026-12-04 调试固件）

| 项 | 值 |
|---|---|
| **上游基线 commit** | `4765b657625ec5bbda74b44400465fe043802b30`（2026-11-05 12:06:13 +0800） |
| 该 commit 标题 | `rockchip: add missing usbdp driver for rk3576 devices` |
| **内核版本** | Linux **6.18.60** |
| **目标平台** | `mediatek` / `filogic` |
| **设备** | `glinet_gl-mt5000`（`CONFIG_TARGET_mediatek_filogic_DEVICE_glinet_gl-mt5000=y`） |
| **固件标识** | `ImmortalWrt SNAPSHOT r0-4765b65`（`r0-` + 基线前 8 位） |
| 产物 | `immortalwrt-mediatek-filogic-glinet_gl-mt5000-squashfs-sysupgrade.bin` 14,561,599 B |

### 本地新增补丁

全部位于 `target/linux/generic/pending-6.18/`（DTS 除外）：

| 文件 | 大小 | 作用 | 早期编号 |
|---|---|---|---|
| `795-10-net-dsa-realtek-add-rtl8366ub.patch` | 114 KB | RTL8366UB DSA 驱动主体（含 MIB、VLAN、bridge/STP/FDB、`get_stats64`、`port_max_mtu`） | 0001/0005/0006 |
| `795-11-net-mediatek-use-native-dsa-special-tags.patch` | 2.4 KB | mediatek 平台使用原生 DSA special tag 判定 | 0002 |
| `795-12-net-dsa-rtl8366ub-debounce-phy-link-state.patch` | 3.3 KB | PHY link 状态去抖（P0 workaround） | 0007 |
| `795-13-net-dsa-rtl8366ub-unify-indirect-access-serialization.patch` | 11.7 KB | **统一间接访问锁（P0 根因修复）** | 0008 |
| `999-90-net-mediatek-rtl8366ub-ppe-offload.patch` | 8.9 KB | MediaTek PPE 硬件卸载 | 0003 |
| `target/linux/mediatek/dts/mt7987a-glinet-gl-mt5000.dts` | 4.7 KB | 设备树（含交换机节点、端口映射） | 0004 |

### 修改的上游文件

- `target/linux/generic/config-6.18`、`target/linux/mediatek/filogic/config-6.18`
  （后者加 `CONFIG_NET_DSA_REALTEK_RTL8366UB=y`，覆盖 generic 的 `not set`）
- `target/linux/mediatek/filogic/base-files/etc/board.d/02_network`（LAN/WAN 口映射）
- `target/linux/mediatek/filogic/base-files/lib/upgrade/platform.sh`（sysupgrade 支持）
- `target/linux/mediatek/image/filogic.mk`（镜像定义）
- 若干其他平台的 DSA patch（`bcm53xx`/`ipq40xx`/`qualcommax`/`ramips`/`realtek`，
  因 PR #24237 涉及通用 DSA 代码而同步改动）

### 统一锁确实在最终固件中

`map_nolock` 出现于 7 个驱动文件（`cpu` 10 处、`phy` 10 处、`table` 13 处等），
`rtl8371c_phy.c` 文件头注释明确写明：

> …we hold map_lock across the sequence and use map_nolock inside, which is the same
> "unified lock + nolock twin" design as mainline rtl83xx…

即 P0 根因修复已内置，不依赖运行时开关。

### 构建树接入方式（VM 192.168.1.15）

保留 `CONFIG_NET_DSA_REALTEK_RTL8366UB` 符号不变，仅把 `drivers/net/dsa/realtek/Makefile`
的 `rtl8366ub-objs` 换成 `rtl8371c-objs`；tagger（795-11）与 dsa.h 常量（795-10）原样复用。
vendor Makefile 备份在 VM `/home/ub/realtek-Makefile.vendor.bak`。回退 vendor 路线：
恢复该备份 + 删 `rtl8371c*.c/h` + clean 内核重编。

## 调试日志体系（2026-12-04 构建）

为长期观察现场问题，本仓库提供一套日志组件，放在 **`files/`** 目录。
OpenWrt 构建时会把 `files/` 内容复制进固件 rootfs，**所以编译即自带**
（`scripts/apply-patches.sh` 也会自动复制）。

> ⚠️ **哪些开箱即用、哪些要自己配**（如实说明）：
>
> | 组件 | 文件 | 默认状态 |
> |---|---|---|
> | 驱动调试日志（dev_dbg/dev_info） | `src/rtl8371c_*.c` | ✅ 自带 |
> | dynamic debug 自动开启 + 本地落盘 | `files/usr/bin/logpersist.sh` | ✅ 自带 |
> | `logd` 缓冲加大到 2048 KB | `files/etc/uci-defaults/97-mt5000-debug` | ✅ 自带 |
> | 日志轮转（50 MB × 3 份 / 每小时） | `files/usr/bin/logrotate-mt5000.sh` | ✅ 自带 |
> | 守夜采样（每 15 分钟） | `files/root/watch.sh` | ✅ 自带 |
> | 本地归档（每 30 分钟 tar） | `files/root/logarchive.sh` | ✅ 自带（**只存本地**） |
> | **NAS 实时转发** | `files/etc/uci-defaults/98-mt5000-log-remote` | **❌ 默认禁用**（`NAS_IP=''`） |
> | **NAS 归档上传** | `files/root/logarchive.sh` 配置区 | **❌ 默认禁用**（`NAS_*=''`） |
>
> 也就是说：**固件会自己记日志到 `/overlay/logs/`，零配置可用**；
> 「传到 NAS」因为每个人的服务器地址不同，**留空禁用，需要你自己填**。
> 作者的正式固件填的是 `192.168.1.10`，仓库版为通用性移除了具体地址。

### 1. 驱动调试日志（内核级）

`rtl8371c` 驱动新增以下输出：

| 位置 | 级别 | 内容 |
|---|---|---|
| `phy.c` `read_status` | `dev_dbg` | 每次 PHY 读取的 `resolved` 原始值（如 `resolved=0x0c35`） |
| `phy.c` `read_status` | `dev_info` | link 翻转 `link 1->0 (resolved=0x....)`、速率变化 `speed 2500->1000` |
| `phy.c` `read_status` | `dev_warn` | OCP 读失败（P0 相关异常） |
| `dsa.c` `mac_link_up/down` | `dev_info` | phylink 判定 `port/speed/duplex/pause` |
| `dsa.c` `port_enable/disable` | `dev_info` | 用户口开关 |
| `dsa.c` `port_vlan_add/del` | `dev_dbg` | VLAN 表操作 `port/physical/vid` |

`dev_dbg` 默认关闭，由 `/usr/bin/logpersist.sh` 在启动时通过 dynamic debug
自动开启（`echo 'file rtl8371c_*.c +p' > /sys/kernel/debug/dynamic_debug/control`）。
需要关闭时执行 `echo 'file rtl8371c_*.c -p' > .../control`。

### 2. 路由器本地持久化

- 服务 `/etc/init.d/logpersist`（procd，开机自启）→ `/usr/bin/logpersist.sh`
- 内容：等 debugfs 就绪 → 开 dynamic debug → `logread -f` 流式写入
  `/overlay/logs/syslog.log`（overlay 可用 ~7 GB）
- `logd` 缓冲加大到 **2048 KB**（`97-mt5000-debug` 设置），防突发日志被覆盖
- 轮转 `/usr/bin/logrotate-mt5000.sh`（每小时 cron）：超 **50 MB** 轮转，保留 **3** 份

### 3. NAS 归档（可选，默认关闭）

两个脚本都预留了配置区，**留空则自动禁用（不影响本地日志）**：

- **实时转发**：`98-mt5000-log-remote` 的 `NAS_IP` → `logd` 以 UDP 514 转发 syslog；
  服务端需能接收 UDP syslog（rsyslog 示例见该脚本头部）
- **快照上传**：`logarchive.sh` 的 `NAS_HOST` / `NAS_USER` / `NAS_DIR` → 每 30 分钟打包
  `dmesg + logread + 状态快照`，经 SSH 免密上传。需自行生成密钥：
  ```sh
  dropbearkey -t ed25519 -f /root/.ssh/id_ed25519
  dropbearkey -y -f /root/.ssh/id_ed25519 | grep '^ssh-' >> <NAS>:/path/to/authorized_keys
  ```
- **守夜采样**（`watch.sh`，每 15 分钟）不受影响：它只写本地，由 logd 顺带转发

> 作者环境的实际值为 NAS `192.168.1.10:514`、目录 `/vol1/1000/logs/mt5000-syslog/`；
> 仓库版已替换为空值，**请填自己的地址**。

查看方式：

```sh
# 路由器本地
tail -f /overlay/logs/syslog.log
grep MT5000_WATCH /overlay/logs/syslog.log | tail -20
grep -E "link [01]->[01]|speed [0-9]+->[0-9]+" /overlay/logs/syslog.log

# 开机时确认 dynamic debug 是否生效
dmesg | grep logpersist
ls /sys/kernel/debug/dynamic_debug/control && grep rtl8371c /sys/kernel/debug/dynamic_debug/control | head
```

#### 判断「链路有没有翻过」要用 carrier_changes，不能用 dmesg

`dmesg` 是固定大小的环形缓冲（本机 `log_buf_len=2M`），而 PHY 调试日志约 **24 MB/天**——
**跑十几个小时后，开机那几条 `Link is Up` 就会被冲掉**，`dmesg | grep -c "Link is Down"` 会归零，
看起来像"从没掉过线"，实际只是查不到了。

正确判据是内核的累计计数器（**不掉电不清零**）：

```sh
cat /sys/class/net/lan1/carrier_changes   # lan1 累计 carrier 变化次数
cat /sys/class/net/lan2/carrier_changes
cat /sys/class/net/eth1/carrier_changes   # WAN
```

`watch.sh` 每 15 分钟把这几个值记进 `MT5000_WATCH` 行（字段 `cc1` / `cc2` / `cce`）：

```
MT5000_WATCH uptime=49956 lan1=1/2500 lan2=1/2500 cc1=3 cc2=1 cce=1 linkdown=0 linkup=0 load=0.03 temp=71019
                                                       ↑ 只要这三个不增长，就说明整段窗口没翻过链路
```

> 注：开机时 `lan1` 通常会有 2–3 次（PHY 协商：down→up→down→up），`lan2` 约 1 次，属正常。
> 真正的 P0 复发表现为**运行中这些值继续增长**。

另外 `logpersist` 启动时会先用 `logread` 把 logd 缓冲区里已有的日志全量导出一次，
再转 `logread -f` 跟随——否则开机前十几秒的内核事件（正是 PHY 建链那几条）会被漏掉。

### 实测数据（2026-12-04 刷机后）

- `read_status` 每口约 **1 条/秒**，两用户口合计 ~2 条/秒
- 日志文件增长约 **270 字节/秒 ≈ 23 MB/天**（低于 50 MB 轮转阈值，约 2 天轮转一次）
- 开机后 `resolved=0x3adc`（link up, 2500M full）稳定不变；协商阶段可见 `0x3002`→`0x38c0`→`0x3adc` 的变化
- 库中样例：
  ```
  kern.info  phylink mac_link_up port=0 speed=2500 duplex=1 pause=1/1
  kern.info  link 0->1 (resolved=0x3adc)
  kern.debug read_status addr=0 resolved=0x3adc
  ```

### ⚠️ sysupgrade 会保留旧 crontab

`/etc/crontabs/root` 属于 sysupgrade 保留项，升级后用的是**旧版本**，`files/` 里新增的
cron 条目（如 logrotate）不会自动出现。因此 `/usr/bin/logpersist.sh` 启动时会做一次幂等补全：

```sh
for entry in "*/15 * * * * /root/watch.sh" "0 * * * * /usr/bin/logrotate-mt5000.sh" \
             "*/30 * * * * /root/logarchive.sh"; do
    grep -qF "$entry" /etc/crontabs/root || echo "$entry" >> /etc/crontabs/root
done
```

以后新增 cron 条目，记得同步加进这段清单。

## 原则

- **不发布任何固件二进制**，不使用 CI 构建，固件一律本地编译。
- 文中结论严格区分「已验证」与「待验证」，未实测项一律不作结论，请勿用于生产环境。

## 许可证

GPL-2.0（见 [LICENSE](LICENSE)）。
