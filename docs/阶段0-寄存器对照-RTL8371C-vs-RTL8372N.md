# 寄存器对照：RTL8371C（RTL8366UB） vs RTL8372N

> **第一轮核对**（2026-12-04 上午）：回答 PLAN.md 阶段 0.3 的问题——
> 「同代芯片 RTL8371C 与 RTL8372N 的寄存器是否同址？去 SDK 化驱动能否直接套用
> kubrickfr 的 `rtl837x_regmap.h`？」
>
> **第二轮复核**（2026-12-04 晚，本文）：驱动已完成并通过多项实机验证（吞吐 2.35 G、
> VLAN 互通/隔离/动态增删、6 分钟复合压力零 P0、真实网线拔插正确）。
> 此轮用**实际实现**回填核对结果，并补全寄存器表。
> 长窗口（24 h+）守夜仍在累计中，尚无结论。
>
> 来源：
> - RTL8371C（RTL8366UB）：本项目驱动 `src/rtl8371c_regmap.h`（由 GL vendor SDK 提取并实测校准）
> - RTL8372N：kubrickfr/openwrt-be9300 的 `rtl837x_regmap.h`（对照参考）

---

## 0. 结论

**寄存器映射完全不共享，MDIO 间接访问机制根本不同。**
kubrickfr 的 `rtl837x_regmap.h` **不能直接用于 RTL8366UB**，必须独立建表；
但其**代码结构**（regmap 统一锁 + phylib + DSA ops + table 引擎抽象）值得借鉴。

> ✅ **该结论已被实际实现验证**：本项目最终采用「独立地址表 + 借鉴结构」的路线，
> 驱动已跑通全部功能（详见第 2 节）。
>
> 「同代芯片」指的是工艺/架构，**不是寄存器兼容**。

---

## 1. 关键差异逐项对照

### 1.1 芯片 ID

| | RTL8366UB | RTL8372N |
| --- | --- | --- |
| ID 寄存器 | `0x0004` | `0x0004` |
| 名称寄存器 | `0x0006`（校验 char 'U'） | — |
| ID 值 | `0x8366`（16 位） | `chip_id >> 8 == 0x837270`（32 位） |

✅ 实现一致：`RTL8371C_REG_CHIP_ID 0x0004` / `CHIP_ID 0x8366` / `REG_CHIP_NAME 0x0006`。

### 1.2 MDIO 间接访问窗口（**根本性差异**）

所有寄存器读写都经过这里，是驱动最底层。

| | RTL8366UB | RTL8372N |
| --- | --- | --- |
| 控制寄存器 0 | **31**（写 `ADDR_OP=0x000e`） | 无 |
| 控制寄存器 1 | **21**（写读/写操作码） | **21**（含 `BUSY=BIT(2)`） |
| 地址寄存器 | **23** | **22** |
| 数据寄存器 | **24**（写）+ **25**（读） | **23**（低 16 位）+ **24**（高 16 位） |
| 读操作码 | `0x0001` | `0x1b` |
| 写操作码 | `0x0003` | `0x19` |
| 数据宽度 | **16 位** | **32 位** |
| 完成确认 | **无轮询**（写完 CTRL1 直接读 DATA） | **有**（轮询 `BUSY`） |

**寄存器号有重叠（21/23/24），但语义完全错位**：

- 21：RTL8366UB = 「控制寄存器 1（读写操作码）」；RTL8372N = 「控制寄存器（含 BUSY）」
- 23：RTL8366UB = 「地址」；RTL8372N = 「数据低 16 位」
- 24：RTL8366UB = 「写数据」；RTL8372N = 「数据高 16 位」

✅ 实现一致：`MDIO_CTRL0_REG 31` / `CTRL1_REG 21` / `ADDRESS_REG 23` /
`DATA_WRITE_REG 24` / `DATA_READ_REG 25`，`ADDR_OP 0x000e` / `READ_OP 0x0001` / `WRITE_OP 0x0003`。

> **关于「无完成确认」**：曾疑为本项目 P0 的根因，后与 GL 官方 SDK `reg_mdcmdio_read()` 逐行对照，
> 确认原厂写法就是「写完 READ_OP 直接读 DATA」，**非缺陷**。P0 真正根因是「间接访问窗口缺少
> 统一串行化」（见 1.7）。

### 1.3 PHY 访问

| | RTL8366UB | RTL8372N |
| --- | --- | --- |
| PHY 窗口 | `INDACC`：CTRL `0x1f00` / STATUS `0x1f02` / ADDR `0x1f04` / WDATA `0x1f06` / RDATA `0x1f08` | `SMI_PHY`：`0x6438`/`0x643c`/`0x6440`/`0x6444` |
| PHY 状态 | `0xa434`，**自定义 `read_status`** 读 `BIT(2)` 定 link | 内部 PHY 绑内核 RTL8224（C45），标准 phylib |

✅ 实现一致：`INDACC_*` 五寄存器 + `INDACC_CMD/WRITE/BUSY/PHY` 位 + `PHY_RESOLVED_REG 0xa434`。

> 实际仍保留自定义 `phy_driver::read_status`（因 RTL8371C 内部 PHY 非 RTL8224），
> 但把「窗口串行化」做到位后，P0 已消除——说明**问题不在自定义 read_status 本身**，
> 而在共享窗口的并发访问。

### 1.4 Table 引擎（VLAN / L2 表）

| | RTL8366UB | RTL8372N |
| --- | --- | --- |
| 命令 | `0x39e0`（`TYPE[2:0] WRITE[3] METHOD[6:4] EXECUTE[7]`） | `0x5cac`（`ADDR[28:16] TYPE[10:8] WRITE[1] EXECUTE[0]`） |
| 地址 | `0x39e2` | 内嵌于 `TABLE_CTRL.ADDR` |
| 读数据 | `0x39e8` | `0x5ccc` |
| 写数据 | `0x39fc` | `0x5cb8` |

✅ 实现一致：`TABLE_CMD_REG 0x39e0` / `ADDR 0x39e2` / `L2_STATUS 0x39e4` /
`READ_DATA 0x39e8` / `WRITE_DATA 0x39fc`；`TYPE_VLAN=3`、`TYPE_L2=4`。

> 实际还用到 `TABLE_CMD_PORT GENMASK(10,8)`（按端口下发）。

### 1.5 VLAN 控制

| | RTL8366UB | RTL8372N |
| --- | --- | --- |
| VLAN 控制 | `0x3080` | `0x4e14` |
| Ingress | `0x3082` | `0x4e18` |
| Accept 帧类型 | `0x3094` | `0x4e10` |
| PVID | `0x3084`（基址） | `0x4e1c`（基址） |

✅ 实现一致，且 RTL8366UB 侧额外需要 **egress mode** 配置（RTL8372N 无此机制）：

- `VLAN_EGRESS_MODE_BASE 0x1fbe`，stride `0x80`，2 位/端口，`ORIGINAL=0`
- `VLAN_EGRESS_KEEP_BASE 0x2ac2` / `VLAN_EGRESS_TRANS_BASE 0x3140`（8 位端口掩码）

> 实测结论：`filtering=0` 时硬件**仍按 VLAN 表转发**；但所有相关端口（含 `br-lan` 的 `self`）
> 都必须是该 VLAN 成员，否则入口端口非成员会被丢弃。

### 1.6 MIB 计数器

| | RTL8366UB | RTL8372N |
| --- | --- | --- |
| MIB | `0x04e8` / `0x04ea`（`BUSY=BIT(0)`，`PORT_OFFSET=0x60`） | **未实现** |

✅ 实现一致：`MIB_DATA_BASE 0x04e0` / `MIB_ADDR_REG 0x04e8` / `MIB_CMD_REG 0x04ea` /
`MIB_PORT_OFFSET 0x60`。

**这一块我们做了、kubrickfr 没有**：RTL8372N 的去 SDK 化驱动未实现 MIB，`lanN` 统计只算经过 CPU 的流量；
我们实现了 `get_stats64` 走硬件 MIB，实测 `ethtool -S` 的 `ifInOctets/ifOutOctets`
与打流字节数精确对应（打流 4.11 GB → MIB +4.63 GB，含协议开销）。

### 1.7 并发模型（P0 真正的根因差异）

| | RTL8366UB vendor SDK | 本项目最终实现 | RTL8372N |
| --- | --- | --- | --- |
| 锁 | **4 把独立 mutex**（reg/phy/table/mib） | **1 把统一锁** `map_lock` + `map_nolock` 内部版 | regmap `.lock/.unlock` 统一锁 |
| 问题 | OCP/MIB/L2/CPU 序列可互相插入，共享 `CTRL0/ADDR/CTRL1/DATA` 被改写 → 坏读 → 假掉线 | 已完成测试内未再观测到 | 无此问题 |

✅ 实现：`map_nolock` 出现于 7 个驱动文件（`phy` 10 处、`table` 13 处、`cpu` 10 处等）。

> **这是本项目最重要的发现**：P0 假掉线的根因不是「缺完成确认」、不是「未开硬件去抖」、
> 也不是「自定义 read_status」，而是**间接访问窗口没有统一串行化**。
> vendor SDK 的 4 把独立锁让 MIB/L2/CPU 序列能插入一次 OCP 事务中间。
>
> **验证进度（区分新旧驱动，勿混算）**：
> - vendor SDK + 0007 去抖（旧驱动）：71.6 h 长窗口零复发，但那是 workaround；
> - 去 SDK 化 + 统一锁（当前驱动）：6 分钟复合压力零 P0、真实网线拔插正确、
>   **24 h+ 长窗口守夜进行中，尚待结论**。

---

## 2. 实际落地结果（原「对去 SDK 化工作的影响」）

| 当时的判断 | 实际做法 | 结果 |
|---|---|---|
| 寄存器表必须独立提取 | 以 vendor SDK 为准建 `rtl8371c_regmap.h`（160 个符号） | ✅ 完成 |
| regmap 配置 `reg_bits=16, val_bits=16` | 采用，MDIO 用「31/23/21/24/25 + 0x000e/0x0001/0x0003」 | ✅ 完成 |
| 统一锁思路可复用 | 用 `map_lock` + `map_nolock` 实现，**已完成测试内 P0 零复发** | ✅ 已验证 |
| PHY 优先绑内核驱动 | RTL8371C 内部 PHY 非 RTL8224，保留自定义 `read_status`，但窗口串行化后 P0 消失 | ✅ 可接受 |
| MIB 是可贡献的增量 | 实现 `get_stats64` 走硬件 MIB，实测精确 | ✅ kubrickfr 未实现 |

---

## 3. 已完成 / 遗留

### 已完成（均有实机验证）

- 编译、启动、probe、PHY 绑定、WAN PPPoE
- 吞吐 **2.35 Gbits/sec**（2.5G 全链路，MIB 精确对应）
- **VLAN**：互通、隔离、表动态增删、VLAN 下吞吐仍 2.35 G
- bridge/STP/FDB/MDB 回调
- ethtool 能力、MIB 统计口径
- **P0 根因修复**（统一锁）+ 6 分钟复合压力零复发 + 真实网线拔插正确（24 h+ 长窗口进行中）
- 调试日志体系（驱动 dev_dbg/dev_info + 本地持久化 + NAS 双通道）

### 遗留

- **MTU 固定 1500**：`port_max_mtu` 已实现，`port_change_mtu` 未实现
- **串口 UART** 未接线实测
- **U-Boot TFTP / BootROM 救援** 未实测（见 `刷机与恢复指南.md`）
- RTL8371C 的 **PHY patch 表**（`0xa46a` / `0xb820` / `0xb800` 状态机）尚未逐条归档说明

---

## 附录 A：实际实现的寄存器表（按功能分组）

> 符号名省略 `RTL8371C_` 前缀。完整定义见 `src/rtl8371c_regmap.h`。

### A.1 芯片识别

| 符号 | 值 | 说明 |
|---|---|---|
| `REG_CHIP_ID` | `0x0004` | 芯片 ID 寄存器 |
| `CHIP_ID` | `0x8366` | 期望值 |
| `REG_CHIP_NAME` | `0x0006` | 名称寄存器（校验 'U'） |

### A.2 MDIO 间接访问（16 位）

| 符号 | 值 |
|---|---|
| `MDIO_CTRL0_REG` | `31`（写 `ADDR_OP`） |
| `MDIO_CTRL1_REG` | `21`（写读/写操作码） |
| `MDIO_ADDRESS_REG` | `23` |
| `MDIO_DATA_WRITE_REG` | `24` |
| `MDIO_DATA_READ_REG` | `25` |
| `MDIO_ADDR_OP` | `0x000e` |
| `MDIO_READ_OP` | `0x0001` |
| `MDIO_WRITE_OP` | `0x0003` |

### A.3 PHY（INDACC 窗口）

| 符号 | 值 | 说明 |
|---|---|---|
| `INDACC_CTRL_REG` | `0x1f00` | `CMD=BIT0 WRITE=BIT1 BUSY=BIT2 PHY=BIT13` |
| `INDACC_STATUS_REG` | `0x1f02` | 状态 |
| `INDACC_ADDR_REG` | `0x1f04` | 地址 |
| `INDACC_WDATA_REG` | `0x1f06` | 写数据 |
| `INDACC_RDATA_REG` | `0x1f08` | 读数据 |
| `INDACC_TIMEOUT` | `100` | 忙等次数 |
| `PHY_RESOLVED_REG` | `0xa434` | 链路/速率（`BIT(2)`=link） |
| `PHY_2P5G_ADV_REG` | `0xa5d4` | 2.5G 广播 |
| `PHY_REG_BASE` | `0xa400` | PHY 寄存器基址 |
| `PHY_ENABLE_REG` | `0xa610` | PHY 使能 |
| `PHY_ENABLED` / `PHY_DISABLED` | `0x2058` / `0x2858` | 使能/禁用魔数 |
| `OCP_MSB_REG` | `0x0028` | OCP 高位 |
| `PATCH_STATE_REG` | `0xa46a` | patch 状态（`3`/`5`） |
| `PATCH_REQUEST_REG` / `PATCH_READY_REG` | `0xb820` / `0xb800` | patch 请求/就绪 |
| `PATCH_REQUEST_ENABLE` | `0x0010` | 请求使能位 |

### A.4 MAC 强制配置

| 符号 | 值 | 说明 |
|---|---|---|
| `MAC_FORCE_BASE` | `0x283c` | 每端口强制配置基址 |
| `MAC_STATUS_BASE` | `0x284c` | 状态基址 |
| `MAC_PORT_STRIDE` | `2` | 端口步长 |
| `MAC_FORCE_VALUE` | `0x03af` | 强制值 |

### A.5 Table 引擎（VLAN / L2）

| 符号 | 值 |
|---|---|
| `TABLE_CMD_REG` | `0x39e0` |
| `TABLE_ADDR_REG` | `0x39e2` |
| `TABLE_L2_STATUS_REG` | `0x39e4` |
| `TABLE_READ_DATA_REG` | `0x39e8` |
| `TABLE_WRITE_DATA_REG` | `0x39fc` |
| `TABLE_TYPE_VLAN` / `TABLE_TYPE_L2` | `3` / `4` |
| `TABLE_POLL_RETRIES` | `100` |

### A.6 L2 学习 / 老化

| 符号 | 值 |
|---|---|
| `L2_FLUSH_CMD_REG` | `0x369e` |
| `L2_FLUSH_MODE_REG` | `0x36a2` |
| `L2_LEARN_LIMIT_BASE` | `0x3674` |
| `L2_LEARN_LIMIT_MAX` | `2056` |
| `L2_LUT_CONFIG_REG` | `0x3698` |
| `L2_AGE_TIMER_REG` | `0x369c` |
| `L2_AGE_TIME` | `300`（秒） |

### A.7 VLAN

| 符号 | 值 | 说明 |
|---|---|---|
| `VLAN_CTRL_REG` | `0x3080` | `BIT(0)`=filtering |
| `VLAN_INGRESS_REG` | `0x3082` | ingress 端口掩码 |
| `VLAN_PVID_BASE` | `0x3084` | PVID 基址（12 位掩码） |
| `VLAN_ACCEPT_REG` | `0x3094` | 接受帧类型（`0`=all，`1`=tagged only） |
| `VLAN_EGRESS_MODE_BASE` | `0x1fbe` | egress mode，stride `0x80`，2 位/端口 |
| `VLAN_EGRESS_KEEP_BASE` | `0x2ac2` | egress keep 掩码 |
| `VLAN_EGRESS_TRANS_BASE` | `0x3140` | egress trans 掩码 |
| `IPMC_VLAN_LEAKY_REG` | `0x31b4` | 组播 VLAN leaky |

### A.8 组播 / STP / 隔离

| 符号 | 值 | 说明 |
|---|---|---|
| `RMA_BPDU_REG` | `0x3150` | BPDU 处理（trap） |
| `IGMP_CTRL_REG` | `0x35a0` | IGMP/MLD 控制 |
| `IGMP_PORT_BASE` | `0x35a2` | 端口基址，stride `2` |
| `STP_STATE_REG` | `0x35e0` | 每端口 STP 状态 |
| `ISOLATION_BASE` | `0x32d4` | 端口隔离矩阵 |
| `VALID_PHYSICAL_MASK` | `0xef` | 有效物理端口掩码 |

### A.9 CPU tag / SerDes

| 符号 | 值 | 说明 |
|---|---|---|
| `CPU_TAG_AWARE_REG` | `0x2642` | CPU tag 感知 |
| `CPU_TAG_CTRL_REG` | `0x2644` | CPU tag 控制 |
| `CPU_TAG_INSERT_TRAPPED` | `1` | 插入 trapped 帧 tag |
| `TX_POLARITY_REG` | `0x06fc` | TX 极性 |
| `SDS_MODE_CTRL_REG` | `0x00b0` | SerDes 模式（`DISABLE=0x1f` / `HSGMII=0x12`） |
| `SDS_MISC_2_REG` | `0x01da` | 杂项 2 |
| `SDS_INDACS_CMD_REG` | `0x6600` | 间接访问命令（读 `0x0081` / 写 `0x00c1`） |
| `SDS_INDACS_ADDR_REG` | `0x6602` | 地址 |
| `SDS_INDACS_DATA_REG` | `0x6604` | 数据 |
| `SDS_TIMEOUT` | `100` | 超时 |

### A.10 MIB

| 符号 | 值 |
|---|---|
| `MIB_DATA_BASE` | `0x04e0` |
| `MIB_ADDR_REG` | `0x04e8` |
| `MIB_CMD_REG` | `0x04ea`（`BUSY=BIT(0)`） |
| `MIB_PORT_OFFSET` | `0x60` |
| `MIB_TIMEOUT` | `100` |

---

## 附录 B：从 kubrickfr 借鉴了什么（只借结构，不借地址）

| 借鉴点 | 本项目对应 |
|---|---|
| regmap `.lock/.unlock` 统一锁 | `map_lock` + `map_nolock` ✅ |
| table 引擎抽象（TYPE/ADDR/DATA 分离） | `rtl8371c_table.c` ✅ |
| DSA ops 分层（switch / phy / cpu / l2 / mib 分文件） | 同构 ✅ |
| `phy_ocp` debugfs 观测口 | 以 dynamic debug（`dev_dbg`）替代 ✅ |
| 内部 PHY 绑内核驱动 | ❌ 未采用（芯片 PHY 不同） |

**没有借鉴的部分**：全部寄存器地址、位宽、操作码、egress 机制、MIB 实现（这些必须是 RTL8366UB 自己的）。
