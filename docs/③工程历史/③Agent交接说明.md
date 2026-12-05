# 32 Agent 交接说明（2026-12-05，会话交接）

> **定位**：给下一个接盘 agent 的完整上下文。阅读顺序：本文件 → docs/①硬件/①主控板硬件详情.md 附录 A（规则与进度）→ docs/②架构契约/①架构与总规划.md（架构与总规划，29+4 条裁决与 M9~M12 路线）→ docs/②架构契约/②接口契约.md（接口契约，附录卷 II 为 AO 契约）→ docs/③工程历史/①工程规范与构建.md（附录卷 II）（构建/烧录纪律）。
> **交接时状态**：**M0~M8 + M9-a/b/c/d + M10（Ports/）+ M11（RecordStore）全部实施完成，代码侧设计文档全实现，四目标构建全绿，clangd 零诊断**；板上验证尚未启动（HSE 硬件故障未修）；M12（pl_* 本体类化）已排入设计文档待实施。
> **板上状态**：HSE 间歇停振未修、以太网/串口不可用、LinkE 已物理断开供电、板子由外部 5V 供电。

---

## 1. 项目定位与当前阶段

- **仓库**：Vansama74/5230088（GPL-3.0），CH32V407VET6 主控卡固件，EIDE 三工程（App/Bootloader/Recovery）+ 仓库根 Common/ 公共库 + Ports/ 自研 QP 端口。
- **架构**：App = QP/C++ 8.1.6 + QK 单栈（五 AO：Led/Supervisor/Net/Test/Diag，CRTP 骨架 AoBase）；Boot/Recovery = 裸机主循环 + StartupBase 派生 + C++ 类。
- **路线完成度**（docs/③工程历史/②OOP路线史.md + docs/②架构契约/①架构与总规划.md §6）：
  - P0 → M4' → M5' → M6 → M7：Common 单一来源、0E 升级全链路、Boot 决策链、六模块类化、Boot 副本删除（板上验收：M4'/M5'）。
  - M8：启动编排类化（hal::Fault/hal::Crc::selftest/app::Startup/ao::Stats）。
  - **M9-a**：hal::LedBlinker 六模式引擎 + common::StartupBase Template Method（三 main 收缩为 `s_startup.run()`）+ dev::Led 删除。
  - **M9-b**：通道层骨架全量——hal::Dma（Req 全表+ADC 循环扫描）、hal::Adc、dev::Di/Do/Dac/Pwm/Adc、ChannelBank CRTP、输出注册表（18 项）、dev::SpiBus（轮询+DMA 异步）、dev::UartPort、dev::InputMonitor（多订阅 sink）、iap::Command 对象表、IUsart/dev::IEth ChipBackend、HseMonitor 观测封装。
  - **M9-c**：消费面与归档——eth/net 垫片销项、hal_usart 公开头去芯片化、dev::TestKey 类化、②接口契约 §12 物理删除、dev_eth 垫片删除（逻辑并入 dev::Eth）、类文件命名统一（dev_test_key.hpp/dev_dip_switch.hpp）。
  - **M9-d**：rec::MainLoop 类化。
  - **M10**：自研 QP 端口移出 ThirdParty → Ports/riscv-wch/qk/（-w 覆盖消除）。
  - **M11**：RecordStore CRTP（BootMeta/Param 双份记录归一）。
  - **#29 力度升级**：AO 骨架 CRTP、SPI DMA 异步、kernel::Result<T,Err> 类型（渐进迁移）、EventSink 多订阅、dev::IEth。
- **体积**：App 155,500 B（59.32%）/ AppDebug 155,920 B（59.48%）/ Boot 19,292 B（58.87%，65% 门禁内）/ Recovery 46,264 B（28.24%）。
- **目录结构**：docs/ 三层（①硬件/②架构契约/③工程历史）；LICENSES/（全部许可）；根 .clangd（多 fragment 按路径选编译数据库）。

## 2. 板上当前硬件状态（关键！）

1. **HSE 25MHz 晶振"能起振但维持不住"**：强制置 HSEON 后 HSERDY 立即置位；自然运行下间歇停振，系统在 200MHz（HSE-PLL）与 180MHz（硬件兜底）之间摆动。**以太网不可用**（ETHPLL 必须 HSE）。
2. **供电根因已定位（2026-12-04 晚）**：WCH-LinkE 的 3.3V 输出（约 100mA）不足 MCU+PHY 峰值需求——已**物理断开**，板子由外部可调 5V 供电（该 5V 还挂载其他设备）。
3. **待排除**：外部供电下 HSE 仍间歇。剩余怀疑：5V 轨纹波（可调电源挂载其他设备）或晶振起振裕度（X1 焊接 / C13/C8=33pF）。
4. **串口受限**：180MHz 兜底态下 UART1 实际波特率约 103680（超 WCH-Link SERIAL 上限），串口日志不可用；网络同样不可用。**App 状态优先用 LED 与调试器寄存器判断**。

## 3. 调试纪律（血泪教训，违反即浪费时间）

1. **HSE 停振板上避免密集 halt/resume**：App 的停振恢复状态机会被打乱，引发"启动→死亡→复位"循环，fail_count ≥3 后 Boot 持续判失败进 Recovery。**观察优先用 LED；读寄存器单次操作、长间隔。**
2. **LinkE 写通道降级是重复性故障**：`program` 在 offset 0 失败。软件侧尝试全无效——**唯一恢复是请用户物理重插 WCH-LinkE**。见 `error writing to flash at address 0x0` 直接开口要求。
3. **禁止用 LinkE 3.3V/5V 给板子供电**（§2）；物理断开才是彻底方案。
4. **烧录**：只烧组合镜像，只生成到 App 末尾（358KB），不要填充全片 1MB。烧录耗时约 20 分钟 @1000kHz。
5. **烧录后核可能 halt**：必须 `wlink_reset_resume` 释放。
6. **组合镜像会清 BOOTMETA** → Boot 走"无记录→默认→Recovery"，预期行为；需直接进 App 时注入合法 meta。
7. **不要用调试器直写 flash**；**fail_count ≥3 且板子在 Recovery 循环，只能重烧干净镜像恢复**。
8. **clangd 配置勿再动**（2026-12-05 根治）：根 `.clangd`（三 fragment 按路径选编译数据库）+ 三工程 `.clangd` 是三次修复的成果；曾有并行会话反复回写坏形态（`-isystemc:` 连写）导致拉锯——**任何会话不得再改这四个文件**；切 AppDebug target 后回切 App 需核对 `App/.clangd` 的 CompilationDatabase 指回 build/App（EIDE 回写副作用，2026-12-05 实证）。

## 4. 常用命令速查

```bash
# 构建（EIDE MCP；十六进制串为三个工程的 miscInfo.uid 指纹，非构建命令）：boot 5411dbb3f6af08fb0236984d399fe765、
#                    app ddc7f97d64185ecb99dd9c1fcf0a800a、
#                    recovery 037d824fd684cb9b93d34b800798f452
# target 名：App / AppDebug / Bootloader / Recovery；产物 build/App|AppDebug|Bootloader|Recovery，
# hex+bin 自动 copy 到 build 根（5230088_*.hex/.bin）；构建前改过 eide.yml 需先 eide_reload

# check_sync（改 Common/ 或 eide.yml 后必跑）
python tool/check_sync.py

# clangd 全量审查（LLVM clangd 23.1.7；脚本在 %LOCALAPPDATA%\Temp\5230088\
# （即 C:\Users\yy\AppData\Local\Temp\5230088\）：clangd_full2.py 全量审计 / clangd_cats.py 分类统计）
# 注意 Git Bash 的 /tmp 指向 %TEMP%（本机 I:\Temp\yy），与上述目录不是同一处；期望结果：TOTAL 0

# 烧录（组合镜像，358KB，约 20 分钟）
OPENOCD="$HOME/.eide/tools/wch-openocd/OpenOCD/bin/openocd.exe"
CFG="$HOME/.eide/tools/wch-openocd/OpenOCD/bin/wch-riscv.cfg"
"$OPENOCD" -f "$CFG" -c "two_wires" -c "adapter speed 1000" \
  -c "init" -c "program {E:/5230088/build/combined_flash_meta.bin} 0x0 reset exit"

# 释放核心（烧录后/调试后）
"$OPENOCD" -f "$CFG" -c "init" -c "halt" -c "wlink_reset_resume" -c "shutdown"

# 读状态（单次、低干扰）
"$OPENOCD" -f "$CFG" -c "init" -c "halt" -c "reg mtvec" -c "mdw 0x20000ec0 1" -c "shutdown"
```

**关键 RAM 地址（随构建变化，读前先 `nm` 确认）**：
- `hal::Tick::s_ms`（App tick）：nm 查 `_ZN3hal4Tick4s_msE`（历史值 0x20000EC0）
- pl_sys 状态：s_state/s_hse_lost/s_service_req/s_sig0/s_monitor_ticks（nm 查 `_ZL7s_state` 等）
- App 故障记录：`hal::Fault` 的 `.noinit` 静态，nm 查 `s_fault`（历史值 0x200218F8；格式 magic+kind+mepc+mcause+mtval+count+mod+id，32 字节）；Boot 侧为固定地址 0x20022000
- BootMeta：slot A=0x00008000、slot B=0x00009000（主映射；0x0800 系为 alias 区，禁止使用）（0x08=seq、0x0C=update_sta、0x10=flags、0x64=fail_count）
- RCC：CTLR=0x40021000（bit16 HSEON/bit17 HSERDY）、CFGR0=0x40021004（SWS bits[3:2]）、CFGR2=0x4002102C、RSTSCKR=0x40021024

**状态判据**：
- App 在跑：`reg mtvec`=0x00034003 且 tick 递增
- App 确认成功：BootMeta 最新槽 flags=0、fail_count=0
- HSE 状态：CTLR bit16/17（HSEON/HSERDY）、CFGR0 SWS==8(PLL)+PLLSRC(HSE)
- 板子目标：Boot STAT 2s 闪、Recovery STAT 1s 两闪、App STAT 常亮+RUN 3s 呼吸

## 5. 交接时进行中的事

**板上验证尚未启动**（HSE 硬件故障未修）。零干扰 LED 复测的历史结果未记录（用户未回报）；新固件（M9~M11 后）**尚未烧录**，build/combined_flash_meta.bin 是旧固件——板上验证前需重新生成组合镜像。

**并行会话未提交改动**：`Common/Platform/Src/pl_net_adapt.cpp` 有 35 行未提交 diff（并行会话所为：`hal_log.hpp` include 位置上移 + 数处大括号风格重排），语义等价、不触碰；随下一轮文档提交由用户裁决是否保留。

## 6. 待办（按优先级）

1. **板上验证（阻塞业务）**：LED 复测（新固件烧录后）→ HSE 硬件排查（单独供电/示波器看 X1 与 VCC 纹波/补焊 X1/C13/C8）→ 单通道验证清单（M9-b 各通道：DI 翻转/DO 输出/ADC 校准/DAC-PWM 波形/SPI 回环/串口收发，寄存器细节多标注"待板上验证校对"）→ 0E 升级全链路回归（M6~M11 重构后）→ **M12-c pl_sys 时钟树类化回归（板上验证第一优先，HSE 兜底逻辑不可无验证放行）**。
2. **M12 pl_* 本体类化（已排设计文档 §4.16）**：a 垫片吸收（pl_gpio/irq/rtc_bkp/uart，纯减法）；b hal::EthMac+EthPhy + svc::Net 全吸收 + dev::Eth 公开头去 pl_eth 类型；c pl_sys 时钟树。三批全静态（用户裁决），c 的板上回归见待办 1。
3. **测试件删除**（app_net_test/app_uart_test）：板上验证完成后由用户触发。
4. **业务功能（最大缺口）**：主控卡业务层已备通道骨架（dev::Di/Do/Dac/Pwm/Adc/SpiBus/UartPort/InputMonitor + 输出注册表），**业务协议未提供**——主控卡与扩展卡/上位机交互定义到位后按 docs/②架构契约/①架构与总规划.md §6「业务协议到达后」落地解析器与互锁。
5. 小项：Recovery USART1 救援通道（docs/②架构契约/④远程升级协议.md 提及推迟）；kernel::Result<T,Err> 的全仓 err_t 渐进迁移（类型已落地，存量接口待换）。
6. **契约冻结搬运（文档收尾）**：docs/②架构契约/①架构与总规划.md §4.1~§4.10（hal::Dma/Adc/LedBlinker、dev::Di/Do/Adc/Dac/Pwm/SpiBus/UartPort/InputMonitor 契约，现行源）冻结入 docs/②架构契约/②接口契约.md（附录卷 II），与 §4 头部与 ②接口契约 §9 待设计清单的占位条目同步销账。

## 7. 仓库与提交纪律

- **commit/push 只在用户明确要求时**；提交信息 `<类型>(<范围>): <中文主题>`，行尾用 `git -c core.autocrlf=false` 保护 CRLF/LF 混合历史。
- 改 Common/ 或任一 eide.yml 后必须 `python tool/check_sync.py` 全绿。
- 文档是唯一事实源：改代码必须同步 docs/ 对应章节。
- 报告写 `/tmp/5230088/`（本机 Git Bash 实际解析为 `I:\Temp\yy\5230088`，%TEMP% 重定向所致），不污染工程目录。
- **clangd 四个配置文件（根 .clangd + App/Bootloader/Recovery 各一）不得再修改**（§3 纪律 8）。
