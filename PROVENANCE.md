# PROVENANCE.md — 来源与许可追溯

本驱动是**从零重写**的主线风格 DSA 驱动，不复制 vendor SDK 的代码结构。本文档逐项说明
每个寄存器定义、每段代码结构的来源，供未来上游合入时的 maintainer 审查。

## 一、寄存器值与位域定义

来源：**GL.iNet vendor SDK**，即 openwrt/openwrt PR #24237 携带的
`795-10-net-dsa-realtek-add-rtl8366ub.patch`（`drivers/net/dsa/realtek/rtl8366ub_*.c/h`）。

| 内容 | 说明 |
| --- | --- |
| 芯片 ID / 名称寄存器 | `0x0004` / `0x0006`，ID 值 `0x8366`，名称校验 "UB" |
| MDIO 间接访问窗口 | MDIO 寄存器 31/21/23/24/25，操作码 0x000e/0x0001/0x0003 |
| INDACC（PHY 间接访问） | `0x1f00`–`0x1f08`，字段 CMD/WRITE/BUSY/PHY |
| PHY 状态寄存器 | `0xa434`（vendor SDK 的 read_status 读它） |
| Table 引擎 | `0x39e0`/`0x39e2`/`0x39e8`/`0x39fc` |
| MIB 计数器 | `0x04e0`/`0x04e8`/`0x04ea` |

Realtek **不公开** RTL8371C 的寄存器手册；以上定义的**我们能找到的**公开来源是这份
vendor SDK（随 OpenWrt PR #24237 公开）。**若将来有人要把它提交上游，必须由 maintainer
对照 Realtek 的许可条款审查这些寄存器地址是否可公开**——这正是 kubrickfr 的 RTL8372N
驱动在其 PROVENANCE.md 里处理的同类问题。

## 二、代码结构

| 部分 | 来源 | 说明 |
| --- | --- | --- |
| regmap 间接访问 + 统一 map_lock | 主线 `rtl83xx` / `rtl8365mb` + kubrickfr RTL8372N | 标准模式，非 vendor 风格 |
| regmap 的 `.lock`/`.unlock` 回调 | 主线 `rtl83xx.c`（`rtl83xx_lock`） | 统一锁，本项目的 P0 根因修复思路 |
| MDIO 传输函数形状 | 从 kernel 的 mii_bus 接口自然推导 | 独立编写，仅遵循 mii_bus API |
| detect（读芯片 ID + 名称） | 从 vendor SDK 的校验逻辑改写 | 校验逻辑一致（读 0x0004/0x0006），代码独立写 |

## 三、当前状态：stage 0

- 仅实现 regmap 间接访问 + 芯片 ID 检测，**尚未注册 DSA、尚未枚举端口**。
- 本目录代码**未编译验证**（编译需接入 ImmortalWrt 构建树，待回到局域网后在编译 VM 上验证）。

## 四、待办（provenance 相关）

- [ ] 提取完整初始化序列与 PHY patch 表时，逐项标注来源与 SDK 血缘
- [ ] 向 maintainer 确认寄存器地址表的许可问题
- [ ] 补充 Signed-off-by
