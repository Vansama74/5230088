# 02 HAL / BSP 接口设计

> **路径约定（2026-12-04 P0 后）**：文中 `Config/`、`Platform/`、`Kernel/`、
> `Device/` 路径均**相对于仓库根 `Common/`**（自研公共层单一来源，docs/11
> 裁决 4=B、P0 已落地；三工程 `../Common` 引用，docs/04 §5.2）。`Compiler/`、
> `Core/`、`ThirdParty/` 仍为三工程各一份实体拷贝（同步规则见 `docs/04` §5.6）。
> 历史（至 2026-12-03）：路径曾相对各子工程根、三副本拷贝。
> **位号口径（2026-11-09）**：本文位号一律以 `docs/00` §10 与 `07` 网表（demo7 2026-11-08）为准，**demo7 之前的旧板位号已全部作废**（本文曾残留 C15/C4、R43 等旧位号，见 §1.1、§4.1）。

## 0. 通用约定

### 0.1 返回值与错误码

- 统一返回 `int32_t`：`0` 成功，负数为错误码，正数只用于「字节数/条目数」类返回值。
- 不使用正数表示错误。错误码定义在 `Kernel/Inc/err_code.h`；三个子工程各持一份副本，内容必须一致（`docs/04` §5.6 的 A 类）。

```c
typedef enum {
    ERR_OK          = 0,
    ERR_PARAM       = -1,
    ERR_TIMEOUT     = -2,
    ERR_BUSY        = -3,
    ERR_IO          = -4,
    ERR_NOMEM       = -5,
    ERR_CRC         = -6,
    ERR_NOT_FOUND   = -7,
    ERR_UNSUPPORTED = -8,
    ERR_STATE       = -9,
    ERR_FLASH       = -10,
    ERR_VERIFY      = -11,
} err_t;
```

### 0.2 句柄与类型

- Platform 句柄一律 `typedef void *pl_xxx_handle_t`；`sizeof` 不可知，不得解引用。
- 芯片寄存器结构体、外设库类型、中断号不出现在 `Platform/Inc/*.h`。
- 所有缓冲区由调用方提供，长度由调用方保证；库内不做动态分配。

### 0.3 上下文

| 上下文 | 允许调用 |
|---|---|
| 复位后、RTOS 前 | `pl_sys`、`pl_gpio`、`pl_tick`、`pl_irq`、`pl_flash`、`pl_crc`、`pl_iwdg`、`pl_rtc_bkp`、`pl_uart` 的初始化与轮询式 API |
| 任务 | 全部 API |
| ISR | 仅各模块标注「ISR 可调用」的 API；禁止 Flash 擦写、`pl_delay_*`、`pl_log`（`pl_log_isr` 除外）、任何等待 |

### 0.4 时间与长度

- 所有超时参数为毫秒 `uint32_t`，`0` 表示不等待。
- 所有长度参数为字节 `uint32_t`，除非函数名标注 `words`。
- 所有地址为 32 位物理地址，Flash 区 `0x0000_0000` 起（Code Flash 主映射；`0x0800_0000` 系为 alias region，禁止使用）。

### 0.5 初始化注册

| 段 | 层级 | 本工程注册内容 |
|---|---|---|
| `.hw_initcall.0` | hw_pre | `pl_sys_init`、`pl_gpio_init`、`pl_irq_init` |
| `.hw_initcall.1` | hw_pl | `pl_tick_init`、`pl_dma_init`、`pl_uart_init`、`pl_log_init`、`pl_rtt_init`、`pl_crc_init`、`pl_flash_init`、`pl_rtc_bkp_init`、`pl_iwdg_init`、`pl_spi_init`、`pl_adc_init`、`pl_dac_init`、`pl_pwm_init`、`pl_eth_init` |
| `.hw_initcall.2` | hw_dev | `dev_led_init`、`dev_dipswitch_init`、`dev_do_init`、`dev_di_init`、`dev_uart_port_init`、`dev_spi_bus_init`、`dev_param_init`、`dev_bootmeta_init`、`dev_wdg_init`、`dev_eth_init`、`dev_adc_init`、`dev_dac_init`、`dev_pwm_init`（`dev_testkey_init` 为框架空桩，尚未注册） |
| `.hw_initcall.3` | hw_post | `pl_net_init` |
| `.sw_initcall.3` | sw_app | 仅 app：`app_ota_init` 等上层模块 |

表中网络、模拟、SPI 模块仅在该目标编入时注册；boot 目标不注册 `pl_eth_init`、`pl_net_init` 及模拟/SPI 模块。

sw 段当前仅落地 `sw_app`（`.sw_initcall.3`）；RTOS 落地后按五级展开（`sw_pre/pl/dev/app/post` 与 `sw_board_init()`，docs/01 §8.2）。

初始化函数必须幂等：重复调用返回 `ERR_OK` 且不重复配置硬件。被依赖模块在依赖者内部按需先初始化，不依赖链接顺序。

注册到 initcall 的函数签名固定为 `void fn(void)`。需要参数或需要返回错误的初始化另设 `err_t fn_setup(...)`，由 `fn` 内部以默认参数调用，或由上层显式调用；`fn` 内部记录失败状态，后续 API 返回 `ERR_STATE`。

## 1. 系统

### 1.0 启动序列

三个目标共用复位入口 `Compiler/startup_ch32v407.c` → `SystemInit()` → `main()`；`main()` 由各自顶层代码实现。

| 阶段 | boot | recovery | app |
|---|---|---|---|
| 1 | `pl_sys_init()`、`pl_gpio_init()` | 同 boot | 同 boot |
| 2 | `initcall_run(.hw_initcall)` | 同 boot | 同 boot |
| 3 | `pl_iwdg_start()` [待接入] | `pl_iwdg_start()` [待接入] | 裸机：见下注（网口 bring-up 之后） |
| 4 | `boot_decide()` | `dev_eth_start()`（`pl_eth_start` + `pl_net_up`）、`rec_iap_init()` | `osKernelInitialize()` → 创建 `init_task`（静态 TCB/栈）→ `taskDISABLE_INTERRUPTS()` → `osKernelStart()` |
| 5 | `boot_install_from_staging()` / `boot_restore_golden()` | `for(;;)`：`rec_iap_poll()`、`pl_net_poll()`、`dev_eth_poll_link()`（`pl_iwdg_feed()` 待 IWDG 接入后加入） | `init_task`：`app_rtos_setup()`（延时委托）→ `dev_eth_start()` → `initcall_run(.sw_initcall)` → 创建 `compat_task` → `osThreadExit()` |
| 6 | `boot_jump_to_app()` | 不返回 | `compat_task`（临时兼容任务，osPriorityNormal）：`pl_iwdg_start()`（首轮）→ `for(;;)` 每 1 tick：喂狗、`pl_log_poll`、`pl_sys_clk_service`、网口轮询/链路/重建、LED 心跳、10s 节拍核验（§12.10 打点） |

> **app RTOS 骨架（已落地，2026-11-04）实际顺序与上表一致**。与裸机版的两处差异：
> ① `pl_iwdg_start()` 从「主循环前」移到 `compat_task` 首轮——该任务创建于网口
> bring-up 之后，窗口语义等价（启动路径最长阻塞 ≈5.2s 期间看门狗未启动，不被误杀）；
> 喂狗在 compat 任务每轮执行，该任务即系统最低优先级用户任务（与 3833024
> 「最低优先级周期任务喂狗」一致，保留主路径卡死→停喂→复位的裸机等价语义）。
> ② 主循环 1ms 忙等改为 `osDelay(1)` 让出（`pl_delay_ms` 委托化，§1.2）。
> 阶段 4 的 `taskDISABLE_INTERRUPTS()` 原因见 §12.10（启动 CSR 差异分析）。

> **app 裸机阶段（历史记录，2026-11-04 起已被 RTOS 骨架取代，见上表第 4–6 行注）实际顺序**：`dev_eth_start()`（bring-up 失败——含
> `ERR_TIMEOUT`——即调 `app_eth_rebuild()` 进入 5s 非阻塞重试）→ `pl_iwdg_start()` →
> 主循环每轮 `pl_iwdg_feed()`。`pl_iwdg_start()` 放在网口 bring-up 之后的原因：启动路径
> 最长阻塞 ≈5.2s（3s 链路等待 + 2.2s PHY 自协商重建）超过 5s 看门狗窗口
> （`BOARD_IWDG_TIMEOUT_MS`），提前启动会被误杀；主循环单次迭代最坏阻塞 ≈2.2s < 5s，
> HSE 停振期间主循环在 HSI 下照常运行、喂狗不中断，不会形成复位循环。boot/recovery
> 的 `pl_iwdg_start()` 待接入（本轮仅 App 接入并上板验证，§1.4）。

阶段 4–6 的判定条件与状态迁移见 `docs/05_Flash分区与Bootloader.md`；IAP 收发见 `docs/06_远程升级协议.md`。

> recovery 的网口板级（`pl_eth`/`pl_net`/`dev_eth` 与 `ThirdParty/LwIP`）与 app 逐字节一致
> （2026-11-03 第二阶段同步）；boot 不编入网口（`docs/05` §6.1）。recovery 主循环当前为
> 骨架：`rec_iap_poll()` 为空桩（UDP 10011/USART1 帧协议待 `iap_core` 落地，`docs/06` §2.1）。

### 1.1 pl_sys — 时钟、复位、唯一 ID、跳转

| 项 | 内容 |
|---|---|
| 职责 | 建立 25MHz HSE → 200MHz SYSCLK；提供复位、复位原因、唯一 ID、跳转原语 |
| 头文件 | `Platform/Inc/pl_sys.h` |
| 初始化 | `void pl_sys_init(void)`，注册于 `.hw_initcall.0`；调试构建（`BOARD_SDI_PRINTF_ENABLE=1`）时顺带使能 SDI printf（等价 EVT `SDI_Printf_Enable`，需 WCH-LinkE 固件 ≥2.10） |
| 中断/DMA | 不使用 |

```c
typedef struct {
    uint32_t raw;   /* 复位状态寄存器原值 */
    bool por;       /* 上电/掉电复位 */
    bool pin;       /* NRST 引脚复位 */
    bool iwdg;      /* 独立看门狗复位 */
    bool soft;      /* 软件复位 */
    bool lowpower;  /* 低功耗复位 */
} pl_reset_cause_t;

void            pl_sys_init(void);
void            pl_sys_clk_service(void);     /* 主循环 1ms 级调用：停振自适应 + HSE 重试恢复 */
uint32_t        pl_sys_clk_events_take(void); /* 取走并清零 PL_SYS_EV_* 事件位 */
uint32_t        pl_sys_clk_hz(void);          /* 返回 HCLK 实际值，Hz（按寄存器解码，非宏） */
uint32_t        pl_sys_pclk_hz(uint8_t bus);  /* bus: 0=APB1, 1=APB2；返回外设时钟 Hz */
err_t           pl_sys_last_error(void);      /* 最近一次时钟配置结果；HSE 失败或停振期间为 ERR_IO */
bool            pl_sys_hse_lost(void);        /* 当前是否处于 HSE 失效态（首次检出即置位，恢复后清零） */
pl_reset_cause_t pl_sys_reset_cause(void);    /* 纯读，不清标志 */
void            pl_sys_uid(uint8_t out[12]);  /* 96 位唯一 ID，小端字节序 */
void            pl_sys_reset(void);           /* 软件复位，不返回 */
void            pl_sys_jump(uint32_t entry);  /* 关中断、停外设后跳转，不返回 */
void            pl_sys_deinit(void);          /* 关闭本工程使能的外设时钟与中断 */
err_t           pl_sys_clk_change_register(pl_sys_clk_cb_t cb); /* 时钟变化回调（单槽）；
                                                     cb(old_hz, new_hz) 在 pl_sys_clk_service()
                                                     内、pl_tick_reconfig() 之后同步执行
                                                     （任务上下文、中断开启、非 ISR/NMI）。
                                                     RTOS 接入后 App 用它重算 SysTick CMP，
                                                     保持 RTOS tick 恒 1kHz（§12.10）。
                                                     boot/recovery 不使用 */
```

事件位（`pl_sys_clk_events_take()` 返回，可组合）：`PL_SYS_EV_HSE_LOST`（进入失效态）、
`PL_SYS_EV_HSE_RECOVERED`（恢复 200MHz）、`PL_SYS_EV_CLK_CHANGED`（实际频率变化）、
`PL_SYS_EV_CSS_TRIGGERED`（CSS 硬件兜底触发，NMI 上报计数，2026-11-04 起）。
应用取到事件后必须**先**按新 PCLK 重配 UART 波特率、再打日志；恢复事件还要重建网口。

**时钟树**

| 节点 | 取值 | 状态 |
|---|---|---|
| X1 | 25MHz 无源晶振，±20ppm（`X49SD25MSD2SC`，HC-49US），**CL = 20pF**，两端 **C13/C8** = **33pF C0G** | 硬件确定（2026-10-29 变更：C13/C8 由 15pF NP0 改 33pF C0G；实际 CL = 33/2 + Cstray(3~5pF) = 19.5~21.5pF。旧值 15pF 对应 CL≈11pF，估算频偏 150~190ppm）**[2026-11-09 位号更正]**：原写 **C15/C4** 是 demo7 之前的旧位号——C15 是 VCC 去耦、C4 是 CB 去耦，按旧位号会把 33pF 装到去耦位；实际晶振负载电容为 **C13/C8**（00 §10.2/07 网表） |
| HSE | 25MHz | 硬件确定（2026-10-28 修复后连续观测 60s 未再停振；停振表现为硬件自动兜底到 PLL-from-HSI，见下行） |
| SYSPLL | HSE×16 = 400MHz，输出经 SYSPLLDIV1 | 已实现（`pl_sys.c`），2026-10-28 上板寄存器级验证建立成功 |
| SYSCLK | 200MHz（= SYSPLL / HPRE_DIV2） | 数据手册上限 |
| AHB | 200MHz（HPRE_DIV2） | 已实现 |
| APB1 / APB2 | 200MHz（PPRE1/2_DIV1） | 已实现 |
| Flash 等待周期 | SCKMOD = SYSPLL/2 | 已实现（配后立即上锁） |
| ETH PLL | OSC_IN(HSE) → ETH PLL → /5 → ETH PHY | 已实现（`pl_eth.c`：`eth_clocks_on()` 先关再置 `ETHPLLON`、等 `ETHPLLRDY`；只由 HSE 驱动，HSE 停振则 PHY 无时钟） |
| 运行中停振 | 检测：TIM6 1ms 回调、100ms 节流；处理：主循环 `pl_sys_clk_service()` | 已实现（2026-10-28 改版）：**接受硬件实际频率自适应 + 周期重试 HSE + 恢复后重建 ETHPLL/PHY**，不再与硬件兜底抢写 |
| CSS（时钟安全系统） | `CTLR.CSSON=1`（HSE/PLL 稳定后由 `pl_sys.c` 置位）；HSE 故障→硬件切 HSI 并关 HSE/PLL→置 `INTR.CSSF`→NMI | 已实现（2026-11-04，仅 App）：RM §3.3.6 语义，NMI 处理与恢复协同见下文；注入实测 3 次验证 |

`pl_sys_init()` 顺序（2026-10-28 起按 EVT 顺序重写，解决烧录残留下 CFGR0 写保护造成的"假成功"）：使能 HSE → **SW=HSI 等 SWS=HSI**（无论上电默认还是残留 SW=PLL 都先落回 HSI）→ **PLLON=0 等 PLLRDY=0**（解除 CFGR0.PLLSRC/PLLMULL 写保护；PLLON=1 期间写这两组位静默失败，PLLRDY 来自旧 PLL 会误判为配置成功）→ 配置 CFGR0（PLLSRC=HSE、PLLMULL16）与 CFGR2（SYSPLLSRC=PLL 档、SYSPLLDIV1）→ 等 HSERDY → PLLON=1 等 PLLRDY → Flash SCKMOD=SYSPLL/2（先于 HCLK 提升）→ **HPRE=2**（先于 SW=PLL 恢复 2 分频，避免瞬态 400MHz HCLK）→ SYSPLL_GATE=1 → SW=PLL 等 **SWS==RCC_SWS_PLL**（状态位值 0x8，不是写入值 RCC_SW_PLL=0x2）→ 更新 `SystemCoreClock`。任一环节失败走兜底：SYSCLK 直连 HSI（SW=HSI）、关 PLL、把 SYSPLL 输入 mux 修回 **HSI 派生档**（SYSPLLSRC=PLL 档 + CFGR0.PLLSRC=HSI）并恢复 AHB/APB 1 分频，保证 HCLK=SYSCLK=HSI、时基一致；`pl_sys_last_error()` 返回 `ERR_IO`，`pl_sys_clk_hz()` 返回实际频率。

**boot/recovery 的 pl_sys 精简版**（2026-11-04 修正，与 app 版的差异）：不编入运行中停振自适应与 HSE 重试恢复（`pl_sys_clk_service()` 系列仅 app 有），也不做烧录残留处理（boot/recovery 由复位默认态 SW=HSI 进入，无需先落回 HSI 的预置）。核心建立顺序与上文一致：使能 HSE 等 HSERDY → 配 CFGR0（PLLSRC=HSE、PLLMULL16）与 CFGR2（SYSPLLSRC=PLL 档、SYSPLLDIV1）→ PLLON=1 等 PLLRDY → Flash SCKMOD=SYSPLL/2 → **HPRE=÷2 晚设（先于 SW=PLL）** → SYSPLL_GATE=1 → SW=PLL 等 **SWS==RCC_SWS_PLL**；兜底为 SW=HSI 等 SWS=HSI + 关 PLL + 恢复 AHB/APB 1 分频（HCLK=SYSCLK=HSI=20MHz）。2026-11-04 修复前该版本存在 SWS 判定误用写入值 `RCC_SW_PLL`(0x2)（与状态位 0x8 恒不等，必超时走兜底）且 HPRE 早设、兜底未恢复分频的缺陷——实际 HCLK=HSI/2=10MHz 而软件按 20MHz 记录，串口实际 57600、tick 漂移（boot LED_STAT 实测 ≈54ms 而非 500ms）；修复后 200MHz 路径与 HSI 兜底路径的软硬件时钟认知一致（上板寄存器级验证：CFGR0=0x2019008A 即 SWS=PLL/PLLSRC=HSE/PLLMULL16/HPRE=÷2，串口 115200、tick 实测 1kHz）。注意 boot/recovery 无运行中停振处理：若 HSE 在运行中停振，硬件自动兜底到 PLL-from-HSI（本板实测 180MHz 态，见下行），boot/recovery 不会自动恢复——该场景的恢复是 app 独有能力。

**2026-12-04 更新：Boot 改为 HSI-only（不建 HSE-PLL）**。本板 HSE 晶振出现**间歇停振**（寄存器级实证：`RCC->CTLR`/`CFGR0` 在 200MHz HSE-PLL 正常态与 180MHz 硬件兜底态之间摇摆），Boot 每次在停振瞬间挂死（`boot_stage` 里程碑标记停在 `pl_sys_init` 成功分支之后）。Boot 的职责（决策/安装/跳转/UART 115200）在 HSI 20MHz 下完全够用，flash 擦写时间由 FPEC 硬件定时决定、与 CPU 频率无关；因此 `Bootloader/Platform/Src/pl_sys.cpp` 的 `pl_sys_init` 改为：`SW=HSI` → 关 `PLLON` → 修 `SYSPLL` 输入 mux → 清 `HSEON`（不驱动不稳定晶振）→ 频率状态按 HSI 20MHz，完全不触碰 HSE。200MHz 仍只由 App 建立（App 有完整的停振监测/自适应/退避恢复链）。Recovery 的 pl_sys 用 Common 版，行为不变（其网络不通时 LED 提示即可）。

**运行中停振检测、自适应与恢复**（2026-10-28 改版，替代原「ISR 内强压 HSI」实现）：旧实现在检出后每 100ms 把 CFGR0 压回 20MHz，与芯片自身的 HSE 失效兜底抢写——实测 CFGR0 在 `0x2020000A`（硬件 180MHz）与 `0x20200000`（固件 20MHz）之间来回切换，串口与定时全错。新实现分三层：

1. **检测（TIM6 1ms 回调，100ms 节流，ISR）**：只读寄存器、只置标志，不改任何时钟寄存器、不打日志。正常态（`s_state==SYS_CLK_HSE_PLL`）判据为「HSE 路径不健康 或 `SWS!=PLL`」，HSE 路径健康 = `HSEON==1 && HSERDY==1 && CFGR0.PLLSRC==HSE && CFGR2.SYSPLLSRC==PLL 档`（实测停振时硬件会同时清 `HSEON`、清 `HSERDY` 并把 PLL 输入切到 HSI）。自适应态判据为「时钟状态非法」或「时钟树签名（CFGR0 时钟字段 + CFGR2 SYSPLL 字段 + CTLR HSE/PLL 就绪位）与已采纳值不一致」。首次命中**立即**锁存 `s_hse_lost`、记录 `s_lost_ms` 并置 `s_service_req`（现场实测：CPU 恢复运行后 9ms 内锁存，落在同一个 100ms 周期内）。
2. **自适应（主循环 `pl_sys_clk_service()`）**：检出后先给硬件 150ms 落定宽限（实测兜底在数个周期内完成），随后**读取实际状态并按寄存器解码频率**：由 `CFGR0.PLLSRC/PLLMULL/HPRE/PPRE1/PPRE2` 与 `CFGR2.SYSPLLSRC/SYSPLLDIV` 计算 `HCLK/PCLK1/PCLK2`（PLLMULL 为半档编码：编码 12=×16、16=×18，见 `k_pll_mull_x2`），更新 `s_sysclk_hz`/`s_pclk*_hz`/`SystemCoreClock` 并立即 `pl_tick_reconfig()`，**不写 CFGR0/CTLR**。现场兜底态为 `CTLR=0x03006083`、`CFGR0=0x2020000A`（PLLSRC=HSI、PLLMULL=×18、HPRE=÷1）、`CFGR2=0xD100`（SYSPLLDIV=÷2）→ **180MHz**；固件报 180MHz 并保持该状态（20 次连续采样 `CFGR0` 恒为 `0x2020000A`，无来回抢写）。只有状态非法/不确定时才执行一次安全切换：`SW=HSI` 等 `SWS=HSI` → 关 `PLLON` → 修 PLL 输入 mux → 按 20MHz 重配。
3. **恢复（主循环，1s→2s 退避）**：失效期间每 1~2s 置 `HSEON`、用 5ms 窗等 `HSERDY`（实测 `HSEON=1` 后 <5ms 起振；失败则清 `HSEON`，等待下次重试，不频繁扰动）。成功则先 `SW=HSI` 离开 PLL，再走与 `pl_sys_init` 共用的 `clock_enter_hse_pll()`（PLL 关断解除 CFGR0 写保护 → 配 CFGR0/CFGR2 → 等 HSERDY → PLLON/PLLRDY → Flash SCKMOD=SYSPLL/2 → HPRE=÷2 → SYSPLL_GATE → `SW=PLL` 等 `SWS=PLL`），回到 200MHz，更新频率状态、重配 TIM6，清 `s_hse_lost`，置 `PL_SYS_EV_HSE_RECOVERED`。恢复失败则保持/落回 HSI 直连，按 2s 上限继续退避，不死循环阻塞。
4. **CSS 硬件兜底与 NMI 处理（2026-11-04 实现，仅 App）**：位定义以 `ch32v4x7.h` 为准——`RCC_CTLR.CSSON`(bit19)、`RCC_INTR.CSSF`(bit7)、`RCC_INTR.CSSC`(bit23)，与 RM V1.3 §3.4.1/§3.4.3 一致。`pl_sys_init` 成功路径与 `clock_try_recover` 成功路径各置一次 `CSSON`（监测器由硬件按 HSERDY 门控：就绪才监测、HSE 关闭即停测，RM §3.3.6）。HSE 故障且 HSE 作为 SYSCLK/PLL 输入时，硬件自动把 SYSCLK 切到 HSI、关闭 HSE 与 PLL、置 CSSF，并**固定路由到 NMI**（RM 表 9-5 编号 2，固定使能、无 PFIC 使能位、RCC_INTR 无 CSSIE）；固件在 `pl_sys.c` 实现强符号 `NMI_Handler`（startup 中为 weak 别名到 `Default_Handler`，覆盖方式与 `TIM6_IRQHandler` 相同），ISR 纪律：只清 CSSF（写 CSSC，同时撤销 NMI 挂起，否则 NMI 反复进入）、计数 `s_css_events`、锁存 `s_hse_lost`/`s_service_req`，**不打印、不分配、不操作网口**，恢复全部交给既有自适应流程。主循环把 CSS 计数变化上报为 `PL_SYS_EV_CSS_TRIGGERED`（与 HSE_LOST 状态机解耦）。**CSSON 触发后由硬件清 0**（RM 未明述；2026-11-04 注入实测 CTLR.bit19 由 1→0），故恢复流程在回到 HSE-PLL 后**重新置 CSSON**（幂等）。实测语义要点：① HSEBYP 注入式触发（瞬时硬失效）CSSF→NMI 正常；② 芯片自带的 HSE 失效兜底（HSION 硬件置 1、PLLSRC 切 HSI、清 HSEON、置 HSEBYP、清 CSSON，现场态 `CTLR=0x03006d83/CFGR0=0x2020000A/CFGR2=0x1000D000`→180MHz-from-HSI）常先于 CSS 探测器动作，自然停振不一定置 CSSF——因此 TIM6 软件监测仍是主路径，CSS 是第二道兜底，两者共存不冲突。

应用侧（`app_main.c`）取到事件后**先**按新 PCLK 重算 USART1 BRR（发送忙最多等 20ms，仍忙则 stop+重建，避免波特率停在旧 PCLK 上），**再**打日志；收到恢复事件调用 `dev_eth_restart()` 重建网口（§6.1），失败则每 5s 非阻塞重试（重建触发条件清单见 docs/01 §9.1）。HSE 失效期间 ETHPLL 失锁、PHY 无时钟，`pl_eth` 保留 `s_setup_done`：**收包返回 `ERR_STATE`**（`s_setup_done` 未置位，描述符环不可信）、**发包含 link DOWN 返回 `ERR_STATE`**（链路轮询读回 `0xFFFF` 判 DOWN），均不崩；恢复后 `pl_eth_restart()` 执行 stop → setup（重新等 ETHPLL、MAC 软复位、PHY 重新上电/软复位/自协商、描述符环重建）→ 直接启动 DMA，不等待链路。启动横幅后固定打一行 `I[clk] sysclk <Hz> pclk <Hz> css on|off`（`pl_sys_css_enabled()` 读硬件），CSS 触发打 `E[clk] css triggered #N, hse lost via hardware fallback`（`pl_sys_css_events()`）。**注意**：若 HSE 停振导致 SYSPLL 输出瞬间停振、内核完全失钟，ISR 无从执行（2026-10-28 以 HSEBYP 注入实测：内核挂死、SWD 失联）——CSS 启用后（2026-11-04）该场景改为硬件切 HSI 保命，注入实测内核不再失钟、SWD 保持在线，见 §1.1 CSS 一节与 `/tmp/5230088/CSS启用与时钟复验_2026-11-04.md`。

**跳转原语**：`pl_sys_jump()` 执行顺序为 `pl_irq_disable()` → `pl_sys_deinit()` → 设置栈指针与入口 → 跳转。是否需要在跳转前写 `mtvec` 由启动文件模型决定，见 `docs/04_构建与环境.md` §4。

**使用约束**

1. `pl_sys_init()` 必须在任何依赖 PCLK 的初始化之前完成。
2. `pl_sys_clk_hz()` 返回实测配置值，不返回宏常量；波特率、定时器换算一律用它。
3. `pl_sys_jump()` 调用前必须关闭 IWDG 以外的全部中断源并停止 DMA；调用后不返回。
4. `pl_sys_reset_cause()` 必须在任何清复位标志的代码之前调用。
5. 运行中 HSE 停振由 `pl_sys` 自注册的 TIM6 1ms 回调检测（只置标志），由主循环 `pl_sys_clk_service()` 做自适应/重试/恢复；应用主循环必须 1ms 级调用它并及时取走事件（先重配 UART 波特率、再打日志、恢复时重建网口）。其它模块不得直接操作 RCC 的 SW/PLL 位。
6. `pl_sys_hse_lost()` 为锁存标志（复位前不复位）；消费方（app 主循环）按它重配 UART 波特率后打一次性日志。

### 1.2 pl_tick — 节拍、时间戳、延时

| 项 | 内容 |
|---|---|
| 职责 | 1kHz 硬件节拍、毫秒/微秒时间戳、忙等与让出式延时 |
| 头文件 | `Platform/Inc/pl_tick.h` |
| 初始化 | `void pl_tick_init(void)`，注册于 `.hw_initcall.1` |
| 中断/DMA | 基本定时器更新中断（1kHz）；不使用 DMA |

```c
typedef void (*pl_tick_cb_t)(void);

void     pl_tick_init(void);
uint32_t pl_tick_ms(void);        /* 32 位毫秒，49.7 天回绕 */
uint64_t pl_tick_ms64(void);      /* 软件扩展的 64 位毫秒 */
uint32_t pl_tick_us(void);        /* 32 位微秒，200MHz 下约 21.5s 回绕 */
void     pl_delay_us(uint32_t us);/* us < 1000 忙等；>= 1000 转 pl_delay_ms */
void     pl_delay_ms(uint32_t ms);/* 未注册委托（裸机/boot/recovery）忙等；注册委托后由委托
                                      实现延时语义（QK 下 App 不注册委托，启动期忙等） */
err_t    pl_tick_register_1ms(pl_tick_cb_t cb);     /* 主槽：仅一个消费者（pl_sys 停振监测占用）；
                                                      重复注册返回 ERR_BUSY */
err_t    pl_tick_register_1ms_aux(pl_tick_cb_t cb); /* 辅助槽：系统级框架挂点（QP QK tick 占用）；
                                                      重复注册返回 ERR_BUSY */
void     pl_tick_reconfig(void);      /* 时钟树变更后按 pl_sys_pclk_hz(0) 重配 TIM6 分频；s_ms 不重置 */
void     pl_tick_set_delay_delegate(pl_tick_delay_fn_t fn); /* pl_delay_ms 委托（NULL 恢复忙等）。
                                                      QK 单栈内核不注册委托；boot/recovery 共用忙等 */
```

**回绕比较**：所有超时判断写 `(int32_t)(pl_tick_ms() - start) >= (int32_t)timeout`，禁止直接比较大小。

**节拍源**：基本定时器（TIM6，实例在 `Config/board_pins.h` 固定）产生 1kHz 更新中断。QK 内核的 QTimeEvt tick 挂辅助槽（`pl_tick_register_1ms_aux`），与 pl_sys 停振监测（主槽）同源不同槽。

**中断处理**：ISR 只做 `pl_tick_ms` 软件高位累加、调用已注册的 1ms 回调、清更新标志。回调内禁止阻塞与日志；`pl_sys` 的停振监测回调同样只读寄存器并置标志（不切换时钟、不重配 UART），实际自适应与恢复在主循环完成。

**使用约束**

1. `pl_delay_us()` 只在 `us < 1000` 时保证微秒级精度；更长延时用 `pl_delay_ms()`。
2. ISR 内禁止调用 `pl_delay_*`。
3. `pl_tick_register_1ms()` / `pl_tick_register_1ms_aux()` 的回调运行在 ISR 上下文，执行时间 ≤ 50µs；主槽与辅助槽各自独立、互不覆盖。
4. 微秒计数源（`mcycle` 或定时器差值）待 P0-4 确认；不可读时回退为定时器差值，接口不变。

### 1.3 pl_irq — 临界区与中断优先级

| 项 | 内容 |
|---|---|
| 职责 | 全局中断保存/恢复、逻辑优先级到 PFIC 的映射 |
| 头文件 | `Platform/Inc/pl_irq.h` |
| 初始化 | `void pl_irq_init(void)`，注册于 `.hw_initcall.0` |
| 中断/DMA | 管理全部外设中断的优先级 |

```c
typedef enum {
    PL_IRQ_PRIO_ETH     = 0,  /* 最高 */
    PL_IRQ_PRIO_UART_RX = 1,
    PL_IRQ_PRIO_TICK    = 2,
    PL_IRQ_PRIO_DMA     = 3,
    PL_IRQ_PRIO_SLOW    = 4,  /* SPI/ADC/DAC/其它 */
    PL_IRQ_PRIO_COUNT
} pl_irq_prio_t;

void     pl_irq_init(void);
uint32_t pl_irq_save(void);                  /* 关全局中断，返回先前状态 */
void     pl_irq_restore(uint32_t state);     /* 恢复 pl_irq_save 的状态 */
void     pl_irq_disable(void);
void     pl_irq_enable(void);
err_t    pl_irq_set_priority(uint16_t irq, pl_irq_prio_t level);
err_t    pl_irq_enable_irq(uint16_t irq);
err_t    pl_irq_disable_irq(uint16_t irq);
```

**中断向量**：向量表由 `Compiler/startup_ch32v407.c` 放置在镜像起始地址，`mtvec` 由启动文件设置。三个目标各自链接到自己的基址，向量表随镜像独立，不做运行期重定位。

**优先级分组**：本设计只使用 5 个逻辑优先级，不使用子优先级。PFIC 的优先级寄存器位宽、抢占/子优先级分组方式待确认；数值映射集中在 `pl_irq_set_priority()` 一处，其它模块只传 `pl_irq_prio_t`。

**使用约束**

1. 临界区只用 `pl_irq_save/pl_irq_restore` 成对出现；禁止嵌套 `pl_irq_disable/enable` 代替保存恢复。
2. 临界区内禁止 `pl_log`、`pl_delay_*`、Flash 擦写、任何可能等待的调用。
3. kernel-aware ISR（调用 QP `postx_`/`Q_NEW_X` 的中断）统一 `QK_ISR_ENTRY/EXIT`（docs/09 §3.9.3）；PFIC 无嵌套配置下各 ISR 优先级按 `PL_IRQ_PRIO_*` 等级排序（ETH 0 > UART 1 > tick 2），软件中断 0xF0 最低。
4. `pl_irq_set_priority()` 只在初始化阶段调用；运行期改优先级需先关对应中断。

### 1.4 pl_iwdg — 独立看门狗 [已落地，2026-11-04 上板验证]

| 项 | 内容 |
|---|---|
| 职责 | 启动/喂狗/查询内部独立看门狗 |
| 头文件 | `Platform/Inc/pl_iwdg.h` |
| 初始化 | `void pl_iwdg_init(void)`，注册于 `.hw_initcall.1`；内部以 `BOARD_IWDG_TIMEOUT_MS` 调用 `pl_iwdg_config()` |
| 中断/DMA | 不使用 |

```c
err_t pl_iwdg_config(uint32_t timeout_ms); /* 按 LSI 标称频率换算预分频与重装值 */
void  pl_iwdg_init(void);                  /* initcall 入口，使用默认超时 */
err_t pl_iwdg_start(void);                 /* 启动后不可关闭，只能复位 */
void  pl_iwdg_feed(void);
bool  pl_iwdg_is_running(void);
```

**使用约束**

1. LSI 标称约 40kHz（数据手册 P.1），实际偏差以 LSI 电气参数为准；`timeout_ms` 为标称值，选型时留 ≥2 倍余量。
2. 喂狗只在主循环或最低优先级任务中执行；禁止在 ISR、定时器回调、DMA 回调中喂狗。
3. app 目标采用「任务签到齐全才喂狗」，见 `dev_wdg` 约定（`Device/Inc/dev_wdg.h`）。
4. 启动后不可关闭，只能复位。**调试冻结已实测（2026-11-04）**：CH32V407 支持 `DBGMCU_IWDG_STOP` 位，WCH-LinkE 调试器 halt 时 IWDG 默认冻结（实测 halt 12s 不复位），断点调试安全；「运行中停喂」实测 5s 窗口内整机复位（RCC `IWDGRSTF=1`）。
5. **裸机阶段接入点（已落地）**：`pl_iwdg_start()` 在 `dev_eth_start()`（含 bring-up 失败自愈重建）之后、主循环之前调用；主循环每轮 `pl_iwdg_feed()`。超时默认 `BOARD_IWDG_TIMEOUT_MS = 5000`，推导见 `Config/board_config.h` 注释与 §1.0 注。

### 1.5 pl_dma — 固定通道绑定

| 项 | 内容 |
|---|---|
| 职责 | 按固定请求表绑定/启停 DMA 通道，不做运行期分配 |
| 头文件 | `Platform/Inc/pl_dma.h` |
| 初始化 | `void pl_dma_init(void)`，注册于 `.hw_initcall.1` |
| 中断/DMA | 提供通道中断的注册与清标志；具体搬运由各外设模块使用 |

```c
typedef enum {
    PL_DMA_UART1_RX = 0,
    PL_DMA_UART3_RX,
    PL_DMA_UART7_RX,
    PL_DMA_UART8_RX,
    PL_DMA_SPI2_TX, PL_DMA_SPI2_RX,
    PL_DMA_SPI3_TX, PL_DMA_SPI3_RX,
    PL_DMA_ADC_SCAN,
    PL_DMA_ETH_RX, PL_DMA_ETH_TX,
    PL_DMA_REQ_MAX
} pl_dma_req_t;

typedef enum { PL_DMA_DIR_M2P = 0, PL_DMA_DIR_P2M } pl_dma_dir_t;

err_t    pl_dma_bind(pl_dma_req_t req, void *buf, uint32_t len, pl_dma_dir_t dir);
err_t    pl_dma_start(pl_dma_req_t req);
err_t    pl_dma_stop(pl_dma_req_t req);
uint32_t pl_dma_remaining(pl_dma_req_t req);  /* 剩余未搬运字节数 */
err_t    pl_dma_set_irq(pl_dma_req_t req, void (*cb)(void *ctx), void *ctx);
```

**使用约束**

1. 通道与请求的对应关系固定在 `Config/board_pins.h`，运行期不得改绑。
2. 缓冲区必须在 SRAM（`.bss` 或静态数组），4 字节对齐；不得位于 Flash、不得是栈上临时变量。
3. DMA 占用期间调用方不得复用缓冲区；`pl_dma_stop()` 返回后所有权才归还。
4. 中断回调内只清标志、置信号量或计数，不做数据解析。
5. 具体通道号与请求编号映射待 RM 确认。

### 1.6 dev_wdg — 任务签到式喂狗 [待实施：RTOS 阶段落地]

| 项 | 内容 |
|---|---|
| 职责 | 多任务存活签到；全部签到到齐才喂 IWDG |
| 头文件 | `Device/Inc/dev_wdg.h` |
| 初始化 | `void dev_wdg_init(void)`，注册于 `.hw_initcall.2`；内部以 `BOARD_IWDG_TIMEOUT_MS` 调用 `dev_wdg_config()` |
| 中断/DMA | 不使用 |

```c
#define DEV_WDG_MAX_TASKS (8U)

err_t dev_wdg_config(uint32_t timeout_ms);
void  dev_wdg_init(void);                              /* initcall 入口，使用默认超时 */
err_t dev_wdg_register(uint8_t id, uint32_t period_ms); /* id 0..7，period 100..10000 */
void  dev_wdg_checkin(uint8_t id);                     /* 任务每轮调用一次 */
void  dev_wdg_poll(void);                              /* 最低优先级任务周期调用 */
bool  dev_wdg_all_alive(void);
uint32_t dev_wdg_missed_mask(void);
```

**使用约束**

1. `dev_wdg_poll()` 只在最低优先级任务中调用；任一任务超过 `2 × period_ms` 未签到，则不喂狗。
2. `dev_wdg_checkin()` 必须由对应任务自身调用，不得由其它任务代签。
3. boot/recovery 目标不注册签到，直接在主循环调用 `pl_iwdg_feed()`。
4. 超时时间必须大于所有任务周期与最长 Flash 擦除时间之和；一次 4KB 扇区擦除最长 50ms。
5. **裸机阶段（RTOS 落地前）**：app 主循环每轮直接 `pl_iwdg_feed()`（§1.4 约束 5，已落地 2026-11-04）；`dev_wdg` 签到式封装待 RTOS 阶段实现。

### 1.7 pl_rtc_bkp — RTC 备份寄存器读写

| 项 | 内容 |
|---|---|
| 职责 | 读写 RTC 备份域寄存器 `DRx`；为 0x06「进入恢复模式」提供复位保持的强制标志，为未确认启动提供日志镜像 |
| 头文件 | `Platform/Inc/pl_rtc_bkp.h` |
| 初始化 | `void pl_rtc_bkp_init(void)`，注册于 `.hw_initcall.1`；使能 PWR/备份域时钟并解开备份域写保护。幂等 |
| 中断/DMA | 不使用 |

```c
/* 本设计占用的寄存器窗口，不是芯片上限；见「寄存器分配」 */
#define PL_RTC_BKP_REG_COUNT (3U)

void  pl_rtc_bkp_init(void);                              /* initcall 入口；幂等 */
bool  pl_rtc_bkp_ready(void);                             /* false = 备份域不可写 */
err_t pl_rtc_bkp_write(uint8_t idx, uint32_t val);        /* idx 0..PL_RTC_BKP_REG_COUNT-1 */
err_t pl_rtc_bkp_read(uint8_t idx, uint32_t *val);
```

**寄存器分配**

| 索引 | 寄存器 | 用途 | 写入方 | 清零方 |
|---|---|---|---|---|
| `0` | `DR0` | 强制进入 Recovery：`0x0000DEAD` | App / Recovery 的 0x06 处理 | Bootloader 读到后清 `0` |
| `1` | `DR1` | 未确认启动镜像：`0x0000C0DE`（**仅日志**，不参与回滚判定） | Bootloader 跳转 App 前 | App 的 `app_ota_confirm()`；Bootloader 读到后清 `0` |
| `2` | `DR2` | `fail_count` 会话快照（**仅日志**） | Bootloader 递增计数后 | 每次启动覆写 |

**参数与返回**

| 函数 | 参数约束 | 返回 |
|---|---|---|
| `pl_rtc_bkp_init` | 无 | 无返回值；失败时 `pl_rtc_bkp_ready()` 为 `false` |
| `pl_rtc_bkp_write` | `idx` ∈ `[0, PL_RTC_BKP_REG_COUNT)`；`val` 任意 32 位 | `ERR_OK`；索引越界 `ERR_PARAM`；备份域不可写 `ERR_STATE` |
| `pl_rtc_bkp_read` | `idx` 同上；`val != NULL` | `ERR_OK`；`val == NULL` 或索引越界 `ERR_PARAM`；备份域不可读 `ERR_STATE` |

**可用寄存器范围**

索引 `0..PL_RTC_BKP_REG_COUNT-1`，与 `DR0` 起连续映射。本设计只使用 `DR0`~`DR2`，因此 `PL_RTC_BKP_REG_COUNT` 固定为 `3`；芯片实际提供的 `DRx` 数量可能更多，扩用必须同时修改本常量与 `Config/board_config.h`，并重新确认复位保持行为（05 §13 #6）。索引越界返回 `ERR_PARAM`，不静默回绕。

**与 BOOTMETA 的配合（为什么不能只靠 BKP）**

1. 本板 VBAT 直接接 VCC，**没有独立备电，掉电即丢失**。`DR0`~`DR2` 只能跨复位（NRST、软件复位、IWDG），不能跨电源周期。
2. 0x06 必须同时写 `DR0=0x0000DEAD` 与 `BOOTMETA.update_sta=RECOVERY_REQ`：前者免擦写、可立即回应答；后者在 `BOOTMETA` 双份记录里掉电保持，是唯一能跨掉电的强制恢复依据。
3. 只写 BKP 的后果：设备在「应答后 50ms 复位」窗口内掉电，下次上电 `DR0` 已归零，Bootloader 直接启动旧 App，升级静默中断。
4. 只写 BOOTMETA 的后果：每次 0x06 都要擦写一个 BOOTMETA 扇区（典型 2ms、最大 50ms），推迟应答并消耗擦写寿命。
5. `flags.APP_UNCONFIRMED` 与 `fail_count` 同样只能放 `BOOTMETA`：回滚判定必须跨掉电，BKP 掉电归零会让「连续 3 次启动未确认」永远凑不满（05 §9）。

**使用约束**

1. `pl_rtc_bkp_init()` 必须在任何读写之前完成；未初始化时读写返回 `ERR_STATE`，不静默丢弃。
2. 备份域写保护只在初始化时解开一次；运行期不再反复加解锁。
3. 写操作不加临界区；需要「读-改-写」原子性的调用方自行用 `pl_irq_save/restore` 包裹。
4. 写后不自动回读；0x06 路径应 `pl_rtc_bkp_read(0, &v)` 读回确认 `DR0` 后再回应答。
5. 禁止在 ISR 中调用；可在 `pl_sys_init()` 之后、RTOS 之前使用。
6. 备份域初始化失败不阻塞升级：0x06 仍写 `BOOTMETA`，仅跳过 `DR0`。
7. 不得把需要跨电源周期保存的数据放进 `BKP`；跨电源状态一律用 `BOOTMETA`。

## 2. 存储

### 2.1 pl_flash — 内部 Flash 读/擦/写

| 项 | 内容 |
|---|---|
| 职责 | 4KB 扇区擦除、256B 页编程、内存映射读、空白判定、回读校验 |
| 头文件 | `Platform/Inc/pl_flash.h` |
| 初始化 | `void pl_flash_init(void)`，注册于 `.hw_initcall.1`；只做参数与解锁状态检查 |
| 中断/DMA | 不使用；擦写期间必须关全局中断 |

```c
#define PL_FLASH_SECTOR_SIZE   (4096U)
#define PL_FLASH_PAGE_SIZE     (256U)
#define PL_FLASH_BASE          (0x00000000U)   /* 主映射 */
#define PL_FLASH_END           (0x000F8000U)   /* 992KB，不含 */

uint32_t pl_flash_sector_size(void);                 /* 固定 4096 */
uint32_t pl_flash_sector_base(uint32_t addr);        /* 向下对齐到 4KB */
err_t    pl_flash_read(uint32_t addr, void *buf, uint32_t len);
err_t    pl_flash_erase_sector(uint32_t addr);       /* addr 4KB 对齐 */
err_t    pl_flash_erase(uint32_t addr, uint32_t len);/* len 为 4KB 整数倍 */
err_t    pl_flash_write(uint32_t addr, const void *buf, uint32_t len);
bool     pl_flash_is_blank(uint32_t addr, uint32_t len);
```

**参数与返回**

| 函数 | 参数约束 | 返回 |
|---|---|---|
| `pl_flash_read` | `addr` 在 `[PL_FLASH_BASE, PL_FLASH_END)`；`len` 任意 | `ERR_OK`；越界 `ERR_PARAM` |
| `pl_flash_erase_sector` | `addr` 4KB 对齐且在用户区；不得指向自身镜像与 GOLDEN | `ERR_OK` / `ERR_PARAM` / `ERR_FLASH` |
| `pl_flash_erase` | `addr` 4KB 对齐；`len` 为 4KB 整数倍且不跨出用户区 | 同上 |
| `pl_flash_write` | `addr` 与 `len` 均 4 字节对齐；目标区域已擦除 | `ERR_OK` / `ERR_PARAM` / `ERR_FLASH` / `ERR_VERIFY` |
| `pl_flash_is_blank` | 同 read | `true` = 全 `0xFF` |

**擦写行为**

- `pl_flash_erase*` 内部：解锁（KEYR + MODEKEYR）→ 退出增强读模式（清 EHMOD、置 RSENACT、等 EHMODS=0）→ 清 EOP/WRPRTERR → 逐扇区擦除（ADDR 写 **0x0800_0000 真实地址**）→ 等待完成 → 加锁 → 回读抽样校验。
- `pl_flash_write` 内部：解锁（同上）→ 按 256B 页拆分 → 置 PAGE_PG → 等 BSY/WRBSY → **逐字写真实地址（每字后等 WRBSY 自动清零）** → 置 PG_STRT → 等 BSY → 清 PAGE_PG → 每页回读比对 → 加锁。任一步失败返回 `ERR_FLASH`；回读不一致返回 `ERR_VERIFY`。
- 单次扇区擦除的典型/最大时间按数据手册表 3-18（2ms / 50ms）；页编程 1ms / 15ms。

**CH32V407 平台事实（2026-12-04 板上实测固化，违反即静默失败）**

| 事实 | 说明 |
|---|---|
| 空白字 = **`0xE339E339`** | 擦除后读回不是 `0xFFFFFFFF`；`pl_flash_is_blank` 按偶地址 `0x39`/奇地址 `0xE3` 判定 |
| FPEC `ADDR` 与编程数据地址必须是 **`0x0800_0000` 真实地址** | 写 `0x0000_xxxx`（启动别名区）会被 FPEC 静默忽略：STRT 自清、无 BSY/EOP、内容不变 |
| 编程只有 **256B 页编程** | `PAGE_PG` → 等 BSY/WRBSY → 逐字写（每字等 `WRBSY` 清零）→ 单次 `PG_STRT` → 等 BSY → 清 `PAGE_PG`；半字/逐字 PG 路径在 V4 上无效 |
| 页编程写缓冲卡死 | 未按上述时序（如连续写满 64 字不等 WRBSY）会使 `WRBSY` 常 1，**只能断电恢复**；固件与调试器都不得绕过该时序写 Flash 寄存器 |
| 增强读模式 | 擦写前必须退出（清 EHMOD → 置 RSENACT → 等 EHMODS=0），否则擦写失败 |

**中断与 DMA**

不使用 DMA。擦写全程由调用方用 `pl_irq_save/restore` 包裹；擦写期间 CPU 取指停顿，禁止在中断上下文中调用。

**使用约束**

1. 只用 4KB 扇区擦除。禁止 32KB 块擦除：App 基址不是 32KB 对齐，块擦除会越过分区边界。
2. 地址一律落在 `0x0000_0000 ~ 0x000F_7FFF`。禁止访问 `0x1FFF_F000` 系统 Bootloader 与 `0x1FFF_F800` 用户信息区。
3. 禁止在 ISR 中调用任何擦写函数。
4. 禁止对未擦除区域调用 `pl_flash_write`；本层不做读-改-写。
5. 擦写期间不得运行依赖 Flash 取指的实时任务；以太网收包可丢，由上层重传。
6. 擦写寿命 50K 次/扇区；同一扇区的连续写入由上层做同值跳过与双份轮换。
7. 镜像长度不是 4 字节整数倍时，调用方补齐 `0xFF` 到 4 字节边界后再写；CRC 只覆盖原始长度。末页允许 1..256 字节的部分页写入，但起始地址与长度均按 4 字节对齐。
8. 写保护：boot 目标不得擦写 `BOOT_BASE` 所在扇区；app 目标不得擦写 `APP_BASE`、`BOOT_BASE`、`RECOVERY_BASE`、`STAGING_BASE`、`GOLDEN_BASE` 所在扇区。分区地址见 `docs/05_Flash分区与Bootloader.md`。

### 2.2 pl_crc — CRC32

| 项 | 内容 |
|---|---|
| 职责 | 一次性与流式 CRC32（**字节流语义**），用于任意字节缓冲的校验；0E 帧、镜像、BOOTMETA/PARAM 记录的校验不在这里，见 §10.2 |
| 头文件 | `Platform/Inc/pl_crc.h` |
| 初始化 | `void pl_crc_init(void)`，注册于 `.hw_initcall.1` |
| 中断/DMA | 不使用 |

```c
void     pl_crc_init(void);
uint32_t pl_crc32(const void *data, uint32_t len);
void     pl_crc32_begin(void);
void     pl_crc32_feed(const void *data, uint32_t len);
uint32_t pl_crc32_end(void);
```

**算法参数（固定，不得按调用点修改）**

| 参数 | 值 |
|---|---|
| 多项式 | `0x04C11DB7`（MPEG-2 / Ethernet，非反射） |
| 初值 | `0xFFFFFFFF` |
| 输入反射 | 否 |
| 输出反射 | 否 |
| 结果异或 | `0x00000000` |

**与 `crc32_words_be()` 的分工（必读）**

两者多项式、初值、反射、xorout 完全相同，**只有喂数顺序不同**，因此同一段 4 字节对齐数据的结果一般不同。

| 场景 | 使用函数 | 喂数顺序 | 定义位置 |
|---|---|---|---|
| 0E 帧 CRC（覆盖 word `0`~`3+len`） | `crc32_words_be()` | 每 word `bit31:24` → `bit7:0` | §10.2（Kernel） |
| 镜像整片 CRC（`app_size`/`stg_size` 字节） | `crc32_words_be()` | 同上，`count = size/4` | §10.2 |
| BOOTMETA / PARAM 记录 CRC | `crc32_words_be()` | 同上 | §10.2；记录格式见 05 §5 |
| 任意字节流：非 4 字节对齐缓冲、上位机按字节序约定的数据、`.ota` 包头自检 | `pl_crc32()` / `pl_crc32_*()` | 内存字节顺序 | 本节 |

**禁止**用 `pl_crc32()` 计算 0E 帧、镜像或记录 CRC，也禁止用 `crc32_words_be()` 计算非 4 字节对齐的字节流。测试向量与参考实现见 §10.2。

**使用约束**

1. `pl_crc32_begin/feed/end` 不可重入；同一时刻只允许一个 CRC 流。
2. 硬件 CRC 单元是否与上述参数同型待 P0-4 交叉验证；不一致时切换为软件实现，接口与参数不变，调用方不改。
3. 与上位机的 CRC 必须用固定测试向量交叉验证：`"123456789"` → `0x0376E6E7`（字节流口径）。
4. `pl_crc32()` 对 `data == NULL && len == 0` 返回初值，不返回错误。
5. 本节函数只处理字节流；帧/镜像/记录一律走 §10.2，两个口径不得互相替代。

### 2.3 dev_param — 用户参数双份记录

| 项 | 内容 |
|---|---|
| 职责 | 参数区 A/B 双份读写、选主、默认值、掉电自愈 |
| 头文件 | `Device/Inc/dev_param.h` |
| 初始化 | `void dev_param_init(void)`，注册于 `.hw_initcall.2`；内部调用 `dev_param_load()` |
| 中断/DMA | 不使用；写操作内部关中断 |

```c
typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t seq;
    uint8_t  ip[4];
    uint8_t  mask[4];
    uint8_t  gw[4];
    uint16_t tcp_port;
    uint16_t udp_port;      /* IAP 口，出厂默认 10011 */
    uint32_t baud[3];       /* USART3 / USART7 / USART8 */
    uint16_t do_safe_mask;  /* 上电安全态，默认 0 */
    uint16_t di_debounce_ms;/* 10..20，默认 10 */
    uint16_t adc_zero[4];
    uint16_t adc_gain[4];
    uint8_t  mac[6];        /* 全 0 = 由 UID 派生 */
    uint8_t  pad[2];        /* 0x3E，对齐填充，纳入 CRC 覆盖 */
    uint32_t crc32;         /* 0x40；覆盖 0x00..0x3F（64B） */
} dev_param_t;              /* sizeof = 68 */

void                 dev_param_init(void);      /* initcall 入口 */
err_t                dev_param_load(void);      /* 读双份、选主、无效则装载默认值 */
const dev_param_t   *dev_param_get(void);       /* 返回只读指针，生命周期到下次 set/save */
err_t                dev_param_set(const dev_param_t *p); /* 只改内存副本 */
err_t                dev_param_save(void);      /* 写非活动份 → 回读校验 → seq+1 */
err_t                dev_param_reset_default(void);
uint32_t             dev_param_seq(void);
bool                 dev_param_is_default(void);
```

**双份机制**

1. `PARAM` 区两个 4KB 扇区，各存一份记录，记录位于扇区首 256B 页。
2. 读取时选「magic 正确、CRC 正确、seq 最大」的一份；两份都无效时装载默认值并标记 `is_default`。
3. 保存时擦除非活动份 → 写 256B → 回读 CRC → 成功后内存副本与原活动份同时失效，新份生效。
4. 同值保存直接返回 `ERR_OK`，不擦写。

**使用约束**

1. `dev_param_get()` 返回的指针不得跨 `dev_param_set/save` 使用。
2. `dev_param_save()` 必须在任务上下文调用，耗时约 50ms（一次扇区擦除）。
3. 参数区与启动元数据分区独立，不得互换地址。
4. 记录布局（偏移、对齐、CRC 覆盖范围）以 `docs/05_Flash分区与Bootloader.md` 为准；记录 CRC 使用 `crc32_words_be()`（§10.2），覆盖 `0x00..0x3F`，不得用 `pl_crc32()`。
5. `dev_param_load()` 幂等：已加载且记录 seq 未变时直接返回 `ERR_OK`，不重复擦写。
6. 出厂默认值（IP/掩码/网关/端口/USART1）见 06 §11；本层只负责装载与保存，不定义默认值的来源。

### 2.4 dev_bootmeta — 启动元数据

| 项 | 内容 |
|---|---|
| 职责 | 启动状态机记录的双份读写、App 镜像校验、状态迁移 |
| 头文件 | `Device/Inc/dev_bootmeta.h` |
| 初始化 | `void dev_bootmeta_init(void)`，注册于 `.hw_initcall.2`；内部调用 `dev_bootmeta_load()` |
| 中断/DMA | 不使用 |

```c
typedef enum {
    BOOT_STATE_IDLE = 0,
    BOOT_STATE_RECOVERY_REQ = 1,
    BOOT_STATE_DOWNLOADING = 2,
    BOOT_STATE_STAGED = 3,
    BOOT_STATE_INSTALLING = 4,
    BOOT_STATE_FAILED = 5,
    BOOT_STATE_ROLLBACK = 6,
} boot_state_t;

void                   dev_bootmeta_init(void);   /* initcall 入口 */
err_t                  dev_bootmeta_load(void);   /* 读双份、选主、无效则写默认 */
const dev_bootmeta_t  *dev_bootmeta_get(void);
err_t                  dev_bootmeta_set(const dev_bootmeta_t *m); /* 写非活动份，write-ahead */
err_t                  dev_bootmeta_verify_app(void);             /* 按 size 对 App 区整片 CRC */
err_t                  dev_bootmeta_verify_staging(void);
err_t                  dev_bootmeta_commit_app_from_staging(void);/* 供 boot 目标使用 */
bool                   dev_bootmeta_golden_valid(void);
```

**使用约束**

1. 状态迁移遵守「先写 meta 再动作」：进入 `INSTALLING` 后才可擦 App。
2. `dev_bootmeta_set()` 每次写非活动份并 `seq+1`，当前份在写完前始终有效。
3. 两份都无效时视为出厂态：写默认记录（`state=IDLE`、`app_size=0`）。
4. 记录字段、偏移、状态机语义以 `docs/05_Flash分区与Bootloader.md` 为准；本层只保证读写原子性与校验。
5. `dev_bootmeta_verify_app()` 对 App 区做整片 CRC，256KB 约 20ms（待实测），调用期间关中断。
6. 记录 CRC 使用 `crc32_words_be()`（§10.2），覆盖 `crc32` 字段之前的字节，按 32 位 word 的 MSB-first 喂数；不得改用 `pl_crc32()`（§2.2），否则与 05 §5.1 及上位机不一致。
7. `fail_count` 与 `flags.APP_UNCONFIRMED` 的**策略**（何时递增、何时清零、达到几次回滚）属于 Bootloader/App，本层只做字段读写与原子提交；语义见 05 §6.2、§9。

## 3. GPIO 与板级

### 3.1 pl_gpio — 引脚配置与读写

| 项 | 内容 |
|---|---|
| 职责 | 引脚模式/上下拉/复用配置、单脚与整端口读写、AFIO 重映射 |
| 头文件 | `Platform/Inc/pl_gpio.h` |
| 初始化 | `void pl_gpio_init(void)`，注册于 `.hw_initcall.0`；全部引脚置复位默认 |
| 中断/DMA | 不使用（本工程不使用 EXTI） |

```c
typedef enum { PL_PORT_A = 0, PL_PORT_B, PL_PORT_C, PL_PORT_D, PL_PORT_E, PL_PORT_MAX } pl_port_t;
typedef enum {
    PL_GPIO_IN_FLOAT = 0, PL_GPIO_IN_PULL, PL_GPIO_OUT_PP, PL_GPIO_OUT_OD,
    PL_GPIO_AF_PP, PL_GPIO_AF_OD, PL_GPIO_ANALOG
} pl_gpio_mode_t;
typedef enum { PL_PULL_NONE = 0, PL_PULL_UP, PL_PULL_DOWN } pl_gpio_pull_t;
typedef enum { PL_REMAP_USART7 = 0, PL_REMAP_MAX } pl_remap_t;

void     pl_gpio_init(void);
err_t    pl_gpio_config(pl_port_t port, uint8_t pin, pl_gpio_mode_t mode, pl_gpio_pull_t pull);
err_t    pl_gpio_config_af(pl_port_t port, uint8_t pin, uint8_t af);
err_t    pl_gpio_set_remap(pl_remap_t id, uint8_t value); /* USART7 必须为 1（AFIO 位=01b） */
void     pl_gpio_write(pl_port_t port, uint8_t pin, bool high);
bool     pl_gpio_read(pl_port_t port, uint8_t pin);
void     pl_gpio_write_mask(pl_port_t port, uint16_t value, uint16_t mask);
uint16_t pl_gpio_read_port(pl_port_t port);
void     pl_gpio_toggle(pl_port_t port, uint8_t pin);
```

**使用约束**

1. `pin` 取值 0..15；越界返回 `ERR_PARAM`，不动作。
2. `pl_gpio_init()` 只把引脚置复位默认（输入浮空），不驱动任何输出。
3. 输出引脚必须先写目标电平再切输出模式；顺序错误会在切换瞬间产生毛刺。
4. `pl_gpio_write_mask()` 对同一端口一次总线写完成，读-改-写由硬件位带语义保证；跨端口不保证原子。
5. 未使用引脚（PC13–PC15、PB0/PB1、PD8、PA11/PA12、PE10/PE11、PB7）保持复位默认，不配置为输出。[2026-11-03 网表同步：PE1（U2.98）接 LED_RUN、PE0（U2.97）接 LED_STAT，均已接指示灯，不再属未使用脚。]
6. `PL_GPIO_ANALOG` 只用于 PC0–PC3；配置为模拟后数字输入功能关闭。
7. PA13/PA14 复位后为 SWD 调试功能；本工程不使用其 GPIO 功能，不做重配。

### 3.2 指示灯 — LED_RUN / LED_STAT 与以太网灯

| 项 | 内容 |
|---|---|
| 职责 | 板载 RUN 灯（PE1）、STAT 灯（PE0）的分区/存活指示，与两个 RJ45 LED（PE8/PE9）控制 |
| 有效电平 | 两只板载灯均为**高电平点亮**（2026-11-03 网表：RUN=红 SURC，PE1 经 R44 470Ω；STAT=蓝 UBC，PE0 经 R43 47Ω；见 `00` §8） |
| 实现现状 | `dev_led` 已落地 `Device/Common/Led/{Inc,Src}/`（2026-11-05，App 侧）：LED 经 `dev_led_set_stat/set_run + dev_led_poll()` 驱动；boot/recovery 维持裸机主循环直驱（先写电平再切输出，见 §3.1 约束 3），共源收口待用户裁决；`dev_led_eth()` 规划接口保留（见表后） |
| 中断/DMA | 不使用；闪烁全部由 `dev_led_poll()` 于任务/主循环循环体驱动，**禁止放在定时器 ISR / FreeRTOS 软件定时器回调**（任务卡死时 ISR/定时器任务照跑、灯照闪，失去存活指示意义） |

**三态规格**

| 阶段 | LED_STAT（PE0，蓝） | LED_RUN（PE1，红） | 驱动方式 |
|---|---|---|---|
| boot | **2s 周期闪烁**（亮 1s/灭 1s） | 熄灭（输出低） | `boot_led_service()`（boot_main）：pl_tick 累计、非阻塞翻转，翻转间隔 1s；决策循环与安装/回滚拷贝中调用 |
| recovery | **一秒两闪**（500ms 周期，亮 250ms/灭 250ms） | **常亮**；正在接收 App 数据（0x05 帧）时**与数据同步翻转**，数据停止 500ms 后回常亮 | `rec_main()` 主循环：STAT 每 250ms 翻转；RUN 按 `iap::Session::rx_frames()` 增量翻转、500ms 无新帧回常亮 |
| app | **常亮** | **3s 一次呼吸**（渐亮 1s + 渐暗 1s + 灭 1s，PWM 100Hz/10 级；低于 30% 占空比视为灭） | `LedAO` INIT：`dev::Led::stat().set(Solid)` + `dev::Led::run().set(Breath2s)`；呼吸渲染由 TIM6 1ms ISR 槽 `breath_tick_1ms()` 驱动（只写 GPIO，不投事件——1ms 事件流会挤占 AO 队列致心跳丢失，2026-12-04 实证）；Supervisor 不再按链路/故障改灯 |

**占空比**：全部闪烁模式亮灭各半（0.5）。

**LED_RUN 存活语义**：app 阶段 RUN 由 LedAO 的 QTimeEvt 节拍驱动 `dev::Led::poll()`；LedAO 卡死即停闪。`poll()` 的调用点必须在任务/AO/主循环体内——禁止 ISR/软定时器回调（见上表「中断/DMA」行）。超时判断一律写成有符号差值（`(int32_t)(pl_tick_ms() - due) >= 0`，见 §1.2 契约①），dev::Led 内部已按此实现。

**模式表（`dev_led_mode_t`，2026-11-05 落地）**

| 模式 | 行为 | 周期 | 翻转间隔（=周期/2） | LED_STAT | LED_RUN |
|---|---|---|---|---|---|
| `DEV_LED_MODE_OFF` | 常灭 | — | — | ● | ● |
| `DEV_LED_MODE_SOLID` | 常亮 | — | — | ● | — |
| `DEV_LED_MODE_BLINK_500MS` | 闪烁 | 500ms | 250ms | ● | — |
| `DEV_LED_MODE_BLINK_2S` | 闪烁 | 2s | 1s | ● | ●（app 运行灯） |
| `DEV_LED_MODE_HEARTBEAT_1S` | 心跳 | 1s | 500ms | — | ● |
| `DEV_LED_MODE_BREATH_2S` | 呼吸 | 3s（渐亮 1s+渐暗 1s+灭 1s） | PWM 10ms 周期（100Hz）/10 级，亮度台阶 100ms；低于 30% 占空比视为灭；渲染走 ISR `breath_tick_1ms()` | ● | ● |

模式切换即时生效：常亮/常灭立即写电平；闪烁从灭相起计时（首次翻转在间隔后），相位按 tick 累计；呼吸按绝对时间计算相位（幂等）；渲染入口为 ISR 槽（只写 GPIO），模式 set 仍在任务侧。越出本灯可用子集（表中 ●）的模式归一为 `DEV_LED_MODE_OFF`。

**已落地接口**（`dev_led` 2026-11-05 落地，`Device/Common/Led/`）

```c
typedef enum { DEV_LED_MODE_OFF, DEV_LED_MODE_SOLID, DEV_LED_MODE_BLINK_500MS,
               DEV_LED_MODE_BLINK_2S, DEV_LED_MODE_HEARTBEAT_1S } dev_led_mode_t;

void dev_led_init(void);                    /* hw_dev initcall（.hw_initcall.2）：两灯 GPIO 初始化，毛刺规避内化 */
void dev_led_set_stat(dev_led_mode_t mode); /* 可用子集：OFF/SOLID/BLINK_500MS/BLINK_2S */
void dev_led_set_run(dev_led_mode_t mode);  /* 可用子集：OFF/HEARTBEAT_1S/BLINK_2S/BREATH_2S */
void dev_led_poll(void);                    /* 仅任务/主循环循环体调用；非阻塞，到点翻转 */
```

**规划接口**（未落地；原 `dev_led_run(bool)` / `dev_led_run_toggle()` 已由 `dev_led_set_run(SOLID/OFF)` 与 poll 内翻转取代，不再规划）

```c
err_t dev_led_eth(uint8_t idx, bool on); /* idx 0=PE8, 1=PE9；demo7 硬件高电平点亮 */
err_t dev_led_eth_bind_af(void);      /* 把 PE8/PE9 切为 ETH_LED0/1 复用 */
```

**以太网灯使用约束**

1. 极性：**demo7 硬件高有效**（`PE8/PE9 → 470Ω → 阳极`，阴极 → GND，见 `00` §4.3），`dev_led_eth()` 的 `on` 语义按高电平点亮实现。AF 模式下还需 PHY page7 `led_enable`（`0x13` bit9）使能——固件已在 `pl_eth.c` 的 `phy_init()` 写入（`0x15 |= 0x60`、`0x13` 清 bit5 置 bit9，与官方 `PHY_LEDCfg` 一致）。
2. `BOARD_ETH_LED_AF = 1` 时 PE8/PE9 由 ETH 外设自动驱动，`dev_led_eth()` 返回 `ERR_UNSUPPORTED`。
3. `BOARD_ETH_LED_AF = 0` 时两脚为普通 GPIO，固件自行控制。
4. 编译期开关定义在 `Config/board_config.h`，默认 `1`（硬件默认 AF 即 ETH_LED0/1）。

### 3.3 dev_dipswitch — 4 位拨码（只读，2026-11-09 落地）

| 项 | 内容 |
|---|---|
| 职责 | PE5/PE4/PE3/PE2 四位拨码的**原始 mode 读取**；只读，不提供写/设置接口 |
| 头文件 | `Device/Common/DipSwitch/Inc/dev_dipswitch.h`（App 侧，2026-11-09 落地；模块名同日由 `SW` 定为 `DipSwitch`） |
| 初始化 | `void dev_dipswitch_init(void)`，注册于 `.hw_initcall.2`（四位配为上拉输入） |
| 中断/DMA | 不使用；无轮询、无缓存，每次调用直读 GPIO 输入寄存器 |

```c
#define DEV_DIPSWITCH_MODE_MAX (15U)

void    dev_dipswitch_init(void);
uint8_t dev_dipswitch_get_mode(void);   /* bit3=位1(SWITCH1) … bit0=位4(SWITCH4)；ON=1 */
```

**位映射（位 1 = bit3）**

| 逻辑位 | 开关位 | 网络 | 端口 | 引脚 | 拨到 ON 读到 |
|---|---|---|---|---|---|
| bit3 | 位 1 | SWITCH1 | PE | 5 | 1 |
| bit2 | 位 2 | SWITCH2 | PE | 4 | 1 |
| bit1 | 位 3 | SWITCH3 | PE | 3 | 1 |
| bit0 | 位 4 | SWITCH4 | PE | 2 | 1 |

**使用约束**

1. SW1 公共端 1–4 接 GND、R45–R48 10k 上拉（`docs/00` §8）：**ON = 低**；实现整端口取反，ON 读 1。
2. 位序固定为「位 1 = bit3」：仅位 1 拨 ON 读到 `0b1000` = 8，取值 0..15。
3. **只读约束**：本层不提供设置/写接口，也不定义任何一位的业务含义；mode 到业务模式的封装由将来的消费方设备模块负责。
4. 不去抖、不缓存：拨码已有 10k×100nF（RC=1ms）硬件滤波，运行中拨动在下一次读取即反映；需要稳定值的消费方自行取样。
5. 引脚与位序由 `Config/board_pins.h` 的 `BOARD_DIP_*` 定义，改脚只改该文件。
6. 原 `dev_dip` 规划的去抖/稳定值/事件接口（`dev_dip_read_stable` / `dev_dip_poll_1ms` / `dev_dip_take_event`）不在本期范围，未实现。

### 3.4 dev_testkey — 三个测试键（框架，待实现）

| 项 | 内容 |
|---|---|
| 职责 | TESTKEY1/2/3（PE6/PB9/PB8）按下检测与去抖（2026-11-03 网表） |
| 头文件 | `Device/Common/TestKey/Inc/dev_testkey.h`（App 侧，2026-11-09 仅框架；模块名同日由 `Testkey` 定为 `TestKey`，文件名/符号保持 `dev_testkey`） |
| 初始化 | `void dev_testkey_init(void)` 为空桩；**未注册 initcall**（实现后再挂 `.hw_initcall.2`） |
| 中断/DMA | 规划为 1ms 轮询、不占用 EXTI；当前未实现 |

```c
void dev_testkey_init(void);   /* 框架占位，空桩 */
```

**规划接口**（未落地，实现时按本表补）

```c
#define DEV_TESTKEY_COUNT (3U)

bool    dev_testkey_is_down(uint8_t id);   /* id 0..2 = TESTKEY1..3 */
uint8_t dev_testkey_read_raw(void);        /* bit0..2，1=按下（已按低有效取反） */
void    dev_testkey_poll_1ms(void);
bool    dev_testkey_take_event(uint8_t *pressed_mask, uint8_t *released_mask);
```

**使用约束**

1. 按下 = 低电平；R40–R42 10k 上拉 + C39–C41 100nF（RC=1ms），软件去抖取 10..20ms。
2. 键位按网络名对应：TESTKEY1=PE6、TESTKEY2=PB9、TESTKEY3=PB8（`Config/board_pins.h`）。按钮丝印 TEST1→TESTKEY3(PB8)、TEST2→TESTKEY2(PB9)、TEST3→TESTKEY1(PE6)，丝印与网络名反序是命名沿袭，**勿按丝印改脚**。
3. RESET1 直接接 NRST，不由固件读取。

## 4. 串口

### 4.1 pl_uart — 四路串口统一收发

| 项 | 内容 |
|---|---|
| 职责 | USART1/3/7/8 初始化、非阻塞发送、DMA 环形接收、半双工方向控制 |
| 头文件 | `Platform/Inc/pl_uart.h` |
| 初始化 | `void pl_uart_init(void)`，注册于 `.hw_initcall.1`；按 `Config/board_config.h` 的默认波特率配置四路；单路重配调用 `pl_uart_setup()` |
| 中断/DMA | TX 中断驱动；RX DMA circular + HT/TC/IDLE；USART8 DE 由发送中断在 TC 时拉低 |

```c
typedef enum { PL_UART1 = 0, PL_UART3, PL_UART7, PL_UART8, PL_UART_MAX } pl_uart_id_t;
typedef enum { PL_UART_PARITY_NONE = 0, PL_UART_PARITY_EVEN, PL_UART_PARITY_ODD } pl_uart_parity_t;
typedef void *pl_uart_handle_t;
typedef void (*pl_uart_dir_fn_t)(bool tx);       /* ISR 上下文；只允许写 GPIO */
typedef void (*pl_uart_rx_notify_t)(void *ctx);  /* ISR 上下文；只允许置标志/释放信号量 */

typedef struct {
    uint32_t         baud;
    uint8_t          data_bits;   /* 固定 8 */
    pl_uart_parity_t parity;
    uint8_t          stop_bits;   /* 1 或 2 */
    bool             remap;       /* USART7 必须 true；其余 false */
    bool             half_duplex; /* USART8 true */
} pl_uart_cfg_t;

pl_uart_handle_t pl_uart_get(pl_uart_id_t id);
void  pl_uart_init(void);
err_t pl_uart_setup(pl_uart_id_t id, const pl_uart_cfg_t *cfg);
err_t pl_uart_set_dir_cb(pl_uart_handle_t h, pl_uart_dir_fn_t cb);
err_t pl_uart_set_rx_notify(pl_uart_handle_t h, pl_uart_rx_notify_t cb, void *ctx);

err_t    pl_uart_write(pl_uart_handle_t h, const void *buf, uint32_t len);        /* 非阻塞 */
err_t    pl_uart_write_wait(pl_uart_handle_t h, const void *buf, uint32_t len,
                            uint32_t timeout_ms);                                 /* 等缓冲空间 */
uint32_t pl_uart_tx_free(pl_uart_handle_t h);
err_t    pl_uart_flush(pl_uart_handle_t h, uint32_t timeout_ms);

int32_t  pl_uart_read(pl_uart_handle_t h, void *buf, uint32_t len);               /* 返回字节数 */
uint32_t pl_uart_rx_available(pl_uart_handle_t h);
err_t    pl_uart_rx_flush(pl_uart_handle_t h);

err_t    pl_uart_set_baud(pl_uart_handle_t h, uint32_t baud);
uint32_t pl_uart_get_baud(pl_uart_handle_t h);
err_t    pl_uart_stop(pl_uart_handle_t h);
```

**发送路径（非阻塞）**

1. `pl_uart_write()` 把整段数据拷入 TX 环形缓冲，立即返回；空间不足返回 `ERR_BUSY`，不部分入队。
2. TX 空中断取下一字节写数据寄存器；最后一字节写入后等 TC 中断。
3. TC 中断内：调用 `dir_cb(false)`（若已注册）→ 置空闲标志 → 唤醒可能等待 `pl_uart_flush()` 的任务。
4. 首字节发送前调用 `dir_cb(true)`。`dir_cb` 只在 ISR 内执行，内容为一次 GPIO 写。
5. 任何发送 API 都不允许忙等数据寄存器；`pl_uart_flush()` 是唯一等待点，且只能在任务上下文调用。

**接收路径**

1. DMA circular 缓冲 2×512B（每路独立，大小在 `Config/board_config.h` 定义）。
2. HT/TC 中断把已完成的半块拷入 RX 环形缓冲；IDLE 中断把当前块内残余字节拷入。
3. 拷贝完成后调用 `rx_notify`，通知上层任务读取。
4. RX 环形缓冲溢出时丢弃新字节并累加 `overrun` 计数；`pl_uart_read()` 仍返回已有数据。

**DE 时序（USART8）**

| 时刻 | PE7 电平 | 动作 |
|---|---|---|
| 复位/上电 | 低 | R39 10k 下拉，默认接收（**2026-11-09 位号更正**：原写 R43 是 STAT 灯 47Ω 限流电阻，按旧位号会把 47Ω 装到 DE 下拉位） |
| 首字节写入前 | 高 | `dir_cb(true)`，驱动器使能 |
| 末字节 TC | 低 | `dir_cb(false)`，释放总线 |

**使用约束**

1. USART7 必须 `remap = true`：PA6/PA7 是 `USART7_TX_1/RX_1`，AFIO 对应位写 `01b`；不重映射无波形。
2. USART8 必须 `half_duplex = true` 并注册 `dir_cb`；DE 是普通 GPIO（PE7），不是硬件流控。
3. USART1 固定 115200 8N1 作为日志口；运行期不改波特率。
4. `pl_uart_write()` 不可在 ISR 中调用（内部使用临界区与环形缓冲）。
5. `dir_cb` 与 `rx_notify` 内禁止调用 `pl_log`、`pl_delay_*`、任何可能阻塞的 API。
6. 波特率误差超过 ±2% 时 `pl_uart_setup/set_baud` 返回 `ERR_PARAM`；换算使用 `pl_sys_pclk_hz()`。
7. `pl_uart_set_baud()` 要求 TX 已 flush；内部停止 RX DMA、重配外设、重挂 DMA，期间收到的字节丢弃。
8. 运行时时钟回退（PCLK 变化）后，即使波特率参数不变，`pl_uart_set_baud()`/`pl_uart_setup()` 也会因记录在案的 `brr_pclk` 与当前 PCLK 不一致而强制重算 BRR（2026-10-28 加）。
8. 缓冲区全部静态分配，禁止动态申请；TX/RX 环形缓冲大小在编译期固定。
9. 本模块不调用 `pl_log`，避免日志递归。
10. 业务回帧一律用 `pl_uart_write()`；`pl_uart_write_wait()` 只允许在初始化、复位前、波特率切换等非实时路径使用。

### 4.2 dev_uart_port — 逻辑串口

| 项 | 内容 |
|---|---|
| 职责 | 逻辑口 0..3 到 `pl_uart` 的映射、USART7 重映射、USART8 DE 绑定 |
| 头文件 | `Device/Inc/dev_uart_port.h` |
| 初始化 | `void dev_uart_port_init(void)`，注册于 `.hw_initcall.2`；内部完成 USART7 重映射与 USART8 DE 绑定 |
| 中断/DMA | 继承 `pl_uart` |

```c
enum { DEV_UART_DEBUG = 0, DEV_UART_3, DEV_UART_7, DEV_UART_8, DEV_UART_COUNT };

void     dev_uart_port_init(void);
err_t    dev_uart_port_write(uint8_t port, const void *buf, uint32_t len);
err_t    dev_uart_port_write_wait(uint8_t port, const void *buf, uint32_t len, uint32_t timeout_ms);
int32_t  dev_uart_port_read(uint8_t port, void *buf, uint32_t len);
uint32_t dev_uart_port_rx_available(uint8_t port);
err_t    dev_uart_port_set_baud(uint8_t port, uint32_t baud);
```

**口映射**

| 逻辑口 | 实例 | TX | RX | 重映射 | 方向控制 |
|---|---|---|---|---|---|
| 0 | USART1 | PA9 / P2.1 | PA10 / P2.3 | 否 | 无 |
| 1 | USART3 | PB10 / CN4.8 | PB11 / CN4.10 | 否 | 无 |
| 2 | USART7 | PA6 / CN4.11 | PA7 / CN4.9 | **是（01b）** | 无 |
| 3 | USART8 | PC4 / CN4.5 | PC5 / CN4.3 | 否 | PE7 / CN4.6，高发低收 |

**使用约束**

1. 逻辑口编号是上层唯一可见的编号；上层不得直接使用 `pl_uart_id_t`。
2. USART8 的 DE 回调固定为 `dev_uart_port` 内部的 GPIO 写，不允许上层替换。
3. 三路业务串口默认波特率来自 `dev_param`；参数未就绪时用 `Config/board_config.h` 的默认值。

## 5. SPI

### 5.1 pl_spi — 主机模式

| 项 | 内容 |
|---|---|
| 职责 | SPI2/SPI3 主机初始化与全双工传输 |
| 头文件 | `Platform/Inc/pl_spi.h` |
| 初始化 | `void pl_spi_init(void)`，注册于 `.hw_initcall.1`；单路配置调用 `pl_spi_setup()` |
| 中断/DMA | ≤16B 轮询；>16B DMA（TX/RX 固定通道） |

```c
typedef enum { PL_SPI2 = 0, PL_SPI3, PL_SPI_MAX } pl_spi_id_t;
typedef void *pl_spi_handle_t;

typedef struct {
    uint32_t hz;         /* SCK 频率，≤ PCLK/2 */
    uint8_t  mode;       /* 0..3：CPOL/CPHA */
    bool     lsb_first;  /* false = MSB first */
    uint8_t  data_bits;  /* 固定 8 */
} pl_spi_cfg_t;

pl_spi_handle_t pl_spi_get(pl_spi_id_t id);
void  pl_spi_init(void);
err_t pl_spi_setup(pl_spi_id_t id, const pl_spi_cfg_t *cfg);
err_t pl_spi_transfer(pl_spi_handle_t h, const void *tx, void *rx,
                      uint32_t len, uint32_t timeout_ms);
err_t pl_spi_set_hz(pl_spi_handle_t h, uint32_t hz);
```

**参数与返回**

| 参数 | 含义 |
|---|---|
| `tx` | 发送缓冲；为 `NULL` 时发送 `0xFF` 哑字节 |
| `rx` | 接收缓冲；为 `NULL` 时丢弃接收数据 |
| `len` | 字节数；0 返回 `ERR_PARAM` |
| `timeout_ms` | 传输超时；0 表示只轮询不等待 |

返回 `ERR_OK` / `ERR_PARAM` / `ERR_TIMEOUT` / `ERR_BUSY` / `ERR_IO`。

**中断与 DMA**

- `len ≤ 16`：轮询发送/接收，全程不关中断。
- `len > 16`：DMA 双向，完成后中断置信号量；调用方在 `timeout_ms` 内等待。
- 传输期间片选由调用方维持，`pl_spi_transfer()` 不操作 CS。

**使用约束**

1. 缓冲区必须在 SRAM，DMA 期间不得复用。
2. SCK 频率不得超过对应 APB 时钟的 1/2；超限返回 `ERR_PARAM`。
3. 本层不管理片选、不管理从机复位、不做重试。
4. SPI3 的 PB6 不是 FT 脚，只能接 3.3V 逻辑。

### 5.2 dev_spi_bus — 双 SPI 总线与 GPIO 片选

| 项 | 内容 |
|---|---|
| 职责 | 两路 SPI 的逻辑总线号、GPIO 片选、空闲电平 |
| 头文件 | `Device/Inc/dev_spi_bus.h` |
| 初始化 | `void dev_spi_bus_init(void)`，注册于 `.hw_initcall.2` |
| 中断/DMA | 继承 `pl_spi` |

```c
enum { DEV_SPI2 = 0, DEV_SPI3, DEV_SPI_COUNT };

void  dev_spi_bus_init(void);
err_t dev_spi_cs(uint8_t bus, bool select);   /* select=true 拉低选中 */
err_t dev_spi_transfer(uint8_t bus, const void *tx, void *rx,
                       uint16_t len, uint32_t timeout_ms);
err_t dev_spi_set_hz(uint8_t bus, uint32_t hz);
```

**引脚**

| 总线 | SCK | MISO | MOSI | CS | 备注 |
|---|---|---|---|---|---|
| SPI2 | PB13 / CN2.12 | PB14 / CN2.14 | PB15 / CN2.16 | PB12 / CN2.10 | CS 用 GPIO，不用硬件 NSS |
| SPI3 | PB3 / CN2.2 | PB4 / CN2.4 | PB5 / CN2.6 | PB6 / CN2.8 | PB6 无 SPI3_NSS 复用，只能 GPIO |

**使用约束**

1. 两路 CS 空闲为高；`dev_spi_bus_init()` 先写高再切输出。
2. 片选建立到首个 SCK 之间由调用方保证；本层不插入延时。
3. 板上无 SPI 从器件，接口只供 CN2 外接模块使用。
4. 同一总线不支持多主/多从并发；调用方负责串行化。

## 6. 以太网

> 网口板级（`pl_eth`/`pl_net`/`pl_net_adapt`/`dev_eth` 与 `ThirdParty/LwIP`，含 2026-11-03
> 第一阶段 3 处缺陷修复）在 **app 与 recovery 两工程同步**（2026-11-03 第二阶段；两工程的
> `pl_eth`/`pl_net`/`dev_eth` 仍逐字节一致，`ThirdParty/LwIP` 自 2026-11-09 起有意分叉，见下），
> 由 `tool/check_sync.py` 白名单保证；**boot 不编入网口**（`docs/05` §6.1）。2026-11-09
> 起 App 的 LwIP 协议集扩为 **IPv4 + ARP + ICMP + TCP + UDP**（`lwipopts.h`，为 §6.4 的
> 临时测试模块开启；DHCP/DNS/IGMP/RAW 仍关闭）；**Recovery 维持 IPv4 + ARP + ICMP**，
> 两工程的 `ThirdParty/LwIP` 因此存在**有意的**内容差异（`tool/check_sync.py` 会报告
> `tcp.c/tcp_in.c/tcp_out.c/udp.c` 与 `lwipopts.h` 漂移）。IAP 的 UDP 10011 传输层仍待
> `iap_core` 落地（`docs/06` §2.1）；测试模块对该端口的占用属临时行为。

### 6.1 pl_eth — MAC 与内置 PHY

| 项 | 内容 |
|---|---|
| 职责 | 内置 MAC + 10M/100M PHY 初始化、DMA 描述符环、收发、链路状态 |
| 头文件 | `Platform/Inc/pl_eth.h` |
| 初始化 | `void pl_eth_init(void)`，注册于 `.hw_initcall.1`（仅 recovery / app）；MAC 地址由 `pl_eth_setup()` 配置，描述符数量取 `pl_eth.h` 的 `PL_ETH_RX_DESC_COUNT`/`PL_ETH_TX_DESC_COUNT`（2026-11-09 批量收发调优后经 RAM 缩减复测：RX 16 / TX 4；2026-12-02 风暴加固改为 RX 32 / TX 4，`pl_eth_cfg_t` 不含描述符字段）。`board_config.h` 的 `BOARD_ETH_RX_DESC_COUNT`/`BOARD_ETH_TX_DESC_COUNT`（8/4）降为**板级最小预留**，`pl_eth.c` 用编译期断言保证 BOARD ≤ PL；环深属驱动批量策略，只改 `pl_eth.h`（App/Recovery 同步），不牵动 Config 层与 boot |
| 中断/DMA | RX/TX DMA 描述符环 + ETH 全局中断；ISR 仅清 DMA 标志，帧由主循环 `pl_eth_receive()` 轮询取走（NO_SYS 轮询模式，无信号量） |

```c
typedef enum {
    PL_ETH_LINK_DOWN = 0,
    PL_ETH_LINK_10M_HD, PL_ETH_LINK_10M_FD,
    PL_ETH_LINK_100M_HD, PL_ETH_LINK_100M_FD,
} pl_eth_link_t;

typedef struct {
    uint8_t mac[6];          /* MAC 地址，先导字节在前 */
} pl_eth_cfg_t;              /* 描述符数量由 pl_eth.h 固定（PL_ETH_RX_DESC_COUNT=32 / TX=4） */

typedef void (*pl_eth_link_cb_t)(pl_eth_link_t link);
typedef void (*pl_eth_rx_cb_t)(void *ctx);

void   pl_eth_init(void);
err_t  pl_eth_setup(const pl_eth_cfg_t *cfg);
err_t  pl_eth_start(void);
err_t  pl_eth_stop(void);
err_t  pl_eth_restart(void);   /* HSE 恢复后重建 MAC/PHY（stop→setup→dma_start，不等链路） */
err_t  pl_eth_get_mac(uint8_t mac[6]);

pl_eth_link_t pl_eth_link_state(void);
uint32_t      pl_eth_link_mbps(void);
bool          pl_eth_link_full_duplex(void);
err_t         pl_eth_set_link_cb(pl_eth_link_cb_t cb);

err_t    pl_eth_transmit(const void *buf, uint16_t len);          /* 非阻塞 */
int32_t  pl_eth_receive(void *buf, uint16_t *len);                /* 返回帧长或负错误 */
uint32_t pl_eth_rx_pending(void);
err_t    pl_eth_set_rx_cb(pl_eth_rx_cb_t cb, void *ctx);
void     pl_eth_poll_link(void);                                  /* 轮询链路状态，变化时更新缓存并回调 */
pl_eth_health_t pl_eth_health_poll(void);                         /* 1s：RX/TX 停滞、PHY SMI、DMA 致命 */
```

**健康监测与热自愈（2026-12-02）**：`pl_eth_health_poll()` 在任务上下文 1s 调用，返回
`RX_STALL`（RBU + RX 无进展 3s）、`TX_STALL`（TX 描述符全占满 2s）、`PHY`（SMI 连续
3 次 0xFFFF）或 `DMA_FATAL`（FBES/EBS/RPSS/TPSS）。`dev_eth_poll_link()` 把非 OK 交给
`dev_eth_selfheal()` → `dev_eth_restart()`，**只热重启 MAC/PHY/描述符与 netif，不重启
系统**；退避 5s→10s→…→60s，日志 `E[eth] selfheal <原因> #N`。普通 link down/up 不算
损坏，由链路状态机恢复。实测：OpenOCD 清 `DMAOMR.ST/SR` 模拟损坏 → `E[eth] selfheal
dma-fatal #1` → `mac/phy restart ok` → `link up 100M full`，ping 10/10；87k pps 单播
UDP 风暴期间 ping 50/50、0% 丢包，未误触发。

**MAC 初始化顺序**（步骤 1–5 由 `pl_eth_setup()` 执行，步骤 6–7 由 `pl_eth_start()` 执行）

1. 使能时钟：确认 HSE 就绪 → **先清 `RCC_CTLR.ETHPLLON` 等 `ETHPLLRDY` 落 0，再置 `ETHPLLON` 等 `ETHPLLRDY`**（HSE 失效期间 ETHPLL 会失锁，重建时必须先关一次；首次初始化时是空操作；超时返回 `ERR_IO`）→ 开 `HBPCENR` 的 ETH MAC 时钟。**内置 PHY 的工作时钟来自 ETH PLL（`OSC_IN → ETH PLL → /5 → ETH PHY`），不止是 MAC 时钟**。
2. MAC 软复位（`DMABMR.SR`，等待自清），写 MAC 地址（`cfg->mac`，来源 `dev_param` 或 UID 派生），
   **MACCR 初值写 0x00000000**（与官方 `ETH_RegInit` 逐项一致：看门狗/jabber 使能、IFG=96bit、
   APCS=0 不剥离 pad/CRC、无校验和卸载、无回环；速率/双工位等 link up 后再按 PHY 结果置 DM/FES）。
   过滤（`MACFFR=0x40` 广播通过/单组播完美过滤/控制帧全滤）、`MACHTHR/HTLR/FCR/VLANTR=0`、
   **MMC 计数中断屏蔽 `MMCTIMR=0x00200000`（TGFM）、`MMCRIMR=0x00020020`（RGUFM|RFCEM）**、
   SMI 时钟 `MACMIIAR=Div102`——全部与官方 `ETH_RegInit` 寄存器初值一致。
3. 内置 PHY 上电与复位：`PHY_CR`（只写、读回恒 0）**两相整字写入**——先 `0x00000000`
   （bit30=Powerdown 清 0 上电 + bit31=Rstn 清 0 复位保持）、延时、再 `0x80000000`（释放复位，
   bit30 保持 0），与官方 7 份 EVT 驱动一致。
4. 配置内置 PHY：软复位（BCR=0x8000）后与官方一致**盲等 50ms**（不轮询复位位——实测 200MHz
   下复位位读回长期为 1 的假象），以 **PHY ID 0x7371/0x9011 可读**作为复位完成判据；软复位后 BCR
   保持复位默认 `0x3100`（ANEN+速率+双工位），不再写 BCR/ANRESTART（对齐官方）；补 page7 LED/中断配置
   （0x15 `|= 0x60`、0x13 清 bit5 置 bit9）→ 写 page0 → 读 0x1E 清 PHY 中断状态 → 最多等 **2200ms**
   `BSR.ANCOMPLETE`（按 200ms 节流步进轮询，见下）；**自协商未完成不算 setup 失败**（无网线时正常），链路交给后续轮询。
5. 建立 RX/TX 描述符环，描述符与缓冲全部位于 SRAM（`.bss` 4 字节对齐）。
6. 使能 MAC 收发与中断（RX、链路变化）。**DMA 启动顺序与官方 `ETH_Start` 一致**：MAC `TE` →
   冲 TX FIFO（`DMAOMR.FTF`，须在 `ST` 置位前写并等自清，冲掉重启前残留帧）→ MAC `RE` →
   DMA `ST`/`SR`。
7. 等待链路建立；超时 3s 由 `pl_eth_start()` 返回 `ERR_TIMEOUT`，MAC 保持运行以便后续插线恢复。

**HSE 停振恢复后的重建**（`pl_eth_restart()`，2026-10-28 新增）：HSE 失效期间 ETHPLL 失锁、PHY 无时钟，
但 MAC/DMA 寄存器与描述符环状态不可信，故按「`pl_eth_stop()` 停 DMA/关中断 → 清 `s_setup_done` 并以
`PL_ETH_LINK_DOWN` 回调上层 → `pl_eth_setup()` 重新等 ETHPLL、MAC 软复位、PHY 重新上电/软复位/自协商、
描述符环重建 → `dma_start()` 直接启动，不等链路」重建；`s_mac` 沿用首次 setup 保存值，上层无需再给配置。
成功后链路由 `pl_eth_poll_link()` 周期发现；失败时 `s_setup_done=0`（收包返回 `ERR_STATE`、发包含 link DOWN 返回 `ERR_STATE`），由应用每 5s 非阻塞重试。

链路灯：`BOARD_ETH_LED_AF=1` 时清 `AFIO_PCFR1.ETHPHY_LED_REMAP`（数据手册表 2-3-13：RM=0 → PE8/PE9，
本板走线所在；RM=1 → PD14/PD15），并把 PE8/PE9 配为复用推挽（`CFGHR` nibble=0xB）；不配则
`CFGHR=0x44444444`（浮空输入），PHY 的 LED 输出到不了管脚。

**网口 LED（demo7 高有效）** 三点：

1. **极性**：CH32V407 的 ETH LED AF 为**推挽高有效**（官方 EVT 无外部上拉 + 官方 `eth_driver.c` 的 `LED_ON → GPIO_SetBits` 反推）。demo7 硬件为高有效接法（PE8→R8 470Ω→J1.9 阳极、J1.10 阴极→GND；PE9 同），见 `00` §4.3；AF 正常后 link up 灯亮。
2. **PHY 侧使能**：仅配 AF 引脚不够，还必须写 PHY page7 `0x15 |= 0x0060`、`0x13 |= 1<<9`（`led_enable`，复位值 0）再回 page0——固件 `pl_eth.c` 的 `phy_init()` **已写入**，与官方 `ETH_Init()` 调 `PHY_LEDCfg()` 一致。
3. **兜底**：`BOARD_ETH_LED_AF=0` 时 PE8/PE9 作普通推挽 GPIO；当前代码只有 `AF=1` 分支，需补 GPIO 分支（建议放 `dev_eth_poll_link()` 轮询里；demo7 高电平点亮）。

**DMA 描述符**

| 项 | 取值 | 说明 |
|---|---|---|
| RX 描述符数 | 32（`PL_ETH_RX_DESC_COUNT`） | 每个指向 1536B 缓冲；批量取帧一轮最多抽干 32 帧，并吸收约 2ms 的 100M 线速突发（≈8.75 帧/ms）。2026-11-09 在 16 环下实测 UDP 回显；2026-12-02 风暴实测（73k→88k pps 单播 UDP）控制流量仍有 4%→6% 丢失，扩到 32 环并配合 `PBUF_POOL_SIZE=16` 降低突发丢弃（RAM +24KB 描述符缓冲） |
| TX 描述符数 | 4（`PL_ETH_TX_DESC_COUNT`，2026-11-09 RAM 缩减由 16 降为 4） | 每个指向 1536B 缓冲；`pl_eth_transmit()` 连续调用依次占用连续空闲描述符。六场景峰值实测 TX 在途 ≤2（DMA 排空快于 CPU 提交），取 4 = 峰值×2；16→4 省 18 432B，全部场景 `tx busy=0`、吞吐不变 |
| 描述符位置 | `.bss`，4 字节对齐 | 不得放 Flash；本芯片无 CCM |
| 缓冲位置 | `.bss`，4 字节对齐 | 同上 |
| 所有权切换 | 描述符 `own` 位 = `Status[31]`：**1 = DMA 所有，0 = CPU 所有**；RX 归还写 `Status = OWN`，TX 提交置 `FS|LS` 后置 `OWN`，随后清 `DMASR.TBUS` 并写 `DMATPDR=0` 唤醒发送轮询（官方 `ETH_TxPktChainMode` 惯例，已按 WCH EVT `ch32v4x7_eth.h` 确认） |
| 帧长 | 64..1518B（线上） | 超短帧丢弃，超长帧截断并计数。**APCS=0（对齐官方）时 DMA 交付帧长含 4 字节 FCS**，`pl_eth_receive()` 统一减 4 后交上层；RX 环耗尽（RBUS）时在**归还描述符之后**按官方 `ETH_RxPkt_ChainMode` 惯例清 `DMASR.RBUS` 并写 `DMARPDR=0` 恢复接收（2026-12-02 修正：原实现放在“无完成帧”分支，实际走不到） |

**中断**

- RX 中断：ISR 仅清 `DMASR.R` 标志；帧由主循环 `pl_net_poll()` → `pl_eth_receive()` 取走
  （NO_SYS 轮询模式下 `rx_cb` 机制暂不启用，`pl_eth_set_rx_cb` 返回 `ERR_UNSUPPORTED`）。
- 链路变化：由 `pl_eth_poll_link()`（dev_eth 1s 周期调用）轮询 PHY 状态寄存器，变化时更新
  `pl_eth_link_state()` 并调用 `link_cb`。
- **PHY 状态轮询节流到 5Hz**（200ms 间隔，phy_init 的 AN 等待与运行期轮询共用）：实测
  1kHz 连续 SMI 读 BSR/清中断会阻断内置 PHY 自协商推进（BSR 停在 0x7849），5Hz 实测 AN 正常完成
  （官方 WCHNET 的 `ETH_PHYLink` 轮询约 1Hz）。
- 每次轮询按官方 `ETH_PHYLink` 惯例「写 page0 → 读 0x1E」清 PHY 中断状态（挂起中断同样会阻塞 AN）。
- ISR 内不做 `pbuf` 分配、不调用 LwIP、不打印日志。

**使用约束**

1. MDI 引脚 U2.42–U2.45 是 PHY 专用模拟脚，不是 GPIO，固件不做引脚配置，也不耐受 5V。
2. 板上无外部 PHY，无 PHY 地址配置、无复位脚。**内置 PHY 通过 MAC SMI（`MACMIIAR`/`MACMIIDR`）访问，PHY 地址 0x01；MDC = HCLK/102**（200MHz 下约 1.96MHz），已按 WCH EVT 确认并实现。
   写 PHY 寄存器必须**先写 `MACMIIDR` 装数据、再写 `MACMIIAR`（含 `MB`）启动**；反序会让 PHY 收到上一次的残值（实测写无效）。SMI 读超时返回 `0xFFFF`，链路判定按 **DOWN** 处理，不得当成 link+AN 完成。
3. PHY 无工作时钟时的现象：`ETHPLLRDY=0`、SMI 读回全 0/0xFFFF、`BCR` 停在 `0xB100`（复位位=1）。正常上电后 `PHY ID=0x7371/0x9011`；无网线时 `BCR≈0x1000`（ANEN=1，速率/双工位因未 link 读 0）、`BSR` 的 link/AN 位为 0。
4. `pl_eth_transmit()` 不阻塞：无空闲描述符时返回 `ERR_BUSY`，由 LwIP 丢弃或重试。
5. `pl_eth_receive()` 一次只取一帧；`buf` 至少 1536B。无完成帧（描述符仍归 DMA，`own`=1）返回 `ERR_NOT_FOUND`，调用方继续轮询；RBUS 挂起时内部清标志并写 `DMARPDR=0` 自愈（错误码语义见 §9.4）。批量由上层 `pl_net_poll()` 循环调用完成（§6.2），`pl_eth_receive()` 的 OWN 位处理与错误恢复语义不变；`pl_eth_rx_pending()` 从 `s_rx_cur` 起连续数可消费描述符（FIFO 语义）。
6. 描述符与缓冲不得跨 4GB 边界（32 位地址天然满足）。
7. 链路断开时 `pl_eth_transmit()` 返回 `ERR_STATE`，不排队。
8. 以太网要求 VDD 3.15–3.45V；demo7 板 VCC=3.300V（TPS560430X3FDBVR 固定版，见 `00` §2）满足。

### 6.2 pl_net — LwIP 适配边界

| 项 | 内容 |
|---|---|
| 职责 | netif 注册/启停、IP 配置、`NO_SYS=1` 轮询、LwIP 与 `pl_eth` 的唯一边界 |
| 头文件 | `Platform/Inc/pl_net.h` |
| 初始化 | `void pl_net_init(void)`，注册于 `.hw_initcall.3`（仅 recovery / app）；netif 启动由 `pl_net_up()` 完成 |
| 中断/DMA | 通过 `pl_eth` 的 RX 回调驱动；本模块不直接操作 DMA |

```c
void   pl_net_init(void);
err_t  pl_net_up(void);
err_t  pl_net_down(void);
void   pl_net_poll(void);                 /* 仅 NO_SYS=1：主循环调用 */
err_t  pl_net_set_ip(const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4]);
err_t  pl_net_get_ip(uint8_t ip[4], uint8_t mask[4], uint8_t gw[4]);
bool   pl_net_link_up(void);
void   pl_net_set_link(bool up);          /* 链路状态通知入口：netif up/down 切换，由 dev_eth 链路回调调用 */
```

**边界划分**

| 位置 | 职责 | 允许包含 LwIP 头文件 |
|---|---|---|
| `Platform/Inc/pl_eth.h` | MAC/PHY/描述符，纯芯片语义 | 否 |
| `Platform/Inc/pl_net.h` | netif、IP、轮询接口声明（不暴露 LwIP 类型） | 否 |
| `Platform/Inc/pl_net_sock.h` | socket 薄壳接口声明（不暴露 LwIP 类型，§12.8） | 否 |
| `Platform/Src/pl_net_adapt.c` | `ethernetif_init`、收包提交、`linkoutput` 实现 | **是（Platform 层唯一常规入口）** |
| `Platform/Src/pl_net_sock.c`（裁决 9，待实施） | UDP/TCP 最小原语薄壳、不透明句柄（§12.8） | **是（与 `pl_net_adapt.c` 并列）** |
| `Application/Src/app_net_test.c`（临时测试模块，§6.4，2026-11-09） | TCP/UDP raw API 计数测试 | **是（临时例外；业务 channel 落地后移除）** |
| `Device/Common/Network/Src/dev_eth.c` | MAC 地址来源、链路策略、参数应用 | 否 |

**协议栈版本**：LwIP **2.2.1**（`STABLE-2_2_1_RELEASE`，2026-11-03 由 2.1.2 整体替换；
源与 RT-Thread master `components/net/lwip/lwip-2.2.1` 逐字节一致，移植层为本工程自研
`arch/` + `lwipopts.h`，NO_SYS=1 零 RTOS 耦合）。`netif_add` 的 input 参数传 **`ethernet_input`**
（按以太网类型分流 ARP/IPv4），**不得传 NULL**——NO_SYS=1 下 NULL 会被原样写入 `netif->input`，
收包即空指针跳 0x0 复位（旧固件 25ms 重启循环的直接原因之一）；任务拆分、NO_SYS=0 切换后改传
`tcpip_input`。

**版本裁决（2026-11-04）**：协议栈版本以本项目 **LwIP 2.2.1** 为准；3833024 工程携带的老版 LwIP
**不采用**（裁决 7），本项目保留并完善现有 2.2.1（含自研 `arch/` 移植层与 `lwipopts.h`）。

**数据流**

```
RX: pl_net_poll()（一轮最多 PL_ETH_RX_DESC_COUNT 帧，取完即返回）→ pl_net_adapt_input →
    pbuf_alloc(PBUF_POOL,1536) → pl_eth_receive 直接写入 pbuf 载荷（省掉 s_frame_buf + pbuf_take
    的第二次整帧拷贝）→ pbuf_realloc(len) → netif->input(= ethernet_input，分流 ARP/IPv4)
TX: LwIP → netif->linkoutput → low_level_output（单 pbuf 直通；仅链式 pbuf 拼 s_frame_buf）→
    pl_eth_transmit → TX 描述符 → MAC
```

**批量收发策略（2026-11-09，`/tmp/5230088/网口批量优化_2026-11-09.md`）**

- 背景：1ms 轮询节拍下「每轮只取 1 帧」把接收锁在 1000 帧/s，TCP 发送被 ACK 到达速率锁在
  1 MSS/ms，UDP 发送被 4 个 TX 描述符锁在 4 帧/ms。
- RX：`pl_net_poll()` 改为 `while (预算-- && pl_net_adapt_input())`，预算 = `PL_ETH_RX_DESC_COUNT`
  （一圈环深），取完即返回，不阻塞、不饿死 compat_task 的喂狗/LED/日志。
- TX：环深 4→16，连续 `pl_eth_transmit()` 自动填满连续空闲描述符；环满仍返回 `ERR_BUSY`，
  LwIP 丢帧/重试语义不变。
- pbuf 池不足：`pl_net_adapt_input()` 把帧取走丢弃并累加计数，满 1/512 条打 `W[net] rx drop N`，
  不占着描述符堵死后续重传。
- 参数（`App/ThirdParty/LwIP/lwipopts.h`，Recovery 不编 TCP/UDP，保持自身 ICMP-only 配置）：
  `MEM_SIZE=32KB`、`PBUF_POOL_SIZE=16`、`ARP_TABLE_SIZE=8`、`MEMP_NUM_PBUF=4`、
  `MEMP_NUM_TCP_PCB=12`、`MEMP_NUM_TCP_SEG=32`、`MEMP_NUM_SYS_TIMEOUT=8`、`TCP_MSS=1460`、`TCP_WND=8×MSS`、
  `TCP_SND_BUF=16×MSS`、`TCP_SND_QUEUELEN=32`（满足 lwIP 规则 `QUEUELEN ≥ 2×SND_BUF/MSS`）。
  定档依据见下方「RAM 安全缩减」。
- 实测（100M 全双工，详见 §6.4 与报告）：TCP 发送 11.7→31.1 Mbps、TCP 回显 11.5→27.6 Mbps、
  UDP 发送 3428→4000 pps、UDP 回显 1000→3000 pps、连接风暴 330→500 次/s。新瓶颈见 §6.4。

**RAM 安全缩减（2026-11-09 第二轮，`/tmp/5230088/RAM安全缩减_2026-11-09.md`）**

- 方法：临时开 `LWIP_STATS/MEM_STATS/MEMP_STATS` 读 `lwip_stats.mem/memp` 的 `max/err`，
  并在 `pl_eth.c` 采样 RX pending / TX 在途描述符峰值（测完移除，恢复 `LWIP_STATS=0`）。
- 六场景峰值（a=TCP 发送 b=TCP 回显 c=UDP 发送 d=UDP 回显 e=连接风暴 f=正常 10ms）：

  | 资源 | a | b | c | d | e | f | 旧档 | 新档（峰值×余量） |
  |---|---:|---:|---:|---:|---:|---:|---:|---|
  | `mem.max`（堆，B） | 22 000 | 20 712 | 2 960 | 68 | 164 | 152 | 32 KB | **28 KB**（22 000×1.25=27 500） |
  | `PBUF_POOL.max` | 1 | 1 | 1 | 2 | 1 | 1 | 16 | **8**（须满足 `TCP_WND ≤ 池容量` 校验） |
  | `TCP_SEG.max` | 14 | 14 | 0 | 0 | 2 | 1 | 40 | **32**（不得小于 `TCP_SND_QUEUELEN`） |
  | `TCP_PCB.max` | 1 | 1 | 0 | 0 | 12 | 1 | 12 | **12**（风暴用满，不缩） |
  | `UDP_PCB.max` | 0 | 0 | 1 | 1 | 0 | 0 | 2 | **2**（预留 1 条给 IAP） |
  | `PBUF.max` | 0 | 0 | 0 | 0 | 0 | 0 | 16 | **4**（最小安全下限） |
  | `SYS_TIMEOUT.max` | 2 | 2 | 1 | 1 | 2 | 2 | 16 | **6**（3 倍余量） |
  | RX pending 峰值 | 16 | 16 | 16 | 16 | 9 | 7 | 16 | **16**（缩到 12 时 UDP 回显 -6.3%） |
  | TX 在途峰值 | 2 | 2 | 1 | 2 | 1 | 1 | 16 | **4**（峰值×2，`tx busy` 全 0） |

- 逐项回退记录：`PBUF_POOL_SIZE=4` 被 lwIP 编译期校验拒绝（`TCP_WND` 大于池容量）→ 定 8；
  `MEMP_NUM_TCP_SEG=20` 被 `init.c` 校验拒绝（必须 ≥ `TCP_SND_QUEUELEN`）→ 定 32；
  `PL_ETH_RX_DESC_COUNT=12` 实测 UDP 回显 35.75→33.51 Mbps（-6.3%，超 ±3% 门限）→ 回退 16。
- 结果：lwIP 61 250→44 226 B、ETH DMA 49 694→31 070 B；App RAM 131 488→95 840 B
  （64.20%→46.80%，省 35 648 B）。全部场景与 ping 复测无劣化、`rx drop`/`tx busy` 保持 0。

**2026-12-02 风暴加固（App；上表为 2026-11-09 历史定档）**

- 配置：RX 环 16→32、`PBUF_POOL_SIZE` 8→16、`ARP_TABLE_SIZE` 4→8、`MEMP_NUM_SYS_TIMEOUT` 6→8、`MEM_SIZE` 28→32KB；RBU 恢复移到归还描述符之后；runt 帧改按 `ERR_IO` 继续批量；新增 `rx rbu/error/runt`、`tx busy` 计数（`W[eth]` 1/512 抽样）。
- 构建：APP 102 768 B / 256 KB（39.20%），RAM 137 328 B / 200 KB（67.05%）。
- 实测：正常 500 ping 0% 丢包、TCP 计数 10 s 0 丢包；87.8k pps 单播 UDP 5 s，风暴期间 ping 47/50（6% 丢包），结束后 0%；控制面约 94% 通过，未出现永久 RX 停摆。瓶颈仍是 `pl_net_poll` 32 帧/ms 与 `-O0` CPU，扩环/扩池不能改变这个上限。
- 未做：广播/ARP/SYN/ICMP 风暴限速、TCP backlog/PCB 策略、`LWIP_NOASSERT=0` 的断言死循环（等 IWDG）留待量产口径处理。

**使用约束**

1. 常规约束：只有 `pl_net_adapt.c` 与 `pl_net_sock.c` 两个 Platform 编译单元可以 `#include "lwip/*.h"`；`pl_eth.h`、`pl_net.h`、`pl_net_sock.h` 与 Device 层不得出现 LwIP 类型。Application/channel 只消费 `pl_net_*` 接口、不直用 LwIP（工程 `err_t` 与 LwIP `err_t` 类型冲突，直用必然编译冲突）。**临时例外**：`Application/Src/app_net_test.c`（§6.4）直接使用 lwIP raw API，且不包含 `pl_tick.h`/`pl_net.h`（改为前置声明 `pl_tick_ms()`/`pl_net_link_up()`）以避开 `err_t` 冲突；该例外随测试模块一起移除。
2. app 目标 `NO_SYS=1`（当前）：compat_task 循环体内调用 `pl_net_poll()`，不得阻塞；任务拆分后按 docs/01 §9.1 定 `tcpip_thread`/轮询任务与 `NO_SYS=0` 切换
   （`netif->input` 同步改 `tcpip_input`）。
3. recovery 目标 `NO_SYS=1`：主循环调用 `pl_net_poll()`，不得阻塞。
4. Flash 擦写期间不调用 `pl_net_poll()`；丢包由上层重传。
5. `pl_net_set_ip()` 运行期生效，不重启；调用前必须已 `pl_net_up()`。
6. MAC 地址在 `pl_net_init()` 之前由 `dev_eth_init()` 确定；`pl_net_init()` 之后不可改。

### 6.3 dev_eth — 板级以太网策略

| 项 | 内容 |
|---|---|
| 职责 | MAC 地址来源、链路事件到应用的转发、链路指示灯策略 |
| 头文件 | `Device/Common/Network/Inc/dev_eth.h` |
| 初始化 | `void dev_eth_init(void)`，注册于 `.hw_initcall.2`；确定 MAC 并调用 `pl_eth_setup()` |
| 中断/DMA | 继承 `pl_eth` |

```c
void  dev_eth_init(void);
err_t dev_eth_start(void);                        /* 应用 MAC、启动 netif */
err_t dev_eth_restart(void);                      /* 时钟恢复后重建网口（pl_eth_restart 封装） */
err_t dev_eth_get_mac(uint8_t mac[6]);
bool  dev_eth_link_up(void);
void  dev_eth_poll_link(void);                     /* 任务上下文，1s 周期 */
/* dev_eth_apply_param：dev_param 落地后新增（应用 IP/端口后重启 netif），当前未实现 */
```

**使用约束**

1. MAC 地址优先级：`dev_param.mac` 非全 0 → 使用之；否则 UID 派生。
2. 派生规则：`mac[0] = (uid[0] & 0xFC) | 0x02`，`mac[1..5] = uid[1..5]`，保证本地管理位为 1、组播位为 0。
3. `dev_eth_poll_link()` 只在任务上下文调用；链路变化时更新 netif 状态并记录日志；每 1s 同时执行 `pl_eth_health_poll()`，检测到 RX/TX 停滞、PHY SMI 失效或 DMA 致命时调用内部 `dev_eth_selfheal()` 热重启（见 §6.1），不重启系统。
4. `dev_param` **尚未落地**：当前 `dev_eth_init()` 一律用 UID 派生（代码内 `TODO(next)` 标注）；dev_param 落地后需先 `dev_param_load()`，`mac` 非全 0 才用，参数无效时回退 UID 派生。
5. 启动 bring-up 失败降级（裁决 8+14，**已实施** 2026-11-04）：`dev_eth_start()` 返回非 `ERR_OK`——**含 `ERR_TIMEOUT`**（裁决 14：3s 内未插线计入 bring-up 失败，`dev_eth_start()` 不再吞掉 `ERR_TIMEOUT` 而是原样返回；netif 由重建路径 `dev_eth_restart()` 补建）——时，Application 侧在失败分支调用一次 `app_eth_rebuild()`（自愈钩子），自动复用 `s_eth_rebuild_pending` 的「5s 非阻塞无限重试」机制；不照搬 3833024 的「挂死 + 看门狗整机重启」式做法。重建触发条件清单见 docs/01 §9.1。

### 6.4 app_net_test — 拨码选择的 TCP/UDP 链路测试（临时模块）

| 项 | 内容 |
|---|---|
| 职责 | 按拨码 mode 启动/停止 TCP 服务端或 UDP 定频发送，每 10ms 发一帧计数报文 |
| 头文件 | `Application/Inc/app_net_test.h` |
| 初始化 | `void app_net_test_init(void)`，注册于 `.sw_initcall.3`（init_task 内、`dev_eth_start()` 之后） |
| 轮询 | `void app_net_test_poll(void)`，compat_task 循环内、`pl_net_poll()` 之后；非阻塞 |
| 模式 | mode 0 = TCP 服务端（监听 9528）；mode 1 = UDP 发送（`192.168.114.27:10011`）；mode 2..15 = 空闲并停止全部测试。模式默认来自拨码，可用编译期 `APP_NET_TEST_MODE_OVERRIDE` 强制（见下） |
| 报文 | ASCII `TCP seq=%08lu\n` / `UDP seq=%08lu\n`，共 17 字节；内部序号 32 位递增，报文显示低 8 位十进制（≥1e8 后显示回绕），模式切换或新 TCP 连接时归零 |
| 统计 | 每 10s 一条 `tx/fail/seq` 日志；TCP accept/断开/异常、UDP 首帧成功均记录 |

```c
void app_net_test_init(void);   /* .sw_initcall.3，一次 */
void app_net_test_poll(void);   /* compat_task 每轮，1ms 节拍 */
```

**行为约定**

1. **mode 变化**：`app_net_test_poll()` 每轮读当前 mode（`net_test_mode_read()`：override 优先，
   否则直读 `dev_dipswitch_get_mode()`）；变化时先停止旧测试
   （TCP：`tcp_abort()` 已建连接 + `tcp_close()` 监听 PCB；UDP：`udp_remove()`），再按新模式启动。
   override 生效时 mode 恒为常量，拨码毛刺不会再打断测试。
2. **TCP**：单连接策略，新对端接入时断开旧连接；接受任意对端并记录 IP/端口，`192.168.114.27`
   标注 `(expected)`，其它标注 `(unexpected, accepted)`；连接建立后关闭 Nagle，保证 10ms 小报文即时出队。
   只有已连接时发送；`tcp_sndbuf` 不足时跳过该节拍（不阻塞）。
3. **UDP**：本地端口由 lwIP 临时分配（不占 10011），目标固定 `192.168.114.27:10011`；ARP 未解析期间
   `udp_sendto()` 失败计入 `fail`，首帧成功后记录补偿条数。
4. **链路 down**：断开当前 TCP 连接；监听 PCB 保留，链路恢复后可重新接入。
5. **节拍**：`pl_tick_ms()` 绝对时刻 + 10ms 递增；落后 ≥1 个周期时重新对齐，不补发风暴。
6. **内存代价**：`lwipopts.h` 开启 TCP/UDP 后新增 `.bss` 约 9.1KB（`MEM_SIZE` 8KB→16KB 及 PCB/段/超时池），
   实测数据见 docs/04 §14.4。
7. **lwIP 头文件边界例外（临时）**：`Application/Src/app_net_test.c` 直接使用 lwIP raw API，是 Platform 层之外
   唯一允许包含 lwip 头的编译单元；为避开 Kernel `err_code.h` 与 lwIP `err_t` 冲突，该文件不包含
   `pl_tick.h`/`pl_net.h`，只前置声明 `pl_tick_ms()`/`pl_net_link_up()`。业务 channel/`pl_net_sock` 落地时
   应把测试模块移除或下沉，恢复「仅 Platform 两个编译单元」的边界。

**编译期开关（2026-11-09 新增；默认值 = 原行为）**

| 宏（`app_net_test.h`） | 默认 | 取值与含义 |
|---|---|---|
| `APP_NET_TEST_MODE_OVERRIDE` | `0xFF` | `0xFF` = 直读拨码（原逻辑，拨码读取代码保留）；`0..15` = 强制该 mode，忽略拨码读数。用于拨码未焊接/读数悬空的联调板 |
| `APP_NET_TEST_BENCH` | `0` | `0` = 正常 10ms 计数测试；`1` = TCP 发送洪泛；`2` = TCP 回显；`3` = UDP 发送洪泛；`4` = UDP 回显；`5` = TCP 连接风暴。非 0 时忽略拨码与 `MODE_OVERRIDE` |

- 两个宏都是 `#ifndef` 保护，改宏即改行为，不需要动拨码；启动日志打印来源：
  `init: mode 1 from override (dip raw 0)` / `init: mode 0 from dip (dip raw 0)`；
  压测构建打印 `bench N start (dip raw X ignored)`。
- **压测构建（`BENCH != 0`）不是出厂固件**：场景 1/3 会持续灌满链路，场景 5 会立即关闭
  accept 的连接，仅供台架测吞吐。恢复默认 = 把两个宏改回 `0xFF` / `0` 重新构建。
- 压测节拍仍在 compat_task 的 `app_net_test_poll()` 内，非阻塞：TCP 洪泛每轮最多 32 个 1KB 块
  （先被 `tcp_sndbuf` 截断）、UDP 洪泛每轮最多 24 个 1400B 数据报（先被 4 个 TX 描述符截断）。
  每 5s 一条串口速率日志（KB/s、pkt/s、累计、失败数）。
- **回显的 pbuf 纪律**：`tcp_recv` 回调把 pbuf 挂到待回写链，`tcp_write`（`TCP_WRITE_FLAG_COPY`）
  成功一个节点才 `tcp_recved()` 并释放该节点；**不能用 `pbuf_dechain()` 摘链头**——它会
  `pbuf_free()` 剩余链（引用计数），会把还没回写的数据整条释放掉（2026-11-09 实测踩到，
  8×MSS 窗口下一次回调交付多个 pbuf 时必现）。UDP 回显复用收到的 pbuf 调 `udp_sendto()`，
  返回后 `pbuf_free()`。
- **实测极限（2026-11-09 批量优化后，详见 `/tmp/5230088/网口批量优化_2026-11-09.md`）**：
  100M 全双工链路，app_test 构建（`-O0`，软件校验和）：

  | 场景 | 批量优化前 | 批量优化后 |
  |---|---|---|
  | TCP 发送（板→主机） | 11.7 Mbps | **31.1 Mbps**（3.8 MB/s，CPU 忙 ~79%） |
  | TCP 回显（双向） | 11.5 Mbps | **27.6 Mbps**（8 MB 逐字节校验 OK） |
  | UDP 发送 | 38.4 Mbps / 3428 pps | **44.8 Mbps / 4000 pps**（主机侧 44.8 Mbps、0 丢包） |
  | UDP 回显 | 1000 pps / 10.2 Mbps | **3000 pps / 30 Mbps**（100% 回显，饱和 ≈2850 pps） |
  | TCP 连接风暴 | 330 次/s | **500 次/s**（500/500 成功，p50 1.99 ms） |

- **新瓶颈判断**：接收侧不再受「1 帧/ms」限制；剩余吞吐受 **CPU** 约束——`-O0` 下软件校验和
  （`inet_chksum` 逐字节）+ pbuf 拷贝约 20~35 周期/字节，UDP 发送 4000 pps 时 compat_task 循环
  忙时占比 83%，TCP 发送 31 Mbps 时 79%。次要因素：compat_task 每轮 `osDelay(1)` 的 1ms 空转
  （满载时约占 15~40% 时间）、`TCP_SND_BUF` 决定每轮最多推送的字节数（16×MSS 已使发送缓冲不再是
  第一瓶颈）。PHY/描述符/pbuf 池均有余量（ping 56B/1472B 0% 丢包，`rx drop` 计数为 0）。
- 后续提升路径（按性价比排序，均未在本轮实施）：① 打开 CH32V407 MAC 硬件校验和卸载
  （`CHKSUM_CR` + 描述符 CIC，`lwipopts.h` 注释里预留的路径）；② 构建切 `-O2`（`-O0` 是当前
  主要 CPU 成本来源）；③ 网络任务去掉空转 `osDelay(1)`（改为事件/中断驱动）；④ `TCP_WND/SND_BUF`
  继续加大需同时增加 `PBUF_POOL/MEM_SIZE`，收益受 CPU 限制。

## 7. 模拟与 PWM

### 7.1 pl_adc / dev_adc — 4 路 ADC

| 项 | 内容 |
|---|---|
| 职责 | PC0–PC3（ADC_IN10–IN13）扫描采样、原始码与毫伏换算 |
| 头文件 | `Platform/Inc/pl_adc.h`、`Device/Inc/dev_adc.h` |
| 初始化 | `void pl_adc_init(void)` / `void dev_adc_init(void)`，分别注册于 `.hw_initcall.1` / `.2` |
| 中断/DMA | 4 通道扫描 + DMA circular；半完成/完成中断更新快照 |

```c
/* Platform */
void     pl_adc_init(void);
err_t    pl_adc_calibrate(void);
err_t    pl_adc_read(uint8_t ch, uint16_t *code);              /* ch 0..3 */
err_t    pl_adc_read_avg(uint8_t ch, uint8_t n, uint16_t *code);/* n 1..16 */
uint32_t pl_adc_vref_mv(void);                                 /* 返回 VDDA 标称值，mV */

/* Device */
void    dev_adc_init(void);
err_t   dev_adc_read_raw(uint8_t ch, uint16_t *code);
err_t   dev_adc_read_mv(uint8_t ch, uint16_t *mv);
err_t   dev_adc_set_cal(uint8_t ch, uint16_t zero, uint16_t gain);
```

**通道映射**

| 逻辑通道 | 端口 | 引脚 | ADC 通道 | 连接器 |
|---|---|---|---|---|
| ADC1 | PC | 0 | ADC_IN10 | CN5.2 |
| ADC2 | PC | 1 | ADC_IN11 | CN5.4 |
| ADC3 | PC | 2 | ADC_IN12 | CN5.6 |
| ADC4 | PC | 3 | ADC_IN13 | CN5.8 |

**使用约束**

1. PC0–PC3 不是 FT 脚，绝对最大 `VDD+0.3V`；不得接入 5V 或负压。
2. 参考电压为 VDDA，与 VCC 同轨（demo7 = 3.300V，TPS560430X3FDBVR 固定版），无独立基准；`pl_adc_vref_mv()` 返回 `BOARD_VDDA_MV`（2026-11-03 第一阶段审计已改 3300U）。
3. 外部源阻抗应 < 10kΩ；采样前做多次平均，默认 8 次。
   - **高阻源例外条款（2026-11-09 新增，对应 08 §D.5 的 DET 链）**：允许 **≤250kΩ** 的源阻抗用于 **ADC2（CN5.4）**，前提**四条缺一不可**：① 源阻抗 ≤250kΩ；② 被测节点外接 **≥1µF 电荷库**（单次采样电荷再分配跌落 <100µV）；③ 通道切换后 **≥1ms 建立**；④ 软件 **8 次平均**，并在 85℃ 附近做**漏电补偿**（开关漏电 × 源阻的直流误差按温度修正）。
   - 唯一用例：车道指示器子板 DET 链 **2.2M‖270k = 240kΩ** + `C_det` 1µF（08 §D.5，验证项 V-D2 为必做）；**ADC1/ADC3/ADC4 仍按 <10kΩ 执行**，不得援引本例外。
4. 初始化后必须执行一次校准；校准失败返回 `ERR_IO`，仍可用但精度不保证。
5. ADC 实例归属（ADC1/ADC2）待 RM 确认；本设计只固定通道号。
6. DMA 缓冲为 4×`uint16_t`，循环覆盖；`pl_adc_read()` 返回最近一次完成序列的值。

### 7.2 pl_dac / dev_dac — 2 路 DAC

| 项 | 内容 |
|---|---|
| 职责 | PA4=DAC1、PA5=DAC2 的 12 位输出 |
| 头文件 | `Platform/Inc/pl_dac.h`、`Device/Inc/dev_dac.h` |
| 初始化 | `void pl_dac_init(void)` / `void dev_dac_init(void)`，分别注册于 `.hw_initcall.1` / `.2` |
| 中断/DMA | 不使用 |

```c
/* Platform */
void  pl_dac_init(void);
err_t pl_dac_set(uint8_t ch, uint16_t code);   /* ch 0=PA4/DAC1, 1=PA5/DAC2；code 0..4095 */
err_t pl_dac_set_mv(uint8_t ch, uint16_t mv);

/* Device */
void    dev_dac_init(void);
err_t   dev_dac_set_mv(uint8_t ch, uint16_t mv);
err_t   dev_dac_get_mv(uint8_t ch, uint16_t *mv);
```

**使用约束**

1. 通道编号与引脚顺序相反：CN5.15 = PA4 = DAC1，CN5.13 = PA5 = DAC2。
2. 输出直出无缓冲，带载能力弱；外接负载需运放。
3. 输出范围 0 ~ VDDA（3.300V），12 位分辨率对应约 0.806mV/LSB。
4. 上电默认输出 0；初始化前引脚为模拟高阻。
5. 不使用 DMA，不产生中断。

### 7.3 pl_pwm / dev_pwm — TIM2 四通道

| 项 | 内容 |
|---|---|
| 职责 | PA0–PA3（TIM2_CH1–CH4）PWM 输出，频率与占空比设置 |
| 头文件 | `Platform/Inc/pl_pwm.h`、`Device/Inc/dev_pwm.h` |
| 初始化 | `void pl_pwm_init(void)` / `void dev_pwm_init(void)`，分别注册于 `.hw_initcall.1` / `.2` |
| 中断/DMA | 不使用；纯硬件输出 |

```c
/* Platform */
void  pl_pwm_init(void);
err_t pl_pwm_set(uint8_t ch, uint32_t freq_hz, uint16_t duty_permille);
err_t pl_pwm_set_duty(uint8_t ch, uint16_t duty_permille);
err_t pl_pwm_set_duty_raw(uint8_t ch, uint16_t ccr);   /* 2026-11-09 新增：直写 CCR，14bit 口径 */
err_t pl_pwm_set_freq(uint32_t freq_hz);         /* 影响全部 4 通道 */
err_t pl_pwm_start(uint8_t ch);
err_t pl_pwm_stop(uint8_t ch);
uint32_t pl_pwm_min_freq_hz(void);
uint16_t pl_pwm_max_ccr(void);                    /* 2026-11-09 新增：返回当前 ARR（分辨率上限） */

/* Device */
void    dev_pwm_init(void);
err_t   dev_pwm_set(uint8_t ch, uint32_t freq_hz, uint16_t duty_permille);
err_t   dev_pwm_set_duty(uint8_t ch, uint16_t duty_permille);
err_t   dev_pwm_set_duty_raw(uint8_t ch, uint16_t ccr); /* 2026-11-09 新增 */
```

**通道映射**

| 逻辑通道 | 端口 | 引脚 | 定时器通道 | 连接器 | 备选 |
|---|---|---|---|---|---|
| PWM1 | PA | 0 | TIM2_CH1 | CN5.10 | TIM5_CH1 |
| PWM2 | PA | 1 | TIM2_CH2 | CN5.12 | TIM5_CH2 |
| PWM3 | PA | 2 | TIM2_CH3 | CN5.14 | TIM5_CH3 |
| PWM4 | PA | 3 | TIM2_CH4 | CN5.16 | TIM5_CH4 |

**使用约束**

1. 四通道共用 TIM2 时基，频率只能统一设置；`pl_pwm_set_freq()` 改变全部通道。分通道设置频率返回 `ERR_UNSUPPORTED`。
2. 占空比单位千分比 `0..1000`；`0` 输出常低，`1000` 输出常高。
3. 频率分辨率 = 定时器时钟 / (预分频 × 1000)；低于 `pl_pwm_min_freq_hz()` 返回 `ERR_PARAM`。
4. **分辨率口径（2026-11-09，对应 08 §B.3 的 P1-4 裁决）**：TIM2 为 **16 位**计数器，**14bit 占空比只需 ARR=16383 + 预分频配置，不改硬件、不占引脚**——200MHz 时基下 f = 200MHz/(PSC+1)/16384：PSC=0 → ≈12.2kHz、PSC=1 → ≈6.1kHz。因此：
   - **默认按 raw/14bit 使用**：`pl_pwm_set_duty_raw(ch, ccr)` 直写 CCR（0..16383），1.5A 满量程 **≈98µA/LSB**，与 DAC 通道（≈95µA/LSB 折算）等效；
   - `pl_pwm_set_duty()` 的千分比是**兼容封装**（内部换算 ×16），1.5A 下 **≈1.5mA/LSB**（≈1% 满量程），**不得用于精度论证**；
   - 若固件把 PWM 频率设为非 12.2kHz，须同步 `pl_pwm_max_ccr()` 返回值，以免 CCR 溢出。
5. 定时器时钟：APB1 定时器时钟 = 200MHz（`pl_sys_pclk_hz()` 同源）；需要预分频时由驱动自动选择。
6. 输出直出无缓冲，负载能力见数据手册 GPIO 电气参数。
7. 停止通道后引脚保持当前电平；需要确定电平时先 `pl_pwm_set_duty()`/`_raw()` 再 `pl_pwm_stop()`。

## 8. DI / DO

### 8.1 dev_di — 12 路数字输入

| 项 | 内容 |
|---|---|
| 职责 | 12 路 DI 的原始电平、有效判定、去抖、变化事件 |
| 头文件 | `Device/Inc/dev_di.h` |
| 初始化 | `void dev_di_init(void)`，注册于 `.hw_initcall.2` |
| 中断/DMA | 不使用；1ms 采样 |

```c
/* dev_di.h */
#define DI_CHANNEL_COUNT (12U)
/* Config/board_config.h：唯一出处（三个子工程各一份，须同内容）；0 = 高有效 */
#define DI_ACTIVE_LOW    (1)

void     dev_di_init(void);
uint16_t DI_ReadRaw(void);          /* bit0=DI1 … bit11=DI12；1=引脚高 */
bool     DI_ReadActive(uint8_t ch); /* ch 0..11；按 DI_ACTIVE_LOW 判定 */
void     dev_di_poll_1ms(void);
uint16_t dev_di_get_stable(void);   /* 去抖后的有效位图，1=有效 */
bool     dev_di_take_event(uint16_t *changed_mask);
```

**通道映射**（2026-11-09 整表按 `docs/00` §7.1 替换；原表 12 行错 11 行——只改"连接器"列，端口/引脚列不变）：

| 通道 | 端口 | 引脚 | 连接器 | 通道 | 端口 | 引脚 | 连接器 |
|---|---|---|---|---|---|---|---|
| DI1 | PA | 15 | CN1.13 | DI7 | PD | 2 | CN1.7 |
| DI2 | PC | 10 | CN1.14 | DI8 | PD | 3 | CN1.8 |
| DI3 | PC | 11 | CN1.11 | DI9 | PD | 4 | CN1.5 |
| DI4 | PC | 12 | CN1.12 | DI10 | PD | 5 | CN1.6 |
| DI5 | PD | 0 | CN1.9 | DI11 | PD | 6 | CN1.3 |
| DI6 | PD | 1 | CN1.10 | DI12 | PD | 7 | CN1.4 |

> **本表以 `docs/00` §7.1 与 07 网表（demo7 2026-11-08）为准**；08 §C.1/§H.2 已同步（V2.14 起）。规律：DI1/2=13/14，向下成对（DI3/4→11/12、DI5/6→9/10、DI7/8→7/8、DI9/10→5/6、DI11/12→3/4）。原表按 demo7 之前的"奇数逆序"排布书写，照它做排线会让 10 路物理通道与逻辑通道错位。

**极性**

- `DI_ACTIVE_LOW = 1`（默认）：引脚读到 `0` → 有效；读到 `1` → 无效。
- `DI_ACTIVE_LOW = 0`：引脚读到 `1` → 有效。
- 该宏只在 `Config/board_config.h` 定义一次；`DI_ReadActive()` 是唯一套用点，上层不得直接比较引脚电平。

**去抖**

| 项 | 取值 |
|---|---|
| 采样周期 | 1ms |
| 稳定判据 | 连续 `BOARD_DI_DEBOUNCE_MS` 次采样一致（取值 10..20，默认 10） |
| 状态更新 | 仅在稳定值变化时更新缓存并置事件 |
| 事件读取 | `dev_di_take_event()` 每次返回一次变化位图，读后清零 |

`docs/00_主控板硬件详情.md` §7 建议 5–20ms；本固件取 10–20ms，默认 10ms，由 `BOARD_DI_DEBOUNCE_MS` 约束。

**使用约束**

1. DI1–DI12 全部为 FT 脚，可接 5V；绝对最大 5.5V。
2. 板上 10k 上拉 + 1nF，RC≈10µs，不提供毫秒级去抖；去抖必须由软件完成。
3. 悬空读高；按默认低有效，悬空/断线判为「无效」。
4. 业务层只调用 `DI_ReadActive()` 与 `dev_di_get_stable()`，不直接读端口。
5. `dev_di_poll_1ms()` 必须在 1ms 节拍中调用，执行时间 ≤ 20µs。

### 8.2 dev_do — 12 路数字输出

| 项 | 内容 |
|---|---|
| 职责 | 12 路 DO 的影子寄存器、单路/整组写、上电安全态 |
| 头文件 | `Device/Inc/dev_do.h` |
| 初始化 | `void dev_do_init(void)`，注册于 `.hw_initcall.2` |
| 中断/DMA | 不使用 |

```c
#define DO_CHANNEL_COUNT (12U)

void     dev_do_init(void);
void     dev_do_write(uint8_t ch, bool on);    /* ch 0..11 = DO1..DO12 */
void     dev_do_write_mask(uint16_t mask);     /* bit0=DO1；1=输出高 */
uint16_t dev_do_read_shadow(void);
void     dev_do_safe_state(void);              /* 全部输出低 */
```

**通道映射**

| 通道 | 端口 | 引脚 | 连接器 | 通道 | 端口 | 引脚 | 连接器 |
|---|---|---|---|---|---|---|---|
| DO1 | PD | 9 | CN3.13 | DO7 | PD | 15 | CN3.4 |
| DO2 | PD | 10 | CN3.11 | DO8 | PC | 6 | CN3.6 |
| DO3 | PD | 11 | CN3.9 | DO9 | PC | 7 | CN3.8 |
| DO4 | PD | 12 | CN3.7 | DO10 | PC | 8 | CN3.10 |
| DO5 | PD | 13 | CN3.5 | DO11 | PC | 9 | CN3.12 |
| DO6 | PD | 14 | CN3.3 | DO12 | PA | 8 | CN3.14 |

**上电顺序**

1. `dev_do_init()` 先把 12 个引脚写 `0`（此时仍为输入，不驱动）。
2. 再逐脚切推挽输出。
3. 影子寄存器初始化为 `0x0000`。
4. 任何时刻 `dev_do_safe_state()` 可把影子与引脚全部清零。

**使用约束**

1. 上电/复位默认全低：板上每路 10k 下拉，复位期间高阻。
2. 单脚驱动能力按 ≤8mA 设计（VOL≤0.4V / VOH≥VDD−0.4V）；单脚绝对最大 ±25mA，全芯片合计 250mA。
3. 板上无缓冲、无驱动管、无继电器；不得直接驱动感性负载或大电流负载。
4. `dev_do_write_mask()` 先更新影子，再按端口分组写；同一端口内一次写完成，跨端口存在指令级偏斜，不用于严格同步场合。
5. 外部不得向 DO 引脚倒灌电流。
6. PA8 同时是 TIM1_CH1，本工程只作 GPIO 使用。

## 9. 支撑设施

### 9.1 pl_log — 分级日志

| 项 | 内容 |
|---|---|
| 职责 | 分级日志，编译期裁剪，非阻塞；输出通道按 `PL_LOG_SINK` 编译期切换（UART / RTT / BOTH） |
| 头文件 | `Platform/Inc/pl_log.h` |
| 初始化 | `void pl_log_init(void)`，注册于 `.hw_initcall.1`；按 sink 内部确保 `pl_uart`/`pl_rtt` 已初始化；UART 通道固定 USART1 115200 |
| 中断/DMA | 复用 `pl_uart` 的 TX 中断；不占用 DMA |

```c
typedef enum {
    PL_LOG_NONE = 0, PL_LOG_ERR = 1, PL_LOG_WARN = 2, PL_LOG_INFO = 3, PL_LOG_DBG = 4
} pl_log_level_t;

void pl_log_init(void);
void pl_log(pl_log_level_t lvl, const char *tag, const char *fmt, ...);
void pl_log_hex(pl_log_level_t lvl, const char *tag, const void *buf, uint32_t len);
void pl_log_isr(uint8_t tag_id, uint32_t v1, uint32_t v2); /* ISR 专用，无 printf 格式化 */
void pl_log_poll(void);                                    /* 主循环调用：出环输出 ISR 事件 */
void pl_log_set_level(pl_log_level_t lvl);
pl_log_level_t pl_log_get_level(void);
uint32_t pl_log_dropped(void);
```

**通道策略（sink）**

| `PL_LOG_SINK` | 通道 | 用途 |
|---|---|---|
| 0 | UART | 量产构建默认：USART1 115200 |
| 1 | RTT | 调试构建默认：OpenOCD `rtt start` 读取 |
| 2 | BOTH | 联调双通道 |

`PL_LOG_SINK` 在 `Config/board_config.h` 定义，缺省值由 `APP_DEBUG_BUILD` 派生（调试 1 / 量产 0）；
`APP_DEBUG_BUILD` 缺省 0（量产口径：sink=UART，RTT/SDI printf 关闭），调试口径在对应 target 的
`defineList` 显式定义 `APP_DEBUG_BUILD=1` 启用（sink=RTT、`BOARD_RTT_ENABLE`/`BOARD_SDI_PRINTF_ENABLE` 随之打开）。
ISR 事件（`pl_log_isr`）：sink 含 RTT 时直写 RTT（`pl_rtt_write` ISR 可写），含 UART 时入 ISR 环
由主循环 `pl_log_poll()` 输出（sink=2 时 RTT 直写、UART 出环，不双发）。

**级别与编译期裁剪**

| 级别 | 用途 | Release 默认 |
|---|---|---|
| `PL_LOG_NONE` | 关闭 | — |
| `PL_LOG_ERR` | 硬件错误、校验失败、状态机非法 | 开 |
| `PL_LOG_WARN` | 可恢复异常、重试、降级 | 开 |
| `PL_LOG_INFO` | 启动、版本、链路、升级阶段 | 关 |
| `PL_LOG_DBG` | 调试细节 | 关 |

`PL_LOG_LEVEL` 在 `Config/board_config.h` 定义；低于该级别的调用在预处理期被 `#if` 删除，不产生字符串常量。

**格式**

- 输出形如 `E[flash] erase 0x00034000 failed`。
- 只支持 `%d` `%u` `%x` `%s` `%c`；不支持浮点、宽度、精度修饰。
- 单条日志 ≤ 96 字节；超长截断。

**使用约束**

1. 非阻塞：格式化到栈上临时缓冲后按 sink 输出；通道无空间时丢弃整条并累加 `dropped`。
2. ISR 内只能调用 `pl_log_isr()`：sink 含 RTT 直写 RTT，含 UART 入环由主循环 `pl_log_poll()` 输出（裸机阶段主循环即任务上下文）。
3. `pl_uart`、`pl_dma`、`pl_irq`、`pl_rtt` 内部不得调用 `pl_log`，避免递归与死锁。
4. Flash 擦写临界区内不得调用 `pl_log`。
5. boot/recovery/app 共用同一后端与格式；`pl_log_init()` 失败不阻塞启动。

### 9.2 pl_assert — 断言

| 项 | 内容 |
|---|---|
| 职责 | 编程错误检测：记录位置、输出 ERR 日志、现场写 RTT 环、按配置复位或停机 |
| 头文件 | `Platform/Inc/pl_assert.h` |
| 初始化 | 无；依赖 `pl_log` 与 `pl_sys` |
| 中断/DMA | 不使用 |

```c
typedef struct {
    const char *file;
    uint16_t    line;
    uint32_t    count;
} pl_assert_info_t;

void pl_assert_fail(const char *file, uint16_t line);   /* 任务上下文：记录 + 日志 + 复位 */
void pl_assert_record(const char *file, uint16_t line); /* ISR 上下文：只记录计数与标志 */

#define PL_ASSERT(expr) \
    do { if (!(expr)) pl_assert_fail(__FILE__, __LINE__); } while (0)

#define PL_ASSERT_ISR(expr) \
    do { if (!(expr)) pl_assert_record(__FILE__, __LINE__); } while (0)

#define PL_ASSERT_MSG(expr, msg) \
    do { if (!(expr)) { pl_log(PL_LOG_ERR, "assert", "%s", (msg)); \
                        pl_assert_fail(__FILE__, __LINE__); } } while (0)

const pl_assert_info_t *pl_assert_last(void);
uint32_t pl_assert_count(void);
```

**使用约束**

1. `PL_ASSERT_ENABLE = 1` 时生效；为 `0` 时宏展开为空，不产生代码与字符串。
2. 断言只用于「程序员错误」（空指针、越界、状态机非法），不用于运行期输入校验；输入校验返回 `ERR_PARAM`。
3. ISR 内只能使用 `PL_ASSERT_ISR`：只记录计数与标志，不打印、不复位。
4. `pl_assert_fail()` 默认行为：记录 → 现场写 RTT 环（文件名/行号/计数/时间戳，`BOARD_RTT_ENABLE` 时）→ `PL_LOG_ERR` → `pl_delay_ms(10)` → `pl_sys_reset()`；boot/recovery 目标改为死循环等 IWDG。
5. 禁止在断言表达式中写有副作用的代码。

### 9.3 pl_rtt — SEGGER-RTT 兼容调试通道

| 项 | 内容 |
|---|---|
| 职责 | 自写最小 SEGGER-RTT 控制块（上行环形缓冲、下行关闭），主机经 OpenOCD `rtt` 命令读取；控制块与缓冲常驻 `.noinit`，软件复位不丢 |
| 头文件 | `Platform/Inc/pl_rtt.h` |
| 初始化 | `void pl_rtt_init(void)`，注册于 `.hw_initcall.1`，幂等；内部不调用 pl_log |
| 中断/DMA | 不使用；写路径关中断保护，ISR 可调用 |

```c
void     pl_rtt_init(void);
uint32_t pl_rtt_write(const void *buf, uint32_t len);  /* 非阻塞；返回实际写入字节数 */
uint32_t pl_rtt_dropped(void);   /* 环满丢弃字节累计 */
uint32_t pl_rtt_free(void);      /* 当前空闲字节 */
```

**控制块布局与主机配合**

1. 控制块 48 字节：`id[16]` = "SEGGER RTT"、`num_up` = 1、`num_down` = 0、1 个上行描述
   （name/p_buffer/size_of_buffer/wr_off/rd_off/flags），布局与主机 RTT 解析逐字节一致。
2. 控制块与上行缓冲放 `.noinit`（NOLOAD，位于 `.bss` 之后，startup 清零不覆盖），
   链接脚本 `PROVIDE(_pl_rtt_cb)` 导出固定符号并 `EXTERN` 保符号；软件复位不清零，
   `pl_assert_fail` 的崩溃现场（文件名/行号/计数/时间戳）复位后仍可读；掉电丢失。
3. 上行环恒留 1 字节空位；写满截断，丢弃字节计入 `pl_rtt_dropped()`；
   `rd_off` 由主机写、目标只读，目标写 `wr_off` 前用 `fence` 保证数据可见。
4. 上电（非软件复位）RAM 内容不确定：`pl_rtt_init` 以 ID 是否匹配决定重建，避免复位后误清现场。
5. `BOARD_RTT_ENABLE` / `BOARD_RTT_UP_SIZE`（1024）/ `BOARD_RTT_DOWN_SIZE`（0）在
   `Config/board_config.h`；调试构建使能。

**主机步骤**（需带 `rtt` 命令的 OpenOCD，见本节末注释）：

1. 从 `build/app/5230088_app.map` 取 `_pl_rtt_cb` 的地址 A（不写死：随 `.bss` 大小变化）。
2. `rtt setup A 48 "SEGGER RTT"` → `rtt start`，此后固件日志实时输出。
3. 崩溃后软件复位：控制块与环内容保留，重新 `rtt setup`/`rtt start` 即可读到
   `assert <file>:<line> count=<n> t=<ms>` 现场行。

> 本项目捆绑的 WCH OpenOCD（`App/tools/wch_openocd`）不含 `rtt` 命令（MRS 官方分发，
> 二进制内无 `rtt setup`/`rtt start` 字符串，且为 Linux 版无法在本机运行）；
> 需使用自带 `rtt` 命令的 OpenOCD 构建，经 wch-riscv.cfg 连接 WCH-LinkE 后使用。

### 9.4 错误码统一表

| 码 | 名称 | 语义 | 典型来源 | 调用方处置 |
|---|---|---|---|---|
| 0 | `ERR_OK` | 成功 | 全部 | — |
| -1 | `ERR_PARAM` | 参数非法：空指针、越界、未对齐、超范围 | 全部 | 修正调用，不重试 |
| -2 | `ERR_TIMEOUT` | 超时 | `pl_spi_transfer`、`pl_uart_flush`、`pl_eth_start` | 重试或降级 |
| -3 | `ERR_BUSY` | 忙：重复初始化、缓冲满、无空闲描述符 | `pl_uart_write`、`pl_eth_transmit`、`pl_spi_transfer` | 稍后重试或丢帧 |
| -4 | `ERR_IO` | 外设硬件错误 | `pl_uart`、`pl_spi`、`pl_adc`、`pl_eth` | 记录并复位外设 |
| -5 | `ERR_NOMEM` | 缓冲区不足 | `pl_net`、上层 | 丢弃或扩大缓冲 |
| -6 | `ERR_CRC` | 校验失败 | `dev_param`、`dev_bootmeta` | 回退另一份或重下 |
| -7 | `ERR_NOT_FOUND` | 记录/帧不存在、收包无完成帧（OWN 未就绪） | `pl_eth_receive`、`dev_param` | 继续等待 |
| -8 | `ERR_UNSUPPORTED` | 不支持的模式 | `pl_pwm_set_freq`、`dev_led_eth` | 改用支持的配置 |
| -9 | `ERR_STATE` | 状态机不允许 | `pl_eth_transmit`、`pl_eth_receive`、`pl_net` | 等待状态恢复 |
| -10 | `ERR_FLASH` | 擦除/编程失败 | `pl_flash` | 重试一次，仍失败转 Recovery |
| -11 | `ERR_VERIFY` | 回读/镜像校验失败 | `pl_flash`、`dev_bootmeta` | 标记损坏，重下 |

**统一规则**

1. 底层只返回错误码，不打印、不重试、不重启；重试与降级由调用方决定。
2. 参数检查集中在函数入口；越界直接返回 `ERR_PARAM`，不静默截断。
3. 返回字节数的函数用「≥0 = 字节数，<0 = 错误码」。
4. 错误码不得跨层重新编号；上层不得把两个错误码合并为一个。

## 10. OTA 客户端接口

| 项 | 内容 |
|---|---|
| 职责 | App 在线时的升级请求、状态上报、启动确认；不实现帧协议 |
| 头文件 | `App/Inc/app_ota.h` |
| 初始化 | `void app_ota_init(void)`，注册于 `.sw_initcall.3` |
| 中断/DMA | 不使用 |

```c
typedef struct {
    uint32_t app_size;
    uint32_t app_crc32;
    uint32_t staging_size;
    uint32_t staging_crc32;
    uint8_t  version[32];
    uint8_t  state;         /* boot_state_t */
    bool     golden_valid;
} app_ota_status_t;

void    app_ota_init(void);
int32_t app_ota_request(uint32_t size, uint32_t crc32, const char *version);
int32_t app_ota_status(app_ota_status_t *out);
int32_t app_ota_confirm(void);      /* 启动 3s 后调用：清启动计数、state→IDLE */
int32_t app_ota_abort(void);        /* state→FAILED，保留旧 App */
bool    app_ota_is_pending(void);
```

**`app_ota_request()` 行为**

1. 校验 `size ≤ APP_SIZE`、`crc32 != 0`、`version` 长度 ≤ 31。
2. 写 `dev_bootmeta`：`state = RECOVERY_REQ`、`stg_size = size`、`stg_crc32 = crc32`、`seq+1`。
3. 调用 `pl_sys_reset()`，不返回。
4. 参数非法返回 `ERR_PARAM`；写元数据失败返回 `ERR_FLASH`，不复位。

**职责边界**

| 内容 | 归属 | 文档 |
|---|---|---|
| 分区基址/尺寸、Bootloader 决策、安装、回滚、启动计数 | `docs/05_Flash分区与Bootloader.md` | 05 |
| IAP 帧格式、命令表、bitmap、缺帧重传、0x01–0x07 语义 | `docs/06_远程升级协议.md` | 06 |
| IAP 帧解析/组帧/命令分派/bitmap（传输无关、不碰 Flash） | `Kernel/iap_core`（本文档 §10.1） | 02、06 |
| Flash 擦/写/读、CRC32、复位、跳转原语 | HAL（本文档 §2.1、§2.2、§1.1） | 02 |
| 状态记录读写与校验 | `dev_bootmeta`（本文档 §2.4） | 02 |
| App 在线时的 0x03/0x06 应答与状态上报 | `app_ota`（本节） | 02 |

**约束**

1. HAL 只提供 Flash 写入与跳转原语，不解析 IAP 帧、不维护 bitmap、不做重传。
2. `app_ota` 不直接调用 `pl_flash_*`；所有持久化经 `dev_bootmeta`。
3. `app_ota_confirm()` 必须在 App 启动 3s 后、所有自检通过时调用一次。
4. 升级期间不得写 `GOLDEN`；`STAGING` 只写不执行。
5. 版本字符串 `version[32]` 由 0x04 命令携带；缺省时保留原值。

### 10.1 iap_core — 传输无关的 IAP 帧核心

| 项 | 内容 |
|---|---|
| 职责 | 帧探测、组帧、命令分派、bitmap 与缺帧计算；不碰硬件、不碰 Flash |
| 头文件 | `Kernel/Inc/iap_core.h` |
| 初始化 | 无；纯函数 + 调用方提供的上下文 |
| 中断/DMA | 不使用 |

```c
typedef struct {
    int32_t (*send)(void *ctx, const void *buf, uint32_t len); /* 返回 0 或错误码 */
    uint32_t (*now_ms)(void *ctx);
} iap_transport_ops_t;

typedef enum { IAP_PROBE_FAKE = 0, IAP_PROBE_WAIT, IAP_PROBE_READY } iap_probe_t;

/* iap_frame_t 定义见 Kernel/Inc/iap_core.h；字段语义见 docs/06 */
iap_probe_t iap_probe(const uint8_t *buf, uint32_t avail,
                      uint32_t *frame_len, uint8_t *cmd);
int32_t     iap_dispatch(const iap_frame_t *f, const iap_transport_ops_t *ops, void *ctx);
int32_t     iap_send(const iap_transport_ops_t *ops, void *ctx,
                     uint32_t seq, uint32_t cmd, const void *data, uint32_t words);
```

**约束**

1. 帧格式、命令号、`len` 的字数语义与 CRC 覆盖范围以 `docs/06_远程升级协议.md` 为准；帧 CRC 的 word 序实现见 §10.2，本模块不重复定义协议常量。
2. 传输由 `iap_transport_ops_t` 注入：app 用 UDP，recovery 用 UDP + USART1；本模块不包含 socket 或串口调用。
3. 本模块不擦写 Flash；写 Staging 的动作由调用方在命令处理中完成。
4. 可被 app 与 recovery 同时链接；不得引用 Device 及以上层。

### 10.2 crc_utils — 32 位 word、MSB-first 的 CRC32

| 项 | 内容 |
|---|---|
| 职责 | 按 32 位 word、每 word 从 `bit31:24` 到 `bit7:0` 喂数的 CRC32-MPEG2；0E 帧、镜像整片、BOOTMETA/PARAM 记录的**唯一**实现 |
| 头文件 | `Kernel/Inc/crc_utils.h` |
| 初始化 | 无；纯函数、无状态 |
| 中断/DMA | 不使用；ISR 可调用（纯计算、无阻塞、无内存分配） |

```c
uint32_t crc32_words_be(const uint32_t *words, uint32_t count);
```

**参数与返回**

| 参数 | 约束 | 说明 |
|---|---|---|
| `words` | `count > 0` 时非 `NULL` 且 4 字节对齐 | 待校验的 word 数组；可在 Flash 或 SRAM |
| `count` | `0..65536` | word 个数；`0` 返回初值 `0xFFFFFFFF` |

返回值为 CRC 结果，**不返回错误码**：CRC 值占满 32 位，没有可用的错误分支；这与 `pl_tick_ms()` 等取值类函数同一处理方式，§0.1 的 `int32_t` 约定只约束「需要报告错误」的接口。`count > 0 && words == NULL` 属编程错误，Debug 构建触发 `PL_ASSERT`；Release 构建返回 `0xFFFFFFFF`，由调用方按 CRC 不符处理。

**算法参数**

| 参数 | 值 |
|---|---|
| 多项式 | `0x04C11DB7` |
| 初值 | `0xFFFFFFFF` |
| 输入/输出反射 | 否 / 否 |
| 结果异或 | `0x00000000` |
| 喂数单位 | 32 位 word，MSB-first |
| 参考实现 | `docs/06_远程升级协议.md` §7.3 |

**与 `pl_crc32()` 的区别**

| 项 | `crc32_words_be()`（本节） | `pl_crc32()`（§2.2） |
|---|---|---|
| 层 | Kernel | Platform |
| 喂数单位 | 32 位 word | 字节 |
| 喂数顺序 | 每 word `bit31:24` → `bit7:0` | 内存字节顺序（LE 数据即低字节先） |
| 同一 word `0x12345678` 的实际喂入序列 | `12 34 56 78` | `78 56 34 12` |
| 适用场景 | 0E 帧、镜像、BOOTMETA/PARAM 记录 | 任意字节流、非对齐缓冲、上位机按字节序约定 |
| 状态 | 纯函数，可重入，ISR 可调用 | `begin/feed/end` 流式接口不可重入 |

**测试向量（两者对同一段数据的自洽结果）**

| # | 输入 | `crc32_words_be()` | `pl_crc32(data, len)` | 说明 |
|---|---|---|---|---|
| 1 | 1 word：`0x12345678` | `0xDF8A8A2B` | `0xAD37D056` | 同一块 4B 内存，线上字节为 `78 56 34 12`；后者按 `78 56 34 12` 喂入 |
| 2 | 4 word：`5A5A5A5A 00000000 00004B06 00000000`（0x06 请求帧头，16B） | `0x7FABA863` | `0x02B56637` | 前者等于 06 §3.4 示例 6 的帧 CRC |
| 3 | 空输入（`count=0` / `len=0`） | `0xFFFFFFFF` | `0xFFFFFFFF` | 初值 |

自洽性：对同一 4 字节内存，`crc32_words_be(&w,1)` 喂入的是 `12 34 56 78`，`pl_crc32(&w,4)` 喂入的是 `78 56 34 12`；两者不同是预期行为，不是缺陷。

**约束**

1. 只接受 4 字节对齐的 word 数组；镜像 `size` 必须是 4 的倍数，不足补 `0xFF`（05 §2 硬约束 4）。
2. 不修改输入、不分配内存、可重入；可在 ISR 中调用。
3. 0E 帧 CRC 覆盖 word `0`~`3+len`（不含 CRC 自身）：调用方传 `count = 4 + len`，CRC 字段单独追加。
4. 记录 CRC 覆盖 `crc32` 字段之前的全部字节：调用方传 `count = 覆盖字节数 / 4`。
5. 若硬件 CRC 单元与算法一致，可在函数内部替换为硬件实现，接口与结果不变（06 §7.6）；不一致时保持软件实现。
6. 禁止用本函数计算非 4 字节对齐的字节流；此类数据用 §2.2 的 `pl_crc32()`。

## 11. 待确认项

| # | 项 | 影响 | 关闭方式 |
|---|---|---|---|
| 1 | PLL 倍频/分频系数、AHB/APB 分频、Flash 等待周期 | 时钟与波特率换算 | 寄存器级已上板验证（2026-10-28 HSE-PLL 建立、2026-11-04 boot 复验 CFGR0=0x2019008A + tick=1kHz 间接确认 HCLK≈200MHz）；**实际频率的 MCO/串口误差复核仍待做** |
| 2 | PFIC 优先级位宽与分组方式 | 中断优先级映射 | P0-4 用最小工程验证 |
| 3 | 1ms 节拍使用的定时器实例与时钟 | 节拍精度 | **已关闭（2026-11-04）**：TIM6，PSC=199/ATRLR=999，上板实测 tick=1kHz（s_ms 5s 增 4999）；已固定到 `Config/board_pins.h` |
| 4 | `mcycle` 是否可读 | 微秒计时实现 | **已关闭（2026-11-04）**：`misa` CSR 实测可读（0x40b01107，rv32imac 无 F）；微秒计时未用 `mcycle`，由 TIM6 计数器差值实现（`pl_tick.c`） |
| 5 | DMA 通道与请求编号映射 | 全部 DMA 模块 | 取得 RM 后填表 |
| 6 | ADC 实例归属（ADC1/ADC2） | ADC 初始化 | 取得 RM 后确认 |
| 7 | TIM2 计数器位宽 | PWM 最低频率 | 取得 RM 后确认 |
| 8 | 内置 PHY 寄存器访问方式与描述符 `own` 位定义 | 以太网驱动 | **已关闭（2026-10-27，App 工程；2026-11-03 审计复核）**：内置 PHY 走 MAC SMI（`MACMIIAR`/`MACMIIDR`），PHY 地址 0x01，MDC=HCLK/102；描述符 `own` 位 = `Status[31]`（1=DMA 所有、0=CPU 所有），RX 归还写 `Status=OWN`，TX 提交置 `FS|LS` 后置 `OWN`。出处：WCH EVT `ch32v4x7_eth.c/h` V1.0.1 与 `EVT/EXAM/ETH/NetLib/eth_driver.c`，实现见 `App/Platform/Src/pl_eth.c`。**现场补充**：① PHY 工作时钟来自 ETH PLL（`OSC_IN→ETHPLL→/5`），须置 `RCC_CTLR.ETHPLLON` 并等 `ETHPLLRDY=1`，否则 PHY 无时钟；② `PHY_CR` 只写（读回恒 0），上电须**两相整字写**：先 `0x00000000`（bit30=Powerdown 清 0 上电、bit31=Rstn 清 0 复位保持）、延时、再 `0x80000000`（释放复位，bit30 保持 0）；③ SMI 写必须先写 `MACMIIDR` 再写 `MACMIIAR`（含 `MB`）。 |
| 9 | 硬件 CRC 单元是否与 MPEG-2 参数同型 | 与上位机 CRC 兼容 | P0-4 固定向量交叉验证 |
| 10 | IWDG 的 LSI 实际频率与偏差 | 看门狗窗口 | 标称 40kHz 下 PSCR=4/RLDR=3125→5000ms 已上板实证（2026-11-04 停喂即复位、IWDGRSTF=1）；LSI 实际频率/温漂的示波器量测仍待做（docs/05 §13 #4） |
| 11 | RTC 备份寄存器实际数量与复位保持范围 | `pl_rtc_bkp` 的 `PL_RTC_BKP_REG_COUNT`（当前 3） | 读 EVT 头文件；复位/掉电各测一次；本板 VBAT 接 VCC，掉电必丢 |
| 12 | HSE 偶发失振（当前板既有硬件现象） | 运行中时钟与网口 | 自适应机制按设计兜底（2026-11-04 上板验证：180MHz 过渡→恢复 200MHz→网口重建，tick 恒 1kHz）；失振根因（晶振/负载/板级）待查，持续观察 |

## 12. RTOS 契约与接口规范（2026-11-04 裁决历史；已被 QK/AO 取代）

> **⚠ 历史存档**：本节是 FreeRTOS + CMSIS-RTOS V2 时代的任务/队列契约，2026-12-03
> 起 FreeRTOS/CMSIS 已从 App 移除，内核切换为 QK 单栈（docs/09 §3.9）；AO 的
> 活动对象契约、ISR 桥接与 tick 契约见 **docs/09、docs/10**。本节仅保留供追溯
> （§12.6 FreeRTOS 钩子、§12.10 FreeRTOS 引入与 SysTick 联动等条目均已随
> 迁移失效）。Bootloader / Recovery 维持裸机不变。

### 12.1 事件驱动任务骨架契约 [3833024]

- 任务骨架 = **阻塞等事件（队列/信号量）+ 超时清理分支**；超时分支只做低优先级清理，不做业务（正反例见 docs/03 §14.3）。
- 一个关注点一个任务：通道收发、帧分发、协议处理、显示渲染、按键各自独立任务。
- 分发与处理分离：通道任务只负责「收字节/发字节」；统一分发任务做协议探测；协议处理任务做命令语义。
- init 任务不常驻（docs/01 §8.3）；周期事务集中到最低优先级周期维护任务（docs/01 §9.3）。
- 任务创建返回值一律判空，失败必须产生**可见后果**（死循环留现场 + IWDG 兜底复位），不得静默；统一经 `pl_task_create_checked(osThreadNew(...), "任务名")` 判空（待实现，3833024 模式）。
- ISR 内只投递事件（`osMessageQueuePut` / 信号量），解析与处理全在任务。

```c
/* 正例：阻塞等通知队列，超时分支做低优先级清理 */
static void frame_dispatch_task(void *argument)
{
    (void)argument;
    for (;;) {
        if (osMessageQueueGet(g_dispatch.ch_queue, &ch, NULL,
                              pdMS_TO_TICKS(DISPATCH_IDLE_POLL_MS)) != osOK) {
            /* 空闲超时：兑现低优先级清理（残帧重同步预算） */
            continue;
        }
        /* ... 探测、整帧读取、投递协议队列 ... */
    }
}
```

### 12.2 静态队列三件套 [3833024]

队列一律静态创建，不占 RTOS 堆：

```c
static StaticQueue_t s_yn_queue_cb;
static uint8_t s_yn_queue_buf[YN_QUEUE_DEPTH * YN_MSG_SIZE];
static const osMessageQueueAttr_t s_yn_queue_attr = {
    .name     = "yn_queue",
    .cb_mem   = &s_yn_queue_cb,
    .cb_size  = sizeof(s_yn_queue_cb),
    .mq_mem   = s_yn_queue_buf,
    .mq_size  = sizeof(s_yn_queue_buf),
};
```

- 容量宏 `XXX_QUEUE_DEPTH` / `XXX_MSG_SIZE` 旁附**推导注释**（如 `YN_QUEUE_DEPTH 3U` = 最长帧 × 节拍）。
- 队列满：丢帧 + 注释写明降级语义（「发了命令无反应，重发一次才解析」类后果必须写清）。
- 消费前回验：`app_channel_get(ch->ch_id) != ch` 则丢弃，防悬垂指针。

### 12.3 OCP 虚表 [3833024]

多实现/多后端用 `<module>_ops_t` 虚表注入，调用方只面对 ops 指针；虚表函数必须带 `ctx` 参数，不得依赖模块全局。本项目先例：`iap_transport_ops_t`（§10.1）——传输层由调用方注入，`iap_core` 不包含 socket/串口调用。回调注册统一 `<module>_set_<回调>_cb(h, cb, ctx)`（先例：`pl_uart_set_dir_cb` §4.1、`pl_eth_set_link_cb` §6.1）。

### 12.4 任务间接口契约 [3833024]

- 全局上下文 `g_<module>` 单例聚合结构：模块运行时状态全部收敛于此；跨任务共享只经队列/信号量，不共享裸变量。
- 调用时机契约写进函数注释（docs/03 §14.5）：「必须在 `sw_app_initcall` 注册的 init 内调用，未绑定的通道不会启动」类顺序约束必须写明。
- 队列/信号量句柄不外泄：跨模块收发只经模块对外接口。

### 12.5 静态任务存储（裁决 4：`.bss` 等价方案）

3833024 把静态任务栈 + TCB 放 CCMRAM（STM32F4 特有）；CH32V407 无 CCMRAM，[裁决] 采纳等价纪律：**静态存储落在普通 `.bss`**，好处不变（不占 RTOS 堆、可 `-A size` 静态核算、无 malloc 失败路径）。三件套声明、`osThreadAttr_t` 接入与「静态/动态分配」判据表见 docs/03 §14.1。FreeRTOS 堆按 3833024 模式：heap_4 + 静态 `ucHeap`（docs/01 §5 已登记）。

### 12.6 FreeRTOS 钩子约定 [3833024] [已实施 2026-11-04，位于 `App/Application/Src/app_rtos.c`]

| 钩子 | 约定 |
|---|---|
| `vApplicationMallocFailedHook` | 关中断死循环（留栈/现场取证）+ IWDG 到期复位兜底，不静默卡死 |
| `vApplicationStackOverflowHook` | 关中断死循环留现场（`configCHECK_FOR_STACK_OVERFLOW=2`），调试期经 RTT/调试器定位任务名 |
| `vApplicationGetIdleTaskMemory` / `vApplicationGetTimerTaskMemory` | 静态提供内存（不占堆），idle/timer 栈各 `configMINIMAL_STACK_SIZE` 字 |

### 12.7 设备层与网络层目录约定（裁决 5，裁决 12 扩充）[已落地]

- **`dev_eth` 位于 `Device/Common/Network/`** 目录下（`Inc/dev_eth.h`、`Src/dev_eth.c`），定位为**板级基础资源**：任何功能子板通用，不随功能子板增减。App 与 Recovery 已于 2026-11-04 完成迁移（工作区 `git mv` 重命名，2026-11-05 随本批提交入库）；接口与职责边界不变（§6.2/§6.3）。
- **裁决 12**：其余 `dev_*` 模块将来**同样**进入 `Device/Common/<类别>/` 结构，按功能归类——网络类已定 `Common/Network/`（`dev_eth`）；指示灯类已定 `Common/Led/`（`dev_led`，2026-11-05 落地，App 侧）；拨码类 `Common/DipSwitch/`（`dev_dipswitch`，2026-11-09 落地，只读原始 mode，§3.3）；测试键类 `Common/TestKey/`（`dev_testkey`，2026-11-09 建框架，仅空桩待实现，§3.4）；其余类别在模块落地时依功能命名（参数持久化 `dev_param`/`dev_bootmeta`、看门狗签到 `dev_wdg`、DO/DI、串口复用 `dev_uart_port`、SPI 总线 `dev_spi_bus`、模拟量 `dev_adc`/`dev_dac`/`dev_pwm` 等各自归入对应 `<类别>` 目录）。`Device/Inc`、`Device/Src` 顶层目录不再承载新模块；旧路径提法（`Device/Inc/dev_*.h`）在迁移完成前仅为兼容口径。
- `dev_eth` / `pl_net` 职责边界维持 §6.2 边界划分表：`pl_eth` 纯芯片语义（MAC/PHY/描述符）、`pl_net` netif/IP/轮询、`pl_net_adapt.c` 与 `pl_net_sock.c` 为常规情况下仅有的两个允许包含 LwIP 头文件的编译单元（裁决 9，§12.8）、`dev_eth` 板级策略（MAC 来源/链路策略/参数应用）。**临时例外**：`Application/Src/app_net_test.c` 为 2026-11-09 的拨码 TCP/UDP 测试模块，直接使用 lwIP raw API（§6.4），随测试模块移除而恢复原边界。
- 网络任务（docs/01 §9.1）只**消费** `dev_eth` + `pl_net`（+ `pl_net_sock`，§12.8）接口；Device/Platform 层内不建任务（§12.9）。

### 12.8 `pl_net_sock` 薄壳（裁决 9）[待实施]

Platform 层新增 `pl_net_sock.c`（+ `pl_net_sock.h`），只做 LwIP socket/netconn 的薄封装：

- **最小原语集**：仅封 UDP/TCP 收发所需的最小接口（创建/绑定/连接/收发/关闭），不做任何协议语义；
- **不透明句柄**：`typedef void *pl_net_sock_handle_t`（沿用 §0.2 句柄纪律），LwIP 类型不出现在头文件；
- **调用方提供缓冲**：收发缓冲由调用方提供、长度由调用方保证（§0.2），库内不做动态分配；
- **规模**：约 300~400 行（符合 docs/03 §9 单文件上限）；
- **仅 App 编入**：netconn 依赖 `tcpip_thread`（NO_SYS=0），裸机 recovery 维持 raw 轮询（`pl_net_poll` + `pl_net_adapt` 路径），不编入 `pl_net_sock`；
- **lwIP include 纪律**：常规情况下仅 `pl_net_adapt.c` 与 `pl_net_sock.c` 两个 Platform 文件允许 `#include "lwip/*.h"`（§6.2 边界划分表与原「`pl_net_adapt.c` 唯一」条款同步修订）。Application/channel 只消费 `pl_net_*` 接口、不直用 LwIP（背景：工程 `err_t` 与 LwIP `err_t` 类型冲突，直用必然编译冲突）。**临时例外**见 §6.4 第 7 条（`app_net_test.c`，测试模块移除时一并撤销）。

### 12.9 channel 门控与网络任务职责分割（裁决 11）[待实施]

门控机制照搬 3833024「先声明、再启动」（docs/01 §8.4）：协议模块在 sw 级 initcall 内 `app_proto_bind_channel()` 声明绑定，`init_task` 末尾逐个按 `has_proto` 判断「有绑定才建任务/netconn/DMA RX」。**一处适配**（本项目，与 3833024 的差异）：

- **socket 归 channel**：channel 持有 `pl_net_sock` 句柄（§12.8），只负责收发字节；
- **协议解析归协议模块**：channel 不做帧解析，解析与命令语义在 `Application/protocol`（docs/01 §9.2）；
- **Device/Platform 层内不建任务**：收包提交与链路监控职责上移到 Application 网络任务（docs/01 §9.1）；`pl_net` 提供**输入服务入口**（现 `pl_net_poll()`，NO_SYS=0 后为收包提交入口）与**链路监听器注册接口**——提供能力、不建任务、不消费事件。
- **链路状态通知：监听器注册式（裁决 13）[待实施]**：取代单一回调通知式。实现期为 `pl_net` 提供链路监听器注册/注销接口（`pl_net_register_link_listener()` / `pl_net_unregister_link_listener()`，3833024 同款：内部小数组监听者列表，上限 8，回调签名与 3833024 `pl_net_register_link_listener` 一致）；`dev_eth` 链路变化经该机制广播（`dev_eth` 仍向 `pl_eth` 注册其链路回调，回调内改为遍历监听者列表）。**迁移期兼容**：现 `pl_net_set_link(bool)` 单回调用法保留，网络任务/channel 迁移完成后废弃。link up 事件供 channel 重连（3833024 模式），link down 事件供通道拆除连接。

### 12.10 FreeRTOS 引入与 SysTick 节拍联动（骨架已实施 2026-11-04）

**内核与 port 来源**（仅 App 编入；boot/recovery 保持裸机）：

- 目录 `App/ThirdParty/FreeRTOS/`：内核 **V10.4.6**（tasks/queue/list/timers/event_groups + heap_4；未编 croutine/stream_buffer），port 取自 **WCH CH32V407 EVT FreeRTOS 例程**（`EVT/EXAM/CPU/OS/FreeRTOS/FreeRTOS_Core/`）的官方 RISC-V 移植改版：无 mtime、**SysTick 节拍**（32 位递增 CNT/CMP，CTLR=0xF 含 STRE 到点清零重数）、**SW_IRQn 上下文切换**（`SW_Handler` 汇编在 `portASM.S`，`SysTick_Handler` 强符号在 `port.c` 带 `WCH-Interrupt-fast` 属性与 mscratch 中断栈切换）。**禁用上游官方 RISC-V port**（依赖 mtime，CH32V4x7 无此外设）。
- `App/ThirdParty/FreeRTOS/CMSIS_RTOS_V2/`：包装取自 3833024（ST/ARM CMSIS-RTOS2 FreeRTOS 实现），为本工程做的最小 RISC-V 适配（`cmsis_compiler.h` 为自写 shim；`cmsis_os2.c` 三处改动：`SVC_Setup()` 空操作、SysTick 计数函数改 WCH 寄存器、栈溢出钩子签名对齐 `task.h`）。已知差异：`__get_IPSR()` 恒 0（WCH PFIC 无 IPSR 等价物），CMSIS API 仅任务上下文使用。
- `App/ThirdParty/FreeRTOS/FreeRTOSConfig.h`：`configTICK_RATE_HZ=1000`、`configCPU_CLOCK_HZ=SystemCoreClock`（变量，pl_sys 同步维护）、`configMAX_PRIORITIES=56` + `configUSE_PORT_OPTIMISED_TASK_SELECTION=0`（CMSIS 包装硬性要求，RISC-V 位图选优只支持 ≤32 优先级）、`configSUPPORT_STATIC_ALLOCATION=1`（静态纪律）、heap_4 预算 8KB、`USE_CUSTOM_SYSTICK_HANDLER_IMPLEMENTATION=1`（SysTick_Handler 由 WCH port 提供）。

**启动 CSR 差异核对（评审遗留项②，2026-11-04 上板实测通过）**：本工程 startup `0x804=0x07`、`mstatus=0x688`（MIE|MPIE 复位即置，裸机基线）vs WCH EVT FreeRTOS 例程 `0x17`/`0x1E00`。差异不影响 port 兼容（pxPortInitialiseStack 以 `csrr mstatus | 0x7E80 & ~0x8` 生成任务 mstatus=0x7EE0：MPP=11 与 FS 位正确；0x804 的 HWSTKEN+INESTEN 两位本工程已置）。唯一必须处理的语义差：MIE 复位即开——`main()` 在 `osKernelStart()` 前 `taskDISABLE_INTERRUPTS()`，防 `vPortSetupTimerInterrupt` 使能 SysTick 后、`pxCurrentTCB` 就绪前 tick 中断早到（与 EVT 例程 0x1E00 复位不带 MIE 的语义对齐，首任务启动时由 port 统一开中断）。实测：注入/恢复风暴全程上下文切换稳定、无异常复位、tick 单调（`misa=0x40b01107`，rv32imac 无 F 位，port 的 FPU 上下文宏自动关闭）。

**SysTick 节拍联动（评审阻塞项①，上板实测 tick 恒 1kHz）**：HSE 失效硬件兜底会把 HCLK 从 200MHz 降到 180/20MHz，若不动 `SysTick->CMP`，tick 周期变 1.11/10ms，任务节奏被拉长（极端时喂狗间隔拉长致复位循环）。实现：`pl_sys` 新增 `pl_sys_clk_change_register()`（§1.1），在 `clock_adopt_actual`/`clock_try_recover` 内 `pl_tick_reconfig()` 之后回调注册者；App 侧 `app_rtos.c` 以 `sw_app_initcall` 注册 `app_rtos_sys_clk_changed(old,new)`：`CTLR=0 → CNT=0 → CMP=new_hz/1000 → CTLR=0xF`。竞态分析见 `app_rtos.c` 注释（停表窗口内到达的比较事件只置 SR，恢复后多计 1 tick 属相位抖动、无累计漂移；回调任务上下文、可被 SysTick_Handler 安全抢占）。实测：180MHz 兜底期 `os: tick` 打点 delta 恒 9993~10000/10000（±0.05%），恢复 200MHz 后仍 10000/10000。

**-Werror 告警策略（评审遗留项③）**：FreeRTOS/port/CMSIS 包装全部源码按工程规范（docs/03 §11）以 `-w` 单独编译（`files.options.yml` 的 `ThirdParty/FreeRTOS/**` 规则），头文件经 `-isystem ThirdParty/FreeRTOS/include` 与 `-isystem ThirdParty/FreeRTOS/CMSIS_RTOS_V2` 引入；上游代码零改动，适配仅限 `FreeRTOSConfig.h`（工程自有）与 CMSIS 包装的 RISC-V shim 层。工程自研代码（app_main/app_rtos/pl_*）保持 `-Wall -Wextra -Werror` 零告警。

**其余落地物**：`pl_tick_set_delay_delegate()`（§1.2，pl_delay_ms 让出化，评审遗留项④：pl_eth PHY 自协商等待经此让出，实测正常）；IWDG 喂狗移入 compat 任务每轮（最低优先级任务喂狗模式，评审遗留项⑤，§1.0 注）；`Compiler/app.ld` 与 `app_test.ld` 增加 `__freertos_irq_stack_top = _eusrstack`（port 把 main 栈顶部 4KB 复用为中断栈）；`check_sync.py` 白名单新增 `ThirdParty/FreeRTOS/`（App 独有）。
