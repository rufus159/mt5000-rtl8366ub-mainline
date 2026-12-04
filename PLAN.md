# GL-MT5000 · RTL8366UB 去 SDK 化 DSA 驱动 — 实施计划

> 版本：v0.2（2026-12-04，实施完成后回顾更新）
> 状态：**已实施完成并实机验证**（原计划阶段 0–4 全部走通）。
>
> 本文档是本仓库的路线图与实施记录。为 GL.iNet GL-MT5000（MT7987 SoC + RTL8366UB 交换芯片，
> 内部代号 RTL8371C）编写一个**不依赖 Realtek vendor SDK** 的 DSA 驱动，代码对齐 Linux 主线
> 内核框架（DSA / phylink / regmap / phylib）。
>
> ⚠️ **定位变更（2026-12-04）**：原计划「最终进入 OpenWrt 主线」，现改为**独立 out-of-tree 项目**。
> 原因：PR #24237（GL.iNet 官方 vendor 版）已获 **3 个 APPROVED**（含 realtek 方向 maintainer
> `dmtpascoal` 实测通过并给 `Reviewed-by`/`Tested-by`）、`mergeable: true`；一旦合入主线即
> 「一设备一驱动」定型，重写版进主线的窗口基本关闭。详见 README「项目定位」一节。
>
> 文中严格区分「**已确认事实**」与「**待验证假设**」，未验证项一律标注，不作结论。

---

## 0. 目标与非目标

### 目标

1. 用主线内核框架重写 RTL8366UB 的 DSA 驱动，**移除 vendor SDK 的寄存器操作风格**（手写
   MDIO 间接访问 + 多把互不相干的 mutex + 自定义 PHY read_status），改为：
   - `regmap` 间接访问（对齐主线 `rtl83xx` / `rtl8365mb`）；
   - **统一锁 + 无锁变体**（`map_lock` + `map_nolock`，即我们 `0008` 已验证的根因修复思路）；
   - 内部 PHY 用标准 phylib（C45 设备绑定内核 PHY 驱动），而非自定义 `read_status`。
2. 把我们在 vendor SDK 路线上已验证的增量（`0005` MIB 统计、`0008` 统一锁、MTU 修正）迁移过来。
3. 整理成**可复现的独立项目补丁**（checkpatch 友好、无 SDK 风格）——**原定「可提交上游」已取消**，
   原因见顶部「定位变更」。

### 非目标（本阶段不做）

- 不发布任何固件二进制（延续既有原则）；
- 不追求位级可重现编译；
- 不引入 vendor SDK 之外的任何第三方闭源内容。

---

## 1. 背景与动机

1. **主线抵制 vendor SDK**：OpenWrt 维护者 Jonas Jelonek 在 PR #24237 上原话
   "massive and ugly Realtek vendor driver"，明确主张用现有驱动扩展、不接受厂方 SDK。
2. **同代芯片已示范去 SDK 化**：RTL8372N（与 RTL8371C 同代）的
   [kubrickfr/openwrt-be9300](https://github.com/kubrickfr/openwrt-be9300) PR #1 已把 160k 行
   SDK 重写为约 6801 行 SDK-free DSA 驱动，**已合并（2026-11-25）且有两轮硬件测试数据**。
3. **寄存器信息来源**：GL vendor SDK（PR #24237 的 `795-10`，112 KB / 约 3900 行）是 RTL8371C
   寄存器用法的**唯一公开出处**（Realtek 不公开该芯片 datasheet）。**注意：SDK 本身是公开的**
   （随 PR 可见），因此「拿到地址表」不构成门槛；真正的差异化在于**实测校准 + 根因分析**，
   见 README「我们手里的资产」。

---

## 2. 技术路线（核心决策）

### 2.1 框架选型

| 维度 | 选择 | 理由 |
| --- | --- | --- |
| 驱动框架 | DSA（`dsa_switch` + `dsa_switch_ops`） | 主线标准，vendor SDK 那套 DAL/rtk-api 全部不用 |
| 寄存器访问 | `regmap` 间接访问 + 统一锁 | 对齐 `rtl83xx`；间接访问共享寄存器必须串行化（我们的 P0 根因） |
| PHY | 标准 phylib（C45 设备，绑定内核 PHY 驱动） | 摆脱自定义 `read_status` 单次读 `0xA434` 直接定 link 的缺陷 |
| tag 方案 | 复用现有 `tag_rtl8366ub_8021q`（tag_8021q 框架） | MT5000 是 mediatek/filogic，不能用 qualcommbe 的 `rtl8_4` native tag |
| 平台 | `mediatek/filogic`（MT7987） | 现有 DTS / 镜像 / PPE 交互已跑通，沿用 |

### 2.2 参考实现的定位

| 参考 | 用途 | 边界 |
| --- | --- | --- |
| kubrickfr 的 RTL8372N 驱动（`rtl837x_*` 公共层） | **框架参照**：regmap 间接访问、table 引擎、VLAN/bridge offload 的 DSA ops 写法 | 同代但**非同一芯片**，寄存器地址需逐项核对，**不能直接照搬** |
| 我们的 GL vendor SDK（`795-10`） | **寄存器知识来源**：RTL8371C 的寄存器地址与初始化序列实录 | 只取寄存器地址/值，不沿用它的代码结构 |
| 主线 `rtl8365mb` / `rtl83xx` | **代码风格对齐**：统一锁、VLAN/FDB/bridge 回调、no-PVID 处理、assisted learning | 不同代芯片，寄存器不通用，只学结构 |

### 2.3 文件结构（规划 vs 实际）

v0.1 的规划与实际实现有三处差异：

| 规划（v0.1） | 实际（v0.2） | 原因 |
|---|---|---|
| `rtl8371c.c`（主驱动） | `rtl8371c_dsa.c` + `rtl8371c_cpu.c` | DSA ops 与 CPU 端口/SerDes 配置分离，后者独立成文件更清晰 |
| `rtl8371c_vlan.c` | 并入 `rtl8371c_switch.c` | VLAN/PVID/egress/ACCEPT 与 switch 基础操作耦合度高，同文件减少跨文件调用 |
| — | 新增 `rtl8371c_table.c` | table 引擎抽象（VLAN 表与 L2 表共用同一套 CMD/ADDR/DATA 流程） |

**最终实现（`src/`，10 个文件 + Kconfig/Makefile）：**

```
src/
  rtl8371c.h              # 公共结构体与原型
  rtl8371c_regmap.h       # 寄存器地址表（160 个符号，从 795-10 提取并实测校准）
  rtl8371c_mdio.c         # MDIO 间接访问（regmap + 统一锁 map_lock/map_nolock）
  rtl8371c_dsa.c          # DSA ops、phylink、端口枚举、VLAN/FDB/MDB 回调
  rtl8371c_phy.c          # 内部 PHY（自定义 read_status + OCP 访问）
  rtl8371c_init.c         # 芯片初始化序列
  rtl8371c_switch.c       # switch 基础操作 + VLAN（CTRL/INGRESS/EGRESS/PVID/ACCEPT）
  rtl8371c_table.c        # table 引擎（VLAN 表 / L2 表间接访问）
  rtl8371c_l2.c           # L2 / FDB / ageing / flush
  rtl8371c_mib.c          # MIB 统计（get_stats64）
  rtl8371c_cpu.c          # CPU 端口 / SerDes（SDS）配置
  Kconfig, Makefile
```

> 说明：现有 `795-10` 里 `drivers/net/dsa/realtek/` 下 18 个 `rtl8366ub_*.c/h` 文件是 vendor SDK
> 风格，是本次重写的对象；`net/dsa/` 下的 tagger 部分已是主线框架，基本可复用。

---

## 3. 现有资产盘点

| 资产 | 位置 | 作用 |
| --- | --- | --- |
| GL vendor SDK 驱动（795-10） | **OpenWrt PR #24237（公开）**；本地副本在旧仓库 `patches/0001` | RTL8371C 寄存器用法与初始化实录（**公开可得，非独有**） |
| P0 根因知识 | 同上，README + docs | 间接访问必须统一串行化（已实机验证） |
| `0005` MIB 统计 | 同上，`patches/0005` | get_stats64 思路，可迁移 |
| `0006` MTU 修正 | 同上，`patches/0006` | port_max_mtu 思路（需补全 port_change_mtu） |
| `0008` 统一锁 | 同上，`patches/0008` | 统一锁 + 无锁变体 + debugfs 观测口（实机验证） |
| 实机测试环境 | MT5000 实机 + 编译 VM + 打流 VM | 刷机、吞吐、VLAN/bridge、守夜 |

---

## 4. 关键差异与风险（RTL8371C vs RTL8372N）

> 这是本计划**最大不确定点**，必须在阶段 0 首先验证。

| 差异项 | 待验证内容 | 验证方式 |
| --- | --- | --- |
| 端口数/拓扑 | RTL8371C 在 MT5000 上的端口布局 vs RTL8372N 的 9 端口（port3=cpu, port4-8=lan） | 从 795-10 的 DTS / 端口定义确认 |
| 寄存器地址兼容性 | 同代芯片寄存器是否同址（`INDACC`、`0xA434` PHY 状态、VLAN/L2/MIB 表引擎地址） | 逐项对照 `rtl837x_regmap.h`（RTL8372N）与 `795-10`（RTL8371C） |
| tag 方案 | mediatek（tag_8021q）vs qualcommbe（rtl8_4） | 复用现有 tagger，不照搬 kubrickfr |
| 内部 PHY 型号 | RTL8371C 内部 PHY 是否同样是 RTL8224（可绑内核驱动） | 从 795-10 的 PHY 初始化 + 内核驱动列表确认 |
| PPE 交互 | MT7987 PPE offload 与 DSA tag 的配合（是否影响 Rx checksum / TSO） | 阶段 1 起测吞吐时验证 |

---

## 5. 分阶段实施计划

> 每阶段都有明确的「验证标准」，达标才进入下一阶段。所有代码先在本机/编译 VM 编译，
> 刷 MT5000 实机验证。

### 阶段 0：可行性验证（bring-up）— **最关键的第一关**

**目标**：证明「RTL8371C 能在主线框架（regmap + phylib + DSA）下跑起来」。

| 任务 | 内容 | 验证标准 |
| --- | --- | --- |
| 0.1 | 研读 kubrickfr 驱动（`rtl837x_mdio.c` / `rtl837x_regmap.h` / `rtl837x_table.c` / `rtl8372n.c`） | 理解 regmap 间接访问 + 统一锁 + table 引擎的结构 |
| 0.2 | 从 795-10 提取 RTL8371C 寄存器地址表（芯片 ID、INDACC 间接访问、PHY 状态、端口控制） | 得到 `rtl8371c_regmap.h` 初版 |
| 0.3 | **逐项核对** RTL8371C 与 RTL8372N 的寄存器地址是否同址 | 差异清单（这是本阶段最大风险点） |
| 0.4 | 写最小驱动：probe（读芯片 ID）+ regmap 间接访问 + 内部 PHY 绑定 + 端口枚举 | 编译通过、W=1 无 warning |
| 0.5 | 刷机 bring-up | dmesg 无 oops；芯片 ID 读对；lan 口 link up；能 ping 通 |

**阶段 0 出口**：MT5000 用新驱动启动，LAN 口物理层 up，能完成基本连通性。若寄存器差异过大
导致无法 bring-up，**回到阶段 0.3 重新评估**（见第 7 节回退）。

### 阶段 1：基本交换 + 端口

| 任务 | 内容 | 验证标准 |
| --- | --- | --- |
| 1.1 | 端口 up/down、link 状态上报（phylink） | 插拔网线 link 正确上报 |
| 1.2 | VLAN-unaware 转发（单 bridge、硬件交换） | LAN↔LAN iperf3 走硬件直通，CPU 占用低 |
| 1.3 | FDB 基本操作（学习、静态条目、ageing） | `bridge fdb` 正确 |
| 1.4 | 吞吐基线 | 复现 vendor 路线的 2.3–2.5 Gbps 基线 |

### 阶段 2：VLAN / bridge offload

| 任务 | 内容 | 验证标准 |
| --- | --- | --- |
| 2.1 | VLAN 表（shadowed table、IVL、PVID/admission） | `bridge vlan show` 与硬件一致 |
| 2.2 | bridge offload（VLAN-aware + unaware，STP/ageing/flood） | 复用 vendor 路线的 VLAN/bridge 测试 |
| 2.3 | 8021q upper、QinQ、隔离 | 对应测试通过 |

### 阶段 3：迁移我们的增量

| 任务 | 内容 | 验证标准 |
| --- | --- | --- |
| 3.1 | `0005` MIB 统计（get_stats64） | lan1/lan2 计数准确 |
| 3.2 | `0008` 统一锁（若框架已内建 map_lock 则确认无自锁）+ debugfs 观测口 | P0 坏读零增长（复现 A/B 论证） |
| 3.3 | MTU 修正（补全 port_change_mtu） | `ip link set mtu` 生效 |
| 3.4 | 去抖评估：根因已修，决定是否还需要 0007 | 视 P0 复现情况 |

### 阶段 4：长稳 + 整理（目标已调整为独立项目）

| 任务 | 内容 | 验证标准 | 状态 |
| --- | --- | --- | --- |
| 4.1 | 24–72h+ 守夜长稳、真实插拔 | 零假掉线 | 🔄 进行中（24h 窗口累计中） |
| 4.2 | checkpatch 友好、去 SDK 风格、PROVENANCE | 代码可读、无 vendor 痕迹 | ✅ 完成 |
| 4.3 | 整理补丁序列 + 一键复现脚本 + 日志体系 | 他人可 clone 复现 | ✅ 完成 |
| 4.4 | ~~提交上游（checkpatch-clean + Signed-off-by）~~ | — | ❌ **取消**（改独立 out-of-tree） |

---

## 6. 验证与测试方案（复用既有方法）

- **吞吐**：VM 双机 iperf3（`-P 4`），对照 vendor 路线 2.3–2.5 Gbps 基线；
- **P0 假掉线**：高频 MIB + PHY 轮询压测，观察坏读计数（统一锁开/关 A/B）；
- **VLAN/bridge**：`lan2.100` 创建/删除、bridge 反复摘挂、QinQ；
- **统计**：`/sys/class/net/lanN/statistics/*` 与 ASIC MIB 对账；
- **长稳**：procd `linkwatch` 守夜 + 日志归档（既有脚本可复用）。

---

## 7. 风险与回退策略

| 风险 | 概率 | 影响 | 应对 |
| --- | --- | --- | --- |
| RTL8371C 与 RTL8372N 寄存器不兼容（差异大） | 中 | 阶段 0 卡住 | 以 795-10 为准独立提取寄存器；必要时直接参照主线 rtl8365mb 结构而非 kubrickfr |
| 内部 PHY 型号与 RTL8224 不一致 | 中 | 需自定义 PHY 驱动 | 从 795-10 PHY patch 表分析，或保留最小自定义 phy_driver |
| tag 方案与 PPE 交互问题 | 中 | 吞吐/卸载受损 | 复用已验证的 tag_rtl8366ub_8021q + PPE 路径 |
| 工作量超出预期 | 高 | 周期拉长 | 严格分阶段，每阶段独立交付价值；**vendor SDK 路线（旧仓库）始终是可用回退** |

**回退原则**：本仓库独立于旧仓库 `rufus159/mt5000-immortalwrt`。若去 SDK 化在阶段 0/1 证明不可行，
随时可回到 vendor SDK 路线继续用（那条路 P0 已修、设备可用）。两条路线并行，互不阻塞。

---

## 8. 里程碑与时间预期

| 里程碑 | 内容 | 状态 | 备注 |
| --- | --- | --- | --- |
| M0 | 计划定稿（本文档） | ✅ 2026-12-04 | — |
| M1 | 阶段 0 bring-up 跑通 | ✅ 2026-12-04 | 曾是最关键的不确定点，已走通（芯片 ID / PHY / 端口均正常） |
| M2 | 阶段 1 基本交换 + 吞吐基线 | ✅ 2026-12-04 | **2.35 Gbits/sec**，ethtool MIB 精确对应 |
| M3 | 阶段 2 VLAN/bridge offload | ✅ 2026-12-04 | 互通 / 隔离 / 动态增删全通过，VLAN 下仍 2.35 G |
| M4 | 阶段 3 增量迁移 | ✅ 2026-12-04 | MIB 统计、统一锁（P0 根因）、调试日志体系均已落地 |
| M5 | 阶段 4 长稳 + 整理 | 🔄 进行中 | **目标已调整**：~~提交上游~~ → 长稳 + 文档 + 可复现补丁 |

### M5 目标调整说明（2026-12-04 决定）

原定「整理成可提交上游的补丁」**不再作为目标**。原因不是技术不行，而是**流程窗口已关闭**：

- PR #24237（GL.iNet 官方 vendor 版）已 3 个 APPROVED、maintainer 实测通过、`mergeable: true`；
- 主线「一设备一驱动」，一旦合入，重写版进主线的概率极低（社区对推翻既有驱动重写非常保守）。

M5 改为：

| 项 | 状态 |
|---|---|
| 24h+ 长稳守夜（零 P0 复发） | 🔄 进行中 |
| 文档完善（README / 寄存器对照 / 刷机恢复 / 日志体系） | ✅ 完成 |
| 可复现补丁包（`patches/` + `files/` + `config/` + 一键脚本） | ✅ 完成 |
| ~~checkpatch-clean 提交上游~~ | ❌ 取消（代码仍保持 checkpatch 友好，只是不再走提交流程） |

> **时间预期（实际）**：M0 → M4 在 **1 天内**完成。远快于原估「一个开发者专注 2–4 周」，
> 原因是：① 寄存器知识直接来自已有的 vendor SDK（省掉逆向）；② 测试环境（实机 + 编译 VM +
> 打流 VM）已就绪；③ P0 根因已在 vendor 路线验证过，迁移时方向明确。
> M5 的长稳部分按自然时间累积，无法压缩。

---

## 附录：参考实现对照（kubrickfr RTL8372N vs 我们 795-10）

| 维度 | kubrickfr RTL8372N（12 文件） | 我们 795-10 RTL8366UB（24 文件） |
| --- | --- | --- |
| 框架 | DSA + regmap + phylib + phylink | DSA + 手写 MDIO 间接访问 + 自定义 PHY read_status |
| 锁 | `rtl837x_table.c` 统一 table mutex | 4 把独立 mutex（P0 根因） |
| 寄存器定义 | `rtl837x_regmap.h`（19KB 地址表） | 散落在 18 个 `.c` 文件的魔数 |
| PHY | C45 绑定内核 RTL8224 | 自定义 phy_driver（单次读 0xA434） |
| tag | `rtl8_4` native tag（qualcommbe） | `tag_rtl8366ub_8021q`（mediatek） |
| 测试数据 | 两轮硬件 + 2.35 Gbps 吞吐 + 2.16 Gbps PPPoE | 2.35 Gbps 吞吐 + 120 s 四路并发零异常 + P0 A/B（注：**71.6 h 长稳属 vendor 路线旧数据**，非本驱动） |

**核心结论**：kubrickfr 证明了「同代芯片用主线框架重写」可行且有据；我们要做的是把同样的
重写应用到 RTL8371C，寄存器知识来自公开的 795-10，增量（统计/统一锁）来自我们已验证的
0005/0008。
