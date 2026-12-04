# 32 Agent 交接说明（2026-12-04 晚，会话交接）

> **定位**：给下一个接盘 agent 的完整上下文。阅读顺序：本文件 → docs/①硬件/①主控板硬件详情.md 附录 A（规则与进度）→ docs/③工程历史/②OOP路线史.md（OOP 路线，已收口）→ docs/②架构契约/②接口契约.md（HAL 契约，M6 已类化）→ docs/③工程历史/①工程规范与构建.md（附录卷 II）（构建/烧录纪律）。
> **交接时状态**：M0~M7 全部完成（静态验证全绿）；**M8（启动编排与角色层类化，docs/②架构契约/①架构与总规划.md）已于当晚实施完成（静态全绿，M8-d 后置）**；板子做零干扰 LED 复测中（见 §5），用户观察 10 分钟，结果待记录。

---

## 1. 项目定位与当前阶段

- **仓库**：Vansama74/5230088（GPL-3.0），CH32V407VET6 主控卡固件，EIDE 三工程（App/Bootloader/Recovery）+ 根 Common/ 公共库。
- **架构**：App = QP/C++ 8.1.6 + QK 单栈（五 AO：Led/Supervisor/Net/Test/Diag）；Boot/Recovery = 裸机主循环 + C++ 类（不引入 QP，docs/②架构契约/①架构与总规划.md §4.13（原 docs/09 §170 决策）。
- **路线图**：docs/③工程历史/②OOP路线史.md v4 的 P0 → M4' → M5' → M6 → M7 **静态部分全部完成**（最后一次提交 `9d13138` 之后的文档提交见 git log）。
  - M4'：0E 远程升级全链路（UDP 10011，两轮板上验收）。
  - M5'：Boot 决策/安装/回滚/跳转。
  - M6：App 六模块类化（Crc/Iwdg/Log/Flash/Assert/Rtt → `hal::` 类），附录 C C1~C10 全部处置（C2/C7 评审保留）。
  - M7：Boot 自研 pl_* 副本删除（仅 `pl_sys.cpp` HSI-only 特化保留），check_sync 三工程全绿。
- **体积**：Boot 18,580 B（56.7%）/ App 145,896 B（55.7%）/ Recovery 45,220 B（27.6%）。

## 2. 板上当前硬件状态（关键！）

1. **HSE 25MHz 晶振"能起振但维持不住"**：强制置 HSEON 后 HSERDY 立即置位；自然运行下间歇停振，系统在 200MHz（HSE-PLL）与 180MHz（硬件兜底：PLL 源被切 HSI）之间摆动。**以太网不可用**（ETHPLL 必须 HSE）。
2. **供电根因已定位（2026-12-04 晚）**：此前长期用 **WCH-LinkE 的 3.3V 输出（约 100mA）给板子供电**——不足 MCU+PHY 峰值需求，导致 App 启动即死、反复进 Recovery（fail_count 累积）、flash 编程失败（读正常写失败）、调试链路降级。**换外部 5V 后 App 稳定运行 181 秒**。用户已**物理断开 LinkE 的 3.3V 供电**，板子由外部可调 5V 供电（该 5V 还挂载其他设备）。
3. **待排除**：外部供电下 HSE 仍间歇（恢复流程短暂成功又掉回）。剩余怀疑：5V 轨纹波（可调电源挂载其他设备）或晶振起振裕度（X1 焊接 / C13/C8=33pF）。
4. **串口受限**：180MHz 兜底态下 UART1 实际波特率约 103680（超出 WCH-Link SERIAL 上限），串口日志不可用；网络同样不可用。**App 状态优先用 LED 与调试器寄存器判断**。

## 3. 调试纪律（血泪教训，违反即浪费时间）

1. **HSE 停振板上避免密集 halt/resume**：App 的停振恢复状态机会被打乱，引发"启动→死亡→复位"循环，fail_count 累积到 ≥3 后 Boot 持续判失败进 Recovery。**观察优先用 LED；需要读寄存器时单次操作、长间隔。**
2. **LinkE 写通道降级是重复性故障**：`examine`/读 flash 正常但 `program` 在 offset 0 失败。软件侧尝试全无效（速度 500/1000/6000、清读保护 `flash protect 0 0 143 off`、多次重试）——**唯一恢复是请用户物理重插 WCH-LinkE**。见 `error writing to flash at address 0x0` 直接开口要求。
3. **禁止用 LinkE 3.3V/5V 给板子供电**（见 §2）；`tool/wch_link_power.ps1 -State Off` 管不住 openocd/wlink 驱动的副作用，物理断开才是彻底方案。
4. **烧录**：只烧组合镜像，只生成到 App 末尾（358KB），不要填充全片 1MB。烧录耗时约 20 分钟 @1000kHz，前台等或者后台 + 定期查（先例：`run_in_background` + `until ! tasklist ...`）。
5. **烧录后核可能 halt**：必须 `wlink_reset_resume` 释放。
6. **组合镜像会清 BOOTMETA**（0x8000-0x9FFF 为 0xFF）→ Boot 走"无记录→默认→Recovery"，预期行为；需要直接进 App 时用 `tool/` 思路注入合法 meta（见 §4 的 combined_flash_meta.bin 生成法）。
7. **不要用调试器直写 flash**（docs/③工程历史/①工程规范与构建.md（附录卷 II） 纪律）；调试器直写会破坏 FPEC/调试器握手状态。
8. **fail_count 恢复**：一旦 ≥3 且板子在 Recovery 循环，**只能重烧干净镜像**（含 meta 注入）恢复；调试器不能修改 flash。

## 4. 常用命令速查

```bash
# 构建（EIDE MCP；下文十六进制串为三个工程的 miscInfo.uid 指纹，非构建命令）：boot 5411dbb3f6af08fb0236984d399fe765、
#                    app ddc7f97d64185ecb99dd9c1fcf0a800a、
#                    recovery 037d824fd684cb9b93d34b800798f452
# 构建前改过 eide.yml 需先 eide_reload

# check_sync（改 Common/ 或 eide.yml 后必跑）
python tool/check_sync.py

# 烧录（组合镜像，358KB，约 20 分钟）
OPENOCD="$HOME/.eide/tools/wch-openocd/OpenOCD/bin/openocd.exe"
CFG="$HOME/.eide/tools/wch-openocd/OpenOCD/bin/wch-riscv.cfg"
"$OPENOCD" -f "$CFG" -c "two_wires" -c "adapter speed 1000" \
  -c "init" -c "program {E:/5230088/build/combined_flash_meta.bin} 0x0 reset exit"

# 释放核心（烧录后/调试后）
"$OPENOCD" -f "$CFG" -c "init" -c "halt" -c "wlink_reset_resume" -c "shutdown"

# 读状态（单次、低干扰）
"$OPENOCD" -f "$CFG" -c "init" -c "halt" -c "reg mtvec" -c "mdw 0x20000ec0 1" -c "shutdown"

# 组合镜像生成（含干净 meta，358KB 裁剪）：参考本会话脚本（boot@0 + recovery@0xC000
# + app@0x34000 + meta@0x8000/0x9000，见 git 历史的 build 脚本或重写）

# LinkE 输出控制（物理断开前用；注意不持久）
powershell -ExecutionPolicy Bypass -File tool\wch_link_power.ps1 -State Off
```

**关键 RAM 地址（随构建变化，读前先 `nm` 确认）**：
- `hal::Tick::s_ms`（App tick）：nm 查 `_ZN3hal4Tick4s_msE`（本会话最后为 0x20000EC0）
- pl_sys 状态：s_state/s_hse_lost/s_service_req/s_sig0/s_monitor_ticks（nm 查 `_ZL7s_state` 等）
- App 故障记录（M8-b 起为 `hal::Fault` 的 `.noinit` 静态，nm 查 `s_fault`，本会话 0x200218F8；格式 magic+kind+mepc+mcause+mtval+count+mod+id，32 字节）；Boot 侧为固定地址 0x20022000（docs/②架构契约/①架构与总规划.md §3.2）
- BootMeta：slot A=0x00008000、slot B=0x00009000（主映射；0x0800 系为 alias 区，禁止使用）（0x08=seq、0x0C=update_sta、0x10=flags、0x64=fail_count）
- RCC：CTLR=0x40021000（bit16 HSEON/bit17 HSERDY）、CFGR0=0x40021004（SWS bits[3:2]）、CFGR2=0x4002102C、RSTSCKR=0x40021024

**状态判据**：
- App 在跑：`reg mtvec`=0x00034003 且 tick 递增
- App 确认成功：BootMeta 最新槽 flags=0、fail_count=0
- HSE 状态：CTLR bit16/17（HSEON/HSERDY）、CFGR0 SWS==8(PLL)+PLLSRC(HSE)
- 板子目标：Boot STAT 2s 闪、Recovery STAT 1s 两闪、App STAT 常亮+RUN 3s 呼吸

## 5. 交接时进行中的事

**零干扰 LED 复测**（用户执行）：已烧录干净镜像（`build/combined_flash_meta.bin`，最新固件 + 干净 meta），核已释放，**调试器已停止**。用户观察 LED 10 分钟：
- App 正常 = STAT 常亮 + RUN 3s 呼吸
- Recovery = STAT 一秒两闪 + RUN 常亮
- Boot 循环 = STAT 两秒一闪

**结果记录到本节**（下一个 agent 收到用户反馈后填写）：
- 观察开始时间：____
- 现象：____
- 中途变化（若有）：____

## 6. 待办（按优先级）

1. **（阻塞中）零干扰复测结果**：若 App 稳定 → 供电为根因，继续验证 HSE；若仍进 Recovery → 深挖 App 在 HSE 恢复循环中的崩溃点（hal::Fault 记录/栈）。
2. **HSE 硬件排查**：单独给板子供电（断开可调电源上的其他 5V 设备）再测；示波器看 X1 波形与 VCC 纹波；补焊 X1/C13/C8。
3. **网络功能恢复后**：0E 升级全链路板上回归（M6/M7 重构后的完整验收）；串口 115200 日志。
4. **业务功能（最大缺口）**：主控卡业务层未开发——DI（CN1）/DO（CN3，含 do_safe_mask）/ADC（CN5，adc_zero/gain）/串口业务通道（USART3/7/8，PARAM baud[3]）/SPI（CN2）。**需要用户提供业务协议**（主控卡与扩展卡/上位机交互定义，docs 中尚无）。
5. 小项：Recovery USART1 救援通道（docs/②架构契约/④远程升级协议.md 提及推迟）；docs/②架构契约/②接口契约.md 剩余的 38 处旧函数名引用收尾。

## 7. 仓库与提交纪律

- **commit/push 只在用户明确要求时**；提交信息 `<类型>(<范围>): <中文主题>`，行尾用 `git -c core.autocrlf=false` 保护 CRLF/LF 混合历史。
- 改 Common/ 或任一 eide.yml 后必须 `python tool/check_sync.py` 全绿。
- 文档是唯一事实源：改代码必须同步 docs/ 对应章节。
- 报告写 `/tmp/5230088/`，不污染工程目录。
