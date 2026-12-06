# 多功能主控板 5230088 固件

CH32V407VET6（青稞 RISC-V3V，200MHz，992KB CodeFlash / 200KB SRAM）的底层固件工程：HAL/BSP 驱动、三固件启动（boot / recovery / app）与 OTA 客户端，不含业务协议。

## 文档索引

> 2026-12-05 重构：三层编号——**1x 硬件层 / 2x 架构契约层 / 3x 工程历史层**。
> 退役册（01/04/09/10、31 路线史、32 交接说明）已删除，git 历史可溯。

| 文档 | 职责 |
|---|---|
| [`docs/①硬件/①主控板硬件详情.md`](docs/①硬件/①主控板硬件详情.md) | **硬件事实源（demo7，网表 2026-11-09）**：电源树、89 个已用 MCU 脚、8 个连接器逐脚线序、电气约束、上电默认电平、固件硬约束；附录 A 开工引导、附录 B 规则 |
| [`docs/①硬件/②车道指示器功能子板硬件详情.md`](docs/①硬件/②车道指示器功能子板硬件详情.md) | 车道指示器功能子板（J-26）硬件事实源与连接表 |
| [`docs/②架构契约/①架构与总规划.md`](docs/②架构契约/①架构与总规划.md) | **架构与总规划（前瞻真源）**：分层与依赖、可移植性边界与移植手册、对象模型与类清单、类契约规划（§4）、调度/事件池/优先级、M9~M13 路线、29+4 条裁决 |
| [`docs/②架构契约/②接口契约.md`](docs/②架构契约/②接口契约.md) | **接口契约（单一真源，现行册）**：HAL/DEV/SVC/AO 各模块职责、API 原型、中断与 DMA、错误码、使用约束（§0 通用约定、§1/§2 L3 HAL、§3 L4、§4 L5、§5 AO 层间契约、§6 变更记录） |
| [`docs/②架构契约/②接口契约（历史备份·2026-12-06）.md`](docs/②架构契约/②接口契约（历史备份·2026-12-06）.md) | 接口契约历史备份（旧「21 接口契约」主卷 + 附录卷 II）；**备份不再更新**，细节按需查阅 |
| [`docs/②架构契约/③Flash分区与Bootloader.md`](docs/②架构契约/③Flash分区与Bootloader.md) | Flash 分区表、BOOTMETA/PARAM 记录格式、Bootloader 决策与安装/回滚、Golden、IWDG、版本兼容 |
| [`docs/②架构契约/④远程升级协议.md`](docs/②架构契约/④远程升级协议.md) | 0E 协议帧格式、命令表、升级时序、分片补发、校验、错误码、上位机对接 |
| [`docs/③工程历史/①工程规范与构建.md`](docs/③工程历史/①工程规范与构建.md) | **规范与工程**：命名、注释模板、禁止事项、C++ 保守档；附录卷 II = EIDE 构建、工具链、链接脚本、烧录调试、跨分区同步 |
| [`docs/③工程历史/②项目要求.md`](docs/③工程历史/②项目要求.md) | 会话问题提炼：项目要求（简要 + 示例，后续 agent 必读） |


## 工程组织：三个角色工程 + Common/ 公共类库

`App`、`Bootloader`、`Recovery` 是**三个平级的 EIDE 工程**，互不包含。2026-12-04
P0 公共库基建（裁决 4=B，git 历史（原 31 册，2026-12-06 删除））起，自研公共层（`Kernel`/`Platform`/`Device`/
`Config`）从「三副本实体拷贝」改为**仓库根 `Common/` 单一来源**：三工程
`eide.yml` 经 `../Common` 相对路径引用（EIDE 对该路径形态的兼容性已 spike 实测，
四目标构建全绿）；`Compiler`/`Core`/`ThirdParty` 仍为工程内实体拷贝（启动文件与
链接脚本为工程特有，vendor 拷贝纪律不变，git 历史（原 31 册，2026-12-06 删除）§1.3）。Bootloader 的
`Platform`（自包含翻译版 pl_*）为过渡例外，M5' 换用 Common 类后删除：

```
5230088/                   ← 纯容器目录，本身不是任何工程
├── Common/                ← 自研公共类库（单一来源）：Kernel/ Platform/ Device/ Config/
├── App/                   ← EIDE 工程 5230088_app（target = App / AppDebug）
│   ├── L6_Application_Infra/  ← 角色层（L6）：通用基建层，Inc/ + Src/（AO、main、网络/串口测试）；srcDirs 扫描区
│   ├── L6_Application_Roles/  ← 角色层（L6）：产品分支 <产品>/（当前 guidance/indicator/restroom 占位）；srcDirs 扫描区，编译期按 excludeList 选择产品
│   ├── Compiler/  Core/  ThirdParty/
│   ├── App.code-workspace
│   └── .eide/eide.yml     ← virtualFolder/incList 引用 ../Common/**
├── Bootloader/            ← EIDE 工程 5230088_boot（target = Bootloader），角色层 Firmware/；
│   │                        Platform/ 本地翻译副本已退役（M7 删 pl_* 副本、M12-c pl_sys 类化入 hal::ClockTree，
│   │                        目录已空，过渡例外登记见 check_sync）
├── Recovery/              ← EIDE 工程 5230088_recovery（target = Recovery），角色层 Firmware/
├── build/                 ← App/ AppDebug/ Bootloader/ Recovery/：三个工程的产物全部在这里
├── docs/
├── tool/                  ← check_sync.py（Common 引用一致性与残留副本检查，不是构建入口）
└── 5230088.code-workspace
```

**为什么单一来源**：三副本模型下同一处修改要人工同步三份、靠哈希比对事后报漂移；
`Common/` 让三工程共享同一份自研代码（裁决 4=B，git 历史（原 31 册，2026-12-06 删除），P0 落地）。三个工程仍可
单独打开、单独构建、单独烧录。改公共层前先确认受影响工程（git 历史（原 31 册，2026-12-06 删除）§1.2 使用面
矩阵），改完跑 `python3 tool/check_sync.py` 验证引用一致、无残留副本（docs/③工程历史/①工程规范与构建.md（附录卷 II） §5.7）。

> ⚠️ **自研公共层已单一来源**：改 `Common/Platform/Src/hal_usart.cpp` 即对三工程
> 生效（按 git 历史（原 31 册，2026-12-06 删除）§1.2 使用面矩阵裁剪）。
> `Compiler`/`Core`/`ThirdParty` 仍为三份实体拷贝（`flash_map.ld.in` + 三份 `.ld`、
> `startup_ch32v407.c`、`ThirdParty/CH32V407_EVT/` 等），哪些必须三处一起改、
> 哪些允许短期漂移，见 [`docs/③工程历史/①工程规范与构建.md（附录卷 II）` §5.6](docs/③工程历史/①工程规范与构建.md（附录卷 II）)。

## 构建：打开工作区 → 选工程 → 构建

1. 双击仓库根的 `5230088.code-workspace`（或用 Cursor / VS Code 打开该文件，再点 `Open Workspace`）——唯一入口。三个子工程目录里的 `App.code-workspace`/`Bootloader.code-workspace`/`Recovery.code-workspace` 是 **EIDE 识别子工程的标记文件**（EIDE 要求目录内同时存在 `.eide/eide.yml` 与 `*.code-workspace` 才注册工程，docs/③工程历史/①工程规范与构建.md 附录卷 II §5.1），不删、不用于单独打开。
2. 左侧 `EIDE 项目` 视图里会并列出现三个工程节点：`5230088_boot`、`5230088_recovery`、`5230088_app`。
3. 点中要构建的工程节点（单击即可切换当前工程），点 `构建` / `重新构建`。
4. 产物（三个工程的 `outDir` 都是 `../build`，EIDE 直接写到仓库根，子工程目录内不留任何产物）：

   ```
   build/Bootloader/5230088_boot.{elf,map,hex,bin}
   build/Recovery/5230088_recovery.{elf,map,hex,bin}
   build/App/5230088_app.{elf,map,hex,bin}
   ```

   同目录还有 `.obj/`（逐文件 `.o` / `.d`）、`builder.params`、`compile_commands.json`、`compiler.log`、`.lnp`、`.objlist`。要清理就直接删 `build/`，工程目录不受影响。

   构建成功后，各工程 target 的 `afterBuildTasks` 会把 hex 与 bin 各另存一份到仓库根，便于直接取用：

   ```
   build/5230088_boot.hex / 5230088_boot.bin
   build/5230088_recovery.hex / 5230088_recovery.bin
   build/5230088_app.hex / 5230088_app.bin
   ```

   根下这份是**副本**（= 该工程最后一次构建），要锁定具体构建配置时仍以 `build/<target>/` 里的原文件为准。

没有 `切换目标` 这一步：每个工程只有一个构建配置，构建哪个固件就是构建哪个工程。仓库不提供 `Makefile`，也没有以 make 为入口的脚本。

工具链设置落在每个 `.code-workspace` 的 `settings` 里（三个子工程的 workspace 保留这三项 EIDE 设置 + `clangd.arguments`，保证单独打开也能构建烧录）：

| 设置项 | 值 |
|---|---|
| `EIDE.RISCV.InstallDirectory` | `${userRoot}/.eide/tools/wch-gcc12`（Windows 口径，2026-12-02 起） |
| `EIDE.RISCV.ToolPrefix` | `riscv-wch-elf-` |
| `EIDE.OpenOCD.ExePath` | `${userRoot}/.eide/tools/wch-openocd/OpenOCD/bin/openocd.exe` |

## 公共层引用检查

自研公共层（`Kernel/ Platform/ Device/ Config`）单一来源在 `Common/`；检查三工程
是否都正确引用它、工程内是否有残留副本：

```bash
python3 tool/check_sync.py                 # 引用接入/有效性/漏登记/残留副本全量检查；通过退出码 0，漂移退出码 1
python3 tool/check_sync.py --layer Config  # 只查 Common 某一层
python3 tool/check_sync.py --json          # 机器可读输出
```

只读脚本，不是构建入口。职责（docs/③工程历史/①工程规范与构建.md（附录卷 II） §5.7）：三工程 `eide.yml` 均引用 `../Common`、
引用路径有效、Common 编译单元按角色期望集全量登记（防漏登记）、工程内无已迁层的
残留副本。过渡例外已登记：Bootloader 的 `Platform`（原 pl_sys HSI-only 特化，
M12-c 类化入 hal::ClockTree 后目录已空）与 `Device`（空占位）。`Compiler/ Core/
ThirdParty/` 仍为三份实体拷贝，其同步纪律见 docs/③工程历史/①工程规范与构建.md（附录卷 II） §5.6。

## 当前阶段

**可编译的工程骨架已落地**：三个自包含子工程各自配置完成，并用 EIDE 的 builder 实跑验证——三个 ELF 均通过 `-Wall -Wextra -Werror`（零告警），`.text` 起始地址分别为 `0x00000000` / `0x0000C000` / `0x00034000`（2026-10-27 起为 0x0000_0000 系主映射，此前 0x0800_0000 系为 alias region 属架构错误，已修复）。

已实现（2026-10-27 骨架时点的最小集，其中 pl_* 已随 M12 全量类化为 hal:: 类，现行实现见下文 M8~M12 段落）：

- 启动链：`Compiler/startup_ch32v407.c`（C 向量表 + 复位入口）、`Core/Src/system_ch32v407.c`、时钟树（25MHz HSE → 200MHz，现为 `hal::ClockTree`）。
- Kernel：`err_code.h`、`initcall`（`hw_*` 自注册）、`crc_utils`（word / 字节两种口径 + 固定向量自检）。
- Platform（现为 `hal::` 类）：`hal::ClockTree`、`hal::Tick`（TIM6 1kHz + 微秒延时）、`hal::Gpio`、`hal::Usart`（USART1，发送中断环形缓冲）、`hal::Flash`（4KB 扇区擦 / 逐字写 / 回读校验）、`hal::Log`。
- 配置：分区表、引脚、板级默认值、版本号；`docs/②架构契约/③Flash分区与Bootloader.md`、`docs/②架构契约/④远程升级协议.md` 的常量已落成 `Config/boot_record.h`、`Config/iap_proto.h`。
- 链接：`Compiler/{boot,recovery,app}.ld` 由 `Config/flash_map.h` + `Compiler/flash_map.ld.in` 预处理生成。

已实现（2026-12-06，代码侧设计文档全实现；M8~M12 段落见下文）：0E 升级链路、
boot 决策/安装/回滚/跳转、recovery 收包与 Staging 写入（板上验收，M4'/M5' 段落）；
启动编排类化、通道层骨架（hal::Dma/Adc/LedBlinker、dev::Di/Do/Adc/Dac/Pwm/SpiBus/
UartPort/InputMonitor、输出注册表）、StartupBase 三工程统一启动骨架、RecordStore
记录归一、自研 QP 端口迁 `Ports/riscv-wch/qk/`、**pl_* 本体类化清零（M12：hal::Rtc/
EthMac/EthPhy/ClockTree 落地、svc::Net 全吸收、HseMonitor 状态机归一，全仓 pl_* 删除）**
（docs/②架构契约/①架构与总规划.md §6）。

尚未实现：App 业务协议（通道骨架已备，语义/互锁等协议到达后落地）、DI/DO/ADC/
DAC/PWM 子板接入的**板上验证**（类已落地，验证待 HSE 硬件修复）。USART1 救援通道
不实施（现场无 TTL 使用场景，2026-12-06 裁决；0E 保持 UDP 单通道）。

**App 工程已落地网口最小闭环（2026-10-27；2026-11-03 lwIP 2.2.1 重构并上板验证 ping 通；同日完成第一阶段深度审计与修复）**：内置 MAC+PHY 驱动
（`Platform/Src/pl_eth.c`，逐项对齐官方 EVT `eth_driver.c`；审计修正 MMC 中断掩码值、
TX FIFO 冲洗、TBUS 唤醒发送轮询 3 处偏离官方基线的缺陷，删除描述符数量死配置字段）、
LwIP 2.2.1 NO_SYS=1 轮询适配（`Platform/Src/pl_net.c` / `pl_net_adapt.c`）、板级策略
（`Device/Common/Network/Src/dev_eth.c`），静态 IP 192.168.114.100/24（网关 192.168.114.1），可响应 ping
（2026-11-03 实测 56B/32B/1472B 及 100 包加压全通 0% 丢包，动态 ARP 任意对端可达，
HSE 扰动→网口自动重建→链路恢复路径上板验证通过）。
**2026-11-03 第二阶段**：网口板级已同步到 **Recovery**（与 App 逐字节一致并上板 ping
验证 0% 丢包；`rec_iap_poll` 仍为空桩，UDP 10011 帧协议待 iap_core 落地）；
**Bootloader 按设计不编入网口**（docs/②架构契约/③Flash分区与Bootloader.md §6.1，boot 只走 USART1）。两工程网口缺位差异
由 `tool/check_sync.py` 白名单豁免（docs/③工程历史/①工程规范与构建.md（附录卷 II） §5.6）。
（MAC 来源现为 PARAM mac 优先 + UID 派生，docs/②架构契约/②接口契约.md §3.1。）

**App 工程 RTOS 骨架已落地（2026-11-04）**：FreeRTOS V10.4.6（WCH EVT CH32V407 例程
移植改版 port：无 mtime、SysTick 节拍、SW 上下文切换）+ CMSIS-RTOS V2 包装（3833024
同款，RISC-V shim 适配），目录 `App/ThirdParty/FreeRTOS/`（仅 App 编入，boot/recovery
保持裸机，check_sync 白名单豁免）。两级 initcall（hw 在 main、sw 在 init_task）+
`init_task → 临时兼容任务` 启动编排；SysTick 节拍与 HSE 时钟变化联动（`pl_sys_clk_change_register`
回调重算 CMP，tick 恒 1kHz）；`pl_delay_ms` 调度器运行后让出。上板验收（2026-11-04）：
横幅单次、200MHz/CSS on、ping 56B/1472B 各 5/5、IWDG 5000ms 独立复位实证、10s 节拍
打点 delta 恒 10000/10000、HSE 注入/自发失振期间 180MHz 兜底下 tick 仍 1kHz（±0.05%）、
恢复后仍 1kHz、无复位循环。
详见 docs/②架构契约/①架构与总规划.md §4.13、docs/②架构契约/②接口契约.md §5.2、docs/③工程历史/①工程规范与构建.md（附录卷 II） §5.3。

**App QK 单栈内核迁移（2026-12-03，移除 FreeRTOS/CMSIS）**：AO 内核由
QP+FreeRTOS 切换为 **QP/C++ 8.1.6 + QK 单栈抢占内核**——QP 官方无 RISC-V QK
端口，自研 `Ports/riscv-wch/qk/`（M10 自 ThirdParty 迁出；mstatus.MIE 保存-恢复临界区、
WCH Software_IRQn 抢占触发、SW_Handler 汇编上下文切换，机制镜像 WCH FreeRTOS
移植）；FreeRTOS/CMSIS-RTOS2 全部移出 App（源码树删除，回滚见 `freeRTOS` 分支）。
要点：TIM6 1ms 辅助槽驱动 QTimeEvt（`pl_tick_register_1ms_aux`，主槽仍归 pl_sys
停振监测）；main 栈即全部 AO/ISR 运行栈（约 53KB，Diag 日志 `stk N (single)`）；
kernel-aware ISR 统一 `QK_ISR_ENTRY/EXIT`；EXTI ISR 除清 INTFR 外必须清 PFIC
挂起位（WCH 手册要求）。上板验证（2026-12-03）：启动/四路心跳/喂狗、DMA 故障
分段自愈、60s 长稳 ping 60/60、池/队列零丢弃；Flash 52.8%→**47.6%**、RAM
73.8%→**68.5%**（text -13.2KB、bss -10.7KB）。待板复验：非阻塞 autobaud 完整
链路、TCP/UDP 回归、24h 长稳（并入板上回归执行单）。

**M4/M5：Bootloader/Recovery C++ 化（2026-12-03）**：Recovery 与 App 共享层
**逐字节一致**（Platform 全部 .cpp + hal 类 + Kernel + dev_eth，check_sync 恢复
全绿），角色层 `rec_main.cpp` 纯翻译——Recovery Flash 21.53%→**17.07%**；Bootloader
按 32KB 分区约束走**最小 C++ 化**（纯翻译、自包含完整实现、不引入 hal 模板层——
hal_usart 一项即 8.6KB text，git 历史（原 31 册，2026-12-06 删除）§2.3 实测论证），Flash 57.84% 持平。
startup/app.ld 三副本同步（含 `__libc_init_array` 与 `.init_array` 段，空表零开销）。
方案与验收见 git 历史（原 31 册，2026-12-06 删除）；上板功能回归待板子接回后执行。

**P0 公共库基建（2026-12-04，裁决 4=B，git 历史（原 31 册，2026-12-06 删除））**：自研公共层迁入仓库根
`Common/{Kernel,Platform,Device,Config}`（App 基线 git mv，单一来源）；三工程
`eide.yml` 改 `../Common` 引用并删除本地副本（Boot 翻译版 Platform/空 Device 为
过渡例外）；**EIDE 对 `../Common` 相对路径 spike 实测兼容**（reload 不回写、
virtualFolder+incList 均正常，无需 junction 兜底）；四目标构建全绿——
app_debug 47.81%/66.50%、app 47.64%/64.52%、boot 57.84%、recovery 17.13%/48.90%
（app/recovery 相对基线 +12B/+98B 增量 = `__FILE__` 断言串新增 `../Common/` 前缀，
boot 持平）；`tool/check_sync.py` 改造为「Common 引用一致性 + 残留副本检查」
（过渡例外登记，负向自测通过）。

**M4'/M5'：0E 远程升级已落地并板上验收（2026-12-04）**：按 0E 第一版
（`J:\产品协议文档\0E远程升级协议（第一版）.docx`）实现升级全链路——
`Common/Service/Iap/`（2026-12-06 自 Common/Device/Common/Iap 归层 L5）提供可替换的
`svc::Iap` Parser（0E 解析器）+ Session（0x01~0x07、bitmap 缺帧重传、会话超时）
+ 处理器表；`svc::Net`/`dev::Eth` 类化
落地 Common；`dev::BootMeta`/`dev::Param`/`hal::Rtc` 双份记录；Boot 决策树/
安装/跳转/回滚；App 侧 `app_ota_confirm`。上位机工具 `tool/pack_ota.py` +
`tool/ota_upgrade.py`。**板上验收**：0x03→0x06→0x04→0x05（142 帧零缺帧）
→0x07→Boot 安装→App 确认→0x03 复核 0.1.1 全流程通过，连续两轮可重复。
Flash 驱动在验收中修正三处 CH32V407 平台事实（空白字 0xE339E339、FPEC 别名
地址、256B 页编程 WRBSY 时序，docs/②架构契约/②接口契约.md §2.1），并固化 WCH-LinkE 合并烧录纪律
（`tool/flash_combined.py` + `wlink_reset_resume`，docs/③工程历史/①工程规范与构建.md（附录卷 II） §6.1）。
体积（M4'/M5' 时点）：app 55.16%/67.12%、boot 78.06%、recovery 27.04%——超限项已于 M6~M8 收敛回门禁，历史口径按 git 历史（原 31 册，2026-12-06 删除）§3 记录，收敛路径见 M6 与 release 优化档。

**M8~M12 类化实施完成（2026-12-04/06，静态；规划册 docs/②架构契约/①架构与总规划.md）**：
**M8** 启动编排类化——`hal::Crc::selftest()` 内聚、`hal::Fault` 三工程 HardFault
归一（跨复位故障记录：App/Recovery=.noinit 变量、Boot=固定地址 0x20022000）、
`app::Startup` 编排类化、`ao::Stats` 类化（并修复 M6 遗留 hal_rtt 使能分支缺陷）。
**M9-a** `hal::LedBlinker` 六模式引擎（Off/Solid/Blink500ms/Blink2s/Heartbeat1s/
Breath3s，多实例，poll+tick_1ms）+ `common::StartupBase` Template Method（三 main
收缩为 `s_startup.run()`）+ dev::Led 删除。**M9-b** 通道层骨架全量：`hal::Dma`
（Req 12 项全表 + ADC 循环扫描）、`hal::Adc`（PC0..PC3 四路）、`dev::Di/Do/Dac/
Pwm/Adc`（PARAM 参数化 + 输出映射 CH1/CH4/CH2/3/5/6）、`ChannelBank` CRTP、编译期
输出注册表（18 项）、`dev::SpiBus`（轮询 + DMA 异步）、`dev::UartPort`（USART3/7/8）、
`dev::InputMonitor`（多订阅 sink）、Command 对象注册表（已随 2026-12-06 iap 归层批次按死 API 清理删除）、`IUsart`/`dev::IEth`
ChipBackend 接口+impl、`hal::HseMonitor` 观测封装；#29 力度升级（AO 骨架 CRTP、
`kernel::Result<T,Err>`、EventSink 多订阅）。**M9-c** eth/net 垫片销项（dev_eth
删除、逻辑并入 `dev::Eth`）、`hal_usart.hpp` 公开头去芯片化、`dev::TestKey` 类化、
类文件命名统一。**M9-d** `rec::MainLoop` 类化。**M10** 自研 QP 端口迁
`Ports/riscv-wch/qk/`（-w 覆盖消除）。**M11** `RecordStore<T>` CRTP（BootMeta/Param
双份记录归一）。**M12**（2026-12-06）pl_* 本体类化：a 垫片吸收（pl_gpio/irq/
rtc_bkp/uart 纯减法，app_uart_test 迁 `hal::Usart`）；b `hal::EthMac`+`hal::EthPhy`
落地、`svc::Net` 全吸收、`dev::Eth` 公开头去 pl_eth 类型；c pl_sys 时钟树类化
（`hal::ClockTree`，`hal::HseMonitor` 状态机归一）。验收：四目标构建全绿
（app 155,872 B 59.46% / app_debug 156,240 B 59.60% / boot 19,948 B 60.88% /
recovery 46,600 B 28.44%）+ 全仓 pl_* 清零 + check_sync 全绿 + clangd 零诊断
（根 `.clangd` 三 fragment 按路径选编译数据库，LLVM clangd 23.1.7，
四类方言差异告警抑制；gcc -Werror 仍为构建真源）。**板上验证待硬件恢复**
（HSE 间歇停振未修）；M13 类化内化已实施（2026-12-06，专项全局重构七项，
docs/②架构契约/①架构与总规划.md §6）；iap 归 L5 批次已实施（2026-12-06）。
**现行四目标体积（2026-12-07 构建）**：app 155,632B/59.37%、app_debug 158,948B/60.63%、
boot 19,896B/60.72%（65% 门禁内）、recovery 47,416B/28.94%。

**App 板载 LED 封装已落地（2026-11-05；已随 M9-a 上收 hal::LedBlinker 并删除 dev_led，2026-12-05）**：`Device/Common/Led/{Inc,Src}/dev_led.{h,c}`
（App 独有，boot/recovery 维持裸机主循环直驱，共源收口待用户裁决，check_sync 白名单
豁免）：模式表 `OFF/SOLID/BLINK_500MS/BLINK_2S/HEARTBEAT_1S`，app 阶段 STAT 常亮、
RUN 1s 心跳；模式在 init_task 一次性段设置、翻转由 compat_task 循环体的
`dev_led_poll()` 驱动（存活语义：任务卡死即停闪）。上板验证：三态时序与停闪语义
逐项通过。现态：三工程统一 hal::LedBlinker（M9-a 段落）。

**App TCP/UDP 链路测试模块（2026-11-09，临时件）**：拨码 `mode 0` = TCP 服务端（监听
9528；对端连上后每 10ms 发 `TCP seq=00000000\n` 形式的计数报文），`mode 1` = UDP 每 10ms
发往 `192.168.114.27:10011`（`UDP seq=00000000\n`），其它 mode 停止全部测试；运行中切 mode
会断开旧 TCP 连接并重建。模块挂在 compat_task 循环体内非阻塞轮询（`app_net_test_poll()`，
`pl_net_poll()` 之后）。为它仅在 App 开启 LwIP TCP/UDP（`core/tcp*.c`、`udp.c` 补入，
`MEM_SIZE` 28KB、`PBUF_POOL_SIZE` 8、`TCP_SND_BUF=16×MSS`）；Recovery 仍 ICMP-only。
信号表见 `docs/②架构契约/②接口契约.md` §5.3。

**App 测试模块的编译期开关（2026-11-09）**：`app_net_test.h` 新增两个 `#ifndef` 宏，默认值等于原行为——
`APP_NET_TEST_MODE_OVERRIDE`（`0xFF`=拨码，`0..15`=强制 mode；用于拨码未焊接的板子，启动日志打印
`from override` / `from dip`）与 `APP_NET_TEST_BENCH`（`0`=正常 10ms；`1` TCP 洪泛、`2` TCP 回显、
`3` UDP 洪泛、`4` UDP 回显、`5` 连接风暴，压测构建不可出厂）。

**网口批量收发优化（2026-11-09，Platform 层）**：`pl_eth` 描述符环 RX/TX 8/4→**16/16**（`pl_eth.h` 的
`PL_ETH_RX/TX_DESC_COUNT`，`board_config.h` 的 BOARD_* 降为板级最小预留），`pl_net_poll()` 一轮抽干
RX 环（上限一圈环深）、收包直接落 pbuf 池（省一次整帧拷贝）、发送单 pbuf 直通；`pl_net_adapt_input()`
返回 bool 供批量循环。实测极限：TCP 单向 11.7→**31.1 Mbps**、TCP 回显 11.5→**27.6 Mbps**、UDP 发送
3428→**4000 pps / 44.8 Mbps**、UDP 回显 1000→**3000 pps / 30 Mbps**、连接风暴 330→**500 次/s**。
新瓶颈是 CPU（`-O0` 下软件校验和 ~20–35 周期/字节，满载时 compat_task 忙时 79–84%），不是描述符或
PHY。App RAM 69632→131488 B（34%→64%），Flash 102468 B（39.1%）。
详见 git 历史（过程性报告，/tmp 已清）。

**lwIP / ETH DMA RAM 安全缩减（2026-11-09 第二轮）**：按六场景实测峰值 + ≥25% 余量重新定档——
`MEM_SIZE` 32→**28KB**（峰值 22000B）、`PBUF_POOL_SIZE` 16→**8**（峰值 2，受 `TCP_WND` 校验下限）、
`MEMP_NUM_PBUF` 16→**4**、`MEMP_NUM_SYS_TIMEOUT` 16→**6**（峰值 2）、`MEMP_NUM_TCP_SEG` 40→**32**
（不得小于 `TCP_SND_QUEUELEN`）；`PL_ETH_TX_DESC_COUNT` 16→**4**（TX 在途峰值 2，`tx busy` 全 0）。
`TCP_WND`/`TCP_SND_BUF`/RX 环 16 不变（RX 缩到 12 时 UDP 回显 -6.3%）。结果：App RAM
131488→**95840 B（64.2%→46.8%，-27.1%）**，Recovery 74740→**56112 B**；全部基准场景重测无劣化、
`rx drop`=0，ping 56B/1472B 0% 丢包。详见 git 历史（过程性报告，/tmp 已清）。

设备头使用 WCH 官方 EVT（三个工程各自的 `ThirdParty/CH32V407_EVT/`，`ch32v4x7.h` V1.0.3），来源与版本见 `docs/③工程历史/①工程规范与构建.md（附录卷 II）` §14。

## 硬件关键信息

完整硬件事实（89 个已用 MCU 脚、8 个连接器逐脚线序、电源树、上电默认电平、固件硬约束）见 [`docs/①硬件/①主控板硬件详情.md`](docs/①硬件/①主控板硬件详情.md)，下表只是摘要。

| 项 | 值 |
|---|---|
| MCU | CH32V407VET6，LQFP-100，青稞 RISC-V3V（构建口径 `rv32imac`，无 F 扩展，见 `docs/③工程历史/①工程规范与构建.md（附录卷 II）` §1.2），最高 200MHz |
| Flash | 992KB = 512KB 零等待 + 480KB 非零等待；扇区 4KB、页 256B |
| SRAM | 200KB，零等待，无 CCM |
| 主时钟 | X1 25MHz 无源晶振 → PLL → 200MHz；无 32.768kHz 晶振 |
| 以太网 | 内置 MAC + 10M/100M PHY，MDI 走 U2.42–U2.45，无外部 PHY |
| 调试 | 2 线 SWD（PA13/PA14）；P2 调试口含 NRST（11-08 网表已重新接入，docs/①硬件/①主控板硬件详情.md §6.1） |
| 启动 | BOOT0=PE12、BOOT1=PB2，板上 10k 下拉、无跳线 |

## 工具链

> **现行（Windows 本机，2026-12-02 起）**：`${userRoot}/.eide/tools/wch-gcc12`（junction → `C:\wch-gcc12`）与
> `${userRoot}/.eide/tools/wch-openocd`（junction → `C:\wch-openocd`）；gcc `riscv-wch-elf-gcc 12.2.0`、
> openocd `0.11.0+dev-snapshot (2026-03-12-15:20)`。下方 Linux 软链布置为**历史存档**。

| 项 | 值 |
|---|---|
| 编译器（经软链） | `/opt/wch-gcc12/bin/riscv-wch-elf-gcc` |
| 编译器真实位置 | `/opt/MounRiver_Studio/MRS-linux-x64/resources/app/resources/linux/components/WCH/Toolchain/RISC-V Embedded GCC12` |
| 版本行 | `riscv-wch-elf-gcc (xPack GNU RISC-V Embedded GCC x86_64) 12.2.0` |
| 备选编译器 | `.../Toolchain/RISC-V Embedded GCC15/bin/riscv32-wch-elf-gcc`，`15.2.0`（目录名同样含空格，需另建软链） |
| 调试器 | `/opt/MounRiver_Studio/MRS-linux-x64/resources/app/resources/linux/components/WCH/OpenOCD/OpenOCD/bin/openocd`，`0.11.0+dev-snapshot (2026-03-12-15:20)` |
| 目标架构 | `-march=rv32imac -mabi=ilp32`（芯片无 F 扩展，禁用 `rv32imafc`/`ilp32f`，见 `docs/③工程历史/①工程规范与构建.md（附录卷 II）` §1.2） |

**历史存档（Linux 时代软链布置，本机现走 junction）**：

```bash
sudo ln -sfn "/opt/MounRiver_Studio/MRS-linux-x64/resources/app/resources/linux/components/WCH/Toolchain/RISC-V Embedded GCC12" /opt/wch-gcc12
```

EIDE 3.27.2 把 post-build / 输出任务的命令交给 `bash -c` 时会丢掉引号并把命令行按空白拆成多段，路径里只要有空格就报 `.../RISC-V: 没有那个文件或目录`（exit 127），`objcopy` 生成 hex/bin、`size` 等任务全部失败。实测证据与原理见 `docs/③工程历史/①工程规范与构建.md（附录卷 II）` §1.7。系统自带 `/usr/local/bin/openocd` 0.12.0 无 `wlink` adapter，不用于本板烧录。

## 烧录

三个固件分别烧到各自的基址，互不覆盖：

| 固件 | 烧录文件 | 基址 |
|---|---|---|
| Bootloader | `build/Bootloader/5230088_boot.elf`（或 `.hex`） | `0x00000000` |
| Recovery | `build/Recovery/5230088_recovery.elf` | `0x0000C000` |
| App | `build/App/5230088_app.elf` | `0x00034000` |

在 EIDE 里对当前工程点 `烧录`（`eide.project.uploadToDevice`），走工程 `uploader = Custom` 里的 OpenOCD 命令行；OpenOCD 的路径与参数见 `docs/③工程历史/①工程规范与构建.md（附录卷 II）` §6。

## 开源许可

本项目以 **GPL-3.0-or-later** 发布（许可全文统一存于 [`LICENSES/`](LICENSES/) 目录，2026-12-05 收拢）。

- 自研代码（三个子工程全部源码、docs/、tool/）：GPL-3.0-or-later。
- 第三方组件保持各自许可证，全文见 [`LICENSES/`](LICENSES/)：
  LwIP（BSD-3-Clause）、WCH CH32V407 外设头文件（沁恒官方声明，仅限沁恒微控制器使用）、
  QP/C++ 8.1.6（GPL-3.0-or-later，与项目许可一致；AO 架构内核，见 docs/②架构契约/①架构与总规划.md §4.13（原 docs/09））。
  FreeRTOS/CMSIS-RTOS2 已于 2026-12-03 QK 内核迁移中从 main 移除（历史版本见
  `freeRTOS` 分支与其 MIT/Apache-2.0 许可文件）。
- **不入库的本地存档**：WCH 完整 EVT 发布包与立创元件规格书 PDF 存放在本机
  `5230088-extras/`（与仓库同级的本地目录，不随仓库分发；EVT 可从沁恒官网
  https://www.wch.cn 下载，元件规格书可从立创商城下载）。选型、换型、建库仍以
  本地存档原厂 PDF 为前提（docs/①硬件/①主控板硬件详情.md §13 规格书优先规则）。
